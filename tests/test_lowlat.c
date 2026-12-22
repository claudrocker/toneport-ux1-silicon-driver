// Unit tests for the portable parts of the low-latency path: vendor protocol
// against a simulated device, frame accounting and clock, dropout detector,
// monitoring chain. No hardware.
#include "ux1_dropout.h"
#include "ux1_frames.h"
#include "ux1_loopback.h"
#include "ux1_monitor.h"
#include "ux1_protocol.h"
#include "ux1_signal.h"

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
// 1.1 Vendor protocol against a simulated device

typedef struct {
    uint16_t values[16], indexes[16];
    uint8_t payload[8];
    int n;               // OUT requests seen
    int busy_polls;      // polls answered with 0xff before the status is ready
    uint8_t status;      // status after a write
    int read_len_delta;  // error in the reported read length
    int fail_value;      // OUT value that fails, or -1
    int pending_read;
    int polls;
    unsigned waited_us;
} fake_dev;

static int fake_out(void *ctx, uint8_t req, uint16_t value, uint16_t index, const uint8_t *data, uint16_t len) {
    fake_dev *d = ctx;
    CHECK(req == 0x67);
    if (value == d->fail_value) return -7;
    if (d->n < 16) d->values[d->n] = value, d->indexes[d->n] = index, d->n++;
    if (len && len <= sizeof d->payload) memcpy(d->payload, data, len);
    d->pending_read = (value & 0xff) == 0x21 ? value >> 8 : 0;
    d->polls = 0;
    return len;
}

static int fake_in(void *ctx, uint8_t req, uint16_t value, uint16_t index, uint8_t *data, uint16_t len) {
    fake_dev *d = ctx;
    CHECK(req == 0x67 && index == 0);
    if (value == 0x0012) {
        CHECK(len == 1);
        if (d->polls++ < d->busy_polls) data[0] = 0xff;
        else data[0] = d->pending_read ? (uint8_t)(d->pending_read + d->read_len_delta) : d->status;
        return 1;
    }
    CHECK(value == 0x0013);
    for (int i = 0; i < len; i++) data[i] = (uint8_t)(0xa0 + i);
    return len;
}

static const char *fake_strerror(void *ctx, int e) {
    (void)ctx;
    return e == -7 ? "simulated failure" : "?";
}
static void fake_delay(void *ctx, unsigned us) { ((fake_dev *)ctx)->waited_us += us; }

static ux1_transport fake(fake_dev *d) {
    *d = (fake_dev){.fail_value = -1};
    return (ux1_transport){fake_out, fake_in, fake_strerror, fake_delay, d, NULL};
}

static void test_protocol(void) {
    fake_dev d;
    char err[160] = "";
    ux1_transport t = fake(&d);
    d.busy_polls = 3;
    CHECK(ux1_proto_init(&t, UX1_INPUT_LINE, 0x11223344, err, sizeof err) == 0);
    CHECK(d.n == 3 && d.values[0] == 0x0022 && d.indexes[0] == 0x80c6);
    CHECK(d.values[1] == 0x0301 && d.indexes[1] == 0 && d.values[2] == 0x0801);
    CHECK(!memcmp(d.payload, "\x44\x33\x22\x11", 4));

    // Never acknowledged: gives up after about 100 ms and stops the sequence.
    t = fake(&d);
    d.busy_polls = 1000;
    CHECK(ux1_proto_init(&t, UX1_INPUT_INSTRUMENT, 1, err, sizeof err) == -1);
    CHECK(strstr(err, "still busy") && d.n == 1 && d.waited_us == 100000);

    t = fake(&d);
    d.status = 5;
    CHECK(ux1_proto_init(&t, UX1_INPUT_INSTRUMENT, 1, err, sizeof err) == -1);
    CHECK(strstr(err, "status 5") && d.n == 1);

    t = fake(&d);
    d.fail_value = 0x0301;
    CHECK(ux1_proto_init(&t, UX1_INPUT_INSTRUMENT, 1, err, sizeof err) == -1);
    CHECK(strstr(err, "0x0301") && strstr(err, "simulated failure") && d.n == 1);

    uint8_t b[4] = {0};
    t = fake(&d);
    CHECK(ux1_proto_read_data(&t, 0x80d0, b, 4, err, sizeof err) == 0);
    CHECK(d.values[0] == 0x0421 && d.indexes[0] == 0x80d0 && b[0] == 0xa0 && b[3] == 0xa3);
    t = fake(&d);
    d.read_len_delta = -1;
    CHECK(ux1_proto_read_data(&t, 0x80d0, b, 4, err, sizeof err) == -1 && strstr(err, "reported 3 bytes"));

    ux1_input in;
    CHECK(ux1_input_parse("MIC", &in) == 0 && in == UX1_INPUT_MIC && ux1_input_parse("x", &in) == -1);
}

