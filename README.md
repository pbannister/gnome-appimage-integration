# Desktop AppImage Integration

This project integrates AppImage files into the desktop.
It supports GNOME and OMarchy (Arch Linux with Hyprland).
It writes only XDG / FreeDesktop standard files, so another compliant desktop can use
the same launcher, icon, MIME, and handler records.

The goal is to integrate a downloaded AppImage in a few steps.
The tool performs the setup for you:
* The AppImage appears in the desktop application menu or launcher.
* The tool moves the AppImage into an XDG / FreeDesktop standard conforming directory.

You do not need to do these tasks:
* Move the file out of the `Downloads` directory by hand.
* Write or edit `*.desktop` files by hand.
* Run a separate manager application for an AppImage.
* Learn command-line tools to finish the setup.

The details remain available from the interface.
* Select Inspect to read an AppImage's contents and metadata.
* Select Discovered to see the exact command-line equivalent of a graphical action.

Everything the graphical handler does is also available on the command line.
The interface stays simple, and the operation stays transparent.

**Status: complete** (owner declaration, 2026-09-25).
All five phases in `PHASES.md` are done.
The project is published as a GitHub release with a one-command install.
The pages are live at <https://labs.bannister.us/projects/gnome-appimage-integration/>.
The open items in `TODO.md` are improvements to a finished project.

## Installing

Install a release from GitHub with one script:

```sh
curl -fsSL https://raw.githubusercontent.com/pbannister/desktop-appimage-integration/master/scripts/install.sh | sh
```

Run the script to finish the installation.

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

## OMarchy and Hyprland

OMarchy reads the same XDG desktop entries and hicolor icons, so an integration uses
`~/.local/share/applications`, `~/.local/share/icons/hicolor`, and the `*.AppImage` MIME
handler exactly as it does on GNOME.
Its desktop shell watches those directories and picks a new launcher and icon up without a
restart, and `update-desktop-database` refreshes the desktop entry cache the same way.

Hyprland lets a program list its windows, which GNOME does not.
`appimage-integrate windows` reads `hyprctl -j clients` when `hyprctl` is available, so the
window class of a native Wayland application is reported and the automatic class read, the
activator's Fix window class action, and `--wm-class-from-window` work on OMarchy.
The value reported is the window's `class` (falling back to `initialClass`), which is the
Wayland application id or the XWayland `WM_CLASS` class the launcher and dock match on.
When no AppImage window is found, `windows` names `hyprctl clients` on Hyprland and GNOME's
Looking Glass on GNOME.

OMarchy is Arch-based, and a type 2 AppImage whose runtime loads `libfuse.so.2` needs that
library, `/dev/fuse`, and a `fusermount` binary to mount its payload.
`plan`, `explain`, and the activator report when one is missing; install `fuse2` or pass
`install --extract-and-run` to persist `APPIMAGE_EXTRACT_AND_RUN=1` in the launcher.
The installer and `handler install` use the standard `xdg-mime`, `gtk-update-icon-cache` or
`gtk4-update-icon-cache`, and `update-desktop-database` tools, each where it is present.
`scripts/install.sh` installs a prebuilt release when one matches the machine and builds from
source otherwise.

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
| `appimage-integrate run --detached <AppImage> [args]` | start in a new session, forward the arguments and extract-and-run choice, and report the process id |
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

`run` reads the ELF header before it starts anything.
An AppImage built for another machine, or with the other byte order, is refused with both machine names.
The activator disables Integrate, Run once, and Run now for that file.
A 32-bit build on a 64-bit machine of the same family is allowed with a note, because the kernel may carry 32-bit support.
`appimage-inspect`, `explain`, and `plan` report the same verdict.

AppDir conformance is reported as an advisory finding rather than a refusal.
`appimage-inspect` prints `conformance:` lines and a JSON `conformance` array.
`plan`, `explain`, and `audit` report the findings as warnings.
They cover a missing, non-executable, or non-file `/AppRun`.
They cover a missing, ambiguous, unreadable, non-file, or malformed root `*.desktop` entry.
They cover a missing, non-file, or unreadable `/.DirIcon`, or an image that is not the suggested 256x256 PNG.
A readable AppImage is still inspected, planned, installed, and audited when any of these holds.

