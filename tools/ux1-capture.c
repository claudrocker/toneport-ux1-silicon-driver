// ux1-capture: take control of a TonePort UX1, initialize it, capture audio
// at a chosen alternate setting to WAV and report format-verification data.
// Unlike ux1-discover this tool CHANGES device state; it always returns the
// device to idle (alt 0, interface released) before exiting.
#include "ux1_analysis.h"
#include "ux1_format.h"
#include "ux1_session.h"
#include "ux1_stream.h"
#include "ux1_wav.h"

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SETTLE_US 1000000  // Linux TONEPORT_PCM_DELAY: 1 s between init and streaming

static volatile sig_atomic_t interrupted = 0;
static void on_sigint(int sig) {
    (void)sig;
    interrupted = 1;
}

static void log_stderr(const char *msg) { fprintf(stderr, "ux1-capture: %s\n", msg); }

typedef struct {
    ux1_analysis an;
    ux1_wav wav;
    FILE *raw;
    int io_error;
} capture_ctx;

static void write_frames(void *ctx, const uint8_t *frames, size_t bytes) {
    capture_ctx *c = ctx;
    if (ux1_wav_write(&c->wav, frames, bytes) != 0) c->io_error = 1;
}

static void on_packet(void *ctx, const uint8_t *data, size_t len, int failed) {
    capture_ctx *c = ctx;
    if (c->raw && !failed) {
        uint8_t hdr[2] = {(uint8_t)(len & 0xff), (uint8_t)(len >> 8)};
        if (fwrite(hdr, 1, 2, c->raw) != 2 || (len && fwrite(data, 1, len, c->raw) != len)) c->io_error = 1;
    }
    ux1_analysis_packet(&c->an, data, len, failed, write_frames, c);
}

// ---------------------------------------------------------------------------
// Report

typedef struct {
    const ux1_format *fmt;
    ux1_input input;
    int duplex;
    const char *out_path, *raw_path;
    int have_fw, have_serial;
    uint8_t fw;
    uint32_t serial;
    ux1_stream_result sr;
    const capture_ctx *c;
    int status;
    const char *error;
} report_t;

