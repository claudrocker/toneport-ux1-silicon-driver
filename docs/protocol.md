# TonePort UX1 — verified protocol findings

What we know about the TonePort UX1 USB protocol, verified on a physical unit. Each claim points to a run report in [`docs/runs/`](runs/) or to a test. The reference for the hypotheses was the Linux driver `sound/usb/line6` (GPL-2.0). It was read only for understanding; no code was copied.

**Test setup:** MacBook Air M1, macOS 15.6.1, unit connected through a Belkin USB-C hub, captured with `build/ux1-capture` (OpenSpec change `add-protocol-probe`), 2026-12-13.

## Device identity

| Field | Value | Evidence |
|---|---|---|
| VID / PID | `0x0e41` / `0x4141` | `fixtures/ux1-config-descriptor.md` |
| Firmware version (1 byte at `0x80c2`) | 192 (`0xc0`) | every report in `docs/runs/*.txt`, 11+ runs, identical |
| Serial number (u32 LE at `0x80d0`) | 1519786 | same |

## Session and initialization

These are the steps that worked, in order (hypothesis **H7: confirmed**). The log of any run shows them, for example `runs/7.1-alt2-capture-only.log`.

1. Set configuration 1, claim interface 0, select the alternate setting (1–4).
2. Read the firmware version and serial number with the read-data protocol.
3. Write the host's Unix time (u32 LE) to address `0x80c6` with the write-data protocol.
4. Send the enable command: vendor request `0x67`, value `0x0301`, index 0.
5. Send the input source command (vendor request `0x67`, value from the table below).
6. Wait 1 s, then start isochronous streaming.

Vendor request `0x67`, as used:
- **Commands:** host-to-device, vendor type, device recipient, no payload.
- **Write-data:** OUT with value `0x0022` and index = address, carrying the data. Then poll an IN request with value `0x0012` (1 byte) every 2 ms until the byte is not `0xff`; a final `0x00` means OK.
- **Read-data:** OUT with value `(len << 8) | 0x21`, index = address and no payload. Poll value `0x0012` until the returned length is not `0xff`, then fetch the data with an IN request with value `0x0013`.

**Status LED:** the LED on the unit is red while no host software has initialized it, and turns **green** after the sequence above. It is a status LED, not a signal meter (observed by the user).

**After a session:** interface 0 returns to alternate setting 0 and is released. Configuration 1 stays active, so macOS now lists an `IOUSBHostInterface@0` child. This is harmless: `ux1-discover` still reports a match, and a new session works without replugging. A session interrupted with Ctrl-C also goes back to idle and keeps the audio it already captured (verified in task 5.3).

**Exclusive access:** while one session holds the device, a second process fails at claim time with `LIBUSB_ERROR_ACCESS`, which the tool maps to exit status 4, and the first session is unaffected (task 6.4).

## Stream formats per alternate setting

All tests used a 440.00 Hz sine generated on the Mac and played from its headphone output into the instrument input, captured for 5 s each (task 7.2).

| Alt | Format | Measured byte rate | Packet sizes (per 1 ms) | Tone measured | Hypothesis |
|---|---|---|---|---|---|
| 1 | 48 kHz, 16-bit, stereo | 192,000 B/s (+0.00%) | 192 B × 5000 (48 frames) | 439.98 Hz | **H1 confirmed** ([report](runs/7.2-alt1-tone.txt)) |
| 2 | 44.1 kHz, 16-bit, stereo | 176,400 B/s (+0.00%) | 176 B × 4500, 180 B × 500 (44/45 frames, 9:1) | 440.00 Hz | **H2 confirmed** ([report](runs/7.2-alt2-tone.txt)) |
| 3 | 48 kHz, 24-bit packed (3 B LE), stereo | 288,000 B/s (+0.00%) | 288 B × 5000 (48 frames) | 439.97 Hz | **H3 confirmed** ([report](runs/7.2-alt3-tone.txt)) |
| 4 | 44.1 kHz, 24-bit packed (3 B LE), stereo | 264,600 B/s (+0.00%) | 264 B × 4500, 270 B × 500 (44/45 frames, 9:1) | 439.98 Hz | **H4 confirmed** ([report](runs/7.2-alt4-tone.txt)) |

Notes:
- **The 24-bit modes carry real data in the low byte.** Analyzing the raw dumps of alts 3 and 4, the low byte is non-zero in 99.6% of samples and takes all 256 values. The samples are not 16-bit values padded with zeros. Decoding them as packed 24-bit LE gives the same level and frequency as the 16-bit modes.
- At 44.1 kHz the device sends 44-frame packets with one 45-frame packet every 10 ms, which averages exactly 44.1 frames/ms. The very first second after streaming starts may deviate slightly: 899/101 instead of 900/100 in a 1 s run.
- There were no empty or failed packets in any run through the hub.
- The extra room in the IN wMaxPacketSize (188 vs 180, 300 vs 288, …) was never used: every packet was at the nominal size or smaller.

