// Bus-frame arithmetic for low-latency streaming: frame-indexed pacing,
// per-frame accounting and the bus clock fit. Portable: no OS dependencies.
// Frame indexes count 1 ms bus frames from the common start of both streams.
#ifndef UX1_FRAMES_H
#define UX1_FRAMES_H

#include <stdatomic.h>
#include <stdint.h>

// First sample (per channel) of frame `n`. Derived from the absolute index, so
// a missed frame cannot shift the audio of later frames.
static inline uint64_t ux1_frame_pos(uint32_t rate, uint64_t n) { return n * rate / 1000; }
static inline int ux1_frame_len(uint32_t rate, uint64_t n) {
    return (int)(ux1_frame_pos(rate, n + 1) - ux1_frame_pos(rate, n));
}

// Sample positions of IN packets. The device picks its own 44/45 pattern, so
// positions follow the actual sizes, and are re-anchored to the frame index
// after a lost packet (which can be off by one sample).
typedef struct {
    uint32_t rate;
    uint64_t pos;
    int64_t offset;  // device position minus nominal position
} ux1_in_anchor;

void ux1_in_anchor_init(ux1_in_anchor *a, uint32_t rate);
// Returns the first sample position of frame `n` and moves on to n + 1. Call it
// for every frame in order; `count` is the samples received, or -1 if lost.
uint64_t ux1_in_anchor_next(ux1_in_anchor *a, uint64_t n, int count);

// Blank pattern for receive buffers: whole stereo frames at (minimum, minimum
// + 1), which no real signal holds. Used to see how much of a buffer a packet
// has overwritten.
void ux1_blank_fill(uint8_t *buf, int bytes, int bytes_per_sample);
int ux1_blank_used(const uint8_t *buf, int bytes, int bytes_per_sample);  // bytes up to the last written frame

// ---------------------------------------------------------------------------
// Accounting: one flag byte per frame of the run, safe to update from two threads.

enum { UX1_FR_DONE = 1, UX1_FR_FAILED = 2, UX1_FR_LATE = 4 };

typedef struct {
    uint64_t frames;  // length of the run; marks beyond it are ignored
    _Atomic uint8_t *flags;
} ux1_acct;

// `late` frames are part of `transferred`; the other three add up to the run.
typedef struct {
    uint64_t transferred, failed, missed, late;
} ux1_acct_totals;

int ux1_acct_init(ux1_acct *a, uint64_t frames);  // 0, or -1 when out of memory
void ux1_acct_free(ux1_acct *a);
void ux1_acct_mark(ux1_acct *a, uint64_t n, uint8_t flag);
int ux1_acct_has(const ux1_acct *a, uint64_t n, uint8_t flag);
int ux1_acct_clean(const ux1_acct *a, uint64_t n);  // transferred, on time
// Counts the first `frames` frames of the run. Unmarked frames are missed.
ux1_acct_totals ux1_acct_count(const ux1_acct *a, uint64_t frames);

// ---------------------------------------------------------------------------
// Clock fit: host time (ns) of bus frame starts, from noisy (frame, time) pairs.

#define UX1_CLOCK_PAIRS 128

typedef struct {
    uint64_t frame0, host0;  // reference point
    double offset_ns;        // host time of frame0, relative to host0
    double ns_per_frame;
    double rms_ns;           // scatter of the pairs that were kept
} ux1_clock_fit;

typedef struct {
    uint64_t frame[UX1_CLOCK_PAIRS], host[UX1_CLOCK_PAIRS];
    int count, next;
    ux1_clock_fit fit;  // valid once count > 0
} ux1_clock;

void ux1_clock_init(ux1_clock *c);
void ux1_clock_push(ux1_clock *c, uint64_t frame, uint64_t host_ns);  // updates `fit`

// Host time (ns) at which a bus frame starts, and the (fractional) frame at a host time.
uint64_t ux1_clock_host(const ux1_clock_fit *f, uint64_t frame);
double ux1_clock_frames_since(const ux1_clock_fit *f, uint64_t frame, uint64_t host_ns);

#endif
