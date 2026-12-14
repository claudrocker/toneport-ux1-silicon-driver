// Raw USB configuration descriptor parser. Portable: no OS dependencies.
#ifndef UX1_DESCRIPTOR_H
#define UX1_DESCRIPTOR_H

#include <stddef.h>
#include <stdint.h>

#define UX1_MAX_INTERFACES 4
#define UX1_MAX_ALTSETTINGS 8
#define UX1_MAX_ENDPOINTS 4

#define UX1_DESC_CONFIG 0x02
#define UX1_DESC_INTERFACE 0x04
#define UX1_DESC_ENDPOINT 0x05

typedef struct {
    uint8_t address;      // bEndpointAddress (bit 7 = IN)
    uint8_t attributes;   // bmAttributes (bits 0-1 = transfer type)
    uint16_t max_packet;  // wMaxPacketSize, raw
    uint8_t interval;     // bInterval
} ux1_endpoint;

typedef struct {
    uint8_t alt;                   // bAlternateSetting
    uint8_t iface_class;           // bInterfaceClass
    uint8_t declared_endpoints;    // bNumEndpoints
    int num_endpoints;             // endpoint descriptors actually present
    ux1_endpoint ep[UX1_MAX_ENDPOINTS];
} ux1_altsetting;

typedef struct {
    uint8_t number;  // bInterfaceNumber
    int num_alts;
    ux1_altsetting alt[UX1_MAX_ALTSETTINGS];
} ux1_interface;

typedef struct {
    uint16_t total_length;        // wTotalLength
    uint8_t declared_interfaces;  // bNumInterfaces
    uint8_t config_value;         // bConfigurationValue
    uint8_t attributes;           // bmAttributes
    uint8_t max_power;            // bMaxPower (units of 2 mA)
    int num_interfaces;
    ux1_interface itf[UX1_MAX_INTERFACES];
} ux1_config;

typedef enum {
    UX1_OK = 0,
    UX1_ERR_SHORT,           // buffer smaller than a configuration descriptor
    UX1_ERR_BAD_TYPE,        // first descriptor is not a configuration descriptor
    UX1_ERR_BAD_LENGTH,      // a bLength/wTotalLength value is impossible
    UX1_ERR_TOTAL_LENGTH,    // wTotalLength exceeds the bytes available
    UX1_ERR_TRUNCATED,       // a descriptor runs past wTotalLength
    UX1_ERR_ORPHAN_ENDPOINT, // endpoint descriptor before any interface descriptor
    UX1_ERR_TOO_MANY,        // more interfaces/alts/endpoints than the model holds
    UX1_ERR_ENDPOINT_COUNT   // bNumEndpoints disagrees with the descriptors present
} ux1_status;

// Parses `len` bytes at `buf`. Only the first wTotalLength bytes are used.
// On error `out` is zeroed: a partial model is never returned.
ux1_status ux1_parse_config(const uint8_t *buf, size_t len, ux1_config *out);

const char *ux1_status_str(ux1_status s);

#endif
