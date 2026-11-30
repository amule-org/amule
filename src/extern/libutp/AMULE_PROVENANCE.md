# libutp vendoring provenance

This directory is a partial snapshot of an upstream libutp revision, with the
local patches listed below applied. Nothing else here may be edited locally:
every local change is a file in [`patches/`](patches), applied to the snapshot.

| | |
| --- | --- |
| Upstream | <https://github.com/transmission/libutp> |
| Commit | `490874c44a2ecf914404b0a20e043c9755fff47b` |
| Commit date | 2024-11-16 |
| Version | 3.4 |
| License | MIT — see [`LICENSE`](LICENSE) |
| Local patches | 1, in [`patches/`](patches) (see [Local patches](#local-patches)) |

`transmission/libutp` rather than the original `bittorrent/libutp`: the original
is unmaintained, while Transmission's fork is still maintained and is the one
that carries the CMake packaging and the `libutp/` include prefix this vendoring
relies on.

## What is vendored, and what is not

[`SHA256SUMS`](SHA256SUMS) lists every vendored file. It covers exactly the
upstream paths selected below and not this file, so verification does not depend
on aMule-authored text.

Vendored: the library's sources and headers, its own `CMakeLists.txt` and
`config.cmake.in`, plus `LICENSE` and `README.md`.

Deliberately not vendored, because none of it is needed to build the library and
all of it would age independently of the pin: upstream's `.github/` CI,
`.gitignore`, `Makefile`, the Visual Studio project files and `prop_sheets/`, the
`ucat.c` sample and `parse_log.py`.

`libutp_inet_ntop.{cpp,h}` is kept even though it is only compiled on Windows,
since dropping a platform's source would make the snapshot no longer a snapshot.

## Local patches

Each patch is also proposed upstream, and is dropped once the pin includes it.
`SHA256SUMS` describes the files as patched; the patches are aMule-authored, like
this file, so it does not list them.

| Patch | Why | Upstream |
| --- | --- | --- |
| [`0001-window-floor-one-packet.diff`](patches/0001-window-floor-one-packet.diff) | LEDBAT could shrink `max_window` below one packet. With nothing in flight, the socket then waited for the retransmit timeout before it sent again: stalls of 1 to 5 s on a mobile uplink. The patch keeps the window at one packet or more, as RFC 6817 (`MIN_CWND`) and libtorrent do. | [transmission/libutp#20](https://github.com/transmission/libutp/pull/20) |

## Verifying this snapshot

```sh
git clone https://github.com/transmission/libutp /tmp/libutp-upstream
git -C /tmp/libutp-upstream checkout 490874c44a2ecf914404b0a20e043c9755fff47b

# with the local patches applied, every vendored file is byte-identical to it
cd src/extern/libutp
for p in patches/*.diff; do patch -s -p1 -d /tmp/libutp-upstream < "$p"; done
awk '{ print $2 }' SHA256SUMS | while read -r f; do
	cmp "$f" "/tmp/libutp-upstream/$f" || echo "DIFFERS: $f"
done

# and the manifest still describes this directory
shasum -a 256 -c SHA256SUMS
```

## Updating the pin

Re-run the copy for the paths in `SHA256SUMS`, apply the local patches upstream
does not have yet and remove the ones it has, regenerate the manifest, and update
both tables above in the same commit. A pin bump is its own commit: keeping
it separate from aMule code is what lets a reviewer diff it against upstream
instead of reading it.
