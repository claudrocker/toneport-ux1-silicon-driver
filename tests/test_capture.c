// Unit tests for the portable audio core (format, WAV, analysis). No hardware.
#include "ux1_format.h"
#include "ux1_analysis.h"
#include "ux1_wav.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures = 0, checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

// ---------------------------------------------------------------------------
// 2.1 Format table and decoding

static void test_format_table(void) {
    CHECK(ux1_format_for_alt(0) == NULL);
    CHECK(ux1_format_for_alt(5) == NULL);
    const uint32_t want_rate[5] = {0, 192000, 176400, 288000, 264600};
    for (int alt = 1; alt <= 4; alt++) {
        const ux1_format *f = ux1_format_for_alt(alt);
        CHECK(f != NULL && f->alt == alt && f->verified == 1);
        if (f) CHECK(ux1_expected_byte_rate(f) == want_rate[alt]);
    }
    CHECK(ux1_frame_bytes(ux1_format_for_alt(2)) == 4);
    CHECK(ux1_frame_bytes(ux1_format_for_alt(3)) == 6);
}

static void test_decode(void) {
    const uint8_t s16[][2] = {{0x00, 0x00}, {0x01, 0x00}, {0xff, 0x7f}, {0x00, 0x80}, {0xff, 0xff}};
    const int32_t want16[] = {0, 1, 32767, -32768, -1};
    for (int i = 0; i < 5; i++) CHECK(ux1_decode_sample(s16[i], 2) == want16[i]);

    const uint8_t s24[][3] = {{0, 0, 0}, {0x01, 0, 0}, {0xff, 0xff, 0x7f}, {0x00, 0x00, 0x80},
                              {0xff, 0xff, 0xff}, {0x56, 0x34, 0x12}, {0xfe, 0xff, 0xff}};
    const int32_t want24[] = {0, 1, 8388607, -8388608, -1, 0x123456, -2};
    for (int i = 0; i < 7; i++) CHECK(ux1_decode_sample(s24[i], 3) == want24[i]);

    CHECK(ux1_full_scale(16) == 32768.0 && ux1_full_scale(24) == 8388608.0);
}

// ---------------------------------------------------------------------------
// 2.2 OUT packet pacing

static void test_out_pacer(void) {
    ux1_out_pacer p;
    ux1_out_pacer_init(&p, 48000);
    int all48 = 1;
    for (int i = 0; i < 1000; i++) all48 &= ux1_out_pacer_next(&p) == 48;
    CHECK(all48);

    ux1_out_pacer_init(&p, 44100);
    int total = 0, only_44_45 = 1, every10_ok = 1, window = 0;
    for (int i = 1; i <= 1000; i++) {
        int n = ux1_out_pacer_next(&p);
        only_44_45 &= (n == 44 || n == 45);
        total += n;
        window += n;
        if (i % 10 == 0) {
            every10_ok &= window == 441;
            window = 0;
        }
    }
    CHECK(only_44_45);
    CHECK(every10_ok);
    CHECK(total == 44100);
}

// ---------------------------------------------------------------------------
// 3.1 WAV writer

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