`refresh` re-renders launchers written by an older version of this tool from the AppImage's embedded entry.
New keys appear in one command.
The rewrite preserves what the embedded entry does not carry: the `Name=` you chose, the desktop id, the icon name, the window class, and the launcher's own record.
`--wm-class CLASS` uses that class for every launcher it rewrites.
`--wm-class-from-window` reads the class from each running application instead.
A recorded AppImage that is no longer at its path is named and skipped, and the command exits non-zero.

`install --extract-and-run` records the mode in the manifest as `extract_and_run=true`.
It writes the launcher `Exec` as `env APPIMAGE_EXTRACT_AND_RUN=1 <AppImage> ...`.
This works without a shell because `env` is the program.
`refresh` and update re-renders keep the mode from the record.
Re-installing without the flag turns the mode off.
`run --extract-and-run` remains a one-off override that does not change an installed record.

`update --check` reads the AppImage's `.upd_info` section.
It asks the named transport what it has, then compares that with the installed version.
`gh-releases-zsync` uses the GitHub API: releases, prereleases, or a specific tag.
The asset matches the specification's file-name pattern.
For `latest-pre` and `latest-all`, a release without the named asset is skipped for the next release that has it.
`zsync` reads the `Filename:` header of the zsync file.
The check downloads nothing.
A value that is absent, unknown to the specification, or unusable is reported and makes the command exit non-zero.
Cura's `guess` is an `appimagetool` option, not a transport.
`bintray-zsync` is not followed.
A plain `http://` zsync URL, or a `.zsync` `URL:` header that redirects to plain `http://`, produces a warning in the CLI text, JSON report, and activator UI.
The check and download are not encrypted, but the tool does not refuse them.
A URL outside `http` and `https`, such as `file://`, is refused.
Curl redirects stay on `http` and `https`, and a GitHub pagination link is followed only on GitHub hosts.
`pling-v1-zsync` is refused with the documented stable reason, and no request is made.
`appimage-inspect --update-url` resolves the same field offline.

`update` without `--check` downloads the offered file under its own name beside the installed file.
It downloads to `<name>.part`, verifies the file, and only then changes the installation.
The new file becomes the managed copy.
Every launcher and record that ran the old file is re-rendered against it, keeping the desktop id, icon, `Name=`, and window class.
The old file remains as `<name>.previous` unless `--no-backup` is given.
The window's **Update** button and the launcher's **Update** item run the same operation.
The window switches to the new file when the download finishes.
Both the check and the download run asynchronously and show a progress bar.
Cancel stops the whole process group.
Close is guarded while work is in flight.
A failed or cancelled attempt offers **Retry**.
When there is nothing newer to take, Status says *You already are using the latest version.* in bold and disables the Update button.
The check reports both versions, installed and latest, and includes release notes when the transport supplies them.
If the offered file is already beside the installed one, the tool verifies and uses it without downloading.
This covers a file downloaded by hand or a build integrated earlier.
Verification compares the release's published `<asset>-SHA256.txt` when present and always checks the file's own `.sha256_sig`.
A mismatch refuses the update and leaves the working file untouched.
A download with no published data to check against is reported as such.
`--force` takes the offered file when the check cannot show that it is newer, as with a zsync file that names no version.
`--dry-run` prints the download URL and size without fetching anything.

A GitHub release's notes appear in the report.
The text prints the first twenty lines of the release body.
`--json` carries the whole body as `latest_release_notes`.
GitHub API answers are cached under `$XDG_CACHE_HOME`.
A fresh answer, valid for a quarter of an hour, needs no request; `GITHUB_CACHE_SECONDS` overrides the window.
A stale answer revalidates with `If-None-Match`, so repeated checks do not download an unchanged release list again.
GitHub requests authenticate with `GITHUB_TOKEN`, then `GH_TOKEN`, then `gh auth token` when `gh` is installed and exits zero.
Invalid tokens containing whitespace or control characters are ignored.
The token is sent only to `https://` requests through a temporary mode-`0600` config file.
It is never printed in reports and never passed as a command-line argument.
A GitHub API pagination link is followed only on a GitHub host over HTTPS.

