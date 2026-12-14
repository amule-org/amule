#!/usr/bin/env python3
"""Report bundled dependencies that have a newer upstream release.

Covers the pins in packaging/linux/versions.env, the Alpine and GNOME bases, and the
versions Homebrew (macOS) and MSYS2 (Windows) give the same libraries. A newer version
is not always a security fix, so this only reports. Read the linked release notes, then
bump the pin if a release fixes a security bug. Exits non-zero when it cannot do the
check, or when the Flathub manifest no longer matches the Flatpak build.
"""

import datetime
import json
import os
import re
import subprocess
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VERSIONS_ENV = ROOT / "packaging/linux/versions.env"
FLATPAK_TEMPLATE = ROOT / "packaging/linux/flatpak/org.amule.aMule.yaml.in"
FLATHUB_MANIFEST = ROOT / "packaging/flathub/org.amule.aMule.yaml"
WORKFLOWS = ROOT / ".github/workflows"

DOTTED = r"(\d+(?:\.\d+)+)"


def github(repo, tag_format):
    return ("tags", f"https://github.com/{repo}", tag_format, f"https://github.com/{repo}/releases")


def listing(url, file_format):
    return ("listing", url, file_format, url)


# versions.env prefix -> (source kind, URL, version format, release notes).
# "tags" matches whole git tags, "listing" finds tarball names in a download page.
PINS = {
    "WX": github("wxWidgets/wxWidgets", "v" + DOTTED),
    "CRYPTOPP": github("weidai11/cryptopp", r"CRYPTOPP_(\d+(?:_\d+)+)"),
    "LIBUPNP": github("pupnp/pupnp", "release-" + DOTTED),
    "APPINDICATOR": github("AyatanaIndicators/libayatana-appindicator", DOTTED),
    "LIBGD": github("libgd/libgd", "gd-" + DOTTED),
    "BOOST": github("boostorg/boost", "boost-" + DOTTED),
    "LIBMAXMINDDB": github("maxmind/libmaxminddb", DOTTED),
    "NGTCP2_LATEST": github("ngtcp2/ngtcp2", "v" + DOTTED),
    "GMP": listing("https://gmplib.org/download/gmp/", r"gmp-" + DOTTED + r"\.tar\.xz"),
    "NETTLE": listing("https://ftp.gnu.org/gnu/nettle/", r"nettle-" + DOTTED + r"\.tar\.gz"),
    "LIBTASN1": listing("https://ftp.gnu.org/gnu/libtasn1/", r"libtasn1-" + DOTTED + r"\.tar\.gz"),
    "GNUTLS": ("tags", "https://gitlab.com/gnutls/gnutls.git", DOTTED,
               "https://gitlab.com/gnutls/gnutls/-/releases"),
}

# Built only by CI jobs, so no bundle ships them.
NOT_BUNDLED = {"NGTCP2"}

# Flatpak modules the template pins directly; both upstreams have been inactive for years.
UNCHECKED_FLATPAK = {"intltool", "libdbusmenu"}

ALPINE_RELEASES = "https://alpinelinux.org/releases.json"
GNOME_SUMMARY = "https://flathub.org/api/v2/summary/org.gnome.Platform"
HOMEBREW = "https://formulae.brew.sh/api/formula/{}.json"
MSYS2 = "https://packages.msys2.org/api/search?query={}&qtype=pkg"

# versions.env prefix -> Homebrew formula and MSYS2 package; None where that platform
# builds the library itself or does not use it. MSYS2 names wx by series, see check_platforms.
PLATFORM_PACKAGES = {
    "WX": ("wxwidgets", "wxwidgets"),
    "BOOST": ("boost", "boost"),
    "CRYPTOPP": ("cryptopp", "crypto++"),
    "LIBUPNP": ("libupnp", None),
    "LIBMAXMINDDB": ("libmaxminddb", "libmaxminddb"),
    "NGTCP2_LATEST": (None, "ngtcp2"),
    "GNUTLS": ("gnutls", None),
}


def version_key(version):
    return tuple(int(part) for part in re.findall(r"\d+", version))


def expand_env(text):
    """Return versions.env as {name: value}, with ${NAME} references expanded."""
    env = {}
    for key, value in re.findall(r"^([A-Z0-9_]+)=(.*)$", text, re.M):
        env[key] = re.sub(r"\$\{([A-Z0-9_]+)\}", lambda m: env.get(m.group(1), m.group(0)), value)
    return env


def read_pins(text):
    """Return {prefix: version}; fail on a tarball pin this script doesn't know."""
    versions = dict(re.findall(r"^([A-Z0-9_]+)_VERSION=(\S+)$", text, re.M))
    tarballs = set(re.findall(r"^([A-Z0-9_]+)_TARBALL_URL=", text, re.M))
    unknown = sorted(tarballs - PINS.keys() - NOT_BUNDLED)
    if unknown:
        raise ValueError(f"add to PINS or NOT_BUNDLED: {', '.join(unknown)}")
    missing = sorted(PINS.keys() - versions.keys())
    if missing:
        raise ValueError(f"not found in versions.env: {', '.join(missing)}")
    return {name: versions[name] for name in PINS}


