#include "ux1_analysis.h"

#include <math.h>
#include <string.h>

#define DC_BLOCK_R 0.995       // one-pole high-pass, ~35 Hz corner at 44.1 kHz
#define HYSTERESIS 0.10        // fraction of running peak

double ux1_dbfs(double ratio) { return ratio > 0 ? 20.0 * log10(ratio) : -INFINITY; }

// ---------------------------------------------------------------------------
// Frequency estimator

void ux1_freq_init(ux1_freq_est *e) { memset(e, 0, sizeof *e); }

void ux1_freq_push(ux1_freq_est *e, double x) {
    if (!e->primed) {  // start the filter at the first sample to avoid a step
        e->x_prev = x;
        e->primed = 1;
    }
    double y = x - e->x_prev + DC_BLOCK_R * e->y_prev;
    double y_prev = e->y_prev;
    e->x_prev = x;
    e->y_prev = y;

    double ay = fabs(y);
    if (ay > e->peak) e->peak = ay;
    double thr = HYSTERESIS * e->peak;

    if (y < -thr) e->armed = 1;
    if (e->armed && e->n > 0 && y_prev < 0 && y >= 0 && thr > 0) {
        double t = (double)(e->n - 1) + (-y_prev) / (y - y_prev);  // linear interpolation
        if (e->crossings == 0) e->t_first = t;
        e->t_last = t;
        e->crossings++;
        e->armed = 0;
    }
    e->n++;
}

double ux1_freq_hz(const ux1_freq_est *e, double rate) {
    if (e->crossings < 3 || e->t_last <= e->t_first) return 0;
    return (double)(e->crossings - 1) * rate / (e->t_last - e->t_first);
}

// ---------------------------------------------------------------------------
// Packet analysis

void ux1_analysis_init(ux1_analysis *a, const ux1_format *fmt) {
    memset(a, 0, sizeof *a);
    a->fmt = fmt;
    a->min_size = UINT32_MAX;
    for (int c = 0; c < UX1_CHANNELS; c++) ux1_freq_init(&a->fe[c]);
}

static void count_size(ux1_analysis *a, uint32_t size) {
    if (size < a->min_size) a->min_size = size;
    if (size > a->max_size) a->max_size = size;
    for (int i = 0; i < a->hist_len; i++)
        if (a->hist[i].size == size) {
            a->hist[i].count++;
            return;
        }
    if (a->hist_len < UX1_HIST_MAX) {
        a->hist[a->hist_len].size = size;
        a->hist[a->hist_len].count = 1;
        a->hist_len++;
    } else {
        a->hist_other++;
    }
}

// Analyzes `bytes` (a multiple of the frame size) and forwards them.
static void consume_frames(ux1_analysis *a, const uint8_t *p, size_t bytes, ux1_frames_cb cb, void *ctx) {
    int bps = a->fmt->bytes_per_sample;
    size_t fb = (size_t)ux1_frame_bytes(a->fmt);
    for (size_t off = 0; off < bytes; off += fb) {
        for (int c = 0; c < UX1_CHANNELS; c++) {
            double s = ux1_decode_sample(p + off + (size_t)c * (size_t)bps, bps);
            double as = fabs(s);
            if (as > a->peak[c]) a->peak[c] = as;
            a->sumsq[c] += s * s;
            ux1_freq_push(&a->fe[c], s);
        }
    }
    a->frames += bytes / fb;
    if (cb && bytes) cb(ctx, p, bytes);
}

void ux1_analysis_packet(ux1_analysis *a, const uint8_t *data, size_t len, int failed, ux1_frames_cb cb,
                         void *ctx) {
    a->packets++;
    if (failed) {
        a->failed_packets++;
        return;
    }
    count_size(a, (uint32_t)len);
    if (len == 0) {
        a->empty_packets++;
        return;
    }
    a->audio_bytes += len;

    size_t fb = (size_t)ux1_frame_bytes(a->fmt);
    size_t pos = 0;
    if (a->carry_len > 0) {  // complete the partial frame from the previous packet
        size_t need = fb - (size_t)a->carry_len;
        size_t take = len < need ? len : need;
        memcpy(a->carry + a->carry_len, data, take);
        a->carry_len += (int)take;
        pos = take;
        if ((size_t)a->carry_len == fb) {
            consume_frames(a, a->carry, fb, cb, ctx);
            a->carry_len = 0;
        }
    }
    size_t whole = (len - pos) / fb * fb;
    consume_frames(a, data + pos, whole, cb, ctx);
    pos += whole;
    size_t rest = len - pos;
    if (rest) {
        memcpy(a->carry + a->carry_len, data + pos, rest);
        a->carry_len += (int)rest;
    }
}

double ux1_analysis_peak_dbfs(const ux1_analysis *a, int ch) {
    return ux1_dbfs(a->peak[ch] / ux1_full_scale(a->fmt->bits));
}

double ux1_analysis_rms_dbfs(const ux1_analysis *a, int ch) {
    if (a->frames == 0) return -INFINITY;
    return ux1_dbfs(sqrt(a->sumsq[ch] / (double)a->frames) / ux1_full_scale(a->fmt->bits));
}

double ux1_analysis_freq(const ux1_analysis *a, int ch) { return ux1_freq_hz(&a->fe[ch], a->fmt->rate); }

int ux1_capture_exit_status(int had_error, uint64_t audio_bytes) {
    if (had_error) return UX1_EXIT_ERROR;
    return audio_bytes == 0 ? UX1_EXIT_NO_AUDIO : UX1_EXIT_OK;
}
