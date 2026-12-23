#include "ux1_lowlat.h"

#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OUT_XFER 8          // frames per OUT transfer
#define OUT_AHEAD 256       // frames queued ahead: how long this thread may be held up, not latency
#define OUT_SLOTS 34
#define IN_AHEAD 256
#define IN_SLOTS 288        // one frame each; completed ones stay readable for 32 ms
#define MIN_AHEAD 3         // frames: anything closer is not submitted any more
#define LEAD_IN 50          // frames from the first submission to frame 0
#define MAX_PACKET 512
#define NO_FRAME UINT64_MAX
#define WARMUP_EDGES 30
#define EDGE_EVERY_NS 50000000ull
#define DRAIN_S 1.0

typedef struct engine engine;

typedef struct {
    engine *e;
    int is_in, busy;
    _Atomic uint64_t frame;  // first frame the buffer currently holds
    uint8_t *buf;
    volatile IOUSBLowLatencyIsocFrame *fl;
    _Atomic int read_len;    // IN: bytes the processing thread took before the count was published; 0 = none
} slot;

struct engine {
    ux1_io *io;
    const ux1_format *fmt;
    const ux1_ll_opts *o;
    ux1_ll_result *res;
    uint64_t f0;
    slot in[IN_SLOTS], out[OUT_SLOTS];
    void *mem[4];  // OUT data, OUT list, IN data, IN list
    uint64_t in_next, out_next;
    int pending, stopping;
    IOReturn fatal;
    ux1_acct acct_in, acct_out;
    ux1_clock clock;
    ux1_clock_fit fits[4];  // published round-robin; readers copy at once
    _Atomic unsigned fit_seq;
    _Atomic uint64_t end;   // one past the last frame
    _Atomic int quit;
    double worst_in_ns;
};

// ---------------------------------------------------------------------------
// Time

static mach_timebase_info_data_t tb;
static uint64_t to_ns(uint64_t t) { return t * tb.numer / tb.denom; }
static uint64_t to_ticks(uint64_t ns) { return ns * tb.denom / tb.numer; }
static uint64_t now_ns(void) { return to_ns(mach_absolute_time()); }
static double signed_ns(uint64_t a, uint64_t b) { return (double)(int64_t)(a - b); }

static ux1_clock_fit current_fit(engine *e) {
    return e->fits[atomic_load_explicit(&e->fit_seq, memory_order_acquire) % 4];
}

// Bus frame (relative to frame 0, rounded down) at this moment.
static int64_t frame_now(engine *e) {
    ux1_clock_fit f = current_fit(e);
    return (int64_t)floor(ux1_clock_frames_since(&f, e->f0, now_ns()));
}

// Waits for the next frame number change and records when it happened. With a
// usable fit it sleeps until just before the change.
static IOReturn clock_edge(engine *e) {
    IOUSBDeviceInterface300 **dev = e->io->dev;
    if (e->clock.count >= 8) {
        uint64_t f = e->clock.fit.frame0;
        f += (uint64_t)ceil(ux1_clock_frames_since(&e->clock.fit, f, now_ns()) + 0.1);
        mach_wait_until(to_ticks(ux1_clock_host(&e->clock.fit, f) - 60000));
    }
    UInt64 first, f;
    AbsoluteTime unused;
    IOReturn r = (*dev)->GetBusFrameNumber(dev, &first, &unused);
    uint64_t t0, t1 = mach_absolute_time(), begin = t1;
    if (r != kIOReturnSuccess) return r;
    do {
        t0 = t1;
        r = (*dev)->GetBusFrameNumber(dev, &f, &unused);
        t1 = mach_absolute_time();
    } while (r == kIOReturnSuccess && f == first && to_ns(t1 - begin) < 2000000);
    if (r != kIOReturnSuccess) return r;
    if (f != first + 1 || to_ns(t1 - t0) > 30000) return kIOReturnSuccess;  // interrupted: skip this one
    ux1_clock_push(&e->clock, f, (to_ns(t0) + to_ns(t1)) / 2);
    unsigned seq = atomic_load_explicit(&e->fit_seq, memory_order_relaxed) + 1;
    e->fits[seq % 4] = e->clock.fit;
    atomic_store_explicit(&e->fit_seq, seq, memory_order_release);
    return kIOReturnSuccess;
}

