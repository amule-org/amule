# aMule — contributor guide for coding agents

Keep this file short and repository-wide. Put personal agent settings in ignored files such as `CLAUDE.local.md`, not here. `CLAUDE.md` links to this guide; on checkouts without symlink support, read `AGENTS.md` directly.

## Repository map

- C++17 and CMake; wxWidgets for the desktop UI. See [README.md](README.md) and [docs/INSTALL.md](docs/INSTALL.md) for requirements and platform-specific build instructions.
- `src/`: core, monolithic `amule`, headless `amuled`, remote `amulegui` and its shared desktop UI, and `amulecmd`. Shared core changes must account for both native and remote clients.
- `src/libs/ec/`: External Connections (EC) protocol; see [docs/EC_Protocol.md](docs/EC_Protocol.md). Do not renumber existing wire codes. Define new codes in `src/libs/ec/abstracts/`, not generated headers; the build generates those headers.
- `src/webapi/`: `amuleapi` REST/SSE server and browser UI (`static/`). Keep [docs/api/REFERENCE.md](docs/api/REFERENCE.md), [docs/api/EVENTS.md](docs/api/EVENTS.md) and tests consistent with API changes.
- `unittests/`: MuleUnit/CMake tests, isolated integration tests, curl API tests, and Playwright browser tests; see [unittests/README](unittests/README).

## Changes and testing

- Keep each PR focused. Check existing issues and PRs before duplicating a feature; preserve existing behavior and compatibility unless the change explicitly requires otherwise. Follow surrounding code and retain license notices.
- Use `.clang-format` with clang-format 18 on changed C++ files. The [clang-tidy workflow](.github/workflows/clang-tidy.yml) defines whole-tree and changed-line checks. Do not reformat unrelated files to fix a local change.
- The [Build CI workflow](.github/workflows/ccpp.yml) is the source of truth for dependencies, targets, flags and platform coverage. A typical native build with tests is:

  ```sh
  cmake -B build -DBUILD_MONOLITHIC=YES -DBUILD_REMOTEGUI=YES -DBUILD_TESTING=YES
  cmake --build build
  ctest --test-dir build --output-on-failure
  ```

  Use `ctest -R` to focus on affected tests; Linux GUI tests may need `xvfb-run`. For core changes that affect headless/remote operation, enable `BUILD_DAEMON`, `BUILD_AMULECMD`, `BUILD_AMULEAPI` or `ENABLE_INTEGRATION_TESTS` as appropriate.
- Add regression coverage for new behavior or the bug fixed. Keep test profiles, directories and network fixtures isolated; do not use a real user's configuration or shared files. See the [WebUI browser workflow](.github/workflows/icons.yml) for Playwright setup, and the curl test instructions in `unittests/README` for offline daemon/API tests.
- For EC or GUI ID additions, run `python3 scripts/check-unique-ids.py`.

## Translations and generated assets

- Mark native user-visible strings for gettext and use ASCII English msgids. After changing them, verify `po/POTFILES.in` covers new source files, run `./scripts/update-po.sh` from the root, and commit `po/amule.pot` only; Weblate merges language catalogs. See [docs/translations.md](docs/translations.md).
- For new WebUI text, add keys to `src/webapi/static/i18n/en.json`; untranslated keys fall back to English. Do not fill other dictionaries with English placeholders. Run `node src/webapi/tools/check-i18n.mjs`.
- If icon sources change, regenerate `src/icons/icon_data.c` with `python3 src/icons/embed_icons.py src/icons src/icons/icon_data.c`; do not hand-edit it.
- Do not commit build output, test profiles, credentials or other local artifacts.

Before proposing a PR, inspect the final diff and report exactly which checks passed, failed or could not run, including untested platforms. Link the relevant issue or discussion and include a reproducible test plan.