def module_sources(text):
    """Return {module: {key: value}} from each module's url, sha256, tag and commit lines."""
    modules = {}
    for block in re.split(r"^  - name: ", text, flags=re.M)[1:]:
        name, _, body = block.partition("\n")
        modules[name.strip()] = dict(re.findall(r"^\s+(url|sha256|tag|commit): *(\S+)", body, re.M))
    return modules


def check_flatpak_template(template_text):
    """Fail on a tarball the template pins itself instead of taking from versions.env."""
    pinned_here = {
        name for name, source in module_sources(template_text).items()
        if "sha256" in source and "${" not in source.get("url", "")
    }
    unknown = sorted(pinned_here - UNCHECKED_FLATPAK)
    if unknown:
        raise ValueError(f"take the Flatpak source from versions.env: {', '.join(unknown)}")


def flathub_drift(env_text, template_text, flathub_text):
    """Return how the Flathub manifest differs from the Flatpak build.

    Compares the modules both have, except aMule itself, which Flathub pins to a release.
    """
    env = expand_env(env_text)
    rendered = re.sub(r"\$\{([A-Z0-9_]+)\}", lambda m: env.get(m.group(1), m.group(0)), template_text)
    problems = []
    runtime = re.search(r"^runtime-version: *'?([^'\s]+)", flathub_text, re.M)
    if not runtime or runtime.group(1) != env.get("GNOME_RUNTIME_VERSION"):
        problems.append(f"runtime-version: Flathub has {runtime and runtime.group(1)}, "
                        f"versions.env {env.get('GNOME_RUNTIME_VERSION')}")
    ours, theirs = module_sources(rendered), module_sources(flathub_text)
    for name in sorted((ours.keys() & theirs.keys()) - {"amule"}):
        for key in ("url", "sha256", "tag"):
            if ours[name].get(key) != theirs[name].get(key):
                problems.append(f"{name} {key}: Flathub has {theirs[name].get(key)}, "
                                f"the Flatpak build {ours[name].get(key)}")
    return problems


def candidates(kind, fetched, version_format):
    """Return the versions in a tag list or a download page; the format rejects rc and beta."""
    if kind == "tags":
        matches = (re.fullmatch(version_format, tag) for tag in fetched)
        return [match.group(1) for match in matches if match]
    return re.findall(version_format, fetched)


def remote_tags(url):
    result = subprocess.run(
        ["git", "ls-remote", "--tags", "--refs", url],
        capture_output=True,
        text=True,
        timeout=120,
        check=True,
        env={**os.environ, "GIT_TERMINAL_PROMPT": "0"},
    )
    return [line.rpartition("refs/tags/")[2] for line in result.stdout.splitlines()]


