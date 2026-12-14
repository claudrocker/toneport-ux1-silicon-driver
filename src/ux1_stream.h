// Isochronous capture from EP 0x82 (plus optional silent OUT on EP 0x01).
#ifndef UX1_STREAM_H
#define UX1_STREAM_H

#include "ux1_format.h"
#include "ux1_session.h"

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*ux1_in_packet_fn)(void *ctx, const uint8_t *data, size_t len, int failed);

typedef struct {
    double seconds;                     // bus time to capture (1 packet = 1 ms)
    int duplex;                         // also stream silence on EP 0x01
    ux1_in_packet_fn on_packet;
    void *ctx;
    volatile sig_atomic_t *interrupted; // set asynchronously (SIGINT) to stop early
} ux1_stream_opts;

typedef struct {
    uint64_t in_packets;    // IN packets delivered to on_packet (failed included)
    uint64_t out_packets;   // OUT packets completed
    uint64_t out_failed;
    double wall_seconds;
    int interrupted;
    int in_max_packet, out_max_packet;
} ux1_stream_result;

// Streams at the session's current alternate setting until `seconds` of bus
// time, an interrupt, or an error. Always cancels and drains every transfer
// before returning. Returns 0 on success, -1 on error (with `err` set).
int ux1_stream_run(ux1_session *s, const ux1_format *fmt, const ux1_stream_opts *opts, ux1_stream_result *res,
                   char *err, size_t errlen);

#endif
