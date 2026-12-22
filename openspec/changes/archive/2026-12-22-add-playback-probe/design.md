# Design

## Context

See proposal.md for the motivation. Current state, from `add-protocol-probe` and `docs/protocol.md`:
- `ux1_session` opens, initializes and releases the UX1, and is reused unchanged.
- `ux1_stream_run` streams IN, plus optional **silent** OUT, with a fixed queue of 8 transfers × 8 packets. It stops after N IN packets of bus time. OUT buffers are calloc'd zeros and only their packet lengths are refilled, using `ux1_out_pacer` (a 44/45-frame pattern at 44.1 kHz).
- The IN rate measured exactly nominal: 176,400 B/s with a 9:1 pattern of 44- and 45-frame packets. The device clock therefore appears locked to the USB frame clock.
- The descriptors show no feedback or sync endpoint. Endpoint `0x01` is a plain isochronous OUT endpoint.
- The Linux reference sizes each OUT packet like the last IN packet (implicit feedback). Its software monitor mixes the input into the output only for 16-bit streams. A comment says devices with 6 bytes per frame "support hardware monitoring".
- The UX1 has no output volume knob, only mic gain. Loudness is set entirely by the samples sent.
- Constraints: Command Line Tools only, libusb from Homebrew, user space, no copying of GPL code.

## Goals / Non-Goals

**Goals:**
- Extend the stream layer so it can carry real audio out, with a configurable queue, without changing `ux1-capture`.
- Keep every piece of signal logic portable and unit-tested without hardware: generation, encoding, WAV reading, click detection.
- Order the hardware experiments so that no test can create an acoustic or electrical feedback loop, and no test is loud.

**Non-Goals:**
- Low-latency real-time scheduling (thread priorities, workgroups). That belongs to the driver.
- Implicit-feedback pacing, unless P2 fails.
- Any change to `ux1-discover` or the existing specs.

## Hypotheses this probe settles

| ID | Hypothesis | How it is checked |
|---|---|---|
| P1 | Each alternate setting's OUT format equals its verified IN format | Loopback tone at alts 1–4 returns at 440 Hz ±1%. The headphones also sound in tune |
| P2 | Fixed pacing (the 44/45 pattern) is enough: the device follows the USB frame clock and needs no host feedback | 30 s loopback click train: delays stay within 1 ms from first to last click, and 0 packets fail |
| P3 | OUT channel 0 is the left ear and channel 1 the right | The user listens to left-only and right-only tones |
| P4 | The UX1 has no hardware monitoring at 16 bit (and maybe at 24 bit) | Guitar plugged in, headphones on, silence playing at each alt: does the user hear the guitar? |
| P5 | The device's own round-trip latency is small and fixed | Loopback click delays, repeated over several runs and queue depths |
| P6 | Small queues (down to 2 × 1 ms) stream without failed packets through the hub | Loopback with decreasing queue depth: failed OUT and IN packet counts, slip, and click-delay spread |

## Decisions

### D1. Extend `ux1_stream`; don't fork it
`ux1_stream_opts` gains:
- `out_fill(ctx, uint8_t *buf, int frames)`. When set, it is called for every OUT packet as it is (re)submitted, writing `frames` frames into the packet buffer. It returns the number of frames it wrote. It returns 0 once the source is finished (a WAV file ended, or the fade-out after an interrupt is done).
- `no_capture` (default off, so existing callers are unaffected), for playback-only runs without an IN stream.
- `num_xfers` and `pkts_per_xfer`. The value 0 means the old defaults, 8 and 8.

The stream also reports a **slip** per direction: how far completions lagged behind one packet per ms of wall-clock time. When a queue runs dry the host controller may skip bus frames without failing any packet, so failure counts alone can miss an underrun. The measured frame rate in the report uses this wall-clock time.

The stop condition becomes "bus time reached". It is counted on IN packets when capturing and on OUT packets otherwise. A source that returns 0 also ends the run, after the queued OUT packets complete, so the audio is not cut off. With no `out_fill` and `duplex` set, the old silent-OUT behavior is kept bit for bit, so `ux1-capture` needs no change.

*Alternative:* a separate playback stream module. Rejected because cancel/drain, heap state and error handling would be duplicated, and they were the hardest parts to get right.

### D2. Fixed pacing first (P2)
Keep `ux1_out_pacer`. The IN stream's exact nominal rate is strong evidence that the device runs on the USB frame clock. If P2 fails (the delay drifts, or OUT packets fail), the fallback is Linux-style implicit feedback: size each OUT packet like the most recent IN packet. That fallback would be a follow-up change, not part of this one.

### D3. Frame-indexed latency
Each OUT packet goes on the bus one frame after the previous one, so OUT frame *k* (counted from the first OUT packet) and IN frame *j* (counted from the first IN packet) are both bus-time positions. The click delay is the arrival frame minus the sent frame:
- It includes the device's DAC → analog → ADC path.
- It also includes any skew between when the two streams actually start on the bus. Both are submitted in the same burst, so the skew should be a ms or two. P5 checks that it stays constant across runs.
- Host queue depth does **not** enter this number, because packets are indexed by bus position, not by submission time. The report still shows the queue depth, because a real driver adds that much on top.

*Alternative:* reading USB frame numbers through IOKit. That would be more exact, but it would mean dropping libusb for streaming. Deferred, and only worth doing if the skew turns out to vary.

