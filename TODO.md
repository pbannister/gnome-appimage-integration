# TODO

## Pending

* [x] fix the live desktop search-path test for duplicate `XDG_DATA_DIRS` entries: the search directories are compared by position rather than by first occurrence, so a repeated path in the documented order does not fail the test (2026-12-21).
* [x] restrict curl redirects to HTTP and HTTPS: `http_get` and `download_file` pass `--proto =http,https` and `--proto-redir =http,https` to curl, so a redirect cannot leave the schemes the URL check allows, and `tests/97-update-check.sh` and `tests/99-update-apply.sh` assert the flags on both requests (2026-12-21).
* [x] fall back past an invalid GitHub token from the environment: an invalid `GITHUB_TOKEN` or `GH_TOKEN` is ignored as documented instead of blocking the next source, and `tests/97-update-check.sh` covers the fallback from `GITHUB_TOKEN` to `GH_TOKEN` and from invalid environment tokens to `gh auth token` (2026-12-21).
* [x] parse zsync `Length:` and GitHub asset `size` strictly: a malformed `Length:` header is refused with its reason instead of passing it to `atoll`, and a non-finite, negative, fractional, or out-of-range API size is treated as unknown rather than cast to an integer; `tests/97-update-check.sh` covers both (2026-12-21).
* [x] verify PGP signatures from gpg's machine-readable status: the verifier passes `--status-fd 1` and matches `GOODSIG`/`BADSIG` status lines instead of the localized human text, with a fake-gpg test for a good and a bad signature in `tests/92-appimage-signature.sh` (2026-12-21).
* [x] decode JSON surrogate pairs and reject unescaped control characters: parser strings combine UTF-16 surrogate pairs into four-byte UTF-8, refuse unpaired surrogates and raw control characters, the writer escapes control characters and keys, and `tests/json_reader_test.cpp` covers the changes (2026-12-21).

* [x] refuse update transports that name a non-HTTP(S) URL: a `.zsync` `URL:` header (or any transport field) reaching `file://` or another scheme is refused before anything is fetched, `http_get`/`download_file` gain a defensive scheme check, GitHub pagination links are followed only on GitHub hosts, and `resolve_url_reference` resolves protocol-relative `//host/path` references against the base scheme (2026-12-20).
* [x] verify the downloaded size against the size the transport announced: when `Length:` or the API `size` is known and the downloaded file differs, the update is refused before the transaction starts, the partial download is removed, and the working file is untouched (2026-12-20).
* [x] restrict the GitHub answer cache to the owner: the cache directory is created `0700` and cache files `0600` before their contents land, so another local user cannot plant a cache entry; `tests/97-update-check.sh` asserts both modes (2026-12-20).
* [x] run the activator's xdotool helpers without a shell: `x11_position`/`x11_move` use direct `fork`/`execvp` (new `xdotool_run` helper, stderr discarded as before) instead of `popen`/`std::system`, matching the rest of the tools (2026-12-20).

* [x] harden `gh auth token` fallback: run `gh` directly without a shell, ignore stdout on non-zero exit, reject tokens with whitespace or control characters, tailor the rate-limit message to whether a token was sent, and test with a fake `gh` (2026-12-20).
* [x] remove shell quoting from `capture_command`: execute arguments directly with `fork`/`execvp` (stderr discarded) so paths, names, and notification text containing apostrophes never break or inject into `/bin/sh` (2026-12-20).
* [x] keep GitHub bearer tokens out of curl's process arguments: pass `Authorization: Bearer` through a temporary `0600` config file (`-K`) in both `http_get` and `download_file`, and verify in `tests/97-update-check.sh` that the token does not appear in argv (2026-12-20).
* [x] harden the GitHub API cache: validate and bound length-prefixed header/body sizes on read, separate headers from body size cleanly, write cache entries atomically via temp file and rename, and guard cache freshness checks against overflow and future timestamps (2026-12-20).
* [x] warn on plain HTTP `.zsync` `URL:` targets and match URL schemes case-insensitively in `appimage_update_information.cpp` and `update --check` (2026-12-20).
* [x] show update-check warnings in the activator UI: read `warning` from `update --check --json` and display it in the Status tab without disabling Update (2026-12-20).
* [x] document the deliberate `make install` vs. `scripts/install.sh` handler difference in `README.md` and `scripts/program-install.sh`, and document the GitHub token lookup order (`GITHUB_TOKEN`, `GH_TOKEN`, `gh auth token`) in `README.md` (2026-12-20).

