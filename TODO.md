# TODO

## Pending

* [ ] decide what to do about the version a file name states: `version_of_appimage` reads OrcaSlicer's `…V2.4.2_62a8fff…` as `2.4`, which is what an update check would compare against a release tag.

## Open Questions

* [ ] decide whether `make install` should register the handler the way the release installer now does. `scripts/install.sh` runs `handler install`; `scripts/program-install.sh` does not, so a developer's own desktop keeps whatever handler it had while a released install takes over. Either the two paths agree, or the difference is deliberate and written down.
* [ ] improve the human-oriented documents in `documents/`.
* [ ] read the tool-universe sources in `common.in/documents/02-tool-universe.md`.

## Completed

* [x] make the `install` target depend on `build` (2026-12-19): `scripts/program-install.sh` copies whatever is in `dataflow.out/build/`, so `make install` after a source change installs the previous binary and reports the previous version unless `make build` ran first.
* [x] decide how long to keep the replaced file (2026-12-19): leave it in place as `<name>.previous`; disk space is cheap, and no retention rule or UI/CLI change is wanted.
* [x] use a zsync client for updates when one is installed (2026-12-19): `zsync` or `zsync2` fetches a delta into the temporary file when present, the full download remains when it is absent or fails, and the result is verified the same way.
