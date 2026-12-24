# AppImage Desktop Integration: Best Practice

This document answers the end-user question: "I downloaded an AppImage; what now?"

It records the recommended best practice for using an AppImage, the two user flows, what
"desktop integration" actually writes, and why each piece is needed.

Live-state facts in this document were verified on 2026-09-21 on this Ubuntu 24.04 GNOME Shell 46.0 host.

## Sources

- AppImage specification, working draft: <https://github.com/AppImage/AppImageSpec/blob/master/draft.md>
- AppImage documentation, desktop integration: <https://docs.appimage.org/reference/desktop-integration.html>
- AppImage documentation, AppDir: <https://docs.appimage.org/reference/appdir.html>
- AppImage runtime documentation: <https://github.com/AppImage/type2-runtime>
- AppImageLauncher reference implementation: <https://github.com/TheAssassin/AppImageLauncher>
- appimaged (background daemon): <https://github.com/AppImage/appimaged>
- GearLever (GUI manager): <https://github.com/mijorus/gearlever>
- Desktop Entry Specification: <https://specifications.freedesktop.org/desktop-entry-spec/latest/>
- Icon Theme Specification: <https://specifications.freedesktop.org/icon-theme-spec/latest/>
- XDG Base Directory Specification: <https://specifications.freedesktop.org/basedir-spec/latest/>
- MIME Applications Specification: <https://specifications.freedesktop.org/mime-apps-spec/latest/>
- Shared MIME-info Database Specification: <https://specifications.freedesktop.org/shared-mime-info-spec/latest/>

## The Problem

An AppImage is a single self-contained executable file.
Running the file works once it is executable.
Living with it is not: the file is a stranger on the system.

- The desktop does not know the application exists, so it never appears in the application menu.
- The dock cannot match the running window to a launcher, so it shows a generic icon.
- The file manager will not run an untrusted executable, so a double-click does nothing useful.
- The AppImage has no stable home, so users accumulate mysterious files in `Downloads`.

"Desktop integration" is the name for fixing each of those.

## Two Flows, Not One

An AppImage user wants exactly one of two things, and the user interface should ask which.

| Flow | What it means | Side effects |
| ---- | ------------- | ------------ |
| Run once | Try the application without committing to it | Nothing is written; the file stays where it is |
| Integrate | Make the application a real desktop application | The AppImage moves to a stable home, a desktop entry and icons are written, and the app appears in the menu |

AppImageLauncher implements exactly this prompt on first execution, offering "Integrate and run" or "Run once".

## Where an AppImage Should Live

An integrated AppImage must not stay in `Downloads`.
The desktop entry stores an absolute path to it, so the path becomes a contract.

There is no XDG directory for AppImages. The XDG Base Directory Specification defines
`$XDG_DATA_HOME` for data, `$XDG_CONFIG_HOME` for configuration, `$XDG_CACHE_HOME`,
`$XDG_STATE_HOME`, and `$XDG_RUNTIME_DIR`; it defines no directory for executables, and an
AppImage is an executable. Two conventions compete:

- `$HOME/Applications` is what AppImageLauncher uses and what the AppImage project's own tooling
  documented, so it is the de-facto standard and the default here.
- `$XDG_DATA_HOME/AppImages` (that is, `~/.local/share/AppImages`) is the defensible XDG-shaped
  choice, because an AppImage is user data. Pass `--install-dir "$XDG_DATA_HOME/AppImages"` to
  use it. Whichever is chosen, the directory may be anywhere the user can write.

- `$HOME/.local/bin` is acceptable for users who want AppImages on `$PATH`.
- A path with spaces is legal and common; every path in an `Exec` line must be quoted.
- The managed directory is created if it does not exist, by the step that places the AppImage.
- Removing the managed directory leaves every launcher pointing at a path that no longer exists.
  `appimage-integrate list` marks those records `[MISSING]`, and `audit` reports the missing
  `Exec` and `TryExec` targets. Re-integrating the AppImage from wherever it now is repairs the
  launcher and recreates the directory; the AppImage keeps its identifier, because the
  identifier is derived from the file's contents rather than its path.
- Moving or renaming an integrated AppImage breaks its launcher until the entry is rewritten.
- Deleting it leaves a dead launcher unless `TryExec` is present, which makes the launcher hide itself.

Recommended: choose one managed directory, default `$HOME/Applications`, and let the tool move the file there.

#### Which Button the Window Suggests

The tool reports `version` (this file) and `installed_version` plus `version_relation`
(`newer`, `older`, `same`, or `unknown`) in `explain --json`, comparing the newest version among
the launchers that already represent the application. The activator uses that to point at the
likely next action, following the GNOME HIG's suggested-action style:

