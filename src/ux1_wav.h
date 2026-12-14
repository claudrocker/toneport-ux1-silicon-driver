// Streaming PCM WAV writer (16-bit or packed 24-bit, little-endian).
// Portable: only stdio.
#ifndef UX1_WAV_H
#define UX1_WAV_H

#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *f;
    uint32_t rate;
    int bits;
    int channels;
    uint64_t data_bytes;
} ux1_wav;

// Creates `path` and writes a header with placeholder sizes. Returns 0 on success.
int ux1_wav_open(ux1_wav *w, const char *path, uint32_t rate, int bits, int channels);

// Appends whole frames already in WAV byte layout (LE, 24-bit packed). Returns 0 on success.
int ux1_wav_write(ux1_wav *w, const uint8_t *frames, size_t bytes);

// Patches the RIFF and data sizes and closes the file. Returns 0 on success.
int ux1_wav_close(ux1_wav *w);

uint64_t ux1_wav_frames(const ux1_wav *w);

#endif
