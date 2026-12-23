# low-latency-streaming Specification

## Purpose

Stream audio to and from the TonePort UX1 with the smallest dependable delay, on explicitly scheduled USB bus frames, and prove with exact accounting whether a given setting is clean, so the audio driver can be designed on measured numbers.

## Requirements

### Requirement: Full-duplex streaming on scheduled bus frames
The system SHALL stream IN and OUT at the same time at an alternate setting from 1 to 4 (default 2). It SHALL choose the USB bus frame of every packet itself, SHALL start both directions on the same bus frame, and SHALL report that frame number.

#### Scenario: Common start
- **WHEN** a low-latency run starts
- **THEN** the first IN packet and the first OUT packet belong to the same bus frame, and the report states its number

### Requirement: Session rules apply
A low-latency run SHALL follow every requirement of the `device-session` capability: exclusive access without forcing it, the initialization sequence, device information, and the guaranteed return to idle.

#### Scenario: Device held by another tool
- **WHEN** a low-latency run starts while `ux1-capture` is streaming
- **THEN** it exits with the "busy" status and the capture continues undisturbed

### Requirement: Period and safety margin
The user SHALL be able to set the period, from 1 to 8 ms, and the safety margin, from 1 to 64 ms. The period is how much audio is processed at a time. The safety margin is how far ahead of its bus frame output audio is written. The report SHALL state both and the resulting host delay in ms: the distance between the bus frame a sample arrived in and the one it could be sent out in.

#### Scenario: Host delay stated
- **WHEN** a run uses a period of 2 ms and a safety margin of 3 ms
- **THEN** the report states both values and a host delay of 5 ms

#### Scenario: Value out of range
- **WHEN** the user asks for a period of 0 ms or a safety margin of 65 ms
- **THEN** the system exits with the "error" status without opening the device

### Requirement: Exact accounting of missed frames
The system SHALL fix the first and last bus frame of a run, and SHALL account for every frame between them, in each direction, as transferred, failed or missed (never scheduled in time). Frames after the last one SHALL NOT be counted. A failed, missed or late frame SHALL NOT end the run, and SHALL NOT change which audio belongs to which later bus frame.

#### Scenario: Clean run
- **WHEN** a 10-second run keeps every deadline
- **THEN** the report shows 10,000 frames transferred and 0 failed, missed or late in each direction

#### Scenario: Missed frames
- **WHEN** five consecutive bus frames go by without being scheduled
- **THEN** the report shows those five frames as missed, and audio for later frames goes out in the bus frames it was meant for

### Requirement: Late frames
An output frame SHALL count as late if its audio was not completely written before the start of its bus frame, even if the USB transfer succeeds. An input frame SHALL count as late if its data was not yet available when its period was processed. A late frame SHALL be replaced by silence and SHALL NOT repeat older audio. Output that was already being sent when the write came late is exempt from the replacement, but not from the count.

#### Scenario: Late write with a successful transfer
- **WHEN** the host writes the audio of one output frame after that frame has started, and USB reports the transfer as successful
- **THEN** the report counts one late output frame

#### Scenario: No stale audio
- **WHEN** the host stops writing output for 100 ms during a tone
- **THEN** the output is silent during that gap and does not repeat earlier audio

### Requirement: Dropout detection in the audio
With a tone sent through a loopback cable, the system SHALL detect discontinuities in the returned tone and report how many there were and when the first one happened. The check SHALL rely only on the captured audio, not on the USB counters, and slow level changes SHALL NOT count as dropouts.

#### Scenario: Gap in the tone
- **WHEN** 1 ms of the returned tone is missing or repeated
- **THEN** the report counts one dropout and gives its time

#### Scenario: Level wander
- **WHEN** the returned tone changes slowly in level by less than 1 dB and has no discontinuity
- **THEN** the report counts no dropouts

### Requirement: Bus-aligned round trip
A loopback run SHALL send three segments in sequence: clicks, a continuous tone, and clicks again. From each click the system SHALL measure the delay from the bus frame position where it was sent to the one where it returned, and SHALL report the minimum, median and maximum in samples and ms. This is the device's own delay and SHALL NOT include the host delay. The system SHALL also report any difference between the delays of the first and the last segment.

#### Scenario: Repeatable across runs
- **WHEN** the same loopback measurement is made in several separate runs
- **THEN** each report gives the measured delay together with its start frame, so that the runs can be compared directly

#### Scenario: Delay changes during a run
- **WHEN** the clicks after the tone return later than the clicks before it
- **THEN** the report states the difference in samples

### Requirement: Clean verdict
Each run SHALL be reported as clean only if no frame was failed, missed or late in either direction and, when a loopback signal is used, no dropout was detected and all click delays of the run differ by no more than 1 sample.

#### Scenario: One late frame
- **WHEN** a run transfers everything except one late frame
- **THEN** the run is reported as not clean, with the reason

### Requirement: Timing margins
Each run SHALL report, separately for input and output, how much time was left: the worst delay between the end of an input bus frame and its data being available, and the smallest lead between finishing an output write and the start of its bus frame.

#### Scenario: Margins of a clean run
- **WHEN** a run ends
- **THEN** the report gives the worst input availability delay and the smallest output lead, both in ms

### Requirement: CPU load
On request the system SHALL keep every CPU core busy during a run and SHALL state in the report that it did.

#### Scenario: Run under load
- **WHEN** a run is made with the load option
- **THEN** the CPU stays busy for the whole run, the load ends with it, and the report says that the run was made under load

### Requirement: Sweep
On request the system SHALL run a loopback measurement for each setting of a list of period and safety margins, from the largest host delay to the smallest, in one session. It SHALL print one line per setting and name the clean setting with the smallest host delay, or say that none was clean.

#### Scenario: Lowest clean setting
- **WHEN** a sweep finishes and some settings were clean
- **THEN** the report names the clean one with the smallest host delay

### Requirement: Loopback protections
Loopback signals SHALL default to −32 dBFS, and the tone SHALL fade in and out. If no signal returns, the system SHALL say so and exit with the "no loopback signal" status.

#### Scenario: Cable missing
- **WHEN** a loopback run finds no returned signal
- **THEN** it exits with the "no loopback signal" status, and a sweep stops after its first setting

### Requirement: Low-latency report
The report SHALL include the settings, the start frame, the frame accounting and timing margins for each direction, the worst wake-up delay of the processing thread, the loopback results and the verdict. On request it SHALL be one JSON document on standard output. Exit statuses SHALL match the playback tool. A run that completes but is not clean SHALL still exit with "ok", because the verdict is the result.

#### Scenario: JSON report
- **WHEN** a run completes with the JSON option
- **THEN** standard output holds exactly one valid JSON document that includes the verdict
