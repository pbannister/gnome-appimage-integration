# The AppImage File Format

This document records the AppImage format as specified by the AppImage project,
the payload layout the reader depends on, and the byte-level detection rules.

Live-state facts in this document were verified on 2026-09-21 against the sources listed below.

## Sources

- AppImage Specification, working draft: <https://github.com/AppImage/AppImageSpec/blob/master/draft.md>
- AppImage documentation, AppDir reference: <https://docs.appimage.org/reference/appdir.html>
- AppImage runtime (reference implementation): <https://github.com/AppImage/AppImageKit/blob/master/src/runtime.c>
- libappimage, `ElfFile.cpp` (payload offset algorithm): <https://github.com/AppImageCommunity/libappimage/blob/master/src/libappimage/utils/ElfFile.cpp>
- libappimage, `type2.c` (payload access): <https://github.com/AppImageCommunity/libappimage/blob/master/src/libappimage/type2.c>
- SquashFS on-disk structures: <https://github.com/plougher/squashfs-tools/blob/master/squashfs-tools/squashfs_fs.h>
- SquashFS kernel documentation: <https://docs.kernel.org/filesystems/squashfs.html>

## Definitions

- An **AppImage** is a single-file executable that packages an application and its dependencies.
- An **AppDir** is a directory tree that holds the application, its metadata, and its icons.
- The **runtime** is the ELF program prepended to the AppImage that mounts the payload and executes `AppRun`.
- The **payload** is the filesystem image appended to the runtime.

## Image Formats

The specification defines three image types, distinguished by a three-byte magic value at offset 8 of the file.

| Type | Magic at offset 8 | Filesystem | Metadata carrier |
| ---- | ----------------- | ---------- | ---------------- |
| 0 | none | unspecified | reserved for non-compliant files |
| 1 | `0x41 0x49 0x01` (`AI\x01`) | ISO 9660 with Rock Ridge | ISO 9660 Volume Descriptor at offset 33651 |
| 2 | `0x41 0x49 0x02` (`AI\x02`) | SquashFS appended to the ELF | ELF sections `.upd_info` and `.sha256_sig` |

Both type 1 and type 2 are valid ELF executables.
The magic occupies bytes 8 to 10, which are part of the ELF `e_ident` padding field.

### Type 1 rules

- It must be an ISO 9660 file that uses Rock Ridge extensions and may use Joliet extensions.
- It should use zisofs compression.
- It must be a valid ELF executable.
- It may embed update information in the ISO 9660 Volume Descriptor field at offset 33651.

### Type 2 rules

- It must be a valid ELF executable.
- It must have a filesystem appended to it that the ELF part can mount.
- It may embed update information in the ELF section `.upd_info`.
- It may embed a digital signature in the ELF section `.sha256_sig`.
- If `.sha256_sig` exists, it must either be empty (filled with `0x00` padding) or contain a valid signature of the SHA-256 of the AppImage with that section zeroed.
- It must contain the magic `0x414902` at offset 8.

### Payload offset for type 2

The runtime computes the payload offset as the size of the ELF part, using only the ELF header and the last section header.

```
sht_end          = e_shoff + (e_shentsize * e_shnum)
last_section_end = sh_offset + sh_size          # of the section header at index e_shnum - 1
elf_size         = max(sht_end, last_section_end)
payload_offset   = elf_size
```

The algorithm selects the 32-bit or 64-bit ELF header from `e_ident[EI_CLASS]`,
converts multi-byte fields from the file byte order selected by `e_ident[EI_DATA]`,
and reads only the final section header rather than the whole table.
The payload size is the file size minus `payload_offset`.

## Contents of the Image

The payload filesystem is an AppDir and carries a fixed set of members.

