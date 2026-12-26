#!/bin/bash
# Builds the ngtcp2 pinned in packaging/linux/versions.env (NGTCP2_LATEST) for
# the current MSYS2 environment, static, and installs it into PREFIX.
#
# MSYS2's cmake needs its curl, which needs MSYS2's own ngtcp2, so that one is
# always in $MINGW_PREFIX. A separate prefix and a static library keep the two
# apart. Put PREFIX/lib/pkgconfig first in PKG_CONFIG_PATH to use this one.
#
#   packaging/windows/build-ngtcp2.sh PREFIX
set -euo pipefail

REPO_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "${REPO_ROOT}/packaging/linux/versions.env"
: "${MINGW_PREFIX:?run from a CLANG64 or CLANGARM64 MSYS2 shell}"
PREFIX=$(realpath -m "$1")
PC_DIR="${PREFIX}/lib/pkgconfig"
COPYING="${PREFIX}/share/licenses/ngtcp2/COPYING"
# COPYING goes in last, so it marks a complete install.
[[ -f "${COPYING}" ]] && grep -qsx "Version: ${NGTCP2_LATEST_VERSION}" "${PC_DIR}/libngtcp2.pc" && exit

WORK=$(mktemp -d)
trap 'rm -rf "${WORK}"' EXIT

curl -fsSL --retry 4 --retry-all-errors --retry-delay 2 \
    --connect-timeout 15 --max-time 120 --retry-max-time 180 \
    -o "${WORK}/ngtcp2.tar.xz" "${NGTCP2_LATEST_TARBALL_URL}"
echo "${NGTCP2_LATEST_SHA256}  ${WORK}/ngtcp2.tar.xz" | sha256sum -c -
mkdir "${WORK}/src"
tar -xf "${WORK}/ngtcp2.tar.xz" -C "${WORK}/src" --strip-components=1

cmake -S "${WORK}/src" -B "${WORK}/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DENABLE_GNUTLS=ON \
    -DENABLE_OPENSSL=OFF \
    -DENABLE_SHARED_LIB=OFF \
    -DENABLE_LIB_ONLY=ON \
    -DBUILD_TESTING=OFF
cmake --build "${WORK}/build"
cmake --install "${WORK}/build"
# Without this the headers declare every function as a DLL import.
sed -i 's/^Cflags:.*/& -DNGTCP2_STATICLIB/' "${PC_DIR}"/libngtcp2*.pc
install -Dm644 "${WORK}/src/COPYING" "${COPYING}"
echo "==> ngtcp2 ${NGTCP2_LATEST_VERSION} for ${MSYSTEM}: ${PREFIX}"
