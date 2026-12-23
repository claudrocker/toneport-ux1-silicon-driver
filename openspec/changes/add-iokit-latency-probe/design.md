# Design

## Context

See `proposal.md` for the motivation. What earlier changes established (`docs/protocol.md`):

- Full-speed device, one isochronous packet per 1 ms bus frame each way. Interface 0, alternate settings 1–4, EP 0x01 OUT and 0x82 IN. Fixed 44/45 pacing is enough.
- The device's own round trip is about 3.5 ms. It is uncertain by 1–2 ms because libusb does not report on which bus frame each stream starts.
- Through libusb the smallest clean queue was 24 ms, and some 5 s runs looked clean at settings that failed at 12 s.
- Loopback returns about 24 dB hotter than it is sent. The rear jack used carries the right channel.

What the macOS SDK headers offer (read, not yet tried):

- `IOUSBLib.h`: `LowLatencyReadIsochPipeAsync` and `LowLatencyWriteIsochPipeAsync` take an explicit start frame and use buffers shared with the kernel. With `updateFrequency` = 1 the frame list is documented to update every ms, without waiting for the completion callback. `GetBusFrameNumberWithTime` pairs a bus frame with host time, documented with up to 200 µs of jitter (the spike found otherwise, see D3).
- `AudioServerPlugIn.h`: a plug-in runs in a sandboxed host process, but may open standard IOKit user clients. What is measured here is therefore expected to be usable from the driver.

`src/ux1_session.c` mixes the vendor protocol with libusb calls, so the protocol cannot yet be reused over IOKit.

## Goals / Non-Goals

**Goals:** the lowest dependable host delay, with evidence; separate input and output margins that the driver can use; the player's judgment of which latency feels immediate; an engine whose core can later move into the driver.

**Non-Goals:** the Core Audio plug-in; sample-rate conversion; replacing libusb in the existing tools; supporting other devices.

## Hypotheses

| # | Hypothesis | Verified by |
|---|---|---|
| H1 | OUT data written into a shared buffer after the transfer was submitted is what the device receives | Spike: submit silence, write clicks 10 to 1 ms before their frame, see which return |
| H2 | IN data and frame-list entries become visible about every ms, before the transfer completes | Spike: log when each entry becomes visible, relative to its bus frame |
| H3 | With both streams on known frames, the measured round trip is the same in every run | 10 restarts |
| H4 | A host delay of 10 ms or less is clean, idle and under CPU load | Sweep, then long confirmation runs |
| H5 | The player perceives a total latency of about 10 ms as immediate | Listening test |

## Decisions

### D1. Deep queue, late writes
Transfers for both directions are submitted well ahead, on explicit frames: OUT in transfers of 8 frames and IN in transfers of **1 frame**, both 256 ms deep. OUT buffers start as silence. The processing thread writes each OUT packet only `safety` ms before its frame, and reads each IN packet from the shared buffer without waiting for a callback. Queue depth then protects against slow resubmission without adding latency. Completed IN buffers are kept for another 32 ms before reuse, so that the processing thread never reads a recycled one.

The queues were first 128 ms (OUT) and 96 ms (IN) deep. One 40 s monitoring run then missed 14 IN frames and no OUT frame. Stalling the USB thread for 110 ms on purpose gives the same pattern (23 IN missed, no OUT missed), so a hold-up of that length is the likely cause. At 256 ms, stalls of 110 and 230 ms are clean in both directions. The report now gives the longest time between refills.

The kernel sometimes publishes a packet's byte count several ms late although the data arrived on time. Arrival is therefore detected from the data: each IN buffer starts as a known pattern, and the inferred length is checked against the count at completion.

**Gate result (2026-12-22, details in `docs/protocol.md`):**
- H1 holds. Audio written up to the start of its frame is sent; audio written after it is lost, although USB still reports success.
- H2 holds in part. IN data arrives about 0.4 ms after its frame starts, but `updateFrequency` = 1 is not honored: frame-list counts appear only when the whole transfer ends. One-frame IN transfers solve this and keep the deep queue, so the planned fallback (short transfers in both directions, data taken from completions) was not needed.

Alternative: patch libusb to drop its 4-frame lead. Rejected: it would still wait for completions, and the driver would carry a fork.

### D2. Frame-indexed audio
Everything derives from the absolute frame index `n` since the common start frame:
- OUT packet `n` at 44.1 kHz holds samples `floor(n·44100/1000)` to `floor((n+1)·44100/1000)`. No running accumulator, so a missed frame cannot shift later audio.
- IN packets are placed at the position of their frame. The device chooses its own 44/45 pattern, so positions are counted from the actual sizes, and re-anchored to the frame index after a lost packet. That can be off by 1 sample, which is why the clean verdict allows 1 sample.
- The last frame is fixed at the start, so packets cancelled at shutdown are not counted.

### D3. Bus clock
A continuous linear fit of bus frame against `mach_absolute_time`, rejecting outliers. The bus and host clocks drift apart, so 1 bus ms is never assumed to be 1 host ms.

The pairs come from **frame number edges**: shortly before a predicted edge, poll the frame number until it changes. That scatters by about 3 µs. The spike showed that `GetBusFrameNumberWithTime` cannot be used directly: it returns the current time with a truncated frame number, so its pairs are off by anything from 0 to 1 ms, not the documented 200 µs. The fit's scatter is reported along with the margins.

