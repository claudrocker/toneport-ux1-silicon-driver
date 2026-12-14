// Internal session layout, shared with ux1_stream.c only.
#ifndef UX1_SESSION_INTERNAL_H
#define UX1_SESSION_INTERNAL_H

#include "ux1_session.h"

#include <libusb.h>

struct ux1_session {
    libusb_context *ctx;
    libusb_device_handle *h;
    int claimed;
    int alt;
    ux1_log_fn log;
};

#endif
