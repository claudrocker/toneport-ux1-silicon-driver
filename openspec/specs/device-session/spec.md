# device-session Specification

## Purpose

Take exclusive control of one TonePort UX1, prepare it for streaming with the vendor initialization sequence and input selection, and always hand it back in an idle state.

## Requirements

### Requirement: Exclusive session on a single unit
A session SHALL target exactly one UX1. It SHALL set configuration 1 and claim interface 0 with exclusive access. When no unit is connected it SHALL fail with the "not found" status. When more than one unit is connected it SHALL fail with the "error" status and name the units' location identifiers.

#### Scenario: One unit available
- **WHEN** a session starts with one UX1 connected and no other process holding it
- **THEN** the system holds configuration 1 and interface 0 of that unit and proceeds to initialization

#### Scenario: No unit connected
- **WHEN** a session starts with no UX1 connected
- **THEN** the system reports that no unit was found and exits with the "not found" status, distinct from every other status

### Requirement: Busy device is reported, not forced
If another process holds the device so exclusive access cannot be obtained, the system SHALL fail with a "busy" status distinct from "error" and "not found". It SHALL tell the user to close the other application. It SHALL NOT forcibly detach or reset the device to get access.

#### Scenario: Browser holds the device
- **WHEN** a session starts while another application has the UX1 open with exclusive access
- **THEN** the system exits with the "busy" status and the device keeps working for the other application

### Requirement: Initialization sequence
Before streaming, the system SHALL run, in this order:
1. Write the host's current time, as 32-bit little-endian Unix seconds, to device address `0x80c6`.
2. Send the enable command (vendor request `0x67`, value `0x0301`, index `0x0000`).
3. Send the input source selection command.

Each step SHALL be confirmed or its failure reported. A failed step SHALL abort the session through the return-to-idle path.

#### Scenario: Successful initialization
- **WHEN** the device acknowledges every initialization step
- **THEN** the system reports each step as done and continues to streaming

#### Scenario: Device does not acknowledge a write
- **WHEN** the device's write status still reads "busy" (`0xff`) after the retry budget of about 100 ms
- **THEN** the system reports which step failed, returns the device to idle and exits with the "error" status

### Requirement: Input source selection
The system SHALL let the user select one input source, sent as vendor request `0x67` with these values: instrument `0x0b01` (the default), microphone `0x0a01`, line `0x0801`, instrument + microphone `0x0901`.

#### Scenario: Default source
- **WHEN** a session starts without an explicit source
- **THEN** the system selects the instrument input (`0x0b01`) and reports "instrument" as the active source

#### Scenario: Selection changes what is captured
- **WHEN** a guitar is plugged into the instrument input and played, and one capture uses the instrument source and another uses the line source
- **THEN** the instrument capture shows signal well above the noise floor, and the line capture shows only the noise floor

### Requirement: Device information
The system SHALL read the firmware version (1 byte at device address `0x80c2`) and the serial number (32-bit little-endian at `0x80d0`) using the device's read-data protocol, and include both in its report. A failed read SHALL be reported as unavailable without aborting the session.

#### Scenario: Information reported
- **WHEN** a session initializes a UX1 that answers both reads
- **THEN** the report contains the firmware version and serial number

### Requirement: Guaranteed return to idle
Whenever a session ends, whether normally, on error or on an interrupt signal (Ctrl-C), the system SHALL stop all streaming, select alternate setting 0 on interface 0, release the interface and close the device.

#### Scenario: Interrupted capture
- **WHEN** the user presses Ctrl-C during a capture
- **THEN** the system stops streaming, returns the device to idle, writes whatever audio it already captured, and exits

#### Scenario: Device usable after a session
- **WHEN** a session has ended in any way other than the device being unplugged
- **THEN** `ux1-discover` still reports the unit as matching, and a new session can start without unplugging the unit