static size_t slurp(const char *path, uint8_t *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

static void check_wav(const char *path, uint32_t rate, int bits, const uint8_t *data, size_t data_len) {
    uint8_t b[256];
    size_t n = slurp(path, b, sizeof b);
    uint32_t align = 2 * (uint32_t)bits / 8;
    CHECK(n == 44 + data_len);
    CHECK(memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WAVEfmt ", 8) == 0 && memcmp(b + 36, "data", 4) == 0);
    CHECK(rd32(b + 4) == 36 + data_len);
    CHECK(rd32(b + 16) == 16 && rd16(b + 20) == 1 && rd16(b + 22) == 2);
    CHECK(rd32(b + 24) == rate && rd32(b + 28) == rate * align);
    CHECK(rd16(b + 32) == align && rd16(b + 34) == (uint32_t)bits);
    CHECK(rd32(b + 40) == data_len);
    CHECK(n >= 44 + data_len && memcmp(b + 44, data, data_len) == 0);
}

static void test_wav(void) {
    // 3 stereo 16-bit frames, written in two chunks.
    const uint8_t d16[12] = {1, 0, 2, 0, 0xff, 0x7f, 0x00, 0x80, 0xfe, 0xff, 3, 0};
    ux1_wav w;
    CHECK(ux1_wav_open(&w, "build/test16.wav", 44100, 16, 2) == 0);
    CHECK(ux1_wav_write(&w, d16, 8) == 0);
    CHECK(ux1_wav_write(&w, d16 + 8, 4) == 0);
    CHECK(ux1_wav_frames(&w) == 3);
    CHECK(ux1_wav_close(&w) == 0);
    check_wav("build/test16.wav", 44100, 16, d16, sizeof d16);

    // 2 stereo packed 24-bit frames.
    const uint8_t d24[12] = {0x56, 0x34, 0x12, 0xff, 0xff, 0xff, 0, 0, 0x80, 0xff, 0xff, 0x7f};
    CHECK(ux1_wav_open(&w, "build/test24.wav", 48000, 24, 2) == 0);
    CHECK(ux1_wav_write(&w, d24, sizeof d24) == 0);
    CHECK(ux1_wav_frames(&w) == 2);
    CHECK(ux1_wav_close(&w) == 0);
    check_wav("build/test24.wav", 48000, 24, d24, sizeof d24);

    CHECK(ux1_wav_open(&w, "build/bad.wav", 48000, 20, 2) != 0);  // unsupported depth
}

// ---------------------------------------------------------------------------
// 4.1 Packet accounting and frame reassembly

typedef struct {
    uint8_t buf[512];
    size_t len;
} sink_t;

static void sink(void *ctx, const uint8_t *frames, size_t bytes) {
    sink_t *s = ctx;
    if (s->len + bytes <= sizeof s->buf) memcpy(s->buf + s->len, frames, bytes);
    s->len += bytes;
}

static void test_packets_split_frames(void) {
    // alt 2: 4-byte frames. 10 frames = 40 bytes fed as 3, (empty), 9, (failed), 1, 27.
    uint8_t stream[40];
    for (int i = 0; i < 40; i++) stream[i] = (uint8_t)(i * 7 + 1);
    ux1_analysis a;
    ux1_analysis_init(&a, ux1_format_for_alt(2));
    sink_t s = {0};
    ux1_analysis_packet(&a, stream, 3, 0, sink, &s);
    ux1_analysis_packet(&a, NULL, 0, 0, sink, &s);
    ux1_analysis_packet(&a, stream + 3, 9, 0, sink, &s);
    ux1_analysis_packet(&a, stream, 200, 1, sink, &s);  // failed: ignored
    ux1_analysis_packet(&a, stream + 12, 1, 0, sink, &s);
    ux1_analysis_packet(&a, stream + 13, 27, 0, sink, &s);

    CHECK(s.len == 40 && memcmp(s.buf, stream, 40) == 0);
    CHECK(a.packets == 6 && a.empty_packets == 1 && a.failed_packets == 1);
    CHECK(a.audio_bytes == 40 && a.frames == 10 && ux1_analysis_leftover(&a) == 0);
    CHECK(a.min_size == 0 && a.max_size == 27);
    CHECK(a.hist_len == 5);  // sizes 3, 0, 9, 1, 27 (failed packets are not in the histogram)

    // One trailing byte stays as leftover, not written.
    ux1_analysis_packet(&a, stream, 1, 0, sink, &s);
    CHECK(ux1_analysis_leftover(&a) == 1 && s.len == 40 && a.frames == 10);
}

static void test_packets_24bit(void) {
    // alt 3: 6-byte frames, split mid-sample. Samples L=0x123456, R=-2 repeated 3 times.
    const uint8_t frame[6] = {0x56, 0x34, 0x12, 0xfe, 0xff, 0xff};
    uint8_t stream[18];
    for (int i = 0; i < 3; i++) memcpy(stream + 6 * i, frame, 6);
    ux1_analysis a;
    ux1_analysis_init(&a, ux1_format_for_alt(3));
    sink_t s = {0};
    ux1_analysis_packet(&a, stream, 4, 0, sink, &s);
    ux1_analysis_packet(&a, stream + 4, 5, 0, sink, &s);
    ux1_analysis_packet(&a, stream + 9, 9, 0, sink, &s);
    CHECK(s.len == 18 && memcmp(s.buf, stream, 18) == 0);
    CHECK(a.frames == 3 && ux1_analysis_leftover(&a) == 0);
    CHECK(a.peak[0] == 0x123456 && a.peak[1] == 2);
}

// ---------------------------------------------------------------------------
// 4.2 Levels and frequency estimation

// Deterministic pseudo-random noise in [-1, 1].
static double noise(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return ((double)(*state >> 8) / (double)(1u << 24)) * 2.0 - 1.0;
}

static void test_levels(void) {
    // Full-scale 16-bit sine on L, silence on R, 1 s at 44.1 kHz (alt 2).
    ux1_analysis a;
    ux1_analysis_init(&a, ux1_format_for_alt(2));
    for (int i = 0; i < 44100; i++) {
        int16_t l = (int16_t)lrint(32767.0 * sin(2 * M_PI * 1000.0 * i / 44100.0));
        uint8_t f[4] = {(uint8_t)(l & 0xff), (uint8_t)((uint16_t)l >> 8), 0, 0};
        ux1_analysis_packet(&a, f, 4, 0, NULL, NULL);
    }
    CHECK(fabs(ux1_analysis_rms_dbfs(&a, 0) - (-3.0103)) < 0.01);
    CHECK(fabs(ux1_analysis_peak_dbfs(&a, 0)) < 0.01);
    CHECK(isinf(ux1_analysis_rms_dbfs(&a, 1)) && isinf(ux1_analysis_peak_dbfs(&a, 1)));
    CHECK(fabs(ux1_analysis_freq(&a, 0) - 1000.0) < 1.0);
    CHECK(ux1_analysis_freq(&a, 1) == 0);  // silence: no estimate
}

static double estimate(double tone, double true_rate, double assumed_rate, double dc, double noise_amp) {
    ux1_freq_est e;
    ux1_freq_init(&e);
    uint32_t st = 12345;
    int n = (int)(true_rate * 5);  // 5 seconds
    for (int i = 0; i < n; i++)
        ux1_freq_push(&e, dc + 10000.0 * sin(2 * M_PI * tone * i / true_rate) + noise_amp * noise(&st));
    return ux1_freq_hz(&e, assumed_rate);
}

static void test_frequency(void) {
    const double rates[2] = {44100, 48000};
    for (int r = 0; r < 2; r++) {
        double f = estimate(440, rates[r], rates[r], 3000, 100);  // DC offset + 1% noise
        CHECK(fabs(f - 440) / 440 < 0.001);
    }
    // Sampled at 44.1 kHz but assumed 48 kHz: reads ~478.9 Hz (+8.84%).
    double wrong = estimate(440, 44100, 48000, 0, 0);
    CHECK(fabs(wrong / 440 - 48000.0 / 44100.0) < 0.001);
    // And the reverse: sampled at 48 kHz, assumed 44.1 kHz.
    wrong = estimate(440, 48000, 44100, 0, 0);
    CHECK(fabs(wrong / 440 - 44100.0 / 48000.0) < 0.001);
    // A low guitar string (E2, 82.41 Hz) is still measured.
    CHECK(fabs(estimate(82.41, 44100, 44100, 0, 50) - 82.41) / 82.41 < 0.005);
}

// ---------------------------------------------------------------------------
// 6.5 Exit status decision

static void test_exit_status(void) {
    CHECK(ux1_capture_exit_status(0, 1000) == UX1_EXIT_OK);
    CHECK(ux1_capture_exit_status(0, 0) == UX1_EXIT_NO_AUDIO);
    CHECK(ux1_capture_exit_status(1, 1000) == UX1_EXIT_ERROR);
    CHECK(ux1_capture_exit_status(1, 0) == UX1_EXIT_ERROR);
    // Every status is distinct.
    int st[] = {UX1_EXIT_OK, UX1_EXIT_ERROR, UX1_EXIT_NOT_FOUND, UX1_EXIT_BUSY, UX1_EXIT_NO_AUDIO};
    for (int i = 0; i < 5; i++)
        for (int j = i + 1; j < 5; j++) CHECK(st[i] != st[j]);
}

int main(void) {
    test_format_table();
    test_decode();
    test_out_pacer();
    test_wav();
    test_packets_split_frames();
    test_packets_24bit();
    test_levels();
    test_frequency();
    test_exit_status();

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
