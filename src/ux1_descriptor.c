#include "ux1_descriptor.h"

#include <string.h>

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static ux1_interface *find_or_add_interface(ux1_config *c, uint8_t number) {
    for (int i = 0; i < c->num_interfaces; i++)
        if (c->itf[i].number == number) return &c->itf[i];
    if (c->num_interfaces == UX1_MAX_INTERFACES) return NULL;
    ux1_interface *itf = &c->itf[c->num_interfaces++];
    itf->number = number;
    return itf;
}

static ux1_status parse(const uint8_t *buf, size_t len, ux1_config *c) {
    if (buf == NULL || len < 9) return UX1_ERR_SHORT;
    if (buf[1] != UX1_DESC_CONFIG) return UX1_ERR_BAD_TYPE;
    if (buf[0] < 9) return UX1_ERR_BAD_LENGTH;

    uint16_t total = le16(&buf[2]);
    if (total < buf[0]) return UX1_ERR_BAD_LENGTH;
    if (total > len) return UX1_ERR_TOTAL_LENGTH;

    c->total_length = total;
    c->declared_interfaces = buf[4];
    c->config_value = buf[5];
    c->attributes = buf[7];
    c->max_power = buf[8];

    ux1_altsetting *cur = NULL;
    size_t pos = buf[0];
    while (pos < total) {
        if (total - pos < 2) return UX1_ERR_TRUNCATED;
        uint8_t dlen = buf[pos], dtype = buf[pos + 1];
        if (dlen < 2) return UX1_ERR_BAD_LENGTH;  // also guards against looping forever
        if (dlen > total - pos) return UX1_ERR_TRUNCATED;
        const uint8_t *d = &buf[pos];

        if (dtype == UX1_DESC_INTERFACE) {
            if (dlen < 9) return UX1_ERR_BAD_LENGTH;
            ux1_interface *itf = find_or_add_interface(c, d[2]);
            if (itf == NULL || itf->num_alts == UX1_MAX_ALTSETTINGS) return UX1_ERR_TOO_MANY;
            cur = &itf->alt[itf->num_alts++];
            cur->alt = d[3];
            cur->declared_endpoints = d[4];
            cur->iface_class = d[5];
        } else if (dtype == UX1_DESC_ENDPOINT) {
            if (dlen < 7) return UX1_ERR_BAD_LENGTH;
            if (cur == NULL) return UX1_ERR_ORPHAN_ENDPOINT;
            if (cur->num_endpoints == UX1_MAX_ENDPOINTS) return UX1_ERR_TOO_MANY;
            ux1_endpoint *ep = &cur->ep[cur->num_endpoints++];
            ep->address = d[2];
            ep->attributes = d[3];
            ep->max_packet = le16(&d[4]);
            ep->interval = d[6];
        }
        // Any other descriptor (class-specific, etc.) is skipped by its length.
        pos += dlen;
    }

    for (int i = 0; i < c->num_interfaces; i++)
        for (int a = 0; a < c->itf[i].num_alts; a++)
            if (c->itf[i].alt[a].num_endpoints != c->itf[i].alt[a].declared_endpoints)
                return UX1_ERR_ENDPOINT_COUNT;
    return UX1_OK;
}

ux1_status ux1_parse_config(const uint8_t *buf, size_t len, ux1_config *out) {
    memset(out, 0, sizeof *out);
    ux1_status s = parse(buf, len, out);
    if (s != UX1_OK) memset(out, 0, sizeof *out);
    return s;
}

const char *ux1_status_str(ux1_status s) {
    switch (s) {
    case UX1_OK: return "ok";
    case UX1_ERR_SHORT: return "buffer too short for a configuration descriptor";
    case UX1_ERR_BAD_TYPE: return "not a configuration descriptor";
    case UX1_ERR_BAD_LENGTH: return "invalid descriptor length";
    case UX1_ERR_TOTAL_LENGTH: return "wTotalLength exceeds available data (truncated)";
    case UX1_ERR_TRUNCATED: return "descriptor runs past wTotalLength (truncated)";
    case UX1_ERR_ORPHAN_ENDPOINT: return "endpoint descriptor outside an interface";
    case UX1_ERR_TOO_MANY: return "too many interfaces, alternate settings or endpoints";
    case UX1_ERR_ENDPOINT_COUNT: return "bNumEndpoints does not match endpoint descriptors";
    }
    return "unknown error";
}
