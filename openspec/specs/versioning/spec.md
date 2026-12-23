# versioning Specification

## Purpose

Identify every state of the project with one version number, so that a build, a report or an installed driver can be traced to the change that produced it.

## Requirements

### Requirement: Version format
The project SHALL have one version of the form `MAJOR.MINOR.PATCH`, with three non-negative integers without leading zeros, following Semantic Versioning 2.0.0. All tools and the driver SHALL share it.

#### Scenario: Comparing two versions
- **WHEN** versions 0.0.9 and 0.0.10 are compared
- **THEN** 0.0.10 is the later one, because each number is compared as an integer

### Requirement: Beta numbering
Until the UX1 works as a Core Audio device, the version SHALL be `0.0.PATCH`. PATCH SHALL go up by one for each change merged into `develop` that alters the behavior of the tools or the driver. Individual commits, and merges that only touch documentation, specs or tests, SHALL NOT raise it.

#### Scenario: Finished feature
- **WHEN** the version is 0.0.4 and a change that adds a tool option is merged into `develop`
- **THEN** the version becomes 0.0.5, however many commits the change has

#### Scenario: Documentation only
- **WHEN** a merge into `develop` only corrects the README
- **THEN** the version stays the same

### Requirement: Leaving the beta numbering
The first version in which the UX1 records and plays as a Core Audio device in an audio application SHALL be 0.1.0. From then on, new features SHALL raise MINOR and set PATCH to zero, and fixes SHALL raise PATCH. MAJOR SHALL stay at 0 until a working version of the driver exists, and 1.0.0 SHALL then be declared only by the user's decision. After it, incompatible changes SHALL raise MAJOR.

#### Scenario: First working driver
- **WHEN** the UX1 first records and plays in GarageBand through the driver
- **THEN** that version is 0.1.0

#### Scenario: No working driver yet
- **WHEN** the UX1 does not yet work as a Core Audio device, however many changes are finished
- **THEN** the version stays below 0.1.0, and so below 1.0.0

#### Scenario: Fix after the first driver
- **WHEN** the version is 0.1.0 and a change that only fixes a defect is merged into `develop`
- **THEN** the version becomes 0.1.1

### Requirement: Single source of the version
The version SHALL be written in one file, `VERSION`, at the root of the repository. A change that raises it SHALL update that file as part of the same change. The build SHALL take the version from there and SHALL fail if the file is missing or malformed.

#### Scenario: Malformed file
- **WHEN** `VERSION` contains `0.0`
- **THEN** the build stops with a message that names the file

### Requirement: Version shown by the tools
Each tool SHALL print its name and version on standard output when run with `--version`, and exit with the "ok" status without looking for or opening a device.

#### Scenario: Asking a tool for its version
- **WHEN** the user runs a tool built at version 0.0.5 with `--version` and no UX1 is connected
- **THEN** it prints the tool's name followed by `0.0.5` and exits with status 0

### Requirement: Version tags
Each version SHALL have one annotated git tag, `v` followed by the version, on the commit that merged it into `develop`. A published tag SHALL NOT be moved or reused.

#### Scenario: Finding a version
- **WHEN** a user checks out tag `v0.0.4`
- **THEN** they get the project as it was when that version was merged into `develop`
