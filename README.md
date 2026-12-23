# GNOME AppImage Integration

This project integrates AppImage files into the Gnome desktop.

(Might work for other XDG / FreeDesktop compliant desktops, but this has not been tried.)

Aim was to make using a downloaded AppImage as simple as possible.
A couple of clicks, and you are done.
* The AppImage is *properly* integrated into the GNOME application menu.
* The AppImage is moved into an XDG / FreeDesktop standard comforming directory.

Lots you do not have to do:
* No need to manually move the file out of the `Downloads` directory.
* No need to manually place and edit `*.desktop` files.
* No need to run an specific application (that you might have forgot) to manage an AppImage.
* No arcane knowledge required.

At the same time, the details are available from the interface.
* Select Inspect to read an AppImage's contents and metadata.
* Select Discovered to see the exact command-line equivalent of a graphical action.

Everything the graphical handler does is also available on the command line.
Keep the interface simple and the operation transparent.

**Status: complete** (owner declaration, 2026-09-25). All five phases in `PHASES.md` are done, the project is published as a GitHub release with a one-command install, and the pages are live at <https://labs.bannister.us/projects/gnome-appimage-integration/>. The open items in `TODO.md` are improvements to a finished project rather than planned work.

## Installing

Easy to grab a release off Github with a one script install:

```sh
curl -fsSL https://raw.githubusercontent.com/pbannister/gnome-appimage-integration/master/scripts/install.sh | sh
```

Run the script, and you are done.

The script fetches the release tarball for this machine, checks it against the release's
`SHA256SUMS`, and installs into `$HOME/.local`. `PREFIX` installs elsewhere, `VERSION` pins a
release tag, and where no prebuilt build exists for the machine it builds from the source archive
instead.

It then registers the `*.AppImage` handler, so double-clicking an AppImage opens the AppImage
Activator and AppImage files carry the activator's icon:

```sh
appimage-integrate handler install     # what the installer runs
appimage-integrate handler uninstall   # undo it, restoring the previous handler
```

That step is the one part of the install that changes how the desktop behaves: it rewrites the
user's MIME defaults for the AppImage types, records what they were, and installs a definition of
those types when the machine has none. Set `APPIMAGE_INTEGRATION_NO_HANDLER=1` to install the tools
and register nothing; `handler install` and `handler uninstall` remain available at any time.

`scripts/release-package.sh` makes the assets a release publishes, and `make release-publish` (with
the GitHub CLI authenticated) tags the commit and publishes them.

## Commands

| Command | Purpose |
| ------- | ------- |
| `appimage-inspect <AppImage>` | container facts, payload listing, and the embedded desktop entry |
| `appimage-integrate explain <AppImage>` | a full human-readable report, including what install would write |
| `appimage-integrate plan <AppImage>` | print exactly what integration would write; change nothing |
| `appimage-integrate install <AppImage>` | integrate the AppImage, after confirmation |
| `appimage-integrate install --replace <AppImage>` | replace an existing launcher, backing it up |
| `appimage-integrate install --add <AppImage>` | install alongside an existing launcher |
| `appimage-integrate install --wm-class CLASS <AppImage>` | set the window class the dock matches on |
| `appimage-integrate install --extract-and-run <AppImage>` | persist `APPIMAGE_EXTRACT_AND_RUN=1` in the launcher and manifest |
| `appimage-inspect --update-url <AppImage>` | resolve the update information into the URL and asset pattern it names |
| `appimage-integrate windows` | list running AppImages and the window class each one reports |
| `appimage-integrate install --wm-class-from-window <AppImage>` | read that class from the running application |
| `appimage-integrate install --name NAME <AppImage>` | set `Name=` in the launcher, for example to carry a version |
| `appimage-integrate install --install-dir DIR <AppImage>` | use another managed directory |
| `appimage-integrate migrate <launcher>` | adopt a launcher another tool wrote for an AppImage |
| `appimage-integrate uninstall --identifier ID` | reverse one integration, restoring any replaced launcher |
| `appimage-integrate list` | list AppImages integrated by this tool, marking any whose file is gone |
| `appimage-integrate refresh` | rewrite every recorded launcher from its embedded entry, keeping names, ids, icons and window classes |
| `appimage-integrate refresh --dry-run` | show what refresh would rewrite, and change nothing |
| `appimage-integrate run <AppImage> [args]` | run once, forwarding arguments |
| `appimage-integrate run --detached <AppImage>` | start in a new session and report the process id |
| `appimage-integrate update --check <AppImage>` | ask the embedded update information whether a newer build exists |
| `appimage-integrate update --check --all` | do that for every AppImage this tool integrated |
| `appimage-integrate update <AppImage>` | replace the file with what the transport offers, after verifying the download |
| `appimage-integrate update --all --yes` | do that for every recorded AppImage that has an update waiting |
| `appimage-integrate update --force <AppImage>` | take the offered file when no version can be compared |
| `appimage-integrate update --no-backup <AppImage>` | remove the replaced file instead of keeping it as `<name>.previous` |
| `appimage-integrate update --rollback <AppImage>` | restore the file, launchers, and records an update replaced |
| `appimage-integrate audit [--check]` | report every integration inconsistency on this desktop, and with `--check` which AppImages have an update waiting |
| `appimage-integrate install --ignore-signature <AppImage>` | integrate although `.sha256_sig` does not match the payload |

