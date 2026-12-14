# device-discovery Specification

## Purpose

Find TonePort UX1 units on USB and confirm, without changing their state, that each one has the USB layout the rest of the driver expects. The result is recorded as a verified device profile.

## Requirements

### Requirement: Detect connected units
The system SHALL find every connected USB device with vendor ID `0x0e41` and product ID `0x4141`. For each one it SHALL report the vendor and product strings, `bcdDevice`, the bus speed and a stable location identifier. Detection SHALL also work when the unit is attached through a USB hub.

#### Scenario: One unit attached through a hub
- **WHEN** a single TonePort UX1 is connected through a USB-C hub and discovery runs
- **THEN** the system reports one unit identified as "Line 6" / "TonePort UX1", with its `bcdDevice`, full-speed (12 Mb/s) bus speed and location identifier

#### Scenario: Two units attached
- **WHEN** two TonePort UX1 units are connected and discovery runs
- **THEN** the system reports both units, each with a different location identifier

### Requirement: Report absence distinctly
When no unit is connected, the system SHALL say so plainly and exit with a status reserved for "not found", distinct from success, mismatch and error.

#### Scenario: Nothing connected
- **WHEN** discovery runs with no TonePort UX1 connected
- **THEN** the system states that no TonePort UX1 was found and exits with the "not found" status

### Requirement: Validate descriptors against the expected profile
The system SHALL compare each unit's configuration against the expected device profile: device class 255, one configuration, a single interface 0 with alternate settings 0–4, and in each alternate setting exactly two isochronous endpoints, `0x01` OUT and `0x82` IN, whose max packet sizes match the profile.

#### Scenario: Unit matches the profile
- **WHEN** discovery validates a unit whose descriptors match the expected profile
- **THEN** the system reports the unit as matching and exits with the success status

#### Scenario: Unit differs from the profile
- **WHEN** discovery validates a unit in which a field differs from the profile (for example, a different max packet size on endpoint `0x82` in alternate setting 2)
- **THEN** the system lists each differing field with its expected and actual values, and exits with the "mismatch" status

### Requirement: Expected profile values
The expected device profile SHALL contain these endpoint max packet sizes, in bytes, per alternate setting of interface 0 (OUT `0x01` / IN `0x82`): alt 0: 0/0; alt 1: 192/200; alt 2: 180/188; alt 3: 288/300; alt 4: 270/282. Every endpoint SHALL have `bInterval` 1.

#### Scenario: Profile values are applied
- **WHEN** validation checks alternate setting 3 of a matching unit
- **THEN** it expects 288 bytes on endpoint `0x01` OUT, 300 bytes on endpoint `0x82` IN and `bInterval` 1 on both

### Requirement: Read-only operation
Discovery SHALL NOT change device state. It SHALL NOT set a configuration, claim or detach an interface, select an alternate setting, send vendor or class requests, or transfer data on any non-control endpoint. The only requests it SHALL send are standard GET_DESCRIPTOR requests.

#### Scenario: Device state unchanged after discovery
- **WHEN** discovery runs against a connected unit that has no active configuration
- **THEN** the unit still has no active configuration and no claimed interfaces afterwards

#### Scenario: Another process holds the device
- **WHEN** another process already has the unit open (for example, a browser's WebUSB client) and discovery runs
- **THEN** discovery still reports and validates the unit without taking exclusive access

### Requirement: Machine-readable output
On request, the system SHALL produce its whole report as one JSON document on standard output: for each unit, its identity, a validation result and any mismatches. The exit statuses SHALL be the same as in human-readable mode.

#### Scenario: JSON report for a matching unit
- **WHEN** discovery runs in JSON mode with one matching unit connected
- **THEN** standard output is a single valid JSON document listing that unit with its identity and a result of "match", and nothing else is written to standard output

### Requirement: Verified profile record
The expected profile SHALL be backed by a raw configuration descriptor captured from a physical unit. The capture SHALL be stored with its provenance: capture date, macOS version, host architecture and whether a hub was in use.

#### Scenario: Capturing a descriptor
- **WHEN** discovery is asked to save the descriptor of a connected unit
- **THEN** it writes the unit's raw configuration descriptor bytes to the given file without changing device state

#### Scenario: Profile and capture agree
- **WHEN** the recorded capture is validated against the expected profile
- **THEN** the validation reports a match

### Requirement: Offline validation
The system SHALL validate a configuration descriptor read from a file in the same way as one read from a device, so the profile can be checked without hardware. Truncated or malformed descriptor data SHALL be reported as an error, never as a match.

#### Scenario: Validate a saved capture
- **WHEN** discovery validates the recorded capture file with no device connected
- **THEN** it reports a match and exits with the success status

#### Scenario: Truncated capture
- **WHEN** discovery validates a file whose descriptor data is cut off partway through an endpoint descriptor
- **THEN** it reports a malformed descriptor and exits with the "error" status