| Situation | First view | After Integrate |
| --------- | ---------- | --------------- |
| same version, same file | `Close` suggested: nothing to do | — |
| same version, a different file | `Integrate` suggested | `Replace existing`, name unchanged |
| newer version | `Integrate` suggested | `Replace existing`, name unchanged |
| older version | `Close` suggested, with the versions shown in Status | `Add alongside`, with the version appended to the name |
| more than one launcher exists | `Integrate` suggested | `Add alongside`, with the version appended to the name |

An older file never replaces a newer installation with one Integrate action: Close is the likely action, Status
prints "This AppImage is older than the installed version" with both versions, and integrating
anyway keeps the newer launcher and writes the new one under a name that carries the version.

## The Things Integrate Can Report

`appimage-integrate` says in one line which of them a run is, under `this-run:` in the plan and
in the `mode` field of `explain --json`, and the graphical activator shows the same line in its
details block and its Status tab:

| Situation | `this-run:` | What happens |
| --------- | ----------- | ------------ |
| nothing represents the application yet | `new integration` | the launcher, icons, and record are written |
| it is already complete | `properly integrated` | nothing: the launcher runs this file, the file is in the managed directory, and the record exists |
| the launcher runs this file, but the AppImage is not in the managed directory | `update the launcher in place` | the launcher and record are rewritten and the AppImage is placed in the managed directory |
| the same AppImage is somewhere else now | `repair the launcher (the AppImage is not where it was)` | the AppImage returns to the managed directory and the launcher's `Exec` and `TryExec` are rewritten |
| a different AppImage wants a launcher this tool owns | `replace an existing launcher` (with `--replace`) or `add alongside as <id>` (with `--add`) | the old launcher is backed up and restored by `uninstall`, or kept and a distinct launcher is added |
| a different AppImage wants it, and no choice was given | `another launcher already represents this application` | nothing yet: the plan stops with the list of launchers and the two choices |

The distinction between an update, a repair, and a different build is the AppImage's identifier:
it is a hash of the embedded entry, the file size, and the payload offset, so the same AppImage
keeps its identifier when it moves, while a different build does not.

`explain --json` also carries `mode_kind` with the machine-readable value (`new`, `integrated`,
`update_in_place`, `repair`, `conflict`, `replace`, or `add_alongside`), so the graphical
activator does not have to parse the human-readable `mode` sentence.
It also carries `provides_icon`, true when the payload supplies at least one icon file, so the
Status summary can say whether the installer provides a desktop icon.

## What Integration Writes

Best practice is a small, fixed set of files, all under the user's home, all reversible.

| Target | Purpose |
| ------ | ------- |
| `$HOME/Applications/<name>.AppImage` | the stable home of the payload |
| `$XDG_DATA_HOME/applications/<id>.desktop` | the launcher the menu and dock read |
| `$XDG_DATA_HOME/icons/hicolor/<size>/apps/<icon-name>.<ext>` | the icon the launcher and dock render |
| `$XDG_DATA_HOME/mime/packages/<id>.xml` | optional, only when the AppImage ships MIME definitions |
| `$XDG_CONFIG_HOME/mimeapps.list` | only when the launcher is made the default for a MIME type |

With the default values of the XDG variables, that is:

```
~/.local/share/applications/<id>.desktop
~/.local/share/icons/hicolor/256x256/apps/<icon-name>.png
```

### The desktop entry

The launcher is generated from the `.desktop` file embedded in the AppImage, with the
fields that must change patched, and with provenance keys added.

| Key | Value written | Why |
| --- | ------------- | --- |
| `Type` | `Application` | makes it a launchable application |
| `Name`, `GenericName`, `Comment`, `Categories`, `MimeType`, `Keywords` | copied from the embedded entry | preserves the author's metadata |
| `Exec` | `"<absolute AppImage path>" [args] %U` | runs the AppImage, not an internal path |
| `TryExec` | `<absolute AppImage path>` | lets the desktop hide a dead launcher |
| `Icon` | the installed icon name, not a path | lets icon themes and scaling work |
| `StartupWMClass` | the application's window class | lets the dock match the window to the launcher |
| `StartupNotify` | `true` | lets the launcher show a busy state while starting |
| `Terminal` | copied from the embedded entry | a terminal application packaged as an AppImage keeps its terminal |
| `X-AppImage-Identifier` | a stable identifier for this AppImage | lets update and remove find it later |
| `Actions` | `AppImage-Activator;Update-AppImage;Remove-AppImage;` with a `[Desktop Action …]` group for each | exposes the lifecycle in the launcher context menu |

