# Project Structure

## Project Structure

- `PHASES.md` — the phase plan the README and TODO refer to.
- `LICENSE` — the licence this project ships under.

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

- Write prose using ISO 24495-1 plain-language principles: keep the reader's need central, and
  make the text relevant, findable, understandable, and usable.
- This temporary guidance will be replaced by `00-guidance-writing` when that file is ready.
