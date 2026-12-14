# Tasks

## 1. Build scaffolding

- [x] 1.1 Create the `src/`, `tools/`, `tests/` and `fixtures/` layout and a `Makefile` with `all`, `test` and `clean` targets, using only Command Line Tools `cc`. Verify that `make clean && make` succeeds on an empty stub and that `build/` is listed in `.gitignore`.

## 2. Descriptor parser (portable core)

- [x] 2.1 Implement `src/ux1_descriptor.{h,c}`, which parses a raw configuration descriptor buffer into the configuration → interface → alternate setting → endpoint model. It bounds-checks every `bLength` against the buffer end and `wTotalLength`, and skips unknown descriptors by length. Verify with unit tests in `tests/test_descriptor.c` that a synthetic UX1-shaped descriptor parses to 1 interface, 5 alternate settings and 2 endpoints each, all passing under `make test`.
- [x] 2.2 Add malformed-input tests: buffer shorter than 9 bytes, `wTotalLength` larger than the buffer, an endpoint descriptor cut off midway, `bLength` 0 (infinite-loop guard) and a wrong `bDescriptorType`. Verify that each returns an error and never a partial model, under `make test` and with `-fsanitize=address,undefined` reporting nothing.

## 3. Expected profile and validator (portable core)

- [x] 3.1 Implement `src/ux1_profile.{h,c}` with the expected profile table from the spec (class 255; 1 configuration; interface 0 with alternate settings 0–4; EP `0x01` OUT and `0x82` IN; max packet sizes 0/0, 192/200, 180/188, 288/300, 270/282; `bInterval` 1). The validator returns a list of mismatches (field path, expected, actual). Verify with unit tests that the synthetic UX1 descriptor matches with zero mismatches.
- [x] 3.2 Add mismatch tests: a changed max packet size on `0x82` alt 2, a missing alt 4, an extra endpoint, an endpoint that is bulk instead of isochronous, and a wrong endpoint direction. Verify that each produces exactly the expected mismatch entries, under `make test`.

## 4. macOS read-only device access

- [x] 4.1 Implement `src/ux1_usb_darwin.{h,c}`, which enumerates `IOUSBHostDevice` services matching VID `0x0e41` / PID `0x4141` and, for each, reads the vendor and product strings, `bcdDevice`, device class, speed, location ID and the cached configuration descriptor through `GetConfigurationDescriptorPtr`, without calling `USBDeviceOpen` or sending any request. Verify by inspection with `grep` that no `USBDeviceOpen`, `DeviceRequest`, `SetConfiguration` or `CreateInterfaceIterator` call exists, and that `make` links against IOKit and CoreFoundation.

## 5. `ux1-discover` CLI

- [x] 5.1 Implement `tools/ux1-discover.c` with the human-readable report and the exit statuses 0, 1, 2 and 3, including the error > mismatch > match ordering. Verify on hardware with the UX1 connected through the hub: the output shows "Line 6 / TonePort UX1", full speed, the location ID and "match", and `echo $?` prints 0.
- [x] 5.2 Verify the "not found" path: with the UX1 unplugged, the tool says no unit was found and exits with 2.
- [x] 5.3 Add `--json`, written with a small string-escaping emitter. Verify that `build/ux1-discover --json | python3 -I -m json.tool` parses cleanly with the unit connected, and also with it unplugged (an empty unit list, exit 2).
- [x] 5.4 Add `--from-file <file>` and `--save <file>` (`--save` is an error when more than one unit is present). Verify that `--save` writes a file whose size equals `wTotalLength` and that `--from-file` on that file reports a match with exit 0.
- [x] 5.5 Verify that discovery is read-only on hardware: compare `ioreg -p IOService -l -r -n "TonePort UX1@*"` before and after running the tool. There must be no new interface children and no configuration set, and the tool must still succeed while another process (such as the browser) holds a user client.

## 6. Verified profile record

- [x] 6.1 Capture `fixtures/ux1-config-descriptor.bin` from the physical unit with `--save`, and write `fixtures/ux1-config-descriptor.md` with the provenance (capture date, macOS version, arm64, Belkin hub, `bcdDevice` 0.01) and a hex dump. Verify that the documented hex dump matches `xxd fixtures/ux1-config-descriptor.bin`.
- [x] 6.2 Add a unit test that validates the recorded fixture against the profile, and a test that truncates the fixture at an endpoint boundary and expects an error. Verify that both pass under `make test` without the device connected.

## 7. Documentation

- [x] 7.1 Write `README.md` with the project goal, build steps (`make`, `make test`), `ux1-discover` usage and the meaning of its exit statuses. Verify that every command in the README runs as written.

## Workflow follow-up

- Archive the change with `/opsx:archive` after review, so `device-discovery` becomes the main spec in `openspec/specs/`.
- Verify that `openspec validate --all` passes after archiving.
