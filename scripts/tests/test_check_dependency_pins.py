"""Exercise check-dependency-pins.py without touching the network."""

import http.client
import importlib.util
import subprocess
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "check-dependency-pins.py"
SPEC = importlib.util.spec_from_file_location("check_dependency_pins", SCRIPT)
pins_check = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(pins_check)

ENV_TEXT = pins_check.VERSIONS_ENV.read_text(encoding="utf-8")
TEMPLATE_TEXT = pins_check.FLATPAK_TEMPLATE.read_text(encoding="utf-8")
FLATHUB_TEXT = pins_check.FLATHUB_MANIFEST.read_text(encoding="utf-8")


class ReadPinsTest(unittest.TestCase):
    def test_every_tarball_in_versions_env_is_classified(self):
        pins = pins_check.read_pins(ENV_TEXT)
        self.assertEqual(set(pins), set(pins_check.PINS))

    def test_unknown_tarball_pin_fails(self):
        with self.assertRaisesRegex(ValueError, "NEWLIB"):
            pins_check.read_pins(ENV_TEXT + "NEWLIB_VERSION=1.0\nNEWLIB_TARBALL_URL=https://x\n")

    def test_missing_pin_fails(self):
        with self.assertRaisesRegex(ValueError, "CRYPTOPP"):
            pins_check.read_pins("WX_VERSION=3.2.12\n")

    def test_expand_env_resolves_references(self):
        env = pins_check.expand_env("A_VERSION=1.2\nA_URL=https://x/a-${A_VERSION}.tar\n")
        self.assertEqual(env["A_URL"], "https://x/a-1.2.tar")


class FlatpakTemplateTest(unittest.TestCase):
    def test_template_takes_tarballs_from_versions_env(self):
        pins_check.check_flatpak_template(TEMPLATE_TEXT)

    def test_tarball_pinned_in_the_template_fails(self):
        text = TEMPLATE_TEXT + "  - name: newlib\n    sources:\n      - type: archive\n" \
            "        url: https://x/newlib-1.0.tar.gz\n        sha256: 00\n"
        with self.assertRaisesRegex(ValueError, "newlib"):
            pins_check.check_flatpak_template(text)


class FlathubDriftTest(unittest.TestCase):
    def test_flathub_manifest_matches_the_flatpak_build(self):
        self.assertEqual(pins_check.flathub_drift(ENV_TEXT, TEMPLATE_TEXT, FLATHUB_TEXT), [])

    def test_changed_pin_is_reported(self):
        env = ENV_TEXT.replace("LIBGD_VERSION=2.3.3", "LIBGD_VERSION=2.3.4")
        problems = pins_check.flathub_drift(env, TEMPLATE_TEXT, FLATHUB_TEXT)
        self.assertTrue(problems)
        self.assertTrue(all(problem.startswith("libgd url") for problem in problems))

    def test_changed_hash_is_reported(self):
        sha = pins_check.expand_env(ENV_TEXT)["BOOST_SHA256"]
        flathub = FLATHUB_TEXT.replace(sha, "0" * 64)
        self.assertEqual([p.split(":")[0] for p in pins_check.flathub_drift(ENV_TEXT, TEMPLATE_TEXT, flathub)],
                         ["boost sha256"])

    def test_changed_runtime_is_reported(self):
        env = ENV_TEXT.replace("GNOME_RUNTIME_VERSION=", "GNOME_RUNTIME_VERSION=9")
        problems = pins_check.flathub_drift(env, TEMPLATE_TEXT, FLATHUB_TEXT)
        self.assertEqual([p.split(":")[0] for p in problems], ["runtime-version"])


