#include "ux1_iokit.h"

#include "ux1_profile.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach_error.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TIMEOUT_MS 1000
#define EP_NUM_OUT 1
#define EP_NUM_IN 2

const char *ux1_io_strerror(IOReturn r) {
    switch (r) {
    case kIOReturnExclusiveAccess: return "exclusive access held by another application";
    case kIOReturnNoDevice: return "device disconnected";
    case kIOReturnNotResponding: return "device not responding";
    case kIOReturnAborted: return "aborted";
    case kIOReturnIsoTooOld: return "bus frame already past";
    case kIOReturnIsoTooNew: return "bus frame too far ahead";
    case kIOUSBPipeStalled: return "request refused by the device (stall)";
    case kIOUSBTransactionTimeout: return "timed out";
    }
    static _Thread_local char buf[96];
    snprintf(buf, sizeof buf, "%s (0x%08x)", mach_error_string(r), (unsigned)r);
    return buf;
}

static void say(ux1_io *io, const char *msg) {
    if (io->log) io->log(msg);
}

static void **query(io_service_t svc, CFUUIDRef client, CFUUIDRef iface) {
    IOCFPlugInInterface **plugin = NULL;
    SInt32 score = 0;
    void **out = NULL;
    if (IOCreatePlugInInterfaceForService(svc, client, kIOCFPlugInInterfaceID, &plugin, &score) != KERN_SUCCESS ||
        plugin == NULL)
        return NULL;
    if ((*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(iface), (LPVOID *)&out) != S_OK) out = NULL;
    IODestroyPlugInInterface(plugin);
    return out;
}

static void match_int(CFMutableDictionaryRef d, CFStringRef key, int value) {
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);
    CFDictionarySetValue(d, key, n);
    CFRelease(n);
}

static ux1_io_status find_device(io_service_t *out, char *err, size_t errlen) {
    CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");
    if (!match) {
        snprintf(err, errlen, "IOServiceMatching failed");
        return UX1_IO_ERROR;
    }
    match_int(match, CFSTR("idVendor"), UX1_VENDOR_ID);
    match_int(match, CFSTR("idProduct"), UX1_PRODUCT_ID);
    io_iterator_t it = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, match, &it);  // consumes `match`
    if (kr != KERN_SUCCESS) {
        snprintf(err, errlen, "IOServiceGetMatchingServices failed (0x%08x)", (unsigned)kr);
        return UX1_IO_ERROR;
    }
    io_service_t svc, first = IO_OBJECT_NULL;
    int found = 0;
    while ((svc = IOIteratorNext(it)) != IO_OBJECT_NULL) {
        if (found++ == 0) first = svc;
        else IOObjectRelease(svc);
    }
    IOObjectRelease(it);
    if (found == 1) {
        *out = first;
        return UX1_IO_OK;
    }
    if (first) IOObjectRelease(first);
    if (found == 0) {
        snprintf(err, errlen, "no TonePort UX1 found");
        return UX1_IO_NOT_FOUND;
    }
    snprintf(err, errlen, "%d TonePort UX1 units connected; connect only one", found);
    return UX1_IO_ERROR;
}

static ux1_io_status fail(ux1_io *io, IOReturn r, const char *what, char *err, size_t errlen) {
    ux1_io_status st = r == kIOReturnExclusiveAccess ? UX1_IO_BUSY : UX1_IO_ERROR;
    if (st == UX1_IO_BUSY)
        snprintf(err, errlen, "device is in use by another application; close it (e.g. a browser tab using WebUSB) "
                              "and retry");
    else
        snprintf(err, errlen, "%s: %s", what, ux1_io_strerror(r));
    ux1_io_close(io);
    return st;
}

ux1_io_status ux1_io_open(ux1_io *io, ux1_log_fn log, char *err, size_t errlen) {
    memset(io, 0, sizeof *io);
    io->log = log;
    io_service_t svc;
    ux1_io_status st = find_device(&svc, err, errlen);
    if (st != UX1_IO_OK) return st;
    io->dev = (IOUSBDeviceInterface300 **)query(svc, kIOUSBDeviceUserClientTypeID, kIOUSBDeviceInterfaceID300);
    IOObjectRelease(svc);
    if (!io->dev) return fail(io, kIOReturnError, "cannot create the device interface", err, errlen);

    IOReturn r = (*io->dev)->USBDeviceOpen(io->dev);
    if (r != kIOReturnSuccess) return fail(io, r, "cannot open device", err, errlen);
    io->dev_open = 1;
    UInt8 cfg = 0;
    r = (*io->dev)->GetConfiguration(io->dev, &cfg);
    if (r == kIOReturnSuccess && cfg != 1) r = (*io->dev)->SetConfiguration(io->dev, 1);
    if (r != kIOReturnSuccess) return fail(io, r, "cannot select configuration 1", err, errlen);

    IOUSBFindInterfaceRequest req = {kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
                                     kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare};
    io_iterator_t it = IO_OBJECT_NULL;
    r = (*io->dev)->CreateInterfaceIterator(io->dev, &req, &it);
    if (r != kIOReturnSuccess) return fail(io, r, "cannot list interfaces", err, errlen);
    while (!io->intf && (svc = IOIteratorNext(it)) != IO_OBJECT_NULL) {
        IOUSBInterfaceInterface300 **i = (IOUSBInterfaceInterface300 **)query(svc, kIOUSBInterfaceUserClientTypeID,
                                                                             kIOUSBInterfaceInterfaceID300);
        IOObjectRelease(svc);
        UInt8 num = 0xff;
        if (i && (*i)->GetInterfaceNumber(i, &num) == kIOReturnSuccess && num == 0) io->intf = i;
        else if (i) (*i)->Release(i);
    }
    IOObjectRelease(it);
    if (!io->intf) return fail(io, kIOReturnNotFound, "interface 0", err, errlen);
    r = (*io->intf)->USBInterfaceOpen(io->intf);
    if (r != kIOReturnSuccess) return fail(io, r, "cannot open interface 0", err, errlen);
    io->intf_open = 1;
    say(io, "opened TonePort UX1, configuration 1, interface 0 (IOKit)");
    return UX1_IO_OK;
}

