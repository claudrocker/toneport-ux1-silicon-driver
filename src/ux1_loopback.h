// Loopback measurement for low-latency runs: a signal of clicks, tone and
// clicks again, and the evaluation of what came back. Portable.
#ifndef UX1_LOOPBACK_H
#define UX1_LOOPBACK_H

#include "ux1_dropout.h"
#include "ux1_latency.h"

#include <stddef.h>
#include <stdint.h>

#define UX1_LOOP_MIN_SECONDS 4

typedef struct {
    uint32_t rate;
    size_t len;                // samples per channel
    float *samples;            // the same on both channels
    size_t tone_start, tone_end;
    size_t part2;              // start of the second click segment
    uint64_t onsets1[8], onsets2[8];  // click positions; onsets2 counts from part2
    int clicks1, clicks2;
} ux1_loop_signal;

int ux1_loop_render(ux1_loop_signal *s, uint32_t rate, int seconds, double level_dbfs);  // -1: no memory
void ux1_loop_free(ux1_loop_signal *s);

typedef struct {
    int signal_found;
    int sent, detected, stray;
    double min, median, max;   // click delay in samples, over both segments
    double shift;              // median of the second segment minus the first
    int tone_ok;               // the tone came back at a plausible level
    int dropouts;
    double first_dropout_s;    // time in the run
    double peak, floor_rms;    // full scale = 1
} ux1_loop_result;

// `x` is the captured channel, at the same sample positions as the signal.
int ux1_loop_evaluate(ux1_loop_result *r, const ux1_loop_signal *s, const float *x);  // -1: no memory

// NULL when the audio shows no fault, else the reason.
const char *ux1_loop_fault(const ux1_loop_result *r);

#endif
