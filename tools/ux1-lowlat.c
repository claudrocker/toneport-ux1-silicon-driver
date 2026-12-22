// ux1-lowlat: low-latency streaming on a TonePort UX1 through IOKit, without
// libusb. Measures, over a loopback cable, which period and safety margin
// stream cleanly. It CHANGES device state and always returns the device to
// idle (alt 0, interface released) before exiting.
#include "ux1_analysis.h"
#include "ux1_format.h"
#include "ux1_iokit.h"
#include "ux1_loopback.h"
#include "ux1_lowlat.h"

#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SETTLE_MS 1000   // Linux TONEPORT_PCM_DELAY: 1 s between init and streaming
#define INSTRUMENT_CH 1  // the instrument input arrives at full level on R (H6)
#define MAX_SETTINGS 32

static volatile sig_atomic_t interrupted = 0;
static void on_sigint(int sig) {
    (void)sig;
    interrupted = 1;
}

static void log_stderr(const char *msg) { fprintf(stderr, "ux1-lowlat: %s\n", msg); }

// ---------------------------------------------------------------------------
// CPU load: one busy thread per core for the length of a run

typedef struct {
    pthread_t th[64];
    int n;
    _Atomic int stop;
} cpu_load;

static void *burn(void *arg) {
    cpu_load *l = arg;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
    volatile double x = 1;
    while (!atomic_load_explicit(&l->stop, memory_order_relaxed))
        for (int i = 0; i < 10000; i++) x = x * 1.0000001 + 1e-9;
    return NULL;
}

static int load_start(cpu_load *l) {
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    atomic_store(&l->stop, 0);
    for (l->n = 0; l->n < cores && l->n < 64; l->n++)
        if (pthread_create(&l->th[l->n], NULL, burn, l) != 0) return -1;
    return 0;
}

static void load_stop(cpu_load *l) {
    atomic_store(&l->stop, 1);
    while (l->n > 0) pthread_join(l->th[--l->n], NULL);
}

// ---------------------------------------------------------------------------
// Loopback run

typedef struct {
    int period, safety;
} setting;

typedef struct {
    const ux1_format *fmt;
    ux1_loop_signal sig;
    uint8_t *raw;     // received packets, `stride` bytes per frame
    int16_t *raw_len; // -1 = lost
    size_t stride;
    uint64_t frames;
    int fading;       // frames of fade-out left after an interrupt; 0 = not started
} loop_ctx;

#define STOP_FADE 20

static int loop_process(void *ctx, const ux1_ll_frame *f) {
    loop_ctx *c = ctx;
    if (interrupted && !c->fading) c->fading = STOP_FADE + 1;
    int bps = c->fmt->bytes_per_sample;
    uint64_t pos = ux1_frame_pos(c->fmt->rate, f->out_frame);
    double g0 = 1, g1 = 1;
    if (c->fading) {
        g0 = (double)(c->fading - 1) / STOP_FADE;
        g1 = (double)(c->fading > 1 ? c->fading - 2 : 0) / STOP_FADE;
        if (c->fading > 1) c->fading--;
    }
    for (int i = 0; i < f->out_count && pos + (uint64_t)i < c->sig.len; i++) {
        double v = c->sig.samples[pos + (uint64_t)i] * (g0 + (g1 - g0) * i / f->out_count);
        ux1_encode_frame(f->out + i * 2 * bps, v, v, bps);
    }
    return c->fading == 1;
}

static void loop_capture(void *ctx, uint64_t frame, const uint8_t *data, size_t len) {
    loop_ctx *c = ctx;
    if (frame >= c->frames || len > c->stride) return;
    memcpy(c->raw + frame * c->stride, data, len);
    c->raw_len[frame] = (int16_t)len;
}

// Puts the recorded instrument channel at its sample positions; lost packets stay silent.
static float *place_capture(const loop_ctx *c) {
    float *x = calloc(c->sig.len + 64, sizeof *x);
    if (!x) return NULL;
    int bps = c->fmt->bytes_per_sample, fb = ux1_frame_bytes(c->fmt);
    ux1_in_anchor a;
    ux1_in_anchor_init(&a, c->fmt->rate);
    for (uint64_t n = 0; n < c->frames; n++) {
        int count = c->raw_len[n] < 0 ? -1 : c->raw_len[n] / fb;
        uint64_t at = ux1_in_anchor_next(&a, n, count);
        for (int i = 0; i < count && at + (uint64_t)i < c->sig.len; i++)
            x[at + (uint64_t)i] = (float)(ux1_decode_sample(c->raw + n * c->stride + i * fb + INSTRUMENT_CH * bps, bps) /
                                          ux1_full_scale(c->fmt->bits));
    }
    return x;
}

