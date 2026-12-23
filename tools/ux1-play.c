// ux1-play: play a tone or a WAV file through a TonePort UX1, or run a
// loopback test (UX1 output cabled to its instrument input) that measures the
// returned signal and the round-trip latency.
// Like ux1-capture it CHANGES device state and always returns the device to
// idle (alt 0, interface released) before exiting.
#include "ux1_analysis.h"
#include "ux1_format.h"
#include "ux1_latency.h"
#include "ux1_session.h"
#include "ux1_signal.h"
#include "ux1_stream.h"
#include "ux1_wav.h"

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SETTLE_US 1000000  // Linux TONEPORT_PCM_DELAY: 1 s between init and streaming
#define INSTRUMENT_CH 1    // the instrument input arrives at full level on R (H6)

static volatile sig_atomic_t interrupted = 0;
static void on_sigint(int sig) {
    (void)sig;
    interrupted = 1;
}

static void log_stderr(const char *msg) { fprintf(stderr, "ux1-play: %s\n", msg); }

typedef enum { SRC_TONE, SRC_WAV, SRC_CLICK } source_kind;
typedef enum { CH_BOTH, CH_LEFT, CH_RIGHT } channel_sel;
static const char *const channel_names[] = {"both", "left", "right"};

typedef struct {
    // Playback
    const ux1_format *fmt;
    source_kind src;
    channel_sel channel;
    ux1_tone tone;
    ux1_clicks clicks;
    ux1_wav_reader wav;
    ux1_env env;
    int read_error;
    // Loopback capture
    ux1_analysis an;
    float *in[UX1_CHANNELS];
    size_t in_len, in_cap;
    ux1_wav out;
    int write_error;
} play_ctx;

static int out_fill(void *ctx, uint8_t *buf, int frames) {
    play_ctx *c = ctx;
    int fb = ux1_frame_bytes(c->fmt), n = 0;
    if (interrupted) ux1_env_release(&c->env);
    for (; n < frames && !ux1_env_done(&c->env); n++) {
        double s[2] = {0, 0};
        if (c->src == SRC_WAV) {
            int got = ux1_wav_read(&c->wav, s, 1);
            if (got < 0) c->read_error = 1;
            if (got != 1) break;
        } else if (c->src == SRC_CLICK) {
            s[0] = s[1] = ux1_clicks_next(&c->clicks);
        } else if (c->env.pos >= c->env.start) {
            double v = ux1_tone_next(&c->tone);
            if (c->channel != CH_RIGHT) s[0] = v;
            if (c->channel != CH_LEFT) s[1] = v;
        }
        double g = ux1_env_next(&c->env);
        ux1_encode_frame(buf + n * fb, s[0] * g, s[1] * g, c->fmt->bytes_per_sample);
    }
    return n;
}

static void keep_frames(void *ctx, const uint8_t *p, size_t bytes) {
    play_ctx *c = ctx;
    int bps = c->fmt->bytes_per_sample;
    if (c->out.f && ux1_wav_write(&c->out, p, bytes) != 0) c->write_error = 1;
    for (size_t off = 0; off < bytes && c->in_len < c->in_cap; off += (size_t)ux1_frame_bytes(c->fmt), c->in_len++)
        for (int ch = 0; ch < UX1_CHANNELS; ch++)
            c->in[ch][c->in_len] =
                (float)(ux1_decode_sample(p + off + (size_t)(ch * bps), bps) / ux1_full_scale(c->fmt->bits));
}

static void on_packet(void *ctx, const uint8_t *data, size_t len, int failed) {
    play_ctx *c = ctx;
    ux1_analysis_packet(&c->an, data, len, failed, keep_frames, c);
}

// ---------------------------------------------------------------------------
// Report

typedef struct {
    const play_ctx *c;
    int loopback;
    double hz, level, atten;
    const char *wav_path, *out_path;
    int xfers, pkts;
    int have_fw, have_serial;
    uint8_t fw;
    uint32_t serial;
    ux1_stream_result sr;
    ux1_latency lat;
    ux1_tone_result tone[UX1_CHANNELS];
    int status;
    const char *error;
} report_t;

