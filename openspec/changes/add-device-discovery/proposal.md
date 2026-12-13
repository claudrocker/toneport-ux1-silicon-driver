# Proposal

## Why

Every later step (capture, playback, the Core Audio driver) depends on finding the TonePort UX1 on the bus and knowing its exact USB layout. An earlier throwaway exploration showed that the unit is a vendor-specific device that macOS leaves without a driver. Those observations were never recorded in a form we can check again. This change turns them into a repeatable, read-only check and a recorded device profile that later changes can build on.

## What Changes

- Add a command-line tool, `ux1-discover`, that finds connected TonePort UX1 units (VID `0x0e41`, PID `0x4141`) and reports how each one is identified and connected.
- Read each unit's configuration descriptor and validate it against a recorded **expected device profile**: vendor-specific class, one configuration, interface 0 with alternate settings 0–4, and isochronous endpoints `0x01` OUT and `0x82` IN with fixed per-alt max packet sizes.
- Report mismatches field by field, with distinct exit statuses for "matches", "not found", "mismatch" and "error".
- Offer JSON output so scripts and later changes can use the results.
- Keep the tool strictly read-only: it uses only standard descriptor reads. It never sets a configuration, claims an interface, selects an alternate setting, sends vendor requests or moves audio data.
- Record a raw descriptor capture from the physical unit, with where and how it was captured, as the verified source of the expected profile. Validation can also run offline against that capture, so tests do not need the hardware.
- Add a minimal build (Makefile, Command Line Tools only) and a test suite for the descriptor parser and validator.

Out of scope: interpreting alternate settings as sample rates or bit depths (that is `add-protocol-probe`), any device initialization, and audio I/O.

## Capabilities

### New Capabilities
- `device-discovery`: detecting TonePort UX1 units on USB, validating their descriptors against the verified device profile, and reporting the result in human-readable and machine-readable form without changing device state.

### Modified Capabilities
<!-- None: no specs exist yet. -->

## Impact

- New code: a small C library for descriptor parsing and profile validation, reused by later changes; the `ux1-discover` tool; unit tests; a binary descriptor fixture.
- New build files: a `Makefile` that uses only the Xcode Command Line Tools.
- Dependencies: only system frameworks (IOKit, CoreFoundation). This change does not use libusb; see design.md D1.
- No system changes: no kernel extensions, no DriverKit, no entitlements, nothing installed outside the repo.
