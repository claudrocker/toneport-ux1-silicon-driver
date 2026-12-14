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

## Pitfalls observed

- **A plug that is not fully seated** (an L-shaped jack) produced 50 Hz mains hum with odd harmonics (150/250 Hz) at about −46 dBFS on R, and no string signal at all (`runs/unseated-plug-sweep-*.txt`). If the captured signal is only steady hum, check the cable first.

## Still open

- **Reported delay:** the user heard a small delay between playing and hearing. They have heard the same on other audio interfaces on Windows, where installing ASIO4ALL removed it. In other words, it is monitoring latency, not an artifact of the captured audio (L/R lag is 0, see H6). The probe keeps 64 ms of USB buffering, which is fine for recording. The Core Audio driver must instead use small buffers and have a measurable latency target.
- **Hardware monitoring, LED control and mic gain readout** were not explored.
- **Meaning of the firmware byte `0xc0`:** whether it encodes a version such as 1.92 is unknown.
