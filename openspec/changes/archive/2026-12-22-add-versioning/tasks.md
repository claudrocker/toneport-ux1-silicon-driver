# Tasks

## 1. Version in the build

- [x] 1.1 Add `VERSION` with `0.0.5`. Make the Makefile read it, stop with a message naming the file when it is missing or malformed, and pass `UX1_VERSION` to the tools, which rebuild when the file changes.
- [x] 1.2 Add `--version` to the four tools, and to their usage text, before any device access.
- [x] 1.3 Check all four tools with the UX1 disconnected or busy, a changed `VERSION`, a missing one, and malformed ones (`0.0`, `0.0.05`, `v0.0.5`).

## 2. Documentation

- [x] 2.1 README: the version of each stage in the status table, `--version`, and a short summary of the rules that links to the spec.

## 3. Checks and tags

- [x] 3.1 `make test`, `make test SAN=1` and `openspec validate add-versioning --strict` pass.
- [x] 3.2 After PR #4 is merged and with the user's confirmation, tag `v0.0.1` to `v0.0.4` on the merge commits of PRs #1 to #4 and push the tags. `v0.0.5` follows once this change is merged.
