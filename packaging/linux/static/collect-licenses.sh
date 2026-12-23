#!/bin/sh
# Collects the license texts of what the static binaries link from Alpine, which ships none:
#   collect-licenses.sh MAPS TEXTS OUT
# MAPS holds the linker map of each binary. A map names every archive that is really in the binary.
# TEXTS is packaging/licenses, with a folder for each Alpine source package. A package without a
# folder there fails the build. OUT gets the folders, and alpine-packages.tsv with the versions.
set -eu
maps=$1 texts=$2 out=$3

# "Archive member included to satisfy reference by file (symbol)": /usr/lib/libz.a(inflate.o)
archives=$(sed -n 's/^\(\/[^ (]*\.a\)(.*/\1/p' "$maps"/*.map | sort -u)
[ -n "$archives" ] || { echo "fatal: no archive in the linker maps of $maps" >&2; exit 1; }

packages=
for archive in $archives; do
    archive=$(realpath "$archive")
    case $archive in
        # Built from source in the Dockerfile, which keeps their own files.
        /usr/local/*) continue ;;
        # aMule's own.
        */build-static/*) continue ;;
    esac
    owner=$(apk info -q -W "$archive")
    packages="$packages $owner"
done

mkdir -p "$out"
: > "$out/alpine-packages.tsv"
missing=
for package in $(printf '%s\n' $packages | sort -u); do
    printf '%s\t%s\t%s\n' "$(apk info -e -v "$package")" \
        "$(apk info --license "$package" | sed -n 2p)" \
        "$(apk info --webpage "$package" | sed -n 2p)" >> "$out/alpine-packages.tsv"
    # The source package, such as openssl for openssl-libs-static.
    origin=$(awk -v name="$package" '/^P:/ { found = substr($0, 3) == name } found && /^o:/ { print substr($0, 3); exit }' \
        "${APK_DB:-/lib/apk/db/installed}")
    case $origin in
        # Neither license asks for a notice with a binary: Zlib, and the GCC Runtime Library Exception.
        zlib|gcc) continue ;;
    esac
    if [ -d "$texts/$origin" ]; then
        cp -R "$texts/$origin" "$out/"
    else
        missing="$missing $origin"
    fi
done
if [ -n "$missing" ]; then
    echo "fatal: no license text in packaging/licenses for:$missing" >&2
    exit 1
fi
