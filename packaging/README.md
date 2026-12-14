# aMule packaging recipes

This tree builds aMule into the four user-facing distribution formats:
**AppImage**, **Flatpak**, **macOS Universal2 .dmg**, and **Windows
portable .zip**, plus a headless **fully static Linux daemon** tarball
(amuled + amulecmd + amuleapi, no runtime shared-library deps). All are
produced from a single `git` checkout plus per-platform tooling (Docker /
Homebrew / MSYS2).

The recipes are driven by [`.github/workflows/packaging.yml`](../.github/workflows/packaging.yml)
on GitHub Actions, but every script also runs locally — useful for
iteration, debugging, and producing one-off artifacts before a release.


## Tree layout

```
packaging/
├── linux/
│   ├── appimage/         AppImage recipe (Docker-driven)
│   ├── flatpak/          Flatpak manifest (template + generated yaml)
│   ├── static/           Fully static musl daemon recipe (Alpine Docker)
│   ├── build.sh          dispatcher — picks appimage, flatpak or static
│   └── versions.env      pinned tarball URLs + SHA256s for all three
├── macos/                macOS Universal2 .dmg recipe
└── windows/              Windows portable .zip recipe (MSYS2)
```

Each platform subdir has its own `README.md` with platform-specific
build instructions and design notes:

| Platform | Recipe doc                                                            | Output format         |
| -------- | --------------------------------------------------------------------- | --------------------- |
| Linux    | [`linux/appimage/README.md`](linux/appimage/README.md)                | `.AppImage` (single file, glibc ≥ 2.35) |
| Linux    | [`linux/flatpak/README.md`](linux/flatpak/README.md)                  | `.flatpak` (sandboxed, GNOME 51 runtime) |
| Linux    | [`linux/static/README.md`](linux/static/README.md)                    | `.tar.gz` (static musl daemon: amuled + amulecmd + amuleapi) |
| macOS    | [`macos/README.md`](macos/README.md)                                  | `.dmg` (Universal2, arm64 + x86_64) |
| Windows  | [`windows/README.md`](windows/README.md)                              | `.zip` (portable, MSYS2 runtime bundled) |


## Building one platform locally

Each recipe is a single shell script with one entrypoint:

```sh
# Linux AppImage (host arch — needs Docker)
packaging/linux/build.sh appimage

# Linux Flatpak (host arch — needs flatpak-builder + GNOME runtime)
packaging/linux/build.sh flatpak

# Linux fully static musl daemon tarball (host arch — needs Docker)
packaging/linux/build.sh static

# macOS Universal2 .dmg (needs Homebrew with deps installed)
packaging/macos/build.sh

# Windows portable .zip (needs MSYS2 in CLANG64 or CLANGARM64 shell)
packaging/windows/build.sh
```

Output always lands in `./dist/` at the repo root. Per-platform
prerequisites (which Homebrew packages, which MSYSTEM, which Docker
base image) live in the per-platform `README.md` and `versions.env`.


## Building all four via GitHub Actions

The `.github/workflows/packaging.yml` workflow builds every platform
in parallel on its native runner — no QEMU emulation. Matrix:

| Platform       | Runner                  | Notes |
| -------------- | ----------------------- | ----- |
| AppImage x86_64 / aarch64 | `ubuntu-22.04` / `ubuntu-22.04-arm` | glibc 2.35 baseline for compat |
| Flatpak x86_64 / aarch64  | `ubuntu-24.04` / `ubuntu-24.04-arm` | needs `appstream-compose` 1.0+ from 24.04 |
| Linux static x86_64 / aarch64 | `ubuntu-22.04` / `ubuntu-22.04-arm` | musl/Alpine Docker build; buildx gha layer cache |
| macOS arm64 / x86_64      | both on `macos-15`                  | x86_64 builds via Rosetta-emulated Homebrew at `/usr/local`; the legacy `macos-13` Intel runner is being retired by GitHub |
| macOS Universal2 .dmg     | `macos-15`                          | depends on the two macOS jobs; lipo-merges + ad-hoc-codesigns the result |
| Windows x64 / arm64       | `windows-2025` / `windows-11-arm`   | MSYS2 CLANG64 / CLANGARM64 |

Triggers:

* **Push to `master`** (or any `packaging**` branch) when packaging /
  source / cmake files change — keeps master always-shippable.
* **Manual `workflow_dispatch`** — with an `only=appimage,flatpak,
  macos,windows,linux-static` input for iterating on a single track.

Pull-request triggers are deliberately omitted to halve CI cost; if
you want to inspect a PR's artifacts before merging, dispatch the
workflow manually against the PR branch.


## Versions and dependency pins

`packaging/linux/versions.env`, `packaging/macos/versions.env`, and
`packaging/windows/versions.env` hold the tarball URLs, SHA256s, and
deployment-target values consumed by the recipes. Bumping a dep
version is a one-line edit in the right `versions.env`.

The `Dependency pins` job in the Packaging workflow, which releases also run,
lists the bundled dependencies in `linux/versions.env` that have a newer
upstream release and links their release notes. It also reports a newer Alpine
or GNOME runtime, an Alpine branch past its end of life, and a table of the
versions Homebrew and MSYS2 have for the same libraries. It never fails the
run. Run `python3 scripts/check-dependency-pins.py` to get the same report by
hand.

The Flatpak template takes every tarball from `linux/versions.env`, except
intltool and libdbusmenu, whose upstreams are inactive. The Flathub manifest
repeats those versions without variables, so a bump must update it too: the
pin checker's tests, which run on every pull request that touches packaging,
fail when the two differ.

Check that report before each release. If a newer release has security fixes,
update the version and SHA-256, then let the Packaging workflow rebuild the
bundles and rerun their media checks.

The Flatpak manifest is a template (`linux/flatpak/org.amule.aMule.yaml.in`);
`linux/build.sh` renders it via `envsubst` against `linux/versions.env`
to produce `linux/flatpak/org.amule.aMule.yaml`. Don't hand-edit the
generated `.yaml` — it gets overwritten on every build.


## What this repo does NOT ship

* `.spec` / `.deb` / Arch `PKGBUILD` files for distro packaging —
  distro maintainers handle those externally. This recipe set is
  upstream's "binary distribution" channel, complementary to distro
  packaging rather than replacing it.
* Code signing / notarization secrets. See `packaging/macos/sign.sh`
  for the stub; wiring up real Apple Developer credentials is a
  follow-up once the project obtains them.
* GitHub Releases. The current `packaging.yml` is a "PR sanity gate /
  master always-shippable" workflow; a tag-triggered `release.yml`
  that uploads to GitHub Releases is a planned follow-up.
