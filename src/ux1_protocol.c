#include "ux1_protocol.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define REQ 0x67
#define POLL_DELAY_US 2000
#define POLL_RETRIES 50

#define ADDR_CLOCK 0x80c6
#define CMD_ENABLE 0x0301

static const struct {
    const char *name;
    uint16_t code;
} inputs[] = {
    [UX1_INPUT_INSTRUMENT] = {"instrument", 0x0b01},
    [UX1_INPUT_MIC] = {"mic", 0x0a01},
    [UX1_INPUT_LINE] = {"line", 0x0801},
    [UX1_INPUT_INST_MIC] = {"inst+mic", 0x0901},
};

const char *ux1_input_name(ux1_input in) { return inputs[in].name; }
uint16_t ux1_input_code(ux1_input in) { return inputs[in].code; }

int ux1_input_parse(const char *name, ux1_input *out) {
    for (int i = 0; i < 4; i++)
        if (strcasecmp(name, inputs[i].name) == 0) {
            *out = (ux1_input)i;
            return 0;
        }
    return -1;
}

static void logf_(const ux1_transport *t, const char *fmt, ...) {
    if (!t->log) return;
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    t->log(buf);
}

int ux1_proto_command(const ux1_transport *t, uint16_t value, uint16_t index, char *err, size_t errlen) {
    int rc = t->control_out(t->ctx, REQ, value, index, NULL, 0);
    if (rc < 0) {
        snprintf(err, errlen, "command 0x%04x failed: %s", value, t->strerror(t->ctx, rc));
        return -1;
    }
    return 0;
}

// Polls the 1-byte status (value 0x0012) until it is not 0xff.
static int poll_status(const ux1_transport *t, uint8_t *status, char *err, size_t errlen) {
    for (int i = 0; i < POLL_RETRIES; i++) {
        t->delay_us(t->ctx, POLL_DELAY_US);
        int rc = t->control_in(t->ctx, REQ, 0x0012, 0x0000, status, 1);
        if (rc < 0) {
            snprintf(err, errlen, "status poll failed: %s", t->strerror(t->ctx, rc));
            return -1;
        }
        if (rc == 1 && *status != 0xff) return 0;
    }
    snprintf(err, errlen, "device still busy after %d status polls (~%d ms)", POLL_RETRIES,
             POLL_RETRIES * POLL_DELAY_US / 1000);
    return -1;
}

int ux1_proto_read_data(const ux1_transport *t, uint16_t address, uint8_t *data, uint8_t len, char *err,
                        size_t errlen) {
    int rc = t->control_out(t->ctx, REQ, (uint16_t)((len << 8) | 0x21), address, NULL, 0);
    if (rc < 0) {
        snprintf(err, errlen, "read request @0x%04x failed: %s", address, t->strerror(t->ctx, rc));
        return -1;
    }
    uint8_t got;
    if (poll_status(t, &got, err, errlen) != 0) return -1;
    if (got != len) {
        snprintf(err, errlen, "read @0x%04x: device reported %u bytes, expected %u", address, got, len);
        return -1;
    }
    rc = t->control_in(t->ctx, REQ, 0x0013, 0x0000, data, len);
    if (rc != len) {
        snprintf(err, errlen, "read @0x%04x: fetch failed (%s)", address, rc < 0 ? t->strerror(t->ctx, rc) : "short");
        return -1;
    }
    return 0;
}

int ux1_proto_write_data(const ux1_transport *t, uint16_t address, const uint8_t *data, uint16_t len, char *err,
                         size_t errlen) {
    int rc = t->control_out(t->ctx, REQ, 0x0022, address, data, len);
    if (rc != len) {
        snprintf(err, errlen, "write request @0x%04x failed: %s", address,
                 rc < 0 ? t->strerror(t->ctx, rc) : "short transfer");
        return -1;
    }
    uint8_t status;
    if (poll_status(t, &status, err, errlen) != 0) return -1;
    if (status != 0) {
        snprintf(err, errlen, "write @0x%04x: device returned status %u", address, status);
        return -1;
    }
    return 0;
}

int ux1_proto_init(const ux1_transport *t, ux1_input input, uint32_t now, char *err, size_t errlen) {
    uint8_t ticks[4] = {now & 0xff, (now >> 8) & 0xff, (now >> 16) & 0xff, now >> 24};
    if (ux1_proto_write_data(t, ADDR_CLOCK, ticks, 4, err, errlen) != 0) return -1;
    logf_(t, "init: device clock set (0x80c6 <- %u)", now);

    if (ux1_proto_command(t, CMD_ENABLE, 0x0000, err, errlen) != 0) return -1;
    logf_(t, "init: device enabled (0x0301)");

    if (ux1_proto_command(t, ux1_input_code(input), 0x0000, err, errlen) != 0) return -1;
    logf_(t, "init: input source '%s' selected (0x%04x)", ux1_input_name(input), ux1_input_code(input));
    return 0;
}