| Path | Rule | Purpose |
| ---- | ---- | ------- |
| `AppRun` | must exist and be executable | entry point the runtime executes |
| `$APPNAME.desktop` | should exist, exactly one, at the root | desktop entry for the payload |
| `.DirIcon` | must exist | icon per the AppDir specification, should be a 256x256 PNG |
| `$APPICON.svg`, `$APPICON.svgz`, or `$APPICON.png` | may exist at the root | fallback icon named by the `Icon=` key |
| `usr/share/icons/hicolor/...` | should exist | themed icons named by the `Icon=` key |
| `usr/share/metainfo/$ID.appdata.xml` | should exist | AppStream metadata |

- `$APPNAME` is the name of the payload application.
- `$APPICON` is the icon identifier set in the `Icon=` key of `$APPNAME.desktop`.
- Icons below `usr/share/icons/hicolor` take preference over a root icon file when both match the identifier.
- `AppRun` may be an ELF binary or an interpreted script.
- `AppRun` should pass its arguments and environment to the payload application.
- Missing or malformed top-level members are reported as advisory conformance findings; a readable AppImage is not refused because of them.
- A type 1 payload carries the POSIX mode in the Rock Ridge `PX` entry, which is how the executable bit of `AppRun` is checked there.

## Embedded Metadata

### Update information

Type 2 AppImages store update information in the ELF section `.upd_info`.
The content is an ASCII string; a known transport mechanism is required, otherwise it should be empty or ignored.

| Transport | Form |
| --------- | ---- |
| `zsync` | `zsync\|https://server.domain/path/Application-latest-x86_64.AppImage.zsync` |
| `gh-releases-zsync` | `gh-releases-zsync\|user\|repo\|tag\|filename.zsync` |
| `pling-v1-zsync` | `pling-v1-zsync\|product-id\|pattern` |

| `bintray-zsync` | the deprecated Bintray form; Bintray was shut down in 2021 |

The GitHub release tag accepts the special values `latest` (the latest release), `latest-pre`
(the latest prerelease) and `latest-all` (the latest of either); any other value is a release
tag. GitHub has no latest-prerelease endpoint, so this project reads the release list for those
two and takes the first entry that fits, newest first.

`pling-v1-zsync` names a Pling product and a file-name pattern rather than a zsync file: Pling
does not host the `.zsync`, so the transport needs Pling's own API. This project recognises it
and refuses it with the stable reason `pling-v1-zsync has no documented stable unauthenticated product lookup API`, without making a network request, rather than pretending it can check it.

The value is a claim by the file about where its successors live. Reading it is free; following
it means asking a third party for a download, so this project keeps the two apart: it resolves the
string into the URL it names (`appimage-inspect --update-url`), asks that URL what it has
(`appimage-integrate update --check`), and only replaces the file when asked to
(`appimage-integrate update`). The replacement is verified first: the release's published
`-SHA256.txt` when the release has one, and always the downloaded file's own `.sha256_sig`, whose
PGP form is the strongest evidence available. A mismatch refuses the update. The zsync
file named by the field is the AppImage's own name plus `.zsync`, so the AppImage asset is the
same pattern without that suffix.

The section is fixed size, so the string is followed by NUL padding, and some builds put
non-text bytes there: the specification says content that is not a known transport should be
empty or ignored. This project trims the padding, reports what is left when it is printable text,
and ignores anything else. Two consequences are visible on this host: the four FreeCAD AppImages
carry a real `gh-releases-zsync|…` value that was previously invisible, and the two Cura AppImages
carry the literal string `guess`, which is an `appimagetool` option rather than an update
information value and is reported as it stands so the owner can see it.

### Signature

Type 2 AppImages may store a signature in the ELF section `.sha256_sig`.
The signature covers the SHA-256 digest of the AppImage with the `.sha256_sig` section replaced by zero padding.

This project checks that section when it holds something to check:

| Content | What happens |
| ------- | ------------ |
| absent, or zero padding | nothing to check |
| 64 hexadecimal digits, optionally prefixed `sha256:` | the digest of the file with the section zeroed is computed and compared |
| an ASCII-armoured PGP signature | the computed digest is passed to `gpg --verify` against the signature; a missing gpg or an unknown key is reported as not verified, and only a bad signature is a mismatch |
| anything else | reported as present, unrecognised |