typedef struct {
    setting set;
    int load;
    ux1_ll_result ll;
    ux1_loop_result loop;
    int complete;            // ran to the end, so the audio was evaluated
    char reason[160];        // why it is not clean; empty = clean
} run_report;

static void judge(run_report *r) {
    const ux1_acct_totals *t[2] = {&r->ll.in, &r->ll.out};
    r->reason[0] = '\0';
    for (int d = 0; d < 2 && !r->reason[0]; d++)
        if (t[d]->failed || t[d]->missed || t[d]->late)
            snprintf(r->reason, sizeof r->reason, "%s frames: %llu failed, %llu missed, %llu late",
                     d ? "output" : "input", (unsigned long long)t[d]->failed, (unsigned long long)t[d]->missed,
                     (unsigned long long)t[d]->late);
    const char *f = r->complete ? ux1_loop_fault(&r->loop) : "interrupted";
    if (f) {
        size_t n = strlen(r->reason);
        snprintf(r->reason + n, sizeof r->reason - n, "%s%s", n ? "; " : "", f);
    }
}

typedef struct {
    int alt, seconds, load, stall_processing, stall_usb;
    double level;
} loop_opts;

static int run_loop(ux1_io *io, const ux1_format *fmt, const loop_opts *lo, setting set, run_report *r, char *err,
                    size_t errlen) {
    static loop_ctx c;
    static cpu_load load;
    memset(r, 0, sizeof *r);
    r->set = set;
    r->load = lo->load;
    c = (loop_ctx){.fmt = fmt, .stride = io->max_in, .frames = (uint64_t)lo->seconds * 1000};
    float *x = NULL;
    int rc = -1;
    c.raw = malloc(c.frames * c.stride);
    c.raw_len = malloc(c.frames * sizeof *c.raw_len);
    if (!c.raw || !c.raw_len || ux1_loop_render(&c.sig, fmt->rate, lo->seconds, lo->level) != 0) goto memory;
    for (uint64_t n = 0; n < c.frames; n++) c.raw_len[n] = -1;

    ux1_ll_opts o = {.period_ms = set.period, .safety_ms = set.safety, .frames = c.frames, .process = loop_process,
                     .capture = loop_capture, .ctx = &c, .stall_processing_ms = lo->stall_processing,
                     .stall_usb_ms = lo->stall_usb};
    if (lo->load && load_start(&load) != 0) {
        load_stop(&load);
        snprintf(err, errlen, "cannot start the CPU load");
        goto out;
    }
    rc = ux1_ll_run(io, fmt, &o, &r->ll, err, errlen);
    if (lo->load) load_stop(&load);
    if (rc != 0) goto out;
    r->complete = r->ll.frames == c.frames;
    if (r->complete) {
        x = place_capture(&c);
        if (!x || ux1_loop_evaluate(&r->loop, &c.sig, x) != 0) goto memory;
    }
    judge(r);
    goto out;
memory:
    rc = -1;
    snprintf(err, errlen, "out of memory");
out:
    free(x);
    free(c.raw);
    free(c.raw_len);
    ux1_loop_free(&c.sig);
    return rc;
}

// ---------------------------------------------------------------------------
// Reports

typedef struct {
    int have_fw, have_serial;
    uint8_t fw;
    uint32_t serial;
} device_info;

static void json_num(const char *name, double v) {
    if (isfinite(v)) printf("\"%s\":%.3f", name, v);
    else printf("\"%s\":null", name);
}

