# Installing aMule

## Requirements

aMule is built with [CMake](https://cmake.org). You'll need at least the
following packages:

| Package   | Minimum version | Notes                             |
| --------- | --------------- | --------------------------------- |
| CMake     | 3.12            |                                   |
| zlib      | 1.2.3           |                                   |
| wxWidgets | 3.2.0           | 3.2 branch or newer               |
| Crypto++  | 8.1             | classic or cryptopp-modern        |
| Boost     | 1.74            | headers only; only `asio` is used |
| ngtcp2    | 1.0             | with its GnuTLS crypto library (`libngtcp2_crypto_gnutls`); for QUIC |
| GnuTLS    | 3.7.2           | for QUIC                          |

QUIC is on by default, so configure fails without ngtcp2 and GnuTLS. Debian 13
and Ubuntu 26.04 package them as `libngtcp2-dev`, `libngtcp2-crypto-gnutls-dev`
and `libgnutls28-dev`. Install all three: the crypto library package does not
pull in `libngtcp2-dev`. Ubuntu 24.04 packages only ngtcp2 0.12: build ngtcp2
from its release tarball, as `.github/actions/ngtcp2` does, or configure with
`-DENABLE_QUIC=NO` to build without QUIC. NAT traversal then runs over uTP
alone.

To build it on Ubuntu 24.04 (this needs `libgnutls28-dev`):

```bash
wget https://github.com/ngtcp2/ngtcp2/releases/download/v1.27.0/ngtcp2-1.27.0.tar.xz
tar -xf ngtcp2-1.27.0.tar.xz && cd ngtcp2-1.27.0
cmake -B build -DCMAKE_BUILD_TYPE=Release -DENABLE_GNUTLS=ON -DENABLE_OPENSSL=OFF \
      -DBUILD_TESTING=OFF
cmake --build build -j"$(nproc)" && sudo cmake --install build && sudo ldconfig
```

To use a separate Boost installation, pass
`-DBoost_DIR=/path/to/boost/lib/cmake/Boost-<version>`. Use a fresh build
directory when you switch installations.

The Crypto++ row accepts either the classic
[weidai11/cryptopp](https://github.com/weidai11/cryptopp) library (minimum
8.1, for ChaCha20-Poly1305) or the
[cryptopp-modern](https://github.com/cryptopp-modern/cryptopp-modern) fork (any
release — it is based on 8.9.0, so every release clears the minimum). The cmake
check disambiguates the two by `CRYPTOPP_VERSION`, which the fork encodes as a
calendar version.

### Optional dependencies

| Package                    | Minimum | What it enables                                                          |
| -------------------------- | ------- | ------------------------------------------------------------------------ |
| `libgd`                    | 2.0.0   | statistics images in `cas`                                               |
| `libupnp`                  | 1.6.6   | UPnP port forwarding                                                     |
| `libmaxminddb`             | 1.0     | country flags + IP→country mapping ([docs/IP2Country.md](IP2Country.md)) |
| `gettext`                  | 0.11.5  | native-language support (NLS)                                            |
| `libayatana-appindicator3` | —       | **Linux only.** StatusNotifierItem tray icon                             |

Without `libayatana-appindicator3` the tray falls back to the legacy
`GtkStatusIcon` API, which GNOME Shell dropped in 3.26 and wlroots
compositors don't implement (silently invisible on Fedora / vanilla GNOME /
Sway). Such builds offer the tray icon only when wxWidgets finds a system
tray: an X11 tray, or a StatusNotifierItem host when wxWidgets 3.2.12+ is
built with AppIndicator support. Apt: `libayatana-appindicator3-dev`; RPM:
`libayatana-appindicator-gtk3-devel`.

### Linux-only note: glib-2.0 dev headers

The GUI build calls `g_set_prgname()` to bind the Wayland `wl_app_id` to
the `.desktop` filename, so glib-2.0 dev headers must be visible to
pkg-config. wxGTK transitively depends on glib but distro packaging
doesn't always pull the dev headers as a hard dep — install
`libglib2.0-dev` (Debian/Ubuntu) or `glib2-devel` (Fedora/RPM) explicitly
if pkg-config can't find `glib-2.0`.

