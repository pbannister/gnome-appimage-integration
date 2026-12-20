# README for documents

Documents this project writes for human readers live here.

The inherited documents that explain the shared rules arrive with the pinned
bundle in `common.in/documents/`, which is not version-controlled.
Their index is `common.in/documents/README.md`; run `make rules` or `make test`
once on a fresh checkout to unpack it.

The LLM does not read these files as instructions.

## Index

These filenames are canonical.
Do not rename or duplicate one without an explicit task.

- `06-project-pages.md` — the project-pages summary, customized for this project below `## How this project does it`.
- `07-appimage-format.md` — the AppImage specification, payload offset algorithm, zisofs extents, AppDir top-level members, and SquashFS superblock.
- `08-desktop-entry-format.md` — the `*.desktop` format: groups, keys, values, locales, actions, and `Exec`.
- `09-desktop-file-search-paths.md` — where GNOME looks for `*.desktop` files, and the observed host values.
- `10-appimage-desktop-integration.md` — best practice for using and integrating an AppImage, and what integration writes.
- `11-desktop-entry-parameters.md` — every desktop entry parameter, what it does, and how to inspect it.
- `12-desktop-loading-and-provenance.md` — how to discover where applications, icons, and parameters are loaded from.
- `13-sandboxing-appimages.md` — running an AppImage under isolation: firejail, `systemd-run`, `nspawn`, and `bwrap` assessed against what a launcher needs.

When you add a document, add it here.