Keys that would defeat an explicit integration are dropped rather than copied: `Path` (the
payload's internal working directory), `DBusActivatable` (which would make the desktop activate
over D-Bus instead of running `Exec`), and `NoDisplay`, `Hidden`, `OnlyShowIn`, `NotShowIn`
(which would hide the launcher the owner just asked to appear).

The `%U` field code passes selected URLs or files to the application.
`%F` passes files; choose the code that matches the embedded entry.

### The launcher's context menu

GNOME Shell builds the right-click menu of an application icon from the entry's `Actions=`, using
each action group's `Name=` as the label and running its `Exec=`. So the actions are where a
downloaded AppImage can offer its own lifecycle:

| Action | Label | Runs |
| ------ | ----- | ---- |
| `AppImage-Activator` | `AppImage Activator` | `appimage-integrate handle <AppImage>`, which opens the graphical activator on that file |
| `Update-AppImage` | `Update` | `appimage-integrate handle --update <AppImage>`, which opens the activator and clicks its Update button.  The item is written only when the AppImage carries usable update information, because an item that could only report that it cannot do anything is worse than no item |
| `Remove-AppImage` | `Remove this AppImage` | `appimage-integrate uninstall --identifier <id>` |

The shell also adds its own **App Details** item to that menu, which opens GNOME Software. That
item is not the entry's business and cannot be suppressed from a `.desktop` file: GNOME Shell 46
shows it whenever GNOME Software is installed, whatever the application is
(`js/ui/appMenu.js`, `_updateDetailsVisibility()`: the item is visible when
`lookup_app('org.gnome.Software.desktop')` finds an app). For an AppImage from a download, GNOME
Software then shows the distribution's package, which is a different thing entirely. The way to
remove it is to remove GNOME Software, or to hide the item with a GNOME Shell extension.

### The icon

Three sources exist inside an AppImage, in this order of preference.

1. The themed icons under `usr/share/icons/hicolor/<size>/apps/<icon-name>.<ext>`.
2. The root icon named by `Icon=`, for example `openshot-qt.svg` or `cura-icon.png`.
3. `.DirIcon` in the payload root, which is the AppDir's own icon and should be a 256x256 PNG.

An `Icon=` value that is an absolute path works but defeats theming and breaks when the file moves.
Best practice is to install the icon under the hicolor theme and set `Icon=` to the icon name.

### The window class

`StartupWMClass` is the single most commonly missing piece.
Without it, GNOME cannot prove that a running window belongs to a launcher, so the dock shows
a generic icon and a second, anonymous dock entry.

