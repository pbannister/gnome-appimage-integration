# Agent Entry Point

This file is the entry point for a coding agent working in this repository.
It is orientation only: it points at the authoritative files and defines no
rule of its own. Where this file and an authoritative file differ, the
authoritative file governs (`common.in/prompts/01-contract.md` section 2).

## Read First

- `common.in/prompts/01-contract.md` — authority, precedence, interaction, output, safety.
- `common.in/prompts/02-workflow.md` — the execution sequence; its section 1 lists the
  mandatory baseline, in order, and the task-relevant files to load after it.
- `common.in/prompts/03-conventions.md` — formatting, naming, and repository structure.

## Then

- Project-local rules: `prompts/10-project.md` (and any `prompts/2*-*.md` deviation file when present).
- Writing guidance: `guidance.in/guidance/` and its `guidance.in/checklist/writing-checklist.md`.
- The task: `common.in/prompts/how-to-write-tasks.md` defines the format a task must have.
- The feature requirements the task references: `prompts/features/` and
  `common.in/prompts/features/`. The readers (AppImage, desktop entry, icon theme, MIME)
  come first; the integration and handler features build on them.
- The state: `TODO.md` (status, not authorization) and `PHASES.md` (phase plan).
- The record forms: `common.in/records/README.md`.
- The inherited documents: `common.in/documents/` (rationale and field lessons; they define no rule).
- This project's own documents: `documents/`.

## Commands

- `make rules` — import the pinned shared-rules bundle into `common.in/`.
- `make guidance` — import the pinned writing-guidance bundle into `guidance.in/`.
- `make test` — import `common.in/` if needed and run the repository check suite;
  it writes a log under `logs/`.
- `make check` — validate generated output.
- `make site` — build `site.out/` from `site.in/`.
- `make release` — package what a release publishes.
- See the `Makefile` for the rest.

## Shared vs Project-Specific Rules

- `rules.lock` records the `00-project-rules` bundle version and SHA-256 digests
  this project pins.
- `scripts/rules-import.sh` unpacks that bundle into `common.in/` (gitignored
  except `common.in/.gitkeep`). Never edit files under `common.in/`: a shared
  rule change belongs in `00-project-rules`, followed by a bundle release and a
  recorded `rules.lock` update.
- `guidance.lock` records the `00-guidance-writing` bundle version and SHA-256 digests.
- `scripts/guidance-import.sh` unpacks that bundle into `guidance.in/` (gitignored
  except `guidance.in/.gitkeep`). Never edit files under `guidance.in/`.
- `prompts/` holds only project-specific rules, glossary terms, features, tasks,
  and episodes. A recorded deviation (`prompts/2*-*.md`) quotes the shared line
  it replaces from `common.in/...`, so a later bundle version detects when the
  override has gone stale.
- `make test` runs `common.in/scripts/rules-check.sh`, which fails on a missing,
  edited, or tracked file in `common.in/`, a local file that restates shared
  text, or a stale deviation anchor.

## Test Numbering

The shared tests in `common.in/tests/` claim `09`, `10` and `13`. This project's
own tests keep their area bands — `10`–`19` readers and parsers, `20`–`29`
locators, `70`–`79` integration sandboxes, `90`–`99` lifecycle — the pin tests are
`08-rules-pin.sh` and `08-guidance-pin.sh` in the `00`–`09` plumbing band, and two tests were
renumbered on adoption to free the vendored slots.

## Tool-Specific Files

- A tool-specific file (`.aider.conf.yml`, `CLAUDE.md`,
  `.github/copilot-instructions.md`, or similar) points here or holds
  mechanical configuration; it must not restate a rule.
- `common.in/prompts/` and `prompts/` are the only places rules are defined.
