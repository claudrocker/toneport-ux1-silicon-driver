# Proposal

## Why

`add-protocol-probe` verified the capture side of the UX1 on macOS, but no audio has gone *out* of it yet. The OUT endpoint has only carried silence. The Core Audio driver needs evidence for playback just as it had for capture:
- Does each alternate setting's OUT stream use the same format as its IN stream?
- Does fixed host pacing (the 44/45-frame pattern) keep the stream clean, or does the device need the host to follow its own clock the way Linux does?
- Which output channel reaches which ear?
- Does the device monitor the input in hardware?
- How large is the device's own round-trip latency, and how small can the USB buffering be on this Mac and hub before packets fail?

The user heard a small delay between playing and hearing, so latency also has to be measured, not guessed.

## What Changes

- Add a command-line tool, `ux1-play`, that takes exclusive control of one UX1 (reusing the `device-session` layer) and streams audio to the isochronous OUT endpoint `0x01` for a bounded time. The audio can be:
  - a generated sine tone at a chosen frequency and level, on both channels or on only the left or right one;
  - a PCM WAV file (16- or 24-bit, mono or stereo) whose sample rate matches the alternate setting.
- Keep levels safe for headphones. The UX1 has no output volume knob, so:
  - generated signals default to −20 dBFS;
  - WAV files are attenuated by 12 dB unless the user asks otherwise;
  - every signal fades in and out.
- Add a **loopback test**. A cable runs from a UX1 output to its instrument input. `ux1-play` plays a reference signal (a click train or a tone) while it captures the input, then reports:
  - the frequency and level that came back;
  - the round-trip latency of each click in samples and milliseconds (minimum, median, maximum);
  - the captured audio, written to WAV on request.
- Make the USB queue depth (transfers in flight × packets per transfer) configurable and report failed OUT and IN packets. This finds the smallest buffering that streams cleanly.
- Record the verified playback findings in `docs/protocol.md`:
  - output format per alternate setting;
  - pacing;
  - channel mapping;
  - hardware monitoring;
  - latency;
  - minimum queue depth.

Out of scope:
- Software monitoring (mixing the input into the output).
- Resampling WAV files to another rate.
- Integration with Core Audio. That belongs to `add-coreaudio-driver`.

## Capabilities

### New Capabilities
- `audio-playback`: streaming audio to the UX1's OUT endpoint at a chosen alternate setting, from a generated tone or a WAV file, with safe levels, channel selection, a configurable queue depth and a playback report.
- `loopback-test`: playing a reference signal while capturing the input through a physical output-to-input cable, and reporting the returned frequency, level and round-trip latency.

### Modified Capabilities
<!-- None. ux1-capture keeps its behavior: duplex mode still sends silence. The device-session requirements are reused unchanged. -->

## Impact

- New portable code, unit-tested without hardware:
  - signal generation (tone, click train, fades, 16/24-bit encoding);
  - a PCM WAV reader;
  - click-onset detection for latency.
- `ux1_stream` is extended to take an OUT fill callback and a queue depth. Its default behavior stays the same (silence, 8 × 8), so `ux1-capture` is unaffected.
- New tool `ux1-play` and its `Makefile` target, using libusb as `ux1-capture` does.
- Device impact: same as `ux1-capture` (configuration 1, interface 0, alternate settings, the same vendor requests), plus **audible output**. Levels are capped by the defaults above.
- Hardware needed for verification: headphones on the UX1, and a 1/4" cable (the guitar cable) for the loopback test.