The freedesktop standard defines `StartupWMClass` as the window class the application maps its
window with, so it is a runtime fact rather than something the AppImage file can prove.
Under X11 and XWayland that is the **class** half of `WM_CLASS` (the pair's second string, such
as `Code` beside instance `code`); the instance half is not the value to use.
Under Wayland GNOME matches on the window application id: GTK takes it from the `Gtk.Application`
id when one is set and from the program name otherwise, and it must equal the launcher's desktop
file id (the launcher's file name without `.desktop`). A launcher can only fix the entry; the
application can also set its own identity with `Gtk.Application` or `g_set_prgname()`, Qt's
`QGuiApplication::setDesktopFileName()` and application name, or an explicit X11 `WM_CLASS`.
The AppImage author can carry that same value in the embedded desktop entry, and the integrator
keeps it, but it is still only the author's claim until the window exists.

The current value is visible at runtime:

```
xprop WM_CLASS          # then select the running window
```

or, for a running application, `lg` (Looking Glass) in GNOME shows the window's `wmclass`.
On Hyprland, which OMarchy uses, `hyprctl clients -j` lists every window, native Wayland or XWayland, with its `class`, `initialClass`, `title`, `pid`, and `address`.
Hyprland's `class` is the Wayland application id for a native client and the `WM_CLASS` class for an XWayland client, which is what the launcher and dock match on.
`appimage-integrate windows` reads that list when `hyprctl` is available, so the running class can be read on a Hyprland Wayland session, where GNOME cannot enumerate a native Wayland window.

The tool does what it can without the compositor, and the window helps rather than requiring a
command line: `plan`, `explain`, `install`, and the activator read the running application's class
automatically when no explicit choice exists, so starting the application and integrating again
normally settles it.
The activator notes in Status whether the application is running, reports the running window class
against the expected value, refreshes that check when it regains focus, and offers Fix window class
when the running window reports a different class from the launcher's expected value.
When several classes are reported, a list beside Fix window class selects the value it writes.
The running-state check stops after 5 seconds and reports the last known state; set
`APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS` to a value from 1 to 60 to change that limit.
The explanation for omissions such as a missing `StartupWMClass` lives on the About page.
When the application is running the tool still offers the plain commands:

```
appimage-integrate windows                      # running AppImages and their window classes
appimage-integrate install --wm-class-from-window <AppImage>
appimage-integrate install --wm-class CLASS <AppImage>
```

`windows` answers from the Hyprland window list, X11/XWayland clients, and process names.
On Hyprland it reads `hyprctl -j clients`, whose `class` is the Wayland application id or the
XWayland `WM_CLASS` class, and whose `initialClass` is the fallback when a window rule clears
the class.  A process whose executable sits under `/.mount_` or
`/appimage_extracted_` belongs to a mounted AppImage: the runtime puts the file in the
process's `APPIMAGE` environment variable, which is what identifies it after the runtime
process itself has exited, and the program name is the id GTK falls back to when the
application sets no `Gtk.Application` id.  The same program name is printed as the suggested
`--wm-class`.  On other desktops, X11 and XWayland clients are read from `xlsclients -l` plus
`xprop -id <window> _NET_WM_PID`, and their `WM_CLASS` is preferred, because that is literally
what the dock matches on -- and it is the *class* half of the pair that `StartupWMClass` must
equal, as `code`/`Code` shows.  `xlsclients` only lists windows a window manager has marked
with `WM_STATE`, so when it finds nothing the window tree is read instead
(`xwininfo -root -tree`), which works on a bare X server too.  On GNOME a native Wayland window
cannot be enumerated at all: GNOME answers `Introspect.GetWindows` with `GetWindows is not
allowed`, so for those the `lg` route above remains the only source, and `windows` says so
when it finds nothing.

`--wm-class-from-window` resolves the class for one AppImage from that list and refuses with
the candidates named when the application is not running or reports more than one distinct class.
The running-state reader prefers a window's `WM_CLASS` over process names, so a process beside an
X11 window is not treated as ambiguous; pass `--wm-class CLASS` to choose between real candidates.  A class set with `--wm-class`, or
by an earlier install that used it, is recorded in the manifest as
`startup_wm_class_source=override` and outranks the embedded entry on every later install.
That matters when the two disagree: OrcaSlicer's embedded entry says `StartupWMClass=OrcaSlicer`
while the window's application id is `orca-slicer`, so only the explicit value keeps the dock
icon.  `explain --json` reports the choice as `startup_wm_class_source` (`explicit` or
`embedded`), and `plan` marks an explicit class as kept over the embedded entry.

The order the class is chosen in, because it is what makes a chosen class survive:

| Source | Why it wins where it does |
| ------ | ------------------------- |
| `--wm-class` | the owner said so |
| the running application (read automatically, or by `--wm-class-from-window`) | a fact about the window now |
| a remembered `override` in the manifest | a choice made earlier, and the only record of it |
| **the launcher this tool already installed** | better evidence than the embedded entry: its class was chosen by hand or read from the window, and the embedded value is only the AppImage author's guess |
| the embedded entry | the author's guess, used when nothing better exists |
| a contradictory launcher, then a displaced launcher's backup | borrowed only when there is no class at all |

The fourth line is the one that was missing, and losing it is how OrcaSlicer's dock icon went
missing twice: a launcher carrying the guess again would have its class taken as the truth, and
the good value could then be recorded over.  A hand-edited launcher now keeps its class, and
`refresh` reads the manifest's remembered choice before the launcher's, so a launcher that has
lost the class cannot overwrite the record with the guess.  Recovery, if a class is lost
anyway, is always the same: start the application, run `appimage-integrate windows`, and
install with the class it reports.

On Wayland the shell matches on the window's **application id**, not on a WM class. GTK takes
that id from the `Gtk.Application` id when one is set and from the program name otherwise
(GTK 4.14, `gdk/wayland/gdktoplevel-wayland.c`). Whichever value is in play, it must equal the
launcher's file name: a window whose application id is `us.example.Thing` does not match
`thing.desktop`, and the dock then shows a generic icon even though `StartupWMClass` is set.
A handler that wants the file name `appimage-activator.desktop` therefore sets no
`Gtk.Application` id and uses `appimage-activator` as its program name.

### Keeping launchers current

The launcher is rendered from a template, so a change to the template only reaches launchers
that are written again.  `appimage-integrate refresh` does that for every record at once: it
re-renders each launcher from the AppImage's embedded entry, so new keys such as the
`AppImage Activator` context action appear, and keeps what the embedded entry does not carry —
the `Name=` the launcher was given, the desktop id, the icon name, and the window class.  Each
record keeps its own identifier, so a second launcher for one AppImage keeps its own record
instead of the two collapsing into one.  `--dry-run` lists what would change, `--wm-class CLASS`
gives every rewritten launcher that class, and `--wm-class-from-window` reads the class from
each running application instead.  A record whose AppImage is gone is named and skipped, and
the command exits non-zero so a script notices.

### Update information

`.upd_info` is the only field that points outside the file: it names the transport and the
release the next build will come from. It is the file's own claim, so it is shown, never followed
silently. `appimage-inspect --update-url` resolves it offline into the URL it names;
`appimage-integrate update --check [--all]` asks that URL what it has and compares the answer with
the installed version; `audit` reports a value that cannot work, and `audit --check` reports which
AppImages have an update waiting. Two of the specification's transports are dead or impractical
(`bintray-zsync`, and `pling-v1-zsync`, which Pling does not serve as a zsync file), and
`appimagetool`'s `--guess` option has been embedded as if it were a transport; all three are named
rather than treated as a network error.  A `zsync` value naming a plain `http://` URL is warned
about — the check and the download are not encrypted — and never refused, because the
specification allows plain HTTP. `pling-v1-zsync` is refused with the stable reason
`pling-v1-zsync has no documented stable unauthenticated product lookup API`, and no request is made.

`appimage-integrate update` downloads the file the transport offers **under its own name**, beside
the one it replaces, and only after verifying the download: the release's published `<asset>-SHA256.txt` is compared when the release
publishes one, and the downloaded file's own `.sha256_sig` is always checked (a PGP signature
there is the strongest evidence available). A mismatch refuses the update and leaves the working
file alone; a download with nothing published to check against is reported as exactly that rather
than as verified. The download goes through `<name>.part`; the replaced file is kept as `<name>.previous`
(`--no-backup` removes it instead); the new file is made executable; and every record and launcher
that ran the old file is re-rendered against the new one, keeping its desktop id, icon, `Name=` and
window class.  So the file name tells the truth about the version it holds, and nothing that ran
the old file is left pointing at a file that is gone.  `--force` takes the offered file when the
transport names no version.

