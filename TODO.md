# TODO

## Pending

* [ ] refuse an ambiguous running window class: when an AppImage reports more than one distinct class, `--wm-class-from-window` exits non-zero with every candidate named instead of picking one, and automatic class reading leaves the embedded class alone, with a test in `tests/94-window-class.sh` (2026-12-23).
* [ ] report failure to remove pre-rename handler files: `handler install` exits non-zero and names a legacy file it could not inspect or remove instead of claiming the migration succeeded, with a test in `tests/91-handler-mime-definition.sh` (2026-12-23).

* [x] choose a running window class before Fix window class: when more than one class is reported, Status offers a choice list and writes the selected class as StartupWMClass, with a driven test in `tests/95-activator-ui.sh` (2026-12-23).
* [x] offer Update in the zenity handler fallback: when the AppImage carries usable update information, the fallback lists Update between Inspect and Cancel and runs the verified update, with a test in `tests/97-update-check.sh` (2026-12-23).

* [x] forward arguments through `run --detached`: `appimage-integrate run --detached <AppImage> [args]` passes its arguments and explicit extract-and-run choice to the AppImage, with a test in `tests/70-integration-sandbox.sh` (2026-12-23).
* [x] report `explain` failures in the exit status: human-readable `explain` exits non-zero when the AppImage cannot be read or the plan is refused, matching `explain --json`, with a test in `tests/70-integration-sandbox.sh` (2026-12-23).
* [x] point `audit --check` at `update`: an available update recommends `appimage-integrate update` and uses the same status sentence as `update --check`, with a test in `tests/97-update-check.sh` (2026-12-23).

* [x] refresh running window-class status after Inspect finishes: when an Inspect report completes, the activator re-reads the running application and updates Status so a started application is noticed without changing focus, with a driven test in `tests/95-activator-ui.sh` (2026-12-22).
* [x] explain remaining advisory omissions in About: plan explanations cover ambiguous root desktop entries and AppStream metadata with no component or a mismatched launchable, shown on the About tab, with tests in `tests/72-appstream-metadata.sh` and `tests/75-appdir-conformance.sh` (2026-12-22).
* [x] break overlong words in About explanatory paragraphs: the prose wrapper splits an unbroken token that exceeds 66 characters instead of allowing a line longer than the measure, with a test in `tests/95-activator-ui.sh` (2026-12-22).
* [x] report every running window class in Status: when more than one window or process reports a class, Status lists all candidates and the match check accounts for each, with a driven test in `tests/95-activator-ui.sh` (2026-12-22).

* [x] verify programs installed by the source build: `scripts/install.sh` refuses when `scripts/program-install.sh` leaves any of the three required tools missing from `$PREFIX/bin`, with a test in `tests/03-release-install.sh` (2026-12-22).
* [x] detect nested unlisted directories on the rules import fast path: `scripts/rules-import.sh` checks every directory under `common.in/`, not only top-level ones, so an unlisted nested directory triggers reimport, with a test in `tests/08-rules-import-archive.sh` (2026-12-22).
* [x] refuse colliding page names in `site-condense.sh`: two markdown files that flatten to the same output path fail with an error instead of one overwriting the other, with a test in `tests/01-site-condense.sh` (2026-12-22).

