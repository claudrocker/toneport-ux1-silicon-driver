# Design

## Context

The repo is empty apart from OpenSpec. The target is a MacBook Air M1 running macOS 15 with only the Xcode Command Line Tools, so there is no Xcode project and no signing. The unit is a vendor-specific (class 255) full-speed device. It sits behind a Belkin USB-C hub, no macOS driver matches it, and it has no active configuration. An earlier exploration (since deleted) showed that its configuration descriptor can be read from user space without opening the device. Requirements are in `specs/device-discovery/spec.md`.

## Goals / Non-Goals

**Goals:**
- Build a small C core (descriptor parser and profile validator) with no OS dependencies, so later changes and the Core Audio plug-in can reuse it.
- Keep the macOS access layer thin and strictly read-only.
- Make tests run without hardware.

**Non-Goals:**
- Picking the USB stack for isochronous streaming. That is decided in `add-protocol-probe`.
- Hot-plug notifications. Discovery takes a one-shot snapshot.
- Interpreting alternate settings as audio formats.

## Decisions

### D1. Read descriptors through IOKit's cached copy, not libusb
Use the legacy IOUSBLib `IOUSBDeviceInterface` on services matched with `IOServiceMatching("IOUSBHostDevice")` (the device class on current macOS, Apple Silicon included), filtered by VID/PID. Call `GetConfigurationDescriptorPtr`, `GetDeviceClass`, `GetNumberOfConfigurations`, `GetDeviceReleaseNumber` (`bcdDevice`), `GetDeviceSpeed` and `GetLocationID`, and read the vendor and product strings from registry properties. None of these calls require `USBDeviceOpen`, and the descriptor comes from the copy the USB stack cached at enumeration, so **no request reaches the device**. That satisfies the read-only requirement with no exclusive access, even when another process (such as the browser seen earlier) holds a user client.
- *Alternative, libusb:* `libusb_get_config_descriptor` also works without opening, but returns only a parsed struct, never the raw bytes the capture requirement needs. Getting raw bytes through `libusb_get_descriptor` needs `libusb_open`, which on macOS tries an exclusive "seize" open. That breaks the read-only and shared-access guarantees. libusb stays a candidate for streaming later.
- *Alternative, IOUSBHost.framework (`IOUSBHostDevice`):* the modern API, but it is Objective-C and creating the object opens the device, by default with exclusive capture. Rejected for discovery.

### D2. Platform-free core that operates on raw bytes
`ux1_descriptor` parses a raw configuration descriptor buffer into a small model: configuration → interfaces → alternate settings → endpoints. It checks every `bLength` and `bDescriptorType` against the buffer end and `wTotalLength`. Truncation or inconsistent lengths return an error code and never a partial model. Unknown class-specific descriptors are skipped by their `bLength`. `ux1_profile` holds the expected profile as a constant table, compares a parsed model against it and returns a list of mismatches (field path, expected, actual). Device-level checks such as class 255 take values from the device descriptor and are skipped in offline mode, which only has the configuration descriptor.
- *Why raw bytes everywhere:* the device path and the offline path run exactly the same code, so the recorded capture really tests the device logic.

### D3. CLI surface and exit statuses
`ux1-discover [--json] [--save <file>] [--from-file <file>]`
- Default: snapshot every matching unit, validate and print a human-readable report.
- `--json`: one JSON document on stdout; diagnostics go to stderr. The JSON is written by a small emitter in the tool (no dependency) that escapes strings properly.
- `--save <file>`: write the raw configuration descriptor of the unit found. With more than one unit this is an error, to avoid ambiguity.
- `--from-file <file>`: validate a saved capture without touching USB.
- Exit statuses: `0` all units match · `1` error (I/O, malformed descriptor, bad usage) · `2` no unit found · `3` at least one mismatch. If several units give different results, error outranks mismatch, and mismatch outranks match.

### D4. Recorded capture with provenance
`fixtures/ux1-config-descriptor.bin` (raw bytes, produced by `--save` from the real unit) sits next to `fixtures/ux1-config-descriptor.md`, which records the capture date, macOS version, architecture, hub use and the hex dump. The test suite validates the `.bin` against the profile.

### D5. Build and tests
A plain `Makefile` using `cc` from the Command Line Tools: `make` builds `build/ux1-discover` and links `-framework IOKit -framework CoreFoundation`; `make test` builds and runs `build/test_descriptor`. The tests are plain C with a tiny assert helper and no framework. They cover synthetic descriptors (valid, each mismatch kind, each truncation point) plus the recorded fixture.

### Layout
```
src/ux1_descriptor.{h,c}   raw-bytes parser (portable)
src/ux1_profile.{h,c}      expected profile + validator (portable)
src/ux1_usb_darwin.{h,c}   IOKit enumeration, read-only (macOS)
tools/ux1-discover.c       CLI
tests/test_descriptor.c    unit tests
fixtures/                  recorded capture + provenance
```

## Risks / Trade-offs

- [IOUSBLib `IOUSBDeviceInterface` is a legacy API and could be deprecated] → It is still in the macOS 15 SDK. It is isolated in `ux1_usb_darwin.c`, so swapping it out only touches that file.
- [The cached descriptor could, in principle, differ from what the device would answer live] → The cache is what macOS read from the device at enumeration. The live-read alternative needs an exclusive open, which the spec forbids.
- [The profile is learned from a single unit; other UX1 firmware revisions might differ] → Mismatches are reported field by field rather than as a hard failure, and the profile records the `bcdDevice` (0.01) it was verified on.
- [The hub could affect enumeration] → Bus speed and location are reported, so hub-related problems are visible. The spec includes a scenario for attachment through a hub.