Replacement is transactional.
If any launcher or record cannot be written, the previous file, every launcher, and every record are restored unchanged and the download is removed.
`appimage-integrate update --rollback <AppImage>` restores the preceding file, launchers, and records from the single `<name>.previous` copy.
Only one previous generation is kept: a later update removes the superseded copy, and `--no-backup` removes the previous file so there is nothing to roll back.

If the offered file is already beside the installed one — downloaded by hand into the managed
directory, or put there by an earlier integration — it is verified and used, and nothing is
downloaded.  That is the common case after a manual upgrade, and it is worth 800 MB of traffic.

The window's **Update** button, and the launcher's **Update** item, do the same thing: both ask the
update information first, and the button sits between Inspect and Close, present only when the
AppImage carries usable update information.  The check and the download both run asynchronously,
with an indeterminate progress bar naming the current phase, so the window stays responsive.  While
work is in flight **Cancel** replaces the usual actions, Close is disabled and its request is
refused, and cancelling stops the whole process group; a failed or cancelled check or download
offers **Retry**.  When a download finishes the window switches to the file that was installed.
When there is nothing newer to take, the Status panel says so in bold — *You already are using the
latest version.* — and the Update button is disabled, because asking again would only produce the
same answer.  The result also shows the installed and the latest version side by side, and the
release notes when the transport supplies them.

The window and its controls carry explicit accessibility metadata: the window title and application
name are `AppImage Activator`, each button, log view, and page has an accessible name and
description, the progress bar names the running phase, and the Name field is tied to its label by a
mnemonic and a labelled-by relation.  Assistive technology therefore reads the same identity,
purpose, and state that the visual window shows.  The keyboard reaches the same decisions as the
mouse: Escape and Ctrl+Q take the guarded close, focus follows the suggested action when the
buttons are rebuilt, and the Name field takes the focus with the conflict prompt.

Two things are deliberately still out of scope. A zsync *delta* needs a zsync client, which is not
installed here, so an update downloads the whole file — the check prints the size so the cost is
visible first. And authenticity rests on the vendor: the FreeCAD AppImages carry no PGP signature
(their `.sha256_sig` is empty padding), so their only published digest comes from the same release
over the same transport. Where a vendor does sign, the existing `gpg --verify` path is used.

