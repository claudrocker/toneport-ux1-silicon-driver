#include "ux1_session_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define VID 0x0e41
#define PID 0x4141
#define IFACE 0
#define RT_OUT (LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE)
#define RT_IN (LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE)
#define TIMEOUT_MS 1000

static void seterr(char *err, size_t errlen, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
}

static void logf_(ux1_session *s, const char *fmt, ...) {
    if (!s->log) return;
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    s->log(buf);
}

static int is_busy(int rc) { return rc == LIBUSB_ERROR_BUSY || rc == LIBUSB_ERROR_ACCESS; }

// ---------------------------------------------------------------------------
// Open / close

ux1_session_status ux1_session_open(ux1_session **out, ux1_log_fn log, char *err, size_t errlen) {
    *out = NULL;
    ux1_session *s = calloc(1, sizeof *s);
    if (!s) {
        seterr(err, errlen, "out of memory");
        return UX1_SESSION_ERROR;
    }
    s->log = log;
    s->alt = -1;
    int rc = libusb_init(&s->ctx);
    if (rc != 0) {
        seterr(err, errlen, "libusb_init: %s", libusb_strerror(rc));
        free(s);
        return UX1_SESSION_ERROR;
    }

    libusb_device **list;
    ssize_t n = libusb_get_device_list(s->ctx, &list);
    libusb_device *dev = NULL;
    int found = 0;
    char where[160] = "";
    for (ssize_t i = 0; i < n; i++) {
        struct libusb_device_descriptor d;
        if (libusb_get_device_descriptor(list[i], &d) != 0 || d.idVendor != VID || d.idProduct != PID) continue;
        uint8_t ports[8];
        int np = libusb_get_port_numbers(list[i], ports, sizeof ports);
        size_t w = strlen(where);
        w += (size_t)snprintf(where + w, sizeof where - w, "%sbus %u port ", found ? ", " : "",
                              libusb_get_bus_number(list[i]));
        for (int p = 0; p < np && w < sizeof where; p++)
            w += (size_t)snprintf(where + w, sizeof where - w, p ? ".%u" : "%u", ports[p]);
        if (found++ == 0) dev = list[i];
    }

    ux1_session_status st = UX1_SESSION_OK;
    if (found == 0) {
        seterr(err, errlen, "no TonePort UX1 found");
        st = UX1_SESSION_NOT_FOUND;
    } else if (found > 1) {
        seterr(err, errlen, "%d TonePort UX1 units connected (%s); connect only one", found, where);
        st = UX1_SESSION_ERROR;
    } else if ((rc = libusb_open(dev, &s->h)) != 0) {
        seterr(err, errlen, "cannot open device: %s", libusb_strerror(rc));
        st = is_busy(rc) ? UX1_SESSION_BUSY : UX1_SESSION_ERROR;
    }
    libusb_free_device_list(list, 1);
    if (st != UX1_SESSION_OK) {
        ux1_session_close(s);
        return st;
    }
    logf_(s, "opened TonePort UX1 at %s", where);

    int cfg = 0;
    rc = libusb_get_configuration(s->h, &cfg);
    if (rc == 0 && cfg != 1) rc = libusb_set_configuration(s->h, 1);
    if (rc == 0) rc = libusb_claim_interface(s->h, IFACE);
    if (rc != 0) {
        st = is_busy(rc) ? UX1_SESSION_BUSY : UX1_SESSION_ERROR;
        if (st == UX1_SESSION_BUSY)
            seterr(err, errlen,
                   "device is in use by another application (%s); close it (e.g. a browser tab using WebUSB) "
                   "and retry",
                   libusb_strerror(rc));
        else
            seterr(err, errlen, "cannot configure/claim interface 0: %s", libusb_strerror(rc));
        ux1_session_close(s);
        return st;
    }
    s->claimed = 1;
    logf_(s, "configuration 1 set, interface 0 claimed");
    *out = s;
    return UX1_SESSION_OK;
}