// ---------------------------------------------------------------------------
// USB side (runs on the caller's thread)

static int out_offset(const engine *e, uint64_t frame) {
    uint64_t first = frame / OUT_XFER * OUT_XFER;
    return (int)(ux1_frame_pos(e->fmt->rate, frame) - ux1_frame_pos(e->fmt->rate, first)) * ux1_frame_bytes(e->fmt);
}

static void on_complete(void *ref, IOReturn result, void *arg0) {
    (void)arg0;
    slot *s = ref;
    engine *e = s->e;
    s->busy = 0;
    e->pending--;
    uint64_t first = atomic_load_explicit(&s->frame, memory_order_relaxed);
    if (result == kIOReturnNoDevice || result == kIOReturnNotResponding) e->fatal = result;
    if (e->stopping) return;
    for (int i = 0; i < (s->is_in ? 1 : OUT_XFER); i++) {
        IOReturn st = s->fl[i].frStatus;
        int ok = result == kIOReturnAborted ? 0 : st == kIOReturnSuccess;
        ux1_acct_mark(s->is_in ? &e->acct_in : &e->acct_out, first + (uint64_t)i, ok ? UX1_FR_DONE : UX1_FR_FAILED);
        if (!s->is_in || !ok) continue;
        AbsoluteTime at = s->fl[i].frTimeStamp;
        uint64_t stamp;
        memcpy(&stamp, &at, sizeof stamp);
        ux1_clock_fit f = current_fit(e);
        double late = signed_ns(to_ns(stamp), ux1_clock_host(&f, e->f0 + first + 1));
        if (late > e->worst_in_ns) e->worst_in_ns = late;
        // The processing thread inferred the length from the data: hold it to the real one.
        int read_len = atomic_load(&s->read_len);
        if (read_len && read_len != s->fl[i].frActCount) ux1_acct_mark(&e->acct_in, first, UX1_FR_LATE);
        if (e->o->capture) e->o->capture(e->o->ctx, first, s->buf, s->fl[i].frActCount);
    }
}

// Submits `s` for `frame`. A frame that is already too close is left out and
// so counts as missed.
static void submit(engine *e, slot *s, uint64_t frame) {
    IOUSBInterfaceInterface300 **intf = e->io->intf;
    int n = s->is_in ? 1 : OUT_XFER, bytes = 0;
    for (int i = 0; i < n; i++) {
        int len = s->is_in ? e->io->max_in
                           : ux1_frame_len(e->fmt->rate, frame + (uint64_t)i) * ux1_frame_bytes(e->fmt);
        s->fl[i].frStatus = kIOReturnInvalid;
        s->fl[i].frReqCount = (UInt16)len;
        s->fl[i].frActCount = 0;
        bytes += len;
    }
    if (s->is_in) {
        ux1_blank_fill(s->buf, bytes, e->fmt->bytes_per_sample);
        atomic_store(&s->read_len, 0);
    } else {
        memset(s->buf, 0, (size_t)bytes);  // silence until the processing thread writes
    }
    atomic_store_explicit(&s->frame, frame, memory_order_release);
    IOUSBLowLatencyIsocFrame *fl = (IOUSBLowLatencyIsocFrame *)s->fl;
    IOReturn r = s->is_in ? (*intf)->LowLatencyReadIsochPipeAsync(intf, e->io->pipe_in, s->buf, e->f0 + frame,
                                                                  (UInt32)n, 1, fl, on_complete, s)
                          : (*intf)->LowLatencyWriteIsochPipeAsync(intf, e->io->pipe_out, s->buf, e->f0 + frame,
                                                                   (UInt32)n, 1, fl, on_complete, s);
    if (r == kIOReturnSuccess) {
        s->busy = 1;
        e->pending++;
    } else if (r != kIOReturnIsoTooOld) {
        e->fatal = r;
    }
}