### Naming a launcher the user can tell apart

`Name=` is the menu label, and it may be set independently of the AppImage: several launchers can
run different versions of one application, so `--name` overrides the plain `Name=` with something
like `OrcaSlicer 2.4.2` while the embedded entry keeps supplying everything else. Conflict
detection still uses the embedded name, so a renamed launcher is still recognised as the same
application. Localised `Name[xx]` lines in the embedded entry are kept as the author wrote them.

### When two AppImages want the same launcher

The launcher identifier comes from the embedded `.desktop` file name, which is a property of
the application, not of the file, so two different AppImages can want the same identifier.
The tool never resolves that silently.

| Situation | What happens |
| --------- | ------------ |
| the same file is integrated again | in-place upgrade: the launcher, icon, and record are rewritten, and a window class set with `--wm-class` is kept over the embedded one |
| a different AppImage wants an identifier this tool already owns | reported as a conflict, named as `this tool (a different AppImage for the same identifier)`, and refused until a policy is chosen |
| a launcher written by another tool represents the application | reported as a conflict with its origin, and refused until a policy is chosen |
| `--replace` | the displaced launcher is backed up and restored by `uninstall`; the identifier changes hands |
| `--add` | the existing launcher, its record, and its icon are all left untouched, and this AppImage is installed alongside as a distinct launcher |

A record is keyed by identifier, so an added copy needs a record of its own:
`--add` writes `<id>-N.desktop`, the record `<identifier>-N`, and the icon `<icon-name>-N`.
Without that, the new record would overwrite the record that still describes the launcher
it was asked to keep, and the kept launcher would look like a foreign one.

`appimage-integrate audit` reports a launcher whose record disagrees with the AppImage it
actually runs, which is the state a silent takeover used to leave behind.

## The Double-Click Problem

Desktop environments deliberately do not execute arbitrary downloaded files.
On GNOME, Nautilus will not run an AppImage on double-click by default.

The mechanism that makes a double-click useful is a MIME handler:

1. The shared MIME database already defines the AppImage types by magic bytes and by the `*.AppImage` glob.
2. A handler is a `.desktop` file whose `MimeType=` lists those types and whose `Exec=` runs a tool with `%f`.
3. The handler is made the default for the type in `$XDG_CONFIG_HOME/mimeapps.list`.

The handler's `Name=` is what the right-click menu shows, so it is user-visible and must not
clash with another project's name. This project calls it **AppImage Activator**:
`appimage-activator.desktop`, icon `appimage-activator.svg`, and `StartupWMClass=appimage-activator`
in step with the window's program name. It was called `appimage-handler` before the rename, and
`handler install` moves those files out of the way and carries their recorded previous defaults
into the new record.
The zenity fallback offers Run once, Integrate, Inspect, Update when the AppImage carries usable
update information, and Cancel; Update runs the same verified replacement as the command line.

On this host the system MIME definitions are:

| MIME type | Meaning | Detection |
| --------- | ------- | --------- |
| `application/vnd.appimage` | type 2 AppImage | ELF magic plus `0x41 0x49 0x02` at offset 8 |
| `application/x-iso9660-appimage` | type 1 AppImage | ELF magic plus `0x41 0x49 0x01` at offset 8 |
| `application/x-appimage` | legacy/untyped alias | used by older tools |

The current default on this host was `appimagelauncher.desktop` for all three types, verified 2026-09-21.

## FUSE and the Extract-and-Run Fallback

A type 2 AppImage is mounted through FUSE at run time.
Older AppImages need `libfuse2`; the modern static runtime does not.
In containers, minimal systems, or systems without FUSE, mounting fails.

Fallbacks that always work:

- Pass `--appimage-extract-and-run` to the AppImage.
- Set `APPIMAGE_EXTRACT_AND_RUN=1` in the environment.

These extract the payload to a temporary directory and run it from there.
They are slower and use more temporary disk, so they are a fallback, not the default.

`appimage-integrate install --extract-and-run` persists the fallback in the launcher.
The manifest records `extract_and_run=true`.
`Exec` becomes `env APPIMAGE_EXTRACT_AND_RUN=1 <AppImage> ...`.
When both modes are chosen, `firejail --appimage` still sits between `env` and the AppImage.
`refresh` and update re-renders read the mode from the record and keep it there.
The activator shows the sandbox and extract-and-run mode in Status before Integrate is used.
Installing the AppImage again without `--extract-and-run` writes the direct launcher and drops the manifest field, and `run --extract-and-run` remains a one-off override that changes no record.

