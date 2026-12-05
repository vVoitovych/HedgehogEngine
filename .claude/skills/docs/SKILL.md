---
name: docs
description: Update HedgehogEngine's Confluence space HE (and in-repo docs) after an epic's tickets merge, so the architecture pages and tutorials describe master as it is now; comment the changed pages on the epic.
argument-hint: "[EPIC-KEY]"
---

# /docs — document what an epic changed

Epic: $ARGUMENTS, else the epic of the most recently modified `workflow/HE-*.md`. Atlassian cloudId
`6aaa8340-b88e-4ff0-9126-81f307ca19e5`, Confluence space `HE`.

## 1. Collect

From Jira and git: the epic's merged tickets and PRs, especially `api` ones, and from their diffs: new modules, new
or changed public headers, new Lua APIs, new file formats or schema keys, new editor tools, new sample scenes, changed
commands or flags. Each `api` PR body lists the pages it expects to change.

## 2. Find the pages

Search space `HE` (`searchConfluence`, CQL `space = HE and ...`). Architecture pages live under "Engine Architecture &
Subsystems"; user-facing changes go to "Tutorials". A new subsystem gets a new page under "Engine Architecture &
Subsystems", linked from that page.

## 3. Update

- Describe **master as it is now**. Read the current code for each claim; do not copy ticket text.
- Remove history phrasing as you touch a page ("as of HE-xxx", "after PR #nnn", "since ...", "previously ...").
  One line at the top is enough history: *Last updated for epic HE-<n> (<name>), <YYYY-MM-DD>.*
- Keep pages about how things work and how to use them; leave per-ticket detail to Jira.
- Update a page whole (read it, change it, write it back); never append a changelog section.

## 4. In-repo docs

Bring `Docs/`, `RENDERING.md`, `PERFORMANCE.md`, `Projects/FeatureTest/README.md` and the touched modules'
`CLAUDE.md` files in line with the epic if `/work` left anything stale. If that changes files, do it on a `tooling`
ticket of the epic (create one if needed), run `/gates`, and open its PR as `/work` would.

## 5. Report

Comment on the epic (`addOrEditJiraIssueComment`) with the pages created and updated, as links. Print the same list.
