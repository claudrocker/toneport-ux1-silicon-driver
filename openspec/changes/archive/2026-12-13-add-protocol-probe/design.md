# Design

## Context

`device-discovery` delivered a portable descriptor core (`src/ux1_descriptor`, `src/ux1_profile`) and a read-only IOKit layer (`src/ux1_usb_darwin`). Since enumeration, the unit has had no driver and no active configuration. The only protocol reference is the Linux driver `sound/usb/line6` (GPL-2.0, read but never copied). What we take from it, as **protocol facts to verify** rather than code:
- **Vendor request `0x67`** carries every command. It is host-to-device, vendor type, device recipient.
- **Write-data:** OUT with value `0x0022`, index = address and the data as payload. Then poll an IN request with value `0x0012` (1 byte) every ~2 ms until the byte is not `0xff`; `0` means OK. The retry limit is 50.
- **Read-data:** OUT with value `(len << 8) | 0x21`, index = address and no payload. Poll value `0x0012` until the returned length is not `0xff`, then fetch the data with an IN request with value `0x0013`.
- **Setup order:**
  1. Set alternate setting 2 on interface 0 (done at probe time).
  2. Read the serial number (`0x80d0`, 4 bytes) and firmware version (`0x80c2`, 1 byte).
  3. Write the host's Unix seconds to `0x80c6`.
  4. Send the enable command (`0x0301`).
  5. Select the input source.
  6. After about **1 s**, start the "monitor" stream, which runs IN **and** OUT together. The OUT packet sizes are derived from the IN packets.
- **Streaming:** one isochronous packet per 1 ms frame, each submitted with the endpoint's wMaxPacketSize. The bytes in each received packet are interleaved stereo S16LE; Linux only uses alternate setting 2 at 44.1 kHz.

Requirements are in `specs/device-session/spec.md` and `specs/audio-capture/spec.md`.

## Goals / Non-Goals

**Goals:**
- Get evidence for each hypothesis (H1–H7 below) with as little code as possible.
- Keep format math, WAV writing and signal analysis portable and unit-tested, because the Core Audio driver will reuse them.
- Never leave the device in a state that requires unplugging it.

**Non-Goals:**
- Low latency, glitch-free long captures or clock-drift handling. These belong in the driver.
- An implicit-feedback OUT stream. Duplex mode sends silence with nominal packet sizes; mirroring IN sizes like Linux is only needed for real playback.
- Choosing the USB stack for the final driver. The probe uses libusb (D1), and that choice is revisited in `add-coreaudio-driver`.

## Hypotheses this probe settles

| Id | Hypothesis | Evidence that settles it |
|----|------------|--------------------------|
| H1 | Alt 1 = 48 kHz / 16-bit / stereo | byte rate ≈ 192,000 B/s, and a 440 Hz tone reads as 440 Hz |
| H2 | Alt 2 = 44.1 kHz / 16-bit / stereo | byte rate ≈ 176,400 B/s, and the tone reads as 440 Hz |
| H3 | Alt 3 = 48 kHz / 24-bit packed / stereo | byte rate ≈ 288,000 B/s, the tone reads as 440 Hz, and the audio is clean when decoded as 24-bit |
| H4 | Alt 4 = 44.1 kHz / 24-bit packed / stereo | byte rate ≈ 264,600 B/s, the tone reads as 440 Hz, and the audio is clean when decoded as 24-bit |
| H5 | Capture works without an OUT stream | capture-only mode gets non-empty packets; otherwise only duplex mode does |
| H6 | The mono instrument input maps to … | per-channel levels: left only, right only, or both |
| H7 | The Linux init sequence is sufficient on macOS | the session initializes and streams without errors |

The results go to `docs/protocol.md`, together with the commands and the reports that back them.

## Decisions

### D1. libusb for the probe's control and isochronous I/O
- libusb 1.0.30 (Homebrew) wraps the IOKit isochronous machinery (frame lists, bus frame numbers, run loop) behind a small asynchronous API that is well tested on macOS.
- The UX1 has no kernel driver attached, so `libusb_open`, `libusb_set_configuration(1)`, `libusb_claim_interface(0)` and `libusb_set_interface_alt_setting` all work from user space without entitlements.
- *Alternative, IOKit `IOUSBInterfaceInterface` (`ReadIsochPipeAsync`):* no dependency and closer to what a plug-in might use. But it would need several hundred lines of frame-list and run-loop code before we learn anything about the protocol. Rejected for the probe.
- *Alternative, IOUSBHost.framework:* Objective-C and more code. Rejected for the same reason.
- The session API in `ux1_session.h` uses no libusb types, so the stack can be replaced later without touching the tool logic.

### D2. Busy detection without forcing access
On macOS, libusb first tries an exclusive "seize" open. If another process holds the device, the later `set_configuration` or `claim_interface` call fails with `LIBUSB_ERROR_BUSY` or `LIBUSB_ERROR_ACCESS`, which is mapped to the "busy" status. We never call `libusb_reset_device` or `libusb_detach_kernel_driver`. The earlier finding that Brave held a user client is the expected trigger. The fix the tool suggests is closing the WebUSB tab or the browser.

