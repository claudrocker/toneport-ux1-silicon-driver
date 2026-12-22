# Tasks

Hardware tasks are grouped by cabling. Nothing audible and no timed capture runs without the user's explicit "listo", and `build/ux1-discover` is checked first.

## 1. Portable groundwork (no hardware)

- [x] 1.1 Move the vendor protocol into `src/ux1_protocol.{h,c}` over a transport interface (D7) and have `ux1_session.c` use it. Test it in `tests/test_lowlat.c` against a simulated device: normal init order, write never acknowledged, non-zero write status, wrong read length. `make test` passes.
- [x] 1.2 Add `src/ux1_frames.{h,c}`: frame-indexed pacing, per-frame accounting and clock fit (D2, D3). Tests: exact sample totals over 10 minutes, missed frames do not shift later audio, late counts, clock drift and 200 µs jitter.
- [x] 1.3 Add `src/ux1_dropout.{h,c}` (D6). Tests: 1 ms missing, 1 ms repeated, a gap of one transfer, level wander below 1 dB, noise at the levels seen in `docs/runs/`.
- [x] 1.4 Add `src/ux1_monitor.{h,c}` (D10). Tests: ceiling never exceeded at full-scale input and 0 dB, fades, runaway detection, cable check with and without a guitar-like signal.
- [x] 1.5 `make test` and `make test SAN=1` pass for all suites.

## 2. IOKit session (UX1 connected, nothing audible)

- [x] 2.1 Regression after 1.1: `ux1-capture` and a silent `ux1-play` run report the same formats, packet sizes and device information as before.
- [x] 2.2 Add `src/ux1_iokit.{h,c}` (D8) and a minimal `tools/ux1-lowlat.c` with a `make` target that links no libusb. It initializes the device, prints firmware and serial, and returns to idle.
- [x] 2.3 Verify the session rules: busy in both directions against `ux1-capture`, Ctrl-C, not found with the UX1 unplugged, and `ux1-discover` reporting the unit as matching afterwards.

## 3. API spike and gate (loopback cable, headphones off)

- [x] 3.1 Test H1 and H2 with a throwaway program in the scratchpad (D1). Record the latest write that still gets out, and the distribution of IN availability delays.
- [x] 3.2 Write the results into `docs/protocol.md` and choose the path from the D1 gate. If neither path works, stop and revise the change with the user.

## 4. Engine and measurements (loopback cable, headphones off)

- [x] 4.1 Add `src/ux1_lowlat.{h,c}` and the loopback run in `ux1-lowlat`: clicks, tone, clicks; accounting, margins, verdict, text and JSON reports, argument checks, and `--load`. A run at 4+8 ms is clean.
- [x] 4.2 Prove that the checks catch real faults: stall the processing thread and the USB thread on purpose (test-only option) and confirm the late, missed, silence and dropout results. Check the "no loopback signal" status with the cable out.
- [x] 4.3 Measure the round trip at alternate setting 2 in 10 restarts (H3), and once at each of alternate settings 1, 3 and 4.
- [x] 4.4 Add `--sweep` (D9) and run it at alternate setting 2.
- [x] 4.5 Confirm the lowest clean setting with 3 × 30 s idle and 3 × 30 s with `--load` (H4), stepping up if it fails. Finish with one 5-minute run at the confirmed setting. Save the reports in `docs/runs/`.

## 5. Live monitoring (guitar and headphones)

- [x] 5.1 Add `--monitor` with the cable check, gain, limiter, runaway stop and total latency in the report.
- [x] 5.2 Before the user puts the headphones on, check that monitoring refuses to start with the loopback cable on each output that can be reached.
- [ ] 5.3 With guitar and headphones, set a comfortable gain starting from −20 dB.
- [x] 5.4 Listening test (H5): the user plays at 4 to 6 settings in a hidden order, from the confirmed minimum to about 24 ms of host delay, and rates each one before the values are revealed. Record the answers in `docs/runs/listening-notes.md`.

## 6. Documentation

- [x] 6.1 Update `docs/protocol.md`: results for H1 to H5, the corrected round trip, the confirmed setting with its input and output margins, and the driver target (D11).
- [ ] 6.2 Update `README.md`: `ux1-lowlat` usage, safety notes and status table. Run every documented command.
- [ ] 6.3 `make test`, `make test SAN=1` and `openspec validate add-iokit-latency-probe --strict` pass.
