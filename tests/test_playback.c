// Unit tests for the playback core (signals, WAV reader, loopback analysis). No hardware.
#include "ux1_analysis.h"
#include "ux1_format.h"
#include "ux1_latency.h"
#include "ux1_signal.h"
#include "ux1_wav.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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

static double noise(double amp) { return amp * (2.0 * rand() / RAND_MAX - 1.0); }

// ---------------------------------------------------------------------------
// 2.1 Tone, fades, encoding

static void test_tone(void) {
    const double limit = pow(10, -20 / 20.0);
    for (int alt = 1; alt <= 4; alt++) {
        const ux1_format *f = ux1_format_for_alt(alt);
        ux1_tone t;
        ux1_tone_init(&t, 440, f->rate, ux1_level_amplitude(-20));
        ux1_freq_est fe;
        ux1_freq_init(&fe);
        double peak = 0;
        for (uint32_t i = 0; i < f->rate; i++) {
            uint8_t b[6];
            ux1_encode_frame(b, ux1_tone_next(&t), 0, f->bytes_per_sample);
            double v = ux1_decode_sample(b, f->bytes_per_sample) / ux1_full_scale(f->bits);
            CHECK(fabs(v) <= limit && ux1_decode_sample(b + f->bytes_per_sample, f->bytes_per_sample) == 0);
            if (fabs(v) > peak) peak = fabs(v);
            ux1_freq_push(&fe, v);
        }
        CHECK(ux1_dbfs(peak) > -20.05);
        CHECK(fabs(ux1_freq_hz(&fe, f->rate) - 440) < 0.44);
    }
}

static void test_env(void) {
    ux1_env e;
    ux1_env_init(&e, 48000, 100, 10000);
    CHECK(e.fade == 960);
    double g[10000];
    for (int i = 0; i < 10000; i++) {
        CHECK(!ux1_env_done(&e));
        g[i] = ux1_env_next(&e);
    }
    CHECK(ux1_env_done(&e) && ux1_env_next(&e) == 0);
    CHECK(g[0] == 0 && g[99] == 0 && g[100] == 0 && g[101] > 0);
    CHECK(g[100 + 959] < 1 && g[100 + 960] == 1 && g[5000] == 1);
    CHECK(g[9999] == 0 && g[9998] > 0);

    // Released mid-signal: starts at full gain, reaches 0 after 20 ms, no jumps.
    ux1_env_init(&e, 44100, 0, 1000000);
    for (int i = 0; i < 5000; i++) ux1_env_next(&e);
    ux1_env_release(&e);
    ux1_env_release(&e);  // idempotent
    double prev = 1, last = 1;
    int n = 0;
    while (!ux1_env_done(&e)) {
        last = ux1_env_next(&e);
        CHECK(last <= prev && prev - last < 0.01);
        prev = last;
        n++;
    }
    CHECK(last == 0 && n == 883);

    // Released while still fading in: never louder than the fade-in had got.
    ux1_env_init(&e, 48000, 0, 1000000);
    double top = 0;
    for (int i = 0; i < 200; i++) top = ux1_env_next(&e);
    ux1_env_release(&e);
    while (!ux1_env_done(&e)) CHECK(ux1_env_next(&e) < top + 0.35);
}

static void test_encode(void) {
    uint8_t b[6];
    ux1_encode_frame(b, 1.0, -1.0, 2);
    CHECK(memcmp(b, (uint8_t[]){0xff, 0x7f, 0x00, 0x80}, 4) == 0);
    ux1_encode_frame(b, 5.0, -5.0, 2);
    CHECK(memcmp(b, (uint8_t[]){0xff, 0x7f, 0x00, 0x80}, 4) == 0);
    ux1_encode_frame(b, 0.5, -1 / 32768.0, 2);
    CHECK(memcmp(b, (uint8_t[]){0x00, 0x40, 0xff, 0xff}, 4) == 0);
    ux1_encode_frame(b, 2.0, -2.0, 3);
    CHECK(memcmp(b, (uint8_t[]){0xff, 0xff, 0x7f, 0x00, 0x00, 0x80}, 6) == 0);
    ux1_encode_frame(b, 0x123456 / 8388608.0, -1 / 8388608.0, 3);
    CHECK(memcmp(b, (uint8_t[]){0x56, 0x34, 0x12, 0xff, 0xff, 0xff}, 6) == 0);
}

