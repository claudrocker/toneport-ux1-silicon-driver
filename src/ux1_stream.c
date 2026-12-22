#include "ux1_stream.h"

#include "ux1_session_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EP_IN 0x82
#define EP_OUT 0x01
#define XFER_TIMEOUT_MS 1000
#define SUBMIT_TRIES 4
#define STALL_SECONDS 5.0

// Completion times of one direction. The host controller can skip bus frames
// when a queue runs dry without failing any packet; that shows up as lag here.
typedef struct {
    double t_first, t_last;
    uint64_t after_first;  // packets completed after the first transfer
    int started;
} progress;

typedef struct stream_state {
    const ux1_format *fmt;
    ux1_stream_opts opt;  // copy with defaults filled in
    const ux1_stream_opts *opts;
    ux1_stream_result *res;
    uint64_t target_packets;
    int stopping;
    int in_flight;
    int error;
    char err[160];
    ux1_out_pacer pacer;
    int out_max;
    int out_in_flight;
    int out_ended;             // the out_fill source is finished
    uint64_t out_queued;       // packets handed to the bus from out_fill
    progress in_prog, out_prog;
} stream_state;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static void fail(stream_state *st, const char *what, int rc) {
    if (!st->error) {
        st->error = 1;
        snprintf(st->err, sizeof st->err, "%s: %s", what, libusb_strerror(rc));
    }
    st->stopping = 1;
}

static void note_progress(progress *p, int packets) {
    double t = now_s();
    if (!p->started) {
        p->started = 1;
        p->t_first = t;
    } else {
        p->after_first += (uint64_t)packets;
    }
    p->t_last = t;
}

static double slip_ms(const progress *p) { return (p->t_last - p->t_first) * 1000.0 - (double)p->after_first; }

// Fills an OUT transfer from the source. Packets are packed back to back.
// Returns the number of packets to send; 0 when the source has ended.
static int fill_out_audio(stream_state *st, struct libusb_transfer *x) {
    int fb = ux1_frame_bytes(st->fmt), total = 0, n = 0;
    int cap = st->opts->pkts_per_xfer;
    while (n < cap && !st->out_ended) {
        if (st->out_queued >= st->target_packets) {
            st->out_ended = 1;
            break;
        }
        int frames = ux1_out_pacer_next(&st->pacer);
        if (frames * fb > st->out_max) frames = st->out_max / fb;
        int got = st->opts->out_fill(st->opts->ctx, x->buffer + total, frames);
        if (got < frames) {
            st->out_ended = 1;
            if (got <= 0) break;
            memset(x->buffer + total + got * fb, 0, (size_t)((frames - got) * fb));
        }
        x->iso_packet_desc[n++].length = (unsigned)(frames * fb);
        total += frames * fb;
        st->out_queued++;
    }
    x->num_iso_packets = n;
    x->length = total;
    return n;
}

static void fill_out_lengths(stream_state *st, struct libusb_transfer *x) {
    int fb = ux1_frame_bytes(st->fmt), total = 0;
    for (int i = 0; i < x->num_iso_packets; i++) {
        int len = ux1_out_pacer_next(&st->pacer) * fb;
        if (len > st->out_max) len = st->out_max;
        x->iso_packet_desc[i].length = (unsigned)len;
        total += len;
    }
    x->length = total;
}

static int is_out(const struct libusb_transfer *x) { return x->endpoint == EP_OUT; }

// Submits a transfer, or retires it when its direction has nothing left to do.
static void submit(stream_state *st, struct libusb_transfer *x, const char *what) {
    if (st->stopping) return;
    if (is_out(x)) {
        if (!st->opts->out_fill) fill_out_lengths(st, x);
        else if (fill_out_audio(st, x) == 0) return;
    } else if (st->res->in_packets >= st->target_packets) {
        return;
    }
    // With short queues macOS now and then rejects a submission (seen as
    // LIBUSB_ERROR_OTHER). libusb picks a later bus frame on every call, so
    // trying again costs some bus time, which the slip shows, not the run.
    int rc = libusb_submit_transfer(x);
    for (int i = 1; rc == LIBUSB_ERROR_OTHER && i < SUBMIT_TRIES; i++) {
        st->res->submit_retries++;
        rc = libusb_submit_transfer(x);
    }
    if (rc != 0) {
        fail(st, what, rc);
        return;
    }
    st->in_flight++;
    if (is_out(x)) st->out_in_flight++;
}