* [x] improve the activator UI: Escape during the conflict prompt goes Back instead of closing the window, and Ctrl+Q always takes the guarded close; a driven run can press Escape in either state (2026-12-20).
* [x] improve the activator UI: show the run mode the launcher will carry — the firejail sandbox and extract-and-run — from the tool's report, so the owner sees what Integrate would write before clicking it (2026-12-20).
* [x] improve the activator UI: Inspect no longer freezes the window — the explain report runs asynchronously like the update flow, the driven report says whether an Inspect is running, and a driven run waits for it (2026-12-20).
* [x] warn when an update transport is plain HTTP: a zsync check over `http://` is reported as unencrypted in the check text and JSON and by `appimage-inspect --update-url`, and is never refused for it (2026-12-20).
* [x] cache GitHub API answers: the ETag and the answer under `$XDG_CACHE_HOME`, reused without a request for a quarter of an hour and revalidated with `If-None-Match` afterwards, so repeated checks cost fewer API requests; `GITHUB_CACHE_SECONDS` overrides the reuse window (2026-12-20).
* [x] improve the activator UI: show the tool's `warnings` — the AppDir conformance findings and the other advisories `explain --json` carries — in the Status tab, and report them from the driven run so a test can assert them (2026-12-20).
* [x] improve the activator UI: show what an update check decided — the installed and latest version side by side, and the release notes when the transport supplies them — instead of discarding `latest_version` and leaking the raw relation token into the status (2026-12-20).
* [x] improve the activator UI: keyboard access and focus — Escape and Ctrl+Q take the guarded close path, keyboard focus follows the suggested action when the buttons are rebuilt, the Name field takes focus with the conflict prompt, and a driven run can press Escape (2026-12-20).
* [x] fix update selection: for `latest-pre` and `latest-all`, skip a release that lacks the assets the update information names and take the next release that has them, instead of stopping at the first release that fits the prerelease condition and failing on its missing assets (2026-12-20).
* [x] report GitHub release notes: read the release `body` in `update --check`, print a truncated copy in the text report, and carry the full text as `latest_release_notes` in `--json` (2026-12-20).
* [x] normalize a leading `v`/`V` in `compare_versions` so `v2.4.2` and `2.4.2` compare equal without waiting for each caller to strip it, and update the test that asserts the old ordering (2026-12-20).
* [x] report `.DirIcon` image conformance: a finding when it is not a PNG, and when it is one but not the 256x256 the AppDir specification suggests, reading the PNG header the integrator already parses (2026-12-20).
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

* [ ] improve the human-oriented documents in `documents/`.
* [ ] read the tool-universe sources in `common.in/documents/02-tool-universe.md`.

## Completed

* [x] decide where a GitHub API token should come from: `GITHUB_TOKEN`/`GH_TOKEN` from environment, with automatic fallback to `gh auth token` when available, ensuring tokens are never leaked in diagnostics (2026-12-20).
* [x] decide whether `make install` should register the handler the way the release installer now does: deliberate difference retained (`scripts/install.sh` registers the handler for release tarball installs, while `make install` / `program-install.sh` installs binaries/icons without MIME handler side effects for developers, as documented in README.md) (2026-12-20).

* [x] decide whether `pling-v1-zsync` can use a stable unauthenticated product lookup API or should remain refused until one is documented (2026-12-20): remain refused until a stable unauthenticated product lookup API is documented, with the stable reason `pling-v1-zsync has no documented stable unauthenticated product lookup API`, no network request, and a mock-client test.
* [x] decide whether extract-and-run persistence belongs in the launcher `Exec` (with an environment assignment), in the manifest only, or both, and how it interacts with `run --extract-and-run` (2026-12-20): persist it in both the manifest (`extract_and_run=true`) and the launcher `Exec` (`env APPIMAGE_EXTRACT_AND_RUN=1`), keep it across `refresh` and update re-renders, turn it off by re-installing without the flag, and leave `run --extract-and-run` a one-off override that changes no record.
* [x] decide whether AppDir conformance findings should stay warnings or block installation by default, and whether `plan` or only `audit` reports them (2026-12-20): keep them as warnings that never refuse a readable AppImage, and report them in `appimage-inspect`, `plan`/`explain`, and `audit`.
* [x] decide how deep `zisofs` decompression may grow a payload file relative to `MAX_FILE_SIZE`, and whether oversized expansion is refused before allocation (2026-12-20): bound the declared uncompressed size to `MAX_FILE_SIZE` (64 MiB), refuse a larger declaration before allocating the output buffer, and validate the pointer table before expansion.

* [x] decide whether update rollback keeps one `.previous` generation or several named generations, and whether `--no-backup` disables rollback (2026-12-20): keep one `<name>.previous` generation per updated file, remove the superseded copy on the next update, and let `--no-backup` remove the previous file and disable rollback.
* [x] make the `install` target depend on `build` (2026-12-19): `scripts/program-install.sh` copies whatever is in `dataflow.out/build/`, so `make install` after a source change installs the previous binary and reports the previous version unless `make build` ran first.
* [x] decide how long to keep the replaced file (2026-12-19): leave it in place as `<name>.previous`; disk space is cheap, and no retention rule or UI/CLI change is wanted.
* [x] use a zsync client for updates when one is installed (2026-12-19): `zsync` or `zsync2` fetches a delta into the temporary file when present, the full download remains when it is absent or fails, and the result is verified the same way.
