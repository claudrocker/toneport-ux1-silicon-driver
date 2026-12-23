# TonePort UX1 on Apple Silicon

Goal: make the Line 6 TonePort UX1 (USB `0e41:4141`) usable as an audio interface on Apple Silicon Macs. Line 6 never shipped an Apple Silicon driver for it, and it is not USB-audio class-compliant. Everything runs in user space: no kernel extensions, no DriverKit.

Development is spec-driven with [OpenSpec](https://github.com/Fission-AI/OpenSpec): current behavior specs live in `openspec/specs/`, and changes in progress in `openspec/changes/`.

## Status

The UX1 already records, plays and monitors through the command-line tools below. It does **not** appear as an audio device in macOS yet: that takes the Core Audio driver.

| # | Stage | Change | State | Version |
|---|-------|--------|-------|---------|
| 1 | Detect the device and validate its USB layout | `add-device-discovery` | Done | 0.0.1 |
| 2 | Initialize the device and capture audio | `add-protocol-probe` | Done | 0.0.2 |
| 3 | Play audio and measure the round trip | `add-playback-probe` | Done | 0.0.3 |
| 4 | Low-latency streaming and live monitoring | `add-iokit-latency-probe` | Done | 0.0.4 |
| 5 | Version number for the tools and the driver | `add-versioning` | Done | 0.0.5 |
| 6 | Core Audio driver (AudioServerPlugIn): use the UX1 in GarageBand, Logic and other apps | `add-coreaudio-driver` | Planned | 0.1.0 once it works in an audio app |
| 7 | Measure and tune the driver's latency in a real audio app | not named yet | Planned | - |
| 8 | Choose the input (instrument, mic, line) from macOS, and get the line input working | not named yet | Planned | - |
| 9 | Installer and uninstaller | not named yet | Planned | - |

Stages 7 to 9 have no proposal yet, so their scope and order may change.

### Versions

The version follows [Semantic Versioning](https://semver.org) and is in the [`VERSION`](VERSION) file. Every tool prints it with `--version`, and each version has a git tag such as `v0.0.4`.

- **`0.0.x` (beta, now):** the last number goes up by one for each finished change that alters what the software does. Single commits and documentation do not count.
- **`0.1.0`:** the first version that records and plays in an audio app through the Core Audio driver.
- **`1.0.0`:** ready for daily use. Never before the driver has a first working version.

The full rules are in the [versioning spec](openspec/specs/versioning/spec.md).

## Build

Requires the Xcode Command Line Tools (`xcode-select --install`) and libusb for `ux1-capture` and `ux1-play` (`brew install libusb pkg-config`). `ux1-discover` and `ux1-lowlat` use only system frameworks.

```sh
make            # builds the four tools in build/
make test       # runs the unit tests (no hardware needed)
make test SAN=1 # same, with AddressSanitizer + UBSan
make clean
```

## `ux1-discover`

Finds connected TonePort UX1 units and checks that their USB descriptors match the expected profile. It is **read-only**: it never opens the device or sends it a request, and it reads only what macOS cached when the device was plugged in. It works through USB hubs, even while another app holds the device.

```sh
./build/ux1-discover                       # human-readable report
./build/ux1-discover --json                # one JSON document on stdout
./build/ux1-discover --save capture.bin    # also save the raw configuration descriptor
./build/ux1-discover --from-file fixtures/ux1-config-descriptor.bin   # validate offline
```

Exit status:

| Status | Meaning |
|--------|---------|
| 0 | every unit found matches the profile |
| 1 | error (USB access, malformed descriptor, bad usage) |
| 2 | no TonePort UX1 found |
| 3 | at least one unit differs from the profile (each differing field is listed) |

With several units, error outranks mismatch, and mismatch outranks match.

The expected profile comes from a real unit. The capture and its provenance are in `fixtures/ux1-config-descriptor.md`.

## `ux1-capture`

Takes **exclusive control** of the UX1, initializes it, records audio to a WAV file and reports the data used to verify the stream format: packet statistics, measured vs. expected byte rate, per-channel peak/RMS levels and the dominant frequency. Unlike `ux1-discover`, it **changes device state**. It always returns the device to idle (alternate setting 0, interface released), even on error or Ctrl-C.

```sh
./build/ux1-capture -o take.wav                         # 5 s, alt 2 (44.1 kHz/16-bit), instrument input
./build/ux1-capture -o take.wav --alt 3 --seconds 10    # 48 kHz/24-bit
./build/ux1-capture -o take.wav --input mic             # instrument | mic | line | inst+mic
./build/ux1-capture -o take.wav --duplex                # also stream silence to the outputs
./build/ux1-capture -o take.wav --raw take.raw --json   # raw packet dump + JSON report
```

| Alt | Format (verified) |
|-----|-------------------|
| 1 | 48 kHz, 16-bit, stereo |
| 2 | 44.1 kHz, 16-bit, stereo (default) |
| 3 | 48 kHz, 24-bit, stereo |
| 4 | 44.1 kHz, 24-bit, stereo |

The instrument input arrives on the **right** channel at full level, and about 24 dB lower on the left. See [`docs/protocol.md`](docs/protocol.md) for every verified finding and its evidence.

Exit status: `0` ok · `1` error · `2` no TonePort UX1 found · `4` busy (another app holds the device: close it) · `5` streaming ran but no audio data arrived.

## `ux1-play`

Plays a tone or a PCM WAV file (16/24-bit, mono or stereo, 44.1 or 48 kHz) through the UX1, or runs a loopback test. Like `ux1-capture`, it takes exclusive control and always returns the device to idle.

> **Mind your ears:** loudness depends on the samples sent and on the UX1's volume knob; the tool cannot read the knob. Tones default to −20 dBFS and WAV files are attenuated by 12 dB. Start with the headphones off your ears.

```sh
./build/ux1-play --tone 440 --level -30                   # 5 s, alt 2, both ears
./build/ux1-play --tone 440 --level -30 --channel left    # both | left | right
./build/ux1-play --wav song.wav --seconds 60              # alt chosen from the file's rate and depth
./build/ux1-play --wav song.wav --atten 20                # quieter (0-60 dB)
```

**Loopback test:** take the headphones off and run a 1/4" cable from a rear analog output to the instrument input. The signal can come back about 24 dB hotter (it depends on the volume knob), so use a low level.

```sh
./build/ux1-play --loopback --level -32                   # click train: round-trip latency
./build/ux1-play --loopback --tone 440 --level -32        # returned frequency and level
./build/ux1-play --loopback --level -32 --xfers 6 --pkts 4 -o back.wav --json   # 24 ms queue
```

With short queues, look at the frame rate, the slip and the delay spread: on macOS an underrun is not reported as a failed packet.

Exit status: `0` ok · `1` error · `2` no TonePort UX1 found · `4` busy · `5` no audio data arrived · `6` no loopback signal detected.

## `ux1-lowlat`

Streams through macOS's own low-latency USB calls instead of libusb. It either measures the latency with a loopback cable, or plays the instrument input live on the outputs. It takes exclusive control, never forces another app off the device, and always returns it to idle.

**Measuring:** take the headphones off and run a cable from a rear analog output to the instrument input.

```sh
./build/ux1-lowlat                                                 # one 5 s run: 4 ms period + 8 ms safety
./build/ux1-lowlat --period 1 --safety 1 --seconds 30 --load       # 2 ms of host delay, with every core busy
./build/ux1-lowlat --sweep                                         # find the lowest clean setting
./build/ux1-lowlat --json                                          # one JSON document on stdout
```

**Live monitoring:** remove the loopback cable and connect the instrument and the headphones.

```sh
./build/ux1-lowlat --monitor --gain -20 --seconds 30 --round-trip 3.47
```

> **Mind your ears:** start with the headphones off your ears and a low gain (the default is -20 dB). Monitoring first plays two faint bursts and refuses to start if it finds a cable from an output to the input. **It cannot find that cable while the UX1's volume knob is near zero, so unplug it yourself.** It also limits the output to -6 dBFS and stops if the signal runs away.

On an M1 MacBook Air the lowest setting, 2 ms, ran clean for 5 minutes. With the 3.5 ms of the UX1 itself, that is about 5.5 ms from instrument to headphones. This is the latency of this tool; an app using the future Core Audio driver will add its own buffers.

Exit status: `0` ok (also when a run is not clean: read the verdict) · `1` error · `2` no TonePort UX1 found · `4` busy · `6` no loopback signal detected.

## Layout

```
src/        portable core (descriptors, formats, WAV, analysis); IOKit and libusb access
tools/      command-line tools
tests/      unit tests
fixtures/   recorded captures from real hardware
docs/       verified protocol findings and the run reports behind them
openspec/   specs and change proposals
```

## References

The Linux kernel driver `sound/usb/line6` (GPL-2.0) is used only as a protocol reference. No code is copied from it.

Line 6, TonePort and POD Farm are trademarks of their respective owners. This project is not affiliated with or endorsed by Line 6 or Yamaha Guitar Group.

## License

[MIT](LICENSE)