class CandidatesTest(unittest.TestCase):
    def test_compares_numerically_and_skips_prereleases(self):
        tags = ["v0.9.0", "v0.10.0", "v0.11.0-rc1", "v0.11.0.beta", "backup"]
        versions = pins_check.candidates("tags", tags, "v" + pins_check.DOTTED)
        self.assertEqual(max(versions, key=pins_check.version_key), "0.10.0")

    def test_listing_finds_tarball_names(self):
        page = '<a href="nettle-3.10.tar.gz">x</a> <a href="nettle-4.0.tar.gz.sig">'
        versions = pins_check.candidates("listing", page, r"nettle-" + pins_check.DOTTED + r"\.tar\.gz")
        self.assertEqual(versions, ["3.10", "4.0"])

    def test_every_version_format(self):
        samples = {
            "WX": "v3.2.12",
            "CRYPTOPP": "CRYPTOPP_8_9_0",
            "LIBUPNP": "release-22.0.4",
            "APPINDICATOR": "0.6.0",
            "LIBGD": "gd-2.3.3",
            "BOOST": "boost-1.87.0",
            "LIBMAXMINDDB": "1.14.1",
            "NGTCP2_LATEST": "v1.25.0",
            "GMP": "gmp-6.3.0.tar.xz",
            "NETTLE": "nettle-4.0.tar.gz",
            "LIBTASN1": "libtasn1-4.21.0.tar.gz",
            "GNUTLS": "3.8.14",
        }
        self.assertEqual(set(samples), set(pins_check.PINS))
        for name, sample in samples.items():
            with self.subTest(name):
                kind, _, version_format, _ = pins_check.PINS[name]
                fetched = [sample, "junk"] if kind == "tags" else f"{sample} junk"
                versions = pins_check.candidates(kind, fetched, version_format)
                self.assertEqual(len(versions), 1)
                self.assertRegex(versions[0], r"^\d+([._]\d+)+$")


class CheckTest(unittest.TestCase):
    def test_reports_only_newer_releases(self):
        tags = {"https://github.com/libgd/libgd": ["gd-2.3.3", "gd-2.3.4"],
                "https://github.com/boostorg/boost": ["boost-1.87.0"]}
        newer, errors = pins_check.check({"LIBGD": "2.3.3", "BOOST": "1.87.0"},
                                         lambda kind, url: tags[url])
        self.assertEqual(errors, [])
        self.assertEqual(newer, [("LIBGD", "2.3.3", "2.3.4", "https://github.com/libgd/libgd/releases")])

    def test_reads_download_pages(self):
        newer, errors = pins_check.check({"GMP": "6.3.0"},
                                         lambda kind, url: "gmp-6.3.0.tar.xz gmp-6.4.0.tar.xz")
        self.assertEqual(errors, [])
        self.assertEqual(newer[0][:3], ("GMP", "6.3.0", "6.4.0"))

    def test_failed_lookup_keeps_checking_the_rest(self):
        def fetch(kind, url):
            if url.endswith("boostorg/boost"):
                raise subprocess.TimeoutExpired("git", 120)
            return ["gd-2.3.4"]

        newer, errors = pins_check.check({"BOOST": "1.87.0", "LIBGD": "2.3.3"}, fetch)
        self.assertEqual([row[0] for row in newer], ["LIBGD"])
        self.assertEqual(len(errors), 1)
        self.assertIn("BOOST", errors[0])

    def test_no_matching_tags_is_an_error(self):
        newer, errors = pins_check.check({"BOOST": "1.87.0"}, lambda kind, url: ["junk"])
        self.assertEqual(newer, [])
        self.assertIn("no releases found", errors[0])


ALPINE = {"release_branches": [
    {"rel_branch": "edge"},
    {"rel_branch": "v3.25", "eol_date": "2028-11-01"},
    {"rel_branch": "v3.20", "eol_date": "2026-04-01"},
]}
GNOME = {"branches": {"3.38": {}, "50": {}, "51": {}}}


class CheckBasesTest(unittest.TestCase):
    def fetch(self, url):
        return ALPINE if url == pins_check.ALPINE_RELEASES else GNOME

    def test_newer_branch_and_end_of_life(self):
        env = {"ALPINE_STATIC_BASE": "3.20", "GNOME_RUNTIME_VERSION": "50"}
        newer, ended, errors = pins_check.check_bases(env, self.fetch, "2026-12-14")
        self.assertEqual(errors, [])
        self.assertEqual([row[:3] for row in newer],
                         [("ALPINE_STATIC_BASE", "3.20", "3.25"), ("GNOME_RUNTIME_VERSION", "50", "51")])
        self.assertEqual(ended, ["ALPINE_STATIC_BASE 3.20 reached end of life on 2026-04-01"])

    def test_current_bases(self):
        env = {"ALPINE_STATIC_BASE": "3.25", "GNOME_RUNTIME_VERSION": "51"}
        self.assertEqual(pins_check.check_bases(env, self.fetch, "2026-12-14"), ([], [], []))