An AppImage whose `.sha256_sig` section holds a digest or a signature is checked: the digest covers the file with that section zeroed. `explain`, `plan`, `appimage-inspect` and `install` report the result, a mismatch refuses the install unless `--ignore-signature` is given, and the activator shows it in Status.

`run` reads the ELF header before it starts anything. An AppImage built for another machine, or with the other byte order, is refused with both machine names, and the activator disables Integrate, Run once, and Run now; a 32-bit build on a 64-bit machine of the same family is allowed with a note, because the kernel may carry 32-bit support. `appimage-inspect`, `explain`, and `plan` report the same verdict.

AppDir conformance is reported as advisory findings rather than a refusal: `appimage-inspect` prints `conformance:` lines and a JSON `conformance` array, while `plan`, `explain`, and `audit` report the findings as warnings. They list a missing, non-executable, or non-file `/AppRun`; a missing, ambiguous, unreadable, non-file, or malformed root `*.desktop` entry; and a missing, non-file, or unreadable `/.DirIcon`, or one whose image is not a PNG of the 256x256 the AppDir specification suggests. A readable AppImage is still inspected, planned, installed, and audited when any of these holds.

`refresh` is for launchers written by an older version of this tool: it re-renders each one from the AppImage's embedded entry, so new keys appear in one command, and preserves what the embedded entry does not carry (the `Name=` you chose, the desktop id, the icon name, the window class, and the launcher's own record). `--wm-class CLASS` uses that class for every launcher it rewrites; `--wm-class-from-window` reads the class from each running application instead. A recorded AppImage that is no longer at its path is named and skipped, and makes the command exit non-zero.

`install --extract-and-run` records the mode in the manifest as `extract_and_run=true` and writes the launcher `Exec` as `env APPIMAGE_EXTRACT_AND_RUN=1 <AppImage> ...`, which works without a shell because `env` is the program. `refresh` and update re-renders keep the mode from the record, re-installing without the flag turns it off, and `--extract-and-run` on `run` remains a one-off override that does not change an installed record.

