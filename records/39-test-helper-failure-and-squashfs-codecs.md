# Record: Report one-argument test failures cleanly and restore the SquashFS codec tests

## Outcome

A failing test now reports its assertion instead of crashing on an unset `$2`: the
project-local `fail_test` wrapper accepts both the one-argument form this project's
tests use and the shared helper's two-argument `TEST_NAME MESSAGE` form. The
SquashFS payload reader now passes every compression codec — gzip, xz, zstd, lz4,
lzma, lzo, and uncompressed blocks — after the missing development libraries were
installed on the host, and `make test` passes completely.

## Decisions

- The compatibility wrapper lives in `tests/lib/project_helpers.sh` rather than the
  shared `tests/lib/test_helpers.sh`: the shared two-argument contract stays intact,
  and the project's existing one-argument calls are preserved without editing dozens
  of assertion sites.
- `tests/18-test-helper-failure.sh` checks both forms: the one-argument form prints
  the bare message and the two-argument form prints `name: message`, each exiting 1.
- The compression libraries (`liblzma-dev`, `libzstd-dev`, `liblzo2-dev`) were
  installed on the host; this is a host prerequisite, not a repository change. The
  reader was already correct; the earlier failure was a build without those codecs.

## Verification

- `make test` reports `tests-run: all tests passed`, 42 tests — verified 2026-12-19.
- `sh tests/40-squashfs-payload-reader.sh` reports all checks passed for gzip, xz,
  zstd, lz4, lzma, lzo, and uncompressed blocks — verified 2026-12-19.
- `sh tests/18-test-helper-failure.sh` reports ok — verified 2026-12-19.

## Commits

- `19a084c` fix: report one-argument test failures cleanly
