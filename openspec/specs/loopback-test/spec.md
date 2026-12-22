# loopback-test Specification

## Purpose

Verify the UX1's output path and measure its round-trip latency without relying on listening. A reference signal is played while the input is captured through a physical cable from a UX1 output to the UX1 instrument input.

## Requirements

### Requirement: Simultaneous play and capture
In loopback mode the system SHALL play a reference signal on the OUT endpoint and capture the IN endpoint at the same time, at the same alternate setting, within one session. It SHALL select the instrument input, start both streams together, and count every OUT and IN packet from that start. Before streaming it SHALL remind the user that the cable must run from a UX1 output to the instrument input.

#### Scenario: Loopback run
- **WHEN** a loopback test runs for 5 seconds at alternate setting 2
- **THEN** both streams run for the whole duration and the report covers both

### Requirement: Reference signals
The loopback test SHALL offer two reference signals:
- **Click train (default):** short pulses about 1 ms long on both channels, one every 250 ms, at a peak level the user can set (default −20 dBFS), with silence between them.
- **Tone:** a generated sine at a user-given frequency, as in audio playback.

#### Scenario: Default reference
- **WHEN** a loopback test starts without choosing a signal
- **THEN** the system plays one click every 250 ms at −20 dBFS

### Requirement: Round-trip latency
With the click train the system SHALL find each click's arrival in the captured signal, on the channel that carries the instrument input. The delay SHALL be measured from the frame where a click was sent to the frame where it arrived, counting frames from the start of each stream. The report SHALL give clicks sent and detected, the minimum, median and maximum delay in frames and milliseconds, and the queue depth used.

#### Scenario: Latency reported
- **WHEN** a loopback test with the click train completes and the clicks come back
- **THEN** the report lists clicks sent and detected and the minimum, median and maximum delay in frames and milliseconds, with the queue depth

#### Scenario: Stable latency
- **WHEN** the device has a fixed internal delay and no packets fail
- **THEN** the minimum and maximum delays of one run differ by no more than 1 ms

### Requirement: Frequency and level check
With the tone the system SHALL report the dominant frequency and the peak and RMS levels of the captured signal for each channel. The frequency SHALL be estimated with the captured stream's sample rate, so that a tone that comes back within 1% of the frequency sent confirms the output format.

#### Scenario: Tone returns unchanged
- **WHEN** a 440 Hz tone plays in loopback at an alternate setting whose output format is correct
- **THEN** the captured dominant frequency is within 1% of 440 Hz

### Requirement: Missing loopback signal
If the captured signal never rises clearly above its noise floor, the system SHALL report that no loopback signal was detected and exit with a "no loopback signal" status. That status SHALL be distinct from "ok", "error", "not found", "busy" and "no audio data". If the IN stream delivered no audio data at all, the "no audio data" status SHALL apply instead.

#### Scenario: Cable not connected
- **WHEN** a loopback test runs with nothing connected to the instrument input
- **THEN** the report says no loopback signal was detected and the system exits with the "no loopback signal" status

### Requirement: Captured audio on request
On request, the system SHALL write the captured input of a loopback run to a PCM WAV file in the stream's format. That way a run can be inspected offline.

#### Scenario: Save the capture
- **WHEN** a loopback test runs with an output WAV path
- **THEN** a valid WAV file of the captured input exists at that path when the run ends
