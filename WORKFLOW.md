# Development Workflow

```
Auto-merge labels: feature, tooling
```

`/work` squash-merges a green PR whose ticket carries one of these labels and leaves every other PR for review.
Change the list here; no command needs editing.

Every change to HedgehogEngine starts as a Jira ticket in project **HE**
(https://viktoravoitovych.atlassian.net) and lands as one pull request on `master`. `master` is always green.

---

## The pipeline

```
/plan <idea>   research → breakdown → approval → epic + tickets in Jira
/work [epic]   per unblocked ticket: branch → implement + tests → commit → /gates → PR → merge (if allowed) → next
/gates         validation for the current branch: the gates below + the reviewer agent; prints a PR-ready result
/ship          Claude Code's built-in: commit, push, open the PR, review, watch it until merged (never merges)
/docs [epic]   update Confluence space HE (and in-repo docs) once an epic's tickets have merged
```

There is **one human checkpoint**: approving the breakdown in `/plan`. After that `/work` runs until the epic is done
or blocked, stopping only for `core`/`api` PRs (which wait for review) or a ticket that proves wrong.

For hand-driven work: branch, implement, run `/gates`, then `/ship` (or push and open the PR yourself) with the
`/gates` result in the PR body.

State lives in Jira (the plan is the ticket description) and in `workflow/<EPIC-KEY>.md` (ticket table, branches,
status, PR links: the resume point after a session reset; gitignored).

---

## Ticket model

| Level | Issue type | Scope |
|---|---|---|
| Initiative | **Epic** | a body of work; never coded against directly |
| Unit of work | **Story** | one PR that changes observable behaviour |
| Unit of work | **Task** | one PR of internal work: refactor, tooling, tests |

One ticket = one branch = one PR = one merge. No Subtasks (they get no board card in a team-managed project).
Ordering is **Blocks** links: `HE-12 blocks HE-13` means 13 cannot start until 12 has merged.

### Layer labels

Every ticket has exactly one layer label. Split by **what a change touches**, not by its size.

| Label | Meaning | Examples |
|---|---|---|
| `core` | engine internals other modules sit on, no public surface change | ECS storage, RHI backend, render graph compiler, frame loop, threading, memory, serialization internals |
| `api` | a surface something outside the module consumes | `*/api/` headers, `*_API` exports, Lua bindings, file and asset formats (`.graph`, `.prefab`, scene YAML, `.navmesh`, ...), `Project.yaml`/`engine_settings.yaml` schema, Editor/Game CLI flags |
| `feature` | builds on existing core and API | a component, system, pass type, editor panel or sample scene |
| `tooling` | build, scripts, CI, workflow, docs only | |

Rules:

- **A `core` or `api` change is its own ticket**, never bundled with the feature that motivates it or with migrating
  its callers. An API change is: the `api` ticket (new surface beside the old) → feature/migration tickets → a cleanup
  ticket removing the old surface.
- **One concern per ticket**, one a reviewer can hold in their head. If its goal needs "and", split it. There is no line
  budget: what makes a PR hard to review is mixed concerns, not length.
- Every ticket leaves `master` building and green: add the new path beside the old, gate an incomplete feature behind
  a setting or constant, land an interface before its callers.
- Tests ship in the same ticket as the code they cover.
- **The description is the plan**: Problem, Approach, Files in scope, Acceptance criteria (verifiable by someone
  else), Verification. There are no separate plan files.

---

## Gates

`/gates` runs these; a PR is not opened until they pass. CI has no GPU and no build, so they are all local.

| Always | + `core` | + `api` |
|---|---|---|
| `Scripts\Build.bat Release` exits 0 | `Editor.exe --smoke-test` and `--game-mode` (Debug) exit 0 | everything in `core` |
| `Scripts\RunTests.bat Debug` exits 0 (boundary check, Debug build, every test exe) | before/after `--benchmark` numbers in the PR if the frame loop, a pass or a hot path is touched | old callers still compile, or the migration is a named follow-up ticket |
| the `reviewer` agent finds no Critical/High issue | the reviewer looks harder at threading, lifetime, Vulkan sync | a FeatureTest sample or test exercises the new surface |
| | | the PR lists the Confluence pages `/docs` must change |

Whatever the label: `--smoke-test` and `--game-mode` when the renderer, RHI or shaders are touched, and
benchmark numbers (`PERFORMANCE.md`) when the frame loop or a render pass is.

## Merging

- Labels in `Auto-merge labels` (top of this file): after the gates are green, `/work` runs
  `gh pr merge --squash --delete-branch`, pulls `master` and moves on.
- Every other label: `/work` opens the PR and leaves it for review, continuing with tickets it does not block. If
  every remaining ticket is blocked by a PR awaiting review, it stops and lists them.
- Jira follows the code: PR opened → **In Review**, PR merged → **Done** (automation rules, below).

---

## Branching and names

Task branches are cut from `master` and merge back to `master`; there are no long-lived integration branches. A
ticket blocked only by an open PR may be stacked on that PR's branch, and its PR says so.

| Thing | Format | Example |
|---|---|---|
| Branch | `<epic>/HE-<n>-<short-slug>` | `renderer/HE-42-extract-swapchain-manager` |
| Commit subject | `HE-<n>: <imperative summary>` | `HE-42: Move swapchain ownership into SwapchainManager` |
| PR title | `HE-<n>: <summary>` | `HE-42: Extract SwapchainManager from RHIContext` |

`<epic>` is a short lowercase name for the ticket's epic (`foundations`, `physics`, `renderer`, `tooling`, ...). The
PR title becomes the squash-merge subject, and CI rejects a PR whose title has no key. A commit with genuinely no
ticket uses `NO-TICKET: `; it exists so nobody reaches for `--no-verify`.

---

## One-time setup

### 1. Build tools and hooks

```
Scripts\UpdateSubmodules.bat
cd Scripts && SetupWindows.bat          (VS 2022; or Scripts\SetupWindows2026.bat for VS 2026)
```

The Setup scripts generate `HedgehogEngine.sln` and run `Scripts\InstallHooks.bat`, which points `core.hooksPath` at
`.githooks/`: `prepare-commit-msg` prefills `HE-123: ` from the branch name, `commit-msg` rejects a subject without a
key.

### 2. GitHub CLI

`/work` opens and merges PRs with `gh`: install it (`winget install GitHub.cli`) and run `gh auth login` once.

### 3. Claude Code permissions (optional)

`/work` runs unattended; without allow rules it stops at every build, test and git command for approval. To avoid
that, add allow rules yourself in `.claude/settings.local.json` (personal) or `.claude/settings.json` (shared), for
example `PowerShell(Scripts\Build.bat:*)`, `PowerShell(Scripts\RunTests.bat:*)`,
`PowerShell(Binaries\windows-x86_64\Debug\Editor.exe:*)`, `PowerShell(Binaries\windows-x86_64\Release\Editor.exe:*)`,
`PowerShell(git add:*)`, `PowerShell(git commit:*)`, `PowerShell(git switch:*)`, `PowerShell(git pull:*)`,
`PowerShell(git push:*)`, `PowerShell(gh pr create:*)`, `PowerShell(gh pr edit:*)`, `PowerShell(gh pr merge:*)`.

### 4. Jira, GitHub and Confluence

- Jira's *GitHub for Jira* app is connected to `vVoitovych/HedgehogEngine`, so branches, commits and PRs show in each
  ticket's Development panel.
- HE automation rules: *Pull request created* → **In Review**; *Pull request merged* → **Done**.
- Workflow statuses: **To Do → In Progress → In Review → Done**.
- Claude Code reaches Jira and Confluence through the Atlassian MCP connector (cloudId
  `6aaa8340-b88e-4ff0-9126-81f307ca19e5`). `/plan`, `/work`, `/gates` and `/docs` need it connected.
