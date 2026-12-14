#!/bin/bash
# Single entry point for Linux packaging.
# Reads packaging/linux/versions.env (the only file you ever hand-edit)
# and produces the requested artifact.
#
# Usage:
#   packaging/linux/build.sh appimage [arch]   # arch = host (default), x86_64, aarch64
#   packaging/linux/build.sh flatpak           # render manifest + flatpak-builder

set -euo pipefail

usage() {
    cat >&2 <<EOF
usage: $0 <command> [args]

commands:
  appimage [arch]            produce .AppImage in dist/
                             arch: host (default) | x86_64 | aarch64
  flatpak [arch]             produce .flatpak bundle in dist/
                             arch: host (default) | x86_64 | aarch64
  static [arch]              produce a fully static musl daemon tarball
                             (amuled + amulecmd + amuleapi + amule-media-probe) in dist/
                             arch: host (default) | x86_64 | aarch64
  deb <suite> [channel] [arch]
                             produce .debs in dist/deb/<suite>[-<arch>]/out,
                             with a private wx
                             suite: debian12 | debian13 | ubuntu22.04 |
                                    ubuntu24.04 | ubuntu26.04 | ubuntu26.10
                             channel: release (default) | nightly
                             arch: host (default) | amd64 | arm64 | i386 |
                                   armhf | ppc64el | s390x | riscv64
                             (armhf and i386 off their native host need
                             setup-cross-arch; the rest are cross-built)
  validate [arch]            run amuled --version inside a fixed matrix
                             of distro Docker images to catch lib-load
                             regressions. arch: host (default) only —
                             cross-arch validation isn't possible
                             (AppImage runtime fails under QEMU).
  render-flatpak-manifest    just render the manifest, don't build
  all                        produce all 4 artifacts (appimage+flatpak,
                             both arches). Cross-arch needs setup.
  setup-cross-arch           one-time: install tonistiigi/binfmt for
                             docker cross-arch + Flatpak runtimes for
                             both arches. Requires --privileged docker.

Cross-arch builds (target arch != host arch) need 'setup-cross-arch'
to have been run once on this host. Native builds (target == host)
work without setup. Cross-arch is ~5-10× slower (QEMU emulation).
EOF
    exit 64
}