## Capture without playback

**H5: confirmed.** Capture works without an OUT stream. With the guitar played at alt 2, capture-only and duplex (silence on EP `0x01`) gave equivalent results (two different 5 s stretches of playing): 5000/5000 packets, R at −26.6 dBFS RMS in both, and 0 failed OUT packets in duplex mode (reports `runs/7.1-alt2-capture-only.txt` and `runs/7.1-alt2-duplex.txt`). Linux always runs both streams, but the device does not need it for capture.

## Input sources and channel mapping

With a guitar played on the instrument input (task 7.3, reports `runs/7.3-input-*.txt`):

| Source (command value) | Channel L | Channel R |
|---|---|---|
| instrument (`0x0b01`) | guitar, ~22–24 dB lower (−29 dBFS RMS) | **guitar** (−7 dBFS RMS, clipping at max guitar volume) |
| mic (`0x0a01`) | mic preamp noise (−80) | mic preamp noise (−79) |
| line (`0x0801`) | silence (−93) | silence (−93) |
| inst + mic (`0x0901`) | **guitar** (−30) | mic (−79) |

**H6: the instrument signal is on R at full level and on L about 24 dB lower.** The 440 Hz tone runs confirm the ~24 dB offset (R −30 / L −54 dBFS). L is an exact scaled copy of R: the cross-correlation of `runs/7.1-alt2-capture-only.wav` over ±50 ms peaks at lag 0 with +1.000, so there is no time offset and no polarity inversion. A mono fold-down can simply use R. In "inst + mic" mode, L carries the guitar and R the microphone.

Input selection is therefore confirmed by contrast: the guitar shows up only in the sources that include the instrument input.

## Playback

Verified with `build/ux1-play` (OpenSpec change `add-playback-probe`), 2026-12-22, same Mac and hub. "Loopback" means a guitar cable from the rear "Analog Outs 2" jack to the instrument input. What the user heard is in [`runs/listening-notes.md`](runs/listening-notes.md).

### Output format per alternate setting

**P1: confirmed.** Each alternate setting's OUT stream uses the same format as its IN stream. A 440 Hz tone sent at −32 dBFS came back at 440 Hz:

| Alt | OUT format | Tone returned | Report |
|---|---|---|---|
| 1 | 48 kHz, 16-bit, stereo | 440.01 Hz | [report](runs/p1-alt1-tone.txt) |
| 2 | 44.1 kHz, 16-bit, stereo | 440.00 Hz | [report](runs/p1-alt2-tone.txt) |
| 3 | 48 kHz, 24-bit packed, stereo | 439.99 Hz | [report](runs/p1-alt3-tone.txt) |
| 4 | 44.1 kHz, 24-bit packed, stereo | 440.01 Hz | [report](runs/p1-alt4-tone.txt) |

- **Loop gain:** the signal came back up to about 24 dB hotter than it was sent, on R; about 7-8 dB with the volume knob at about half (−40 dBFS sent, −15.6 dBFS peak returned, [report](runs/p1-which-output-right.txt)). A loopback at the default −20 dBFS would clip the input; use about −32 dBFS.
- The returned level wanders slowly by a few tenths of a dB, equally on L and R and at 16 and 24 bit, so it is not a format problem.

### Channels and monitoring

- **P3: confirmed.** OUT channel 0 is the left ear and channel 1 the right ([left](runs/p3-alt2-left.txt), [right](runs/p3-alt2-right.txt)). The rear jack labelled "Analog Outs 2" carries the right channel: only a right-channel tone came back from it ([left](runs/p1-which-output-left.txt), [right](runs/p1-which-output-right.txt)).
- **P4: no hardware monitoring was heard** at any alternate setting while a guitar was played (`runs/p4-alt1-monitoring.txt` to `runs/p4-alt4-monitoring.txt`). This includes the 24-bit settings, where a comment in the Linux driver suggested it might exist. To hear yourself, the audio has to go through the host.

### Pacing

**P2: confirmed.** Fixed host pacing (44/45 frames per packet at 44.1 kHz) is enough. In three 30 s runs the click delay moved by at most 1 frame from first to last, with 0 failed packets ([1](runs/p5-alt2-clicks-run1.txt), [2](runs/p5-alt2-clicks-run2.txt), [3](runs/p5-alt2-clicks-run3.txt)). The device follows the USB frame clock and needs no host feedback.

### Round-trip latency

