# Tasks

## 1. Build scaffolding

- [x] 1.1 Extend the `Makefile`:
  - add `build/ux1-capture`, linked with `pkg-config --cflags --libs libusb-1.0`;
  - add `build/test_capture`, portable core only, with no libusb;
  - make `make test` run both test binaries.

  Verify: `make clean && make && make test` succeeds with stub sources, `otool -L build/ux1-discover` shows no libusb, and `otool -L build/ux1-capture` shows libusb.

## 2. Format core (portable)

- [x] 2.1 Implement `src/ux1_format.{h,c}`:
  - the alt → format table (1: 48000/16, 2: 44100/16, 3: 48000/24, 4: 44100/24, all stereo, all marked assumed);
  - frame size and expected byte rate;
  - decoding of S16LE and packed 24-bit LE into int32.

  Verify: unit tests in `tests/test_capture.c` check the expected rates 192000/176400/288000/264600 B/s and decode known byte patterns, including negative full-scale and sign extension of 24-bit values, under `make test`.
- [x] 2.2 Implement the nominal OUT packet-size generator.

  Verify: unit tests show that 48 kHz yields 48 frames every packet, and that 44.1 kHz yields only 44 or 45 frames per packet, totaling 441 frames over every 10 packets and exactly 44100 over 1000 packets.

## 3. WAV writer (portable)

- [x] 3.1 Implement `src/ux1_wav.{h,c}`, a streaming writer with placeholder sizes patched on close, for 16 and 24-bit stereo.

  Verify:
  - a unit test writes a known 16-bit and a known 24-bit file and checks the header fields and the data size byte by byte;
  - `afinfo` reports the right rate, bit depth, channels and frame count for both files;
  - `python3 -I -c "import wave,sys; w=wave.open(sys.argv[1]); print(w.getparams())" <file>` agrees.

## 4. Signal analysis (portable)

- [x] 4.1 Implement `src/ux1_analysis.{h,c}` packet accounting:
  - leftover-byte carry so frames split across packets are rejoined;
  - empty and failed packet counts;
  - min/max packet size and a size histogram.

  Verify: unit tests feed synthetic packets, with frames split across packet boundaries and empty packets included, and check the reconstructed samples and the statistics exactly.
- [x] 4.2 Add per-channel peak/RMS in dBFS and the zero-crossing frequency estimator (high-pass DC removal, 10% hysteresis, interpolated crossings).

  Verify with unit tests:
  - a full-scale sine reads about −3.01 dBFS RMS and about 0 dBFS peak;
  - silence reads −inf or a floor value;
  - a 440 Hz sine with DC offset and low noise, at 44100 and 48000 Hz, estimates within 0.1%;
  - the same samples analyzed at the wrong rate deviate by the expected ratio (about 8.8%).

## 5. USB session (libusb)

- [ ] 5.1 Implement `src/ux1_session.{h,c}`:
  - single-unit open, with an error listing location IDs when more than one unit is present;
  - set configuration 1, claim interface 0, set the alternate setting;
  - map BUSY/ACCESS errors to the "busy" outcome;
  - never reset or detach.

  Verify: `grep` shows no `libusb_reset_device` or `libusb_detach_kernel_driver`. With the UX1 connected, a minimal session open/close (via `ux1-capture --seconds 1` once task 6.1 exists) succeeds, and `ux1-discover` reports a match afterwards.
- [ ] 5.2 Implement the vendor read-data and write-data protocol (request `0x67`; poll value `0x0012` with a 2 ms delay and 50 retries; fetch with `0x0013`) and the device-info reads (firmware `0x80c2`, serial `0x80d0`).

  Verify on hardware: the session reports a firmware version and serial number, and repeated runs give the same values.
- [ ] 5.3 Implement the init sequence (clock write to `0x80c6`, enable `0x0301`, source select with the four source codes, 1000 ms settle) and the guaranteed return to idle (cancel and drain transfers, alt 0, release, close) on normal exit, error and SIGINT.

  Verify on hardware: the session logs each init step as done. After a run interrupted with Ctrl-C, `ux1-discover` exits 0 and a new `ux1-capture` run succeeds without replugging.

## 6. Streaming and `ux1-capture`

- [ ] 6.1 Implement `src/ux1_stream.{h,c}` (8 IN transfers × 8 packets, a sink callback, stop flag, bus-time accounting) and `tools/ux1-capture.c`:
  - argument validation before any USB access (alt 1–4, seconds 1–60, input name, `-o` required);
  - WAV output;
  - the human-readable report;
  - exit statuses 0/1/2/4/5.

  Verify:
  - `ux1-capture --alt 0`, `--seconds 61` and a missing `-o` each exit 1 without opening the device;
  - with the guitar played on the instrument input, a default 5 s capture exits 0 and the report shows packet stats, the measured vs expected byte rate and per-channel levels;
  - the WAV plays back in QuickTime.
- [ ] 6.2 Add duplex mode (8 OUT transfers of nominal-size silence).

  Verify: a `--duplex` capture runs for 5 s with zero failed OUT transfers, and the report states "duplex: on".
- [ ] 6.3 Add `--raw` and `--json`.

  Verify:
  - the sum of the packet lengths in the raw dump (parsed with a short `python3 -I` one-liner) equals the report's total audio bytes;
  - `ux1-capture --json ... | python3 -I -m json.tool` parses and stdout contains nothing else.
- [ ] 6.4 Verify the "busy" and "not found" outcomes on hardware:
  - two `ux1-capture` runs started at the same time: the second exits 4 and the first completes normally;
  - with the UX1 unplugged, the tool exits 2.
- [x] 6.5 Add a unit test for the exit-status decision (success vs no audio data vs error) so the "no audio data" status (5) is covered even if the hardware never produces it. Verify under `make test`.

## 7. Hardware experiments (needs the UX1, a guitar and a 440 Hz tone on the instrument input)

- [ ] 7.1 H7 and H5: capture 5 s at alt 2 without duplex, then 5 s with duplex, with the guitar played.

  Verify: record which modes deliver non-empty packets, and save both reports under `docs/runs/`.
- [ ] 7.2 H1–H4: capture a steady 440 Hz tone on the instrument input at alts 1, 2, 3 and 4 (in whichever mode 7.1 showed works).

  Verify: for each alt, record the measured vs expected byte rate and the estimated frequency, and mark the hypothesis confirmed (within 1%) or refuted. Save the reports under `docs/runs/`.
- [ ] 7.3 H6 and input selection: from the 7.2 reports, record which channel(s) carry the instrument signal. Then capture the guitar with `--input line` and `--input mic`.

  Verify: the instrument source shows signal well above the noise floor and the line and microphone sources show only the noise floor. Record the levels.

## 8. Documentation

- [ ] 8.1 Write `docs/protocol.md`:
  - the init sequence and vendor protocol as verified;
  - the alt → format table with each hypothesis H1–H7 marked confirmed or refuted, with its evidence;
  - the channel mapping;
  - the firmware version and serial number observed.

  Verify: every claim in it points to a run in `docs/runs/` or a test.
- [ ] 8.2 Update `README.md`: build prerequisites (libusb via Homebrew), `ux1-capture` usage, exit statuses, and the status table.

  Verify: every README command runs as written.

## Workflow follow-up

- Commit on `feature/add-protocol-probe`, open a PR into `develop`, and archive with `/opsx:archive` after review.
- Feed the confirmed findings into the proposal for `add-playback-probe` / `add-coreaudio-driver`.
