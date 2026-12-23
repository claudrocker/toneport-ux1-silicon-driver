# audio-playback Specification

## Purpose

Stream audio from the host to the TonePort UX1's outputs (headphones and line outputs) at a chosen alternate setting, at levels safe for headphones, and report what was sent so the output side of the protocol can be verified.

## Requirements

### Requirement: Playback stream on the OUT endpoint
The system SHALL send audio on the isochronous OUT endpoint `0x01` of interface 0, at an alternate setting the user picks from 1 to 4 (default 2). It SHALL encode the audio in the verified format of that alternate setting (interleaved stereo, little-endian signed PCM, 16-bit or packed 24-bit). Any other alternate setting SHALL be rejected before the device is touched.

#### Scenario: Default playback
- **WHEN** a playback starts without an explicit alternate setting
- **THEN** the system streams 44.1 kHz, 16-bit stereo audio on endpoint `0x01` at alternate setting 2

### Requirement: Packet pacing
The system SHALL size each 1 ms OUT packet so the long-run frame rate equals the sample rate. No packet SHALL exceed the endpoint's maximum packet size.

#### Scenario: Packet sizes at 44.1 kHz
- **WHEN** playback runs for one second at alternate setting 4
- **THEN** the packets sent add up to 44,100 frames of 6 bytes each, and no packet is larger than 270 bytes

### Requirement: Signal sources
The system SHALL play exactly one source per run, either:
- a generated sine tone at a user-given frequency between 20 Hz and 20 kHz; or
- a PCM WAV file, 16- or 24-bit, mono or stereo. A mono file SHALL be sent to both channels.

#### Scenario: Mono file
- **WHEN** the user plays a mono 44.1 kHz, 16-bit WAV file
- **THEN** both output channels carry the file's samples

### Requirement: WAV file compatibility
A WAV file's sample rate SHALL equal the alternate setting's rate. If no alternate setting is given, the system SHALL pick the one that matches the file's rate and bit depth. A file it cannot play (other encoding, other channel count, mismatched rate) SHALL be rejected with the "error" status before the device is touched. Sample-rate conversion is not provided.

#### Scenario: WAV file chooses the alternate setting
- **WHEN** the user plays a 48 kHz, 24-bit WAV file without naming an alternate setting
- **THEN** the system streams at alternate setting 3

#### Scenario: Mismatched rate
- **WHEN** the user plays a 44.1 kHz WAV file at alternate setting 1 (48 kHz)
- **THEN** the system exits with the "error" status and names both rates, without opening the device

### Requirement: Safe output level
The UX1 has no output volume control, so the system SHALL limit loudness itself:
- A generated tone SHALL default to −20 dBFS peak. The user MAY choose a level from −60 to −6 dBFS.
- A WAV file SHALL be attenuated by 12 dB by default. The user MAY choose an attenuation from 0 to 60 dB.
- Every signal SHALL fade in and out over at least 20 ms, so that starting or stopping never produces a click at full level, including on an interrupt.

#### Scenario: Default tone level
- **WHEN** a 440 Hz tone plays with default settings
- **THEN** the samples sent never exceed −20 dBFS

#### Scenario: Level out of range
- **WHEN** the user asks for a tone at −3 dBFS
- **THEN** the system exits with the "error" status without opening the device

### Requirement: Channel selection
For generated tones the user SHALL be able to send the signal to both channels (default), the left channel only, or the right channel only. The unselected channel SHALL carry digital silence.

#### Scenario: Left only
- **WHEN** a tone plays on the left channel only
- **THEN** every right-channel sample sent is zero

### Requirement: Bounded playback with clean stop
Playback SHALL last a user-given duration from 1 to 60 seconds (default 5), or until the WAV file ends if that comes first. On an interrupt (Ctrl-C) the system SHALL fade out, stop streaming and return the device to idle through the session's return-to-idle path.

#### Scenario: WAV shorter than the duration
- **WHEN** a 2-second WAV file plays with a 5-second duration
- **THEN** playback ends after about 2 seconds of audio and the device returns to idle

#### Scenario: Interrupted playback
- **WHEN** the user presses Ctrl-C during playback
- **THEN** the output fades out, the device returns to idle and the report marks the run as interrupted

### Requirement: Configurable queue depth
The user SHALL be able to choose how much audio is queued on the bus: the number of transfers in flight (1 to 16) and the number of 1 ms packets per transfer (1 to 16). The defaults SHALL be the capture tool's 8 and 8. The report SHALL state the resulting queue time in milliseconds.

#### Scenario: Small queue
- **WHEN** playback runs with 2 transfers of 2 packets each
- **THEN** the report states a queue of 4 ms and the run completes, with every failed packet counted

### Requirement: Playback report
The report SHALL include:
- session information (firmware version, serial number);
- alternate setting and format;
- source, with its level or attenuation;
- queue depth;
- OUT packets sent and failed;
- frames sent and the measured frame rate against the expected one;
- bus time, wall time and whether the run was interrupted.

#### Scenario: Clean run
- **WHEN** a 5-second tone plays at alternate setting 2 with the default queue
- **THEN** the report shows 5,000 OUT packets, 0 failed and 220,500 frames sent

### Requirement: Report format and exit statuses
On request the report SHALL be one JSON document on standard output instead of text. Exit statuses SHALL match the capture tool: "ok", "error", "not found" and "busy".

#### Scenario: JSON report
- **WHEN** playback runs with the JSON option and completes
- **THEN** standard output holds exactly one valid JSON document and the exit status is "ok"
