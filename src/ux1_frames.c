#include "ux1_frames.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void ux1_in_anchor_init(ux1_in_anchor *a, uint32_t rate) { *a = (ux1_in_anchor){.rate = rate}; }

uint64_t ux1_in_anchor_next(ux1_in_anchor *a, uint64_t n, int count) {
    uint64_t at = a->pos, nominal = ux1_frame_pos(a->rate, n + 1);
    if (count >= 0) {
        a->pos += (uint64_t)count;
        a->offset = (int64_t)(a->pos - nominal);
    } else {
        a->pos = nominal + (uint64_t)a->offset;
    }
    return at;
}

// Little-endian 0x8000, 0x8001 (or 0x800000, 0x800001).
static uint8_t blank_byte(int i, int bps) { return i == bps - 1 || i == 2 * bps - 1 ? 0x80 : i == bps ? 0x01 : 0; }

void ux1_blank_fill(uint8_t *buf, int bytes, int bps) {
    for (int i = 0; i < bytes; i++) buf[i] = blank_byte(i % (2 * bps), bps);
}

int ux1_blank_used(const uint8_t *buf, int bytes, int bps) {
    int fb = 2 * bps, n = bytes / fb;
    for (; n > 0; n--)
        for (int i = 0; i < fb; i++)
            if (buf[(n - 1) * fb + i] != blank_byte(i, bps)) return n * fb;
    return 0;
}

int ux1_acct_init(ux1_acct *a, uint64_t frames) {
    a->frames = frames;
    a->flags = calloc(frames ? frames : 1, sizeof *a->flags);
    return a->flags ? 0 : -1;
}

void ux1_acct_free(ux1_acct *a) {
    free((void *)a->flags);
    a->flags = NULL;
    a->frames = 0;
}

void ux1_acct_mark(ux1_acct *a, uint64_t n, uint8_t flag) {
    if (n < a->frames) atomic_fetch_or_explicit(&a->flags[n], flag, memory_order_relaxed);
}

int ux1_acct_has(const ux1_acct *a, uint64_t n, uint8_t flag) {
    return n < a->frames && (atomic_load_explicit(&a->flags[n], memory_order_relaxed) & flag);
}

int ux1_acct_clean(const ux1_acct *a, uint64_t n) {
    return n < a->frames && atomic_load_explicit(&a->flags[n], memory_order_relaxed) == UX1_FR_DONE;
}

ux1_acct_totals ux1_acct_count(const ux1_acct *a, uint64_t frames) {
    ux1_acct_totals t = {0};
    for (uint64_t n = 0; n < frames && n < a->frames; n++) {
        uint8_t f = atomic_load_explicit(&a->flags[n], memory_order_relaxed);
        if (f & UX1_FR_FAILED) t.failed++;
        else if (f & UX1_FR_DONE) {
            t.transferred++;
            if (f & UX1_FR_LATE) t.late++;
        } else t.missed++;
    }
    return t;
}

// ---------------------------------------------------------------------------

#define NOMINAL_NS 1e6
#define MIN_SPAN_FRAMES 500  // below this the slope is all jitter: keep nominal

void ux1_clock_init(ux1_clock *c) { memset(c, 0, sizeof *c); }

static double diff(uint64_t a, uint64_t b) { return a >= b ? (double)(a - b) : -(double)(b - a); }

// Least squares over the pairs within `limit` ns of `prev` (all when prev is NULL).
static ux1_clock_fit fit_pairs(const ux1_clock *c, const ux1_clock_fit *prev, double limit, int *used) {
    int last = (c->next + UX1_CLOCK_PAIRS - 1) % UX1_CLOCK_PAIRS;
    ux1_clock_fit f = {.frame0 = c->frame[last], .host0 = c->host[last], .ns_per_frame = NOMINAL_NS};
    double sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0, lo = 0, hi = 0;
    int n = 0;
    for (int i = 0; i < c->count; i++) {
        double x = diff(c->frame[i], f.frame0);
        double y = diff(c->host[i], f.host0) - x * NOMINAL_NS;  // deviation from nominal
        if (prev && fabs(y - prev->offset_ns - x * (prev->ns_per_frame - NOMINAL_NS)) > limit) continue;
        sx += x, sy += y, sxx += x * x, sxy += x * y, syy += y * y;
        if (n == 0 || x < lo) lo = x;
        if (n == 0 || x > hi) hi = x;
        n++;
    }
    *used = n;
    if (n == 0) return f;
    double slope = 0, det = n * sxx - sx * sx;
    if (hi - lo >= MIN_SPAN_FRAMES && det > 0) slope = (n * sxy - sx * sy) / det;
    f.offset_ns = (sy - slope * sx) / n;
    f.ns_per_frame = NOMINAL_NS + slope;
    double var = (syy - 2 * slope * sxy - 2 * f.offset_ns * sy + slope * slope * sxx + 2 * slope * f.offset_ns * sx) / n +
                 f.offset_ns * f.offset_ns;
    f.rms_ns = var > 0 ? sqrt(var) : 0;
    return f;
}

void ux1_clock_push(ux1_clock *c, uint64_t frame, uint64_t host_ns) {
    c->frame[c->next] = frame;
    c->host[c->next] = host_ns;
    c->next = (c->next + 1) % UX1_CLOCK_PAIRS;
    if (c->count < UX1_CLOCK_PAIRS) c->count++;
    int used;
    ux1_clock_fit f = fit_pairs(c, NULL, 0, &used);
    for (int pass = 0; pass < 2 && c->count >= 8; pass++) {
        ux1_clock_fit g = fit_pairs(c, &f, fmax(2.0 * f.rms_ns, 1000.0), &used);
        if (used * 2 < c->count) break;
        f = g;
    }
    c->fit = f;
}

uint64_t ux1_clock_host(const ux1_clock_fit *f, uint64_t frame) {
    double ns = f->offset_ns + diff(frame, f->frame0) * f->ns_per_frame;
    return ns >= 0 ? f->host0 + (uint64_t)ns : f->host0 - (uint64_t)-ns;
}

double ux1_clock_frames_since(const ux1_clock_fit *f, uint64_t frame, uint64_t host_ns) {
    return (diff(host_ns, f->host0) - f->offset_ns) / f->ns_per_frame - diff(frame, f->frame0);
}
