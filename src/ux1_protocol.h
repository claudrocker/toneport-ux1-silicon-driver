// Vendor protocol of the TonePort UX1 (request 0x67) over an abstract control
// transfer transport. Portable: no OS or USB library dependencies.
#ifndef UX1_PROTOCOL_H
#define UX1_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

// Optional progress logger (e.g. to stderr).
typedef void (*ux1_log_fn)(const char *msg);

typedef enum {
    UX1_INPUT_INSTRUMENT = 0,
    UX1_INPUT_MIC,
    UX1_INPUT_LINE,
    UX1_INPUT_INST_MIC
} ux1_input;

const char *ux1_input_name(ux1_input in);
uint16_t ux1_input_code(ux1_input in);
int ux1_input_parse(const char *name, ux1_input *out);  // 0 on success

// Vendor/device control transfers. Both return the bytes moved, or a negative
// transport error that `strerror` can describe.
typedef struct {
    int (*control_out)(void *ctx, uint8_t request, uint16_t value, uint16_t index, const uint8_t *data, uint16_t len);
    int (*control_in)(void *ctx, uint8_t request, uint16_t value, uint16_t index, uint8_t *data, uint16_t len);
    const char *(*strerror)(void *ctx, int error);
    void (*delay_us)(void *ctx, unsigned us);
    void *ctx;
    ux1_log_fn log;  // may be NULL
} ux1_transport;

// All return 0 on success, or -1 with `err` set.
int ux1_proto_command(const ux1_transport *t, uint16_t value, uint16_t index, char *err, size_t errlen);
int ux1_proto_read_data(const ux1_transport *t, uint16_t address, uint8_t *data, uint8_t len, char *err,
                        size_t errlen);
int ux1_proto_write_data(const ux1_transport *t, uint16_t address, const uint8_t *data, uint16_t len, char *err,
                         size_t errlen);

// Init sequence: clock write to 0x80c6 (Unix seconds), enable 0x0301, input
// source select. Logs each step.
int ux1_proto_init(const ux1_transport *t, ux1_input input, uint32_t unix_seconds, char *err, size_t errlen);

#endif