def platform_fetch(url):
    if url.startswith("https://formulae.brew.sh/"):
        return {"versions": {"stable": {"wxwidgets": "3.4.0"}.get(url.split("/")[-1][:-5], "1.0")}}
    query = url.split("query=")[1].split("&")[0]
    return {"results": {"exact": {"name": f"mingw-w64-{query}", "version": "1.0-2"}, "other": []}}


class CheckPlatformsTest(unittest.TestCase):
    def test_reports_each_platform(self):
        pins = {name: "1.0" for name in pins_check.PLATFORM_PACKAGES} | {"WX": "3.4.0"}
        rows, errors = pins_check.check_platforms(pins, platform_fetch)
        self.assertEqual(errors, [])
        rows = {row[0]: row for row in rows}
        # Windows builds wx from the Linux pin, so MSYS2's wx is not looked up.
        self.assertEqual(rows["WX"], ("WX", "3.4.0", "3.4.0", "-"))
        self.assertFalse(pins_check.differs(rows["WX"]))
        self.assertEqual(rows["LIBUPNP"], ("LIBUPNP", "1.0", "1.0", "-"))
        self.assertFalse(pins_check.differs(rows["BOOST"]))

    def test_platform_lookups_are_independent(self):
        for brew_fails in (False, True):
            for msys2_fails in (False, True):
                with self.subTest(brew=brew_fails, msys2=msys2_fails):
                    brew_url = pins_check.HOMEBREW.format("boost")
                    msys2_url = pins_check.MSYS2.format("boost")
                    calls = []

                    def fetch(url):
                        calls.append(url)
                        if url == brew_url and brew_fails:
                            raise OSError("brew unavailable")
                        if url == msys2_url and msys2_fails:
                            raise OSError("msys2 unavailable")
                        return platform_fetch(url)

                    pins = {name: "1.0" for name in pins_check.PLATFORM_PACKAGES}
                    rows, errors = pins_check.check_platforms(pins, fetch)
                    rows = {row[0]: row for row in rows}
                    self.assertIn(brew_url, calls)
                    self.assertIn(msys2_url, calls)
                    self.assertEqual(rows["BOOST"], ("BOOST", "1.0",
                                                     "-" if brew_fails else "1.0",
                                                     "-" if msys2_fails else "1.0"))
                    self.assertEqual(len(errors), int(brew_fails or msys2_fails))
                    if errors:
                        self.assertIn("BOOST", errors[0])
                        self.assertEqual("Homebrew" in errors[0], brew_fails)
                        self.assertEqual("MSYS2" in errors[0], msys2_fails)

    def test_incomplete_platform_response_keeps_checking(self):
        brew_url = pins_check.HOMEBREW.format("boost")
        msys2_url = pins_check.MSYS2.format("boost")
        for failed_url, failed_provider, expected in (
                (brew_url, "Homebrew", ("BOOST", "1.0", "-", "1.0")),
                (msys2_url, "MSYS2", ("BOOST", "1.0", "1.0", "-"))):
            with self.subTest(provider=failed_provider):
                calls = []

                def fetch(url):
                    calls.append(url)
                    if url == failed_url:
                        raise http.client.IncompleteRead(b"")
                    return platform_fetch(url)

                pins = {name: "1.0" for name in pins_check.PLATFORM_PACKAGES}
                rows, errors = pins_check.check_platforms(pins, fetch)
                self.assertIn(brew_url, calls)
                self.assertIn(msys2_url, calls)
                self.assertEqual(len(rows), len(pins_check.PLATFORM_PACKAGES))
                self.assertEqual({row[0]: row for row in rows}["BOOST"], expected)
                self.assertEqual(len(errors), 1)
                self.assertIn(failed_provider, errors[0])

    def test_failed_lookup_keeps_the_row(self):
        def fetch(url):
            raise OSError("offline")

        pins = {name: "1.0" for name in pins_check.PLATFORM_PACKAGES}
        rows, errors = pins_check.check_platforms(pins, fetch)
        self.assertEqual(len(rows), len(pins_check.PLATFORM_PACKAGES))
        self.assertEqual(len(errors), len(pins_check.PLATFORM_PACKAGES))


if __name__ == "__main__":
    unittest.main()
