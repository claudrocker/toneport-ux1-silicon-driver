// Expected TonePort UX1 device profile and validator. Portable: no OS dependencies.
#ifndef UX1_PROFILE_H
#define UX1_PROFILE_H

#include "ux1_descriptor.h"

#define UX1_VENDOR_ID 0x0e41
#define UX1_PRODUCT_ID 0x4141

#define UX1_MAX_MISMATCHES 64

typedef struct {
    char field[64];  // e.g. "interface[0].alt[2].ep[0x82].max_packet"
    long expected;
    long actual;
} ux1_mismatch;

typedef struct {
    int count;
    int overflow;  // 1 if more mismatches existed than fit in `m`
    ux1_mismatch m[UX1_MAX_MISMATCHES];
} ux1_mismatches;

void ux1_mismatches_init(ux1_mismatches *out);

// Device-descriptor checks (class 255, one configuration). Appends to `out`.
void ux1_validate_device(uint8_t device_class, uint8_t num_configurations, ux1_mismatches *out);

// Configuration checks (interface 0, alts 0-4, endpoints). Appends to `out`.
void ux1_validate_config(const ux1_config *cfg, ux1_mismatches *out);

#endif
