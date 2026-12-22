// Exclusive session on one TonePort UX1 through IOKit's IOUSBLib, without
// libusb. It never seizes the device from another application.
#ifndef UX1_IOKIT_H
#define UX1_IOKIT_H

#include "ux1_protocol.h"

#include <IOKit/usb/IOUSBLib.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { UX1_IO_OK = 0, UX1_IO_ERROR, UX1_IO_NOT_FOUND, UX1_IO_BUSY } ux1_io_status;

typedef struct {
    IOUSBDeviceInterface300 **dev;
    IOUSBInterfaceInterface300 **intf;
    int dev_open, intf_open;
    UInt8 pipe_in, pipe_out;            // pipe references of the current alternate setting; 0 = none
    UInt16 max_in, max_out;             // their packet sizes
    ux1_log_fn log;
} ux1_io;

// Opens the single connected UX1 with interface 0. On failure nothing stays open.
ux1_io_status ux1_io_open(ux1_io *io, ux1_log_fn log, char *err, size_t errlen);

// Selects an alternate setting (1-4) and looks up its pipes. Returns 0 on success.
int ux1_io_set_alt(ux1_io *io, int alt, char *err, size_t errlen);

// Transport for ux1_protocol.h. Valid while the session is open.
ux1_transport ux1_io_transport(ux1_io *io);

// Alternate setting 0, then closes everything. Streams must be stopped first.
void ux1_io_close(ux1_io *io);

const char *ux1_io_strerror(IOReturn r);

#endif