Replacement is transactional: if a launcher or record cannot be written, the previous file, every launcher, and every record are restored and the download is removed.
`update --rollback <AppImage>` restores the preceding file, launchers, and records from the single kept `<name>.previous` generation; a later update removes the superseded copy, and `--no-backup` removes the file so there is nothing to roll back.

The launcher each integration writes carries **AppImage Activator**, which opens the graphical activator on that file, and **Remove this AppImage**.
It also carries **Update**, which opens the activator as if its Update button was selected.
The Update item appears only when the AppImage carries usable update information.
GNOME Shell also adds its own **App Details** item, which opens GNOME Software.
That item belongs to the shell and cannot be suppressed from a desktop entry.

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

The graphical activator is C++ with GTK4.
The build needs the GTK4 development files (`libgtk-4-dev` or `gtk4-devel`).
Without them the activator is not built, and the handler falls back to zenity and then to printed commands.
The zenity menu offers Run once, Integrate, Inspect, Update when usable, and Cancel.
`appimage-activator --activate ACTION[,ACTION...]` and `--set-name TEXT` drive the window without a person.
`tests/95-activator-ui.sh` uses those options under Xvfb; the desktop entry never passes them.
It is a single window.
The top area shows the application icon, name, version, generic name, and comment.
The icon comes from the icon theme when the application is installed there, with a generic executable icon otherwise.
It also shows File, Size, Integrate will, and Will install as, grouped together.
Below are the Name field, action buttons, progress bar, and a tabbed panel with three logs and an About page.
Each log has a **Copy log** button that puts its contents on the clipboard.
`Integrate will` and Status both read the tool's mode, so an AppImage that is already complete says `properly integrated` and nothing more to do.
**Status** is the first page.
It holds the current state and any decision the window is waiting for.
**Discovered** holds the evidence the state was deduced from and the raw report whenever Inspect runs.
It emphasises `This run` and `Error` because those fields decide what happens.
**Actions** is a timestamped log of every command that changed the system, with its output.
Each action raises the page that answers it: Integrate raises Status, Inspect raises Discovered, and Run once raises Actions.
Buttons are ordered by how likely the owner is to use them: Integrate, Run once, Inspect, Close.
The likely action carries the GNOME HIG suggested-action style: Integrate, then Run now after a successful integration, and Replace existing in the conflict choice.
The handler extracts the application version from `X-AppImage-Version`, then from AppStream metadata, then from the file name.
`handler install` gives the handler its own AppImage Activator icon and installs it into the user icon theme.
It names the AppImage MIME types after the icon, both in the `mimetypes` context and in the MIME definition's `generic-icon`.
AppImage files and the right-click item then share one icon.
The MIME-named icons are what a modern machine uses, because shared-mime-info's `generic-icon` (`application-x-executable`) wins the merge over the one under `$XDG_DATA_HOME/mime`.
The definition is still written so a machine that never had the types gets them, with their globs and magic.
`handler uninstall` removes what it added and restores a definition that was already there.
It sets its program name to `appimage-activator`.
The entry sets `StartupWMClass=appimage-activator`, so the dock matches the running window to the entry instead of showing a generic icon.
The window's application id is its program name, `appimage-activator`, because no `Gtk.Application` id is set.
GTK uses the application id when present and the program name otherwise.
GNOME and Hyprland match a Wayland window to a launcher whose file name is that same id.
The right-click "Open With" item is named `AppImage Activator` because `AppImage Handler` is another project's name.
`handler install` also removes the pre-rename `appimage-handler` entry, icon, and record, and carries their recorded previous defaults into the new record.
It remembers its size in `$XDG_DATA_HOME/gnome-appimage-integration/ui.json` and honours it on the next run.
The remembered position is clamped so the window stays on the screen.
The window is titled and named `AppImage Activator`.
Every control carries accessible names and descriptions, including the buttons, logs, progress bar, sandbox checkbox, Name field, and About page.
The Name field is associated with its label.
Escape and Ctrl+Q take the guarded close.
Keyboard focus follows the suggested action when the buttons are rebuilt.
The Name field takes focus with the conflict prompt.

