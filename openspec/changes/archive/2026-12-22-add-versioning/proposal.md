# Proposal

## Why

Four stages are finished, but nothing says which one a build or a report comes from. Before the Core Audio driver exists and gets installed on a Mac, the project needs one version number with clear rules for raising it.

## What Changes

- Give the project a three-number version, `MAJOR.MINOR.PATCH`, following [Semantic Versioning 2.0.0](https://semver.org).
- During the beta the first two numbers stay at `0.0`, and the third goes up by one for each finished change that alters what the software does.
- Number the finished stages after the fact: `add-device-discovery` is 0.0.1, `add-protocol-probe` 0.0.2, `add-playback-probe` 0.0.3 and `add-iokit-latency-probe` 0.0.4. This change is 0.0.5.
- Keep the number in one `VERSION` file. Every tool prints it with `--version`.
- Mark each version with a git tag, `v0.0.N`, on its merge into `develop`.
- Show the version of each stage in the README.

Out of scope:
- GitHub releases, installers and signed packages.
- The driver bundle's own version fields. `add-coreaudio-driver` takes them from `VERSION`.

## Capabilities

### New Capabilities
- `versioning`: the version number, the rules for raising it, and where it can be read.

### Modified Capabilities
<!-- None. -->

## Impact

- New: `VERSION`. Changed: `Makefile`, the four tools in `tools/`, `README.md`.
- Git tags on `develop`, pushed to GitHub.
