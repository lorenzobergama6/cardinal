
# Cardinal

<p align="center">
    <img src="assets/cardinal.png" alt="Cardinal logo" width="104" align="right">
</p>

A C++ ODBC SQL GUI client with minimal dependencies. Browse tables and edit queries in `cardinal`, run scripts and export data with `cardinal-cli`, or use `cardinal-cli serve` for persistent JSON Lines sessions. Download the latest version from the releases.

![Home page](assets/intro.png)

## Build

We provide scripts both for Linux and Windows. Build dependencies include ODBC library, Dear ImGui, GLFW and OpenGL. Desktop builds include the CLI.

| Platform | CLI only | Desktop |
| --- | --- | --- |
| Linux | `./scripts/build-linux.sh cli` | `./scripts/build-linux.sh` |
| Windows PowerShell | `.\scripts\build-windows.ps1 cli` | `.\scripts\build-windows.ps1` |

On Debian 13, install the first line for the CLI and both for desktop.

```sh
sudo apt install build-essential cmake unixodbc-dev
sudo apt install ca-certificates libglfw3-dev libgl-dev
```

On Windows, install MSVC and CMake 3.25+ on PATH. Cardinal will use system ODBC and OpenGL libraries. The other libraries are fetched automatically by CMake.

Find the Release archive and SHA-256 checksum in `build/<platform>-<variant>/packages/`. Extract it and run the programs from `bin/`.

To run tests, append `test` to the build command. CI tests both variants. See [local testing](CONTRIBUTING.md#local-development) for direct CMake builds and live SQLite checks.

## Dependencies

| When | What and why |
| --- | --- |
| All builds | CMake 3.25+ configures and packages the project. A C++23 compiler and library provide threads, `std::format` and chrono formatting. GCC 14 works on Debian 13. JSON and Unicode support are included. |
| Database access | unixODBC or Windows SDK ODBC supplies the driver manager and headers (16-bit `SQLWCHAR`). Install a database-specific ODBC driver separately to run queries. |
| Desktop | Dear ImGui 1.92.6 draws widgets, GLFW handles windows and input, and OpenGL renders the UI. CMake downloads ImGui and, on Windows, GLFW 3.4 over HTTPS. Use `-DIMGUI_DIR=/path/to/imgui` for a local checkout. |
| Optional driver installer | libcurl 7.85+ downloads archives and libarchive extracts drivers. On Debian install `libcurl4-openssl-dev libarchive-dev ca-certificates`, then run `./scripts/build-linux.sh desktop -DCARDINAL_INSTALLER=ON`. |
| Optional tests | Python 3 runs CLI contract tests. SQLite ODBC enables live database tests. |

## First query

With the SQLite3 ODBC driver installed (`sudo apt install libsqliteodbc` on Debian), run from the extracted `bin/` directory.

```sh
./cardinal-cli query 'select ? as answer' --params '[42]' -s 'Driver={SQLite3};Database=:memory:'
```

For real credentials, [save an environment reference](SECURITY.md#saved-connections). Profiles are plaintext. Set `CARDINAL_PRIVATE_SQL=1` before launching the desktop to disable SQL history and session recovery.

## For agents

AI agents can download a skill to use cardinal, by running the following command.

```sh
./cardinal-cli skill
```

[Usage guide](USAGE.md) · [Agent protocol](AGENT_PROTOCOL.md) · [Validation](VALIDATION.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [MIT license](LICENSE)
