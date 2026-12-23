// Low-latency full-duplex streaming on explicit USB bus frames through IOKit.
// Transfers are queued well ahead; a real-time thread reads each input packet
// from, and writes each output packet into, buffers shared with the kernel.
#ifndef UX1_LOWLAT_H
#define UX1_LOWLAT_H

#include "ux1_format.h"
#include "ux1_frames.h"
#include "ux1_iokit.h"

#include <stddef.h>
#include <stdint.h>

// One bus frame of work. Input of frame `in_frame` arrived host-delay frames
// before `out_frame` goes out. All frame indexes count from the common start.
typedef struct {
    uint64_t in_frame, out_frame;
    const uint8_t *in;  // NULL when the packet was lost or late
    int in_count;       // samples per channel, -1 when `in` is NULL
    uint8_t *out;       // always valid; starts as silence
    int out_count;
} ux1_ll_frame;

// Runs on the real-time thread: must not allocate, lock, log or do I/O.
// Returning nonzero makes `out_frame` the last frame of the run.
typedef int (*ux1_ll_process_fn)(void *ctx, const ux1_ll_frame *f);

// Every received packet, in frame order, on the USB thread. For recording.
typedef void (*ux1_ll_capture_fn)(void *ctx, uint64_t frame, const uint8_t *data, size_t len);

typedef struct {
    int period_ms, safety_ms;
    uint64_t frames;  // length of the run in bus frames
    ux1_ll_process_fn process;
    ux1_ll_capture_fn capture;  // may be NULL
    void *ctx;
    // Fault injection, to prove that faults are detected: pause that thread
    // once for this long, in the middle of the run.
    int stall_processing_ms, stall_usb_ms;
} ux1_ll_opts;

typedef struct {
    uint64_t start_frame;  // bus frame number of frame 0
    uint64_t frames;       // frames accounted for
    ux1_acct_totals in, out;
    int first_bad_known;
    uint64_t first_bad;       // first frame that failed, was missed or was late
    double worst_wake_ms;     // processing thread woke this much after it asked
    double worst_usb_gap_ms;  // longest time the USB thread went without refilling the queues
    double worst_in_ms;       // input packet arrival relative to the end of its frame
    double min_out_lead_ms;   // from the end of an output write to the start of its frame
    double clock_ppm, clock_scatter_us;
    int realtime;             // the real-time policy was accepted
} ux1_ll_result;

static inline int ux1_ll_host_delay_ms(const ux1_ll_opts *o) { return o->period_ms + o->safety_ms; }

// Streams at the session's current alternate setting. Stops both pipes and
// waits for every transfer before returning. Returns 0, or -1 with `err` set.
int ux1_ll_run(ux1_io *io, const ux1_format *fmt, const ux1_ll_opts *o, ux1_ll_result *res, char *err,
               size_t errlen);

#endif
