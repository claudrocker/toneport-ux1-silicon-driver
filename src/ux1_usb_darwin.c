#include "ux1_usb_darwin.h"

#include "ux1_profile.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stdio.h>
#include <string.h>

static void copy_string_prop(io_service_t svc, const char *key, const char *fallback, char *out, size_t outlen) {
    out[0] = '\0';
    const char *keys[2] = {key, fallback};
    for (int i = 0; i < 2 && out[0] == '\0'; i++) {
        CFStringRef k = CFStringCreateWithCString(NULL, keys[i], kCFStringEncodingUTF8);
        CFTypeRef v = IORegistryEntryCreateCFProperty(svc, k, kCFAllocatorDefault, 0);
        CFRelease(k);
        if (v == NULL) continue;
        if (CFGetTypeID(v) == CFStringGetTypeID())
            CFStringGetCString((CFStringRef)v, out, (CFIndex)outlen, kCFStringEncodingUTF8);
        CFRelease(v);
    }
}

static void add_int(CFMutableDictionaryRef d, const char *key, int value) {
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);
    CFDictionarySetValue(d, k, n);
    CFRelease(n);
    CFRelease(k);
}

// Reads one unit. Uses only accessors that do not require USBDeviceOpen.
static void read_unit(io_service_t svc, ux1_usb_unit *u) {
    memset(u, 0, sizeof *u);
    copy_string_prop(svc, "USB Vendor Name", "kUSBVendorString", u->vendor, sizeof u->vendor);
    copy_string_prop(svc, "USB Product Name", "kUSBProductString", u->product, sizeof u->product);

    IOCFPlugInInterface **plugin = NULL;
    SInt32 score = 0;
    kern_return_t kr = IOCreatePlugInInterfaceForService(svc, kIOUSBDeviceUserClientTypeID,
                                                         kIOCFPlugInInterfaceID, &plugin, &score);
    if (kr != KERN_SUCCESS || plugin == NULL) {
        snprintf(u->error, sizeof u->error, "IOCreatePlugInInterfaceForService failed (0x%08x)", kr);
        return;
    }
    IOUSBDeviceInterface **dev = NULL;
    HRESULT hr = (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID), (LPVOID *)&dev);
    IODestroyPlugInInterface(plugin);
    if (hr != S_OK || dev == NULL) {
        snprintf(u->error, sizeof u->error, "QueryInterface for IOUSBDeviceInterface failed");
        return;
    }

    UInt8 cls = 0, ncfg = 0, speed = 0;
    UInt16 rel = 0;
    UInt32 loc = 0;
    (*dev)->GetDeviceClass(dev, &cls);
    (*dev)->GetNumberOfConfigurations(dev, &ncfg);
    (*dev)->GetDeviceReleaseNumber(dev, &rel);
    (*dev)->GetDeviceSpeed(dev, &speed);
    (*dev)->GetLocationID(dev, &loc);
    u->device_class = cls;
    u->num_configurations = ncfg;
    u->bcd_device = rel;
    u->speed = speed;
    u->location_id = loc;

    IOUSBConfigurationDescriptorPtr cfg = NULL;
    IOReturn r = (*dev)->GetConfigurationDescriptorPtr(dev, 0, &cfg);
    if (r != kIOReturnSuccess || cfg == NULL) {
        snprintf(u->error, sizeof u->error, "GetConfigurationDescriptorPtr failed (0x%08x)", r);
    } else {
        size_t total = USBToHostWord(cfg->wTotalLength);
        if (total > sizeof u->config_desc) {
            snprintf(u->error, sizeof u->error, "configuration descriptor too large (%zu bytes)", total);
        } else {
            memcpy(u->config_desc, cfg, total);
            u->config_len = total;
        }
    }
    (*dev)->Release(dev);
}

int ux1_usb_find_units(ux1_usb_unit *units, int max, char *err, size_t errlen) {
    CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");
    if (match == NULL) {
        snprintf(err, errlen, "IOServiceMatching failed");
        return -1;
    }
    add_int(match, "idVendor", UX1_VENDOR_ID);
    add_int(match, "idProduct", UX1_PRODUCT_ID);

    io_iterator_t it = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, match, &it);  // consumes `match`
    if (kr != KERN_SUCCESS) {
        snprintf(err, errlen, "IOServiceGetMatchingServices failed (0x%08x)", kr);
        return -1;
    }
    int found = 0;
    io_service_t svc;
    while ((svc = IOIteratorNext(it)) != IO_OBJECT_NULL) {
        if (found < max) read_unit(svc, &units[found]);
        found++;
        IOObjectRelease(svc);
    }
    IOObjectRelease(it);
    return found;
}

const char *ux1_usb_speed_str(uint8_t speed) {
    switch (speed) {
    case kUSBDeviceSpeedLow: return "low-speed (1.5 Mb/s)";
    case kUSBDeviceSpeedFull: return "full-speed (12 Mb/s)";
    case kUSBDeviceSpeedHigh: return "high-speed (480 Mb/s)";
    case kUSBDeviceSpeedSuper: return "superspeed (5 Gb/s)";
    }
    return "unknown speed";
}
