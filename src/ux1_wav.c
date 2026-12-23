#include "ux1_wav.h"

#include "ux1_format.h"

#include <math.h>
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

// ---------------------------------------------------------------------------
// Reader

static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t get32(const uint8_t *p) { return get16(p) | get16(p + 2) << 16; }

static int parse_fmt(ux1_wav_reader *r, const uint8_t *b, uint32_t size, char *err, size_t errlen) {
    // PCM subformat GUID after its leading 16-bit format tag.
    static const uint8_t guid_tail[14] = {0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    uint32_t tag = get16(b);
    if (tag == 0xfffe && size >= 40 && memcmp(b + 26, guid_tail, sizeof guid_tail) == 0) tag = get16(b + 24);
    r->channels = (int)get16(b + 2);
    r->rate = get32(b + 4);
    r->bits = (int)get16(b + 14);
    if (tag != 1) {
        snprintf(err, errlen, "unsupported WAV encoding 0x%04x (only PCM)", tag);
        return -1;
    }
    if (r->bits != 16 && r->bits != 24) {
        snprintf(err, errlen, "unsupported WAV bit depth %d (only 16 or 24)", r->bits);
        return -1;
    }
    if (r->channels != 1 && r->channels != 2) {
        snprintf(err, errlen, "unsupported WAV channel count %d (only 1 or 2)", r->channels);
        return -1;
    }
    if (get16(b + 12) != (uint32_t)(r->channels * r->bits / 8)) {
        snprintf(err, errlen, "malformed WAV: inconsistent frame size");
        return -1;
    }
    return 0;
}

int ux1_wav_reader_open(ux1_wav_reader *r, const char *path, double atten_db, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    r->gain = pow(10.0, -atten_db / 20.0);
    r->f = fopen(path, "rb");
    if (!r->f) {
        snprintf(err, errlen, "cannot open the WAV file");
        return -1;
    }
    uint8_t h[40];
    long file_size = -1, data_pos = -1;
    uint32_t data_size = 0;
    int have_fmt = 0;
    if (fseek(r->f, 0, SEEK_END) == 0) file_size = ftell(r->f);
    if (file_size < 0 || fseek(r->f, 0, SEEK_SET) != 0 || fread(h, 1, 12, r->f) != 12 || memcmp(h, "RIFF", 4) != 0 ||
        memcmp(h + 8, "WAVE", 4) != 0) {
        snprintf(err, errlen, "not a WAV file");
        goto fail;
    }
    long pos = 12;
    while ((!have_fmt || data_pos < 0) && pos + 8 <= file_size) {
        if (fseek(r->f, pos, SEEK_SET) != 0 || fread(h, 1, 8, r->f) != 8) break;
        uint32_t size = get32(h + 4);
        if (memcmp(h, "fmt ", 4) == 0) {
            size_t want = size < sizeof h ? size : sizeof h;
            if (want < 16 || fread(h, 1, want, r->f) != want) break;
            if (parse_fmt(r, h, size, err, errlen) != 0) goto fail;
            have_fmt = 1;
        } else if (memcmp(h, "data", 4) == 0) {
            data_pos = pos + 8;
            data_size = size;
        }
        pos += 8 + (long)size + (long)(size & 1);  // chunks are padded to even sizes
    }
    if (!have_fmt || data_pos < 0) {
        snprintf(err, errlen, "malformed WAV: missing or truncated fmt/data chunk");
        goto fail;
    }
    // A truncated file plays the whole frames that are really there.
    uint64_t avail = (uint64_t)(file_size - data_pos);
    if (data_size < avail) avail = data_size;
    r->frames = r->left = avail / (uint64_t)(r->channels * r->bits / 8);
    if (r->frames == 0) {
        snprintf(err, errlen, "the WAV file has no audio");
        goto fail;
    }
    if (fseek(r->f, data_pos, SEEK_SET) != 0) {
        snprintf(err, errlen, "cannot read the WAV file");
        goto fail;
    }
    return 0;
fail:
    ux1_wav_reader_close(r);
    return -1;
}

int ux1_wav_read(ux1_wav_reader *r, double *stereo, int frames) {
    int bps = r->bits / 8;
    size_t fb = (size_t)(bps * r->channels);
    double k = r->gain / ux1_full_scale(r->bits);
    int n = 0;
    for (; n < frames && r->left > 0; n++, r->left--) {
        uint8_t b[6];
        if (fread(b, 1, fb, r->f) != fb) return -1;
        stereo[2 * n] = ux1_decode_sample(b, bps) * k;
        stereo[2 * n + 1] = r->channels == 2 ? ux1_decode_sample(b + bps, bps) * k : stereo[2 * n];
    }
    return n;
}

void ux1_wav_reader_close(ux1_wav_reader *r) {
    if (r->f) fclose(r->f);
    r->f = NULL;
}
