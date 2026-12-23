#include "ux1_monitor.h"

#include "ux1_signal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RELEASE_S 0.1
#define HOT_LEVEL 0.98
#define HOT_LIMIT 50  // more than 500 ms of the last second

void ux1_monitor_init(ux1_monitor *m, uint32_t rate, double gain_db) {
    memset(m, 0, sizeof *m);
    m->gain = pow(10.0, gain_db / 20.0);
    m->ceiling = ux1_level_amplitude(UX1_MON_CEILING_DBFS);
    m->reduction = 1.0;
    m->recover = 1.0 - exp(-1.0 / (RELEASE_S * rate));
    m->fade = rate / 20;
    m->block_len = rate / 100;
}

void ux1_monitor_release(ux1_monitor *m) { m->releasing = 1; }

static void end_block(ux1_monitor *m) {
    uint8_t hot = m->block_peak >= m->ceiling * HOT_LEVEL;
    m->hot_count += hot - m->hot[m->hot_next];
    m->hot[m->hot_next] = hot;
    m->hot_next = (m->hot_next + 1) % UX1_MON_BLOCKS;
    m->block_pos = 0;
    m->block_peak = 0;
    if (m->hot_count > HOT_LIMIT) {
        m->runaway = 1;
        m->releasing = 1;
    }
}

double ux1_monitor_next(ux1_monitor *m, double x) {
    if (fabs(x) > m->peak_in) m->peak_in = fabs(x);
    double y = x * m->gain;

    m->reduction += (1.0 - m->reduction) * m->recover;
    if (fabs(y) * m->reduction > m->ceiling) m->reduction = m->ceiling / fabs(y);
    y *= m->reduction;
    if (y > m->ceiling) y = m->ceiling;
    if (y < -m->ceiling) y = -m->ceiling;

    if (fabs(y) > m->block_peak) m->block_peak = fabs(y);
    if (++m->block_pos == m->block_len) end_block(m);

    if (m->releasing) {
        if (m->fade_pos > 0) m->fade_pos--;
    } else if (m->fade_pos < m->fade) {
        m->fade_pos++;
    }
    if (m->fade_pos < m->fade) y *= 0.5 * (1.0 - cos(M_PI * m->fade_pos / m->fade));
    if (fabs(y) > m->peak_out) m->peak_out = fabs(y);
    return y;
}

// ---------------------------------------------------------------------------

void ux1_line_init(ux1_delay_line *l, uint64_t delay) {
    memset(l, 0, sizeof *l);
    l->delay = delay;
}

void ux1_line_put(ux1_delay_line *l, uint64_t pos, double v) {
    // Blank whatever was skipped, so that old audio cannot come round again.
    if (pos > l->end && pos - l->end > UX1_LINE_LEN) l->end = pos - UX1_LINE_LEN;
    for (; l->end < pos; l->end++) l->x[l->end % UX1_LINE_LEN] = 0;
    l->x[pos % UX1_LINE_LEN] = (float)v;
    if (pos >= l->end) l->end = pos + 1;
}

double ux1_line_get(const ux1_delay_line *l, uint64_t out_pos) {
    if (out_pos < l->delay) return 0;
    uint64_t pos = out_pos - l->delay;
    return pos < l->end && l->end - pos <= UX1_LINE_LEN ? l->x[pos % UX1_LINE_LEN] : 0;
}

// ---------------------------------------------------------------------------

#define PROBE_SCORE 7.0       // chance alone reaches about 3.5 over 1000 lags
#define PROBE_MIN_GAIN -30.0  // weaker returns look like crosstalk; the volume knob can hide a cable this way

void ux1_probe_fill(float *out, uint32_t len, uint32_t seed) {
    float a = (float)ux1_level_amplitude(UX1_PROBE_DBFS);
    uint32_t s = seed ? seed : 1;
    for (uint32_t i = 0; i < len; i++) {
        s ^= s << 13, s ^= s >> 17, s ^= s << 5;  // xorshift32
        out[i] = s & 0x10000 ? a : -a;
    }
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int ux1_probe_find(ux1_probe_result *r, const float *x, const float *burst, uint32_t len, int max_lag) {
    memset(r, 0, sizeof *r);
    r->gain_db = -INFINITY;
    double *corr = malloc((size_t)(max_lag + 1) * sizeof *corr);
    if (!corr) return -1;
    double energy = 0, best = 0;
    for (uint32_t i = 0; i < len; i++) energy += (double)burst[i] * burst[i];
    for (int lag = 0; lag <= max_lag; lag++) {
        double c = 0;
        for (uint32_t i = 0; i < len; i++) c += (double)burst[i] * x[(uint32_t)lag + i];
        corr[lag] = fabs(c);
        if (corr[lag] > best) best = corr[lag], r->lag = lag;
    }
    qsort(corr, (size_t)max_lag + 1, sizeof *corr, cmp_double);
    double sigma = corr[max_lag / 2] / 0.6745;  // median of |normal|
    free(corr);
    if (best <= 0 || energy <= 0) return 0;
    r->score = sigma > 0 ? best / sigma : INFINITY;
    r->gain_db = 20.0 * log10(best / energy);
    r->found = r->score >= PROBE_SCORE && r->gain_db >= PROBE_MIN_GAIN;
    return 0;
}
