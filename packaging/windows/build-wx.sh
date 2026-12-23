#!/bin/bash
# Builds the wxWidgets pinned in packaging/linux/versions.env for the current
# MSYS2 environment (CLANG64 or CLANGARM64) and packs the install as a tarball
# to unpack into $MINGW_PREFIX. CI caches the tarball.
#
# MSYS2's own wxwidgets3.4-msw is a UTF-8-only build (wxUSE_UTF8_LOCALE_ONLY):
# it aborts aMule at startup, because wxLocale::Init() sets a CRT locale that is
# not UTF-8 on Windows. This builds wx's default, the wchar_t build that
# MSYS2's 3.3 package and the Linux packages use.
#
#   packaging/windows/build-wx.sh OUT.tar.gz
set -euo pipefail

REPO_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "${REPO_ROOT}/packaging/linux/versions.env"
: "${MINGW_PREFIX:?run from a CLANG64 or CLANGARM64 MSYS2 shell}"
OUT=$(realpath -m "$1")

WORK=$(mktemp -d)
trap 'rm -rf "${WORK}"' EXIT

curl -fsSL --retry 4 --retry-all-errors --retry-delay 2 \
    --connect-timeout 15 --max-time 300 --retry-max-time 600 \
    -o "${WORK}/wx.tar.bz2" "${WX_TARBALL_URL}"
echo "${WX_SHA256}  ${WORK}/wx.tar.bz2" | sha256sum -c -
mkdir "${WORK}/src"
tar -xf "${WORK}/wx.tar.bz2" -C "${WORK}/src" --strip-components=1

# MSYS2's fix, so the install works wherever the MSYS2 root is: wx-config keeps
# the MSYS-style prefix (/clang64) and converts it when it runs.
sed -i 's|^prefix=${input_option_prefix-${this_prefix:-@prefix@}}$|&\nprefix=$(cygpath -m ${prefix})|' \
    "${WORK}/src/wx-config.in"
grep -q '^prefix=$(cygpath -m ${prefix})$' "${WORK}/src/wx-config.in"

# Only the libraries aMule links (base, core, net, stc) and what they need.
MSYS2_ARG_CONV_EXCL='-DCMAKE_INSTALL_PREFIX=' cmake -S "${WORK}/src" -B "${WORK}/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${MINGW_PREFIX}" \
    -DwxBUILD_INSTALL_PLATFORM_SUBDIR=OFF \
    -DwxBUILD_WIN32_MSVC_NAMING=OFF \
    -DwxBUILD_MONOLITHIC=OFF \
    -DwxBUILD_PRECOMP=OFF \
    -DwxBUILD_OPTIMISE=ON \
    -DwxBUILD_TESTS=OFF \
    -DwxBUILD_SAMPLES=OFF \
    -DwxBUILD_DEMOS=OFF \
    -DwxUSE_GRAPHICS_DIRECT2D=ON \
    -DwxUSE_WEBREQUEST_WINHTTP=ON \
    -DwxUSE_STACKWALKER=ON \
    -DwxUSE_DBGHELP=ON \
    -DwxUSE_ZLIB=sys \
    -DwxUSE_LIBPNG=sys \
    -DwxUSE_LIBJPEG=sys \
    -DwxUSE_REGEX=builtin \
    -DwxUSE_EXPAT=builtin \
    -DwxUSE_LIBTIFF=OFF \
    -DwxUSE_LIBWEBP=OFF \
    -DwxUSE_LIBLZMA=OFF \
    -DwxUSE_AUI=OFF \
    -DwxUSE_DEBUGREPORT=OFF \
    -DwxUSE_MEDIACTRL=OFF \
    -DwxUSE_OPENGL=OFF \
    -DwxUSE_PROPGRID=OFF \
    -DwxUSE_RIBBON=OFF \
    -DwxUSE_RICHTEXT=OFF \
    -DwxUSE_WEBVIEW=OFF \
    -DwxUSE_XRC=OFF
cmake --build "${WORK}/build"
DESTDIR=$(cygpath -m "${WORK}/stage") cmake --install "${WORK}/build"

STAGED="${WORK}/stage${MINGW_PREFIX}"
# wx's own license files, and those of the libraries it builds in. Not Expat's: only wx's XML
# library has it, which aMule does not use.
LICENSES="${STAGED}/share/licenses/wxwidgets"
mkdir -p "${LICENSES}"
cp "${WORK}"/src/docs/{licence,licendoc,lgpl,gpl,preamble}.txt "${LICENSES}/"
cp "${WORK}/src/3rdparty/pcre/LICENCE.md" "${LICENSES}/pcre2.txt"
cp "${WORK}/src/3rdparty/nanosvg/LICENSE.txt" "${LICENSES}/nanosvg.txt"
cp "${WORK}/src/src/stc/scintilla/License.txt" "${LICENSES}/scintilla.txt"
cp "${WORK}/src/src/stc/lexilla/License.txt" "${LICENSES}/lexilla.txt"
grep -q 'wxUSE_UNICODE_UTF8 0' "${STAGED}"/lib/wx/include/msw-unicode-*/wx/setup.h
tar -czf "${OUT}" -C "${STAGED}" .
echo "==> wxWidgets ${WX_VERSION} for ${MSYSTEM}: ${OUT}"
