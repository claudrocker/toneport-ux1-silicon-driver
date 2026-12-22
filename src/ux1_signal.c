#include "ux1_signal.h"

#include <math.h>
#include <string.h>

double ux1_level_amplitude(double dbfs) { return floor(pow(10.0, dbfs / 20.0) * 32768.0) / 32768.0; }

void ux1_tone_init(ux1_tone *t, double hz, uint32_t rate, double amp) {
    t->phase = 0;
    t->step = hz / rate;
    t->amp = amp;
}

double ux1_tone_next(ux1_tone *t) {
    double v = t->amp * sin(2.0 * M_PI * t->phase);
    t->phase += t->step;
    if (t->phase >= 1.0) t->phase -= 1.0;
    return v;
}

uint32_t ux1_click_period(uint32_t rate) { return rate / 4; }
uint32_t ux1_click_width(uint32_t rate) { return rate / 1000; }

void ux1_clicks_init(ux1_clicks *c, uint32_t rate, double amp) {
    memset(c, 0, sizeof *c);
    c->period = ux1_click_period(rate);
    c->width = ux1_click_width(rate);
    c->amp = amp;
}

double ux1_clicks_next(ux1_clicks *c) {
    uint64_t pos = c->pos++;
    if (pos < c->period) return 0;
    uint32_t k = (uint32_t)(pos % c->period);
    if (k == 0 && c->count < UX1_MAX_CLICKS) c->onsets[c->count++] = pos;
    if (k >= c->width) return 0;
    return c->amp * 0.5 * (1.0 - cos(2.0 * M_PI * k / c->width));
}

void ux1_env_init(ux1_env *e, uint32_t rate, uint64_t start, uint64_t total) {
    memset(e, 0, sizeof *e);
    e->start = start;
    e->total = total;
    e->fade = (rate + 49) / 50;  // 20 ms, rounded up
}

void ux1_env_release(ux1_env *e) {
    if (e->releasing) return;
    e->releasing = 1;
    e->release_pos = e->pos;
}

int ux1_env_done(const ux1_env *e) {
    return e->pos >= e->total || (e->releasing && e->pos > e->release_pos + e->fade);
}

// 0 at x = 0, 1 at x >= n.
static double ramp(uint64_t x, uint64_t n) { return x >= n ? 1.0 : 0.5 * (1.0 - cos(M_PI * (double)x / (double)n)); }

double ux1_env_next(ux1_env *e) {
    if (ux1_env_done(e)) return 0;
    uint64_t pos = e->pos++;
    if (pos < e->start) return 0;
    double g = ramp(pos - e->start, e->fade) * ramp(e->total - 1 - pos, e->fade);
    if (e->releasing) g *= ramp(e->release_pos + e->fade - pos, e->fade);
    return g;
}

static void put_sample(uint8_t *p, double v, int bytes) {
    double fs = bytes == 3 ? 8388608.0 : 32768.0;
    double s = v * fs;
    if (s > fs - 1) s = fs - 1;
    if (s < -fs) s = -fs;
    uint32_t u = (uint32_t)(int32_t)lrint(s);
    for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(u >> (8 * i));
}

void ux1_encode_frame(uint8_t *out, double left, double right, int bytes_per_sample) {
    put_sample(out, left, bytes_per_sample);
    put_sample(out + bytes_per_sample, right, bytes_per_sample);
}