## For Human Contributors

Human contributors should begin by reading:

- `common.in/prompts/README.md`
- `guidance.in/checklist/writing-checklist.md`
- `documents/README.md`

The project rules are the pinned shared-rules bundle.
`rules.lock` pins the `00-project-rules` bundle version and digests.
`scripts/rules-import.sh` unpacks it into `common.in/`, which is gitignored except `.gitkeep`.
`make test` runs `common.in/scripts/rules-check.sh`.
The check fails on a missing, edited, or tracked file under `common.in/`.
It also fails on a local file that restates shared text or a stale deviation anchor.
A project customises a shared rule by extending a local file or recording a deviation, never by editing shared text.
`common.in/tests/09-prompt-contract.sh` validates the corpus itself.

The writing guidance is the pinned shared-guidance bundle.
`guidance.lock` pins the `00-guidance-writing` bundle version and digests.
`scripts/guidance-import.sh` unpacks it into `guidance.in/`, which is gitignored except `.gitkeep`.
`make test` imports it and runs `guidance.in/scripts/guidance-check.sh`.
The check fails on a missing, edited, or tracked guide file.
`tests/08-guidance-pin.sh` checks the pin.

To move the guidance to a newer release, run `guidance-pin.sh` from the `00-guidance-writing` checkout against this project.
Then run the guidance-pin test to verify the new pin:

```sh
../00-guidance-writing/tools/guidance-pin.sh .
sh tests/08-guidance-pin.sh
```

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
3. Locate desktop entry files using the XDG search path built from `$XDG_DATA_HOME` and `$XDG_DATA_DIRS` that GNOME and OMarchy read.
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

The Activator shows four panels.
**Status** shows the file, the tool's decision, the run mode, and any warnings.
**Discovered** shows the evidence behind the decision.
**Actions** shows what has been done.
**About** shows the program name, project, `appimage-inspect --version` output, and a repository link.
A driven run reports the tab list, so a test can assert that a panel exists.
It does not need to assert only that something wrote its text.

The version shown is not compiled into the window: the panel runs `appimage-inspect --version`
and shows what it says, because the window and the tool it drives are separate builds and the
inspector's answer is the one a person can check by running the same command.

Inspect runs asynchronously, like the update check and download: the window keeps answering
while the report is generated, a second Inspect click while one is on its way is ignored, and
the driven report says whether one is running.

## Window Placement

A client cannot choose its own position under Wayland, so the handler opens where the compositor puts it.
On GNOME that is wherever the shell decides, and `org.gnome.mutter center-new-windows` is off by default.
On Hyprland a tiled window manager places it according to the user's window rules.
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
Every icon write refreshes the icon theme cache with `gtk4-update-icon-cache`.
GTK trusts a cache that is not older than the theme directory and then never rescans it.
A stale cache hides every newly installed icon.

A *different* AppImage that wants an identifier this tool already owns is never a silent takeover.
`explain` and `plan` name it.
`install` refuses until `--replace` or `--add` is chosen.
`--replace` backs up the displaced launcher, and `uninstall` restores it.
`--add` keeps the existing launcher, its record, and its icon, and installs this AppImage alongside as `<id>-2.desktop` with the record `<identifier>-2`.
`audit` reports any launcher whose record disagrees with the AppImage it runs.

## Window Class and Dock Icons