`explain`, `plan`, `appimage-inspect` and `install` report the result; a definite mismatch makes
`install` refuse unless `--ignore-signature` is given. Checking a signed file hashes the whole
file, which is why an unsigned file costs nothing.

The comparison assumes the section's *file offset and size* are read correctly. Modern AppImages
are 64-bit ELF, whose section header fields sit at different offsets from the 32-bit form; reading
a 64-bit file with the 32-bit offsets yields zero for both, so the section looks absent. That was
a real defect here until a signature test exposed it.

## Payload Filesystem: ISO 9660 and zisofs

The type 1 payload is an ISO 9660 filesystem with Rock Ridge names.
Files marked with the zisofs signature are stored as a header, a block pointer table, and independently zlib-compressed blocks, which the ISO 9660 directory record counts as one file extent.

| Offset | Width | Field |
| ------ | ----- | ----- |
| 0 | 8 | zisofs signature `37 e4 53 96 c9 db d6 07` |
| 8 | 4 | uncompressed length, little-endian |
| 12 | 1 | header size in 4-byte words, at least 4 |
| 13 | 1 | log2 of the block size: 15, 16, or 17 |
| 14 | 2 | reserved |

- The pointer table starts at `header_size * 4` and holds `block_count + 1` little-endian 32-bit offsets relative to the start of the extent.
- `block_count` is `ceil(uncompressed_length / 2^block_size_log2)`, or zero for an empty file.
- The first pointer is at least the end of the pointer table; each later pointer is greater than the one before it and no larger than the extent length; the last pointer equals the extent length.
- Each block between consecutive pointers is a complete zlib stream that expands to the block size, except the last, which expands to the remaining bytes.
- An incompressible block can be slightly larger than its uncompressed size, so the pointer offset, not the block size, bounds a compressed block.
- An empty file has no blocks and is a 20-byte extent: a 16-byte header and one pointer with value 20.

The zisofs flag bit in an ISO 9660 directory record is not used for detection here; the header signature identifies a compressed file.
The declared uncompressed length is bounded by the reader's `MAX_FILE_SIZE` (64 MiB) before any output buffer is allocated, so a compressed extent cannot expand without bound.

## Payload Filesystem: SquashFS

The type 2 payload is a SquashFS image. Its superblock begins at `payload_offset`.

| Field | Width | Notes |
| ----- | ----- | ----- |
| `s_magic` | 4 | `0x73717368`, the bytes `hsqs` in little-endian order |
| `inodes` | 4 | inode count |
| `mkfs_time` | 4 | creation timestamp |
| `block_size` | 4 | data block size, commonly 131072 |
| `fragments` | 4 | fragment count |
| `compression` | 2 | compression identifier |
| `block_log` | 2 | log2 of `block_size` |
| `flags` | 2 | filesystem flags |
| `no_ids` | 2 | uid/gid table entries |
| `s_major` / `s_minor` | 2 / 2 | format version |
| `root_inode` | 8 | packed root inode reference |
| `bytes_used` | 8 | filesystem size in bytes |
| `id_table_start` | 8 | uid/gid lookup table start |
| `xattr_id_table_start` | 8 | extended attribute table start |
| `inode_table_start` | 8 | inode table start |
| `directory_table_start` | 8 | directory table start |
| `fragment_table_start` | 8 | fragment table start |
| `lookup_table_start` | 8 | export (NFS) table start |

Compression identifiers in the `compression` field are:

| Value | Compression |
| ----- | ----------- |
| 1 | gzip (zlib) |
| 2 | lzma |
| 3 | lzo |
| 4 | xz |
| 5 | lz4 |
| 6 | zstd |

Additional constants used by a reader:

- Metadata blocks are at most `SQUASHFS_METADATA_SIZE` = 8192 bytes.
- Data blocks are at most `SQUASHFS_FILE_MAX_SIZE` = 1048576 bytes.
- A missing value is `SQUASHFS_INVALID` (`0xffffffffffff`) or `SQUASHFS_INVALID_BLK` (`-1`).
- Inode types include `DIR=1`, `FILE=2`, `SYMLINK=3`, `LDIR=8`, `LREG=9`, and `LSYMLINK=10`.
- `root_inode` is a packed reference: the upper bits index a metadata block and the low 16 bits give the offset within it.

The reference implementations read the payload through libsquashfuse rather than a private SquashFS implementation.

## Desktop Integration

The software inside an AppImage may integrate with the host desktop, but it should ask the user first.

Desktop integration should be skipped when any of these hold:

- A file `$XDG_DATA_HOME/appimagekit/no_desktopintegration` exists.
- A file `/usr/share/appimagekit/no_desktopintegration` exists.
- A file `/etc/appimagekit/no_desktopintegration` exists.
- A process named `appimaged` is running.
- The environment variable `$DESKTOPINTEGRATION` is non-empty.

The specification's reason for these is unsolicited integration: a file that integrates itself
into the desktop on first run, or a daemon that integrates everything it finds, is doing work
nobody asked for. An integration that a person starts by clicking Integrate is the explicit
permission the same section asks for, so this project **detects all five conditions and reports
them as warnings** without refusing to work — see `13-sandboxing-appimages.md` for the related
question of running the file under isolation. `integration_optout_o` and
`desktop_integration_optouts()` in `sources/integration/` are the implementation, and
`tests/desktop_integration_optout_test.cpp` exercises every condition including the two paths
no test can create under `/usr` or `/etc`.

A static runtime must support `TARGET_APPIMAGE`; when it names an existing path, the runtime uses that filesystem image instead of its own appended one.

## Consequences for the Reader

The AppImage reader in this project parses the container natively and does not depend on libappimage.

- Detect the file type from the ELF magic and the AppImage magic at offset 8.
- Report ELF class, byte order, machine, entry point, and the payload offset and size.
- Compare the ELF class, byte order, and machine with the host, and report whether the image can run here.
- Read the section header string table to expose `.upd_info` and `.sha256_sig`.
- Parse the SquashFS superblock at the payload offset and report its compression and table layout.
- Traverse the SquashFS payload enough to list the root directory and read the embedded `*.desktop` file and `.DirIcon`.
- Read uncompressed, gzip, lzma, lzo, lz4, xz, and zstd metadata and data blocks, including files stored in fragments.
- lzo, lz4, and zstd are optional: the reader decompresses each when its decoder library is present at build time, and reports the compression as unsupported otherwise.
- For a type 1 image, read the ISO 9660 primary volume descriptor, traverse directories with Rock Ridge names (`NM`), symlinks (`SL`), and POSIX modes (`PX`), and read the embedded `*.desktop` file and `.DirIcon` the same way.
- For a type 1 image, decompress zisofs files block by block after validating the header and pointer table, and report the uncompressed length in directory entries and stat results.
- Refuse a zisofs file whose declared uncompressed length exceeds `MAX_FILE_SIZE` before allocating its output buffer, and report malformed headers, bad pointers, trailing extent data, and corrupt blocks as errors.
- For a type 1 image, read update information from the ISO 9660 primary volume descriptor's Application Use field (512 bytes at offset 33651 from the payload).

File name conventions are recommendations, not requirements; the reader must not depend on the `.AppImage` extension.

## Verification

- Spec facts: verified 2026-09-21 against the AppImage Specification working draft and the libappimage sources.
- Payload offset algorithm: verified 2026-09-21 against `ElfFile.cpp` and `runtime.c`.
- SquashFS structures: verified 2026-09-21 against `squashfs_fs.h` from squashfs-tools 4.6.1.
- zisofs layout: verified 2026-12-20 against extents produced by `mkzftree` 1.0.7 and `genisoimage -z` 1.1.11 on this host.
- Tooling on this host: `mksquashfs` and `unsquashfs` version 4.6.1 (2023-03-25); `mkzftree` 1.0.7; `genisoimage` 1.1.11.
</content>
