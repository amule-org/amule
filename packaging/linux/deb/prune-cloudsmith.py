#!/usr/bin/env python3
"""Deletes all but the newest nightly builds from a Cloudsmith repository.

Usage: prune-cloudsmith.py <workspace/repo> <builds to keep>
Needs CLOUDSMITH_API_KEY.

Cloudsmith's own retention rules need a paid plan. This keeps a count of
builds, not an age, so a quiet month does not empty the repository.
"""

import json
import os
import re
import sys
import urllib.parse
import urllib.request

API = "https://api.cloudsmith.io/v1/packages"


def request(url, method="GET"):
    req = urllib.request.Request(
        url, method=method, headers={"X-Api-Key": os.environ["CLOUDSMITH_API_KEY"]}
    )
    with urllib.request.urlopen(req, timeout=60) as resp:
        if method != "GET":
            return None, 0
        return json.load(resp), int(resp.headers.get("X-Pagination-PageTotal", 1))


def main():
    repo, keep = sys.argv[1], int(sys.argv[2])
    if keep < 1:
        sys.exit("keep at least one build")
    packages = []
    page = pages = 1
    # A page past the last one is a 404, so stop at the reported total.
    while page <= pages:
        query = urllib.parse.urlencode({"page": page, "page_size": 500})
        batch, pages = request(f"{API}/{repo}/?{query}")
        packages += batch
        page += 1

    # 1:3.2.0+git20261115.13395.89a419dca-1~deb13: one build per commit count.
    builds = {}
    for pkg in packages:
        match = re.search(r"\+git\d+\.(\d+)\.", pkg["version"])
        if match:
            builds.setdefault(int(match.group(1)), []).append(pkg)

    old = sorted(builds)[:-keep]
    for count in old:
        print(f"Deleting build {count}: {len(builds[count])} packages")
        for pkg in builds[count]:
            request(f"{API}/{repo}/{pkg['slug_perm']}/", method="DELETE")
    print(f"Kept {len(builds) - len(old)} builds.")


if __name__ == "__main__":
    main()
