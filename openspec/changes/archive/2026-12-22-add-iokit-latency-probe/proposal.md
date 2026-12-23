# Proposal

## Why

The UX1 itself adds only about 3.5 ms, but the smallest queue that streamed cleanly through libusb was 24 ms, too much for playing live. Part of that limit is libusb's own: on macOS it schedules at least 4 ms ahead and hides both underruns and the start frames of the streams. Before designing the Core Audio driver we need to know how low the latency can go when we schedule USB directly through IOKit from a real-time thread, and which latency actually feels immediate to the player.

## What Changes

- Add a command-line tool, `ux1-lowlat`, that takes exclusive control of one UX1 through IOKit, without libusb, and streams both directions on explicitly chosen USB bus frames from a real-time thread. The user can set how often audio is processed (**period**) and how far ahead of the bus it is written (**safety margin**).
- Count missed and late bus frames exactly, report how much time was left in each direction, and also detect dropouts in the audio itself. Runs can be repeated under CPU load.
- Measure the device's round-trip latency against bus frame numbers, removing the 1–2 ms uncertainty left by `add-playback-probe`.
- Add a **sweep** that tries a list of period and safety settings in one session and reports the lowest clean one.
- Add **live monitoring**: the guitar goes from the instrument input through the Mac to the UX1 headphones, with low default gain, a peak limiter and protection against feedback. The user plays at several latencies and says from which one it feels immediate.
- Record the results in `docs/protocol.md`: the achievable latency, the settings that achieve it, the behavior under CPU load, and the latency target for the driver.

Out of scope:
- The Core Audio plug-in. That is `add-coreaudio-driver`, which will use these results.
- Effects or amp modeling in the monitoring path.
- Changes to the behavior of `ux1-capture` and `ux1-play`, which stay on libusb.

## Capabilities

### New Capabilities
- `low-latency-streaming`: full-duplex streaming on explicit USB bus frames with a configurable period and safety margin, exact accounting of missed frames and dropouts, bus-aligned round-trip measurement, and a sweep for the lowest clean setting.
- `live-monitoring`: hearing the instrument input on the UX1 outputs through the host, at a known latency, with protections for loudness and feedback.

### Modified Capabilities
<!-- None. The device-session requirements apply unchanged to the new tool. -->

## Impact

- New code: an IOKit session and streaming engine; portable, unit-tested pieces for frame accounting, dropout detection and the monitoring path; the tool `ux1-lowlat`.
- Refactor: the vendor protocol (request `0x67`) moves out of the libusb session into a portable module shared by both sessions. Behavior stays the same, and it becomes testable against a simulated device.
- Dependencies: none new. `ux1-lowlat` links only system frameworks.
- Device impact: the same vendor requests, configuration and alternate settings as the existing tools, plus audible output.
- Hardware needed: the guitar cable as a loopback for the measurements; then the guitar and headphones for the monitoring test.
