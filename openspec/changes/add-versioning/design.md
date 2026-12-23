# Design

## Context

The project has four tools, a plain Makefile and no version anywhere. Work reaches `develop` through one pull request per change. PRs #1 to #4 match the four finished stages; #4 is still open.

## Goals / Non-Goals

**Goals:** one number, clear rules for raising it, and a way to read it from any build.

**Non-Goals:** automated releases, changelog generation, packages.

## Decisions

### D1. Count finished changes, not commits
A change has many commits, some of them documentation or unfinished work, and the number would grow by about twenty per stage. Counting changes gives numbers that mean something, and it matches the number the user had in mind: four changes, 0.0.4. Git already identifies individual commits.

### D2. Semantic Versioning, with a stricter beta rule
SemVer allows anything to change in `0.y.z`, so `0.0.PATCH` is valid for the beta. It leaves 0.1.0 free for the first milestone that matters to a user: the UX1 working in an audio application. macOS bundles use the same three-number form for `CFBundleShortVersionString`, so the driver can use the number unchanged.

### D3. `VERSION` file, passed in by the Makefile
The Makefile reads `VERSION`, checks its form and passes it to the compiler as `UX1_VERSION`. Tools depend on the file, so that a new number rebuilds them. The alternative, `git describe`, fails in a source archive without git history and before the tag exists.

### D4. Tags on the merge commit
The tag is created after the merge, because the merge commit does not exist before. `v0.0.1`, `v0.0.2` and `v0.0.3` go on the merges of PRs #1 to #3, and `v0.0.4` on the merge of PR #4. Those four have no `VERSION` file and no `--version`; the tag is their only mark. PR #1 was merged into `main`, whose history `develop` includes.

## Risks / Trade-offs

- **Forgetting to raise the number** → each change that alters behavior includes a task for it.
- **Two open changes choosing the same number** → the second one to merge takes the next number before merging.
- **A tag on the wrong commit** → tags are checked against the PR's merge commit before they are pushed, since published tags do not move.

## Migration Plan

1. Merge PR #4 into `develop`.
2. Implement and merge this change.
3. Create and push `v0.0.1` to `v0.0.5` after the user confirms.

## Open Questions

None.