[[ $# -ge 1 ]] || usage

# Resolve repo root and packaging dir regardless of CWD.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
VERSIONS_ENV="${SCRIPT_DIR}/versions.env"

[[ -f "${VERSIONS_ENV}" ]] || {
    echo "fatal: ${VERSIONS_ENV} not found" >&2
    exit 1
}

# shellcheck disable=SC1090
set -a; source "${VERSIONS_ENV}"; set +a

target="$1"; shift || true

build_appimage() {
    # Resolve target arch. "host" (default) builds natively for the
    # current machine; x86_64/aarch64 build via QEMU emulation if not
    # native (slow — wx-from-source step takes ~30-50 min on aarch64-
    # emulating-x86_64 vs ~5 min native).
    local arch_in="${1:-host}"
    local target_arch
    case "${arch_in}" in
        host)    target_arch="$(uname -m)" ;;
        x86_64)  target_arch=x86_64 ;;
        aarch64) target_arch=aarch64 ;;
        *)       echo "fatal: unsupported arch '${arch_in}' (choose host|x86_64|aarch64)" >&2; exit 1 ;;
    esac

    # Map uname -m form -> Docker --platform form.
    local docker_platform
    case "${target_arch}" in
        x86_64)  docker_platform=linux/amd64 ;;
        aarch64) docker_platform=linux/arm64 ;;
    esac

    local image_tag="amule-appimage:${UBUNTU_BASE}-${target_arch}"
    echo "==> Building Docker image ${image_tag} (platform=${docker_platform})"

    # Pre-flight: cross-arch builds need tonistiigi/binfmt registered.
    # Run 'setup-cross-arch' once if missing — friendlier than letting
    # docker build fail mid-way with 'exec format error'.
    if [ "${target_arch}" != "$(uname -m)" ]; then
        local probe_image="alpine:latest"
        if ! docker run --rm --platform "${docker_platform}" \
                "${probe_image}" /bin/true 2>/dev/null; then
            echo "fatal: cross-arch build requested (target=${target_arch}, host=$(uname -m)) but binfmt not registered." >&2
            echo "       run once on this host: $0 setup-cross-arch" >&2
            exit 1
        fi
    fi
    # Optional buildx layer cache, mirroring the static track. CI sets
    # APPIMAGE_CACHE_SCOPE so the wxWidgets, pupnp and appindicator layers
    # persist across runs -- wx alone is minutes of compile that no ccache
    # covers, because it happens inside the image build. Unset = plain build.
    local -a cache_args=()
    if [[ -n "${APPIMAGE_CACHE_SCOPE:-}" ]]; then
        cache_args+=(--cache-from "type=gha,scope=${APPIMAGE_CACHE_SCOPE}")
        cache_args+=(--cache-to "type=gha,mode=max,scope=${APPIMAGE_CACHE_SCOPE}")
    fi

    # buildx rather than plain `docker build`: the gha cache backend needs
    # it. --load puts the image in the local daemon, which the docker run
    # below requires; it is a no-op on the default driver, so local dev
    # builds are unaffected.
    docker buildx build \
        --platform "${docker_platform}" \
        --build-arg "UBUNTU_BASE=${UBUNTU_BASE}" \
        --build-arg "WX_VERSION=${WX_VERSION}" \
        --build-arg "WX_SHA256=${WX_SHA256}" \
        --build-arg "LINUXDEPLOY_VERSION=${LINUXDEPLOY_VERSION}" \
        --build-arg "LINUXDEPLOY_GTK_SHA=${LINUXDEPLOY_GTK_SHA}" \
        --build-arg "LIBUPNP_VERSION=${LIBUPNP_VERSION}" \
        --build-arg "LIBUPNP_TARBALL_URL=${LIBUPNP_TARBALL_URL}" \
        --build-arg "LIBUPNP_SHA256=${LIBUPNP_SHA256}" \
        --build-arg "APPINDICATOR_VERSION=${APPINDICATOR_VERSION}" \
        --build-arg "APPINDICATOR_TARBALL_URL=${APPINDICATOR_TARBALL_URL}" \
        --build-arg "APPINDICATOR_SHA256=${APPINDICATOR_SHA256}" \
        --build-arg "NGTCP2_VERSION=${NGTCP2_LATEST_VERSION}" \
        --build-arg "NGTCP2_TARBALL_URL=${NGTCP2_LATEST_TARBALL_URL}" \
        --build-arg "NGTCP2_SHA256=${NGTCP2_LATEST_SHA256}" \
        -t "${image_tag}" \
        "${cache_args[@]}" \
        --load \
        "${SCRIPT_DIR}/appimage"

    echo "==> Building AppImage (${target_arch})"
    # HOST_UID/HOST_GID let the in-container script chown the produced
    # artifact back to the invoking user — Docker would otherwise leave
    # dist/ owned by root.
    # CCACHE_DIR: if set on the host, mount it at /ccache inside the
    # container and tell ccache (installed in the Dockerfile) to use
    # that path. CMakeLists.txt auto-detects ccache and wraps cmake's
    # CMAKE_<LANG>_COMPILER_LAUNCHER, so the build sees the cache
    # without any further wiring. When CCACHE_DIR is unset (local dev
    # users who haven't opted into caching), no mount happens and the
    # container build runs without ccache — same wall-clock as before.
    local -a ccache_args=()
    if [[ -n "${CCACHE_DIR:-}" ]]; then
        mkdir -p "${CCACHE_DIR}"
        ccache_args+=(-v "${CCACHE_DIR}:/ccache" -e "CCACHE_DIR=/ccache")
    fi
    docker run --rm \
        --platform "${docker_platform}" \
        --device /dev/fuse \
        --cap-add SYS_ADMIN \
        --security-opt apparmor:unconfined \
        -e "HOST_UID=$(id -u)" \
        -e "HOST_GID=$(id -g)" \
        -v "${REPO_ROOT}:/work" \
        "${ccache_args[@]}" \
        "${image_tag}"
}