int ux1_io_set_alt(ux1_io *io, int alt, char *err, size_t errlen) {
    io->pipe_in = io->pipe_out = 0;
    IOReturn r = (*io->intf)->SetAlternateInterface(io->intf, (UInt8)alt);
    UInt8 n = 0;
    if (r == kIOReturnSuccess) r = (*io->intf)->GetNumEndpoints(io->intf, &n);
    if (r != kIOReturnSuccess) {
        snprintf(err, errlen, "cannot select alternate setting %d: %s", alt, ux1_io_strerror(r));
        return -1;
    }
    for (UInt8 p = 1; p <= n; p++) {
        UInt8 dir, num, type, interval;
        UInt16 max;
        if ((*io->intf)->GetPipeProperties(io->intf, p, &dir, &num, &type, &max, &interval) != kIOReturnSuccess ||
            type != kUSBIsoc)
            continue;
        if (dir == kUSBOut && num == EP_NUM_OUT) io->pipe_out = p, io->max_out = max;
        if (dir == kUSBIn && num == EP_NUM_IN) io->pipe_in = p, io->max_in = max;
    }
    if (!io->pipe_in || !io->pipe_out) {
        snprintf(err, errlen, "alternate setting %d lacks the expected isochronous endpoints", alt);
        return -1;
    }
    char msg[120];
    snprintf(msg, sizeof msg, "alternate setting %d selected (max packet: IN %u, OUT %u)", alt, io->max_in,
             io->max_out);
    say(io, msg);
    return 0;
}

void ux1_io_close(ux1_io *io) {
    if (io->intf) {
        if (io->intf_open) {
            IOReturn r = (*io->intf)->SetAlternateInterface(io->intf, 0);
            if (r != kIOReturnSuccess) {
                char msg[160];
                snprintf(msg, sizeof msg, "warning: selecting alternate setting 0 failed: %s", ux1_io_strerror(r));
                say(io, msg);
            }
            (*io->intf)->USBInterfaceClose(io->intf);
            if (r == kIOReturnSuccess) say(io, "device idle: alternate setting 0, interface released");
        }
        (*io->intf)->Release(io->intf);
    }
    if (io->dev) {
        if (io->dev_open) (*io->dev)->USBDeviceClose(io->dev);
        (*io->dev)->Release(io->dev);
    }
    ux1_log_fn log = io->log;
    memset(io, 0, sizeof *io);
    io->log = log;
}

// ---------------------------------------------------------------------------

static int control(ux1_io *io, UInt8 dir, uint8_t request, uint16_t value, uint16_t index, void *data, uint16_t len) {
    IOUSBDevRequestTO req = {.bmRequestType = USBmakebmRequestType(dir, kUSBVendor, kUSBDevice),
                             .bRequest = request,
                             .wValue = value,
                             .wIndex = index,
                             .wLength = len,
                             .pData = data,
                             .noDataTimeout = TIMEOUT_MS,
                             .completionTimeout = TIMEOUT_MS};
    IOReturn r = (*io->dev)->DeviceRequestTO(io->dev, &req);
    return r == kIOReturnSuccess ? (int)req.wLenDone : (int)r;  // IOReturn errors are negative as int
}

static int t_out(void *ctx, uint8_t request, uint16_t value, uint16_t index, const uint8_t *data, uint16_t len) {
    return control(ctx, kUSBOut, request, value, index, (void *)data, len);
}
static int t_in(void *ctx, uint8_t request, uint16_t value, uint16_t index, uint8_t *data, uint16_t len) {
    return control(ctx, kUSBIn, request, value, index, data, len);
}
static const char *t_strerror(void *ctx, int e) {
    (void)ctx;
    return ux1_io_strerror(e);
}
static void t_delay(void *ctx, unsigned us) {
    (void)ctx;
    usleep(us);
}

ux1_transport ux1_io_transport(ux1_io *io) {
    return (ux1_transport){t_out, t_in, t_strerror, t_delay, io, io->log};
}
