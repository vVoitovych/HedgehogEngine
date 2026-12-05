---
name: plan
description: Break an idea for HedgehogEngine into a Jira epic of layered tickets (core, api, feature, tooling) whose descriptions are their plans; show the breakdown, wait for approval, then create the epic, tickets and Blocks links in project HE.
argument-hint: <idea | path to a file describing it>
---

# /plan — idea to approved epic

Input: $ARGUMENTS (prose, or a path: read the file). Empty: ask what to plan and stop.

Read `WORKFLOW.md` first: its ticket model, layer labels and gates are the contract this command implements.

## Jira facts

Site https://viktoravoitovych.atlassian.net, cloudId `6aaa8340-b88e-4ff0-9126-81f307ca19e5`, project `HE`
(team-managed). Types: Epic, Story (observable behaviour), Task (internal work). Never Subtasks. Statuses To Do →
In Progress → In Review → Done. Labels: exactly one of `core`, `api`, `feature`, `tooling` (created on first use).

## 1. Clarify

If the idea is ambiguous in a way that would change the breakdown, ask up to 3 questions and wait. Otherwise say
"Unambiguous, researching." and continue.

## 2. Research

Read the real code of every module in scope: its `CLAUDE.md`, its `api/` headers, and the source the change would
touch. Use Explore or Plan subagents for breadth across many modules; keep their conclusions, not file dumps. Never
plan against an assumption you could have checked: when the plan depends on a file's current shape, name the file.

## 3. Draft

An epic and its tickets, following WORKFLOW.md's ticket model:

- Each ticket: layer label, Story or Task, blocked-by, and a **description that is its plan**:
  - **Problem**: what is wrong or missing.
  - **Approach**: how, concretely (types, functions, data formats).
  - **Files in scope**: paths.
  - **Acceptance criteria**: a checklist someone else can verify.
  - **Verification**: the gates for its label plus anything specific (a FeatureTest scene, a benchmark scene).
- A `core` or `api` change is its own ticket, never bundled with the feature that motivates it or with migrating its
  callers. API change pattern: `api` ticket (new surface beside the old) → feature/migration tickets → a cleanup ticket
  that removes the old surface.
- One concern per ticket: if its goal needs "and", split it. No line budget.
- Every ticket leaves `master` building and green (new path beside old, flag-gated, interface before callers).
- Tests ship in the same ticket. Engine features get a FeatureTest sample or test; never game-specific C++.

## 4. Self-check (before showing anything)

- every `core`/`api` change isolated; no ticket mixing concerns;
- no Blocks cycles, every referenced ticket exists;
- every ticket keeps master green on its own;
- acceptance criteria are verifiable by someone else; summaries are imperative and specific.

Fix failures yourself; do not show a draft with caveats.

## 5. Present and wait

A compact table, then the ordering narrative (what lands first and why, what can run in parallel), then the epic
summary:

| # | Type | Label | Summary | Blocked by |
|---|---|---|---|---|

Ask: "Create these N tickets in HE?" **Create nothing in Jira until the user approves.** Revise and re-present on
feedback.

## 6. Create

1. The epic (`createJiraIssue`, type Epic).
2. Each child: type Story/Task, `parent` = the epic key, `labels` = [its layer], description as Markdown.
3. Blocks links (`createIssueLink` through `discover` if not a primary tool): the blocker is the inward issue.

If a call fails, stop and report what was created. Do not retry blindly: a half-created epic is easier to finish by
hand than to untangle from duplicates.

## 7. Resume file

Write `workflow/<EPIC-KEY>.md` (the folder is gitignored):

```
# <EPIC-KEY>: <summary>
Created: <YYYY-MM-DD>

| Key | Type | Label | Summary | Blocked by | Branch | Status | PR |
|---|---|---|---|---|---|---|---|
| HE-n | Task | core | ... | — | <epic>/HE-n-<slug> | To Do | |
```

`<epic>` is a short lowercase epic name (`physics`, `renderer`, ...). `/work` updates Status and PR. Report the epic
URL and tell the user `/work <EPIC-KEY>` starts it.
