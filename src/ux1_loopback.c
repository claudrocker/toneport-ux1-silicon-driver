#include "ux1_loopback.h"

#include "ux1_signal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CLICKS 4  // per segment

// Layout, in quarters of a second: silence, 4 clicks, tone, silence, 4 clicks, silence.
int ux1_loop_render(ux1_loop_signal *s, uint32_t rate, int seconds, double level_dbfs) {
    memset(s, 0, sizeof *s);
    s->rate = rate;
    s->len = (size_t)rate * (size_t)seconds;
    s->samples = calloc(s->len, sizeof *s->samples);
    if (!s->samples) return -1;
    double amp = ux1_level_amplitude(level_dbfs);
    size_t q = ux1_click_period(rate), seg = q * (CLICKS + 1);
    s->tone_start = seg;
    s->part2 = s->len - seg - q;  // one more quarter of silence at the end
    s->tone_end = s->part2;
    for (int part = 0; part < 2; part++) {
        ux1_clicks c;
        ux1_clicks_init(&c, rate, amp);
        size_t at = part ? s->part2 : 0;
        for (size_t i = 0; i < seg; i++) s->samples[at + i] = (float)ux1_clicks_next(&c);
        memcpy(part ? s->onsets2 : s->onsets1, c.onsets, (size_t)c.count * sizeof c.onsets[0]);
        *(part ? &s->clicks2 : &s->clicks1) = c.count;
    }
    ux1_tone t;
    ux1_env e;
    ux1_tone_init(&t, UX1_DROPOUT_TONE_HZ, rate, amp);
    ux1_env_init(&e, rate, 0, s->tone_end - s->tone_start);
    for (size_t i = s->tone_start; i < s->tone_end; i++) s->samples[i] = (float)(ux1_tone_next(&t) * ux1_env_next(&e));
    return 0;
}

void ux1_loop_free(ux1_loop_signal *s) {
    free(s->samples);
    s->samples = NULL;
}

int ux1_loop_evaluate(ux1_loop_result *r, const ux1_loop_signal *s, const float *x) {
    memset(r, 0, sizeof *r);
    static ux1_latency a, b;
    ux1_latency_measure(&a, x, s->tone_start, s->rate, s->onsets1, s->clicks1);
    // Leave out the end of the tone, which arrives a few ms into the second part.
    size_t skip = s->rate / 20;
    uint64_t on[8];
    for (int i = 0; i < s->clicks2; i++) on[i] = s->onsets2[i] - skip;
    ux1_latency_measure(&b, x + s->part2 + skip, s->len - s->part2 - skip, s->rate, on, s->clicks2);

    r->signal_found = a.signal_found || b.signal_found;
    r->sent = a.sent + b.sent;
    r->detected = a.detected + b.detected;
    r->stray = a.stray + b.stray;
    r->peak = fmax(a.peak, b.peak);
    r->floor_rms = a.floor_rms;
    if (a.detected && b.detected) {
        double all[2 * UX1_MAX_CLICKS];
        int i = 0, j = 0, n = 0;
        while (i < a.detected || j < b.detected)
            all[n++] = j == b.detected || (i < a.detected && a.delays[i] <= b.delays[j]) ? a.delays[i++] : b.delays[j++];
        r->min = all[0];
        r->max = all[n - 1];
        r->median = (all[(n - 1) / 2] + all[n / 2]) / 2;
        r->shift = b.median - a.median;
    } else if (r->detected) {
        const ux1_latency *l = a.detected ? &a : &b;
        r->min = l->min, r->median = l->median, r->max = l->max;
    }

    size_t from = s->tone_start + s->rate / 20, to = s->tone_end - s->rate / 20;  // inside the fades
    ux1_dropouts d;
    if (ux1_dropout_scan(&d, x + from, to - from, s->rate, UX1_DROPOUT_TONE_HZ) != 0) return -1;
    r->tone_ok = d.amplitude > r->peak * 0.25 && d.amplitude > 8 * r->floor_rms;
    r->dropouts = d.count;
    r->first_dropout_s = (double)(from + d.first) / s->rate;
    return 0;
}

const char *ux1_loop_fault(const ux1_loop_result *r) {
    if (!r->signal_found) return "no loopback signal";
    if (r->detected != r->sent || r->stray) return "clicks lost or distorted";
    if (!r->tone_ok) return "the tone did not come back";
    if (r->dropouts) return "dropouts in the tone";
    if (r->max - r->min > 1) return "the click delay changed";
    return NULL;
}