### D4. Threads
- **Processing thread:** real-time (`THREAD_TIME_CONSTRAINT_POLICY`), wakes once per period with `mach_wait_until`. It only copies, converts and mixes: no allocation, locks, logging or IOKit calls.
- **USB thread:** a run loop that handles completions, clears OUT buffers to silence and resubmits. If it falls behind, it skips to the next frame that can still be scheduled and records the gap as missed.
- They share a single-producer, single-consumer ring of per-frame records using C11 atomics. If the real-time policy is refused, the run continues and the report says so.

### D5. Host delay
Host delay = period + safety. An IN sample waits up to one period to be processed and is then written `safety` ms ahead of its OUT frame. IN availability delay is part of the time the safety margin has to cover, which is why the report gives both margins separately.

### D6. Dropout detector
A pure sine obeys `x[n] = 2·cos(ω)·x[n−1] − x[n−2]`. The detector tracks the residual of a short least-squares sine fit against its recent noise level, and merges hits closer than 20 ms into one dropout. Slow level changes do not raise it. The tone is 440 Hz: 1 ms, 8 ms and 64 ms are not whole numbers of its cycles, so a slip of a packet, a transfer or the whole queue stays visible. At 1 kHz a 1 ms slip would be invisible.

### D7. Vendor protocol module
`ux1_protocol.{h,c}` holds command, read-data, write-data, init and input selection over a small transport interface (control transfer in and out, delay). `ux1_session.c` provides the libusb transport and the new IOKit session provides the other. A simulated device in the tests covers a write that is never acknowledged and a wrong read length, which could not be provoked on hardware.

### D8. IOKit session
- `USBDeviceOpen` and `USBInterfaceOpen` only, never the `Seize` variants. `kIOReturnExclusiveAccess` maps to exit status 4.
- `SetConfiguration` only if the current configuration is not 1.
- Pipe references are looked up again after every alternate setting change.
- Closing always aborts both pipes, waits for the outstanding completions, selects alternate setting 0 and closes. Shared buffers are freed only after the last completion.

### D9. Sweep and confirmation
The sweep only screens settings, with about 5 s each. A result counts only after the candidate also passes 3 runs of 30 s idle and 3 under CPU load; if it fails, the next larger setting is tried. Default list (period+safety, ms): 4+8, 4+4, 2+6, 2+4, 2+3, 2+2, 1+3, 1+2, 1+1. Between settings the streams stop and restart, and the session stays open.

### D10. Monitoring path
IN right channel (the one at full level) → fixed gain → peak limiter with instant attack at −6 dBFS → both OUT channels.
- **Cable check:** a 200 ms pseudo-random burst at −50 dBFS on each output channel in turn, detected by cross-correlation against the known sequence, so a ringing guitar does not trigger it. It is audible as a faint hiss. The volume knob also attenuates the rear outputs and cannot be read, so with the knob near zero a cable goes unnoticed; the runaway stop covers that case, as verified on hardware.
- **Runaway:** limiter at its ceiling for more than 500 ms in total within 1 s → fade out over 50 ms and stop.
- **Late or lost input** plays as silence.

### D11. What the driver target means
The results are not the driver's latency as they stand. A Core Audio client adds its own I/O buffer on each side, on top of the device's input and output safety offsets and reported latency. The documentation task translates the measured margins into those properties and states the expected total for common buffer sizes, marked as an estimate until the driver exists.

### D12. File layout
```
src/ux1_protocol.{h,c}       vendor protocol over a transport (portable)
src/ux1_frames.{h,c}         frame-indexed pacing, accounting, clock fit (portable)
src/ux1_dropout.{h,c}        dropout detector (portable)
src/ux1_monitor.{h,c}        gain, limiter, runaway, cable-check correlation (portable)
src/ux1_iokit.{h,c}          IOKit session and transport
src/ux1_lowlat.{h,c}         streaming engine
tools/ux1-lowlat.c           run, --sweep, --monitor, --load, --json
tests/test_lowlat.c          portable parts, simulated device
```
The clicks, tone and delay measurement come from `ux1_signal` and `ux1_latency`.

## Risks / Trade-offs

- **H1 or H2 fails on Apple Silicon** → the spike runs before the engine, with the fallback in D1.
- **The legacy `IOUSBLib` API could be removed or behave differently in later macOS versions** → only `ux1_iokit` and `ux1_lowlat` touch it. Results are valid for macOS 15.6.1 on this Mac.
- **The hub adds jitter** → there is no hub-free setup, so results are stated for this setup.
- **Loud or continuous sound in headphones** → low default gain, limiter, cable check and runaway stop. Headphones are off during loopback work, and nothing audible runs without the user's explicit go-ahead.
- **A bug leaves the device streaming** → every exit path goes through D8's close; `ux1-discover` is checked after each group of tests.
- **Moving the protocol code breaks the existing tools** → `ux1-capture` and `ux1-play` are run again on hardware right after the refactor.
- **A listener who knows the setting is biased** → the settings are played in a hidden order.

## Migration Plan

Additive, except for the protocol refactor, which is a separate commit and can be reverted by itself.

## Open Questions

- What total latency can the driver promise in a real client such as GarageBand? Only `add-coreaudio-driver` can measure that.