static void json_str(const char *name, const char *s) {
    printf("\"%s\":", name);
    if (!s || !*s) {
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

static void json_device(const device_info *d) {
    printf("\"device\":{\"firmware\":");
    if (d->have_fw) printf("%u", d->fw);
    else printf("null");
    printf(",\"serial\":");
    if (d->have_serial) printf("%u", d->serial);
    else printf("null");
    printf("}");
}

static void json_streams(const ux1_ll_result *l) {
    printf("\"start_frame\":%llu,\"frames\":%llu", (unsigned long long)l->start_frame, (unsigned long long)l->frames);
    for (int d = 0; d < 2; d++) {
        const ux1_acct_totals *t = d ? &l->out : &l->in;
        printf(",\"%s\":{\"transferred\":%llu,\"failed\":%llu,\"missed\":%llu,\"late\":%llu,", d ? "out" : "in",
               (unsigned long long)t->transferred, (unsigned long long)t->failed, (unsigned long long)t->missed,
               (unsigned long long)t->late);
        if (d) json_num("smallest_lead_ms", l->min_out_lead_ms);
        else json_num("worst_arrival_after_frame_end_ms", l->worst_in_ms);
        printf("}");
    }
    printf(",");
    json_num("worst_wake_ms", l->worst_wake_ms);
    printf(",\"realtime\":%s,", l->realtime ? "true" : "false");
    json_num("clock_ppm", l->clock_ppm);
    printf(",");
    json_num("clock_scatter_us", l->clock_scatter_us);
}

static double to_ms(const ux1_format *f, double samples) { return samples * 1000.0 / f->rate; }

static void json_run(const run_report *r, const ux1_format *fmt) {
    printf("{\"period_ms\":%d,\"safety_ms\":%d,\"host_delay_ms\":%d,\"cpu_load\":%s,", r->set.period, r->set.safety,
           r->set.period + r->set.safety, r->load ? "true" : "false");
    json_streams(&r->ll);
    printf(",\"loopback\":");
    if (!r->complete) printf("null");
    else {
        const ux1_loop_result *l = &r->loop;
        printf("{\"signal_found\":%s,\"clicks_sent\":%d,\"clicks_detected\":%d,\"stray\":%d,",
               l->signal_found ? "true" : "false", l->sent, l->detected, l->stray);
        const double v[4] = {l->min, l->median, l->max, l->shift};
        const char *const names[4] = {"min", "median", "max", "shift"};
        for (int u = 0; u < 2; u++) {
            printf("\"round_trip_%s\":{", u ? "ms" : "samples");
            for (int i = 0; i < 4; i++) {
                if (i) printf(",");
                json_num(names[i], l->detected ? (u ? to_ms(fmt, v[i]) : v[i]) : NAN);
            }
            printf("},");
        }
        json_num("peak_dbfs", ux1_dbfs(l->peak));
        printf(",");
        json_num("floor_dbfs", ux1_dbfs(l->floor_rms));
        printf(",\"dropouts\":%d,", l->dropouts);
        json_num("first_dropout_s", l->dropouts ? l->first_dropout_s : NAN);
        printf("}");
    }
    printf(",\"clean\":%s,", r->reason[0] ? "false" : "true");
    json_str("reason", r->reason);
    printf("}");
}

static void print_streams(const ux1_ll_result *l) {
    printf("  Start:      bus frame %llu; clock %+.1f ppm, scatter %.1f us\n", (unsigned long long)l->start_frame,
           l->clock_ppm, l->clock_scatter_us);
    for (int d = 0; d < 2; d++) {
        const ux1_acct_totals *t = d ? &l->out : &l->in;
        printf("  %s %llu of %llu frames, %llu failed, %llu missed, %llu late; ", d ? "OUT:       " : "IN:        ",
               (unsigned long long)t->transferred, (unsigned long long)l->frames, (unsigned long long)t->failed,
               (unsigned long long)t->missed, (unsigned long long)t->late);
        if (d) printf("written at least %.3f ms before its frame\n", l->min_out_lead_ms);
        else printf("arrived at worst %+.3f ms from its frame's end\n", l->worst_in_ms);
    }
    if (l->first_bad_known)
        printf("  First bad:  frame %llu (%.3f s)\n", (unsigned long long)l->first_bad, (double)l->first_bad / 1000);
    printf("  Wake-up:    at worst %.3f ms late%s\n", l->worst_wake_ms,
           l->realtime ? "" : " (real-time priority was REFUSED)");
}

static void print_run(const run_report *r, const ux1_format *fmt) {
    printf("  Setting:    period %d ms + safety %d ms = host delay %d ms%s\n", r->set.period, r->set.safety,
           r->set.period + r->set.safety, r->load ? ", under CPU load" : "");
    print_streams(&r->ll);
    if (r->complete) {
        const ux1_loop_result *l = &r->loop;
        printf("  Clicks:     %d sent, %d detected, %d stray (peak %.2f dBFS, floor %.2f dBFS rms)\n", l->sent,
               l->detected, l->stray, ux1_dbfs(l->peak), ux1_dbfs(l->floor_rms));
        if (l->detected)
            printf("  Round trip: min %.0f, median %.1f, max %.0f samples = %.3f / %.3f / %.3f ms; shift %+.1f samples\n",
                   l->min, l->median, l->max, to_ms(fmt, l->min), to_ms(fmt, l->median), to_ms(fmt, l->max), l->shift);
        if (l->dropouts)
            printf("  Dropouts:   %d, the first at %.3f s\n", l->dropouts, l->first_dropout_s);
        else printf("  Dropouts:   0\n");
        if (!l->signal_found)
            printf("  No loopback signal was detected: check the cable from a UX1 output to the instrument input.\n");
    }
    printf("  Verdict:    %s%s\n", r->reason[0] ? "NOT CLEAN: " : "clean", r->reason);
}

static void print_line(const run_report *r, const ux1_format *fmt) {
    printf("  %2d + %-2d = %2d ms  %-9s  lead %6.3f ms  wake %6.3f ms  round trip %6.3f ms  dropouts %d%s%s\n",
           r->set.period, r->set.safety, r->set.period + r->set.safety, r->reason[0] ? "NOT CLEAN" : "clean",
           r->ll.min_out_lead_ms, r->ll.worst_wake_ms, to_ms(fmt, r->loop.median), r->loop.dropouts,
           r->reason[0] ? "  " : "", r->reason);
    fflush(stdout);
}

// ---------------------------------------------------------------------------

static void usage(FILE *f) {
    fprintf(f, "usage: ux1-lowlat [--alt 1-4] [--period 1-8 (ms)] [--safety 1-64 (ms)] [--seconds 4-300]\n"
               "                  [--level -60..-6 (dBFS)] [--load] [--sweep | --settings P+S,P+S,...] [--json]\n"
               "                  [--stall-processing MS] [--stall-usb MS]   (fault injection, for tests)\n"
               "Needs a cable from a UX1 output to the instrument input. Take the headphones off.\n"
               "exit status: 0 ok (clean or not), 1 error, 2 not found, 4 busy, 6 no loopback signal\n");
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

// "4+8,2+3" -> settings, sorted from the largest host delay to the smallest.
static int parse_settings(const char *s, setting *out) {
    int n = 0, used;
    while (n < MAX_SETTINGS && sscanf(s, "%d+%d%n", &out[n].period, &out[n].safety, &used) == 2) {
        if (out[n].period < 1 || out[n].period > 8 || out[n].safety < 1 || out[n].safety > 64) return -1;
        n++;
        s += used;
        if (*s == '\0') break;
        if (*s++ != ',') return -1;
    }
    if (n == 0 || *s != '\0') return -1;
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && out[j].period + out[j].safety > out[j - 1].period + out[j - 1].safety; j--) {
            setting t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

int main(int argc, char **argv) {
    int json = 0, n_set = 0;
    loop_opts lo = {.alt = 2, .seconds = 5, .level = -32};
    setting one = {4, 8}, sets[MAX_SETTINGS];
    const char *list = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return UX1_EXIT_OK;
        } else if (!strcmp(a, "--json")) json = 1;
        else if (!strcmp(a, "--load")) lo.load = 1;
        else if (!strcmp(a, "--sweep")) list = "4+8,4+4,2+6,2+4,2+3,2+2,1+3,1+2,1+1";
        else if (!v) {
            usage(stderr);
            return UX1_EXIT_ERROR;
        } else if (!strcmp(a, "--settings")) list = argv[++i];
        else if (!strcmp(a, "--alt")) {
            if (parse_int(argv[++i], 1, 4, &lo.alt)) return bad("--alt must be 1-4");
        } else if (!strcmp(a, "--period")) {
            if (parse_int(argv[++i], 1, 8, &one.period)) return bad("--period must be 1-8 ms");
        } else if (!strcmp(a, "--safety")) {
            if (parse_int(argv[++i], 1, 64, &one.safety)) return bad("--safety must be 1-64 ms");
        } else if (!strcmp(a, "--seconds")) {
            if (parse_int(argv[++i], UX1_LOOP_MIN_SECONDS, 300, &lo.seconds)) return bad("--seconds must be 4-300");
        } else if (!strcmp(a, "--level")) {
            if (parse_num(argv[++i], -60, -6, &lo.level)) return bad("--level must be -60 to -6 dBFS");
        } else if (!strcmp(a, "--stall-processing")) {
            if (parse_int(argv[++i], 1, 1000, &lo.stall_processing)) return bad("--stall-processing must be 1-1000 ms");
        } else if (!strcmp(a, "--stall-usb")) {
            if (parse_int(argv[++i], 1, 1000, &lo.stall_usb)) return bad("--stall-usb must be 1-1000 ms");
        } else {
            usage(stderr);
            return UX1_EXIT_ERROR;
        }
    }
    if (list && (n_set = parse_settings(list, sets)) < 0) return bad("--settings must look like 4+8,2+3 (period+safety)");
    const ux1_format *fmt = ux1_format_for_alt(lo.alt);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    char err[256] = "";
    static ux1_io io;
    ux1_io_status st = ux1_io_open(&io, log_stderr, err, sizeof err);
    if (st != UX1_IO_OK) {
        log_stderr(err);
        return st == UX1_IO_NOT_FOUND ? UX1_EXIT_NOT_FOUND : st == UX1_IO_BUSY ? UX1_EXIT_BUSY : UX1_EXIT_ERROR;
    }
    int status = UX1_EXIT_ERROR, n_done = 0;
    static run_report rep[MAX_SETTINGS];
    if (ux1_io_set_alt(&io, lo.alt, err, sizeof err) != 0) goto out;

    // Device info: reported as unavailable on failure, never fatal.
    ux1_transport t = ux1_io_transport(&io);
    device_info dev = {0};
    uint8_t sn[4];
    char ierr[160];
    if (ux1_proto_read_data(&t, 0x80c2, &dev.fw, 1, ierr, sizeof ierr) == 0) dev.have_fw = 1;
    else log_stderr(ierr);
    if (ux1_proto_read_data(&t, 0x80d0, sn, 4, ierr, sizeof ierr) == 0) {
        dev.have_serial = 1;
        dev.serial = sn[0] | sn[1] << 8 | sn[2] << 16 | (uint32_t)sn[3] << 24;
    } else {
        log_stderr(ierr);
    }
    if (ux1_proto_init(&t, UX1_INPUT_INSTRUMENT, (uint32_t)time(NULL), err, sizeof err) != 0) goto out;
    for (int i = 0; i < SETTLE_MS / 10 && !interrupted; i++) usleep(10000);
    if (interrupted) {
        snprintf(err, sizeof err, "interrupted before streaming");
        goto out;
    }

    if (!json) {
        printf("TonePort UX1 low-latency loopback%s\n  Device:     firmware ", n_set ? " sweep" : "");
        if (dev.have_fw) printf("%u", dev.fw);
        else printf("unavailable");
        printf(", serial ");
        if (dev.have_serial) printf("%u\n", dev.serial);
        else printf("unavailable\n");
        printf("  Alt:        %d, %u Hz, %d-bit; clicks and %.0f Hz tone at %.1f dBFS, %d s per run\n", lo.alt, fmt->rate,
               fmt->bits, UX1_DROPOUT_TONE_HZ, lo.level, lo.seconds);
        fflush(stdout);
    }
    status = UX1_EXIT_OK;
    for (int i = 0; i < (n_set ? n_set : 1) && !interrupted; i++) {
        if (run_loop(&io, fmt, &lo, n_set ? sets[i] : one, &rep[i], err, sizeof err) != 0) {
            status = UX1_EXIT_ERROR;
            break;
        }
        n_done++;
        if (!json && n_set) print_line(&rep[i], fmt);
        if (rep[i].complete && !rep[i].loop.signal_found) {
            status = UX1_EXIT_NO_LOOPBACK;
            break;
        }
    }
out:
    ux1_io_close(&io);
    int best = -1;
    for (int i = 0; i < n_done; i++)
        if (!rep[i].reason[0]) best = i;  // sorted: the last clean one has the smallest host delay
    if (status == UX1_EXIT_ERROR) log_stderr(err);
    if (json && (n_done || status != UX1_EXIT_ERROR)) {
        printf("{");
        json_device(&dev);
        printf(",\"mode\":\"%s\",\"alt\":%d,\"rate\":%u,\"bits\":%d,", n_set ? "sweep" : "loopback", lo.alt, fmt->rate,
               fmt->bits);
        json_num("level_dbfs", lo.level);
        printf(",\"seconds\":%d,\"runs\":[", lo.seconds);
        for (int i = 0; i < n_done; i++) {
            if (i) printf(",");
            json_run(&rep[i], fmt);
        }
        printf("],\"lowest_clean_host_delay_ms\":");
        if (best >= 0) printf("%d", rep[best].set.period + rep[best].set.safety);
        else printf("null");
        printf(",\"interrupted\":%s,", interrupted ? "true" : "false");
        json_str("error", status == UX1_EXIT_ERROR ? err : NULL);
        printf(",\"exit_status\":%d}\n", status);
    } else if (!json && n_set) {
        if (best >= 0)
            printf("  Lowest clean setting: period %d ms + safety %d ms = host delay %d ms\n", rep[best].set.period,
                   rep[best].set.safety, rep[best].set.period + rep[best].set.safety);
        else printf("  No setting was clean.\n");
        if (status == UX1_EXIT_NO_LOOPBACK)
            printf("  No loopback signal was detected: check the cable from a UX1 output to the instrument input.\n");
    } else if (!json && n_done) {
        print_run(&rep[0], fmt);
    }
    return status;
}
