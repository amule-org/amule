#!/bin/bash
# macOS Universal2 .dmg recipe for aMule.
#
# Usage:
#   packaging/macos/build.sh           # build + bundle + dmg
#   packaging/macos/build.sh sign      # sign + notarize a previously-built .dmg
#                                      # (no-op when APPLE_* env vars are unset)

set -euo pipefail

usage() {
    cat >&2 <<EOF
usage: $0 [build|sign]

  build   default action: cmake configure (Universal2) → build → bundle dylibs
          → create .dmg in dist/. Idempotent.
  sign    codesign the produced .app / .dmg and submit for notarization.
          Skipped automatically if APPLE_* env vars aren't set.
EOF
    exit 64
}

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
VERSIONS_ENV="${SCRIPT_DIR}/versions.env"

[[ -f "${VERSIONS_ENV}" ]] || { echo "fatal: ${VERSIONS_ENV} missing" >&2; exit 1; }

# shellcheck disable=SC1090
set -a; source "${VERSIONS_ENV}"; set +a

BUILD_DIR="${REPO_ROOT}/build-macos"
DIST_DIR="${REPO_ROOT}/dist"
mkdir -p "${DIST_DIR}"

VERSION=$(cd "${REPO_ROOT}" && git describe --tags --always --dirty 2>/dev/null || echo "snapshot")
APP_BUNDLE="${BUILD_DIR}/src/aMule.app"
GUI_BUNDLE="${BUILD_DIR}/src/aMuleGUI.app"

# Homebrew prefix for dependency lookups (cryptopp, libupnp, libgd,
# gettext, etc.). Same logic as packaging/linux/* but adapted for
# Apple Silicon's /opt/homebrew vs Intel's /usr/local layout.
BREW_PREFIX="$(brew --prefix)"

require_tool() {
    command -v "$1" >/dev/null || {
        echo "fatal: '$1' not on PATH. Install with: $2" >&2
        exit 1
    }
}

# Homebrew's libngtcp2 has only the OpenSSL crypto library, so QUIC links the
# NGTCP2_LATEST pin, built static against Homebrew's GnuTLS.
build_ngtcp2() {
    # shellcheck disable=SC1091
    . "${REPO_ROOT}/packaging/linux/versions.env"
    NGTCP2_PREFIX="${BUILD_DIR}/ngtcp2-${NGTCP2_LATEST_VERSION}"
    [[ -f "${NGTCP2_PREFIX}/lib/pkgconfig/libngtcp2_crypto_gnutls.pc" ]] && return

    local src="${BUILD_DIR}/ngtcp2-src"
    rm -rf "${src}"
    mkdir -p "${src}"
    curl -fsSL --retry 4 --retry-all-errors -o "${src}.tar.xz" "${NGTCP2_LATEST_TARBALL_URL}"
    echo "${NGTCP2_LATEST_SHA256}  ${src}.tar.xz" | shasum -a 256 -c -
    tar -xf "${src}.tar.xz" -C "${src}" --strip-components=1
    cmake -S "${src}" -B "${src}/build" \
        -DCMAKE_BUILD_TYPE=Release \
        "$@" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOS_DEPLOYMENT_TARGET}" \
        -DCMAKE_PREFIX_PATH="${BREW_PREFIX}" \
        -DCMAKE_INSTALL_PREFIX="${NGTCP2_PREFIX}" \
        -DENABLE_GNUTLS=ON \
        -DENABLE_OPENSSL=OFF \
        -DENABLE_SHARED_LIB=OFF \
        -DENABLE_STATIC_LIB=ON \
        -DBUILD_TESTING=OFF
    cmake --build "${src}/build" -j"$(sysctl -n hw.ncpu)"
    cmake --install "${src}/build"
    mkdir -p "${NGTCP2_PREFIX}/share/licenses/ngtcp2"
    cp "${src}/COPYING" "${NGTCP2_PREFIX}/share/licenses/ngtcp2/"
}

