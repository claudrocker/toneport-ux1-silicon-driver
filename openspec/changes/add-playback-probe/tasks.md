# Tasks

## 1. Build scaffolding

- [x] 1.1 Extend the `Makefile`:
  - add `build/ux1-play`, linked with libusb the same way as `ux1-capture`;
  - add `build/test_playback`, portable core only;
  - make `make test` run all three test binaries.

  Verify: `make clean && make && make test` succeeds, and `otool -L build/ux1-play` shows libusb.

## 2. Signal core (portable)

- [x] 2.1 Implement `src/ux1_signal.{h,c}`:
  - a sine generator with a level in dBFS peak;
  - a channel mask (both, left, right);
  - raised-cosine fades: 20 ms in, and an out-fade that can be started at any frame;
  - encoding of float frames to 16-bit or packed 24-bit LE stereo, with clamping.

  Verify with unit tests in `tests/test_playback.c`:
  - a −20 dBFS tone never exceeds −20 dBFS, and its measured frequency is within 0.1%;
  - left-only output has every right sample equal to zero;
  - the first and last frames of a faded signal are 0, and the envelope reaches full level after 20 ms;
  - 16-bit and 24-bit encoding of known values gives the exact expected bytes, including clamping at ±full scale.
- [x] 2.2 Add the click train: a 1 ms raised-cosine pulse every 250 ms, recording the sent frame index of each onset.

  Verify: unit tests check the pulse spacing (11,025 frames at 44.1 kHz, 12,000 at 48 kHz), the peak level, silence between pulses, and the recorded onset indexes.

## 3. WAV reader (portable)

- [x] 3.1 Add a streaming PCM WAV reader to `src/ux1_wav.{h,c}`:
  - RIFF chunk walk that skips unknown chunks;
  - PCM and WAVE_FORMAT_EXTENSIBLE-PCM, 16/24-bit, 1 or 2 channels;
  - specific error messages for anything else;
  - mono duplicated to both channels;
  - attenuation in dB applied on conversion.

  Verify with unit tests:
  - files written by `ux1_wav` (16 and 24-bit) read back identically;
  - a file with an extra `LIST` chunk before `data` is read correctly;
  - mono, float, 8-bit, 3-channel and truncated files are rejected or handled as specified;
  - a mono file from `afconvert` reads as expected.

## 4. Click detection (portable)

- [x] 4.1 Implement `src/ux1_latency.{h,c}`:
  - DC block, noise floor from the audio before the first click, and the threshold max(floor × 8, peak × 0.25);
  - onset detection with a 100 ms hold-off;
  - pairing each onset with the latest click sent within 0–200 ms;
  - minimum, median and maximum delay, plus counts of detected and stray onsets;
  - the "no loopback signal" decision (fewer than half the clicks detected, or a tone less than 20 dB above the floor).

  Verify with unit tests on synthetic captures, each a delayed copy of the click train:
  - delays of 0, 37 and 500 frames, low-passed and with noise at −60 dBFS, give exactly that delay, with min = max;
  - a jittered copy gives the right minimum, median and maximum;
  - noise only gives "no loopback signal";
  - an extra spurious pulse is counted as a stray and does not change the delays.

## 5. Stream layer

- [x] 5.1 Extend `src/ux1_stream.{h,c}`:
  - an `out_fill` callback that writes real audio into every OUT packet, and whose 0 return ends the run after queued packets complete;
  - a `no_capture` flag, so playback-only runs have no IN stream;
  - the slip of each direction against wall-clock time (design D1);
  - `num_xfers` and `pkts_per_xfer` (0 means 8 and 8);
  - the stop condition counted on IN or OUT bus packets.

  Verify:
  - `make test` passes;
  - a 5 s `ux1-capture` run and a 5 s `ux1-capture --duplex` run on hardware produce reports identical in packet counts, byte rate and histogram to `docs/runs/7.1-*`;
  - `make test SAN=1` stays clean.

## 6. Tool `ux1-play`

- [ ] 6.1 Implement `tools/ux1-play.c`:
  - tone and WAV playback with the arguments and validation of design D7;
  - the playback report (text and JSON);
  - exit statuses 0, 1, 2 and 4;
  - Ctrl-C fade-out as in D8.

  Verify:
  - every invalid argument (alt 5, seconds 61, level −3 dBFS, frequency 10 Hz, mismatched or unsupported WAV) exits 1 without touching the device, checked with the UX1 unplugged;
  - with the device unplugged, exit 2;
  - with another session open, exit 4;
  - `--json` output parses.
- [x] 6.2 Add loopback mode:
  - capture runs alongside playback, with the instrument input selected and the cable reminder printed;
  - click and tone reference signals;
  - the latency and frequency/level report;
  - exit statuses 5 and 6;
  - an optional captured WAV.

  Verify on hardware, with nothing in the instrument input: exit 6 and a report saying no loopback signal was detected.

## 7. Hardware experiments

Each run is saved under `docs/runs/` with the prefix `p<N>-`. Headphones on the UX1 only. Timed runs start only after the user writes "listo".

- [x] 7.1 P4 hardware monitoring (no loopback cable). Guitar in the instrument input, headphones on. For each alt 1–4, play 10 s of `ux1-play --tone 440 --level -60`, which is practically silent, while the user plays. The user says whether they hear the guitar in the headphones.

  Record: monitoring present or absent per alt. If any alt monitors in hardware, loopback at that alt runs only at −40 dBFS for 1 s, or is skipped.
- [x] 7.2 P3 and listening check. First play a −30 dBFS 440 Hz tone, with the headphones held away from the ears, then on both channels, left only and right only. Then play a WAV file (a short tone file or music) at default attenuation.

  Record: the channel mapping, and that the sound is clean and in tune.
- [x] 7.3 P1 output format. Guitar cable from a UX1 output to the instrument input. Run a 5 s loopback tone (440 Hz, −20 dBFS) at alts 1–4.

  Record: the returned frequency per alt (within 1% of 440 Hz), its level, and which channel carries it.
- [x] 7.4 P5 and P2 latency and pacing. Run a 30 s loopback click train at alt 2 with the default queue, three times.

  Record: minimum, median and maximum delay per run, and the spread between runs. P2 holds if max − min ≤ 1 ms within each run and 0 packets fail.
- [x] 7.5 P6 queue depth. Run a 10 s loopback click train at alt 2 with these queues (transfers × packets): 8×8, 4×4, 2×8, 4×2, 8×1, 2×4, 2×3, 2×2, 2×1.

  Record: failed OUT/IN packets, slip and the delays for each queue. The smallest queue with 0 failures, no slip beyond scheduling jitter and a delay spread ≤ 1 ms goes into the findings.

## 8. Documentation

- [x] 8.1 Extend `docs/protocol.md` with a playback section:
  - P1–P6 results, each linked to its `docs/runs/p*` report;
  - output format per alt, pacing, channel mapping, hardware monitoring, the device's round-trip latency and the smallest clean queue;
  - what this means for the driver's latency budget.

  Verify: every claim points to an existing report.
- [x] 8.2 Update `README.md`:
  - status table (`add-playback-probe` done);
  - `ux1-play` usage, with a headphone-safety note and the loopback cable setup;
  - exit statuses.

  Verify: every documented command runs as written.