# Render <APP_ID>.yaml.in → <APP_ID>.yaml.
# Done as a discrete subcommand so CI / Flathub can re-render without
# building. envsubst is part of gettext-base, present on every target.
render_flatpak_manifest() {
    local in="${SCRIPT_DIR}/flatpak/${APP_ID}.yaml.in"
    local out="${SCRIPT_DIR}/flatpak/${APP_ID}.yaml"
    [[ -f "${in}" ]] || {
        echo "fatal: ${in} not found" >&2
        exit 1
    }
    command -v envsubst >/dev/null || {
        echo "fatal: envsubst missing — install 'gettext-base' (Debian/Ubuntu) or 'gettext' (others)" >&2
        exit 1
    }
    echo "==> Rendering ${out}"
    AMULE_SOURCE_URL="${AMULE_SOURCE_URL:-https://github.com/amule-org/amule.git}" \
    AMULE_SOURCE_REF="${AMULE_SOURCE_REF:-branch: ${AMULE_REVISION}}" \
        envsubst < "${in}" > "${out}"
}

build_flatpak() {
    # Resolve target arch (same shape as build_appimage).
    local arch_in="${1:-host}"
    local target_arch
    case "${arch_in}" in
        host)    target_arch="$(uname -m)" ;;
        x86_64)  target_arch=x86_64 ;;
        aarch64) target_arch=aarch64 ;;
        *)       echo "fatal: unsupported arch '${arch_in}' (choose host|x86_64|aarch64)" >&2; exit 1 ;;
    esac

    # Pre-flight: cross-arch needs the GNOME runtime+SDK installed for
    # the target arch, and binfmt for the QEMU shim flatpak-builder
    # invokes. setup-cross-arch handles both.
    if [ "${target_arch}" != "$(uname -m)" ]; then
        if ! flatpak info --user --arch "${target_arch}" "org.gnome.Platform//${GNOME_RUNTIME_VERSION}" >/dev/null 2>&1; then
            echo "fatal: cross-arch flatpak build requested (target=${target_arch}) but org.gnome.Platform//${GNOME_RUNTIME_VERSION} not installed for that arch." >&2
            echo "       run once on this host: $0 setup-cross-arch" >&2
            exit 1
        fi
    fi

    # Build the committed checkout, just like the AppImage and static tracks.
    # Cloning this local repository includes the exact sources and notices under
    # review; fetching upstream master instead silently packaged a different app.
    local source_url source_commit
    source_url=$(python3 -c 'import pathlib, sys; print(pathlib.Path(sys.argv[1]).as_uri())' "${REPO_ROOT}")
    source_commit=$(git -C "${REPO_ROOT}" rev-parse HEAD)
    echo "==> Flatpak source: ${source_commit} from ${source_url} (committed files)"
    AMULE_SOURCE_URL="${source_url}" AMULE_SOURCE_REF="commit: ${source_commit}" render_flatpak_manifest
    local manifest="${SCRIPT_DIR}/flatpak/${APP_ID}.yaml"
    local statedir="${REPO_ROOT}/build-flatpak-${target_arch}"
    local repodir="${REPO_ROOT}/build-flatpak-${target_arch}-repo"
    local artifact_dir="${REPO_ROOT}/dist"
    mkdir -p "${artifact_dir}"

    # Cap module-build parallelism to half the host's CPU count.
    # Wx and aMule have C++ TUs that peak at ~1-2 GB RAM each; on
    # smaller VMs (≤8 GB RAM) full -j$(nproc) reliably OOM-kills the
    # build mid-way. Override per-host with FLATPAK_MAX_JOBS=N.
    local jobs="${FLATPAK_MAX_JOBS:-$(( $(nproc) / 2 ))}"
    [ "${jobs}" -lt 1 ] && jobs=1

    echo "==> flatpak-builder --arch=${target_arch} ${manifest} (FLATPAK_BUILDER_N_JOBS=${jobs})"
    cd "${SCRIPT_DIR}/flatpak"
    # --ccache enables ccache inside the sandbox; the cache lives at
    # ${CCACHE_DIR} when that env var is an absolute path, otherwise at
    # <state-dir>/ccache (default state-dir = <cwd>/.flatpak-builder).
    # CI sets CCACHE_DIR to a workspace path shared with the other
    # packaging jobs so a single actions/cache entry persists across runs.
    # Without --ccache the sandbox build doesn't see ccache even if the
    # host has one installed (the sandbox is intentionally isolated).
    FLATPAK_BUILDER_N_JOBS="${jobs}" flatpak-builder --user --force-clean \
        --arch="${target_arch}" \
        --ccache \
        --repo="${repodir}" \
        "${statedir}" "${manifest}"

    # Bundle to a single .flatpak file in dist/. Includes the version
    # string + arch in the filename so dist/ ends up with one bundle
    # per (arch, version) combo, parallel to the AppImage layout.
    # Filename uses the Windows-style x64 / arm64 arch label (#764) so
    # automation can pin by string across platforms; the --arch flag
    # passed to flatpak still uses the upstream x86_64 / aarch64 spelling.
    local version
    version=$(cd "${REPO_ROOT}" && git describe --tags --always --dirty 2>/dev/null || echo "snapshot")
    local arch_label
    case "${target_arch}" in
        x86_64)  arch_label=x64   ;;
        aarch64) arch_label=arm64 ;;
        *)       arch_label="${target_arch}" ;;
    esac
    local bundle="${artifact_dir}/aMule-${version}-Linux-${arch_label}.flatpak"
    echo "==> Bundling ${bundle}"
    flatpak build-bundle --arch="${target_arch}" \
        "${repodir}" "${bundle}" "${APP_ID}" "${AMULE_REVISION}"

    echo "==> Done: ${bundle}"
}

