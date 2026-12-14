# TonePort UX1 on Apple Silicon

Goal: make the Line 6 TonePort UX1 (USB `0e41:4141`) usable as an audio interface on Apple Silicon Macs. Line 6 never shipped an Apple Silicon driver for it, and it is not USB-audio class-compliant. Everything runs in user space: no kernel extensions, no DriverKit.

Development is spec-driven with [OpenSpec](https://github.com/Fission-AI/OpenSpec): current behavior specs live in `openspec/specs/`, and changes in progress in `openspec/changes/`.

## Status

| Step | Change | State |
|------|--------|-------|
| Detect the device and validate its USB layout | `add-device-discovery` | done |
| Initialize the device and capture audio | `add-protocol-probe` | planned |
| Play audio | `add-playback-probe` | planned |
| Core Audio driver (AudioServerPlugIn) | `add-coreaudio-driver` | planned |

## Build

Requires only the Xcode Command Line Tools (`xcode-select --install`).

```sh
make            # builds build/ux1-discover
make test       # runs the unit tests (no hardware needed)
make test SAN=1 # same, with AddressSanitizer + UBSan
make clean
```

## `ux1-discover`

Finds connected TonePort UX1 units and checks that their USB descriptors match the expected profile. It is **read-only**: it never opens the device or sends it a request, and it reads only what macOS cached when the device was plugged in. It works through USB hubs, even while another app holds the device.

```sh
./build/ux1-discover                       # human-readable report
./build/ux1-discover --json                # one JSON document on stdout
./build/ux1-discover --save capture.bin    # also save the raw configuration descriptor
./build/ux1-discover --from-file fixtures/ux1-config-descriptor.bin   # validate offline
```

Exit status:

| Status | Meaning |
|--------|---------|
| 0 | every unit found matches the profile |
| 1 | error (USB access, malformed descriptor, bad usage) |
| 2 | no TonePort UX1 found |
| 3 | at least one unit differs from the profile (each differing field is listed) |

With several units, error outranks mismatch, and mismatch outranks match.

The expected profile comes from a real unit. The capture and its provenance are in `fixtures/ux1-config-descriptor.md`.

## Layout

```
src/        portable descriptor parser + profile validator; macOS IOKit access
tools/      command-line tools
tests/      unit tests
fixtures/   recorded captures from real hardware
openspec/   specs and change proposals
```

## References

The Linux kernel driver `sound/usb/line6` (GPL-2.0) is used only as a protocol reference. No code is copied from it.

Line 6, TonePort and POD Farm are trademarks of their respective owners. This project is not affiliated with or endorsed by Line 6 or Yamaha Guitar Group.

## License

[MIT](LICENSE)