### Unicode

aMule is unicode-only; wxWidgets must be built with unicode support
(this is the default since wx 3.0).

## Compiling aMule

The typical build is:

```sh
cmake -B build -DBUILD_MONOLITHIC=YES -DBUILD_REMOTEGUI=YES
cmake --build build -j"$(nproc)"
sudo cmake --install build
```

By default files are installed under `/usr/local`:

| What                 | Where                                                 |
| -------------------- | ----------------------------------------------------- |
| Binaries             | `/usr/local/bin/`                                     |
| Translation catalogs | `/usr/local/share/locale/<lang>/LC_MESSAGES/amule.mo` |
| Data files, docs     | `/usr/local/share/amule/`                             |
| Desktop entries      | `/usr/local/share/applications/`                      |
| Icon                 | `/usr/local/share/icons/hicolor/128x128/apps/`        |

Pass `--prefix=<dir>` to `cmake -B build` (or to `cmake --install`) to
install somewhere other than `/usr/local`. Installing under `$HOME/.local`
is useful during development — no `sudo` required and easy to clean up:

```sh
cmake --install build --prefix=$HOME/.local
```

Platform-specific notes (Homebrew paths on macOS, MSYS2 packages on
Windows, etc.) live in
[`.github/workflows/ccpp.yml`](../.github/workflows/ccpp.yml), which is
the authoritative reference used by CI.

### Windows

Build in an MSYS2 shell: **CLANG64** for x64 or **CLANGARM64** for ARM64.
CI and the release packages use these two. Their packages start with
`mingw-w64-clang-x86_64-` and `mingw-w64-clang-aarch64-`.

Do not use MSYS2's `wxwidgets3.4-msw`: it is a UTF-8-only build of
wxWidgets, and aMule stops at startup with "This program requires UTF-8
locale to run". MSYS2 no longer has `wxwidgets3.3-msw`. Build wxWidgets
with `packaging/windows/build-wx.sh` and unpack the result into
`$MINGW_PREFIX`, as CI does. wxWidgets 3.3 or later is needed for the
system light and dark appearance.

MSYS2's CMake always brings in MSYS2's own ngtcp2. To build with the version
that the packages use, run `packaging/windows/build-ngtcp2.sh PREFIX` and put
`PREFIX/lib/pkgconfig` first in `PKG_CONFIG_PATH`. `packaging/windows/build.sh`
does this for you.

MINGW64 is not supported: MSYS2 deprecated it and no longer packages
wxWidgets for it. CI does not test UCRT64.

## Uninstalling

CMake records every installed file in `build/install_manifest.txt`. Use
it to remove them:

```sh
sudo xargs rm -f < build/install_manifest.txt
```

If you installed under `$HOME/.local` no `sudo` is needed:

```sh
xargs rm -f < build/install_manifest.txt
```

### Linux-only icon-cache step

`cmake --install` ships `org.amule.aMule.png` into
`<prefix>/share/icons/hicolor/128x128/apps/`. Distro packages (`.deb` /
`.rpm`) refresh the GTK icon-theme cache automatically via post-install
scriptlets; a raw `cmake --install` does not. If the launcher / dock /
tray shows a generic placeholder ("three dots", question mark, etc.)
instead of the aMule mule icon immediately after install, refresh the
cache manually:

```sh
gtk-update-icon-cache -f -t <prefix>/share/icons/hicolor/
```

GNOME Shell's inotify watcher does pick up the new icons on its own
within a few seconds, so this is best-effort — the icon usually resolves
without the manual command.

## Build options

Common `-D` options (`YES` / `NO` unless noted otherwise):

