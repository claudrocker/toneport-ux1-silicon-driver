// Live monitoring path: gain, peak limiter, fades, runaway detection, and the
// test signal that finds a cable between output and input. Portable; the
// per-sample functions neither allocate nor lock.
#ifndef UX1_MONITOR_H
#define UX1_MONITOR_H

#include <stddef.h>
#include <stdint.h>

#define UX1_MON_CEILING_DBFS -6.0
#define UX1_MON_BLOCKS 100  // 10 ms blocks remembered: 1 s

typedef struct {
    double gain, ceiling;
    double reduction;     // limiter gain, 1 = inactive
    double recover;       // per-sample release coefficient
    uint32_t fade, fade_pos;
    int releasing, runaway;
    uint32_t block_len, block_pos;
    double block_peak;
    uint8_t hot[UX1_MON_BLOCKS];  // blocks whose peak reached the ceiling
    int hot_next, hot_count;
    double peak_in, peak_out;
} ux1_monitor;

void ux1_monitor_init(ux1_monitor *m, uint32_t rate, double gain_db);
double ux1_monitor_next(ux1_monitor *m, double x);  // one input sample -> one output sample
void ux1_monitor_release(ux1_monitor *m);           // start the 50 ms fade out
static inline int ux1_monitor_done(const ux1_monitor *m) { return m->releasing && m->fade_pos == 0; }

// ---------------------------------------------------------------------------
// Joins the input stream to the output stream: samples go in at their input
// position and come out `delay` samples later. Input that never came is silence.

#define UX1_LINE_LEN 8192  // samples; must exceed the longest delay plus a packet

typedef struct {
    float x[UX1_LINE_LEN];
    uint64_t end;    // one past the newest sample written
    uint64_t delay;
} ux1_delay_line;

void ux1_line_init(ux1_delay_line *l, uint64_t delay);
void ux1_line_put(ux1_delay_line *l, uint64_t pos, double v);
double ux1_line_get(const ux1_delay_line *l, uint64_t out_pos);

// ---------------------------------------------------------------------------
// Cable check: a fixed pseudo-random burst, found again by correlation.

#define UX1_PROBE_DBFS -50.0

static inline uint32_t ux1_probe_len(uint32_t rate) { return rate / 5; }  // 200 ms
void ux1_probe_fill(float *out, uint32_t len, uint32_t seed);

typedef struct {
    int found;
    int lag;          // samples, valid when found
    double gain_db;   // level returned relative to the level sent
    double score;     // correlation peak over its typical value
} ux1_probe_result;

// Looks for `burst` in `x`, starting at sample 0 with a delay of 0..max_lag.
// `x` must hold len + max_lag samples. Returns -1 when out of memory.
int ux1_probe_find(ux1_probe_result *r, const float *x, const float *burst, uint32_t len, int max_lag);

#endif