**P5: fixed within a run; the absolute value is known only to about 1–2 ms.**
- The usual measured delay (OUT packet → DAC → cable → ADC → IN packet) is 153–154 frames, **about 3.5 ms**: 13 of 14 restarts ([data](runs/p5-alt2-restarts.jsonl)), the other one being 4.5 ms.
- Across all runs the starting value ranged from about 1.5 to 5.5 ms, always in steps of a whole USB frame (44 samples). Steps like these come from the OUT and IN streams not starting on the same bus frame, which libusb does not report, and not from the device.
- Settling the exact figure needs USB frame numbers from IOKit.

### Queue depth

**P6: refuted for libusb.** Packets were never reported as failed, yet short queues silently skipped bus time. That shows up as slip against the wall clock and as jumps in the click delay:

| Queue (transfers × packets) | Result |
|---|---|
| 64 ms (8×8) | clean, 3 × 30 s ([report](runs/p5-alt2-clicks-run2.txt)) |
| 32 ms (8×4) | clean, 12 s ([report](runs/p6-queue-8x4-12s.txt)) |
| **24 ms (6×4)** | **clean, 12 s; the smallest clean queue** ([report](runs/p6-queue-6x4-12s.txt)) |
| 16 ms (4×4, 8×2, 2×8) | jumps of 1–2 ms in 2 of 4 runs ([4×4, 5 s](runs/p6-queue-4x4.txt), [4×4, 12 s](runs/p6-queue-4x4-12s.txt), [8×2](runs/p6-queue-8x2-12s.txt), [2×8](runs/p6-queue-2x8.txt)) |
| 8 ms (4×2, 8×1, 2×4) | jumps in 3 of 4 runs ([4×2, 5 s](runs/p6-queue-4x2.txt), [4×2, 12 s](runs/p6-queue-4x2-12s.txt), [8×1](runs/p6-queue-8x1.txt), [2×4](runs/p6-queue-2x4.txt)) |
| 6 ms and less | unusable: up to half of the bus time is lost ([2×3](runs/p6-queue-2x3.txt), [2×2](runs/p6-queue-2x2.txt), [2×1](runs/p6-queue-2x1.txt)) |

The cause of the hard limit is libusb, not the device or the hub: on macOS it schedules every isochronous submission at least 4 bus frames ahead (`submit_iso_transfer` in libusb 1.0.30). The occasional jumps at 8–16 ms are probably scheduling delays in the probe, an ordinary process without real-time priority; that has not been verified.

### What this means for the driver

- The device's own share is small, about 3.5 ms. **Host buffering dominates**: a 24 ms queue alone is already too much for playing live.
- libusb is therefore not a good base for the low-latency path. Scheduling isochronous transfers directly through IOKit, from a real-time thread, should allow much shorter queues, but how short is not yet known. `add-coreaudio-driver` should measure it first.
- A driver must check bus frame continuity itself. Failed-packet counts do not reveal underruns.

## Low-latency USB access through IOKit

Verified with a throwaway spike (OpenSpec change `add-iokit-latency-probe`), 2026-12-22, same Mac (macOS 15.6.1) and hub, alternate setting 2, loopback cable. It used the `LowLatency*IsochPipeAsync` calls of `IOUSBLib`, whose buffers are shared with the kernel.

- **H1: confirmed.** Output audio can be written into a transfer that was submitted long before. Everything written before the start of its bus frame was sent, down to 0.03 ms before it; everything written after the start was lost ([data](runs/h1-write-lead.txt)). USB reports those lost frames as successful, so the host has to check its own deadlines.
- **H2: confirmed for the data, refuted for the frame list.** Each IN packet arrives about 0.4 ms after its frame starts. However, `updateFrequency` = 1 is not honored: the byte counts of all packets appear only when the whole transfer ends, up to 7 ms later with 8-frame transfers. IN transfers of one frame avoid this ([data](runs/h2-in-visibility.txt)).
- **Bus clock:** `GetBusFrameNumberWithTime` returns the current time with a truncated frame number, so a pair is off by up to 1 ms (the header promises 200 µs). Polling for the moment when the frame number changes is accurate to about 3 µs.