## Security

- An AppImage is executable code from the internet; integrate only sources you trust.
- The AppImage specification defines sentinels that suppress self-integration: `$XDG_DATA_HOME/appimagekit/no_desktopintegration`, `/usr/share/appimagekit/no_desktopintegration`, `/etc/appimagekit/no_desktopintegration`, a running `appimaged` process, or a non-empty `$DESKTOPINTEGRATION`.
- This project reads all five and reports each one that holds as a warning in the plan, in the JSON report, and in a warning block at the top of the window. It does not refuse: the sentinels exist to stop unsolicited integration, and a person who clicks Integrate has given the permission the specification asks for. The warning is worth showing because each condition has a real consequence — a running `appimaged` will write its own launcher for the same file, and a set `$DESKTOPINTEGRATION` means another integration is in flight.
- A background daemon that integrates everything it finds, such as `appimaged`, has been criticised for the file I/O, the lack of consent, and the attack surface it creates.
- Integration written by a user-level tool needs no root privileges; nothing here should require `sudo`.
- Running the file under isolation is a separate question from integrating it, and the options for a desktop launcher are narrower than they look: see `13-sandboxing-appimages.md`.

## libfuse2, and Whether a Mount Can Happen

The older AppImage runtimes load `libfuse.so.2` by name at run time, which is why an AppImage
built years ago fails on a distribution that has dropped libfuse2 with `dlopen(): error loading
libfuse.so.2`. It is worth knowing that this dependency is not visible in the usual place:
`readelf -d` on such an AppImage lists `libdl`, `libpthread`, `libz` and `libc`, and no FUSE
library at all, because the runtime calls `dlopen` rather than linking against it. What the file
does contain is the string, in the runtime's own bytes, alongside the message it prints when the
call fails.

So the dependency can be detected, and this project detects it:

| Question | How it is answered |
| -------- | ------------------ |
| Does the runtime load a FUSE library by name? | the string `libfuse.so.2` (or `libfuse3.so.3`, or `libfuse.so.3`) in the runtime's bytes, reported by `appimage-inspect` as `fuse-library:` |
| Can this machine satisfy it? | `dlopen` of that name, which is the same call the runtime will make, so the loader path and the cache are accounted for without knowing either |
| Is there a FUSE device? | opening `/dev/fuse` for reading and writing |
| Is there something to mount with? | `fusermount3` or `fusermount` on `PATH` |

In the corpus of 29 images, 15 load `libfuse.so.2` by name and 14 are built with the newer static
runtime, which carries no such string and runs where libfuse2 was never installed. The
distinction is worth stating because a runtime that links FUSE statically still mounts: it needs
`/dev/fuse` and a `fusermount` in the same way, so the device is the first question and the library
is the second.

The runtime's own way round both is `APPIMAGE_EXTRACT_AND_RUN=1`, which extracts the payload to a
temporary directory instead of mounting it. `run` sets it automatically when the mount cannot
work, and says which piece was missing.

## AppStream Metadata

The specification ships AppStream metadata, so an application can be discovered in an application centre, and this project installs it:

- The file lives at `usr/share/metainfo/<id>.appdata.xml` or `<id>.metainfo.xml` in the payload. When both are present for one component, the modern `.metainfo.xml` wins and one file is installed.
- The identity is the `<id>` element, never the file name: one payload in the corpus ships `subsurface.metainfo.xml` declaring `org.subsurface_divelog.Subsurface`.
- It is installed to `$XDG_DATA_HOME/metainfo/<id>.xml`, which is where AppStream keeps per-application metadata for a user — the system-wide counterpart is `/usr/share/metainfo`, which a user-level integration must not write.
- Because the name is the component id and not something this tool chooses, two integrations of one application (two architectures, say) write the same file. The record for each names it; uninstall removes it only when no other record still claims it, and restores an earlier file it displaced.
- A file that was already there and belongs to no record of ours — the distribution's, say — is copied aside at install and put back at uninstall rather than deleted.
- `<launchable type="desktop-id">` is what connects the component to a launcher in an application centre. When it names a launcher this tool did not write, the plan warns, because the application would then be listed and unable to start.
- The corpus shows why this warning matters.
  OpenSCAD's metadata launches `openscad.desktop`, and integrating alongside the distribution's existing launcher writes `openscad-2.desktop`.
  The component and the launcher this tool wrote are not connected.
  This is inherent to installing alongside rather than replacing.
  The metadata names the identity the payload was built with, and a suffixed launcher is a different identity.
  Nothing is rewritten, because rewriting the payload's own metadata to point at a launcher the next distribution update may remove would be worse than the mismatch.