* [x] reject path components in offered AppImage names: `is_usable_offered_name` refuses a zsync or release `Filename` containing `/` or `\` instead of checking only its basename, with a test in `tests/97-update-check.sh` (2026-12-22).
* [x] ignore a relative `TMPDIR` for the corpus sandbox: `scripts/lib/corpus-paths.sh` uses `/tmp/appimage-corpus-sandbox` when `TMPDIR` is not absolute, with a test in `tests/07-corpus-run.sh` (2026-12-22).
* [x] detect extra directories on the rules import fast path: `scripts/rules-import.sh` treats `common.in/` as stale when it holds an unlisted top-level directory, with a test in `tests/08-rules-import-archive.sh` (2026-12-22).

* [x] require absolute icon paths to be regular files: `icon_theme_locator_lookup` does not report a directory as a found icon, with a unit test in `tests/icon_theme_locator_test.cpp` (2026-12-21).
* [x] detect extra files on the rules import fast path: `scripts/rules-import.sh` treats `common.in/` as stale when it holds unlisted files, so an import removes them, with a test in `tests/08-rules-import-archive.sh` (2026-12-21).
* [x] sweep dangling record and backup symlinks during reset: `scripts/live-state-reset.sh` includes symlinks in its record and backup sweeps, with a test in `tests/06-live-state.sh` (2026-12-21).

* [x] clean up `site-build.sh` temporary files on failure: page content temporary files live in one removable directory removed by an exit trap, with a failing-`awk` test in `tests/01-site-build.sh` (2026-12-21).
* [x] keep a dry-run reset from creating the corpus directory: `scripts/live-state-reset.sh` keeps its sweep list in a temporary file outside the corpus and cleans it up, with a dry-run test in `tests/06-live-state.sh` (2026-12-21).
* [x] report xdg-mime query failures during handler install: `handler install` refuses when it cannot read the current default for a MIME type before recording previous defaults, with a fake-tool test in `tests/91-handler-mime-definition.sh` (2026-12-21).

* [x] escape the home prefix in `site-condense.sh`: the app-images page replaces `$HOME` without treating it as a `sed` expression, with a test using a home path containing `|` in `tests/01-site-condense.sh` (2026-12-21).
* [x] validate the source archive layout before building: `scripts/install.sh` requires exactly one top-level project directory containing `scripts/program-build.sh` and `scripts/program-install.sh`, with a test in `tests/03-release-install.sh` (2026-12-21).
* [x] make local corpus copies executable: `scripts/corpus-fetch.sh` installs local sources and `~/Applications` seeds through a temporary file with mode 755 like downloads, with a mode test in `tests/07-corpus-fetch.sh` (2026-12-21).

* [x] clean up `site-condense.sh` temporary files on failure: temporary lists and pages live in one removable directory and an exit trap deletes them when a page cannot be written, with a test in `tests/01-site-condense.sh` (2026-12-21).
* [x] reject oversized extended ELF section counts: `appimage_reader_read` refuses an extended section count above the limit before narrowing it to 32 bits, with a unit test in `tests/appimage_reader_test.cpp` (2026-12-21).
* [x] stop `desktop_exec_program` at tabs as well as spaces: the Exec first-token parser handles both separators with a unit test in `tests/desktop_entry_reader_test.cpp` (2026-12-21).

* [x] make tarball safety checks fail closed: `scripts/install.sh` checks archive paths and member types with a required `awk` instead of `grep`, so a missing helper cannot skip path validation, with a restricted-`PATH` test in `tests/03-release-install.sh` (2026-12-21).
* [x] install icons atomically: `scripts/program-install.sh` copies every icon through a temporary file and rename with cleanup on failure instead of writing in place, with a failing-`mv` test in `tests/03-program-install.sh` (2026-12-21).
* [x] read the snapshot name from `[Desktop Entry]`: `scripts/live-state-snapshot.sh` takes `Name=` from the main group rather than an earlier action group, with a fixture test in `tests/06-live-state.sh` (2026-12-21).

* [x] report missing handler MIME backup on uninstall: `handler uninstall` refuses when a recorded backup for an existing MIME definition is missing or cannot be inspected instead of leaving this tool's definition in place, with a test in `tests/91-handler-mime-definition.sh` (2026-12-21).
* [x] require the release tarball's products before extracting: `scripts/install.sh` refuses a tarball that lacks `bin/appimage-inspect`, `bin/desktop-inspect`, or `bin/appimage-integrate` before writing anything, with a test in `tests/03-release-install.sh` (2026-12-21).
* [x] remove dangling integration symlinks during reset: `scripts/live-state-reset.sh` treats symlinks matching its MIME-definition and icon namespaces as sweepable and removes them even when their target is missing, with a test in `tests/06-live-state.sh` (2026-12-21).

* [x] bound captured helper stdout: `capture_command_stdout` stops and kills a command after 1 MiB and retries `EINTR`, so a huge `gh auth token` answer cannot be read into memory or hang, with a test in `tests/97-update-check.sh` (2026-12-21).
* [x] verify rule-file digests on the import fast path: `scripts/rules-import.sh` checks each file listed in `MANIFEST.sha256` before deciding `common.in/` is current, with a test in `tests/08-rules-import-archive.sh` (2026-12-21).
* [x] report xdg-mime default failures: `handler install` and `handler uninstall` fail and report when `xdg-mime default` cannot set the handler or restore a previous default, with a fake-tool test in `tests/91-handler-mime-definition.sh` (2026-12-21).

* [x] report handler icon install failures: `handler install` refuses when it cannot create the icon directories or copy the SVG, raster, or MIME-named icons instead of silently installing a handler with no icon, with a test in `tests/91-handler-mime-definition.sh` (2026-12-21).
* [x] verify restored launcher fields only in `[Desktop Entry]`: `scripts/live-state-restore.sh` checks `Name=`, `Icon=`, and `StartupWMClass=` in the main group instead of anywhere in the file, with a fake-tool test in `tests/06-live-state.sh` (2026-12-21).
* [x] substitute site state placeholders in one pass: `scripts/site-build.sh` treats substituted values as literal text rather than re-expanding placeholders that happen to appear in them, with a test in `tests/01-site-build.sh` (2026-12-21).

* [x] report handler MIME write failures: `handler install` refuses when it cannot inspect, create, or rewrite the AppImage MIME definition instead of silently reporting success, with a test in `tests/91-handler-mime-definition.sh` (2026-12-21).
* [x] report install backup failures: `appimage_integrator_install` refuses when it cannot create the backup directory or move a retired manifest aside before an in-place upgrade, leaving the existing record and launcher unchanged, with a test in `tests/79-uninstall-failure.sh` (2026-12-21).
* [x] discard wrong-size local corpus copies: `scripts/corpus-fetch.sh` fails and does not record a `local:` source whose size differs from the list, with a test in `tests/07-corpus-fetch.sh` (2026-12-21).

* [x] report AppStream backup failures during install: `appimage_integrator_install` refuses when it cannot create or fill the backup for an existing AppStream file instead of overwriting it without a copy, with a test in `tests/72-appstream-metadata.sh` (2026-12-21).
* [x] keep same-second restore points: `scripts/live-state-snapshot.sh` gives a new restore point a numeric suffix instead of overwriting the one written in the same second, with a fake-clock test in `tests/06-live-state.sh` (2026-12-21).
* [x] match the exact tarball basename in `SHA256SUMS`: `scripts/install.sh` accepts a digest for `dir/<asset>` or `./<asset>` but ignores a decoy line whose path merely contains the asset name, with a test in `tests/03-release-install.sh` (2026-12-21).

* [x] force-stop tools that ignore SIGTERM after the output bound: the activator, signature check, and HTTP capture helpers kill the child with SIGKILL so they cannot hang in `waitpid`, with tests in `tests/95-activator-ui.sh`, `tests/92-appimage-signature.sh`, and `tests/97-update-check.sh` (2026-12-21).
* [x] report uninstall restore failures: `appimage_integrator_uninstall` stops with an error when AppStream metadata, a displaced launcher, or a retired record cannot be restored, with a test in `tests/79-uninstall-failure.sh` (2026-12-21).
* [x] avoid writing activator state in the current directory: the activator keeps no `ui.json` and creates no state directory when neither `XDG_DATA_HOME` nor `HOME` is absolute, with a test in `tests/95-activator-ui.sh` (2026-12-21).

* [x] discard wrong-size corpus downloads: `scripts/corpus-fetch.sh` fails and removes a downloaded file whose size differs from the list instead of recording it as fetched, with a test in `tests/07-corpus-fetch.sh` (2026-12-21).
* [x] report handler uninstall removal failures: `handler uninstall` stops and returns an error when a recorded handler icon, MIME definition, handler entry, or record cannot be removed or restored, with a test in `tests/91-handler-mime-definition.sh` (2026-12-21).
* [x] validate the source archive before extraction: the build-from-source fallback in `scripts/install.sh` refuses unsafe paths and non-regular members before unpacking the source archive, with a test in `tests/03-release-install.sh` (2026-12-21).

* [x] reject non-regular members in the rules bundle archive: `scripts/rules-import.sh` lists verbose member types and refuses symlinks and other special entries, with a test in `tests/08-rules-import-archive.sh` (2026-12-21).
* [x] verify only the launcher's Exec line during live-state restore: `live-state-restore.sh` checks that the `[Desktop Entry]` `Exec=` names the AppImage instead of matching the path anywhere in the file, with a fake-tool test in `tests/06-live-state.sh` (2026-12-21).
* [x] match AppStream tag boundaries: `appstream_element_text` does not treat `<identity>` as `<id>` or `<launchables>` as `<launchable>`, with a test fixture in `tests/72-appstream-metadata.sh` (2026-12-21).

* [x] report uninstall removal failures: `appimage_integrator_uninstall` stops and returns an error when a recorded launcher, icon, MIME file, AppImage, or manifest cannot be removed instead of reporting success, with a test in `tests/79-uninstall-failure.sh` (2026-12-21).
* [x] escape index links in `site-condense.sh`: the records, documents, and prompts index escapes `href` values as HTML attributes, with a filename containing `&` in `tests/01-site-condense.sh` (2026-12-21).
* [x] reject non-regular members in the installer tarball: `scripts/install.sh` lists verbose member types and refuses symlinks, hardlinks, devices, and other special members, with a test in `tests/03-release-install.sh` (2026-12-21).

* [x] tolerate a corrupt build counter in `version-generate.sh`: non-numeric or empty counter content resets to zero instead of making the arithmetic fail, with a test in `tests/16-version-generate.sh` (2026-12-21).
* [x] report handler MIME backup failures: `handler install` refuses when it cannot create the backup directory or save an existing MIME definition before rewriting it, with a test in `tests/91-handler-mime-definition.sh` (2026-12-21).

* [x] validate zsync MTime weekdays: a date whose weekday does not match its calendar date is rejected as unparseable, with a test in `tests/97-update-check.sh` (2026-12-21).
* [x] bound activator tool output: `run_tool` stops and kills the tool after 16 MiB and reports that it produced too much output, with a driven test in `tests/95-activator-ui.sh` (2026-12-21).

* [x] ignore relative cache and temporary directories: relative `XDG_CACHE_HOME`, `XDG_RUNTIME_DIR`, and `TMPDIR` values fall back to the documented `$HOME/.cache` or `/tmp` defaults instead of writing in the current directory, with tests in `tests/97-update-check.sh` and `tests/92-appimage-signature.sh` (2026-12-21).
* [x] report handler state write failures: `handler install` refuses when the state directory cannot be created or the handler manifest cannot be written instead of reporting success, with a test in `tests/91-handler-mime-definition.sh` (2026-12-21).
* [x] reject `.` and `..` GitHub update fields: a `gh-releases-zsync` owner, repository, or tag that is a dot component is refused as unusable, with tests in `tests/appimage_update_information_test.cpp` (2026-12-21).

* [x] bound JSON nesting depth: deeply nested arrays or objects are rejected by the parser instead of recursing without limit, with a test in `tests/json_reader_test.cpp` (2026-12-21).
* [x] bound SquashFS table reads: table block counts are checked against the image size before allocating or reading, and offset arithmetic is overflow-safe, with a malformed superblock test in `tests/40-squashfs-payload-reader.sh` (2026-12-21).
* [x] validate zsync URLs: a zsync URL with an empty host or whitespace/control characters is refused as unusable, with tests in `tests/appimage_update_information_test.cpp` (2026-12-21).

* [x] ignore relative XDG base directories: the locators, integrator, and activator fall back to the documented `$HOME` defaults when `XDG_DATA_HOME` or `XDG_CONFIG_HOME` is relative, and an explicit install directory must be absolute, with unit tests and `tests/81-relative-xdg.sh` (2026-12-21).
* [x] bound SquashFS symlink targets: a symlink inode declaring a target larger than 64 KiB is refused before allocating storage, with a malformed-image test in `tests/40-squashfs-payload-reader.sh` (2026-12-21).
* [x] write restored transaction snapshots atomically: `restore_file_snapshots` writes through a temporary file, restores the captured mode before rename, and reports failures, with coverage in `tests/99-update-apply.sh` (2026-12-21).

* [x] fix audit icon size parsing overflow: a directory name like `99999999999999999999x48` is classified through a bounded digit check instead of `std::stoi`, so audit keeps reporting every finding, with a test in `tests/70-integration-sandbox.sh` (2026-12-21).
* [x] clean up program-install temporary files on failure: `scripts/program-install.sh` uses `mktemp` and a trap to remove an interrupted install's temporary binary, with a fake-`mv` failure test in `tests/03-program-install.sh` (2026-12-21).
* [x] resolve ISO 9660 symlink paths with `.` and `..` components: `resolve_path` tracks parent directories instead of failing on a component the directory listing omits, with the type 1 payload test using a symlink target that contains `..` (2026-12-21).

* [x] reject icon theme path traversal: theme names from `Inherits` and directory entries from `Directories` must stay inside the icons directory, with unit tests in `tests/icon_theme_locator_test.cpp` (2026-12-21).
* [x] reject unusable offered file names: a transport filename that is `.`, `..`, empty, or contains a control character is refused instead of used for the update destination, with a test in `tests/97-update-check.sh` (2026-12-21).
* [x] validate desktop entry locale suffixes: a localized key with a locale containing whitespace or path punctuation is rejected by the reader, with tests in `tests/desktop_entry_reader_test.cpp` (2026-12-21).
* [x] bound gpg output during signature checks: `capture_process` stops and kills gpg after 1 MiB and reports that it produced too much output, with a fake-gpg test in `tests/92-appimage-signature.sh` (2026-12-21).

* [x] stop double-escaping live-state values: `site-state-fetch.sh` sanitizes home paths but leaves HTML escaping to `site-build.sh`, and `tests/01-site-state-fetch.sh` checks the fetched value renders once in the built page (2026-12-21).
* [x] harden rules import: `scripts/rules-import.sh` restricts curl to HTTP(S) and lists the bundle archive before extraction to reject unsafe member paths, with a test in `tests/08-rules-import-archive.sh` (2026-12-21).
* [x] fail on unreadable transaction snapshots: `snapshot_file` reports a read failure instead of recording empty content, so an update or rollback stops before writing and cannot restore a launcher or manifest as empty, with a test in `tests/99-update-apply.sh` (2026-12-21).

* [x] validate zsync `MTime:` dates strictly: a date that normalizes to another day (such as `32 Jan`) is rejected instead of accepted as a valid timestamp, with `tests/97-update-check.sh` covering it (2026-12-21).
* [x] bound ELF section header parsing: section header entries smaller than the ELF class requires, offsets and counts that overflow or pass the file end, and oversized section name tables are rejected before allocation, with tests in `tests/appimage_reader_test.cpp` (2026-12-21).
* [x] bound corpus downloads: `scripts/corpus-fetch.sh` passes curl the HTTP(S) protocol allowlist and `--max-filesize` for the list's size, with a fake-curl test in `tests/07-corpus-fetch.sh` (2026-12-21).
* [x] restrict installer download protocols: `scripts/install.sh` passes curl `--proto =http,https` and `--proto-redir =http,https`, with a logging wrapper test in `tests/03-release-install.sh` (2026-12-21).

* [x] reject unsafe desktop IDs in the MIME association reader: an ID with a path separator, control character, or `..` component is not resolved under an applications directory, and `tests/mime_association_reader_test.cpp` covers the escape (2026-12-21).
* [x] finish atomic writes for handler files and activator state: the handler entry, MIME definition, manifest, and `ui.json` are written through `mkstemp` temporaries preserving mode, with checks in `tests/91-handler-mime-definition.sh` and `tests/95-activator-ui.sh` (2026-12-21).
* [x] trust only an absolute `HOME` when locating the installed tool: `tool_path` skips an empty or relative `HOME` instead of resolving `.local/bin/appimage-integrate` in the current directory, falls back to its own executable, and `explain --json` uses the same path as install; `tests/79-tool-path.sh` covers relative and absolute homes (2026-12-21).
* [x] clamp remembered window geometry before integer conversion: huge finite numbers from `ui.json` are bounded before `static_cast<int>` and written back clamped, covered in `tests/95-activator-ui.sh` (2026-12-21).
* [x] handle filenames with spaces in `site-condense.sh` trees: the prompt, document, and record loops read `find` output line by line instead of word-splitting, with a spaced filename in `tests/01-site-condense.sh` (2026-12-21).

* [x] harden temporary files for signature verification and zenity reports: an empty `XDG_RUNTIME_DIR` is treated as unset, the directory falls back to `TMPDIR` then `/tmp`, and all bytes are written handling partial writes and `EINTR`, with `tests/92-appimage-signature.sh` covering an empty `XDG_RUNTIME_DIR` and cleanup (2026-12-21).
* [x] reject malformed and non-finite JSON numbers: the parser requires JSON number grammar, rejects leading zeros, empty fractions or exponents, and overflow to infinity, the writer emits `null` for a non-finite number, and `tests/json_reader_test.cpp` covers the bad shapes (2026-12-21).
* [x] bound update downloads to the announced size: `download_file` passes `--max-filesize` to curl when the transport announced a size, reports a file larger than announced clearly, and `tests/99-update-apply.sh` covers it (2026-12-21).
* [x] handle names with spaces in the live-state reset sweep: `sweep` reads `find` output line by line instead of word-splitting, and `tests/06-live-state.sh` covers a displaced launcher whose name has a space (2026-12-21).
* [x] write integration files atomically: `write_file_bytes` writes through a `mkstemp` temporary in the same directory, preserving an existing file's mode, and renames it over the target so a failed write cannot truncate a launcher, icon, or manifest; `tests/77-launcher-escaping.sh` checks mode preservation and temporary cleanup (2026-12-21).

* [x] escape desktop entry values when writing launchers: backslashes and control characters in preserved and replacement values are encoded, so an embedded `\n` cannot inject keys into the launcher and localized values round-trip, with `tests/77-launcher-escaping.sh` covering the launcher (2026-12-21).
* [x] reject unsafe path components in CLI overrides and uninstall identifiers: `--desktop-file-name`, `--icon-name`, and identifiers must be single path components with no separators or `..`, so an override cannot escape the applications, icons, or state directory, covered by `tests/78-override-paths.sh` (2026-12-21).
* [x] validate UTF-8 strictly in the desktop entry reader: overlong encodings, UTF-16 surrogates, truncated sequences, and code points above U+10FFFF are rejected, with unit tests for each shape and a valid four-byte sequence in `tests/desktop_entry_reader_test.cpp` (2026-12-21).
* [x] escape live-state values and page titles in `site-build.sh`: substituted state values and titles are HTML-escaped before template insertion, and `tests/01-site-build.sh` covers both (2026-12-21).
* [x] refuse unsafe paths in the installer tarball: the archive is listed before extraction and absolute or parent-relative member names are rejected, with a malicious-tarball test in `tests/03-release-install.sh` (2026-12-21).

* [x] fail closed when the installer has no SHA-256 tool: `scripts/install.sh` refuses an unverified download when neither `sha256sum` nor `shasum` is installed, unless `APPIMAGE_INTEGRATION_SKIP_VERIFY=1` asks for the skip, and `tests/03-release-install.sh` covers both outcomes (2026-12-21).
* [x] include the raster activator icons in the release tarball: `scripts/release-package.sh` copies the `appimage-activator-<size>.png` files into `bin/icons/` and `share/icons/hicolor/<size>x<size>/apps/` as `program-install.sh` and `handler install` expect, and `tests/03-release-install.sh` checks the archive, prefix, and handler theme copies (2026-12-21).
* [x] send the GitHub token only over HTTPS and require HTTPS pagination links: `http_get` and `download_file` attach the bearer token only to `https://` URLs, and a GitHub API next page over plain `http://` is refused, with tests in `tests/97-update-check.sh` and `tests/99-update-apply.sh` (2026-12-21).
* [x] bound the response size of update HTTP checks: `http_get` stops and reports an error when curl produces more than 16 MiB, killing the child, and `tests/97-update-check.sh` covers an oversized response (2026-12-21).
* [x] harden the GitHub cache write and window parse: the cache entry is written through a `mkstemp` temporary file that is `0600` from creation, and `GITHUB_CACHE_SECONDS` is parsed strictly with the default on invalid or overflowing values, covered by `tests/97-update-check.sh` (2026-12-21).
* [x] escape titles and markdown links in `site-condense.sh`: HTML-escape the page title before template substitution and escape quotes in HTML text and attributes, with `tests/01-site-condense.sh` covering headings and fallback-rendered links (2026-12-21).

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