build_static() {
    # Fully static amuled/amulecmd/amuleapi (musl/Alpine). Unlike the
    # AppImage track (toolchain image + docker run over a repo mount), this
    # COPYs the checkout into the build and exports the binaries from a
    # scratch stage via buildx --output. Versions come from versions.env.
    local arch_in="${1:-host}"
    local target_arch
    case "${arch_in}" in
        host)    target_arch="$(uname -m)" ;;
        x86_64)  target_arch=x86_64 ;;
        aarch64) target_arch=aarch64 ;;
        *)       echo "fatal: unsupported arch '${arch_in}' (choose host|x86_64|aarch64)" >&2; exit 1 ;;
    esac

    local docker_platform arch_label
    case "${target_arch}" in
        x86_64)  docker_platform=linux/amd64; arch_label=x64   ;;
        aarch64) docker_platform=linux/arm64; arch_label=arm64 ;;
    esac

    # Pre-flight: cross-arch builds need tonistiigi/binfmt registered.
    if [ "${target_arch}" != "$(uname -m)" ]; then
        if ! docker run --rm --platform "${docker_platform}" alpine:latest /bin/true 2>/dev/null; then
            echo "fatal: cross-arch build requested (target=${target_arch}, host=$(uname -m)) but binfmt not registered." >&2
            echo "       run once on this host: $0 setup-cross-arch" >&2
            exit 1
        fi
    fi

    local artifact_dir="${REPO_ROOT}/dist"
    mkdir -p "${artifact_dir}"
    local outdir
    outdir="$(mktemp -d)"

    # Optional buildx layer cache — the ccache analogue for this track.
    # CI sets STATIC_CACHE_SCOPE so the dep layers (Crypto++ / wxWidgets /
    # pupnp / apk) persist via the gha backend; unset = plain build.
    local -a cache_args=()
    if [[ -n "${STATIC_CACHE_SCOPE:-}" ]]; then
        cache_args+=(--cache-from "type=gha,scope=${STATIC_CACHE_SCOPE}")
        cache_args+=(--cache-to "type=gha,mode=max,scope=${STATIC_CACHE_SCOPE}")
    fi

    echo "==> Building static binaries (${target_arch}, platform=${docker_platform})"
    docker buildx build \
        --platform "${docker_platform}" \
        -f "${SCRIPT_DIR}/static/Dockerfile" \
        --build-arg "ALPINE_STATIC_BASE=${ALPINE_STATIC_BASE}" \
        --build-arg "WX_VERSION=${WX_VERSION}" \
        --build-arg "WX_TARBALL_URL=${WX_TARBALL_URL}" \
        --build-arg "WX_SHA256=${WX_SHA256}" \
        --build-arg "CRYPTOPP_TAG_SUFFIX=${CRYPTOPP_TAG_SUFFIX}" \
        --build-arg "LIBUPNP_VERSION=${LIBUPNP_VERSION}" \
        --build-arg "LIBUPNP_TARBALL_URL=${LIBUPNP_TARBALL_URL}" \
        --build-arg "LIBUPNP_SHA256=${LIBUPNP_SHA256}" \
        --build-arg "APPINDICATOR_VERSION=${APPINDICATOR_VERSION}" \
        --build-arg "APPINDICATOR_TARBALL_URL=${APPINDICATOR_TARBALL_URL}" \
        --build-arg "APPINDICATOR_SHA256=${APPINDICATOR_SHA256}" \
        --build-arg "GMP_TARBALL_URL=${GMP_TARBALL_URL}" \
        --build-arg "GMP_SHA256=${GMP_SHA256}" \
        --build-arg "NETTLE_TARBALL_URL=${NETTLE_TARBALL_URL}" \
        --build-arg "NETTLE_SHA256=${NETTLE_SHA256}" \
        --build-arg "LIBTASN1_TARBALL_URL=${LIBTASN1_TARBALL_URL}" \
        --build-arg "LIBTASN1_SHA256=${LIBTASN1_SHA256}" \
        --build-arg "GNUTLS_TARBALL_URL=${GNUTLS_TARBALL_URL}" \
        --build-arg "GNUTLS_SHA256=${GNUTLS_SHA256}" \
        --build-arg "NGTCP2_TARBALL_URL=${NGTCP2_LATEST_TARBALL_URL}" \
        --build-arg "NGTCP2_SHA256=${NGTCP2_LATEST_SHA256}" \
        "${cache_args[@]}" \
        --output "type=local,dest=${outdir}" \
        "${REPO_ROOT}"

    # Belt-and-suspenders: the Dockerfile already gates on this, re-check here.
    local b
    for b in amuled amulecmd amuleapi amule-media-probe; do
        file "${outdir}/${b}" | grep -qE "statically linked|static-pie linked" \
            || { echo "fatal: ${b} is not statically linked" >&2; exit 1; }
    done

    # Filename mirrors the AppImage / Flatpak layout: one tarball per
    # (arch, version) using the x64 / arm64 label (#764).
    local version
    version=$(cd "${REPO_ROOT}" && git describe --tags --always --dirty 2>/dev/null || echo "snapshot")
    local stem="aMule-${version}-Linux-${arch_label}-static"
    mkdir -p "${outdir}/${stem}"
    for b in amuled amulecmd amuleapi amule-media-probe; do
        cp "${outdir}/${b}" "${outdir}/${stem}/"
    done
    cp "${REPO_ROOT}/LICENSE.md" "${REPO_ROOT}/docs/THIRDPARTY.md" "${outdir}/${stem}/"
    cp -R "${outdir}/licenses" "${outdir}/${stem}/"

    # The WebUI ships inside this bundle. amuleapi serves no assets of its
    # own, so a static-binary operator who fetched this tarball had a daemon
    # that answered /api/v1 and nothing on /, and had to find a separate
    # download to fix it -- which is why that separate amuleapi-frontend zip
    # existed and why it no longer needs to. amuleapi finds this copy on its own because it
    # looks next to its own executable (ResolveDefaultStaticDir), so the
    # directory name here is load-bearing -- it must stay `amuleapi-static`.
    local webui="${outdir}/${stem}/amuleapi-static"
    mkdir -p "${webui}"
    cp -R "${REPO_ROOT}/src/webapi/static/." "${webui}/"

    # Same guard the frontend-zip job uses: compare against git rather than
    # spot-checking filenames, so a new view, dictionary or image is covered
    # the day it lands instead of the day someone remembers to extend a list.
    local tracked packed
    tracked=$(cd "${REPO_ROOT}" && git ls-files src/webapi/static | wc -l | tr -d ' ')
    packed=$(find "${webui}" -type f | wc -l | tr -d ' ')
    if [ "${packed}" -ne "${tracked}" ]; then
        echo "fatal: bundled WebUI has ${packed} files, git tracks ${tracked}" >&2
        exit 1
    fi
    # An entry point that cannot load fails in the browser rather than here.
    local required
    for required in index.html css/app.css js/app.js; do
        if [ ! -s "${webui}/${required}" ]; then
            echo "fatal: bundled WebUI is missing ${required}" >&2
            exit 1
        fi
    done
    echo "==> Bundled WebUI: ${packed} files"

    local tarball="${artifact_dir}/${stem}.tar.gz"
    echo "==> Bundling ${tarball}"
    tar -czf "${tarball}" -C "${outdir}" "${stem}"
    rm -rf "${outdir}"
    echo "==> Done: ${tarball}"
}