// ---------------------------------------------------------------------------
// 1.2 Frames, accounting, clock

static void test_frames(void) {
    uint64_t sum = 0;
    for (uint64_t n = 0; n < 600000; n++) {  // 10 minutes
        int k = ux1_frame_len(44100, n);
        if (k != 44 && k != 45) CHECK(!"packet size");
        if (ux1_frame_pos(44100, n) != sum) CHECK(!"position");
        sum += (uint64_t)k;
    }
    CHECK(sum == 44100ull * 600 && ux1_frame_pos(44100, 600000) == sum);
    CHECK(ux1_frame_len(48000, 12345) == 48);

    ux1_acct a;
    CHECK(ux1_acct_init(&a, 10000) == 0);
    for (uint64_t n = 0; n < 10010; n++)  // marks past the end are ignored
        if (n < 500 || n >= 505) ux1_acct_mark(&a, n, UX1_FR_DONE);
    ux1_acct_totals t = ux1_acct_count(&a, 10000);
    CHECK(t.transferred == 9995 && t.missed == 5 && t.failed == 0 && t.late == 0);
    // Late output still transfers; a failed frame is not also transferred.
    ux1_acct_mark(&a, 7, UX1_FR_LATE);
    ux1_acct_mark(&a, 8, UX1_FR_FAILED);
    t = ux1_acct_count(&a, 10000);
    CHECK(t.transferred == 9994 && t.late == 1 && t.failed == 1 && t.missed == 5);
    t = ux1_acct_count(&a, 400);  // interrupted run
    CHECK(t.transferred == 399 && t.missed == 0);
    ux1_acct_free(&a);
}

static void test_blank(void) {
    for (int bps = 2; bps <= 3; bps++) {
        uint8_t b[300];
        ux1_blank_fill(b, 47 * 2 * bps, bps);
        CHECK(ux1_blank_used(b, 47 * 2 * bps, bps) == 0);
        memset(b, 0, (size_t)(44 * 2 * bps));  // digital silence counts as received
        CHECK(ux1_blank_used(b, 47 * 2 * bps, bps) == 44 * 2 * bps);
        ux1_encode_frame(b + 44 * 2 * bps, -1.0, -1.0, bps);  // so does clipped audio
        CHECK(ux1_blank_used(b, 47 * 2 * bps, bps) == 45 * 2 * bps);
    }
}

static void test_in_anchor(void) {
    // The device's 45-sample packets fall on other frames than ours (phase 7).
    ux1_in_anchor a;
    ux1_in_anchor_init(&a, 44100);
    uint64_t truth = 0;
    for (uint64_t n = 0; n < 60000; n++) {
        int k = ux1_frame_len(44100, n + 7), lost = n % 1000 == 500 || (n > 30000 && n < 30200);
        uint64_t at = ux1_in_anchor_next(&a, n, lost ? -1 : k);
        if (llabs((long long)(at - truth)) > 1) CHECK(!"anchor drifted");
        if (n < 500) CHECK(at == truth);
        truth += (uint64_t)k;
    }
}

static void test_clock(void) {
    // The bus runs 180 ppm fast against the host; readings are up to 200 us late, some far worse.
    const double ns = 1e6 * (1 - 180e-6);
    ux1_clock c;
    ux1_clock_init(&c);
    double worst = 0;
    for (int i = 0; i < 2000; i++) {
        uint64_t frame = 5000000 + (uint64_t)i * 25;
        double truth = 9e12 + i * 25 * ns;
        double jitter = 200e3 * rand() / RAND_MAX + (i % 40 == 39 ? 3e6 : 0);
        ux1_clock_push(&c, frame, (uint64_t)(truth + jitter));
        if (i < 60) continue;
        // 64 frames ahead; readings average 100 us late, which no fit can see.
        double e = (double)ux1_clock_host(&c.fit, frame + 64) - (truth + 64 * ns + 100e3);
        if (fabs(e) > worst) worst = fabs(e);
    }
    CHECK(worst < 60e3);
    CHECK(fabs(c.fit.ns_per_frame - ns) < 40);
    CHECK(c.fit.rms_ns > 20e3 && c.fit.rms_ns < 120e3);
    uint64_t f = 5000000 + 50010, h = ux1_clock_host(&c.fit, f);
    CHECK(fabs(ux1_clock_frames_since(&c.fit, f, h)) < 1e-3);
    CHECK(fabs(ux1_clock_frames_since(&c.fit, f - 5, h) - 5) < 1e-3);
}