### D3. Session order mirrors Linux
1. Open the single matching unit (VID/PID). With more than one, fail and list the location IDs.
2. Set configuration 1, claim interface 0, set the requested alternate setting.
3. Read the serial number and firmware version. A failure here is reported as unavailable and does not abort.
4. Write the clock, send enable, select the source. A failure here aborts.
5. Wait 1000 ms (Linux `TONEPORT_PCM_DELAY`).
6. Start streaming.

The polling uses a 2 ms delay and 50 retries (a ~100 ms budget), each control transfer with a 1000 ms timeout.

### D4. Isochronous streaming loop
- Keep 8 IN transfers in flight, each with 8 packets of the alternate setting's wMaxPacketSize. That is 64 ms of buffering, generous enough to absorb host scheduling jitter. Each completion's packets go to a sink callback, and the transfer is resubmitted until the stop flag is set.
- Duplex mode adds 8 OUT transfers with 8 packets each. Their sizes follow the nominal rate: 48 frames per ms at 48 kHz; at 44.1 kHz a 10-frame cycle of 44 and 45 (nine 44s and one 45 per 10 ms). The OUT buffers are zero-filled.
- The main thread runs `libusb_handle_events_timeout_completed` with 100 ms timeouts until the duration expires or SIGINT sets a `volatile sig_atomic_t` flag. It then cancels the in-flight transfers and drains the remaining events before going idle.
- The byte rate is measured on **bus time**: total audio bytes ÷ (packets processed ÷ 1000), since each packet covers one 1 ms frame. That avoids host-timer jitter. Wall-clock duration is reported alongside it.

### D5. Portable signal and format core
- `ux1_format`: the alternate-setting → format table, frame size, expected byte rate, packed-24 and S16 decoding into int32, and the nominal OUT packet-size generator.
- `ux1_wav`: a streaming WAV writer. It writes a header with placeholder sizes, appends frames, and patches the RIFF and data sizes on close. It supports 16 and 24-bit, two channels.
- `ux1_analysis`: online accumulators that need no full buffer in memory (60 s at alternate setting 3 is about 17 MB):
  - Leftover-byte carry, so that frames split across packets are rejoined.
  - Per-channel peak and sum of squares, reported in dBFS.
  - Packet-size histogram.
  - Per-channel frequency estimation by zero crossings: DC removed with a one-pole high-pass, positive-going crossings detected with hysteresis at 10% of the running peak, and the crossing times interpolated linearly. The frequency is (crossings − 1) × rate ÷ (time of the last crossing − time of the first). For a clean tone this is accurate to well under 0.1%, much tighter than the 1% the spec asks for.

### D6. CLI and exit statuses
`ux1-capture -o FILE.wav [--alt 1-4] [--input instrument|mic|line|inst+mic] [--seconds 1-60] [--duplex] [--raw FILE] [--json]`
- Exit statuses: `0` success · `1` error · `2` not found · `4` busy · `5` no audio data. Status 3 stays reserved for "mismatch" in `ux1-discover`, so the numbers are unique across the project's tools.
- Arguments are validated before the device is opened.
- Progress messages go to stderr, the report to stdout (as text, or JSON with `--json`). The JSON emitter follows the same approach as `ux1-discover`.

### D7. Build
- The `Makefile` adds `build/ux1-capture`, linked against `pkg-config --cflags --libs libusb-1.0`.
- `make test` also builds and runs `build/test_capture`, which uses only the portable core (no libusb).
- `ux1-discover` remains dependency-free.

### Layout additions
```
src/ux1_format.{h,c}     format table, decoding, OUT packet sizing (portable)
src/ux1_wav.{h,c}        streaming WAV writer (portable)
src/ux1_analysis.{h,c}   levels, frequency, packet stats (portable)
src/ux1_session.{h,c}    libusb session: open/claim, vendor protocol, idle
src/ux1_stream.{h,c}     libusb isochronous capture (+ duplex silence)
tools/ux1-capture.c      CLI
tests/test_capture.c     unit tests for the portable core
docs/protocol.md         verified findings
```

## Risks / Trade-offs

- [Vendor requests could put the device into a strange state] → We only send the exact sequence Linux has used for years on the same model. Returning to idle is guaranteed. Worst case, unplugging and replugging resets the device; the UX1 has no persistent settings to corrupt.
- [Brave or another WebUSB client holds the device] → The "busy" status with a clear message (D2). The user closes the tab.
- [Isochronous packet loss through the USB-C hub] → The failed and empty packet counts make it visible. The 64 ms buffering absorbs jitter. If losses persist, we compare against a run with no other devices on the hub.
- [The device needs the OUT stream (Linux always runs both)] → Duplex mode exists exactly to test this (H5). If needed, the driver design will take it into account.
- [24-bit samples might not be packed 3-byte little-endian] → The raw dump allows offline analysis of the byte layout, and the WAV decoded as packed 24-bit will be audibly broken if the guess is wrong.
- [The device stays at configuration 1 after the probe] → This is harmless: interface 0 is back at alternate setting 0 with no bandwidth reserved. `ux1-discover` still validates it, because discovery reads the configuration descriptor regardless of whether a configuration is active.
- [Hearing the result needs the user's ears] → The objective checks (byte rate, tone frequency, levels by contrast) carry the acceptance. Listening is only a sanity check.