// Keeps both queues filled up to their depth. Frames that went by are skipped.
static void pump(engine *e) {
    int64_t now = frame_now(e);
    uint64_t soon = now + MIN_AHEAD > 0 ? (uint64_t)(now + MIN_AHEAD) : 0, end = atomic_load(&e->end);
    if (e->out_next < soon) e->out_next = (soon + OUT_XFER - 1) / OUT_XFER * OUT_XFER;
    if (e->in_next < soon) e->in_next = soon;
    int64_t from = now > 0 ? now : 0;  // before the start, fill the queue from frame 0
    while (!e->fatal && e->out_next < end && (int64_t)e->out_next + OUT_XFER <= from + OUT_AHEAD) {
        slot *s = &e->out[e->out_next / OUT_XFER % OUT_SLOTS];
        if (s->busy) break;
        submit(e, s, e->out_next);
        e->out_next += OUT_XFER;
    }
    while (!e->fatal && e->in_next < end && (int64_t)e->in_next < from + IN_AHEAD) {
        slot *s = &e->in[e->in_next % IN_SLOTS];
        if (s->busy) break;
        submit(e, s, e->in_next++);
    }
}

// ---------------------------------------------------------------------------
// Processing thread

static int go_realtime(int period_ms) {
    uint64_t period = (uint64_t)period_ms * 1000000;
    thread_time_constraint_policy_data_t p = {
        .period = (uint32_t)to_ticks(period),
        .computation = (uint32_t)to_ticks(period / 4),
        .constraint = (uint32_t)to_ticks(period / 2),
        .preemptible = 1,
    };
    return thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                             (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS;
}

// Copies one IN packet out of the shared buffer. Returns its length, or -1
// when it has not arrived, failed, or its buffer was already reused.
// The data reaches the buffer on time, but the kernel sometimes publishes the
// packet's byte count several ms later. So when the count is missing, the
// length is taken from how much of the blank pattern was overwritten.
static int read_in(engine *e, uint64_t frame, uint8_t *dst, int *failed) {
    slot *s = &e->in[frame % IN_SLOTS];
    *failed = 0;
    if (atomic_load_explicit(&s->frame, memory_order_acquire) != frame) return -1;
    int len = s->fl[0].frActCount, max = e->io->max_in < MAX_PACKET ? e->io->max_in : MAX_PACKET;
    atomic_thread_fence(memory_order_acquire);
    memcpy(dst, s->buf, (size_t)max);
    if (len == 0) {
        int fb = ux1_frame_bytes(e->fmt), least = (ux1_frame_len(e->fmt->rate, 0) - 1) * fb;
        len = ux1_blank_used(dst, max, e->fmt->bytes_per_sample);
        if (len < least) {
            *failed = ux1_acct_has(&e->acct_in, frame, UX1_FR_FAILED);
            return -1;
        }
        atomic_store(&s->read_len, len);
    }
    atomic_thread_fence(memory_order_acquire);
    return atomic_load_explicit(&s->frame, memory_order_relaxed) == frame ? len : -1;
}

static void write_out(engine *e, const ux1_clock_fit *f, uint64_t frame, const uint8_t *src, int len) {
    slot *s = &e->out[frame / OUT_XFER % OUT_SLOTS];
    uint64_t deadline = ux1_clock_host(f, e->f0 + frame);
    int late = 1;
    if (now_ns() < deadline && atomic_load_explicit(&s->frame, memory_order_acquire) == frame / OUT_XFER * OUT_XFER) {
        memcpy(s->buf + out_offset(e, frame), src, (size_t)len);
        atomic_thread_fence(memory_order_seq_cst);
        double lead = signed_ns(deadline, now_ns()) / 1e6;
        if (lead < e->res->min_out_lead_ms) e->res->min_out_lead_ms = lead;
        late = lead < 0;
    }
    if (late) ux1_acct_mark(&e->acct_out, frame, UX1_FR_LATE);
}

static void *processing_thread(void *arg) {
    engine *e = arg;
    const ux1_ll_opts *o = e->o;
    int fb = ux1_frame_bytes(e->fmt), delay = ux1_ll_host_delay_ms(o), stalled = !o->stall_processing_ms;
    e->res->realtime = go_realtime(o->period_ms);
    for (uint64_t first = 0; first < o->frames && !atomic_load(&e->quit); first += (uint64_t)o->period_ms) {
        // Wake when the last input frame of the period is over.
        ux1_clock_fit f = current_fit(e);
        uint64_t target = ux1_clock_host(&f, e->f0 + first + (uint64_t)o->period_ms);
        mach_wait_until(to_ticks(target) + 1);
        double wake = signed_ns(now_ns(), target) / 1e6;
        if (wake > e->res->worst_wake_ms) e->res->worst_wake_ms = wake;
        if (!stalled && first >= o->frames / 2) {
            usleep((useconds_t)o->stall_processing_ms * 1000);
            stalled = 1;
        }
        for (uint64_t n = first; n < first + (uint64_t)o->period_ms && n < o->frames; n++) {
            uint8_t in[MAX_PACKET], out[MAX_PACKET] = {0};
            int failed, len = read_in(e, n, in, &failed);
            if (len < 0 && !failed) ux1_acct_mark(&e->acct_in, n, UX1_FR_LATE);
            uint64_t m = n + (uint64_t)delay;
            ux1_ll_frame fr = {n, m, len < 0 ? NULL : in, len < 0 ? -1 : len / fb, out, ux1_frame_len(e->fmt->rate, m)};
            int done = o->process(o->ctx, &fr);
            if (m < o->frames) write_out(e, &f, m, out, fr.out_count * fb);
            if (done) {
                if (m + 1 < o->frames) atomic_store(&e->end, m + 1);
                return NULL;
            }
        }
    }
    return NULL;
}

// ---------------------------------------------------------------------------

static IOReturn alloc_buffers(engine *e) {
    IOUSBInterfaceInterface300 **intf = e->io->intf;
    size_t out_len = (size_t)e->io->max_out * OUT_XFER, fl = sizeof(IOUSBLowLatencyIsocFrame);
    const struct {
        size_t size;
        UInt32 type;
    } want[4] = {{out_len * OUT_SLOTS, kUSBLowLatencyWriteBuffer},
                 {fl * OUT_XFER * OUT_SLOTS, kUSBLowLatencyFrameListBuffer},
                 {(size_t)e->io->max_in * IN_SLOTS, kUSBLowLatencyReadBuffer},
                 {fl * IN_SLOTS, kUSBLowLatencyFrameListBuffer}};
    for (int i = 0; i < 4; i++) {
        IOReturn r = (*intf)->LowLatencyCreateBuffer(intf, &e->mem[i], want[i].size, want[i].type);
        if (r != kIOReturnSuccess) return r;
    }
    for (int i = 0; i < OUT_SLOTS; i++) {
        e->out[i] = (slot){.e = e, .buf = (uint8_t *)e->mem[0] + (size_t)i * out_len,
                           .fl = (IOUSBLowLatencyIsocFrame *)e->mem[1] + i * OUT_XFER};
        atomic_init(&e->out[i].frame, NO_FRAME);
    }
    for (int i = 0; i < IN_SLOTS; i++) {
        e->in[i] = (slot){.e = e, .is_in = 1, .buf = (uint8_t *)e->mem[2] + (size_t)i * e->io->max_in,
                          .fl = (IOUSBLowLatencyIsocFrame *)e->mem[3] + i};
        atomic_init(&e->in[i].frame, NO_FRAME);
    }
    return kIOReturnSuccess;
}

int ux1_ll_run(ux1_io *io, const ux1_format *fmt, const ux1_ll_opts *o, ux1_ll_result *res, char *err,
               size_t errlen) {
    mach_timebase_info(&tb);
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    IOUSBInterfaceInterface300 **intf = io->intf;
    *res = (ux1_ll_result){.min_out_lead_ms = INFINITY};
    engine *e = calloc(1, sizeof *e);
    if (!e || ux1_acct_init(&e->acct_in, o->frames) || ux1_acct_init(&e->acct_out, o->frames)) {
        snprintf(err, errlen, "out of memory");
        if (e) ux1_acct_free(&e->acct_in);
        free(e);
        return -1;
    }
    e->io = io, e->fmt = fmt, e->o = o, e->res = res;
    e->worst_in_ns = -INFINITY;
    atomic_init(&e->end, o->frames);

    const char *what = "cannot allocate shared buffers";
    CFRunLoopSourceRef src = NULL;
    IOReturn r = alloc_buffers(e);
    if (r == kIOReturnSuccess) {
        what = "cannot create the completion source";
        src = (*intf)->GetInterfaceAsyncEventSource(intf);
        if (!src) r = (*intf)->CreateInterfaceAsyncEventSource(intf, &src);
    }
    for (int i = 0; i < WARMUP_EDGES && r == kIOReturnSuccess; i++) {
        what = "cannot read the bus frame number";
        r = clock_edge(e);
        usleep(20000);
    }
    if (r == kIOReturnSuccess && e->clock.count < WARMUP_EDGES / 2) {
        what = "cannot follow the bus clock";
        r = kIOReturnTimeout;
    }
    if (r == kIOReturnSuccess) {
        CFRunLoopAddSource(CFRunLoopGetCurrent(), src, kCFRunLoopDefaultMode);
        ux1_clock_fit f = current_fit(e);
        e->f0 = f.frame0 + (uint64_t)ux1_clock_frames_since(&f, f.frame0, now_ns()) + LEAD_IN;
        res->start_frame = e->f0;
        what = "USB streaming failed";
        pump(e);
        r = e->fatal;
    }

    pthread_t th;
    int started = 0;
    if (r == kIOReturnSuccess) {
        started = pthread_create(&th, NULL, processing_thread, e) == 0;
        if (!started) what = "cannot start the processing thread", r = kIOReturnNoResources;
    }
    uint64_t next_edge = now_ns() + EDGE_EVERY_NS;
    int stalled = !o->stall_usb_ms;
    uint64_t last_pump = now_ns();
    while (r == kIOReturnSuccess) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.002, true);
        int64_t now = frame_now(e), end = (int64_t)atomic_load(&e->end);
        if (!stalled && now >= (int64_t)(o->frames / 2)) {
            usleep((useconds_t)o->stall_usb_ms * 1000);
            stalled = 1;
        }
        pump(e);
        uint64_t t = now_ns();
        res->worst_usb_gap_ms = fmax(res->worst_usb_gap_ms, (double)(t - last_pump) / 1e6);
        last_pump = t;
        if (now_ns() >= next_edge) {
            r = clock_edge(e);
            next_edge = now_ns() + EDGE_EVERY_NS;
        }
        if (e->fatal) r = e->fatal;
        // The last frames need a moment to complete; OUT transfers may run past the end.
        if (now >= end + 2 * OUT_XFER) break;
    }
    // Deliver completions that are already waiting before anything is aborted.
    while (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true) == kCFRunLoopRunHandledSource) {}

    atomic_store(&e->quit, 1);
    if (started) pthread_join(th, NULL);
    e->stopping = 1;
    if (e->pending > 0) {
        (*intf)->AbortPipe(intf, io->pipe_in);
        (*intf)->AbortPipe(intf, io->pipe_out);
        CFAbsoluteTime limit = CFAbsoluteTimeGetCurrent() + DRAIN_S;
        while (e->pending > 0 && CFAbsoluteTimeGetCurrent() < limit)
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
    }
    if (src) CFRunLoopRemoveSource(CFRunLoopGetCurrent(), src, kCFRunLoopDefaultMode);

    res->frames = atomic_load(&e->end);
    res->in = ux1_acct_count(&e->acct_in, res->frames);
    res->out = ux1_acct_count(&e->acct_out, res->frames);
    for (uint64_t n = 0; n < res->frames && !res->first_bad_known; n++)
        if (!ux1_acct_clean(&e->acct_in, n) || !ux1_acct_clean(&e->acct_out, n))
            res->first_bad_known = 1, res->first_bad = n;
    res->worst_in_ms = e->worst_in_ns / 1e6;
    res->clock_ppm = (e->clock.fit.ns_per_frame / 1e6 - 1) * 1e6;
    res->clock_scatter_us = e->clock.fit.rms_ns / 1e3;
    if (r != kIOReturnSuccess) snprintf(err, errlen, "%s: %s", what, ux1_io_strerror(r));

    if (e->pending > 0) {
        // The kernel may still write to these buffers: leak them rather than free them.
        if (r == kIOReturnSuccess) snprintf(err, errlen, "%d transfers did not finish", e->pending);
        return -1;
    }
    for (int i = 0; i < 4; i++)
        if (e->mem[i]) (*intf)->LowLatencyDestroyBuffer(intf, e->mem[i]);
    ux1_acct_free(&e->acct_in);
    ux1_acct_free(&e->acct_out);
    free(e);
    return r == kIOReturnSuccess ? 0 : -1;
}
