#include "ux1_format.h"

#include <stddef.h>

// Formats verified on hardware with a 440 Hz reference tone and exact byte
// rates (hypotheses H1-H4 confirmed; see docs/protocol.md).
static const ux1_format formats[] = {
    {1, 48000, 16, 2, 1},
    {2, 44100, 16, 2, 1},
    {3, 48000, 24, 3, 1},
    {4, 44100, 24, 3, 1},
};

const ux1_format *ux1_format_for_alt(int alt) {
    for (size_t i = 0; i < sizeof formats / sizeof formats[0]; i++)
        if (formats[i].alt == alt) return &formats[i];
    return NULL;
}

int32_t ux1_decode_sample(const uint8_t *p, int bytes_per_sample) {
    if (bytes_per_sample == 2) return (int16_t)(uint16_t)(p[0] | (p[1] << 8));
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    if (v & 0x800000u) v |= 0xff000000u;  // sign-extend 24 -> 32 bits
    return (int32_t)v;
}

double ux1_full_scale(int bits) { return bits == 24 ? 8388608.0 : 32768.0; }

void ux1_out_pacer_init(ux1_out_pacer *p, uint32_t rate) {
    p->rate = rate;
    p->acc = 0;
}

int ux1_out_pacer_next(ux1_out_pacer *p) {
    // frames_this_packet = floor((acc + rate) / 1000), carrying the remainder.
    uint32_t total = p->acc + p->rate;
    int frames = (int)(total / 1000);
    p->acc = total % 1000;
    return frames;
}
