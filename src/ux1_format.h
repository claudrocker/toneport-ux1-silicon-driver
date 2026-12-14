// Stream formats per alternate setting, sample decoding and OUT packet sizing.
// Portable: no OS dependencies.
#ifndef UX1_FORMAT_H
#define UX1_FORMAT_H

#include <stdint.h>

#define UX1_CHANNELS 2

typedef struct {
    int alt;              // alternate setting of interface 0 (1-4)
    uint32_t rate;        // samples per second per channel
    int bits;             // 16 or 24
    int bytes_per_sample; // 2 or 3 (24-bit is packed)
    int verified;         // 1 once confirmed on hardware (docs/protocol.md)
} ux1_format;

// Returns the format for alternate setting `alt`, or NULL if alt is not 1-4.
const ux1_format *ux1_format_for_alt(int alt);

static inline int ux1_frame_bytes(const ux1_format *f) { return f->bytes_per_sample * UX1_CHANNELS; }
static inline uint32_t ux1_expected_byte_rate(const ux1_format *f) {
    return f->rate * (uint32_t)ux1_frame_bytes(f);
}

// Decodes one little-endian sample (16-bit or packed 24-bit) to a signed value.
int32_t ux1_decode_sample(const uint8_t *p, int bytes_per_sample);

// Full-scale magnitude for a bit depth (32768 for 16-bit, 8388608 for 24-bit).
double ux1_full_scale(int bits);

// Nominal OUT packet sizing: frames to send in each 1 ms packet so the
// long-run average matches the sample rate (e.g. 44/45 pattern at 44.1 kHz).
typedef struct {
    uint32_t rate;
    uint32_t acc;  // accumulated remainder in frames*1000
} ux1_out_pacer;

void ux1_out_pacer_init(ux1_out_pacer *p, uint32_t rate);
int ux1_out_pacer_next(ux1_out_pacer *p);  // frames for the next 1 ms packet

#endif
