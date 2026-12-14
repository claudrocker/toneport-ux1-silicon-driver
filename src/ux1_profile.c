#include "ux1_profile.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// Expected profile, verified against a physical unit (bcdDevice 0.01).
// See fixtures/ux1-config-descriptor.md for the capture it comes from.
#define EXPECTED_DEVICE_CLASS 0xff
#define EXPECTED_CONFIGURATIONS 1
#define EXPECTED_INTERFACE 0
#define EXPECTED_ALTS 5
#define EXPECTED_ENDPOINTS 2
#define EP_OUT 0x01
#define EP_IN 0x82
#define XFER_ISOCHRONOUS 1
#define EXPECTED_INTERVAL 1

static const uint16_t expected_out[EXPECTED_ALTS] = {0, 192, 180, 288, 270};
static const uint16_t expected_in[EXPECTED_ALTS] = {0, 200, 188, 300, 282};

void ux1_mismatches_init(ux1_mismatches *out) { memset(out, 0, sizeof *out); }

static void add(ux1_mismatches *out, long expected, long actual, const char *fmt, ...) {
    if (out->count == UX1_MAX_MISMATCHES) {
        out->overflow = 1;
        return;
    }
    ux1_mismatch *m = &out->m[out->count++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->field, sizeof m->field, fmt, ap);
    va_end(ap);
    m->expected = expected;
    m->actual = actual;
}

static void expect(ux1_mismatches *out, long expected, long actual, const char *field) {
    if (expected != actual) add(out, expected, actual, "%s", field);
}

void ux1_validate_device(uint8_t device_class, uint8_t num_configurations, ux1_mismatches *out) {
    expect(out, EXPECTED_DEVICE_CLASS, device_class, "device.class");
    expect(out, EXPECTED_CONFIGURATIONS, num_configurations, "device.num_configurations");
}

static const ux1_endpoint *find_ep(const ux1_altsetting *a, uint8_t address) {
    for (int i = 0; i < a->num_endpoints; i++)
        if (a->ep[i].address == address) return &a->ep[i];
    return NULL;
}

static void check_endpoint(const ux1_altsetting *a, int n, uint8_t address, uint16_t max_packet,
                           ux1_mismatches *out) {
    const ux1_endpoint *ep = find_ep(a, address);
    if (ep == NULL) {
        add(out, 1, 0, "interface[0].alt[%d].ep[0x%02x].present", n, address);
        return;
    }
    if ((ep->attributes & 3) != XFER_ISOCHRONOUS)
        add(out, XFER_ISOCHRONOUS, ep->attributes & 3, "interface[0].alt[%d].ep[0x%02x].transfer_type", n, address);
    if (ep->max_packet != max_packet)
        add(out, max_packet, ep->max_packet, "interface[0].alt[%d].ep[0x%02x].max_packet", n, address);
    if (ep->interval != EXPECTED_INTERVAL)
        add(out, EXPECTED_INTERVAL, ep->interval, "interface[0].alt[%d].ep[0x%02x].interval", n, address);
}

static void check_alt(const ux1_altsetting *a, int n, ux1_mismatches *out) {
    if (a->num_endpoints != EXPECTED_ENDPOINTS)
        add(out, EXPECTED_ENDPOINTS, a->num_endpoints, "interface[0].alt[%d].num_endpoints", n);
    check_endpoint(a, n, EP_OUT, expected_out[n], out);
    check_endpoint(a, n, EP_IN, expected_in[n], out);
    for (int i = 0; i < a->num_endpoints; i++) {
        uint8_t addr = a->ep[i].address;
        if (addr != EP_OUT && addr != EP_IN)
            add(out, 0, 1, "interface[0].alt[%d].ep[0x%02x].present", n, addr);
    }
}

void ux1_validate_config(const ux1_config *cfg, ux1_mismatches *out) {
    expect(out, 1, cfg->declared_interfaces, "config.num_interfaces");

    const ux1_interface *itf = NULL;
    for (int i = 0; i < cfg->num_interfaces; i++) {
        if (cfg->itf[i].number == EXPECTED_INTERFACE)
            itf = &cfg->itf[i];
        else
            add(out, 0, 1, "interface[%d].present", cfg->itf[i].number);
    }
    if (itf == NULL) {
        add(out, 1, 0, "interface[0].present");
        return;
    }

    expect(out, EXPECTED_ALTS, itf->num_alts, "interface[0].num_alts");
    for (int n = 0; n < EXPECTED_ALTS; n++) {
        const ux1_altsetting *a = NULL;
        for (int i = 0; i < itf->num_alts; i++)
            if (itf->alt[i].alt == n) a = &itf->alt[i];
        if (a == NULL)
            add(out, 1, 0, "interface[0].alt[%d].present", n);
        else
            check_alt(a, n, out);
    }
    for (int i = 0; i < itf->num_alts; i++)
        if (itf->alt[i].alt >= EXPECTED_ALTS)
            add(out, 0, 1, "interface[0].alt[%d].present", itf->alt[i].alt);
}