static void json_str(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') printf("\\%c", *p);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

static void json_num(double v) {
    if (isfinite(v)) printf("%.3f", v);
    else printf("null");
}

static double bus_seconds(const report_t *r) { return r->c->an.packets / 1000.0; }
static double measured_rate(const report_t *r) {
    return bus_seconds(r) > 0 ? r->c->an.audio_bytes / bus_seconds(r) : 0;
}
static double rate_dev_pct(const report_t *r) {
    double e = ux1_expected_byte_rate(r->fmt);
    return (measured_rate(r) - e) / e * 100.0;
}

static void print_json(const report_t *r) {
    const ux1_analysis *a = &r->c->an;
    printf("{\"device\":{\"firmware\":");
    if (r->have_fw) printf("%u", r->fw);
    else printf("null");
    printf(",\"serial\":");
    if (r->have_serial) printf("%u", r->serial);
    else printf("null");
    printf("},\"input\":");
    json_str(ux1_input_name(r->input));
    printf(",\"duplex\":%s,\"alt\":%d", r->duplex ? "true" : "false", r->fmt->alt);
    printf(",\"format\":{\"rate\":%u,\"bits\":%d,\"channels\":%d,\"verified\":%s}", r->fmt->rate, r->fmt->bits,
           UX1_CHANNELS, r->fmt->verified ? "true" : "false");
    printf(",\"max_packet\":{\"in\":%d,\"out\":%d}", r->sr.in_max_packet, r->sr.out_max_packet);
    printf(",\"bus_seconds\":%.3f,\"wall_seconds\":%.3f,\"interrupted\":%s", bus_seconds(r), r->sr.wall_seconds,
           r->sr.interrupted ? "true" : "false");
    printf(",\"packets\":{\"total\":%llu,\"empty\":%llu,\"failed\":%llu,\"min_size\":%u,\"max_size\":%u,"
           "\"sizes\":{",
           (unsigned long long)a->packets, (unsigned long long)a->empty_packets,
           (unsigned long long)a->failed_packets, a->min_size == UINT32_MAX ? 0 : a->min_size, a->max_size);
    for (int i = 0; i < a->hist_len; i++)
        printf("%s\"%u\":%llu", i ? "," : "", a->hist[i].size, (unsigned long long)a->hist[i].count);
    printf("},\"sizes_other\":%llu}", (unsigned long long)a->hist_other);
    printf(",\"audio_bytes\":%llu,\"frames\":%llu,\"leftover_bytes\":%d", (unsigned long long)a->audio_bytes,
           (unsigned long long)a->frames, ux1_analysis_leftover(a));
    printf(",\"byte_rate\":{\"measured\":");
    json_num(measured_rate(r));
    printf(",\"expected\":%u,\"deviation_pct\":", ux1_expected_byte_rate(r->fmt));
    json_num(rate_dev_pct(r));
    printf("},\"channels\":[");
    for (int ch = 0; ch < UX1_CHANNELS; ch++) {
        printf("%s{\"peak_dbfs\":", ch ? "," : "");
        json_num(ux1_analysis_peak_dbfs(a, ch));
        printf(",\"rms_dbfs\":");
        json_num(ux1_analysis_rms_dbfs(a, ch));
        printf(",\"freq_hz\":");
        double f = ux1_analysis_freq(a, ch);
        if (f > 0) json_num(f);
        else printf("null");
        printf("}");
    }
    printf("],\"out\":{\"packets\":%llu,\"failed\":%llu}", (unsigned long long)r->sr.out_packets,
           (unsigned long long)r->sr.out_failed);
    printf(",\"wav\":");
    json_str(r->out_path);
    printf(",\"raw\":");
    if (r->raw_path) json_str(r->raw_path);
    else printf("null");
    printf(",\"error\":");
    if (r->error) json_str(r->error);
    else printf("null");
    printf(",\"exit_status\":%d}\n", r->status);
}

static void print_db(double v) {
    if (isfinite(v)) printf("%7.2f dBFS", v);
    else printf("   -inf dBFS");
}

static void print_human(const report_t *r) {
    const ux1_analysis *a = &r->c->an;
    printf("TonePort UX1 capture\n");
    printf("  Device:     firmware ");
    if (r->have_fw) printf("%u (0x%02x)", r->fw, r->fw);
    else printf("unavailable");
    printf(", serial ");
    if (r->have_serial) printf("%u\n", r->serial);
    else printf("unavailable\n");
    printf("  Input:      %s\n", ux1_input_name(r->input));
    printf("  Mode:       %s\n", r->duplex ? "duplex (silence on EP 0x01)" : "capture only");
    printf("  Alt:        %d, %s format %u Hz, %d-bit, %d ch; max packet IN %d / OUT %d B\n", r->fmt->alt,
           r->fmt->verified ? "verified" : "unverified", r->fmt->rate, r->fmt->bits, UX1_CHANNELS, r->sr.in_max_packet,
           r->sr.out_max_packet);
    printf("  Duration:   %.3f s bus time (%llu packets), %.2f s wall%s\n", bus_seconds(r),
           (unsigned long long)a->packets, r->sr.wall_seconds, r->sr.interrupted ? ", interrupted" : "");
    printf("  Packets:    %llu empty, %llu failed, sizes %u..%u B\n", (unsigned long long)a->empty_packets,
           (unsigned long long)a->failed_packets, a->min_size == UINT32_MAX ? 0 : a->min_size, a->max_size);
    printf("              size histogram:");
    for (int i = 0; i < a->hist_len; i++)
        printf(" %u B x %llu%s", a->hist[i].size, (unsigned long long)a->hist[i].count,
               i + 1 < a->hist_len ? "," : "");
    if (a->hist_other) printf(", other x %llu", (unsigned long long)a->hist_other);
    printf("\n");
    printf("  Byte rate:  %.0f B/s measured, %u B/s expected (%+.2f%%)\n", measured_rate(r),
           ux1_expected_byte_rate(r->fmt), rate_dev_pct(r));
    for (int ch = 0; ch < UX1_CHANNELS; ch++) {
        printf("  Channel %c:  peak ", ch ? 'R' : 'L');
        print_db(ux1_analysis_peak_dbfs(a, ch));
        printf(", rms ");
        print_db(ux1_analysis_rms_dbfs(a, ch));
        double f = ux1_analysis_freq(a, ch);
        if (f > 0) printf(", dominant %.2f Hz\n", f);
        else printf(", dominant -\n");
    }
    printf("  Audio:      %llu bytes, %llu frames, %d leftover bytes\n", (unsigned long long)a->audio_bytes,
           (unsigned long long)a->frames, ux1_analysis_leftover(a));
    if (r->duplex)
        printf("  OUT:        %llu packets, %llu failed\n", (unsigned long long)r->sr.out_packets,
               (unsigned long long)r->sr.out_failed);
    printf("  WAV:        %s\n", r->out_path);
    if (r->raw_path) printf("  Raw dump:   %s\n", r->raw_path);
    if (r->error) printf("  Error:      %s\n", r->error);
    printf("  Result:     %s\n", r->status == UX1_EXIT_OK          ? "ok"
                                 : r->status == UX1_EXIT_NO_AUDIO ? "no audio data"
                                                                  : "error");
}

// ---------------------------------------------------------------------------

static void usage(FILE *f) {
    fprintf(f, "usage: ux1-capture -o FILE.wav [--alt 1-4] [--input instrument|mic|line|inst+mic]\n"
               "                   [--seconds 1-60] [--duplex] [--raw FILE] [--json]\n"
               "       ux1-capture --version\n"
               "exit status: 0 ok, 1 error, 2 not found, 4 busy, 5 no audio data\n");
}

static int parse_int(const char *s, int lo, int hi, int *out) {
    char *end;
    long v = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0' || v < lo || v > hi) return -1;
    *out = (int)v;
    return 0;
}

int main(int argc, char **argv) {
    int alt = 2, seconds = 5, duplex = 0, json = 0;
    ux1_input input = UX1_INPUT_INSTRUMENT;
    const char *out = NULL, *raw = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return UX1_EXIT_OK;
        } else if (!strcmp(a, "--version")) {
            printf("ux1-capture %s\n", UX1_VERSION);
            return UX1_EXIT_OK;
        } else if (!strcmp(a, "--duplex")) duplex = 1;
        else if (!strcmp(a, "--json")) json = 1;
        else if (v && !strcmp(a, "-o")) out = argv[++i];
        else if (v && !strcmp(a, "--raw")) raw = argv[++i];
        else if (v && !strcmp(a, "--alt")) {
            if (parse_int(argv[++i], 1, 4, &alt)) {
                fprintf(stderr, "ux1-capture: --alt must be 1-4\n");
                return UX1_EXIT_ERROR;
            }
        } else if (v && !strcmp(a, "--seconds")) {
            if (parse_int(argv[++i], 1, 60, &seconds)) {
                fprintf(stderr, "ux1-capture: --seconds must be 1-60\n");
                return UX1_EXIT_ERROR;
            }
        } else if (v && !strcmp(a, "--input")) {
            if (ux1_input_parse(argv[++i], &input)) {
                fprintf(stderr, "ux1-capture: --input must be instrument, mic, line or inst+mic\n");
                return UX1_EXIT_ERROR;
            }
        } else {
            usage(stderr);
            return UX1_EXIT_ERROR;
        }
    }
    if (!out) {
        fprintf(stderr, "ux1-capture: -o FILE.wav is required\n");
        usage(stderr);
        return UX1_EXIT_ERROR;
    }
    const ux1_format *fmt = ux1_format_for_alt(alt);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    char err[256] = "";
    ux1_session *s = NULL;
    ux1_session_status st = ux1_session_open(&s, log_stderr, err, sizeof err);
    if (st != UX1_SESSION_OK) {
        fprintf(stderr, "ux1-capture: %s\n", err);
        return st == UX1_SESSION_NOT_FOUND ? UX1_EXIT_NOT_FOUND
               : st == UX1_SESSION_BUSY    ? UX1_EXIT_BUSY
                                           : UX1_EXIT_ERROR;
    }

    static capture_ctx c;
    report_t r = {.fmt = fmt, .input = input, .duplex = duplex, .out_path = out, .raw_path = raw, .c = &c};
    ux1_analysis_init(&c.an, fmt);
    int had_error = 0, reached_stream = 0;

    if (ux1_session_set_alt(s, alt, err, sizeof err) != 0) goto fail;

    // Device info: reported as unavailable on failure, never fatal.
    char ierr[160];
    if (ux1_session_read_data(s, 0x80c2, &r.fw, 1, ierr, sizeof ierr) == 0) r.have_fw = 1;
    else log_stderr(ierr);
    uint8_t sn[4];
    if (ux1_session_read_data(s, 0x80d0, sn, 4, ierr, sizeof ierr) == 0) {
        r.have_serial = 1;
        r.serial = sn[0] | sn[1] << 8 | sn[2] << 16 | (uint32_t)sn[3] << 24;
    } else {
        log_stderr(ierr);
    }

    if (ux1_session_init(s, input, err, sizeof err) != 0) goto fail;
    log_stderr("waiting 1 s for the device to settle");
    usleep(SETTLE_US);
    if (interrupted) {
        snprintf(err, sizeof err, "interrupted before streaming");
        goto fail;
    }

    if (ux1_wav_open(&c.wav, out, fmt->rate, fmt->bits, UX1_CHANNELS) != 0) {
        snprintf(err, sizeof err, "cannot create %s", out);
        goto fail;
    }
    if (raw && !(c.raw = fopen(raw, "wb"))) {
        snprintf(err, sizeof err, "cannot create %s", raw);
        ux1_wav_close(&c.wav);
        goto fail;
    }

    fprintf(stderr, "ux1-capture: capturing %d s at alt %d from '%s'%s...\n", seconds, alt,
            ux1_input_name(input), duplex ? " (duplex)" : "");
    ux1_stream_opts so = {.seconds = seconds, .duplex = duplex, .on_packet = on_packet, .ctx = &c,
                          .interrupted = &interrupted};
    reached_stream = 1;
    if (ux1_stream_run(s, fmt, &so, &r.sr, err, sizeof err) != 0) had_error = 1;
    ux1_session_close(s);  // idle before writing files and reporting
    s = NULL;

    if (ux1_wav_close(&c.wav) != 0) c.io_error = 1;
    if (c.raw && fclose(c.raw) != 0) c.io_error = 1;
    if (c.io_error && !had_error) {
        had_error = 1;
        snprintf(err, sizeof err, "writing output files failed");
    }

fail:
    if (s) ux1_session_close(s);
    if (!reached_stream) {
        fprintf(stderr, "ux1-capture: %s\n", err);
        return UX1_EXIT_ERROR;
    }
    r.status = ux1_capture_exit_status(had_error, c.an.audio_bytes);
    r.error = had_error ? err : NULL;
    if (json) print_json(&r);
    else print_human(&r);
    return r.status;
}