// ---------------------------------------------------------------------------
// 2.2 Click train

static void test_clicks(void) {
    const uint32_t rates[2] = {44100, 48000}, periods[2] = {11025, 12000};
    for (int k = 0; k < 2; k++) {
        ux1_clicks c;
        double amp = ux1_level_amplitude(-20), peak = 0;
        ux1_clicks_init(&c, rates[k], amp);
        int outside = 0;
        for (uint32_t i = 0; i < 2 * rates[k]; i++) {
            double v = ux1_clicks_next(&c);
            if (v > peak) peak = v;
            if (v != 0 && (i < periods[k] || i % periods[k] >= rates[k] / 1000)) outside++;
        }
        CHECK(outside == 0 && fabs(peak - amp) < 1e-12);
        CHECK(c.count == 7);
        for (int i = 0; i < c.count; i++) CHECK(c.onsets[i] == (uint64_t)(i + 1) * periods[k]);
    }
}

// ---------------------------------------------------------------------------
// 3.1 WAV reader

static void put_file(const char *path, const uint8_t *b, size_t n) {
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(b, 1, n, f) == n);
    if (f) fclose(f);
}

// Builds a WAV with a 16- or 40-byte fmt chunk; optional LIST chunk before data.
static size_t build_wav(uint8_t *b, int tag, int ch, int bits, int list, const uint8_t *data, uint32_t len) {
    size_t n = 12;
    memset(b, 0, 128);
    memcpy(b, "RIFF\0\0\0\0WAVE", 12);
    uint32_t fsize = tag == 0xfffe ? 40 : 16;
    memcpy(b + n, "fmt ", 4);
    b[n + 4] = (uint8_t)fsize;
    uint8_t *f = b + n + 8;
    f[0] = tag & 0xff;
    f[1] = (uint8_t)(tag >> 8);
    f[2] = (uint8_t)ch;
    f[4] = 0x44, f[5] = 0xac;  // 44100
    f[12] = (uint8_t)(ch * bits / 8);
    f[14] = (uint8_t)bits;
    if (tag == 0xfffe) memcpy(f + 24, "\x01\0\0\0\0\0\x10\0\x80\0\0\xaa\0\x38\x9b\x71", 16);
    n += 8 + fsize;
    if (list) {  // odd size, so a pad byte follows
        memcpy(b + n, "LIST\x03\0\0\0abc\0", 12);
        n += 12;
    }
    memcpy(b + n, "data", 4);
    b[n + 4] = (uint8_t)len;
    memcpy(b + n + 8, data, len);
    return n + 8 + len;
}