A launcher's `StartupWMClass` is what lets the dock match a running window to its launcher, and only the running application knows the value it really reports.
Under X11 and XWayland the value is the **class** half of the window's `WM_CLASS` pair (the instance and class, such as `code` and `Code`), not the instance half.
Under Wayland GNOME and Hyprland match on the window application id, which Hyprland reports as the window `class`.
GTK takes that id from the `Gtk.Application` id when one is set, and from the program name otherwise.
The id must equal the launcher's desktop file id (its file name without `.desktop`) and be named by `StartupWMClass`.
The application can make the match reliable.
A GTK application can set its `Gtk.Application` id or `g_set_prgname()`.
A Qt application can call `QGuiApplication::setDesktopFileName()` and set its application name.
An X11 application can set its `WM_CLASS` class.
The AppImage author's embedded desktop entry can then carry the matching `StartupWMClass`.
The launcher keeps that value when this tool reads the entry.

Re-running `install` for the same AppImage is harmless.
It overwrites its own launcher, icons, and manifest, so it also repairs a faulty install.
The tool obtains the class in this order:
1. An explicit `--wm-class`.
2. A class remembered from an earlier explicit choice in the manifest.
3. The running application's class when it is running, read automatically by `plan`, `explain`, `install`, and the window.
   It reads an X11 window's `WM_CLASS` first, then the program name inside the AppImage mount, which is the id GTK falls back to.
4. A class in this tool's previous launcher or a launcher it adopted.
5. The AppImage's embedded `StartupWMClass`.

A missing class is recovered from the manifest, a conflicting launcher, a launcher this tool displaced, or the running application.
The chosen class is recorded in the manifest so later installs keep it.
A class chosen with `--wm-class` is recorded as an explicit override.
It survives later re-integrations that the embedded entry would otherwise win back.
Warnings and notes are collected at the end of the text report and emphasised on a terminal.

The window helps rather than sending the owner to a command line.
If the embedded entry names no class or names one the window may not report, the tool says so.
Start the application and integrate again to read the running class automatically.
Selecting Integrate or Replace existing in the window does the same.
Status notes whether the application is running.
It reports the running application's window class, the expected class, and whether they match.
It offers **Fix window class** when the running window reports a different class, or when no class is expected yet.
When more than one class is reported, a list beside the button selects which one Fix writes.
Returning focus to the window after starting the application checks again.
The running-application check stops after 5 seconds and reports the last known state.
Set `APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS` to a value from 1 to 60 to change that limit; tests use this override.
The About tab carries the explanations for such omissions.
GNOME does not let another program enumerate native Wayland windows, so there `windows` reads the processes and X11/XWayland clients, and says so when it finds nothing.
If the application is already running and still not identified on GNOME, read the class in Looking Glass: press `Alt+F2`, run `lg`, open the Windows tab, and read `wmclass`.
On Hyprland, `windows` asks `hyprctl clients` and finds native Wayland windows too; when it finds nothing it names the `class` field to read.
The command line offers the same facts.
`windows` lists running AppImages and the class each reports.
`install --wm-class-from-window <AppImage>` applies the running class.
`install --wm-class CLASS <AppImage>` sets it by hand.
When more than one distinct class is reported, `--wm-class-from-window` refuses and names each candidate.
Pass `--wm-class CLASS` to choose one.
**OrcaSlicer is the case that catches people**, in both common failures.
The V2.4.2 AppImage names no `StartupWMClass`, so nothing matches the `orca-slicer` window to its launcher.
An earlier build named `OrcaSlicer`, which matches nothing because the class is case-sensitive.
Either way, the launcher runs with no icon in the dock.
Sometimes the window is grouped under a second, unnamed entry.

```sh
appimage-integrate windows                                          # the class each running AppImage reports
appimage-integrate install --wm-class-from-window OrcaSlicer.AppImage
```

`--wm-class CLASS` sets the class from the command line instead.
For OrcaSlicer the value is `orca-slicer`.
Either way, the class is recorded as an explicit override, so later re-integrations keep it.
`install` and `plan` warn when the class they would write comes from the embedded entry.
They also warn when the embedded entry names no class, because neither value can be checked until the application runs.
Editing the installed `.desktop` file by hand is not durable: the next `install` rewrites it.
Use the running application's class, `--wm-class`, or the window's Integrate flow while the application is open.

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