- **Late byte counts:** now and then the kernel publishes a packet's byte count up to about 5 ms late, although the data arrived on time. The engine therefore fills each IN buffer with a known pattern, detects arrival from the data itself, and checks the length against the count when the transfer completes.
- **H3: confirmed at 44.1 kHz, with rare exceptions at 48 kHz.** Ten restarts gave a round trip of 153-154 samples (3.469-3.492 ms) once the host delay is subtracted ([data](runs/4.3-restarts.jsonl)). It was 3.375 ms at 48 kHz and 3.492 ms at alternate setting 4. This is the delay of the UX1 and the USB bus. At alternate setting 1, however, two of 15 later runs gave 194 and 168 samples instead of 161-162, constant within the run and otherwise clean ([194](runs/6.3-deep-queue-alts.txt)). The 168 came from the engine as it was before the queues were deepened, so that change is not the cause. Switching between 44.1 and 48 kHz did not reproduce it in 12 runs ([data](runs/6.3-format-switching.jsonl)). The cause is unknown; a driver should not assume that the delay is exactly the same after every start.
- **H4: confirmed.** The lowest setting tried, period 1 ms + safety 1 ms = **2 ms of host delay**, was clean in 3 x 30 s idle, 3 x 30 s with every core busy ([idle](runs/4.5-confirm-1+1-idle.txt), [load](runs/4.5-confirm-1+1-load.txt)) and one [5-minute run](runs/4.5-confirm-1+1-5min.txt): 300,000 frames each way with no loss. Margins in that run: input arrived at least 0.537 ms before the end of its frame, output was written at least 0.477 ms before its frame, and the worst wake-up was 0.400 ms late. The smallest clean queue through libusb was 24 ms.
- **H5: not decided.** In a [blind test](runs/listening-notes.md) the player rated totals of 5.5 and 9.5 ms as immediate (5 of 5), but also 27.5 ms; 15.5 and 21.5 ms got a 4. Every setting was comfortable, and the ratings do not follow the delay.
- **Queue depth:** with 96 ms of IN transfers queued, a monitoring run missed 14 input frames, most likely because the thread that refills the queues was held up. Both queues are now 256 ms deep and survive stalls of 230 ms ([data](runs/5.3-input-queue-stall.txt)). Depth adds no latency. A 400 ms stall loses frames, is reported, and streaming recovers with the round trip within 2 samples of before ([data](runs/6.3-deep-queue-stall-usb-400.txt)).

- **Volume knob:** it also sets the level of the rear analog outputs, not only of "Phones". With the cable untouched, a signal sent at -32 dBFS came back at about -25 dBFS with the knob at half, and nothing was detected with it at zero ([zero](runs/5.2-knob-at-zero.txt)); turning it up brought the signal back ([run](runs/5.2-runaway-stop.txt)). Earlier runs with the knob in an unrecorded position came back at about -8 dBFS. No way to read the knob from the host is known.
- **Cable check and knob:** the check before monitoring finds the cable with the knob at half ([run](runs/5.2-knob-at-half.txt)) but not at zero. When the knob was then turned up at 0 dB gain, a real feedback loop built up; the output stayed within its -6 dBFS limit and the runaway stop ended monitoring ([run](runs/5.2-runaway-stop.txt)).

- **Rear output distortion** ([data](runs/rear-output-distortion.txt), right output only, 440 Hz): with the knob at half, harmonics stay at or below 0.03 % at every level up to -0.1 dBFS, so the converter handles full scale. With the knob at maximum the level is 17 dB higher and still clean (0.01 %) up to -6 dBFS, and 0.18 % at -3 dBFS. Above that the measurement itself clips, so the last 3 dB at maximum are not known. The absolute level in volts was not measured.
- **Dirty contacts:** before the knob had been turned end to end and the plugs reseated several times, the same test gave 2-8 % harmonics at low levels and a gain that drifted by up to about 1.7 dB within a run. Check that the gain is stable before trusting a loopback measurement.
- **Line input: no signal seen yet.** With the cable in "Line In 2" and the source `0x0801` selected, nothing arrived. These runs came before the contacts were cleaned, so either the contact or the way the source is selected may be the cause.

### Target for the Core Audio driver

This is an **estimate** until the driver exists. The measured margins suggest safety offsets of about 1 ms (44 frames at 44.1 kHz) for input and for output, plus the 3.47 ms of the UX1 and the bus as reported latency. A client adds its own I/O buffer once in each direction:

| Client buffer (44.1 kHz) | Buffers | Safety offsets | UX1 and bus | Estimated round trip |
|---|---|---|---|---|
| 32 frames | 1.5 ms | 2 ms | 3.5 ms | 6.9 ms |
| 64 frames | 2.9 ms | 2 ms | 3.5 ms | 8.4 ms |
| 128 frames | 5.8 ms | 2 ms | 3.5 ms | 11.3 ms |
| 256 frames | 11.6 ms | 2 ms | 3.5 ms | 17.1 ms |

The driver will run inside Core Audio's own processes, so its safety offsets have to be measured again there.

## Pitfalls observed

- **A plug that is not fully seated** (an L-shaped jack) produced 50 Hz mains hum with odd harmonics (150/250 Hz) at about −46 dBFS on R, and no string signal at all (`runs/unseated-plug-sweep-*.txt`). If the captured signal is only steady hum, check the cable first.

## Still open

- **Reported delay:** with the 64 ms of USB buffering of the first probes, the user heard a small delay between playing and hearing. The low-latency path brings the total down to 5.5 ms in our own tool. What an application gets is still to be measured with the Core Audio driver.
- **LED control and mic gain readout** were not explored.
- **Meaning of the firmware byte `0xc0`:** whether it encodes a version such as 1.92 is unknown.
