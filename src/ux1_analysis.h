// Online capture analysis: packet accounting, frame reassembly, levels and
// dominant-frequency estimation. Portable: no OS dependencies.
#ifndef UX1_ANALYSIS_H
#define UX1_ANALYSIS_H

#include "ux1_format.h"

#include <stddef.h>
#include <stdint.h>

#define UX1_HIST_MAX 32

// Per-channel zero-crossing frequency estimator (DC-blocked, with hysteresis).
typedef struct {
    double x_prev, y_prev;  // DC-blocking high-pass state
    int primed;
    double peak;            // running max |y|
    int armed;              // signal went below -threshold since the last crossing
    uint64_t n;             // samples seen
    uint64_t crossings;
    double t_first, t_last; // interpolated sample times of first/last crossing
} ux1_freq_est;

typedef void (*ux1_frames_cb)(void *ctx, const uint8_t *frames, size_t bytes);

typedef struct {
    const ux1_format *fmt;

    uint64_t packets;         // every packet seen, failed ones included
    uint64_t empty_packets;
    uint64_t failed_packets;
    uint64_t audio_bytes;     // bytes in non-failed packets
    uint32_t min_size, max_size;
    struct {
        uint32_t size;
        uint64_t count;
    } hist[UX1_HIST_MAX];
    int hist_len;
    uint64_t hist_other;      // packets whose size did not fit the histogram

    uint8_t carry[8];         // partial frame waiting for the next packet
    int carry_len;
    uint64_t frames;

    double peak[UX1_CHANNELS];   // max |sample|, raw units
    double sumsq[UX1_CHANNELS];
    ux1_freq_est fe[UX1_CHANNELS];
} ux1_analysis;

void ux1_analysis_init(ux1_analysis *a, const ux1_format *fmt);

// Feeds one isochronous packet. Whole frames (rejoined across packet
// boundaries) are analyzed and passed to `cb` when it is not NULL.
void ux1_analysis_packet(ux1_analysis *a, const uint8_t *data, size_t len, int failed, ux1_frames_cb cb,
                         void *ctx);

// Bytes currently held that do not form a whole frame.
static inline int ux1_analysis_leftover(const ux1_analysis *a) { return a->carry_len; }

double ux1_analysis_peak_dbfs(const ux1_analysis *a, int ch);
double ux1_analysis_rms_dbfs(const ux1_analysis *a, int ch);

// Dominant frequency in Hz at the assumed rate, or 0 when there are too few crossings.
double ux1_analysis_freq(const ux1_analysis *a, int ch);

// Standalone estimator API (used by the analysis and by tests).
void ux1_freq_init(ux1_freq_est *e);
void ux1_freq_push(ux1_freq_est *e, double x);
double ux1_freq_hz(const ux1_freq_est *e, double rate);

// 20*log10(ratio), or -INFINITY for 0.
double ux1_dbfs(double ratio);

// Exit statuses shared by the capture tools.
enum {
    UX1_EXIT_OK = 0,
    UX1_EXIT_ERROR = 1,
    UX1_EXIT_NOT_FOUND = 2,
    UX1_EXIT_BUSY = 4,
    UX1_EXIT_NO_AUDIO = 5,
    UX1_EXIT_NO_LOOPBACK = 6
};

// Outcome of a capture that reached streaming: error wins, then "no audio
// data" when no IN packet carried any byte, else success.
int ux1_capture_exit_status(int had_error, uint64_t audio_bytes);

#endif
