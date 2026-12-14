// Exclusive control session on one TonePort UX1: open/claim, vendor
// protocol (request 0x67), initialization, input selection, return to idle.
// The public API exposes no libusb types.
#ifndef UX1_SESSION_H
#define UX1_SESSION_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    UX1_SESSION_OK = 0,
    UX1_SESSION_ERROR,
    UX1_SESSION_NOT_FOUND,
    UX1_SESSION_BUSY
} ux1_session_status;

typedef enum {
    UX1_INPUT_INSTRUMENT = 0,
    UX1_INPUT_MIC,
    UX1_INPUT_LINE,
    UX1_INPUT_INST_MIC
} ux1_input;

typedef struct ux1_session ux1_session;

// Optional progress logger (e.g. to stderr).
typedef void (*ux1_log_fn)(const char *msg);

// Opens the single connected UX1, sets configuration 1 and claims interface 0.
ux1_session_status ux1_session_open(ux1_session **out, ux1_log_fn log, char *err, size_t errlen);

// Selects an alternate setting on interface 0. Returns 0 on success.
int ux1_session_set_alt(ux1_session *s, int alt, char *err, size_t errlen);

// wMaxPacketSize of `endpoint` in alternate setting `alt`, or -1.
int ux1_session_max_packet(ux1_session *s, int alt, uint8_t endpoint);

// Vendor read-data / write-data protocol. Return 0 on success.
int ux1_session_read_data(ux1_session *s, uint16_t address, uint8_t *data, uint8_t len, char *err, size_t errlen);
int ux1_session_write_data(ux1_session *s, uint16_t address, const uint8_t *data, uint16_t len, char *err,
                           size_t errlen);

// Sends a vendor command (request 0x67, OUT, no payload). Returns 0 on success.
int ux1_session_command(ux1_session *s, uint16_t value, uint16_t index, char *err, size_t errlen);

// Init sequence: clock write to 0x80c6, enable 0x0301, input source select.
// Logs each step. Returns 0 on success.
int ux1_session_init(ux1_session *s, ux1_input input, char *err, size_t errlen);

// Stops nothing by itself: callers stop streaming first. Selects alt 0,
// releases interface 0 and closes the device. Safe to call with NULL.
void ux1_session_close(ux1_session *s);

const char *ux1_input_name(ux1_input in);
uint16_t ux1_input_code(ux1_input in);
int ux1_input_parse(const char *name, ux1_input *out);  // 0 on success

#endif
