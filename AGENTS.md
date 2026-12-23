# aMule: guide for coding agents

These rules apply to the whole repository, for people and for agents. Keep this file short: link to the docs, do not repeat them. `CLAUDE.md` is a symlink to this file. Personal settings go in `*.local.md` files, which git ignores.

## Where things are

aMule is written in C++17 with wxWidgets and CMake. See [docs/INSTALL.md](docs/INSTALL.md) for the build requirements of each platform and the [coding style](https://amule-org.github.io/docs/developer/code-style) for naming and formatting.

- `src/`: the core and its programs: `amule` (desktop), `amuled` (daemon), `amulegui` (remote desktop) and `amulecmd` (console).
- `src/libs/ec/`: External Connections (EC), the protocol between the core and its remote clients. See [docs/EC_Protocol.md](docs/EC_Protocol.md).
- `src/webapi/`: `amuleapi`, the REST and SSE server, with the Web UI in `static/`. See [docs/api/REFERENCE.md](docs/api/REFERENCE.md) and [docs/api/EVENTS.md](docs/api/EVENTS.md).
- `unittests/`: unit, integration, API (curl) and browser tests. See [unittests/README](unittests/README).

## Writing the change

- Search the open issues and PRs first. Keep one topic per PR, and make the smallest change that solves the problem.
- Reuse what exists. Before you write a parser, a helper or a list, look for the one we have. Do not keep a second copy of a list: it goes out of date.
- Write a comment only for what the code cannot say: the reason, a protocol rule, a platform quirk. Keep it short.
- A core change can affect every client: `amule`, `amulegui`, `amulecmd`, `amuleapi` and the Web UI. Check each one, and say in the PR which ones you left out.
- Define EC codes only in `src/libs/ec/abstracts/`. The build generates the headers. Never renumber a code.
- `/api/v1/` is frozen: add fields and endpoints, but never rename, remove or change one. Update the API docs and tests in the same PR.
- A build option the user turned on must stop CMake when its dependency is missing. Never turn it off silently.
- Start a new C++ file with the full license header, as in [src/LogRecord.h](src/LogRecord.h).
- Do not edit `docs/CHANGELOG.md`: we write it at release time. Do not put issue or PR numbers in user documentation.

## Building and testing

Use a Debug build. The default is Release, which leaves out `assert()` and the debug-only code.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DBUILD_DAEMON=YES -DBUILD_REMOTEGUI=YES \
  -DBUILD_AMULECMD=YES -DBUILD_AMULEAPI=YES -DBUILD_TESTING=YES
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

On Linux without a display, run `ctest` through `xvfb-run -a`. Add `-DENABLE_INTEGRATION_TESTS=YES` for the integration tests, which run mostly on Linux. The [Build CI workflow](.github/workflows/ccpp.yml) has the exact flags for each platform.

Add a test for each bug you fix and each feature you add, and check that it fails without your change. Tests must use their own temporary profile and folders, never a real user's settings or shared files.

Then run the checks for what you changed:

| Change | Check |
|---|---|
| C++ code | clang-format 18 on the files you changed, and clang-tidy as in [its workflow](.github/workflows/clang-tidy.yml). Do not reformat other files. |
| Text in the programs | `./scripts/update-po.sh`, then commit only `po/amule.pot`. Use ASCII English. List new source files in `po/POTFILES.in`. |
| Man pages | `./scripts/update-manpages-po.sh`, then commit only `docs/man/po/manpages.pot`. |
| Text in the Web UI | Add it only to `src/webapi/static/i18n/en.json`, then run `I18N_BASE=$(git merge-base HEAD origin/master) node src/webapi/tools/check-i18n.mjs`. |
| EC codes or window IDs | `python3 scripts/check-unique-ids.py` |
| API tests (curl) | List a new script in `PHASES` in `unittests/curl-tests/amuleapi/run-all.sh`. |
| Icons | `python3 src/icons/embed_icons.py src/icons src/icons/icon_data.c`. Do not edit `icon_data.c` by hand. |

Weblate updates the translations, so do not commit other language files. See [docs/translations.md](docs/translations.md).

## Opening the PR

- Start the title with a type and, if useful, a scope: `fix(gui): keep the sort order after a refresh`. Types: `feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `build`, `ci`, `chore`, `i18n`. The title becomes the commit message on `master`.
- Say what changes and why, and link the issue.
- Say what you tested, on which platforms, and what failed or could not run. Do not claim a check you did not run.
- Read the whole diff once more. Do not commit build output, test profiles, passwords or unrelated files.
