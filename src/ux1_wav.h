// Streaming PCM WAV writer and reader (16-bit or packed 24-bit, little-endian).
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

typedef struct {
    FILE *f;
    uint32_t rate;
    int bits;
    int channels;     // 1 or 2 in the file; reads always deliver stereo
    uint64_t frames;  // whole frames actually present in the file
    uint64_t left;
    double gain;
} ux1_wav_reader;

// Opens a PCM file (16/24-bit, mono or stereo) and positions it at its first
// frame. Returns 0 on success, -1 with a specific message in `err`.
int ux1_wav_reader_open(ux1_wav_reader *r, const char *path, double atten_db, char *err, size_t errlen);

// Reads up to `frames` frames as interleaved stereo doubles (full scale = 1),
// attenuated; mono is copied to both channels. Returns frames read, -1 on I/O error.
int ux1_wav_read(ux1_wav_reader *r, double *stereo, int frames);

void ux1_wav_reader_close(ux1_wav_reader *r);

#endif
