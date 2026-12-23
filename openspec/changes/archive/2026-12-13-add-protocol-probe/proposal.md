# Proposal

## Why

`device-discovery` confirmed the UX1's USB layout, but not one sample of audio has come out of it on macOS yet. Before we design the Core Audio driver we need hard answers to protocol questions that today are only hypotheses:
- Which initialization sequence the device needs.
- Which audio format each alternate setting carries: 44.1 or 48 kHz, 16 or 24 bits.
- Whether capture works without a running playback stream.
- How the mono instrument input maps onto the stereo stream.

A small, controlled probe that captures real audio answers them with evidence and keeps the risk low before we invest in the driver.

## What Changes

- Add a command-line tool, `ux1-capture`, that takes exclusive control of one UX1:
  - Initializes it with the vendor control sequence observed in the Linux driver: sync the device clock, enable the device, select the input source.
  - Streams the isochronous IN endpoint at a chosen alternate setting (1–4) for a bounded time.
  - Writes the audio to a WAV file.
- Allow selecting the input source (instrument, microphone, line, instrument + microphone).
- Offer a duplex mode that also streams silence on the OUT endpoint while capturing, to test whether capture depends on a running playback stream.
- Report measurements that confirm or refute each format hypothesis:
  - Packet statistics.
  - The measured byte rate.
  - Per-channel peak and RMS levels.
  - The dominant frequency of the captured signal (checked against a known reference tone).
- Read and report the device's firmware version and serial number.
- Always return the device to an idle state on exit, including on error or Ctrl-C: alternate setting 0, interface released.
- Record the verified protocol findings (which hypotheses held, with evidence) in `docs/protocol.md`.

Out of scope:
- Audible playback. Duplex mode only sends silence; real playback is `add-playback-probe`.
- Integration with Core Audio.
- Hardware monitoring and LED control.

## Capabilities

### New Capabilities
- `device-session`: taking and releasing exclusive control of a UX1, the vendor initialization sequence, input source selection and device info reads (firmware version, serial number), with guaranteed return to idle.
- `audio-capture`: streaming audio from the UX1 at a chosen alternate setting, writing it to WAV, and reporting the measurements used to verify the stream format.

### Modified Capabilities
<!-- None. device-discovery stays read-only and is not changed: ux1-capture is a separate tool that explicitly takes control of the device. -->

## Impact

- New code: a USB session layer built on libusb; capture streaming; a WAV writer and signal-analysis helpers (portable, unit-tested); the `ux1-capture` tool.
- New dependency: libusb 1.0 from Homebrew (already installed). The `Makefile` gets it through `pkg-config`. `ux1-discover` keeps using only IOKit.
- Device impact: unlike discovery, this tool **changes device state**. It sets configuration 1, claims interface 0, selects alternate settings and sends vendor requests (the same ones the Linux driver sends). It needs exclusive access, so another app holding the device (such as a browser with WebUSB) makes it fail cleanly.
- New documentation: `docs/protocol.md` (verified findings) and README usage.