build() {
    require_tool cmake "brew install cmake"
    require_tool dylibbundler "brew install dylibbundler"
    require_tool hdiutil "(should be on every macOS, this is unusual)"

    # Match the env-export pattern from build_parameters_all_platforms.md:
    # CPATH/LIBRARY_PATH explicit so cmake/cryptopp.cmake's
    # check_include_file_cxx (which doesn't honour CMAKE_PREFIX_PATH)
    # can find Homebrew headers.
    export CPATH="${BREW_PREFIX}/include"
    export LIBRARY_PATH="${BREW_PREFIX}/lib"
    # LIBGD_PREFIX: a libgd built without Homebrew's codec dependencies (see
    # packaging.yml); local builds use the gd keg.
    export PKG_CONFIG_PATH="${BREW_PREFIX}/lib/pkgconfig:${LIBGD_PREFIX:-$(brew --prefix gd)}/lib/pkgconfig:$(brew --prefix libupnp)/lib/pkgconfig:$(brew --prefix gettext)/lib/pkgconfig"
    export PATH="$(brew --prefix gettext)/bin:${PATH}"

    # MACOS_ARCHITECTURES empty → native arch (whatever Homebrew
    # installed for). Setting it to "x86_64;arm64" requires fat
    # libraries everywhere, which standard Homebrew doesn't provide;
    # we hold that for CI's two-runner-then-lipo path.
    local arch_arg=()
    [[ -n "${MACOS_ARCHITECTURES}" ]] && arch_arg+=(-DCMAKE_OSX_ARCHITECTURES="${MACOS_ARCHITECTURES}")

    echo "==> Building ngtcp2"
    build_ngtcp2 ${arch_arg[@]+"${arch_arg[@]}"}
    export PKG_CONFIG_PATH="${NGTCP2_PREFIX}/lib/pkgconfig:${PKG_CONFIG_PATH}"

    echo "==> Configuring cmake (target macOS ${MACOS_DEPLOYMENT_TARGET}${MACOS_ARCHITECTURES:+, archs ${MACOS_ARCHITECTURES}})"
    cmake -B "${BUILD_DIR}" -S "${REPO_ROOT}" \
        -DCMAKE_BUILD_TYPE=Release \
        ${arch_arg[@]+"${arch_arg[@]}"} \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOS_DEPLOYMENT_TARGET}" \
        -DBUILD_MONOLITHIC=YES \
        -DBUILD_REMOTEGUI=YES \
        -DBUILD_DAEMON=YES \
        -DBUILD_AMULECMD=YES \
        -DBUILD_AMULEAPI=YES \
        -DBUILD_ED2K=YES \
        -DBUILD_CAS=YES \
        -DBUILD_WXCAS=YES \
        -DBUILD_ALC=YES \
        -DBUILD_ALCC=YES \
        -DBUILD_TESTING=NO \
        -DENABLE_NLS=YES \
        -DENABLE_UPNP=YES \
        -DENABLE_IP2COUNTRY=YES \
        -DENABLE_UTP=YES \
        -DENABLE_QUIC=YES \
        -DENABLE_NAT_TRAVERSAL=YES \
        -DENABLE_IPV6=YES

    echo "==> Building"
    cmake --build "${BUILD_DIR}" -j"$(sysctl -n hw.ncpu)"

    [[ -d "${APP_BUNDLE}" ]] || { echo "fatal: ${APP_BUNDLE} not produced" >&2; exit 1; }

    echo "==> Bundling dylibs into aMule.app"
    bundle_dylibs "${APP_BUNDLE}"

    if [[ -d "${GUI_BUNDLE}" ]]; then
        echo "==> Bundling dylibs into aMuleGUI.app"
        bundle_dylibs "${GUI_BUNDLE}"
    fi

    # Copy auxiliary binaries into aMule.app/Contents/MacOS so users have
    # a single .app to install. amule.app/Contents/MacOS/aMule is the
    # GUI entry point; the rest are runnable from a terminal via
    # `aMule.app/Contents/MacOS/<name>`.
    #
    # Includes the four GUI/CLI utility tools (cas, wxcas, alc, alcc)
    # that ship in src/utils/ — they're built when BUILD_CAS/BUILD_WXCAS/
    # BUILD_ALC/BUILD_ALCC are set on the cmake configure above.  Their
    # sources live under src/utils/<tool>/[src/]<tool>, hence the explicit
    # path list rather than the previous flat src/<bin> assumption.
    echo "==> Copying auxiliary binaries into aMule.app"
    local bin_paths=(
        src/amule-media-probe
        src/amuled
        src/amulecmd
        src/webapi/amuleapi
        src/ed2k
        src/utils/cas/cas
        src/utils/wxCas/src/wxcas
        src/utils/aLinkCreator/src/alc
        src/utils/aLinkCreator/src/alcc
    )
    for bin_path in "${bin_paths[@]}"; do
        local bin
        bin="$(basename "${bin_path}")"
        local src="${BUILD_DIR}/${bin_path}"
        if [[ -x "${src}" ]]; then
            cp -f "${src}" "${APP_BUNDLE}/Contents/MacOS/${bin}"
            # Bundle their dylib deps too — they may pull in libs that
            # aMule itself doesn't (e.g. amulecmd → libreadline,
            # cas/wxcas/alc/alcc → libgd).
            dylibbundler -of -b -cd \
                -x "${APP_BUNDLE}/Contents/MacOS/${bin}" \
                -d "${APP_BUNDLE}/Contents/libs/" \
                -p "@executable_path/../libs/" >/dev/null
        fi
    done
    # cas's default casrc points at its image and HTML template here.
    if [[ -x "${APP_BUNDLE}/Contents/MacOS/cas" ]]; then
        mkdir -p "${APP_BUNDLE}/Contents/Resources/cas"
        cp -f "${REPO_ROOT}/src/utils/cas/stat.png" "${REPO_ROOT}/src/utils/cas/tmp.html" \
            "${APP_BUNDLE}/Contents/Resources/cas/"
    fi

    collect_licenses "${APP_BUNDLE}"
    [[ -d "${GUI_BUNDLE}" ]] && collect_licenses "${GUI_BUNDLE}"

    echo "==> Producing .dmg"
    make_dmg
}