build_deb() {
    # Native .debs against the suite's own libraries, except wx: the pinned
    # wx from versions.env is built as a private library. A release
    # build takes its version from ClientVersion.h; a nightly appends
    # +git<date>.<commit count>.<sha>, which sorts above that release and
    # below the next one. The count keeps two nightlies of one day in order.
    # DEB_SOURCE_REF picks the source to package, so a tag that predates
    # these packaging files can still be built.
    local ref="${DEB_SOURCE_REF:-HEAD}"
    local suite="${1:-}" channel="${2:-release}" arch="${3:-}"
    local image tag platform=() personality=() cross=()
    case "${suite}" in
        debian12)    image=debian:12;    tag=deb12 ;;
        debian13)    image=debian:13;    tag=deb13 ;;
        ubuntu22.04) image=ubuntu:22.04; tag=ubuntu22.04 ;;
        ubuntu24.04) image=ubuntu:24.04; tag=ubuntu24.04 ;;
        ubuntu26.04) image=ubuntu:26.04; tag=ubuntu26.04 ;;
        ubuntu26.10) image=ubuntu:26.10; tag=ubuntu26.10 ;;
        *) echo "fatal: unsupported suite '${suite}' (choose debian12|debian13|ubuntu22.04|ubuntu24.04|ubuntu26.04|ubuntu26.10)" >&2; exit 1 ;;
    esac

    local header upstream
    header="$(git -C "${REPO_ROOT}" show "${ref}:src/include/common/ClientVersion.h")"
    upstream="$(sed -n 's/^#define VERSION_MJR \([0-9]*\)$/\1/p' <<< "${header}").$(sed -n 's/^#define VERSION_MIN \([0-9]*\)$/\1/p' <<< "${header}").$(sed -n 's/^#define VERSION_UPDATE \([0-9]*\)$/\1/p' <<< "${header}")"
    case "${channel}" in
        release) ;;
        nightly)
            if [ "$(git -C "${REPO_ROOT}" rev-parse --is-shallow-repository)" = true ]; then
                echo "fatal: nightly versions count commits; fetch the full history first" >&2
                exit 1
            fi
            upstream+="+git$(git -C "${REPO_ROOT}" log -1 --format=%cd --date=format:%Y%m%d "${ref}")"
            upstream+=".$(git -C "${REPO_ROOT}" rev-list --count "${ref}")"
            upstream+=".$(git -C "${REPO_ROOT}" rev-parse --short=9 "${ref}")"
            ;;
        *) echo "fatal: unsupported channel '${channel}' (choose release|nightly)" >&2; exit 1 ;;
    esac
    local version="1:${upstream}-1~${tag}"

    case "${arch}" in
        '') ;;
        amd64)   platform=(--platform linux/amd64) ;;
        arm64)   platform=(--platform linux/arm64) ;;
        # On a 64-bit kernel uname reports the 64-bit machine without these.
        i386)    platform=(--platform linux/386); personality=(setarch i686) ;;
        armhf)   platform=(--platform linux/arm/v7); personality=(setarch linux32) ;;
        # Too slow under QEMU: cross-built, so the unit tests do not run.
        ppc64el|s390x|riscv64) cross=(-e "CROSS_ARCH=${arch}") ;;
        *) echo "fatal: unsupported arch '${arch}' (choose amd64|arm64|i386|armhf|ppc64el|s390x|riscv64)" >&2; exit 1 ;;
    esac

    local work="${REPO_ROOT}/dist/deb/${suite}${arch:+-${arch}}"
    rm -rf "${work}"
    mkdir -p "${work}"
    # git's own gzip is deterministic, so every suite gets a byte-identical
    # orig tarball and the repo pool can share one copy.
    git -C "${REPO_ROOT}" archive --format=tar.gz --prefix="amule-${upstream}/" \
        -o "${work}/amule_${upstream}.orig.tar.gz" "${ref}"
    # The pinned wx and ngtcp2 go in as more orig tarballs, so the source
    # package holds the complete source of the binaries.
    fetch_orig "${WX_TARBALL_URL}" "${WX_SHA256}" "wxWidgets-${WX_VERSION}.tar.bz2" \
        "${work}/amule_${upstream}.orig-wxwidgets.tar.bz2"
    fetch_orig "${NGTCP2_LATEST_TARBALL_URL}" "${NGTCP2_LATEST_SHA256}" \
        "ngtcp2-${NGTCP2_LATEST_VERSION}.tar.xz" "${work}/amule_${upstream}.orig-ngtcp2.tar.xz"
    cp -r "${SCRIPT_DIR}/deb/debian" "${work}/debian"

    echo "==> Building amule ${version} in ${image}${arch:+ (${arch})}"
    docker run --rm ${platform[@]+"${platform[@]}"} \
        -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
        -e DEB_BUILD_OPTIONS="${DEB_BUILD_OPTIONS:-}${cross[@]+ nocheck}" \
        ${cross[@]+"${cross[@]}"} \
        -v "${work}:/work" \
        -v "${SCRIPT_DIR}/deb/build-in-container.sh:/build-in-container.sh:ro" \
        "${image}" ${personality[@]+"${personality[@]}"} /build-in-container.sh "${version}"

    echo "==> Packages in ${work}/out"
}

