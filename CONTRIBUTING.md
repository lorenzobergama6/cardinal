# Contributing to Cardinal

For a bug report, include a small reproducible example with synthetic data. For a larger change, open an issue to discuss the workflow and compatibility impact first. See [SECURITY.md](SECURITY.md) for private reports.

## Development philosophy

Cardinal stays small by sharing one ODBC execution engine between two programs, `cardinal` and `cardinal-cli`. Agents use the CLI's existing [JSON Lines protocol](AGENT_PROTOCOL.md).

- **Start with a real problem.** Show a failing case, a measured cost or a concrete workflow that the current design cannot handle.
- **Prefer deletion and reuse.** Look for duplicate work before introducing an abstraction. Extract shared behavior when it removes a specific inconsistency or makes it easier to test.
- **Keep the CLI independent.** A minimal build must work without the GUI or driver installer. Explain the cost of any new dependency and why the existing stack is insufficient.
- **Protect correctness.** Keep fixes focused, preserve unrelated behavior and add a regression test. Keep feature work separate from refactoring.

Use `fix/`, `refactor/` or `feature/` branches and target `main` with a pull request. The maintainer reviews and merges changes.

## Local development

Install the [build dependencies](README.md#build). On Debian with the SQLite ODBC driver installed, run the following from the repository root.

```sh
export CARDINAL_TEST_SQLITE_DRIVER="$(dpkg-query -L libsqliteodbc | grep '/libsqlite3odbc.so$')"
test -f "$CARDINAL_TEST_SQLITE_DRIVER" || exit 1
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
cmake -S . -B build-cli -DCMAKE_BUILD_TYPE=Release -DCARDINAL_BUILD_GUI=OFF -DCARDINAL_INSTALLER=OFF
cmake --build build-cli --parallel 2
ctest --test-dir build-cli --output-on-failure
```

On other platforms, set `CARDINAL_TEST_SQLITE_DRIVER` to a registered driver name or its absolute path. Desktop frame tests run without a display. For visual changes, also run the desktop app and describe what you checked.

## Before opening a pull request

- Keep shared database behavior in `src/core`. Keep UI and CLI changes in their respective directories.
- Follow the C++23 conventions in the surrounding code and use the repository's `.clang-format` on changed lines.
- Add a regression test when fixing a bug. For changes to machine-readable output, update [the protocol guide](AGENT_PROTOCOL.md), examples and CLI tests together.
- Run `git diff --check` and review staged files. Keep profiles, exports, query history and live data outside the repository.

## Preparing a release

Keep the version in the CMake project declaration and add matching notes under `releases/v<version>.md`. Review the four archive artifacts from the pull request. After merging, select **Actions → Build and test → Run workflow**, choose `main` and enable **Create an unpublished GitHub release from main**.

The workflow rebuilds all packages, checks their SHA-256 files and attaches them to a draft targeting the selected commit. Review the draft, test the extracted apps and publish manually. A normal push or pull request only produces workflow artifacts.
