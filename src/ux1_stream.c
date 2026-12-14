#include "ux1_stream.h"

#include "ux1_session_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EP_IN 0x82
#define EP_OUT 0x01
#define NUM_XFERS 8
#define PKTS_PER_XFER 8
#define XFER_TIMEOUT_MS 1000

typedef struct stream_state {
    const ux1_format *fmt;
    const ux1_stream_opts *opts;
    ux1_stream_result *res;
    uint64_t target_packets;
    int stopping;
    int in_flight;
    int error;
    char err[160];
    ux1_out_pacer pacer;
    int out_max;
} stream_state;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static void fail(stream_state *st, const char *what, int rc) {
    if (!st->error) {
        st->error = 1;
        snprintf(st->err, sizeof st->err, "%s: %s", what, libusb_strerror(rc));
    }
    st->stopping = 1;
}

static void fill_out_lengths(stream_state *st, struct libusb_transfer *x) {
    int fb = ux1_frame_bytes(st->fmt), total = 0;
    for (int i = 0; i < x->num_iso_packets; i++) {
        int len = ux1_out_pacer_next(&st->pacer) * fb;
        if (len > st->out_max) len = st->out_max;
        x->iso_packet_desc[i].length = (unsigned)len;
        total += len;
    }
    x->length = total;
}

static void resubmit(stream_state *st, struct libusb_transfer *x) {
    if (st->stopping) {
        st->in_flight--;
        return;
    }
    if (x->endpoint == EP_OUT) fill_out_lengths(st, x);
    int rc = libusb_submit_transfer(x);
    if (rc != 0) {
        st->in_flight--;
        fail(st, "resubmit failed", rc);
    }
}

static void LIBUSB_CALL in_done(struct libusb_transfer *x) {
    stream_state *st = x->user_data;
    if (x->status == LIBUSB_TRANSFER_CANCELLED) {
        st->in_flight--;
        return;
    }
    if (x->status == LIBUSB_TRANSFER_NO_DEVICE) {
        st->in_flight--;
        fail(st, "device disconnected", LIBUSB_ERROR_NO_DEVICE);
        return;
    }
    int whole_failed = x->status != LIBUSB_TRANSFER_COMPLETED;
    for (int i = 0; i < x->num_iso_packets && st->res->in_packets < st->target_packets; i++) {
        struct libusb_iso_packet_descriptor *d = &x->iso_packet_desc[i];
        int failed = whole_failed || d->status != LIBUSB_TRANSFER_COMPLETED;
        const uint8_t *p = libusb_get_iso_packet_buffer_simple(x, (unsigned)i);
        st->opts->on_packet(st->opts->ctx, p, failed ? 0 : d->actual_length, failed);
        st->res->in_packets++;
    }
    if (st->res->in_packets >= st->target_packets) st->stopping = 1;
    resubmit(st, x);
}

static void LIBUSB_CALL out_done(struct libusb_transfer *x) {
    stream_state *st = x->user_data;
    if (x->status == LIBUSB_TRANSFER_CANCELLED) {
        st->in_flight--;
        return;
    }
    for (int i = 0; i < x->num_iso_packets; i++) {
        st->res->out_packets++;
        if (x->status != LIBUSB_TRANSFER_COMPLETED || x->iso_packet_desc[i].status != LIBUSB_TRANSFER_COMPLETED)
            st->res->out_failed++;
    }
    resubmit(st, x);
}

static struct libusb_transfer *make_xfer(ux1_session *s, stream_state *st, unsigned char ep, int max_packet,
                                         libusb_transfer_cb_fn cb) {
    struct libusb_transfer *x = libusb_alloc_transfer(PKTS_PER_XFER);
    if (!x) return NULL;
    unsigned char *buf = calloc(PKTS_PER_XFER, (size_t)max_packet);  // zeros = silence for OUT
    if (!buf) {
        libusb_free_transfer(x);
        return NULL;
    }
    libusb_fill_iso_transfer(x, s->h, ep, buf, PKTS_PER_XFER * max_packet, PKTS_PER_XFER, cb, st,
                             XFER_TIMEOUT_MS);
    libusb_set_iso_packet_lengths(x, (unsigned)max_packet);
    x->flags = LIBUSB_TRANSFER_FREE_BUFFER;
    return x;
}