# Downloads a pinned tarball into dist/deb once, checks its sha256 and copies it to <dest>.
fetch_orig() {
    local url="$1" sha="$2" name="$3" dest="$4"
    local tarball="${REPO_ROOT}/dist/deb/${name}"
    if [ ! -f "${tarball}" ]; then
        curl -fsSL -o "${tarball}.part" "${url}"
        mv "${tarball}.part" "${tarball}"
    fi
    if ! echo "${sha}  ${tarball}" | sha256sum -c - >/dev/null 2>&1 \
        && ! echo "${sha}  ${tarball}" | shasum -a 256 -c - >/dev/null 2>&1; then
        echo "fatal: ${tarball} does not match its pinned sha256" >&2
        exit 1
    fi
    cp "${tarball}" "${dest}"
}

setup_cross_arch() {
    # tonistiigi/binfmt registers QEMU emulators in the host kernel's
    # binfmt_misc so docker can run / build images for non-native
    # arches. Privileged because it writes to /proc/sys/fs/binfmt_misc.
    # One-time per host (registration survives reboot).
    echo "==> Registering QEMU binfmt handlers for docker (privileged)"
    docker run --rm --privileged tonistiigi/binfmt --install all
    echo
    echo "==> Verifying docker x86_64 + aarch64 emulation works"
    for plat in linux/amd64 linux/arm64; do
        printf "  %s: " "${plat}"
        docker run --rm --platform "${plat}" alpine uname -m 2>&1 | tail -1
    done
    echo

    # Flatpak needs the GNOME runtime + SDK installed for both arches
    # (the host arch is presumably already there; install the other).
    # flatpak-builder's QEMU shim picks up the same binfmt_misc handlers
    # registered by tonistiigi/binfmt above.
    if command -v flatpak >/dev/null; then
        local host_arch other_arch
        host_arch="$(uname -m)"
        case "${host_arch}" in
            x86_64)  other_arch=aarch64 ;;
            aarch64) other_arch=x86_64 ;;
            *)       other_arch="" ;;
        esac

        echo "==> Installing GNOME Platform + SDK ${GNOME_RUNTIME_VERSION} for both arches"
        flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
        flatpak install --user --noninteractive --arch "${host_arch}" \
            flathub "org.gnome.Platform//${GNOME_RUNTIME_VERSION}" "org.gnome.Sdk//${GNOME_RUNTIME_VERSION}"
        if [ -n "${other_arch}" ]; then
            flatpak install --user --noninteractive --arch "${other_arch}" \
                flathub "org.gnome.Platform//${GNOME_RUNTIME_VERSION}" "org.gnome.Sdk//${GNOME_RUNTIME_VERSION}"
        fi
    else
        echo "==> Skipping Flatpak runtime install (flatpak not installed on host)"
    fi
}