// ---------------------------------------------------------------------------
// 1.3 Dropout detector

#define TONE_N 132300  // 3 s at 44.1 kHz
static float tone_buf[TONE_N];

// skip > 0 drops samples at `at`, skip < 0 repeats them, gap silences them.
static void make_tone(int at, int skip, int gap, double noise_amp, double wander_db) {
    for (int i = 0; i < TONE_N; i++) {
        int src = i >= at ? i + skip : i;
        double amp = 0.4 * pow(10, wander_db * sin(2 * M_PI * 0.7 * i / 44100) / 20);
        double v = amp * sin(2 * M_PI * 440.0 * src / 44100 + 0.3) + 0.002 + noise(noise_amp);
        tone_buf[i] = (float)(gap && i >= at && i < at + gap ? noise(noise_amp) : v);
    }
}

static void test_dropout(void) {
    const double quiet = 0.0005, loud = 0.004;  // docs/runs: floors around -70 dBFS, and far worse
    ux1_dropouts r;
    make_tone(0, 0, 0, quiet, 0);
    CHECK(ux1_dropout_scan(&r, tone_buf, TONE_N, 44100, 440) == 0 && r.count == 0);
    CHECK(fabs(r.amplitude - 0.4) < 0.01);
    make_tone(0, 0, 0, loud, 0.9);
    CHECK(ux1_dropout_scan(&r, tone_buf, TONE_N, 44100, 440) == 0 && r.count == 0);

    const int slips[] = {44, -44, 353, -353, 2822, -2822};  // 1, 8 and 64 ms, both ways
    for (int i = 0; i < 6; i++) {
        make_tone(60000, slips[i], 0, loud, 0.5);
        CHECK(ux1_dropout_scan(&r, tone_buf, TONE_N, 44100, 440) == 0 && r.count == 1);
        CHECK(labs((long)r.first - 60000) <= 88);
    }
    const int gaps[] = {44, 353, 4410};
    for (int i = 0; i < 3; i++) {
        make_tone(60000, 0, gaps[i], quiet, 0);
        CHECK(ux1_dropout_scan(&r, tone_buf, TONE_N, 44100, 440) == 0 && r.count == 1);
        CHECK(labs((long)r.first - 60000) <= 88);
    }
    CHECK(ux1_dropout_scan(&r, tone_buf, 500, 44100, 440) == -1);
}

// ---------------------------------------------------------------------------
// 1.4 Monitoring

static void test_monitor(void) {
    const double ceiling = pow(10, -6 / 20.0);
    ux1_monitor m;
    // Full scale at 0 dB: never above the ceiling, and recognized as runaway.
    ux1_monitor_init(&m, 44100, 0);
    double worst = 0;
    int stopped = -1;
    for (int i = 0; i < 44100 && stopped < 0; i++) {
        double y = ux1_monitor_next(&m, i % 100 < 50 ? 1.0 : -1.0);
        if (fabs(y) > worst) worst = fabs(y);
        if (ux1_monitor_done(&m)) stopped = i;
    }
    CHECK(worst <= ceiling && worst > ceiling * 0.95);
    CHECK(m.runaway && stopped > 22050 && stopped < 44100);
    CHECK(ux1_monitor_next(&m, 1.0) == 0);

    // Quiet input: exact gain, faded in, no runaway; the release fades to silence.
    ux1_monitor_init(&m, 44100, -20);
    double prev = 0, step = 0;
    for (int i = 0; i < 88200; i++) {
        double y = ux1_monitor_next(&m, 0.5);
        if (fabs(y - prev) > step) step = fabs(y - prev);
        prev = y;
    }
    CHECK(fabs(prev - 0.05) < 1e-9 && step < 0.0001 && !m.runaway && !ux1_monitor_done(&m));
    ux1_monitor_release(&m);
    int n = 0;
    while (!ux1_monitor_done(&m) && n < 44100) {
        double y = ux1_monitor_next(&m, 0.5);
        if (fabs(y - prev) > step) step = fabs(y - prev);
        prev = y, n++;
    }
    CHECK(n == 2205 && step < 0.0001 && prev == 0);

    // Hard strums at the limiter, decaying in between, are not feedback.
    ux1_monitor_init(&m, 44100, 0);
    for (int i = 0; i < 44100 * 5; i++)
        ux1_monitor_next(&m, exp(-(i % 22050) / 6000.0) * sin(2 * M_PI * 196.0 * i / 44100));
    CHECK(!m.runaway);
}