def http_get(url):
    request = urllib.request.Request(url, headers={"User-Agent": "amule-pin-check"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return response.read().decode("utf-8", "replace")


def fetch(kind, url):
    return remote_tags(url) if kind == "tags" else http_get(url)


def fetch_json(url):
    return json.loads(http_get(url))


FETCH_ERRORS = (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError)


def check(pins, fetch):
    """Return ([(name, pinned, newest, notes URL)], [error])."""
    newer, errors = [], []
    for name, pinned in pins.items():
        kind, url, version_format, notes = PINS[name]
        try:
            versions = candidates(kind, fetch(kind, url), version_format)
        except FETCH_ERRORS as error:
            errors.append(f"{name}: {error}")
            continue
        if not versions:
            errors.append(f"{name}: no releases found at {url}")
            continue
        newest = max(versions, key=version_key).replace("_", ".")
        if version_key(newest) > version_key(pinned):
            newer.append((name, pinned, newest, notes))
    return newer, errors


def check_bases(env, fetch_json, today):
    """Return (newer rows, end-of-life notes, errors) for the Alpine and GNOME bases."""
    newer, ended, errors = [], [], []
    try:
        branches = {
            branch["rel_branch"][1:]: branch.get("eol_date")
            for branch in fetch_json(ALPINE_RELEASES)["release_branches"]
            if re.fullmatch(r"v\d+\.\d+", branch["rel_branch"])
        }
        pinned = env["ALPINE_STATIC_BASE"]
        newest = max(branches, key=version_key)
        if version_key(newest) > version_key(pinned):
            newer.append(("ALPINE_STATIC_BASE", pinned, newest, "https://alpinelinux.org/releases/"))
        if branches.get(pinned) and branches[pinned] <= today:
            ended.append(f"ALPINE_STATIC_BASE {pinned} reached end of life on {branches[pinned]}")
    except FETCH_ERRORS as error:
        errors.append(f"ALPINE_STATIC_BASE: {error}")
    try:
        runtimes = [b for b in fetch_json(GNOME_SUMMARY)["branches"] if re.fullmatch(r"\d+", b)]
        pinned = env["GNOME_RUNTIME_VERSION"]
        newest = max(runtimes, key=int)
        if int(newest) > int(pinned):
            newer.append(("GNOME_RUNTIME_VERSION", pinned, newest,
                          "https://flathub.org/apps/org.gnome.Platform"))
    except FETCH_ERRORS as error:
        errors.append(f"GNOME_RUNTIME_VERSION: {error}")
    return newer, ended, errors


def msys2_versions(fetch_json, query):
    """Return {package: version} for the MSYS2 packages a search finds."""
    results = fetch_json(MSYS2.format(query))["results"]
    found = results.get("other", []) + ([results["exact"]] if results.get("exact") else [])
    return {p["name"].removeprefix("mingw-w64-"): re.sub(r"-\d+$", "", p["version"]) for p in found}


def check_platforms(pins, workflows_text, fetch_json):
    """Return ([(name, pinned, Homebrew, MSYS2)], [error]); a missing version is "-"."""
    rows, errors = [], []
    wx_series = re.findall(r"wxwidgets(\d+\.\d+)-msw", workflows_text)
    for name, (formula, package) in PLATFORM_PACKAGES.items():
        brew = msys2 = "-"
        try:
            if formula:
                brew = fetch_json(HOMEBREW.format(formula))["versions"]["stable"]
            if package and name == "WX":
                found = msys2_versions(fetch_json, package)
                used = max(wx_series, key=version_key)
                msys2 = found[f"wxwidgets{used}"]
                series, newest = max(found.items(), key=lambda item: version_key(item[1]))
                if version_key(newest) > version_key(msys2):
                    msys2 += f" ({newest} in {series})"
            elif package:
                msys2 = msys2_versions(fetch_json, package)[package]
        except FETCH_ERRORS as error:
            errors.append(f"{name} on Homebrew or MSYS2: {error!r}")
        rows.append((name, pins[name], brew, msys2))
    return rows, errors


def differs(row):
    _, pinned, *platforms = row
    return any(version.split()[0] not in ("-", pinned) for version in platforms)


def report(total, newer, ended, platforms, drift, errors):
    print(f"{len(newer)} of {total} pins have a newer upstream release.")
    summary = ["## Dependency pins", ""]
    if newer:
        summary += ["| Dependency | Pinned | Newest | Release notes |", "|---|---|---|---|"]
    for name, pinned, newest, notes in newer:
        print(f"::notice::{name} is pinned to {pinned}, upstream has {newest}: {notes}")
        summary.append(f"| {name} | {pinned} | {newest} | {notes} |")
    if not newer:
        summary.append("All pins match the newest upstream release.")
    for note in ended:
        print(f"::warning::{note}")
        summary += ["", note]
    if platforms:
        summary += ["", "## The same libraries on macOS and Windows", "",
                    "| Dependency | Linux pin | Homebrew | MSYS2 |", "|---|---|---|---|"]
    for row in platforms:
        name, pinned, brew, msys2 = row
        if differs(row):
            print(f"::notice::{name}: Linux pins {pinned}, Homebrew has {brew}, MSYS2 has {msys2}")
        summary.append(f"| {name} | {pinned} | {brew} | {msys2} |")
    for problem in drift:
        print(f"::error::Flathub manifest out of date: {problem}")
        summary += ["", f"Flathub manifest out of date: {problem}"]
    for error in errors:
        print(f"::warning::{error}")
        summary += ["", f"Check failed for {error}"]
    summary_path = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary_path:
        with open(summary_path, "a", encoding="utf-8") as output:
            output.write("\n".join(summary) + "\n")


def main():
    env_text = VERSIONS_ENV.read_text(encoding="utf-8")
    template_text = FLATPAK_TEMPLATE.read_text(encoding="utf-8")
    try:
        pins = read_pins(env_text)
        check_flatpak_template(template_text)
    except ValueError as error:
        print(f"::error::{error}")
        return 1
    drift = flathub_drift(env_text, template_text, FLATHUB_MANIFEST.read_text(encoding="utf-8"))
    workflows = "".join(path.read_text(encoding="utf-8") for path in sorted(WORKFLOWS.glob("*.yml")))
    newer, errors = check(pins, fetch)
    base_newer, ended, base_errors = check_bases(
        expand_env(env_text), fetch_json, datetime.date.today().isoformat())
    platforms, platform_errors = check_platforms(pins, workflows, fetch_json)
    errors += base_errors + platform_errors
    report(len(pins) + 2, newer + base_newer, ended, platforms, drift, errors)
    return 1 if errors or drift else 0


if __name__ == "__main__":
    sys.exit(main())