- The catalogue cache is the counterpart of the icon theme cache: `appstreamcli refresh --cache` on AppStream 1.0 and `appstreamcli refresh-cache` on earlier releases, whichever the machine has, and a failure is not reported because the next refresh picks the file up anyway.

## The Tool Landscape

| Tool | Model | Notes |
| ---- | ----- | ----- |
| AppImageLauncher | MIME handler plus dialog | the de-facto standard; moves to `~/Applications`, adds Update and Remove actions |
| appimaged | background daemon | scans directories and integrates without asking; the AppImageLauncher README calls it a security hazard |
| GearLever | GUI application | manages a library of AppImages and their entries |
| libappimage | library | the integration algorithm underneath several tools |
| This project | explicit CLI plus opt-in handler | every step can be printed, planned, and reversed |

## Observed Reality on This Host

Verified 2026-09-21; this is the state the project's `audit` command is designed to expose.

- AppImageLauncher 3.0.0-beta-2 was installed and was the default handler for all three AppImage MIME types.
- Five AppImages were integrated: OpenShot, FreeCAD, OrcaSlicer, UltiMaker Cura, and Raspberry Pi Imager.
- Two FreeCAD launchers existed, from identifiers `f55dc857fd6b44ae58db0c1e87cf797c` and `cd74351f9d906bd3afef3d151af73e79`.
- OrcaSlicer had an active `com.orcaslicer.OrcaSlicer.desktop` whose `Exec` pointed at a wrapper script outside `~/Applications`, alongside an `appimagekit_c39dc95119a81b9d7e5153a6feb79bfb-OrcaSlicer.desktop` whose `Icon` was the absolute path `~/Applications/OrcaSlicer.png`, plus two `.bak` files.
- One icon was installed into a size directory literally named `0x0`, which no theme lookup will find.
- Icons for OpenShot and FreeCAD were split across `16x16`, `32x32`, `48x48`, `64x64`, `128x128`, `256x256`, `512x512`, and `scalable`, which is the correct hicolor practice.

### Update 2026-09-21: AppImageLauncher was removed

The owner asked for AppImageLauncher to be uninstalled because its presence made the desktop state harder to read.

- The package `appimagelauncher` 3.0.0-beta-2 was purged with `apt-get purge`.
- It owned `/usr/share/mime/packages/appimage.xml`, the AppImage MIME definitions, so a copy was installed at `$XDG_DATA_HOME/mime/packages/appimage.xml` first and `update-mime-database` was run.
- After the purge, `xdg-mime query filetype` on an AppImage still reports `application/vnd.appimage`, and the default handler for all three AppImage MIME types is this project's `appimage-activator.desktop` (called `appimage-handler.desktop` before the rename).
- The launchers AppImageLauncher had written remain in `$XDG_DATA_HOME/applications/appimagekit_*.desktop`; their `Exec` still launches the AppImages, but their `Remove` and `Update` context actions point at `/opt/appimagelauncher.AppDir`, which no longer exists.
- `appimage-integrate audit` reports each of those broken actions, so the remaining cleanup is visible rather than silent.
- The AppImageLauncher-created MIME packages under `$XDG_DATA_HOME/mime/packages/appimagekit_*.xml` were kept, because they define application-specific types such as FreeCAD documents.

## Best-Practice Checklist

1. Never integrate from `Downloads`; move the AppImage to a managed directory first.
2. Keep the AppImage's executable bit set.
3. Generate the desktop entry from the embedded one; do not hand-write the metadata.
4. Quote the absolute path in `Exec` and add a matching `TryExec`.
5. Install the icon under `hicolor` and reference it by name.
6. Set `StartupWMClass` from the running application, and keep it current.
7. Add `Actions` for remove and update, so the lifecycle is reachable from the launcher. Update
   means asking the embedded update information whether a newer build exists, not downloading one
   behind the user's back.
8. Record provenance, so the entry can be audited and reversed.
9. Make the double-click handler explicit, opt-in, and restorable.
10. Prefer one managed directory and one launcher per application; detect duplicates.

## Verification

- Specification facts: verified 2026-09-21 against the AppImage specification, the Desktop Entry Specification, and the Icon Theme Specification.
- Handler and MIME facts: verified 2026-09-21 against this host's `/usr/share/mime/packages/appimage.xml` and `xdg-mime query default`.
- Installed layout: verified 2026-09-21 by inspecting this host's `~/.local/share/applications` and `~/.local/share/icons`.
</content>