void ux1_session_close(ux1_session *s) {
    if (!s) return;
    if (s->h) {
        if (s->claimed) {
            int rc = libusb_set_interface_alt_setting(s->h, IFACE, 0);
            if (rc != 0) logf_(s, "warning: selecting alternate setting 0 failed: %s", libusb_strerror(rc));
            libusb_release_interface(s->h, IFACE);
            logf_(s, "device idle: alternate setting 0, interface released");
        }
        libusb_close(s->h);
    }
    if (s->ctx) libusb_exit(s->ctx);
    free(s);
}

int ux1_session_set_alt(ux1_session *s, int alt, char *err, size_t errlen) {
    int rc = libusb_set_interface_alt_setting(s->h, IFACE, alt);
    if (rc != 0) {
        seterr(err, errlen, "cannot select alternate setting %d: %s", alt, libusb_strerror(rc));
        return -1;
    }
    s->alt = alt;
    logf_(s, "alternate setting %d selected", alt);
    return 0;
}

int ux1_session_max_packet(ux1_session *s, int alt, uint8_t endpoint) {
    struct libusb_config_descriptor *cfg;
    if (libusb_get_active_config_descriptor(libusb_get_device(s->h), &cfg) != 0) return -1;
    int result = -1;
    for (int i = 0; i < cfg->bNumInterfaces && result < 0; i++)
        for (int a = 0; a < cfg->interface[i].num_altsetting && result < 0; a++) {
            const struct libusb_interface_descriptor *d = &cfg->interface[i].altsetting[a];
            if (d->bInterfaceNumber != IFACE || d->bAlternateSetting != alt) continue;
            for (int e = 0; e < d->bNumEndpoints; e++)
                if (d->endpoint[e].bEndpointAddress == endpoint) result = d->endpoint[e].wMaxPacketSize & 0x7ff;
        }
    libusb_free_config_descriptor(cfg);
    return result;
}

// ---------------------------------------------------------------------------
// Vendor protocol transport (see ux1_protocol.h)

static int t_out(void *ctx, uint8_t request, uint16_t value, uint16_t index, const uint8_t *data, uint16_t len) {
    return libusb_control_transfer(((ux1_session *)ctx)->h, RT_OUT, request, value, index, (unsigned char *)data, len,
                                   TIMEOUT_MS);
}

static int t_in(void *ctx, uint8_t request, uint16_t value, uint16_t index, uint8_t *data, uint16_t len) {
    return libusb_control_transfer(((ux1_session *)ctx)->h, RT_IN, request, value, index, data, len, TIMEOUT_MS);
}

static const char *t_strerror(void *ctx, int error) {
    (void)ctx;
    return libusb_strerror(error);
}

static void t_delay(void *ctx, unsigned us) {
    (void)ctx;
    usleep(us);
}

static ux1_transport transport(ux1_session *s) {
    return (ux1_transport){t_out, t_in, t_strerror, t_delay, s, s->log};
}

int ux1_session_command(ux1_session *s, uint16_t value, uint16_t index, char *err, size_t errlen) {
    ux1_transport t = transport(s);
    return ux1_proto_command(&t, value, index, err, errlen);
}

int ux1_session_read_data(ux1_session *s, uint16_t address, uint8_t *data, uint8_t len, char *err,
                          size_t errlen) {
    ux1_transport t = transport(s);
    return ux1_proto_read_data(&t, address, data, len, err, errlen);
}

int ux1_session_write_data(ux1_session *s, uint16_t address, const uint8_t *data, uint16_t len, char *err,
                           size_t errlen) {
    ux1_transport t = transport(s);
    return ux1_proto_write_data(&t, address, data, len, err, errlen);
}

int ux1_session_init(ux1_session *s, ux1_input input, char *err, size_t errlen) {
    ux1_transport t = transport(s);
    return ux1_proto_init(&t, input, (uint32_t)time(NULL), err, errlen);
}
