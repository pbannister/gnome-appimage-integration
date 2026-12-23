# Project Structure

## Project Structure

- `PHASES.md` — the phase plan the README and TODO refer to.
- `LICENSE` — the licence this project ships under.
- `guidance.lock` — pins the shared writing-guidance bundle version and digests.
- `guidance.in/` — imported writing-guidance bundle, not version-controlled except `.gitkeep`.

## Capabilities In Use

- `execution/06-execution-boundary.md`

## C++ Method Naming

- Project-owned C++ methods use semantic-sort names with the domain first and at
  least one additional component, in the form `<domain>_<role>[_<purpose>...]`.
- For a method declared in a project class, the domain is the class name without
  its `_c` or `_o` suffix; for an override, retain the inherited interface domain.
- For example, `geometry_c::geometry_save()` is valid, while
  `geometry_c::save_geometry()` and `geometry_c::save()` are not.
- Constructors, destructors, and overloaded operators are exempt because C++
  requires their names or spelling.

## Prose Guidance

- Follow the shared writing guidance in `guidance.in/guidance/`.
- Review UI text, warnings, errors, command output, and user-facing documentation against
  `guidance.in/checklist/writing-checklist.md`.
- Record any approved deviation in this file with the anchor and quote the shared guidance requires.