static void test_line(void) {
    static ux1_delay_line l;
    ux1_line_init(&l, 90);
    for (uint64_t i = 0; i < 20000; i++) {
        if (i < 12000 || i >= 12500) ux1_line_put(&l, i, (double)(i % 1000 + 1));
        double got = ux1_line_get(&l, i + 80), want = i < 10 ? 0 : (double)((i - 10) % 1000 + 1);
        if (i >= 12010 && i < 12510) want = 0;  // lost input is silence, not old audio
        if (got != want) CHECK(!"delay line");
    }
    CHECK(ux1_line_get(&l, 20090) == 0 && ux1_line_get(&l, 20089) == 1000);
}

static void test_probe(void) {
    enum { LEN = 8820, LAG = 882 };
    static float burst[LEN], x[LEN + LAG];
    CHECK(ux1_probe_len(44100) == LEN);
    ux1_probe_fill(burst, LEN, 1);
    double peak = 0, mean = 0;
    for (int i = 0; i < LEN; i++) peak = fmax(peak, fabs(burst[i])), mean += burst[i];
    CHECK(peak <= pow(10, -50 / 20.0) && fabs(mean / LEN) < peak * 0.05);

    // guitar: decaying harmonics near full level. cable: the burst 153 samples later, +24 dB.
    for (int k = 0; k < 8; k++) {
        int guitar = k & 1, cable = k & 2, crosstalk = k & 4;
        for (int i = 0; i < LEN + LAG; i++) {
            double v = noise(0.0005);
            if (guitar)
                for (int h = 1; h <= 6; h++) v += 0.2 / h * exp(-i / 30000.0) * sin(2 * M_PI * 110.3 * h * i / 44100);
            if (i >= 153 && i - 153 < LEN) v += burst[i - 153] * ((cable ? 15.8 : 0) + (crosstalk ? 0.003 : 0));
            x[i] = (float)v;
        }
        ux1_probe_result r;
        CHECK(ux1_probe_find(&r, x, burst, LEN, LAG) == 0);
        CHECK(r.found == !!cable);
        if (cable) CHECK(r.lag == 153 && fabs(r.gain_db - 24) < 1.5);
    }
    memset(x, 0, sizeof x);
    ux1_probe_result r;
    CHECK(ux1_probe_find(&r, x, burst, LEN, LAG) == 0 && !r.found);
}

// ---------------------------------------------------------------------------
// 4.1 Loopback signal and verdict

static void test_loopback(void) {
    ux1_loop_signal s;
    CHECK(ux1_loop_render(&s, 44100, 5, -32) == 0 && s.len == 220500 && s.clicks1 == 4 && s.clicks2 == 4);
    double peak = 0, step = 0;
    for (size_t i = 0; i < s.len; i++) {
        peak = fmax(peak, fabs(s.samples[i]));
        if (i) step = fmax(step, fabs(s.samples[i] - s.samples[i - 1]));
    }
    CHECK(peak <= pow(10, -32 / 20.0) && step < peak * 0.08);  // fades: no jumps
    float *x = calloc(s.len, sizeof *x);
    enum { CLEAN, SHIFT2, LOSE_MS, NO_TONE, SILENT, KINDS };
    for (int kind = 0; kind < KINDS; kind++) {
        for (size_t i = 0; i < s.len; i++) {
            size_t d = 153 + (kind == SHIFT2 && i > s.part2 + 2000 ? 44 : 0);
            double v = i >= d ? s.samples[i - d] * 15.8 : 0;
            if (kind == LOSE_MS && i >= 100000 && i < 100044) v = 0;
            if (kind == NO_TONE && i > s.tone_start && i < s.part2 + 1000) v = 0;
            if (kind == SILENT) v = 0;
            x[i] = (float)(v + noise(0.0003));
        }
        ux1_loop_result r;
        CHECK(ux1_loop_evaluate(&r, &s, x) == 0);
        const char *f = ux1_loop_fault(&r);
        if (kind == CLEAN) CHECK(!f && r.min == 153 && r.max == 153 && r.shift == 0 && r.detected == 8);
        if (kind == SHIFT2) CHECK(f && strstr(f, "delay") && r.shift == 44);
        if (kind == LOSE_MS) CHECK(f && r.dropouts == 1 && fabs(r.first_dropout_s - 100000 / 44100.0) < 0.003);
        if (kind == NO_TONE) CHECK(f && strstr(f, "tone"));
        if (kind == SILENT) CHECK(f && !r.signal_found);
    }
    free(x);
    ux1_loop_free(&s);
}

int main(void) {
    srand(1);
    test_protocol();
    test_frames();
    test_blank();
    test_in_anchor();
    test_clock();
    test_dropout();
    test_monitor();
    test_line();
    test_probe();
    test_loopback();
    printf("test_lowlat: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