static void json_str(const char *s) {
    if (!s) {
        printf("null");
        return;
    }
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

static void json_field(const char *name, double v) {
    printf(",\"%s\":", name);
    json_num(v);
}

static double bus_seconds(const report_t *r) { return (double)r->sr.out_packets / 1000.0; }

// Frames per second of wall-clock time: falls below nominal if the bus skipped packets.
static double measured_rate(const report_t *r) {
    double s = bus_seconds(r) + r->sr.out_slip_ms / 1000.0;
    return r->sr.out_packets && s > 0 ? (double)r->sr.out_frames / s : 0;
}

static const char *status_name(int st) {
    return st == UX1_EXIT_OK            ? "ok"
           : st == UX1_EXIT_NO_AUDIO    ? "no audio data"
           : st == UX1_EXIT_NO_LOOPBACK ? "no loopback signal"
                                        : "error";
}

static double ms(const report_t *r, double frames) { return frames * 1000.0 / r->c->fmt->rate; }

static void print_json(const report_t *r) {
    const play_ctx *c = r->c;
    printf("{\"device\":{\"firmware\":");
    if (r->have_fw) printf("%u", r->fw);
    else printf("null");
    printf(",\"serial\":");
    if (r->have_serial) printf("%u", r->serial);
    else printf("null");
    printf("},\"mode\":\"%s\",\"alt\":%d,\"format\":{\"rate\":%u,\"bits\":%d,\"channels\":%d}",
           r->loopback ? "loopback" : "playback", c->fmt->alt, c->fmt->rate, c->fmt->bits, UX1_CHANNELS);
    if (c->src == SRC_WAV) {
        printf(",\"source\":{\"type\":\"wav\",\"path\":");
        json_str(r->wav_path);
        json_field("attenuation_db", r->atten);
    } else {
        printf(",\"source\":{\"type\":\"%s\"", c->src == SRC_TONE ? "tone" : "click");
        if (c->src == SRC_TONE) json_field("hz", r->hz);
        json_field("level_dbfs", r->level);
        printf(",\"channel\":\"%s\"", channel_names[c->channel]);
    }
    printf("},\"queue\":{\"transfers\":%d,\"packets_per_transfer\":%d,\"ms\":%d}", r->xfers, r->pkts,
           r->xfers * r->pkts);
    printf(",\"out\":{\"packets\":%llu,\"failed\":%llu,\"frames\":%llu", (unsigned long long)r->sr.out_packets,
           (unsigned long long)r->sr.out_failed, (unsigned long long)r->sr.out_frames);
    json_field("measured_frame_rate", measured_rate(r));
    printf(",\"expected_frame_rate\":%u", c->fmt->rate);
    json_field("slip_ms", r->sr.out_slip_ms);
    printf(",\"submit_retries\":%llu", (unsigned long long)r->sr.submit_retries);
    printf("},\"bus_seconds\":%.3f,\"wall_seconds\":%.3f,\"interrupted\":%s", bus_seconds(r), r->sr.wall_seconds,
           r->sr.interrupted ? "true" : "false");
    if (r->loopback) {
        printf(",\"in\":{\"packets\":%llu,\"empty\":%llu,\"failed\":%llu,\"frames\":%llu",
               (unsigned long long)c->an.packets, (unsigned long long)c->an.empty_packets,
               (unsigned long long)c->an.failed_packets, (unsigned long long)c->an.frames);
        json_field("slip_ms", r->sr.in_slip_ms);
        printf(",\"wav\":");
        json_str(r->out_path);
        printf("},\"signal_found\":%s",
               (c->src == SRC_CLICK ? r->lat.signal_found : r->tone[INSTRUMENT_CH].signal_found) ? "true" : "false");
        if (c->src == SRC_CLICK) {
            const ux1_latency *l = &r->lat;
            printf(",\"clicks\":{\"sent\":%d,\"detected\":%d,\"stray\":%d", l->sent, l->detected, l->stray);
            json_field("floor_dbfs", ux1_dbfs(l->floor_rms));
            json_field("peak_dbfs", ux1_dbfs(l->peak));
            double v[3] = {l->min, l->median, l->max};
            const char *names[3] = {"min", "median", "max"};
            for (int u = 0; u < 2; u++) {
                printf(",\"delay_%s\":", u ? "ms" : "frames");
                if (!l->detected) {
                    printf("null");
                    continue;
                }
                for (int i = 0; i < 3; i++) {
                    printf("%s\"%s\":", i ? "," : "{", names[i]);
                    json_num(u ? ms(r, v[i]) : v[i]);
                }
                printf("}");
            }
            printf("}");
        } else {
            printf(",\"channels\":[");
            for (int ch = 0; ch < UX1_CHANNELS; ch++) {
                const ux1_tone_result *t = &r->tone[ch];
                printf("%s{\"freq_hz\":", ch ? "," : "");
                json_num(t->hz > 0 ? t->hz : NAN);
                json_field("peak_dbfs", t->peak_dbfs);
                json_field("rms_dbfs", t->rms_dbfs);
                json_field("floor_dbfs", t->floor_dbfs);
                printf("}");
            }
            printf("]");
        }
    }
    printf(",\"error\":");
    json_str(r->error);
    printf(",\"exit_status\":%d}\n", r->status);
}

static void print_human(const report_t *r) {
    const play_ctx *c = r->c;
    printf("TonePort UX1 %s\n", r->loopback ? "loopback test" : "playback");
    printf("  Device:     firmware ");
    if (r->have_fw) printf("%u (0x%02x)", r->fw, r->fw);
    else printf("unavailable");
    printf(", serial ");
    if (r->have_serial) printf("%u\n", r->serial);
    else printf("unavailable\n");
    printf("  Alt:        %d, %u Hz, %d-bit, %d ch\n", c->fmt->alt, c->fmt->rate, c->fmt->bits, UX1_CHANNELS);
    if (c->src == SRC_WAV) printf("  Source:     %s, attenuated %.1f dB\n", r->wav_path, r->atten);
    else if (c->src == SRC_TONE)
        printf("  Source:     %.2f Hz tone, %.1f dBFS, channel %s\n", r->hz, r->level, channel_names[c->channel]);
    else printf("  Source:     click every 250 ms, %.1f dBFS, channel both\n", r->level);
    printf("  Queue:      %d transfers x %d packets = %d ms\n", r->xfers, r->pkts, r->xfers * r->pkts);
    printf("  Duration:   %.3f s bus time, %.2f s wall%s\n", bus_seconds(r), r->sr.wall_seconds,
           r->sr.interrupted ? ", interrupted" : "");
    printf("  OUT:        %llu packets, %llu failed, %llu frames\n", (unsigned long long)r->sr.out_packets,
           (unsigned long long)r->sr.out_failed, (unsigned long long)r->sr.out_frames);
    printf("  Frame rate: %.1f/s measured, %u/s expected (OUT slip %+.1f ms)\n", measured_rate(r), c->fmt->rate,
           r->sr.out_slip_ms);
    if (r->sr.submit_retries)
        printf("  Retries:    %llu late submissions retried\n", (unsigned long long)r->sr.submit_retries);
    if (r->loopback) {
        printf("  IN:         %llu packets, %llu empty, %llu failed, %llu frames (slip %+.1f ms)\n",
               (unsigned long long)c->an.packets, (unsigned long long)c->an.empty_packets,
               (unsigned long long)c->an.failed_packets, (unsigned long long)c->an.frames, r->sr.in_slip_ms);
        if (c->src == SRC_CLICK) {
            const ux1_latency *l = &r->lat;
            printf("  Clicks:     %d sent, %d detected, %d stray (channel R peak %.2f dBFS, floor %.2f dBFS rms)\n",
                   l->sent, l->detected, l->stray, ux1_dbfs(l->peak), ux1_dbfs(l->floor_rms));
            if (l->detected)
                printf("  Delay:      min %.0f, median %.1f, max %.0f frames = %.3f / %.3f / %.3f ms\n", l->min,
                       l->median, l->max, ms(r, l->min), ms(r, l->median), ms(r, l->max));
        } else {
            for (int ch = 0; ch < UX1_CHANNELS; ch++) {
                const ux1_tone_result *t = &r->tone[ch];
                printf("  Channel %c:  peak %7.2f dBFS, rms %7.2f dBFS, floor %7.2f dBFS, dominant %.2f Hz\n",
                       ch ? 'R' : 'L', t->peak_dbfs, t->rms_dbfs, t->floor_dbfs, t->hz);
            }
        }
        if (r->out_path) printf("  WAV:        %s\n", r->out_path);
        if (r->status == UX1_EXIT_NO_LOOPBACK)
            printf("  No loopback signal was detected: check the cable from a UX1 output to the instrument input.\n");
    }
    if (r->error) printf("  Error:      %s\n", r->error);
    printf("  Result:     %s\n", status_name(r->status));
}

// ---------------------------------------------------------------------------

static void usage(FILE *f) {
    fprintf(f, "usage: ux1-play (--tone HZ | --wav FILE | --loopback [--signal click|tone] [--tone HZ])\n"
               "                [--alt 1-4] [--seconds 1-60] [--level -60..-6 (dBFS)] [--atten 0..60 (dB)]\n"
               "                [--channel both|left|right] [--xfers 1-16] [--pkts 1-16]\n"
               "                [-o CAPTURE.wav] [--json]\n"
               "       ux1-play --version\n"
               "exit status: 0 ok, 1 error, 2 not found, 4 busy, 5 no audio data, 6 no loopback signal\n");
}

static int bad(const char *msg) {
    log_stderr(msg);
    return UX1_EXIT_ERROR;
}

static int parse_num(const char *s, double lo, double hi, double *out) {
    char *end;
    double v = strtod(s, &end);
    if (*s == '\0' || *end != '\0' || !(v >= lo && v <= hi)) return -1;
    *out = v;
    return 0;
}

static int parse_int(const char *s, int lo, int hi, int *out) {
    double v;
    if (parse_num(s, lo, hi, &v) || v != floor(v)) return -1;
    *out = (int)v;
    return 0;
}

int main(int argc, char **argv) {
    int alt = 0, seconds = 5, json = 0, loopback = 0, channel = -1;
    double hz = 0, level = NAN, atten = NAN;
    const char *signal_name = NULL, *wav = NULL, *out = NULL;
    int xfers = UX1_DEFAULT_XFERS, pkts = UX1_DEFAULT_PKTS_PER_XFER;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return UX1_EXIT_OK;
        } else if (!strcmp(a, "--version")) {
            printf("ux1-play %s\n", UX1_VERSION);
            return UX1_EXIT_OK;
        } else if (!strcmp(a, "--json")) json = 1;
        else if (!strcmp(a, "--loopback")) loopback = 1;
        else if (!v) {
            usage(stderr);
            return UX1_EXIT_ERROR;
        } else if (!strcmp(a, "-o")) out = argv[++i];
        else if (!strcmp(a, "--wav")) wav = argv[++i];
        else if (!strcmp(a, "--signal")) {
            signal_name = argv[++i];
            if (strcmp(signal_name, "click") && strcmp(signal_name, "tone")) return bad("--signal must be click or tone");
        } else if (!strcmp(a, "--tone")) {
            if (parse_num(argv[++i], 20, 20000, &hz)) return bad("--tone must be 20-20000 Hz");
        } else if (!strcmp(a, "--alt")) {
            if (parse_int(argv[++i], 1, 4, &alt)) return bad("--alt must be 1-4");
        } else if (!strcmp(a, "--seconds")) {
            if (parse_int(argv[++i], 1, 60, &seconds)) return bad("--seconds must be 1-60");
        } else if (!strcmp(a, "--level")) {
            if (parse_num(argv[++i], -60, -6, &level)) return bad("--level must be -60 to -6 dBFS");
        } else if (!strcmp(a, "--atten")) {
            if (parse_num(argv[++i], 0, 60, &atten)) return bad("--atten must be 0-60 dB");
        } else if (!strcmp(a, "--channel")) {
            i++;
            for (int c = 0; c < 3; c++)
                if (!strcmp(argv[i], channel_names[c])) channel = c;
            if (channel < 0) return bad("--channel must be both, left or right");
        } else if (!strcmp(a, "--xfers")) {
            if (parse_int(argv[++i], 1, UX1_MAX_XFERS, &xfers)) return bad("--xfers must be 1-16");
        } else if (!strcmp(a, "--pkts")) {
            if (parse_int(argv[++i], 1, UX1_MAX_PKTS_PER_XFER, &pkts)) return bad("--pkts must be 1-16");
        } else {
            usage(stderr);
            return UX1_EXIT_ERROR;
        }
    }

    static play_ctx c;
    if (loopback) {
        if (wav) return bad("--loopback plays a click train or a tone, not a WAV file");
        int tone = signal_name ? !strcmp(signal_name, "tone") : hz > 0;
        if (!tone && hz > 0) return bad("--tone cannot be combined with --signal click");
        if (tone && hz == 0) hz = 440;
        c.src = tone ? SRC_TONE : SRC_CLICK;
    } else {
        if (signal_name || out) return bad("--signal and -o need --loopback");
        if (!wav == !(hz > 0)) {
            log_stderr("choose exactly one of --tone, --wav or --loopback");
            usage(stderr);
            return UX1_EXIT_ERROR;
        }
        c.src = wav ? SRC_WAV : SRC_TONE;
    }
    if (c.src == SRC_WAV && !isnan(level)) return bad("--level applies to generated signals; use --atten with --wav");
    if (c.src != SRC_WAV && !isnan(atten)) return bad("--atten applies to --wav; use --level with generated signals");
    if (c.src != SRC_TONE && channel >= 0) return bad("--channel applies to tones only");
    if (isnan(level)) level = -20;
    if (isnan(atten)) atten = 12;
    c.channel = channel < 0 ? CH_BOTH : (channel_sel)channel;

    char err[256] = "";
    if (c.src == SRC_WAV) {
        if (ux1_wav_reader_open(&c.wav, wav, atten, err, sizeof err) != 0) {
            fprintf(stderr, "ux1-play: %s: %s\n", wav, err);
            return UX1_EXIT_ERROR;
        }
        for (int a = 1; a <= 4 && alt == 0; a++) {
            const ux1_format *f = ux1_format_for_alt(a);
            if (f->rate == c.wav.rate && f->bits == c.wav.bits) alt = a;
        }
        if (alt == 0) {
            fprintf(stderr, "ux1-play: %s is %u Hz; the UX1 plays 44100 or 48000 Hz\n", wav, c.wav.rate);
            return UX1_EXIT_ERROR;
        }
        if (ux1_format_for_alt(alt)->rate != c.wav.rate) {
            fprintf(stderr, "ux1-play: %s is %u Hz but alternate setting %d runs at %u Hz\n", wav, c.wav.rate, alt,
                    ux1_format_for_alt(alt)->rate);
            return UX1_EXIT_ERROR;
        }
    }
    if (alt == 0) alt = 2;
    const ux1_format *fmt = c.fmt = ux1_format_for_alt(alt);

    uint64_t total = (uint64_t)seconds * fmt->rate, lead = 0;
    if (c.src == SRC_WAV && c.wav.frames < total) total = c.wav.frames;
    if (loopback) lead = ux1_click_period(fmt->rate);  // silence to measure the noise floor
    ux1_env_init(&c.env, fmt->rate, c.src == SRC_TONE ? lead : 0, total);
    ux1_tone_init(&c.tone, hz, fmt->rate, ux1_level_amplitude(level));
    ux1_clicks_init(&c.clicks, fmt->rate, ux1_level_amplitude(level));
    ux1_analysis_init(&c.an, fmt);
    if (loopback) {
        c.in_cap = (size_t)total + fmt->rate;
        for (int ch = 0; ch < UX1_CHANNELS; ch++)
            if (!(c.in[ch] = calloc(c.in_cap, sizeof(float)))) return bad("out of memory");
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    ux1_session *s = NULL;
    ux1_session_status st = ux1_session_open(&s, log_stderr, err, sizeof err);
    if (st != UX1_SESSION_OK) {
        log_stderr(err);
        return st == UX1_SESSION_NOT_FOUND ? UX1_EXIT_NOT_FOUND
               : st == UX1_SESSION_BUSY    ? UX1_EXIT_BUSY
                                           : UX1_EXIT_ERROR;
    }

    static report_t r;
    r = (report_t){.c = &c, .loopback = loopback, .hz = hz, .level = level, .atten = atten, .wav_path = wav,
                   .out_path = out, .xfers = xfers, .pkts = pkts};
    int had_error = 0;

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

    if (ux1_session_init(s, UX1_INPUT_INSTRUMENT, err, sizeof err) != 0) goto fail;
    if (loopback) log_stderr("loopback: the cable must run from a UX1 output to the instrument input; headphones off");
    log_stderr("waiting 1 s for the device to settle");
    usleep(SETTLE_US);
    if (interrupted) {
        snprintf(err, sizeof err, "interrupted before streaming");
        goto fail;
    }
    if (out && ux1_wav_open(&c.out, out, fmt->rate, fmt->bits, UX1_CHANNELS) != 0) {
        snprintf(err, sizeof err, "cannot create %s", out);
        goto fail;
    }

    fprintf(stderr, "ux1-play: streaming up to %d s at alt %d...\n", seconds, alt);
    ux1_stream_opts so = {.seconds = seconds, .out_fill = out_fill, .no_capture = !loopback, .num_xfers = xfers,
                          .pkts_per_xfer = pkts, .on_packet = on_packet, .ctx = &c, .interrupted = &interrupted};
    if (ux1_stream_run(s, fmt, &so, &r.sr, err, sizeof err) != 0) had_error = 1;
    ux1_session_close(s);  // idle before writing files and reporting

    if (c.out.f && ux1_wav_close(&c.out) != 0) c.write_error = 1;
    if (!had_error && (c.write_error || c.read_error)) {
        had_error = 1;
        snprintf(err, sizeof err, c.read_error ? "reading the WAV file failed" : "writing the captured WAV failed");
    }
    r.status = had_error ? UX1_EXIT_ERROR : UX1_EXIT_OK;
    if (loopback) {
        r.status = ux1_capture_exit_status(had_error, c.an.audio_bytes);
        int found;
        if (c.src == SRC_CLICK) {
            ux1_latency_measure(&r.lat, c.in[INSTRUMENT_CH], c.in_len, fmt->rate, c.clicks.onsets, c.clicks.count);
            found = r.lat.signal_found;
        } else {
            for (int ch = 0; ch < UX1_CHANNELS; ch++)
                ux1_tone_measure(&r.tone[ch], c.in[ch], c.in_len, fmt->rate, lead);
            found = r.tone[INSTRUMENT_CH].signal_found;
        }
        if (r.status == UX1_EXIT_OK && !found) r.status = UX1_EXIT_NO_LOOPBACK;
    }
    r.error = had_error ? err : NULL;
    if (json) print_json(&r);
    else print_human(&r);
    return r.status;

fail:
    ux1_session_close(s);
    log_stderr(err);
    return UX1_EXIT_ERROR;
}
