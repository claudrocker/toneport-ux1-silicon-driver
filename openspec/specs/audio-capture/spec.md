# audio-capture Specification

## Purpose

Capture audio from the TonePort UX1 at a chosen alternate setting and report the measurements that verify the stream format each alternate setting carries.

## Requirements

### Requirement: Alternate setting selection
The system SHALL capture from the isochronous IN endpoint `0x82` of interface 0, at an alternate setting the user picks from 1 to 4 (default 2). It SHALL reject any other value before touching the device.

#### Scenario: Default alternate setting
- **WHEN** a capture starts without an explicit alternate setting
- **THEN** the system streams at alternate setting 2

#### Scenario: Invalid alternate setting
- **WHEN** the user asks for alternate setting 0 or 5
- **THEN** the system rejects the request with the "error" status without opening the device

### Requirement: Format per alternate setting
The system SHALL interpret captured bytes as interleaved stereo little-endian signed PCM, using this format table, which was verified on hardware with a reference tone and the measured byte rate (see `docs/protocol.md`):

| Alternate setting | Sample rate | Bit depth |
|---|---|---|
| 1 | 48 kHz | 16-bit |
| 2 | 44.1 kHz | 16-bit |
| 3 | 48 kHz | 24-bit (packed 3 bytes) |
| 4 | 44.1 kHz | 24-bit (packed 3 bytes) |

The report SHALL state the format and label it as verified.

#### Scenario: Format shown as verified
- **WHEN** a capture at alternate setting 3 completes
- **THEN** the report states the format "48000 Hz, 24-bit, 2 channels" and marks it as verified

### Requirement: Bounded capture to WAV
The system SHALL capture for a user-given duration between 1 and 60 seconds (default 5). It SHALL write every received audio frame to a PCM WAV file with the format's rate, bit depth and 2 channels. Bytes that do not complete a whole frame SHALL be counted in the report, not written.

#### Scenario: Five-second capture
- **WHEN** a default capture completes
- **THEN** a valid WAV file exists at the requested path, with a header that matches the format, and its frame count is the number of whole frames received

#### Scenario: Duration out of range
- **WHEN** the user asks for 0 or 61 seconds
- **THEN** the system rejects the request with the "error" status without opening the device

### Requirement: Packet statistics
The report SHALL include the number of isochronous packets received, the number of empty packets, the number of failed packets, the smallest and largest packet sizes, a count of each distinct packet size, and the number of leftover bytes that did not form whole frames.

#### Scenario: Statistics after a capture
- **WHEN** a capture completes
- **THEN** the report lists packet totals, the empty and failed counts, and the distribution of packet sizes in bytes

### Requirement: Byte-rate measurement
The system SHALL measure the average number of audio bytes received per second over the streaming time. It SHALL report that rate next to the rate expected from the format (sample rate × channels × bytes per sample), with the relative deviation.

#### Scenario: Rate consistent with the format
- **WHEN** a capture at alternate setting 2 receives about 176,400 bytes per second
- **THEN** the report shows the measured rate, the expected 176,400 bytes per second and a deviation under 1%

### Requirement: Signal levels
The report SHALL include, for each channel, the peak and RMS level in dBFS of the captured audio, computed with the format's bit depth.

#### Scenario: Levels distinguish signal from silence
- **WHEN** one capture is taken with a guitar being played on the active input, and another with nothing connected to it
- **THEN** the first shows clearly higher peak and RMS levels than the second, on the channel or channels carrying the input

### Requirement: Dominant frequency estimate
For each channel the report SHALL estimate the dominant frequency of the captured signal, computed with the format's sample rate, so that capturing a known reference tone confirms or refutes that rate.

#### Scenario: Reference tone confirms the rate
- **WHEN** a steady 440 Hz tone is fed into the instrument input and captured at an alternate setting whose format rate is correct
- **THEN** the estimated dominant frequency on the channel carrying the input is within 1% of 440 Hz

#### Scenario: Wrong rate is exposed
- **WHEN** the same tone is analyzed with a sample rate other than the stream's true rate
- **THEN** the estimated frequency deviates from 440 Hz by roughly the ratio of the analysis rate to the true rate (for example, about 8.8% for 44.1 kHz against 48 kHz)

### Requirement: Duplex mode
On request, the system SHALL also stream digital silence on the isochronous OUT endpoint `0x01`, at the same alternate setting and for the whole capture, with packet sizes that follow the format's sample rate. The report SHALL state whether duplex mode was on.

#### Scenario: Capture-only and duplex compared
- **WHEN** the same input is captured once without duplex and once with duplex
- **THEN** each report states its mode and whether audio data arrived, so it can be determined whether capture needs a running OUT stream

### Requirement: No-data outcome is distinct
If streaming ran for the requested time but every IN packet was empty or failed, the system SHALL exit with a "no audio data" status distinct from success, error, not found and busy. It SHALL still write the report.

#### Scenario: Device sends nothing
- **WHEN** streaming completes and no IN packet carried any bytes
- **THEN** the report shows zero audio bytes and the system exits with the "no audio data" status

### Requirement: Raw packet dump
On request, the system SHALL also write every received IN packet, in arrival order, to a raw dump file. Each packet SHALL be written as a 2-byte little-endian length followed by its bytes, so the byte layout can be analyzed offline independently of the format table.

#### Scenario: Dump matches the capture
- **WHEN** a capture with a raw dump completes
- **THEN** the sum of the packet lengths in the dump equals the total audio bytes in the report

### Requirement: Machine-readable report
On request, the system SHALL write its whole report as one JSON document on standard output, keeping the same exit statuses. The report covers the session information, format, packet statistics, byte rate, levels, dominant frequencies, duplex mode and output file paths.

#### Scenario: JSON report
- **WHEN** a capture runs in JSON mode
- **THEN** standard output is a single valid JSON document with those fields, and progress messages go to standard error
