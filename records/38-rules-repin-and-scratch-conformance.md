# Record: re-pin the shared rules and conform test scratch

## Outcome

The project re-pinned its shared rules from the vendored-era bundle `v2026-12-08.7`
to the released bundle `v2026-12-19.1`, recorded the customization marker the new
rules-check requires, and brought every test's scratch directory under
`tests.out/<test-name>/` per contract section 7, so no test writes outside it.

## Decisions

- The customized inherited document `documents/06-project-pages.md` was re-reviewed
  before marking: the inherited `06-project-pages.md` is byte-identical between
  `v2026-12-08.7` and `v2026-12-19.1`, so the rebuilt customization base was still
  current; the marker line `Customized from v2026-12-19.1.` records the pin.
- Scratch removal is conditional on the test passing (`code_scratch=$?; [ 0 ] &&
  cleanup`), so a failing test leaves its files for inspection, which is what
  contract section 7 asks; the runner's leftover check guards the passing side.
  PID kills in cleanup functions stay unconditional.
- `tests/01-site-build.sh` and `tests/04-leak-gate.sh` were standalone and could not
  see the helpers; they source `lib/test_helpers.sh` like the rest rather than
  duplicating the scratch logic.
- `tests/desktop_integration_optout_test.cpp` takes its scratch directory as an
  argument instead of hardcoding `/tmp` sentinels; `tests/71-desktop-integration-optout.sh`
  passes `$DIRECTORY_TEMP`.
- `tests/95-activator-ui.sh`'s stub defaulted an unset `STUB_UPDATE_INSTALLED` to
  `/tmp`; the default now lands in the test's own `tests.out/95-activator-ui/`.
- Fixture data strings that quote `/tmp` paths (JSON desktop-entry paths, the
  handler-record value, an `Exec=` line) were left alone: they are content fed to
  the tool, not writes, and changing them would alter what the tests exercise.

## Verification

- `sh common.in/scripts/rules-check.sh .` reports ok (v2026-12-19.1, 59 files,
  0 deviations), the customization marker satisfying part 3.5 — verified 2026-12-19.
- `sh tests/08-rules-pin.sh` ok (2026-12-19.1); `common.in/tests/09-prompt-contract.sh`
  ok; `common.in/tests/10-prompt-validator.sh` ok (56 rejected, 8 accepted);
  `common.in/tests/13-corpus-coverage.sh` ok (15 checks, 56 cases) — verified 2026-12-19.
- `make test` passes every test except `tests/40-squashfs-payload-reader.sh`, a
  pre-existing environment failure (gzip images pass, xz images fail to open in this
  sandbox; reproduced at clean HEAD before any of this work) — verified 2026-12-19.
- `tests.out/` holds only `40-squashfs-payload-reader/`, the failing test's inspection
  directory; no pass-leftover warnings in the run log.

## Commits

- `8a4b62f` chore: re-pin shared rules v2026-12-19.1 and record the customization marker
- `a882a5f` test: scratch under tests.out/<test-name>/, never /tmp