### D4. Portable signal core (`src/ux1_signal.{h,c}`)
- A sine generator with a double-precision phase accumulator; the level is given in dBFS peak.
- A raised-cosine fade envelope: 20 ms in and out, and an out-fade that can be started at any frame (used for Ctrl-C).
- A click train: a 1 ms raised-cosine pulse every 250 ms, the first one after 250 ms of silence so the noise floor can be measured. The loopback tone has the same silent lead. The generator records the sent frame index of each pulse onset.
- A channel mask: both, left or right.
- An encoder from floating-point frames to the stream's 16-bit or packed 24-bit little-endian stereo frames, clamped.

### D5. WAV reader (`ux1_wav_read` in `src/ux1_wav.{h,c}`)
- Parses RIFF chunks in any order and skips unknown chunks.
- Accepts PCM (format tag 1, or WAVE_FORMAT_EXTENSIBLE with the PCM subformat), 16- or 24-bit, 1 or 2 channels.
- Rejects everything else with a specific message.
- Streams frames on demand and does not load the whole file.
- The attenuation is applied while converting to the output format.

### D6. Click detection (`src/ux1_latency.{h,c}`)
- Runs on the captured R channel, which carries the instrument at full level (H6).
- Signal chain:
  1. A one-pole DC block, as in `ux1_freq`.
  2. A noise floor estimated from the captured audio before the first click is due.
  3. The detection threshold: max(floor × 8, run peak × 0.25).
  4. An onset is the first threshold crossing (interpolated), minus the time the known pulse shape takes to rise to that threshold, rounded to a frame. No new onset can start for the next 100 ms.
- Each onset is paired with the latest click sent before it, within a 0–200 ms window. Unpaired onsets are counted as stray.
- The result is the clicks sent, the clicks detected, the strays, and the minimum, median and maximum delay.
- "No loopback signal" means fewer than half of the clicks were detected, or, for the tone, the captured RMS is less than 20 dB above the noise floor.
- Unit tests use synthetic captures: a delayed, low-passed and noisy copy of the click train.

### D7. Tool `ux1-play`
```
ux1-play (--tone HZ | --wav FILE | --loopback [--signal click|tone] [--tone HZ])
         [--alt 1-4] [--seconds 1-60] [--level dBFS] [--atten dB]
         [--channel both|left|right] [--xfers 1-16] [--pkts 1-16]
         [-o capture.wav] [--json]
```
- Arguments are validated before USB is touched. The WAV header is also read before the device is opened.
- The flow follows `ux1-capture`: open → set alt → firmware/serial → init (instrument input) → wait 1 s → stream → close.
- In loopback mode, before streaming, the tool prints a one-line reminder about the cable on stderr.
- Exit statuses: 0 ok, 1 error, 2 not found, 4 busy, 5 no audio data (loopback only), 6 no loopback signal.

### D8. Ctrl-C fades instead of cutting
The SIGINT handler only sets a flag. `out_fill` sees the flag, starts the 20 ms fade-out and returns 0 when the fade ends. The stream then completes the queued packets and stops. Bus time and the interrupted flag are reported. A run fails as stalled when no transfer completes for 5 s. This replaces the fixed deadline of requested seconds + 5 s, which would abort a long run whose queue underruns.

### D9. Tiny queues and libusb
libusb on macOS schedules every isochronous submission at least 4 bus frames ahead. A queue of 4 ms or less therefore always skips bus time, and macOS occasionally rejects a submission as too old (`0xe00002ee`). Such a submission is retried up to 3 times and counted in the report, instead of ending the run. P6 therefore measures the smallest clean queue *through libusb*. Going lower needs direct IOKit scheduling, which is a decision for the Core Audio driver.

### Layout additions
```
src/ux1_signal.{h,c}     tone, click train, fades, channel mask, frame encoding
src/ux1_latency.{h,c}    click onset detection and delay statistics
src/ux1_wav.{h,c}        + streaming PCM WAV reader
src/ux1_stream.{h,c}     + out_fill, capture flag, queue depth
tools/ux1-play.c         playback and loopback tool
tests/test_playback.c    signal, WAV reader, latency and pacing tests
```

## Risks / Trade-offs

- **[Feedback loop]** If the UX1 monitors its input in hardware, the loopback cable connects the output back to the input. That can oscillate into a loud whistle. → P4 is checked first, with the guitar and without the cable. If any alternate setting monitors in hardware, that setting is excluded from loopback runs or run at −40 dBFS for 1 s. Loopback runs use short durations, and the user is told to keep the headphones off their ears during loopback runs.
- **[Loudness with no knob]** → Low default levels, a −6 dBFS ceiling on tones and a 12 dB default attenuation on WAV files. The first listening test uses −30 dBFS, with the headphones held away from the ears at first.
- **[Output too hot for the instrument input]** A line-level output fed into a high-impedance input can clip. → The click and tone default to −20 dBFS. The report shows the captured peak, so the level can be lowered.
- **[Start skew between OUT and IN]** This could add a few ms of variation to latency (D3). → Repeat runs and report the spread. Switch to IOKit frame numbers only if the spread is larger than 1 ms.
- **[Small queues fail on this hub]** → That is exactly what P6 measures. Failures are counted, not fatal, and the smallest clean queue goes into `docs/protocol.md` as input for the driver.
- **[Loopback latency is not what a player hears]** It is the device's own part. The driver adds its buffering on top. → `docs/protocol.md` reports both, together with the queue depth.
