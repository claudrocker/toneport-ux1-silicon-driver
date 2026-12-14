#include "ux1_wav.h"

#include <string.h>

#define HEADER_BYTES 44

static void put16(uint8_t *p, uint32_t v) {
    p[0] = v & 0xff;
    p[1] = (v >> 8) & 0xff;
}

static void put32(uint8_t *p, uint32_t v) {
    put16(p, v & 0xffff);
    put16(p + 2, v >> 16);
}

static void build_header(uint8_t h[HEADER_BYTES], const ux1_wav *w) {
    uint32_t block_align = (uint32_t)(w->channels * (w->bits / 8));
    uint32_t data = w->data_bytes > 0xffffffffu - 36 ? 0xffffffffu - 36 : (uint32_t)w->data_bytes;
    memcpy(h, "RIFF", 4);
    put32(h + 4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16);             // fmt chunk size
    put16(h + 20, 1);              // WAVE_FORMAT_PCM
    put16(h + 22, (uint32_t)w->channels);
    put32(h + 24, w->rate);
    put32(h + 28, w->rate * block_align);
    put16(h + 32, block_align);
    put16(h + 34, (uint32_t)w->bits);
    memcpy(h + 36, "data", 4);
    put32(h + 40, data);
}

int ux1_wav_open(ux1_wav *w, const char *path, uint32_t rate, int bits, int channels) {
    memset(w, 0, sizeof *w);
    if ((bits != 16 && bits != 24) || channels < 1) return -1;
    w->rate = rate;
    w->bits = bits;
    w->channels = channels;
    w->f = fopen(path, "wb");
    if (!w->f) return -1;
    uint8_t h[HEADER_BYTES];
    build_header(h, w);
    if (fwrite(h, 1, HEADER_BYTES, w->f) != HEADER_BYTES) {
        fclose(w->f);
        w->f = NULL;
        return -1;
    }
    return 0;
}

int ux1_wav_write(ux1_wav *w, const uint8_t *frames, size_t bytes) {
    if (!w->f) return -1;
    if (bytes && fwrite(frames, 1, bytes, w->f) != bytes) return -1;
    w->data_bytes += bytes;
    return 0;
}

int ux1_wav_close(ux1_wav *w) {
    if (!w->f) return -1;
    int rc = 0;
    uint8_t h[HEADER_BYTES];
    build_header(h, w);
    if (fseek(w->f, 0, SEEK_SET) != 0 || fwrite(h, 1, HEADER_BYTES, w->f) != HEADER_BYTES) rc = -1;
    if (fclose(w->f) != 0) rc = -1;
    w->f = NULL;
    return rc;
}

uint64_t ux1_wav_frames(const ux1_wav *w) {
    return w->data_bytes / (uint64_t)(w->channels * (w->bits / 8));
}
