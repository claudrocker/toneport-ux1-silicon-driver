#include "ux1_dropout.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NOISE_FACTOR 8.0
#define MIN_REL_ERROR 0.10  // of the tone amplitude
#define LOST_LEVEL 0.5      // tone below half its usual amplitude is a gap
#define MERGE_BLOCKS 20

typedef struct {
    double amp, err;
} block;

// Least-squares fit of a*sin + b*cos + c over x[0..n), extrapolated over the
// next `m` samples. `phase` tables start at x[0].
static block predict(const float *x, int n, int m, const double *sn, const double *cs) {
    double A[3][4] = {{0}};
    for (int i = 0; i < n; i++) {
        double v[4] = {sn[i], cs[i], 1.0, x[i]};
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) A[r][c] += v[r] * v[c];
    }
    for (int p = 0; p < 3; p++)  // the window spans several cycles: well conditioned
        for (int r = 0; r < 3; r++) {
            if (r == p) continue;
            double k = A[r][p] / A[p][p];
            for (int c = p; c < 4; c++) A[r][c] -= k * A[p][c];
        }
    double a = A[0][3] / A[0][0], b = A[1][3] / A[1][1], dc = A[2][3] / A[2][2], sum = 0;
    for (int i = n; i < n + m; i++) {
        double e = x[i] - (a * sn[i] + b * cs[i] + dc);
        sum += e * e;
    }
    return (block){hypot(a, b), sqrt(sum / m)};
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int ux1_dropout_scan(ux1_dropouts *r, const float *x, size_t n, uint32_t rate, double hz) {
    memset(r, 0, sizeof *r);
    int hop = (int)(rate / 1000), win = hop * 10;
    if (n < (size_t)(win + hop) * 4) return -1;
    size_t blocks = (n - (size_t)win) / (size_t)hop;
    double *tab = malloc(2 * (size_t)(win + hop) * sizeof *tab);
    block *b = malloc(blocks * sizeof *b);
    double *tmp = malloc(blocks * sizeof *tmp);
    if (!tab || !b || !tmp) {
        free(tab), free(b), free(tmp);
        return -1;
    }
    double *sn = tab, *cs = tab + win + hop;
    for (int i = 0; i < win + hop; i++) {
        sn[i] = sin(2.0 * M_PI * hz * i / rate);
        cs[i] = cos(2.0 * M_PI * hz * i / rate);
    }
    for (size_t k = 0; k < blocks; k++) b[k] = predict(x + k * (size_t)hop, win, hop, sn, cs);

    for (size_t k = 0; k < blocks; k++) tmp[k] = b[k].amp;
    qsort(tmp, blocks, sizeof *tmp, cmp_double);
    r->amplitude = tmp[blocks / 2];
    for (size_t k = 0; k < blocks; k++) tmp[k] = b[k].err;
    qsort(tmp, blocks, sizeof *tmp, cmp_double);
    r->residual = tmp[blocks / 2];

    double limit = fmax(r->residual * NOISE_FACTOR, r->amplitude * MIN_REL_ERROR);
    size_t last_bad = 0;
    for (size_t k = 0; k < blocks; k++) {
        if (b[k].err <= limit && b[k].amp >= r->amplitude * LOST_LEVEL) continue;
        if (r->count == 0) r->first = (size_t)win + k * (size_t)hop;
        if (r->count == 0 || k - last_bad > MERGE_BLOCKS) r->count++;
        last_bad = k;
    }
    free(tab), free(b), free(tmp);
    return 0;
}