bundle_dylibs() {
    local app="$1"
    local main="${app}/Contents/MacOS/$(basename "${app}" .app)"
    [[ -x "${main}" ]] || { echo "fatal: ${main} missing" >&2; exit 1; }

    # -of overwrite, -b copy non-Apple dylibs, -x main exe to inspect,
    # -d destination inside the bundle, -p RPATH prefix for rewrites.
    dylibbundler -of -b -cd \
        -x "${main}" \
        -d "${app}/Contents/libs/" \
        -p "@executable_path/../libs/"
}

# Copy the license files Homebrew keeps in each keg root into
# Contents/Resources/licenses/<formula>: one per bundled dylib, plus the
# formulae built in statically or header-only, and ngtcp2.
collect_licenses() {
    local app="$1"
    local dest="${app}/Contents/Resources/licenses"
    rm -rf "${dest}"
    mkdir -p "${dest}/ngtcp2"
    cp -f "${NGTCP2_PREFIX}"/share/licenses/ngtcp2/* "${dest}/ngtcp2/"

    local formulae=(boost cryptopp) lib keg
    for lib in "${app}"/Contents/libs/*.dylib; do
        if [[ -n "${LIBGD_PREFIX:-}" && -e "${LIBGD_PREFIX}/lib/$(basename "${lib}")" ]]; then
            mkdir -p "${dest}/libgd"
            cp -f "${LIBGD_PREFIX}"/share/licenses/libgd/* "${dest}/libgd/"
            continue
        fi
        keg=$(find "${BREW_PREFIX}/Cellar" -path "*/lib/$(basename "${lib}")" -print -quit)
        if [[ -z "${keg}" ]]; then
            echo "warning: no keg holds $(basename "${lib}")" >&2
            continue
        fi
        keg=${keg#"${BREW_PREFIX}/Cellar/"}
        formulae+=("${keg%%/*}")
    done

    local formula root file missing=()
    for formula in $(printf '%s\n' "${formulae[@]}" | sort -u); do
        root=$(brew --prefix "${formula}")
        local files=()
        shopt -s nocaseglob
        for file in "${root}"/{LICENSE,LICENCE,COPYING,COPYRIGHT,NOTICE}*; do
            [[ -f "${file}" ]] && files+=("${file}")
        done
        shopt -u nocaseglob
        # Some kegs keep no license file; use the copy in packaging/licenses.
        if [[ ${#files[@]} -eq 0 && -d "${REPO_ROOT}/packaging/licenses/${formula}" ]]; then
            files=("${REPO_ROOT}/packaging/licenses/${formula}"/*)
        fi
        if [[ ${#files[@]} -eq 0 ]]; then
            missing+=("${formula}")
            continue
        fi
        mkdir -p "${dest}/${formula}"
        cp -f "${files[@]}" "${dest}/${formula}/"
    done
    echo "==> Collected licenses for $(ls "${dest}" | wc -l | tr -d ' ') formulae in $(basename "${app}")"
    if [[ ${#missing[@]} -gt 0 ]]; then
        echo "warning: no license files in the kegs of: ${missing[*]}" >&2
    fi
}

make_dmg() {
    local stage="${BUILD_DIR}/dmg-stage"
    rm -rf "${stage}"
    mkdir -p "${stage}"

    # Drag-to-Applications layout: the .app + a symlink to /Applications
    # so users see "drop me here" when they open the .dmg.
    cp -R "${APP_BUNDLE}" "${stage}/"
    [[ -d "${GUI_BUNDLE}" ]] && cp -R "${GUI_BUNDLE}" "${stage}/"
    ln -s /Applications "${stage}/Applications"

    local out="${DIST_DIR}/aMule-${VERSION}-macOS.dmg"
    "${SCRIPT_DIR}/create-dmg.sh" "aMule ${VERSION}" "${stage}" "${out}"

    echo "==> Produced ${out}"
}

sign_and_notarize() {
    "${SCRIPT_DIR}/sign-and-notarize.sh" "${DIST_DIR}/aMule-${VERSION}-macOS.dmg"
}

case "${1:-build}" in
    build) build ;;
    sign)  sign_and_notarize ;;
    *)     usage ;;
esac