| Option                   | Default | Effect                                                                   |
| ------------------------ | ------- | ------------------------------------------------------------------------ |
| `BUILD_MONOLITHIC`       | YES     | aMule GUI                                                                |
| `BUILD_REMOTEGUI`        | NO      | `amulegui` — remote control GUI                                          |
| `BUILD_DAEMON`           | NO      | `amuled` — headless daemon                                               |
| `BUILD_AMULECMD`         | NO      | `amulecmd` — CLI client for the daemon                                   |
| `BUILD_AMULEAPI`         | NO      | `amuleapi` — REST API + SSE daemon ([docs/QUICKSTART-AMULEAPI.md](QUICKSTART-AMULEAPI.md)) |
| `BUILD_ED2K`             | YES     | `ed2k` — queue `ed2k://` and magnet links from the command line          |
| `BUILD_CAS`              | NO      | `cas` — C statistics tool                                                |
| `BUILD_WXCAS`            | NO      | `wxCas` — GUI statistics tool                                            |
| `BUILD_ALC`              | NO      | aMuleLinkCreator GUI                                                     |
| `BUILD_ALCC`             | NO      | aMuleLinkCreator console                                                 |
| `BUILD_FILEVIEW`         | NO      | console file viewer (experimental)                                       |
| `BUILD_EVERYTHING`       | NO      | every program above (`cas` only on Unix)                                 |
| `BUILD_TESTING`          | NO      | unit tests, run with `ctest` ([unittests/README](../unittests/README))    |
| `ENABLE_NLS`             | YES     | native-language support (gettext)                                        |
| `BUNDLE_WX_CATALOGS`     | ON on macOS and Windows, OFF elsewhere | ship wxWidgets' own translations (menu items such as Cut and Copy, dialog labels) with aMule's. Elsewhere the system's wxWidgets package provides them; the AppImage build turns this on. Needs `ENABLE_NLS`. Configure fails if wxWidgets has no `share/locale` directory; set `NO` to build without them |
| `ENABLE_UPNP`            | YES     | UPnP port forwarding                                                     |
| `ENABLE_IP2COUNTRY`      | YES     | libmaxminddb country flags ([docs/IP2Country.md](IP2Country.md))         |
| `ENABLE_UTP`             | YES     | uTP over IPv4 and IPv6 in `amule` and `amuled`: datagram framing, inbound streams, and dialing a peer that advertises uTP. With `ENABLE_NAT_TRAVERSAL`, it also dials forwarded NAT callbacks; `OP_HELLO` remains the peer-identity authority |
| `ENABLE_QUIC`            | YES     | the QUIC transport in `amule` and `amuled` ([docs/NAT_T_Protocol.md](NAT_T_Protocol.md)). Needs ngtcp2 with its GnuTLS crypto library ([Requirements](#requirements)): without them, configure fails and names `-DENABLE_QUIC=NO`. A build without `amule` and `amuled` leaves it off |
| `ENABLE_NAT_TRAVERSAL`   | YES     | NAT traversal between two LowID clients, over uTP or QUIC: ed2k-server's hole punch, the NAT callback and the Kad buddy rendezvous. Called `ENABLE_NATT_SERVER_COORDINATION` in 3.2.0; the old name still works once, with a deprecation notice. Needs `ENABLE_UTP` or `ENABLE_QUIC`; configure fails without both. With QUIC alone it reaches only peers with QUIC: eMuleQt, and eMuleAI and aMule built with it. With both, a dial tries QUIC first and then uTP, or uTP first with the Connection preference "Preferred transport" (`NatTPreferredTransport=1` in `amule.conf`). See [docs/NAT_T_Protocol.md](NAT_T_Protocol.md). |
| `ENABLE_IPV6`            | YES     | native IPv6: a dual-stack ed2k TCP listener, outbound IPv6 dials, and our IPv6 address advertised to peers and servers. The listener is dual stack by default and falls back to IPv4 where IPv6 is unavailable. Settings: [docs/IPv6.md](IPv6.md); server sources: [docs/IPv6_Server_Sources.md](IPv6_Server_Sources.md) |
| `ENABLE_MMAP`            | YES     | compile the mmap file-I/O path where the platform has it. Its use is a runtime preference, off by default. Set `NO` to leave the code out, for example in sanitizer builds |
| `ENABLE_BFD`             | YES     | resolve backtrace symbols in-process with libbfd. With `NO`, crash backtraces use `backtrace_symbols()` and an external `addr2line` |
| `TRANSLATED_MANPAGES`    | YES     | render and install translated manpages with `po4a` at build time. Needs `ENABLE_NLS`; skipped with a notice when `po4a` is not found |
| `ENABLE_CCACHE`          | AUTO    | use ccache as compiler launcher when found (`AUTO`/`ON`/`OFF`); set `OFF` for distro builds that manage ccache themselves, `ON` to hard-fail if ccache is missing |
| `ENABLE_MEDIA_PROBE`     | ON      | build the `amule-media-probe` helper (own container parsers, no dependencies), installed to `libexec/amule` (`bin` on Windows); `OFF` omits media extraction |
| `ENABLE_VERSION_CHECK`   | ON      | compile in the in-app new-version check (startup notification, the "Check for new version at startup" preference, and the About dialog's "Check for updates" button). Packagers shipping aMule via an OS package manager want `OFF`, so nothing contacts GitHub and the distro's package manager owns updates |
| `USE_SYSTEM_PICOJSON`    | OFF     | use a system-installed `picojson.h` instead of the bundled copy           |
| `ENABLE_COVERAGE`        | OFF     | instrument every target to count the lines and branches a run reaches, for tests and lab runs. Needs Clang or GCC. See [Coverage](#coverage) |
| `DOWNLOAD_AND_BUILD_DEPS` | OFF    | download and build missing dependencies. Needs Git and CMake 3.14       |

With `ENABLE_IPV6`, the existing UPnP forwarding preference also permits PCP to request IPv6 firewall pinholes for the ed2k TCP port and the client UDP port. PCP does not require `ENABLE_UPNP` or an IGD2 gateway. A mapping alone does not prove inbound reachability.

Sharing and using file repair hashes (AICH) over Kad is enabled by default
whenever `KadProtocol10` has not been saved in `amule.conf`, including
configurations upgraded from aMule 3.1.0. An explicitly saved choice is
preserved. This runtime preference can be changed through Preferences, EC
or amuleapi.

### Experimental options

`ENABLE_ALL_EXPERIMENTAL` (`OFF` by default) compiles in every unfinished feature. There is none at the moment.

For the full list of options:

```sh
cmake -LAH -B build | less
```

### Coverage

`ENABLE_COVERAGE` counts which lines and branches the tests and lab runs reach. Use it with `-DCMAKE_BUILD_TYPE=Debug`: optimisation merges and drops branches. A process writes its counts when it exits, so stop `amuled` normally, not with `SIGKILL`.

With Clang (Apple Clang too), each process writes a raw profile to the file `LLVM_PROFILE_FILE` names, where `%p` stands for its process ID. Merge the profiles of every run, then report:

```sh
LLVM_PROFILE_FILE="$PWD/cov/%p.profraw" ./build/src/amuled
llvm-profdata merge -o cov.profdata cov/*.profraw
llvm-cov report ./build/src/amuled -instr-profile=cov.profdata
llvm-cov show ./build/src/amuled -instr-profile=cov.profdata -show-branches=count src/DownloadClient.cpp
```

On macOS, run the tools through `xcrun`.

With GCC, each object file gets a `.gcda` file beside its `.gcno` in the build tree, and the counts of every process add up there. A process that cannot write the build tree writes no counts: set `GCOV_PREFIX` to a directory it can write (and `GCOV_PREFIX_STRIP` to remove leading directories), and copy the files back beside the `.gcno` files. Then run `gcov -b -o <object directory> <source>`.

## Refreshing translated manpages (maintainers / translators)

The translated manpages are not tracked in git. The build renders them
from the English masters (`docs/man/*.1.in` and
`src/utils/*/docs/*.1.in`) and `docs/man/po/manpages-LANG.po`, with
`po4a` (see `TRANSLATED_MANPAGES` above).

After you edit an English master, regenerate the manpage template from
the top of the source tree:

```sh
./scripts/update-manpages-po.sh
```

This rewrites `docs/man/po/manpages.pot`. Commit it, but not the
`docs/man/po/manpages-LANG.po` catalogs: Weblate merges the template into
them. `--all` also merges it into every catalog locally.

## Links

* Detailed build and usage information: <https://amule-org.github.io/docs>
* Forum for questions, bug reports, etc: <https://github.com/amule-org/amule/discussions>
* Upstream issue tracker: <https://github.com/amule-org/amule/issues>
