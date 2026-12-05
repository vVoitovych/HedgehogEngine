---
name: gates
description: Run HedgehogEngine's validation gates for the current branch's ticket (build, tests, smoke test, benchmark rules by layer label) plus the read-only reviewer agent, fix Critical/High findings, and print a PR-ready result block. Run before any pull request is opened or updated.
argument-hint: "[--no-fix]"
---

# /gates — validation for the current branch

The gate table lives in `WORKFLOW.md` ("Gates"); this command runs it. It never pushes or opens a PR: `/work` (or
the built-in `/ship`, or the user) does that with the result block this prints.

## 1. Ticket and label

- Ticket key from the branch name (`<epic>/HE-<n>-<slug>`). No key: stop, the branch is misnamed.
- Fetch the ticket (`getJiraIssue`, cloudId `6aaa8340-b88e-4ff0-9126-81f307ca19e5`): summary, description (its
  acceptance criteria), labels. Exactly one of `core`, `api`, `feature`, `tooling`; none or several: stop and say so.
- Changed files: `git diff --name-only master...HEAD` plus uncommitted changes. If anything is uncommitted, say so
  (gates run on the working tree).

## 2. Gates

Run each from the repository root in PowerShell, capture exit code and the last lines on failure. Long runs go in the
background; do not poll. Stop at the first failing build: later gates are meaningless.

Always:
1. `Scripts\RunTests.bat Debug`: module-boundary check and self-test, Debug build, every test exe. Exit 0.
2. `Scripts\Build.bat Release`: exit 0.

If the diff touches `HedgehogEngine/HedgehogRenderer/`, `HedgehogEngine/RHI/`, shaders, or the label is `core` or `api`:
3. `Binaries\windows-x86_64\Debug\Editor.exe --smoke-test` exits 0.
4. `Binaries\windows-x86_64\Debug\Editor.exe --game-mode` exits 0.

If the frame loop, a render pass or another hot path is touched (any label):
5. Before/after `Binaries\windows-x86_64\Release\Editor.exe --benchmark [scene]`: run "before" on `master` (a worktree
   or stash), "after" on the branch; quote `RenderFrame(total)`, the touched passes and FPS. A regression over the
   run-to-run noise in `PERFORMANCE.md` is a failed gate unless the ticket says why it is accepted.

`api` also:
6. Old callers still compile, or the ticket names the follow-up ticket that migrates them.
7. A FeatureTest scene or test exercises the new surface (ScriptingTest plays every FeatureTest scene).
8. List the Confluence pages `/docs` must update (search space `HE`).

The always-gates and the reviewer run for every label, `tooling` included.

## 3. Review

Spawn the `reviewer` agent with: the ticket key, label, acceptance criteria, and the instruction to review
`git diff master...HEAD` (plus uncommitted changes). Pass `model: "opus"` for `core`/`api`, nothing otherwise. It
starts fresh, so it is not grading its own work.

Unless `--no-fix`: fix every Critical and High finding, then re-run the gates the fix affects and, if the fix was not
trivial, the reviewer. Medium and Low go into the result as notes. If the same gate fails 3 times, stop and report.

## 4. Result block

Print exactly this, filled, so it can be pasted into the PR template:

```
Ticket: HE-<n> (<label>)
Gates:
- [x] RunTests.bat Debug           (<n> test exes)
- [x] Build.bat Release
- [x|n/a] --smoke-test / --game-mode
- [x|n/a] benchmark  before: <ms, FPS>  after: <ms, FPS>
- [x|n/a] api: callers / sample / Confluence pages: <list>
Review: <n> Critical, <n> High (fixed), <n> Medium, <n> Low
Notes:
- <Medium/Low findings, one line each>
Status: GREEN | RED (<which gate>)
```