int ux1_stream_run(ux1_session *s, const ux1_format *fmt, const ux1_stream_opts *opts, ux1_stream_result *res,
                   char *err, size_t errlen) {
    memset(res, 0, sizeof *res);
    // Heap-allocated: if cancellation does not drain in time, late callbacks
    // may still reference it, so it is then intentionally not freed.
    stream_state *stp = calloc(1, sizeof *stp);
    if (!stp) {
        snprintf(err, errlen, "out of memory");
        return -1;
    }
    stp->fmt = fmt;
    stp->opts = opts;
    stp->res = res;
    stp->target_packets = (uint64_t)(opts->seconds * 1000.0 + 0.5);
    ux1_out_pacer_init(&stp->pacer, fmt->rate);

    res->in_max_packet = ux1_session_max_packet(s, fmt->alt, EP_IN);
    res->out_max_packet = ux1_session_max_packet(s, fmt->alt, EP_OUT);
    stp->out_max = res->out_max_packet;
    if (res->in_max_packet <= 0 || (opts->duplex && res->out_max_packet <= 0)) {
        snprintf(err, errlen, "alternate setting %d has no usable max packet size", fmt->alt);
        free(stp);
        return -1;
    }

    struct libusb_transfer *xfers[2 * NUM_XFERS] = {0};
    int nx = 0;
    for (int i = 0; i < NUM_XFERS; i++) {
        xfers[nx] = make_xfer(s, stp, EP_IN, res->in_max_packet, in_done);
        if (!xfers[nx++]) goto oom;
        if (opts->duplex) {
            xfers[nx] = make_xfer(s, stp, EP_OUT, res->out_max_packet, out_done);
            if (!xfers[nx++]) goto oom;
        }
    }

    double t0 = now_s(), deadline = t0 + opts->seconds + 5.0;  // wall-clock safety net
    for (int i = 0; i < nx; i++) {
        if (xfers[i]->endpoint == EP_OUT) fill_out_lengths(stp, xfers[i]);
        int rc = libusb_submit_transfer(xfers[i]);
        if (rc != 0) {
            fail(stp, "submit failed", rc);
            break;
        }
        stp->in_flight++;
    }

    while (!stp->stopping) {
        struct timeval tv = {0, 100000};
        int rc = libusb_handle_events_timeout_completed(s->ctx, &tv, NULL);
        if (rc != 0 && rc != LIBUSB_ERROR_INTERRUPTED) fail(stp, "event handling failed", rc);
        if (opts->interrupted && *opts->interrupted) {
            res->interrupted = 1;
            stp->stopping = 1;
        }
        if (now_s() > deadline) {
            if (!stp->error) snprintf(stp->err, sizeof stp->err, "stream stalled: no progress before the deadline");
            stp->error = 1;
            stp->stopping = 1;
        }
    }

    // Cancel everything still queued and drain the completions.
    for (int i = 0; i < nx; i++) libusb_cancel_transfer(xfers[i]);
    double drain_deadline = now_s() + 2.0;
    while (stp->in_flight > 0 && now_s() < drain_deadline) {
        struct timeval tv = {0, 100000};
        libusb_handle_events_timeout_completed(s->ctx, &tv, NULL);
    }
    res->wall_seconds = now_s() - t0;
    if (stp->in_flight > 0 && !stp->error) {
        stp->error = 1;
        snprintf(stp->err, sizeof stp->err, "%d transfers did not finish cancelling", stp->in_flight);
    }
    int failed = stp->error;
    if (failed) snprintf(err, errlen, "%s", stp->err);
    if (stp->in_flight == 0) {
        for (int i = 0; i < nx; i++) libusb_free_transfer(xfers[i]);
        free(stp);
    }  // otherwise leaked on purpose: pending callbacks may still use them
    return failed ? -1 : 0;

oom:
    for (int i = 0; i < nx; i++)
        if (xfers[i]) libusb_free_transfer(xfers[i]);
    snprintf(err, errlen, "out of memory allocating transfers");
    free(stp);
    return -1;
}