`update --check` reads the AppImage's `.upd_info` section and asks the transport it names what it has, then compares that with the installed version: `gh-releases-zsync` through the GitHub API (release, prerelease or a specific tag, with the asset matched by the specification's file-name pattern; for `latest-pre` and `latest-all` a release without the named asset is passed over for the next release that has it), and `zsync` by reading the `Filename:` header of the zsync file. It downloads nothing. A value that is absent, not a transport the specification defines (Cura's `guess` is an `appimagetool` option), or one this tool cannot follow (`bintray-zsync`) is reported as such, and makes the command exit non-zero. A `zsync` value naming a plain `http://` URL — or whose `.zsync` `URL:` header redirects the download to plain `http://` — is reported as a warning — the check and the download are not encrypted — in the CLI text and JSON reports and in the activator UI, and is never refused for it. A URL outside `http`/`https` — a `file://` target, say — is refused, curl redirects stay on `http`/`https`, and a GitHub pagination link is followed only on GitHub hosts. `pling-v1-zsync` is refused with the stable reason `pling-v1-zsync has no documented stable unauthenticated product lookup API`, and no request is made. `appimage-inspect --update-url` resolves the same field offline, so the pipe-separated string can be read without a network.

`update` without `--check` downloads the file the transport offers under its own name, beside the file it replaces. It downloads to `<name>.part`, verifies the download, and only then does anything: the new file becomes the managed one, every launcher and record that ran the old file is re-rendered against it (desktop id, icon, `Name=` and window class kept), and the old file is kept as `<name>.previous` unless `--no-backup` is given. The window's **Update** button and the launcher's **Update** item do the same thing, and the window switches to the new file when the download finishes. Both the check and the download run asynchronously with a progress bar; Cancel stops the whole process group, Close is guarded while work is in flight, and a failed or cancelled attempt offers **Retry**. When there is nothing newer to take, Status says so in bold — *You already are using the latest version.* — and the Update button is disabled. The check result shows both versions, installed and latest, side by side, and the release notes when the transport supplies them. If the offered file is already beside the installed one — an AppImage downloaded by hand, or a build integrated earlier — it is verified and used, and nothing is downloaded. Verification compares the release's published `<asset>-SHA256.txt` when there is one and always checks the downloaded file's own `.sha256_sig`; a mismatch refuses the update and leaves the working file untouched. A download with nothing published to check against is reported as exactly that. `--force` takes the offered file when the check cannot show it is newer (a zsync file names no version), and `--dry-run` prints the download URL and size without fetching anything. A GitHub release's notes ride along in the report: the text prints the first twenty lines of the release body, and `--json` carries the whole body as `latest_release_notes`. GitHub API answers are cached under `$XDG_CACHE_HOME`: a fresh answer (a quarter of an hour, `GITHUB_CACHE_SECONDS` overrides the window) answers without a request, and a stale one revalidates with `If-None-Match`, so repeated checks cost the API little and never re-download an unchanged release list. GitHub requests authenticate with `GITHUB_TOKEN`, then `GH_TOKEN`, then `gh auth token` when `gh` is installed and exits zero; invalid values containing whitespace or control characters are ignored, the token is sent only to `https://` requests via a temporary mode-`0600` config file rather than command-line arguments, and it is never printed in reports. A GitHub API pagination link is followed only on a GitHub host over HTTPS.

Replacement is transactional: if a launcher or record cannot be written, the previous file, every launcher, and every record are restored and the download is removed.
`update --rollback <AppImage>` restores the preceding file, launchers, and records from the single kept `<name>.previous` generation; a later update removes the superseded copy, and `--no-backup` removes the file so there is nothing to roll back.

The launcher each integration writes carries **AppImage Activator**, which opens the graphical activator on that file, and **Remove this AppImage**. It also carries **Update**, which opens the activator as if its Update button had been clicked — but only when the AppImage carries usable update information. GNOME Shell also adds its own **App Details** item, which opens GNOME Software; that item belongs to the shell and cannot be suppressed from a desktop entry.

| Command | Purpose |
| --- | --- |
| `appimage-integrate handler status\|install\|uninstall` | manage the `*.AppImage` handler (the AppImage Activator) |
| `appimage-integrate handle <AppImage>` | the handler entry point: a GTK dialog, or the zenity fallback |
| `desktop-inspect <file.desktop>` | print one desktop entry |
| `desktop-inspect --explain ID` | show which file wins an identifier and what it masks |
| `desktop-inspect --icon NAME [--theme T] [--why]` | show where an icon resolves from |
| `desktop-inspect --mime TYPE [--why]` | show which application opens a type, and from where |

## Top-Level Map

- `README.md` is the project overview.
- `TODO.md` tracks pending and completed project tasks.
- `PHASES.md` records the current phase and its milestones.
- `prompts/` contains this project's own rules: local rule files, glossary terms, features, tasks, and episode work orders.
- `common.in/` contains the imported shared-rules bundle (`rules.lock` pins it; gitignored except `.gitkeep`).
- `guidance.in/` contains the imported writing-guidance bundle (`guidance.lock` pins it; gitignored except `.gitkeep`).
- `documents/` contains human-consumption documents: the interaction pattern, worked examples, tool notes, and the format research.
- `records/` contains version-controlled outcome, incident, and handoff records.
- `tools/` contains tool-specific rules.
- `tools/aider-rules.md` is used only with Aider.
- `sources/` contains the C++ readers and command-line tools.
- `scripts/` contains project scripts.
- `tests/` contains tests and validation code.
- `dataflow.in/` contains input data, including sample desktop entry files.
- `dataflow.out/` contains generated data output and the build tree (not version-controlled).
- `logs/` contains generated logs (not version-controlled).
- `site.in/` contains static-site input.
- `site.out/` contains generated static-site output (not version-controlled).
- `Makefile` drives the build (`make build`), the tests (`make test`), the pages (`make site`), and cleanup (`make clean`).

## Building and Testing

- `make build` configures and compiles the readers and command-line tools into `dataflow.out/build/`.
- `make install` installs `appimage-inspect`, `desktop-inspect`, and `appimage-integrate` (plus `appimage-activator` and its icons when built) into `$HOME/.local/bin` (`PREFIX` overrides). Unlike `scripts/install.sh`, it deliberately does **not** run `appimage-integrate handler install`, so installing from source leaves the desktop's existing `*.AppImage` handler alone until you register it explicitly.
- `make test` runs every test in `tests/` and writes a timestamped log to `logs/`.
- `make site` builds the published page set, then runs the sanitization gate over `site.out/` (`make check` runs the gate alone).
- `make release` builds the release assets into `dataflow.out/release/`.
- `make release-publish` tags the commit and publishes a GitHub release (needs `gh`, authenticated).
- `make clean` removes generated output.

The C++ build uses CMake with the highest warning level and treats warnings as errors.

## Source Layout

- `sources/appimage/` contains the AppImage container reader and the SquashFS and ISO 9660 payload readers.
- `sources/desktop/` contains the desktop entry reader, the desktop entry locator, the icon theme locator, and the MIME association reader.
- `sources/integration/` contains the plan, install, uninstall, and audit engine.
- `sources/tools/` contains the command-line front ends and `appimage_activator_ui.cpp`, the GTK4 activator program.
- `sources/json/` contains the minimal JSON value the activator reads `explain --json` and its geometry file with.
- `sources/version/` contains the build-time version reporting.
- `sources/CMakeLists.txt` defines the targets; the build tree is written to `dataflow.out/build/`.

The graphical activator is C++ with GTK4. The build needs the GTK4 development files (`libgtk-4-dev` or `gtk4-devel`); without them the activator is not built, and the handler falls back to zenity, and then to printing the equivalent commands.
`appimage-activator --activate ACTION[,ACTION...]` and `--set-name TEXT` drive the window without a person, which is how `tests/95-activator-ui.sh` exercises it under Xvfb; the desktop entry never passes them.
It is a single window: the application name, version, generic name, and comment, then File, Size, Integrate will, and Will install as, then the Name field and the action buttons, then a tabbed panel of three text logs. `Integrate will` and Status both read the tool's mode, so an AppImage that is already complete says `properly integrated` and nothing more to do. **Status** is the page shown first and holds the current state and any decision the window is waiting for; **Discovered** holds the evidence the state was deduced from, plus the raw report whenever Inspect runs, with `This run` and `Error` emphasised because they decide what happens; **Actions** is a timestamped log of every command that changed the system, with its output. Each action raises the page that answers it: Integrate the resulting Status, Inspect the Discovered report, Run once the Actions log. Buttons are ordered by how likely the owner is to use them — Integrate, Run once, Inspect, Close — and the likely one carries the GNOME HIG's suggested-action style (Integrate, then Run now after a successful integration, and Replace existing on the conflict choice).
The handler extracts the application version from `X-AppImage-Version`, then from AppStream metadata, then from the file name.
`handler install` gives the handler its own AppImage Activator icon, installs it into the user icon theme, and names the AppImage MIME types after it — an icon per type in the `mimetypes` context, plus a `generic-icon` in the MIME definition — so AppImage files and the right-click item share one icon. The MIME-named icons are what a modern machine actually uses, because shared-mime-info's own `generic-icon` (`application-x-executable`) wins the merge over the one under `$XDG_DATA_HOME/mime`; the definition is still written so a machine that never had the types gets them, with their globs and magic. `handler uninstall` removes what it added and restores a definition that was already there.
It sets its program name to `appimage-activator` and the entry sets `StartupWMClass=appimage-activator`, so the dock matches the running window to the entry instead of showing a generic icon.
The window's application id is its program name, `appimage-activator`, because no `Gtk.Application` id is set: GTK uses the application id when there is one and the program name otherwise, and GNOME only matches a Wayland window to a launcher whose file name is that same id.
The right-click "Open With" item is named `AppImage Activator`, because `AppImage Handler` is another project's name; `handler install` also removes the pre-rename `appimage-handler` entry, icon, and record, and carries their recorded previous defaults into the new record.
It remembers its size in `$XDG_DATA_HOME/gnome-appimage-integration/ui.json` and honours it on the next run; the remembered position is clamped so the window stays on the screen.
The window is titled and named `AppImage Activator`, and every control (buttons, logs, progress bar, sandbox checkbox, Name field, and About page) carries accessible names and descriptions; the Name field is associated with its label. Escape and Ctrl+Q take the guarded close, keyboard focus follows the suggested action when the buttons are rebuilt, and the Name field takes the focus with the conflict prompt.

## For Human Contributors

Human contributors should begin by reading:

- `common.in/prompts/README.md`
- `guidance.in/checklist/writing-checklist.md`
- `documents/README.md`

The project rules are the pinned shared-rules bundle: `rules.lock` pins the `00-project-rules` bundle version and digests, `scripts/rules-import.sh` unpacks it into `common.in/` (gitignored except `.gitkeep`), and `make test` runs `common.in/scripts/rules-check.sh`, which fails on a missing, edited, or tracked file under `common.in/`, a local file that restates shared text, or a stale deviation anchor. A project customises a shared rule by extending a local file or recording a deviation, never by editing shared text; `common.in/tests/09-prompt-contract.sh` validates the corpus itself.

The writing guidance is the pinned shared-guidance bundle: `guidance.lock` pins the `00-guidance-writing` bundle version and digests, and `scripts/guidance-import.sh` unpacks it into `guidance.in/` (gitignored except `.gitkeep`). `make test` imports it and runs `guidance.in/scripts/guidance-check.sh`, which fails on a missing, edited, or tracked guide file, and `tests/08-guidance-pin.sh` checks the pin.

## For the LLM

The LLM should begin by reading these files in this order (the numeric prefix marks the load order):

1. `common.in/prompts/01-contract.md`
2. `common.in/prompts/02-workflow.md`
3. `common.in/prompts/03-conventions.md`

- These define the interaction rules, workflow, and formatting conventions.
- Use `guidance.in/guidance/` and `guidance.in/checklist/writing-checklist.md` for human-facing prose.
- The LLM must follow the workflow defined in `common.in/prompts/02-workflow.md` for every task.
- This project targets C++, so `common.in/prompts/flavors/02-cpp-conventions.md` applies to source work.

## Project Scope

The project reads two file formats, locates one of them on disk, and integrates AppImages into the desktop.

1. Read an AppImage container: image type, ELF facts, payload offset and size, embedded update information and signature, and the payload — SquashFS for a type 2 image, ISO 9660 with optional zisofs compression for a type 1 image.
2. Read a desktop entry file: groups, keys, values, localized values, lists, escapes, actions, and `Exec` field codes.
3. Locate desktop entry files using the GNOME (GIO) search path built from `$XDG_DATA_HOME` and `$XDG_DATA_DIRS`.
4. Resolve icon names through the freedesktop icon theme, and MIME defaults through `mimeapps.list` and `mimeinfo.cache`, so every loaded fact has a named source.
5. Plan, install, and reverse the integration of one AppImage: managed location, launcher, hicolor icons, and a manifest.
6. Handle a double-clicked `*.AppImage` and manage the registration of that handler.

The project does not modify an AppImage; it moves or copies it, and it never requires root.
`appimage-integrate run` executes the AppImage only when the user asks for it.

## Research Findings

The format research that the readers implement is recorded in `documents/`.

- `documents/07-appimage-format.md` — the AppImage specification, the payload offset algorithm, the SquashFS superblock, zisofs extents, and AppDir top-level members.
- `documents/08-desktop-entry-format.md` — the Desktop Entry Specification version 1.5.
- `documents/09-desktop-file-search-paths.md` — where GNOME looks for `*.desktop` files, with the observed host values.
- `documents/10-appimage-desktop-integration.md` — best practice for using and integrating an AppImage, and what integration writes.
- `documents/11-desktop-entry-parameters.md` — every desktop entry parameter, what it does, and how to inspect it.
- `documents/12-desktop-loading-and-provenance.md` — how to discover where applications, icons, and parameters are loaded from.
- `documents/13-sandboxing-appimages.md` — running an AppImage under isolation, and why the container-shaped answers are the wrong shape for a launcher.

## What Integration Writes, and What It Warns About

`install` writes a launcher, an icon in the hicolor theme, any MIME definitions the payload
carries, and any AppStream metadata it carries, then records all of it in a manifest so
`uninstall` can reverse it.
`explain --json` reports `mode_kind` as the machine-readable action the plan would take and
`provides_icon` as whether the payload supplies an icon file.
The graphical window uses those fields instead of parsing the human-readable mode sentence or
assuming an icon is present from the generated icon name alone.

**AppStream metadata** is what makes an application visible in an application centre. It is
installed to `$XDG_DATA_HOME/metainfo/<id>.xml`, named after the component's `<id>` element
rather than the payload's file name, because AppStream requires it. Two integrations of one
application therefore share one file: uninstall removes it only when no other manifest still
claims it, and a file that belonged to no manifest of ours is copied aside and put back. When the
metadata's `<launchable>` names a launcher this tool did not write, the plan warns, because the
application would be listed in a catalogue and unable to start from it.

**The AppImage specification's conditions against integrating** are detected and reported, never
obeyed:

| Condition | Why it matters here |
| --------- | ------------------- |
| `$XDG_DATA_HOME/appimagekit/no_desktopintegration`, `/usr/share/appimagekit/no_desktopintegration`, or `/etc/appimagekit/no_desktopintegration` exists | this machine has been told not to integrate AppImages |
| an `appimaged` process is running | two integrators will write launchers for the same file |
| `$DESKTOPINTEGRATION` is non-empty | another integration is already in progress in this environment |

Each one is a `warning:` line in `plan`, `explain` and `install`, an entry in the JSON report,
and a warning block at the top of the window. Integrate stays enabled: those conditions exist to
stop unsolicited integration, and a person who clicks Integrate has given the permission the
specification's own section asks for.

## Running an AppImage, and Whether It Can Start

A type-2 AppImage mounts its payload with FUSE, so the launcher works only where that can
happen. `plan`, `explain` and the window report both halves:

- **The runtime's own libraries.** The runtimes built before the static ones load `libfuse.so.2`
  by name, so `readelf -d` shows no dependency on it: the reader looks for the string in the
  runtime's bytes instead. `appimage-inspect` reports it as `fuse-library:`, and 15 of the 29
  corpus images are of that older kind.
- **What the machine provides.** Whether `/dev/fuse` can be opened, whether a `fusermount`
  binary is on `PATH`, and whether a library a runtime names can be loaded. A machine missing
  any of them cannot start the file, and the plan says so, naming the missing piece and
  `APPIMAGE_EXTRACT_AND_RUN=1` as the way round it. `run` already falls back to extracting when
  FUSE is unusable, and now falls back when a runtime's library is missing too.

**Optionally under firejail.** Where firejail is installed the window offers a *Run in
firejail* checkbox, the double-click dialog offers *Integrate under firejail*, and
`install --sandbox firejail` does the same from the command line. The
launcher is written as `firejail --appimage …`, following firejail's documented form, and the
choice is recorded with the integration so `refresh` and `update` keep it. Asking for a sandbox
that is not installed is refused rather than silently dropped, a record whose firejail has since
gone is reported by `audit`, and `install --sandbox none` turns it off again.

## The Window

The Activator shows four panels: **Status** (what the file is, what the tool decided, the run mode the launcher will carry — firejail or extract-and-run — and any warnings the tool reported about it),
**Discovered** (the evidence it decided from), **Actions** (what has been done), and **About**
(the program's name, the project it belongs to, what `appimage-inspect --version` reports, and a
link to the repository).  A driven run reports the tab list, so a test can assert a panel exists rather than
only that something wrote its text.

The version shown is not compiled into the window: the panel runs `appimage-inspect --version`
and shows what it says, because the window and the tool it drives are separate builds and the
inspector's answer is the one a person can check by running the same command.

Inspect runs asynchronously, like the update check and download: the window keeps answering
while the report is generated, a second Inspect click while one is on its way is ignored, and
the driven report says whether one is running.

## Window Placement

A client cannot choose its own position under Wayland, and GNOME's `org.gnome.mutter center-new-windows` is off by default, so the handler opens where the compositor puts it.
The practical choices are:

| Choice | How | Trade-off |
| ------ | --- | --------- |
| Let the compositor place it | do nothing | no control over position |
| Centre every new window | `gsettings set org.gnome.mutter center-new-windows true` | a session-wide setting, not specific to this handler |
| Position it from the client | install `xdotool` and run the handler under XWayland with `GDK_BACKEND=x11` | position and centring then work, at the cost of XWayland |
| Use a window-placement extension | install a GNOME Shell extension that places windows by app id | another component to maintain |
| Anchor it as an overlay | a layer-shell client | GNOME does not implement `wlr-layer-shell`, so this is not available on GNOME |

Position is saved and restored only through the XWayland path; on a Wayland session the handler still remembers and restores the size.
The `.desktop` file is never installed as an icon, and a replaced launcher is backed up rather than deleted.
Every icon write refreshes the icon theme cache with `gtk4-update-icon-cache`, because GTK trusts a cache that is not older than the theme directory and then never rescans it — a stale cache hides every newly installed icon.

A *different* AppImage that wants an identifier this tool already owns is never a silent takeover: `explain` and `plan` name it, and `install` refuses until `--replace` (the displaced launcher is backed up and restored by `uninstall`) or `--add` (the existing launcher, its record, and its icon are kept, and this AppImage is installed alongside as `<id>-2.desktop` with the record `<identifier>-2`) is chosen. `audit` reports any launcher whose record disagrees with the AppImage it actually runs.

## Window Class and Dock Icons

A launcher's `StartupWMClass` is what lets the dock match a running window to its launcher, and only the running application knows the value it really reports.
Under X11 and XWayland the value is the **class** half of the window's `WM_CLASS` pair (the instance and class, such as `code` and `Code`), not the instance half.
Under Wayland GNOME matches on the window application id, which GTK takes from the `Gtk.Application` id when one is set and from the program name otherwise; that id must equal the launcher's desktop file id (its file name without `.desktop`) as well as being named by `StartupWMClass`.
The application itself can therefore make the match reliable: a GTK application can set its `Gtk.Application` id or `g_set_prgname()`, a Qt application can call `QGuiApplication::setDesktopFileName()` and set its application name, and an X11 application can set its `WM_CLASS` class; the AppImage author's embedded desktop entry can then carry the matching `StartupWMClass`, and the launcher keeps it when this tool reads the entry.

Re-running `install` for the same AppImage is harmless: it overwrites its own launcher, icons, and manifest, so it also repairs a faulty install.
The tool obtains the class in this order: an explicit `--wm-class`; a class remembered from an earlier explicit choice in the manifest; the running application's class when it is running, read automatically by `plan`, `explain`, `install`, and the window (from an X11 window's `WM_CLASS` first, otherwise the program name inside the AppImage mount, which is the id GTK falls back to); a class in this tool's previous launcher or a launcher it adopted; and finally the AppImage's embedded `StartupWMClass`.
A missing class is recovered from the manifest, from a conflicting launcher, from one this tool displaced, or from the running application, and the chosen class is recorded in the manifest so later installs keep it.
A class chosen with `--wm-class` is recorded as an explicit override and survives later re-integrations that the embedded entry would otherwise win back.
Warnings and notes are collected at the end of the text report and emphasised on a terminal.

