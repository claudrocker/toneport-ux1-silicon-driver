#include "ux1_latency.h"

#include "ux1_analysis.h"
#include "ux1_signal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DC_BLOCK_R 0.995
#define FLOOR_FACTOR 8.0
#define PEAK_FACTOR 0.25
#define TONE_SNR_DB 20.0

typedef struct {
    double x_prev, y_prev;
} dc_block;

static double dc_next(dc_block *d, double x) {
    double y = x - d->x_prev + DC_BLOCK_R * d->y_prev;
    d->x_prev = x;
    d->y_prev = y;
    return y;
}

// End of the noise-floor window: 50 ms short of the first signal frame, in
// case the OUT stream started slightly before the IN stream.
static size_t floor_end(uint64_t first, uint32_t rate, size_t n) {
    uint64_t guard = rate / 20;
    uint64_t end = first > guard ? first - guard : 0;
    return end < n ? (size_t)end : n;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

void ux1_latency_measure(ux1_latency *r, const float *x, size_t n, uint32_t rate, const uint64_t *onsets, int count) {
    memset(r, 0, sizeof *r);
    while (r->sent < count && r->sent < UX1_MAX_CLICKS && onsets[r->sent] < n) r->sent++;
    if (r->sent == 0) return;

    size_t fend = floor_end(onsets[0], rate, n);
    double sumsq = 0;
    dc_block d = {x[0], 0};
    for (size_t i = 0; i < n; i++) {
        double y = fabs(dc_next(&d, x[i]));
        if (i < fend) sumsq += y * y;
        if (y > r->peak) r->peak = y;
    }
    r->floor_rms = fend ? sqrt(sumsq / (double)fend) : 0;
    r->threshold = fmax(r->floor_rms * FLOOR_FACTOR, r->peak * PEAK_FACTOR);
    if (r->peak <= 0 || r->threshold >= r->peak) return;

    // A raised-cosine pulse reaches the threshold some frames after it starts.
    double rise = ux1_click_width(rate) / (2.0 * M_PI) * acos(1.0 - 2.0 * r->threshold / r->peak);

    double delays[UX1_MAX_CLICKS];
    int click = 0, last_paired = -1;
    size_t holdoff = 0;
    double prev = 0;
    d = (dc_block){x[0], 0};
    for (size_t i = 0; i < n; i++) {
        double y = fabs(dc_next(&d, x[i]));
        if (y >= r->threshold && i >= holdoff) {
            double cross = y > prev && prev < r->threshold ? (double)i - (y - r->threshold) / (y - prev) : (double)i;
            double onset = round(cross - rise);
            while (click + 1 < r->sent && (double)onsets[click + 1] <= onset) click++;
            double delay = onset - (double)onsets[click];
            if (delay >= 0 && delay <= rate / 5.0 && click != last_paired) {
                delays[r->detected++] = delay;
                last_paired = click;
            } else {
                r->stray++;
            }
            holdoff = i + rate / 10;
        }
        prev = y;
    }
    r->signal_found = r->detected * 2 >= r->sent;
    if (r->detected == 0) return;
    qsort(delays, (size_t)r->detected, sizeof delays[0], cmp_double);
    r->min = delays[0];
    r->max = delays[r->detected - 1];
    r->median = (delays[(r->detected - 1) / 2] + delays[r->detected / 2]) / 2.0;
}

void ux1_tone_measure(ux1_tone_result *r, const float *x, size_t n, uint32_t rate, uint64_t lead) {
    memset(r, 0, sizeof *r);
    r->floor_dbfs = r->peak_dbfs = r->rms_dbfs = -INFINITY;
    if (n == 0) return;

    size_t fend = floor_end(lead, rate, n);
    size_t start = (size_t)lead + rate / 4;  // past the fade-in and any round-trip delay
    double fsum = 0, sum = 0, peak = 0;
    ux1_freq_est fe;
    ux1_freq_init(&fe);
    dc_block d = {x[0], 0};
    for (size_t i = 0; i < n; i++) {
        double y = dc_next(&d, x[i]);
        if (i < fend) fsum += y * y;
        if (i < start) continue;
        sum += y * y;
        if (fabs(y) > peak) peak = fabs(y);
        ux1_freq_push(&fe, x[i]);
    }
    if (fend) r->floor_dbfs = ux1_dbfs(sqrt(fsum / (double)fend));
    if (n <= start) return;
    r->peak_dbfs = ux1_dbfs(peak);
    r->rms_dbfs = ux1_dbfs(sqrt(sum / (double)(n - start)));
    r->hz = ux1_freq_hz(&fe, rate);
    r->signal_found = isfinite(r->rms_dbfs) && r->rms_dbfs >= r->floor_dbfs + TONE_SNR_DB;
}
