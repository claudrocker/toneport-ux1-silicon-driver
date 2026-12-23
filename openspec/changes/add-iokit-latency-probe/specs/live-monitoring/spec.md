# Spec Delta

## Purpose

Let a player hear the instrument input on the TonePort UX1 outputs through the host, at a known latency and without risk to their ears, to find out which latency feels immediate.

## ADDED Requirements

### Requirement: Monitor the instrument input
On request the system SHALL send the instrument input to both output channels in real time, for a user-given time from 1 to 300 seconds (default 30) or until the user presses Ctrl-C. It SHALL use the instrument channel that arrives at full level, and it SHALL use the period and safety margin given by the user.

#### Scenario: Playing through the host
- **WHEN** the user plays a guitar on the instrument input with monitoring active
- **THEN** the guitar is heard in both ears

### Requirement: Monitoring latency stated
The report SHALL state the host delay of the monitoring path. When a measured device round trip is given, it SHALL also state the total from instrument input to headphones as the sum of both.

#### Scenario: Total latency
- **WHEN** monitoring runs with a host delay of 5 ms and a measured round trip of 3.5 ms
- **THEN** the report states a total of 8.5 ms

### Requirement: Monitoring loudness limits
The monitoring gain SHALL default to −20 dB, and the user MAY choose from −60 to 0 dB. The output SHALL never exceed −6 dBFS peak, whatever the input or the gain. Monitoring SHALL fade in and out.

#### Scenario: Full-scale input
- **WHEN** the input is at full scale and the gain is 0 dB
- **THEN** no output sample exceeds −6 dBFS

### Requirement: Loopback cable check
Before it lets any input through, the system SHALL check whether an output is connected to the input, by sending a short quiet test signal on each output channel and looking for that same signal in the input. If it returns less than 30 dB below the level sent, the system SHALL refuse to monitor, tell the user to remove the cable and exit with the "error" status. A cable whose signal returns weaker than that, for example because the device's volume knob is near zero, MAY go undetected; runaway protection then covers feedback that appears later. The documentation SHALL tell the user to remove the cable before monitoring. Other sound on the input SHALL NOT be mistaken for the test signal.

#### Scenario: Cable left connected
- **WHEN** monitoring starts with a cable from either UX1 output to the instrument input and the volume knob at half
- **THEN** no input audio is sent to the output, and the system exits with the "error" status and a message about the cable

#### Scenario: Cable hidden by the volume knob
- **WHEN** monitoring starts with such a cable and the volume knob at zero, and the knob is then turned up until feedback builds up
- **THEN** monitoring may start, and runaway protection stops it

#### Scenario: Guitar ringing during the check
- **WHEN** a guitar is sounding on the instrument input during the check and no cable connects output and input
- **THEN** monitoring starts normally

### Requirement: Runaway protection
If the output stays at its limit for more than half a second, the system SHALL treat it as feedback: fade out, stop, and report it with the "error" status.

#### Scenario: Feedback while monitoring
- **WHEN** a feedback loop appears during monitoring and drives the output to its limit
- **THEN** the output is silent within one second, and the report says that feedback was detected