build_all() {
    echo "==> Building all 4 artifacts: appimage+flatpak × x86_64+aarch64"
    build_appimage x86_64
    build_appimage aarch64
    build_flatpak x86_64
    build_flatpak aarch64
    echo
    echo "==> All artifacts in ${REPO_ROOT}/dist/"
    ls -la "${REPO_ROOT}/dist/"
}

# Cross-distro Docker validation: runs amuled --version inside a fixed
# matrix of distro images, exercising the AppImage's runtime against
# different glibc / wxGTK / system-lib combinations. Catches the kind
# of drift that bit us during phase 1 (libcom_err on Debian 13 +
# openSUSE Tumbleweed, libreadline ABI clash on Tumbleweed).
#
# Usage: packaging/linux/build.sh validate [host|x86_64|aarch64]
#
# Note: cross-arch validation does NOT work — the AppImage type-2
# runtime ELF doesn't execute under QEMU user-mode emulation (same
# limitation that forced unsquashfs-based extraction in the build
# Dockerfile). validate exits with a useful message in that case.
validate_appimage() {
    local arch_in="${1:-host}"
    local target_arch
    case "${arch_in}" in
        host)    target_arch="$(uname -m)" ;;
        x86_64)  target_arch=x86_64 ;;
        aarch64) target_arch=aarch64 ;;
        *) echo "fatal: arch '${arch_in}' (choose host|x86_64|aarch64)" >&2; exit 1 ;;
    esac

    if [ "${target_arch}" != "$(uname -m)" ]; then
        echo "fatal: cross-arch AppImage validation isn't supported." >&2
        echo "       The AppImage type-2 runtime can't execute under QEMU user-mode" >&2
        echo "       emulation; validation needs a real ${target_arch} host (or CI runner)." >&2
        exit 1
    fi

    # Find the matching AppImage in dist/ — accepts the version-bearing
    # filename produced by build_appimage. -t sorts by mtime newest-first
    # so iterating builds in the same dist/ always validates the latest.
    # The release-asset filename uses x64 / arm64 (#764), not the uname
    # spelling, so translate before matching.
    local arch_label
    case "${target_arch}" in
        x86_64)  arch_label=x64   ;;
        aarch64) arch_label=arm64 ;;
        *)       arch_label="${target_arch}" ;;
    esac
    local appimage
    appimage=$(ls -t "${REPO_ROOT}/dist/aMule-"*"-Linux-${arch_label}.AppImage" 2>/dev/null | head -1)
    [ -n "${appimage}" ] || {
        echo "fatal: no AppImage found in ${REPO_ROOT}/dist/ matching arch ${target_arch}" >&2
        echo "       run 'packaging/linux/build.sh appimage ${arch_in}' first" >&2
        exit 1
    }

    echo "==> Validating $(basename "${appimage}")"
    echo

    # Stage at a fixed path so each container can mount it read-only.
    local stage=/tmp/amule-validate-${target_arch}.AppImage
    cp -f "${appimage}" "${stage}"
    chmod +x "${stage}"

    local -A results
    local distro
    local docker_platform
    case "${target_arch}" in
        x86_64)  docker_platform=linux/amd64 ;;
        aarch64) docker_platform=linux/arm64 ;;
    esac

    local distros=(
        "ubuntu:22.04"
        "ubuntu:24.04"
        "debian:12"
        "debian:13"
        "fedora:40"
        "fedora:42"
        "opensuse/tumbleweed"
    )

    for distro in "${distros[@]}"; do
        printf "  %-25s " "${distro}"
        local out
        out=$(docker run --rm --platform "${docker_platform}" \
            --device /dev/fuse --cap-add SYS_ADMIN \
            --security-opt apparmor:unconfined \
            -v "${stage}:/test.AppImage:ro" \
            --entrypoint /bin/sh \
            "${distro}" \
            -c "ln -sf /test.AppImage /amuled && /amuled --version 2>/dev/null" 2>/dev/null || true)
        out=$(echo "${out}" | grep -E "^aMuleD" | head -1)
        if [ -n "${out}" ]; then
            results[${distro}]=PASS
            echo "✅ ${out}"
        else
            results[${distro}]=FAIL
            echo "❌"
        fi
    done

    echo
    echo "==> Summary"
    local pass=0 fail=0
    for distro in "${distros[@]}"; do
        case "${results[${distro}]:-FAIL}" in
            PASS) pass=$((pass+1)) ;;
            *)    fail=$((fail+1)) ;;
        esac
    done
    echo "    ${pass}/${#distros[@]} passed"

    rm -f "${stage}"
    [ "${fail}" -eq 0 ] || exit 1
}

case "${target}" in
    appimage)                build_appimage "${1:-}" ;;
    flatpak)                 build_flatpak "${1:-}" ;;
    static)                  build_static "${1:-}" ;;
    deb)                     build_deb "${1:-}" "${2:-}" "${3:-}" ;;
    render-flatpak-manifest) render_flatpak_manifest ;;
    validate)                validate_appimage "${1:-}" ;;
    all)                     build_all ;;
    setup-cross-arch)        setup_cross_arch ;;
    *)                       usage ;;
esac
