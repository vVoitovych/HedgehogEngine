<!-- Title this PR "HE-<number>: <summary>". CI checks it, and Jira uses it to
     move the ticket to In Review now and to Done when this merges. -->

## What and why

<!-- One paragraph. What changes, and what problem it solves. Link the ticket. -->

## Layer

<!-- Exactly one, matching the ticket's label: core | api | feature | tooling -->

## Changes

-
-

## Verification

<!-- Paste the /gates result block, or tick by hand. -->

- [ ] `Scripts\RunTests.bat Debug` exits 0 (boundary check, Debug build, every test exe)
- [ ] `Scripts\Build.bat Release` exits 0
- [ ] Reviewer: no Critical/High findings open
- [ ] `core`/`api`, or renderer / RHI / shaders touched → `Editor.exe --smoke-test` and `--game-mode` exit 0
- [ ] Frame loop, a render pass or a hot path touched → before/after `--benchmark` numbers below
- [ ] `api` → old callers still compile, or the follow-up ticket is named: <!-- HE-n -->
- [ ] `api` → a FeatureTest sample or test exercises the new surface
- [ ] Follows CODING_CONVENTIONS.md

<!-- Benchmark numbers, if applicable (Release, PERFORMANCE.md):
     before:  x.xx ms avg, xxx FPS
     after:   x.xx ms avg, xxx FPS
-->

## Review notes

<!-- Medium/Low reviewer findings left as they are, one line each, and why. -->

## Confluence pages to update (`api`)

<!-- Pages in space HE that /docs must change. -->