The window helps rather than sending the owner to a command line: if the embedded entry names no class or names one the window may not report, the tool says so, and starting the application and integrating again (or clicking Integrate / Replace existing in the window) reads the running class automatically.
Status notes whether the application is running.
It reports the running application's window class, the expected class, and whether they match.
It offers **Fix window class** when the running window reports a different class, or when no class is expected yet.
Returning focus to the window after starting the application checks again.
The running-application check stops after 5 seconds and reports the last known state. Set `APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS` to a value from 1 to 60 to change that limit; tests use this override.
The About tab carries the explanations for such omissions.
GNOME does not let another program enumerate native Wayland windows, so for an application that is already running and still not identified, the class can be read in Looking Glass (`Alt+F2`, `lg`, Windows tab, `wmclass`); `windows` says so when it finds nothing.
The command line offers the same facts: `windows` lists running AppImages and the class each reports, `install --wm-class-from-window <AppImage>` applies the running class, and `install --wm-class CLASS <AppImage>` sets it by hand.
**OrcaSlicer is the case that catches people**, in both of the ways this goes wrong: the V2.4.2 AppImage names no `StartupWMClass` at all, so nothing matches the `orca-slicer` window to its launcher, and an earlier build named `OrcaSlicer`, which matches nothing either because the class is case-sensitive.
Either way the launcher runs with no icon in the dock — and sometimes the window is grouped under a second, unnamed entry.