static void test_wav_reader(void) {
    const char *p = "build/test_reader.wav";
    char err[160];
    ux1_wav_reader r;
    double s[16];

    // Round trip through the writer at both depths.
    const uint8_t data[12] = {0x56, 0x34, 0x12, 0xff, 0xff, 0xff, 0, 0, 0x80, 0xff, 0xff, 0x7f};
    for (int bits = 16; bits <= 24; bits += 8) {
        ux1_wav w;
        CHECK(ux1_wav_open(&w, p, 48000, bits, 2) == 0 && ux1_wav_write(&w, data, 12) == 0 && ux1_wav_close(&w) == 0);
        CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) == 0);
        int fb = bits / 4, want = 12 / fb;
        CHECK(r.rate == 48000 && r.bits == bits && r.channels == 2 && r.frames == (uint64_t)want);
        CHECK(ux1_wav_read(&r, s, 1) == 1 && ux1_wav_read(&r, s + 2, 7) == want - 1 && ux1_wav_read(&r, s, 1) == 0);
        ux1_wav_reader_close(&r);
        CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) == 0 && ux1_wav_read(&r, s, 8) == want);
        uint8_t back[12];
        for (int i = 0; i < want; i++) ux1_encode_frame(back + i * fb, s[2 * i], s[2 * i + 1], bits / 8);
        CHECK(memcmp(back, data, 12) == 0);
        ux1_wav_reader_close(&r);
    }

    uint8_t b[128];
    const uint8_t d16[8] = {0x00, 0x40, 0x00, 0xc0, 0x00, 0x20, 0x00, 0x00};
    // Extra chunk, extensible header, and 20 dB of attenuation.
    for (int tag = 1; tag; tag = tag == 1 ? 0xfffe : 0) {
        put_file(p, b, build_wav(b, tag, 2, 16, 1, d16, 8));
        CHECK(ux1_wav_reader_open(&r, p, 20, err, sizeof err) == 0 && r.frames == 2);
        CHECK(ux1_wav_read(&r, s, 8) == 2 && fabs(s[0] - 0.05) < 1e-12 && fabs(s[1] + 0.05) < 1e-12);
        ux1_wav_reader_close(&r);
    }
    // Mono goes to both channels.
    put_file(p, b, build_wav(b, 1, 1, 16, 0, d16, 8));
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) == 0 && r.frames == 4);
    CHECK(ux1_wav_read(&r, s, 8) == 4 && s[0] == 0.5 && s[1] == 0.5 && s[2] == -0.5 && s[3] == -0.5);
    ux1_wav_reader_close(&r);
    // Truncated audio: only the whole frames present are played.
    put_file(p, b, build_wav(b, 1, 2, 16, 0, d16, 8) - 3);
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) == 0 && r.frames == 1);
    CHECK(ux1_wav_read(&r, s, 8) == 1);
    ux1_wav_reader_close(&r);

    // Rejections, each with its own message.
    put_file(p, b, build_wav(b, 3, 2, 32, 0, d16, 8));
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) != 0 && strstr(err, "encoding"));
    put_file(p, b, build_wav(b, 1, 2, 8, 0, d16, 8));
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) != 0 && strstr(err, "bit depth"));
    put_file(p, b, build_wav(b, 1, 3, 16, 0, d16, 6));
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) != 0 && strstr(err, "channel count"));
    put_file(p, b, 30);  // cut inside the fmt chunk
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) != 0 && strstr(err, "truncated"));
    put_file(p, b, build_wav(b, 1, 2, 16, 0, d16, 0));
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) != 0 && strstr(err, "no audio"));
    put_file(p, d16, 8);
    CHECK(ux1_wav_reader_open(&r, p, 0, err, sizeof err) != 0 && strstr(err, "not a WAV"));
    CHECK(ux1_wav_reader_open(&r, "build/nope.wav", 0, err, sizeof err) != 0);
}

// ---------------------------------------------------------------------------
// 4.1 Loopback analysis

#define SECS 5
static float sent_sig[48000 * SECS], cap[48000 * SECS];

static void send_clicks(ux1_clicks *c, uint32_t rate) {
    ux1_clicks_init(c, rate, ux1_level_amplitude(-20));
    for (uint32_t i = 0; i < rate * SECS; i++) sent_sig[i] = (float)ux1_clicks_next(c);
}

// Zero-phase low-pass, then delay, gain and noise.
static void loop(uint32_t n, int delay, double gain, double noise_amp) {
    for (int i = 0; i < (int)n; i++) {
        double v = 0;
        for (int k = -2; k <= 2; k++) {
            int j = i - delay + k;
            if (j >= 0 && j < (int)n) v += sent_sig[j] * (3 - abs(k)) / 9.0;
        }
        cap[i] = (float)(gain * v + noise(noise_amp));
    }
}

