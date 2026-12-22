// Isochronous streaming: capture from EP 0x82 and/or audio or silence to EP 0x01.
#ifndef UX1_STREAM_H
#define UX1_STREAM_H

#include "ux1_format.h"
#include "ux1_session.h"

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*ux1_in_packet_fn)(void *ctx, const uint8_t *data, size_t len, int failed);

// Writes up to `frames` encoded frames to `buf` and returns how many it wrote.
// A short count ends the source; the rest of that packet is sent as silence.
typedef int (*ux1_out_fill_fn)(void *ctx, uint8_t *buf, int frames);

#define UX1_MAX_XFERS 16
#define UX1_MAX_PKTS_PER_XFER 16
#define UX1_DEFAULT_XFERS 8
#define UX1_DEFAULT_PKTS_PER_XFER 8

typedef struct {
    double seconds;                     // bus time to stream (1 packet = 1 ms)
    int duplex;                         // also stream silence on EP 0x01
    ux1_out_fill_fn out_fill;           // audio for EP 0x01; implies an OUT stream
    int no_capture;                     // OUT only: no IN stream (needs out_fill)
    int num_xfers, pkts_per_xfer;       // queue per direction; 0 = defaults
    ux1_in_packet_fn on_packet;
    void *ctx;
    // Set asynchronously (SIGINT) to stop early. With out_fill, the source must
    // watch it and end by itself, so that it can fade out first.
    volatile sig_atomic_t *interrupted;
} ux1_stream_opts;

typedef struct {
    uint64_t in_packets;    // IN packets delivered to on_packet (failed included)
    uint64_t out_packets;   // OUT packets completed
    uint64_t out_failed;
    uint64_t out_frames;    // frames in completed, non-failed OUT packets
    double out_slip_ms;     // how far OUT completions lagged 1 packet/ms (skipped bus time)
    double in_slip_ms;      // same for IN
    uint64_t submit_retries;  // submissions the host rejected (too late) and that were retried
    double wall_seconds;
    int interrupted;
    int in_max_packet, out_max_packet;
} ux1_stream_result;

// Streams at the session's current alternate setting until `seconds` of bus
// time, the end of the out_fill source, an interrupt, or an error. Always cancels and drains every transfer
// before returning. Returns 0 on success, -1 on error (with `err` set).
int ux1_stream_run(ux1_session *s, const ux1_format *fmt, const ux1_stream_opts *opts, ux1_stream_result *res,
                   char *err, size_t errlen);

#endif
