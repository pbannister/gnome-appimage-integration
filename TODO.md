# TODO

## Pending

* [x] fix version extraction and comparison: read dotted versions from file names with leading `v`/`V` (for example OrcaSlicer `...V2.4.2_62a8fff...`), pick the highest AppStream release rather than the first, ignore SemVer build metadata, and order prereleases before the release they precede (2026-12-20).
* [x] persist the installed application version, its source, and release provenance (update information and integration timestamp) in manifests, and report them from `list` and audit (2026-12-20).
* [x] improve update checks: compare plain zsync identity fields (`Filename`, `Length`, `SHA-1`, `MTime`), extract a version from an offered file name when the transport names none, URL-encode GitHub repository/tag fields, paginate release lists, skip drafts, support a GitHub token from the environment, and report rate limits and API errors clearly (2026-12-20).
* [x] make update replacement transactional and add `update --rollback`: restore the previous file, launcher, and record when a later step fails, and let an installed update be rolled back to the preceding file (2026-12-20).
* [x] make the activator's update flow responsive: check asynchronously, show progress, allow cancelling a running check or download, guard window close while work is in flight, and offer Retry after a failure (2026-12-20).
* [x] polish activator accessibility and identity: accessible names and descriptions for controls, labels associated with fields, and stable window identity and information text (2026-12-20).
* [x] support `zisofs` compressed extents in the ISO 9660 payload reader for type 1 AppImages (2026-12-20).
* [x] report AppDir conformance findings during plan/inspect/audit, listing missing or malformed AppImage/AppDir top-level items without refusing a readable AppImage (2026-12-20).
* [x] persist the `--extract-and-run` launcher mode for `install` and re-render it in `refresh`, the manifest, and the launcher `Exec` (2026-12-20).
* [x] resolve `pling-v1-zsync`: either implement the transport's product lookup, or document the refusal with its stable reason and cover it with a mock test (2026-12-20).

## Open Questions

* [ ] decide whether `make install` should register the handler the way the release installer now does. `scripts/install.sh` runs `handler install`; `scripts/program-install.sh` does not, so a developer's own desktop keeps whatever handler it had while a released install takes over. Either the two paths agree, or the difference is deliberate and written down.
* [ ] improve the human-oriented documents in `documents/`.
* [ ] read the tool-universe sources in `common.in/documents/02-tool-universe.md`.
* [ ] decide where a GitHub API token should come from: `GITHUB_TOKEN`/`GH_TOKEN`, a command-line option, `gh auth token`, or only the environment, and how to avoid leaking it in diagnostics.

## Completed

* [x] decide whether `pling-v1-zsync` can use a stable unauthenticated product lookup API or should remain refused until one is documented (2026-12-20): remain refused until a stable unauthenticated product lookup API is documented, with the stable reason `pling-v1-zsync has no documented stable unauthenticated product lookup API`, no network request, and a mock-client test.
* [x] decide whether extract-and-run persistence belongs in the launcher `Exec` (with an environment assignment), in the manifest only, or both, and how it interacts with `run --extract-and-run` (2026-12-20): persist it in both the manifest (`extract_and_run=true`) and the launcher `Exec` (`env APPIMAGE_EXTRACT_AND_RUN=1`), keep it across `refresh` and update re-renders, turn it off by re-installing without the flag, and leave `run --extract-and-run` a one-off override that changes no record.
* [x] decide whether AppDir conformance findings should stay warnings or block installation by default, and whether `plan` or only `audit` reports them (2026-12-20): keep them as warnings that never refuse a readable AppImage, and report them in `appimage-inspect`, `plan`/`explain`, and `audit`.
* [x] decide how deep `zisofs` decompression may grow a payload file relative to `MAX_FILE_SIZE`, and whether oversized expansion is refused before allocation (2026-12-20): bound the declared uncompressed size to `MAX_FILE_SIZE` (64 MiB), refuse a larger declaration before allocating the output buffer, and validate the pointer table before expansion.

* [x] decide whether update rollback keeps one `.previous` generation or several named generations, and whether `--no-backup` disables rollback (2026-12-20): keep one `<name>.previous` generation per updated file, remove the superseded copy on the next update, and let `--no-backup` remove the previous file and disable rollback.
* [x] make the `install` target depend on `build` (2026-12-19): `scripts/program-install.sh` copies whatever is in `dataflow.out/build/`, so `make install` after a source change installs the previous binary and reports the previous version unless `make build` ran first.
* [x] decide how long to keep the replaced file (2026-12-19): leave it in place as `<name>.previous`; disk space is cheap, and no retention rule or UI/CLI change is wanted.
* [x] use a zsync client for updates when one is installed (2026-12-19): `zsync` or `zsync2` fetches a delta into the temporary file when present, the full download remains when it is absent or fails, and the result is verified the same way.
