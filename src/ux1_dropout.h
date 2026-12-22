// Finds discontinuities in a captured tone of known frequency. It looks only
// at the audio: every 1 ms block is compared with a sine fitted to the 10 ms
// before it. Slow level changes follow the fit and do not count.
#ifndef UX1_DROPOUT_H
#define UX1_DROPOUT_H

#include <stddef.h>
#include <stdint.h>

// 1, 8 and 64 ms are not whole numbers of its cycles, so a slip of a packet, a
// transfer or a whole queue stays visible. (1 kHz would hide a 1 ms slip.)
#define UX1_DROPOUT_TONE_HZ 440.0

typedef struct {
    int count;          // discontinuities; hits closer than 20 ms are one
    size_t first;       // sample index in `x` of the first one, to about 1 ms
    double amplitude;   // typical tone amplitude
    double residual;    // typical prediction error (rms)
} ux1_dropouts;

// `x` must hold only steady tone: leave out the fades. Returns 0, or -1 when
// there is too little audio or no memory.
int ux1_dropout_scan(ux1_dropouts *r, const float *x, size_t n, uint32_t rate, double hz);

#endif