// Bookkeeping for a completed transfer, before it is possibly resubmitted.
static void retire(stream_state *st, const struct libusb_transfer *x) {
    st->in_flight--;
    if (is_out(x)) st->out_in_flight--;
}

// With an out_fill source the run ends once its queued audio has played and
// the capture (if any) has covered the requested time or was interrupted.
static void check_finished(stream_state *st) {
    int in_done = st->opts->no_capture || st->res->in_packets >= st->target_packets;
    if (!st->opts->out_fill) {
        if (in_done) st->stopping = 1;
        return;
    }
    int cut = st->opts->interrupted && *st->opts->interrupted;
    if (st->out_ended && st->out_in_flight == 0 && (in_done || cut)) st->stopping = 1;
}

static void LIBUSB_CALL in_done(struct libusb_transfer *x) {
    stream_state *st = x->user_data;
    retire(st, x);
    if (x->status == LIBUSB_TRANSFER_CANCELLED) return;
    if (x->status == LIBUSB_TRANSFER_NO_DEVICE) {
        fail(st, "device disconnected", LIBUSB_ERROR_NO_DEVICE);
        return;
    }
    if (st->res->in_packets < st->target_packets) note_progress(&st->in_prog, x->num_iso_packets);
    int whole_failed = x->status != LIBUSB_TRANSFER_COMPLETED;
    for (int i = 0; i < x->num_iso_packets && st->res->in_packets < st->target_packets; i++) {
        struct libusb_iso_packet_descriptor *d = &x->iso_packet_desc[i];
        int failed = whole_failed || d->status != LIBUSB_TRANSFER_COMPLETED;
        const uint8_t *p = libusb_get_iso_packet_buffer_simple(x, (unsigned)i);
        st->opts->on_packet(st->opts->ctx, p, failed ? 0 : d->actual_length, failed);
        st->res->in_packets++;
    }
    check_finished(st);
    submit(st, x, "resubmit failed");
}

static void LIBUSB_CALL out_done(struct libusb_transfer *x) {
    stream_state *st = x->user_data;
    retire(st, x);
    if (x->status == LIBUSB_TRANSFER_CANCELLED) return;
    if (x->status == LIBUSB_TRANSFER_NO_DEVICE) {
        fail(st, "device disconnected", LIBUSB_ERROR_NO_DEVICE);
        return;
    }
    note_progress(&st->out_prog, x->num_iso_packets);
    for (int i = 0; i < x->num_iso_packets; i++) {
        st->res->out_packets++;
        if (x->status != LIBUSB_TRANSFER_COMPLETED || x->iso_packet_desc[i].status != LIBUSB_TRANSFER_COMPLETED)
            st->res->out_failed++;
        else
            st->res->out_frames += x->iso_packet_desc[i].length / (unsigned)ux1_frame_bytes(st->fmt);
    }
    submit(st, x, "resubmit failed");
    check_finished(st);
}

static struct libusb_transfer *make_xfer(ux1_session *s, stream_state *st, unsigned char ep, int max_packet,
                                         libusb_transfer_cb_fn cb) {
    int pkts = st->opts->pkts_per_xfer;
    struct libusb_transfer *x = libusb_alloc_transfer(pkts);
    if (!x) return NULL;
    unsigned char *buf = calloc((size_t)pkts, (size_t)max_packet);  // zeros = silence for OUT
    if (!buf) {
        libusb_free_transfer(x);
        return NULL;
    }
    libusb_fill_iso_transfer(x, s->h, ep, buf, pkts * max_packet, pkts, cb, st, XFER_TIMEOUT_MS);
    libusb_set_iso_packet_lengths(x, (unsigned)max_packet);
    x->flags = LIBUSB_TRANSFER_FREE_BUFFER;
    return x;
}