```sh
appimage-integrate windows                                          # the class each running AppImage reports
appimage-integrate install --wm-class-from-window OrcaSlicer.AppImage
```

`--wm-class CLASS` sets it from the command line instead — for OrcaSlicer the value is `orca-slicer` — and either way the class is recorded as an explicit override, so later re-integrations keep it.
`install` and `plan` warn when the class they would write is the embedded entry's, and when the embedded entry names none at all, precisely because neither can be checked until the application runs.
Editing the installed `.desktop` file by hand is not durable because the next `install` rewrites it; use the running application's class or `--wm-class`, or the window's Integrate flow while the application is open.

## Project Pages (publishing conventions)

- A project derived from the skeleton publishes the standard page set
  (status, dashboard, condensed todo/prompts/documents) per
  `common.in/prompts/features/02-project-pages.md` and
  `documents/06-project-pages.md`.
- `make site` builds the full set (`scripts/site-build.sh` +
  `scripts/site-condense.sh`).
- Publishing goes through the homelab project (homelab-publish): the project
  registers once via `pages_source` and does not push to the web server
  itself — `make deploy` is retired.

## Canonical Files

The following filenames are canonical and must not be renamed or duplicated without an explicit task:

- `README.md`
- `TODO.md`
- `Makefile`

## License

MIT. See [LICENSE](LICENSE).
