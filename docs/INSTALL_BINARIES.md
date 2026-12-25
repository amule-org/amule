# Installing aMule from binaries

Pre-built binaries are the simplest way to run aMule on Linux,
macOS, and Windows. Native packages for every supported platform
ship on the [Releases page][rel].

For building from source, see [INSTALL.md](INSTALL.md).

[rel]: https://github.com/amule-org/amule/releases/latest


## Contents

- [Linux](#linux)
  - [Debian and Ubuntu (APT repository)](#debian-and-ubuntu-apt-repository)
  - [AppImage](#appimage)
  - [Flatpak](#flatpak)
  - [Static binaries (headless)](#static-binaries-headless)
  - [Distro packages](#distro-packages)
- [macOS](#macos)
- [Windows](#windows)
  - [NSIS installer (recommended)](#nsis-installer-recommended)
  - [Portable .zip](#portable-zip)
- [Verifying the download](#verifying-the-download)
- [Running the headless tools](#running-the-headless-tools)
  - [Windows NSIS installer](#windows-nsis-installer)
  - [Windows portable .zip](#windows-portable-zip)
  - [macOS .dmg](#macos-dmg)
  - [Linux APT packages](#linux-apt-packages)
  - [Linux AppImage](#linux-appimage)
  - [Linux Flatpak](#linux-flatpak)
  - [Linux static tarball](#linux-static-tarball)


## Linux

Pick the package for your system:

| Your system | Package |
|---|---|
| Debian, Ubuntu, Raspberry Pi OS (64-bit), or a distro based on them | [APT repository](#debian-and-ubuntu-apt-repository): `apt upgrade` keeps aMule current |
| Any other distro with a desktop | [AppImage](#appimage): one file, no install |
| Any distro, with aMule in a sandbox | [Flatpak](#flatpak) |
| A NAS, a server or a container | [Static binaries](#static-binaries-headless): daemon, command line and Web UI |

### Debian and Ubuntu (APT repository)

Our APT repository has aMule for Debian 12 and 13 and Ubuntu 22.04,
24.04, 26.04 and 26.10. Raspberry Pi OS (64-bit) uses the Debian
packages; the 32-bit edition is not supported. `apt upgrade` then
keeps aMule current, and the packages replace the older aMule from
your distro.

1. Add the repository (once). This script from our host, Cloudsmith,
   adds the repository key and source, then runs `apt-get update`:

   ```sh
   curl -1sLf 'https://dl.cloudsmith.io/public/amule-org/amule/setup.deb.sh' | sudo -E bash
   ```

   On a distro based on Ubuntu, such as Linux Mint or Pop!_OS, give
   the script the Ubuntu release that yours is based on:

   ```sh
   . /etc/os-release
   curl -1sLf 'https://dl.cloudsmith.io/public/amule-org/amule/setup.deb.sh' | sudo -E distro=ubuntu codename=$UBUNTU_CODENAME bash
   ```

   On LMDE, write `distro=debian codename=$DEBIAN_CODENAME`. If
   `curl` is missing, install it first: `sudo apt install curl`.

   <details>
   <summary>Add the repository without the script</summary>

   Use these commands or the script, not both: the two give the key
   different names, and `apt update` then stops with an error.

   ```sh
   sudo install -d /etc/apt/keyrings
   sudo curl -fsSLo /etc/apt/keyrings/amule.asc https://dl.cloudsmith.io/public/amule-org/amule/gpg.key
   . /etc/os-release
   echo "deb [signed-by=/etc/apt/keyrings/amule.asc] https://dl.cloudsmith.io/public/amule-org/amule/deb/$ID $VERSION_CODENAME main" | sudo tee /etc/apt/sources.list.d/amule.list
   sudo apt update
   ```

   On a distro based on Ubuntu, write `ubuntu $UBUNTU_CODENAME`
   instead of `$ID $VERSION_CODENAME`. On LMDE, write
   `debian $DEBIAN_CODENAME`.

   </details>

2. Check that apt takes aMule from our repository:

   ```sh
   apt policy amule
   ```

   The candidate must be a 3.x version from `dl.cloudsmith.io`. If it
   comes from your distro instead, our repository has no packages for
   the release that step 1 found. On a distro based on Ubuntu or Debian,
   do step 1 again and give the release as shown there. On any other
   system, use the [AppImage](#appimage).

3. Install the packages you need:

   ```sh
   sudo apt install amule            # desktop client
   sudo apt install amule-daemon     # amuled and amuleapi, for a headless machine
   ```

   | Package | Contents |
   |---|---|
   | `amule` | The desktop client |
   | `amule-daemon` | `amuled`, and `amuleapi` with its web interface |
   | `amule-utils` | `amulecmd`, `ed2k`, `alcc`, `cas` |
   | `amule-utils-gui` | `amulegui` (remote control), `alc`, `wxcas` |

**Nightly builds:** for testers, a nightly repository has a build of
the latest development code, kept for 14 days. Run the same script
from `amule-nightly` in place of `amule`. Without the script, write
`amule-nightly` in place of `amule` in both URLs and in the two file
names. A nightly is newer than the release it follows, so with both
repositories apt installs the newest of the two.

The packages include no system service: start `amuled` as your own
user, as shown in [Linux APT packages](#linux-apt-packages).

[![OSS hosting by Cloudsmith](https://img.shields.io/badge/OSS%20hosting%20by-cloudsmith-blue?logo=cloudsmith&style=flat-square)](https://cloudsmith.com)

### AppImage

A single self-contained binary that runs on any modern distro
(glibc ≥ 2.35). Both `x64` and `arm64` builds are published.

1. Download `aMule-<version>-Linux-<arch>.AppImage` from the
   [Releases page][rel].
2. Make it executable and run:

   ```sh
   chmod +x aMule-*-Linux-*.AppImage
   ./aMule-*-Linux-*.AppImage
   ```

On first launch aMule offers to integrate with your desktop: menu
entries for aMule and aMuleGUI, icons, the `.emulecollection` file
type, and command symlinks in `~/.local/bin`. It is opt-in and
reversible, and a declined offer and the "Don't ask again" choice are
remembered.

**Pitfall — FUSE missing:** if the AppImage exits immediately with
`AppImages require FUSE to run`, install it:

* Debian / Ubuntu: `sudo apt install libfuse2t64` (or `libfuse2`)
* Fedora: `sudo dnf install fuse`
* Arch: `sudo pacman -S fuse2`

### Flatpak

Sandboxed install via `flatpak`. Both `x64` and `arm64` builds
are published.

1. Download `aMule-<version>-Linux-<arch>.flatpak` from the
   [Releases page][rel].
2. Install and run:

   ```sh
   flatpak install --user aMule-*.flatpak
   flatpak run org.amule.aMule
   ```

The Flatpak runs against the GNOME Platform 51 runtime, but the
manifest grants `--filesystem=home` so aMule has full access to
your home directory and stores state in `~/.aMule/` — the same
path as a native install. Existing config, shared files, and
partfiles from a previous non-Flatpak install are picked up
automatically.

### Static binaries (headless)

A self-contained tarball for running aMule without a desktop: a
NAS, a VPS, a container, or any Linux too old or too minimal to
satisfy the AppImage. The binaries are built against musl and
linked fully static, so they depend on no shared library at all -
not wxWidgets, not Boost, not Crypto++, not even libc. Both `x64`
and `arm64` builds are published.

1. Download `aMule-<version>-Linux-<arch>-static.tar.gz` from the
   [Releases page][rel].
2. Unpack and run:

   ```sh
   tar xzf aMule-*-Linux-*-static.tar.gz
   cd aMule-*-Linux-*-static
   ./amuled
   ```

What is in it:

* `amuled` - the headless daemon.
* `amulecmd` - the command-line client, for driving the daemon.
* `amuleapi` - the REST + SSE daemon, which also serves the Web UI.
* `amule-media-probe` - the helper `amuled` runs to read the length,
  bitrate, codec and tags of shared media files. Keep it next to
  `amuled`.
* `amuleapi-static/` - the Web UI itself. `amuleapi` finds it next
  to its own executable, so keep it beside the binary; moving or
  renaming that directory leaves the API answering `/api/v1` and
  nothing on `/`.

What is **not** in it: the GUIs (`amule`, `amulegui`). This track
is daemon, CLI and API only. To drive it
from a desktop, run `amulegui` from any other package on your own
machine and point it at this daemon over External Connect, or open
the Web UI that `amuleapi` serves.

State lives in `~/.aMule/` exactly as it does for every other
package, so a static daemon picks up an existing config, shared
files and partfiles without conversion.

<a name="distro-packages-older-release"></a>

### Distro packages

Major distros ship aMule via their official repos. The available
version depends on the distro and its release: some carry recent
aMule releases, while others may offer an older version. Check
what your package manager offers and compare it with the
[Releases page][rel] if you want the latest upstream version.
Distro packages are maintained and updated by your distro.

* Debian / Ubuntu: `sudo apt install amule amule-daemon`. Stable
  releases often have an old version; our
  [APT repository](#debian-and-ubuntu-apt-repository) has the
  current one.
* Fedora: `sudo dnf install amule`


## macOS

A Universal2 `.dmg` covers both Apple Silicon and Intel Macs in
one download.

1. Download `aMule-<version>-macOS-universal2.dmg` from the
   [Releases page][rel].
2. Open the `.dmg`, drag `aMule.app` to `/Applications`.

**Pitfall — "aMule cannot be opened because the developer cannot
be verified":** the binary is unsigned (the project doesn't have
an Apple Developer Program subscription). The procedure to allow
it once depends on the macOS version.

**macOS 15 (Sequoia) and newer**

Apple removed the Control-click → Open bypass in macOS 15. The
supported path is now:

1. Double-click `aMule.app` — the warning dialog appears, click
   **Done** to dismiss.
2. Open **System Settings → Privacy & Security**.
3. Scroll to the security message about aMule being blocked, click
   **Open Anyway**.
4. Re-launch aMule and confirm in the dialog. macOS remembers the
   exception; subsequent launches go straight in.

**macOS 14 (Sonoma) and earlier**

* **Control-click `aMule.app` → Open → Open** in the dialog. macOS
  remembers the exception; subsequent launches go straight in.

**Terminal alternative (any macOS version)**

Strip the quarantine attribute, no UI clicks required:

```sh
xattr -d com.apple.quarantine /Applications/aMule.app
```


## Windows

Two flavours are published for both `x64` and `ARM64`: an **NSIS
installer** (Start-menu shortcuts and an uninstaller — the closest
match to a "normal" Windows install) and a **portable `.zip`**
(no install, run from anywhere). Both contain identical binaries
and dependencies. Pick whichever fits your workflow.

### NSIS installer (recommended)

1. Download `aMule-<version>-Windows-Setup-<arch>.exe` from the
   [Releases page][rel].
2. Run it. It installs for all users under `C:\Program Files\aMule\`
   (so it asks for admin rights), creates Start-menu shortcuts and an
   optional desktop shortcut, and registers an uninstaller in
   *Settings → Apps*.
3. Launch aMule from the Start menu or desktop shortcut.

The installer detects a previous aMule install at the same target
path and offers to upgrade it in place (config under
`%APPDATA%\aMule\` is preserved across upgrades; uninstall offers
an opt-in checkbox to remove user data).

### Portable .zip

A zipped tree that just needs unzipping. Same binaries as the
installer; useful for USB-stick / no-admin scenarios or for users
who prefer not to touch the registry.

1. Download `aMule-<version>-Windows-<arch>.zip` from the
   [Releases page][rel].
2. Unzip anywhere (e.g., `C:\Program Files\aMule\` or
   `%USERPROFILE%\amule\`).
3. Run `aMule.exe` (GUI) or `amuled.exe` (headless daemon). Keep
   `amule-media-probe.exe` in the same folder: the core runs it to
   read the length, bitrate, codec and tags of shared media files.

---

**Pitfall — Windows Defender SmartScreen "Windows protected your
PC":** the binaries are unsigned (both the installer and the
binaries inside the `.zip`). Click **More info** → **Run anyway**
to allow them. SmartScreen learns over time as more users run the
same release.

Both packages already bundle every dependency (wxWidgets, Boost
ASIO, Crypto++, libcurl with CA bundle); no separate runtime
install is needed.


## Verifying the download

GitHub serves all release artifacts over HTTPS, and the Releases
page lists the SHA-256 of each asset (click "Show" next to the
filename). To verify locally:

```sh
sha256sum aMule-*-*.AppImage                   # Linux
shasum -a 256 aMule-*-*.dmg                     # macOS
certutil -hashfile aMule-*.zip SHA256           # Windows portable
certutil -hashfile aMule-*-Windows-Setup-*.exe SHA256   # Windows installer
```

Compare against the value on the release page.


## Running the headless tools

aMule ships several binaries that share the same `~/.aMule/` state:
the GUI (`amule`), the headless daemon (`amuled`), the remote GUI
(`amulegui`), the REST API and Web UI (`amuleapi`), and the CLI
(`amulecmd`).
For day-to-day desktop use the GUI is enough; the rest are for
running aMule on a NAS / VPS / always-on box and connecting from
elsewhere.

The user-guide section
[Running aMule headless](README.md#running-amule-headless-amuled)
covers the first-run setup (EC password, daemon flags). Its example
commands assume `amuled` / `amulecmd` / `amulegui` / `amuleapi`
resolve on `$PATH`, which is true for a `make install` build but
not for any of the binary packages below — each one stages the
binaries differently.

### Windows NSIS installer

The installer drops every binary into `<InstallDir>\bin\`. The default
install dir is `C:\Program Files\aMule\`. Open PowerShell or
Command Prompt and invoke by full path:

```
"C:\Program Files\aMule\bin\amuled.exe" --full-daemon
"C:\Program Files\aMule\bin\amulecmd.exe" -h 127.0.0.1 -p 4712
"C:\Program Files\aMule\bin\amulegui.exe"
"C:\Program Files\aMule\bin\amuleapi.exe"
```

Add `<InstallDir>\bin` to `PATH` (System Properties → Environment
Variables) if you'd rather invoke them by bare name.

### Windows portable .zip

All binaries sit alongside each other in the unzipped folder. Open
PowerShell or Command Prompt in that folder and run them directly:

```
.\amuled.exe --full-daemon
.\amulecmd.exe -h 127.0.0.1 -p 4712
.\amulegui.exe
.\amuleapi.exe
```

### macOS .dmg

`aMule.app/Contents/MacOS/` holds the GUI plus `amuled`,
`amulecmd`, `amuleapi`, `ed2k` and the `cas`, `wxcas`,
`alc` and `alcc` utilities, and the `amule-media-probe` helper the core
runs to read media metadata; invoke them by full path:

```sh
/Applications/aMule.app/Contents/MacOS/amuled --full-daemon
/Applications/aMule.app/Contents/MacOS/amulecmd -h 127.0.0.1 -p 4712
/Applications/aMule.app/Contents/MacOS/amuleapi
```

`amulegui` ships as a separate `aMuleGUI.app` bundle in the `.dmg`
— drag both bundles to `/Applications` and double-click
`aMuleGUI.app`, or run
`/Applications/aMuleGUI.app/Contents/MacOS/aMuleGUI` from a
terminal.

To get the short command names back, drop symlinks into a directory
already on `$PATH`:

```sh
sudo ln -s /Applications/aMule.app/Contents/MacOS/amuled       /usr/local/bin/amuled
sudo ln -s /Applications/aMule.app/Contents/MacOS/amulecmd     /usr/local/bin/amulecmd
sudo ln -s /Applications/aMule.app/Contents/MacOS/amuleapi     /usr/local/bin/amuleapi
sudo ln -s /Applications/aMuleGUI.app/Contents/MacOS/aMuleGUI  /usr/local/bin/amulegui
```

### Linux APT packages

The packages install every tool on your `$PATH`:

```sh
amuled                        # start the daemon
amulecmd                      # drive it from the CLI
amuleapi                      # REST API + Web UI on http://localhost:4713
```

### Linux AppImage

The AppImage dispatches on its own filename — symlink it to the
tool name you want and invoke the symlink:

```sh
ln -s aMule-3.2.0-Linux-x64.AppImage amuled
./amuled --full-daemon

ln -s aMule-3.2.0-Linux-x64.AppImage amulecmd
./amulecmd -h 127.0.0.1 -p 4712

ln -s aMule-3.2.0-Linux-x64.AppImage amulegui
./amulegui
```

Arch suffixes on the symlink are tolerated in both the release-asset
spelling (`amuled-x64`, `amulecmd-arm64`) and the legacy uname spelling
(`amuled-x86_64`, `amulecmd-aarch64`), as is a trailing `.AppImage`.

### Linux Flatpak

The default command for `org.amule.aMule` is the GUI; pick a
different binary with `--command=`:

```sh
flatpak run --command=amuled    org.amule.aMule --full-daemon
flatpak run --command=amulecmd  org.amule.aMule -h 127.0.0.1 -p 4712
flatpak run --command=amulegui  org.amule.aMule
flatpak run --command=amuleapi  org.amule.aMule
```

The Flatpak grants `--filesystem=home`, so `~/.aMule/` is shared
with native installs and other package formats on the same machine.

### Linux static tarball

The one package that needs no path advice: `amuled`, `amulecmd`
and `amuleapi` sit together in the directory you unpacked, and
none of them resolve anything through `$PATH`. Run them from there
with `./amuled`, or put that directory on your `$PATH` yourself.

```sh
./amuled                      # start the daemon
./amulecmd                    # drive it from the CLI
./amuleapi                    # REST API + Web UI on http://localhost:4713
```

`amuleapi` serves the bundled Web UI from `amuleapi-static/` next
to the binary, so no extra download is needed for the web
interface. See [QUICKSTART-AMULEAPI.md](QUICKSTART-AMULEAPI.md)
for its first-run setup.