static void test_latency(void) {
    ux1_clicks c;
    ux1_latency r;
    const int delays[3] = {0, 37, 500};
    for (int k = 0; k < 2; k++) {
        uint32_t rate = k ? 48000 : 44100, n = rate * SECS;
        send_clicks(&c, rate);
        for (int i = 0; i < 3; i++)
            for (int inv = 0; inv < 2; inv++) {  // the analog path may invert polarity
                loop(n, delays[i], inv ? -1 : 1, 0.001);
                ux1_latency_measure(&r, cap, n, rate, c.onsets, c.count);
                CHECK(r.signal_found && r.sent == 19 && r.detected == 19 && r.stray == 0);
                CHECK(r.min == delays[i] && r.max == delays[i] && r.median == delays[i]);
            }
    }

    uint32_t rate = 44100, n = rate * SECS;
    send_clicks(&c, rate);

    // Extra pulse 150 ms after the third click: a stray, delays unchanged.
    loop(n, 37, 1, 0.001);
    for (int i = 0; i < 44; i++) cap[c.onsets[2] + 6615 + (uint64_t)i] += (float)(0.09 * sin(M_PI * i / 44));
    ux1_latency_measure(&r, cap, n, rate, c.onsets, c.count);
    CHECK(r.detected == 19 && r.stray == 1 && r.min == 37 && r.max == 37);

    // Jitter: delays 100, 110, 120, 100, ...
    memset(cap, 0, sizeof cap);
    for (int k = 0; k < c.count; k++)
        for (int i = 0; i < 44; i++) cap[c.onsets[k] + 100 + (uint64_t)(k % 3 * 10 + i)] = sent_sig[c.onsets[k] + (uint64_t)i];
    ux1_latency_measure(&r, cap, n, rate, c.onsets, c.count);
    CHECK(r.detected == 19 && r.min == 100 && r.median == 110 && r.max == 120);

    // No cable: noise, mains hum, digital silence.
    for (uint32_t i = 0; i < n; i++) cap[i] = (float)noise(0.001);
    ux1_latency_measure(&r, cap, n, rate, c.onsets, c.count);
    CHECK(!r.signal_found && r.sent == 19 && r.detected == 0);
    for (uint32_t i = 0; i < n; i++) cap[i] = (float)(0.007 * sin(2 * M_PI * 50 * i / rate) + noise(0.0005));
    ux1_latency_measure(&r, cap, n, rate, c.onsets, c.count);
    CHECK(!r.signal_found && r.detected == 0);
    memset(cap, 0, sizeof cap);
    ux1_latency_measure(&r, cap, n, rate, c.onsets, c.count);
    CHECK(!r.signal_found);
    ux1_latency_measure(&r, cap, 0, rate, c.onsets, c.count);
    CHECK(!r.signal_found && r.sent == 0);
}

static void test_tone_measure(void) {
    uint32_t rate = 48000, n = rate * SECS, lead = rate / 4;
    ux1_tone_result r;
    for (uint32_t i = 0; i < n; i++)
        cap[i] = (float)((i >= lead + 300 ? 0.1 * sin(2 * M_PI * 440 * i / rate) : 0) + noise(0.001) + 0.01);
    ux1_tone_measure(&r, cap, n, rate, lead);
    CHECK(r.signal_found && fabs(r.hz - 440) < 0.44);
    CHECK(fabs(r.rms_dbfs + 23.01) < 0.1 && fabs(r.peak_dbfs + 20) < 0.3 && r.floor_dbfs < -60);
    for (uint32_t i = 0; i < n; i++) cap[i] = (float)noise(0.001);
    ux1_tone_measure(&r, cap, n, rate, lead);
    CHECK(!r.signal_found);
    ux1_tone_measure(&r, cap, 0, rate, lead);
    CHECK(!r.signal_found && r.hz == 0);
}

// Optional: a mono 16-bit WAV made by another program (argv[1]).
static void test_foreign_wav(const char *path) {
    ux1_wav_reader r;
    char err[160] = "";
    double s[2 * 256];
    int n, total = 0, differ = 0;
    CHECK(ux1_wav_reader_open(&r, path, 0, err, sizeof err) == 0);
    if (!r.f) {
        fprintf(stderr, "%s\n", err);
        return;
    }
    CHECK(r.channels == 1);
    while ((n = ux1_wav_read(&r, s, 256)) > 0) {
        for (int i = 0; i < n; i++) differ += s[2 * i] != s[2 * i + 1];
        total += n;
    }
    CHECK(n == 0 && differ == 0 && (uint64_t)total == r.frames);
    printf("%s: %u Hz, %d-bit, %d frames\n", path, r.rate, r.bits, total);
    ux1_wav_reader_close(&r);
}

int main(int argc, char **argv) {
    test_tone();
    test_env();
    test_encode();
    test_clicks();
    test_wav_reader();
    test_latency();
    test_tone_measure();
    if (argc > 1) test_foreign_wav(argv[1]);

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
