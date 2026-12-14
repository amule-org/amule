#!/bin/bash
# Uploads the .deb files of a deb.yml run to a Cloudsmith repository.
#
# Usage: publish-cloudsmith.sh <workspace/repo> <dir>
# <dir> holds one deb-<suite>-<arch> folder per build job, as
# actions/download-artifact leaves them. Needs CLOUDSMITH_API_KEY.
#
# A file the repository already has with the same content is skipped, so a
# re-run of the failed jobs uploads only their packages. A rebuild with other
# content replaces the old file.

set -euo pipefail
shopt -s nullglob

repo="$1"
dir="$2"

changes=("${dir}"/deb-*/*.changes)
if [ "${#changes[@]}" = 0 ]; then
    echo "No packages to upload."
    exit 0
fi

# "<filename> <sha256>" of each package already uploaded for these versions.
# A version names its suite, so it has at most a few dozen packages.
existing="$(
    sed -n 's/^Version: \([0-9]*:\)\{0,1\}//p' "${changes[@]}" | sort -u |
    while read -r version; do
        curl -fsS -G -H "X-Api-Key: ${CLOUDSMITH_API_KEY}" \
            --data-urlencode "query=filename:_${version}_" --data-urlencode page_size=500 \
            "https://api.cloudsmith.io/v1/packages/${repo}/" |
            jq -r '.[] | "\(.filename) \(.checksum_sha256)"'
    done
)"

for job in "${dir}"/deb-*/; do
    suite="$(basename "${job}")"
    suite="${suite#deb-}"
    suite="${suite%-*}"
    distro="${suite%%[0-9]*}"
    codename="$(sed -n 's/^Distribution: //p' "${job}"*.changes)"
    for deb in "${job}"*.deb; do
        name="$(basename "${deb}")"
        sum="$(sha256sum "${deb}" | cut -d' ' -f1)"
        if grep -qxF "${name} ${sum}" <<< "${existing}"; then
            echo "Already uploaded: ${name}" >&2
            continue
        fi
        printf '%s\0%s\0' "${repo}/${distro}/${codename}" "${deb}"
    done
# Each push waits about 9 s for Cloudsmith to process the package.
done | xargs -0 -r -n 2 -P 8 cloudsmith push deb --republish
