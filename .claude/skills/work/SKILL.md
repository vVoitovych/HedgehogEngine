---
name: work
description: Work through a HedgehogEngine epic unattended - for each unblocked ticket branch from master, implement from the ticket description with tests, commit, run /gates, open the PR, squash-merge it when its label allows, and continue until done or blocked.
argument-hint: "[EPIC-KEY]"
---

# /work — run an epic

Epic: $ARGUMENTS, else the epic of the most recently modified `workflow/HE-*.md`. Read that file (the resume point),
`WORKFLOW.md` (the merge setting at its top, gates, naming) and the epic's tickets in Jira (cloudId
`6aaa8340-b88e-4ff0-9126-81f307ca19e5`). Where the file and Jira disagree, Jira wins; fix the file.

Runs without asking. Stop only when nothing is startable, a ticket proves wrong, or a gate fails 3 times.

## Loop

1. **Pick** the first ticket in To Do whose blockers are all Done. If a ticket's only blocker is an open PR, stack it
   on that PR's branch instead of `master` and say so in its PR. None startable: go to the report.
2. **Branch**: `git switch master; git pull --ff-only; git switch -c <epic>/HE-<n>-<slug>`. Transition the ticket
   to In Progress (`transitionJiraIssue`). Update the workflow file.
3. **Implement** from the ticket description, reading the touched modules' `CLAUDE.md` first. Build after each
   meaningful step (`Scripts\Build.bat Debug`); never pile up uncompiled changes. Write the tests with the code; add a
   new test exe to `Scripts\RunTests.bat` and regenerate the solution (`Scripts\SetupWindows2026.bat`, or
   `SetupWindows.bat` from `Scripts\`) when a `Build-*.lua` changes. Keep module `CLAUDE.md` files true: a change to an
   invariant they state updates them in the same ticket.
4. **Commit** in logical commits, `HE-<n>: <imperative summary>`, each one coherent step that builds. End messages
   with the attribution line required by the session. No `--no-verify`.
5. **Gates**: run `/gates`. Fix and re-run until GREEN. If the same gate fails 3 times, or the ticket turns out wrong
   (the approach does not work, the scope is bigger than written): stop work on it, comment on the ticket with what
   you found (`addOrEditJiraIssueComment`), mark it Blocked in the workflow file, and move to another startable ticket.
6. **PR**: `git push -u origin <branch>`; `gh pr create --base master` (or the stacked branch) with title
   `HE-<n>: <summary>` and a body from `.github/pull_request_template.md` holding the `/gates` result block. If a PR
   exists, push and `gh pr edit` its body.
7. **Merge** per WORKFLOW.md's `Auto-merge labels`: for those labels, `gh pr merge --squash --delete-branch`, then
   `git switch master; git pull --ff-only`. Any other label (`core`, `api` by default): leave the PR for the user and
   continue with tickets it does not block. Never merge a stacked PR before its base.
8. **Record** Status and PR URL in the workflow file. Loop.

Work the plan missed: do not widen the current ticket. Create a new ticket in the epic (same labelling rules,
`parent` = epic, Blocks links), add it to the workflow file, and mention it in the report.

When every ticket is Done, or the only ones left wait on the user, run `/docs <EPIC-KEY>`.

## Report

- merged PRs (key, title, URL);
- PRs waiting for the user's review, and what each blocks;
- blocked tickets with the reason and the Jira comment;
- tickets created during the run;
- Confluence pages updated by `/docs`.