int ux1_stream_run(ux1_session *s, const ux1_format *fmt, const ux1_stream_opts *user_opts, ux1_stream_result *res,
                   char *err, size_t errlen) {
    memset(res, 0, sizeof *res);
    int want_in = !user_opts->no_capture, want_out = user_opts->duplex || user_opts->out_fill;
    if (user_opts->num_xfers < 0 || user_opts->num_xfers > UX1_MAX_XFERS || user_opts->pkts_per_xfer < 0 ||
        user_opts->pkts_per_xfer > UX1_MAX_PKTS_PER_XFER || (!want_in && !user_opts->out_fill)) {
        snprintf(err, errlen, "invalid stream options");
        return -1;
    }
    // Heap-allocated: if cancellation does not drain in time, late callbacks
    // may still reference it, so it is then intentionally not freed.
    stream_state *stp = calloc(1, sizeof *stp);
    if (!stp) {
        snprintf(err, errlen, "out of memory");
        return -1;
    }
    stp->fmt = fmt;
    stp->opt = *user_opts;
    if (stp->opt.num_xfers == 0) stp->opt.num_xfers = UX1_DEFAULT_XFERS;
    if (stp->opt.pkts_per_xfer == 0) stp->opt.pkts_per_xfer = UX1_DEFAULT_PKTS_PER_XFER;
    const ux1_stream_opts *opts = stp->opts = &stp->opt;
    stp->res = res;
    stp->target_packets = (uint64_t)(opts->seconds * 1000.0 + 0.5);
    ux1_out_pacer_init(&stp->pacer, fmt->rate);

    res->in_max_packet = ux1_session_max_packet(s, fmt->alt, EP_IN);
    res->out_max_packet = ux1_session_max_packet(s, fmt->alt, EP_OUT);
    stp->out_max = res->out_max_packet;
    if ((want_in && res->in_max_packet <= 0) || (want_out && res->out_max_packet <= 0)) {
        snprintf(err, errlen, "alternate setting %d has no usable max packet size", fmt->alt);
        free(stp);
        return -1;
    }

    struct libusb_transfer *xfers[2 * UX1_MAX_XFERS] = {0};
    int nx = 0;
    for (int i = 0; i < opts->num_xfers; i++) {
        if (want_in) {
            xfers[nx] = make_xfer(s, stp, EP_IN, res->in_max_packet, in_done);
            if (!xfers[nx++]) goto oom;
        }
        if (want_out) {
            xfers[nx] = make_xfer(s, stp, EP_OUT, res->out_max_packet, out_done);
            if (!xfers[nx++]) goto oom;
        }
    }

    double t0 = now_s();
    for (int i = 0; i < nx; i++) submit(stp, xfers[i], "submit failed");

    while (!stp->stopping) {
        struct timeval tv = {0, 100000};
        int rc = libusb_handle_events_timeout_completed(s->ctx, &tv, NULL);
        if (rc != 0 && rc != LIBUSB_ERROR_INTERRUPTED) fail(stp, "event handling failed", rc);
        if (opts->interrupted && *opts->interrupted) {
            res->interrupted = 1;
            if (opts->out_fill) check_finished(stp);  // the source fades out first
            else stp->stopping = 1;
        }
        // Not a fixed deadline: a queue that underruns takes longer than `seconds`.
        double last = stp->in_prog.t_last > stp->out_prog.t_last ? stp->in_prog.t_last : stp->out_prog.t_last;
        if (now_s() - (last > t0 ? last : t0) > STALL_SECONDS) {
            if (!stp->error) snprintf(stp->err, sizeof stp->err, "stream stalled: no transfer completed for 5 s");
            stp->error = 1;
            stp->stopping = 1;
        }
    }

    // Cancel everything still queued and drain the completions.
    for (int i = 0; i < nx; i++) libusb_cancel_transfer(xfers[i]);
    double drain_deadline = now_s() + 2.0;
    while (stp->in_flight > 0 && now_s() < drain_deadline) {
        struct timeval tv = {0, 100000};
        libusb_handle_events_timeout_completed(s->ctx, &tv, NULL);
    }
    res->wall_seconds = now_s() - t0;
    res->in_slip_ms = slip_ms(&stp->in_prog);
    res->out_slip_ms = slip_ms(&stp->out_prog);
    if (stp->in_flight > 0 && !stp->error) {
        stp->error = 1;
        snprintf(stp->err, sizeof stp->err, "%d transfers did not finish cancelling", stp->in_flight);
    }
    int failed = stp->error;
    if (failed) snprintf(err, errlen, "%s", stp->err);
    if (stp->in_flight == 0) {
        for (int i = 0; i < nx; i++) libusb_free_transfer(xfers[i]);
        free(stp);
    }  // otherwise leaked on purpose: pending callbacks may still use them
    return failed ? -1 : 0;

oom:
    for (int i = 0; i < nx; i++)
        if (xfers[i]) libusb_free_transfer(xfers[i]);
    snprintf(err, errlen, "out of memory allocating transfers");
    free(stp);
    return -1;
}
