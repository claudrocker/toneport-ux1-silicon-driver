// Loopback analysis on a captured mono signal: click arrival delays and
// returned-tone measurements. Portable: no OS dependencies.
#ifndef UX1_LATENCY_H
#define UX1_LATENCY_H

#include "ux1_signal.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int sent;       // clicks whose onset lies inside the capture
    int detected;   // clicks paired with an arrival
    int stray;      // arrivals that match no click
    double min, median, max;  // delays in frames; valid when detected > 0
    double delays[UX1_MAX_CLICKS];  // the `detected` delays, sorted
    double floor_rms, peak, threshold;  // DC-blocked signal, full scale = 1
    int signal_found;
} ux1_latency;

// `x` holds `n` captured samples (full scale = 1) counted from the start of the
// IN stream; `onsets` are sent click positions counted from the start of OUT.
void ux1_latency_measure(ux1_latency *r, const float *x, size_t n, uint32_t rate, const uint64_t *onsets, int count);

typedef struct {
    double floor_dbfs;           // RMS before the tone starts
    double peak_dbfs, rms_dbfs;  // while the tone plays
    double hz;                   // 0 when there are too few cycles
    int signal_found;            // RMS at least 20 dB above the floor
} ux1_tone_result;

// `lead` is the number of silent frames sent before the tone.
void ux1_tone_measure(ux1_tone_result *r, const float *x, size_t n, uint32_t rate, uint64_t lead);

#endif
