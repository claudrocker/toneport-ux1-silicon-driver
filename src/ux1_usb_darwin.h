// macOS read-only access to TonePort UX1 units through IOKit.
// Never opens the device and never sends a request: everything comes from the
// IORegistry and the descriptors the USB stack cached at enumeration.
#ifndef UX1_USB_DARWIN_H
#define UX1_USB_DARWIN_H

#include <stddef.h>
#include <stdint.h>

#define UX1_USB_MAX_UNITS 8
#define UX1_USB_MAX_CONFIG_LEN 4096

typedef struct {
    char vendor[64];
    char product[64];
    uint16_t bcd_device;
    uint8_t device_class;
    uint8_t num_configurations;
    uint8_t speed;          // kUSBDeviceSpeed* value
    uint32_t location_id;
    uint8_t config_desc[UX1_USB_MAX_CONFIG_LEN];
    size_t config_len;      // 0 if the descriptor could not be read
    char error[128];        // non-empty if reading this unit failed
} ux1_usb_unit;

// Fills up to `max` units. Returns the number of matching units found
// (may exceed `max`), or -1 with `err` set if enumeration itself failed.
int ux1_usb_find_units(ux1_usb_unit *units, int max, char *err, size_t errlen);

const char *ux1_usb_speed_str(uint8_t speed);

#endif
