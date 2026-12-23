# Using Cardinal

## Command line

Run `cardinal-cli --help` for syntax and `cardinal-cli capabilities` for machine-readable discovery. See [AGENT_PROTOCOL.md](AGENT_PROTOCOL.md) and [examples/agent.py](examples/agent.py).

| Command | Behavior |
| --- | --- |
| query, exec | Submit one SQL string to the driver, including an unsplit batch if supported |
| script | Split and execute sequentially, stopping at first failure. Add --atomic for one transaction |
| export | Write a query result via -o PATH. Defaults to streaming all rows as CSV |
| import TABLE -f CSV | Use the header as column identifiers, bind strings and insert within one transaction |
| tables, schemas, catalogs, procedures | Discover objects. Use --schema, --catalog and --like where supported |
| describe, columns, keys, indexes, foreign-keys | Pass a literal table name and optional --schema and --catalog |
| dsns | List configured ODBC data sources and descriptions without connecting |
| info | Show driver and database versions, isolation, batch support and function availability |
| types | List driver-supported SQL data types |
| references TABLE | Find tables that reference this table. Use foreign-keys for the other direction |
| privileges TABLE, column-privileges TABLE | Inspect driver-reported grants on a table or its columns |
| procedure-params NAME | Inspect parameters and reported result columns for a procedure |
| native-sql SQL | Preview the driver's SQL translation without executing it |
| isolation LEVEL | Test a level on a temporary connection. Use --isolation LEVEL on the actual command to apply it |
| ddl TABLE | SQLite table/view definition or MySQL/MariaDB SHOW CREATE TABLE |
| explain | SQLite query plan or plain EXPLAIN for PostgreSQL, DuckDB, MySQL and MariaDB |
| test, drivers, install-driver NAME | Check a connection, list drivers, or install a catalog entry |
| connections list/add/remove | Manage named profiles shared with the desktop |
| skill [-o PATH] | Install the bundled agent skill in the current project or at a custom file path |
| serve | Keep one ODBC connection open for JSON-lines requests |

Run `cardinal-cli skill` from a project to install `.agents/skills/cardinal/SKILL.md` for Codex and compatible agents. No database connection is needed. The command creates missing directories and installs the skill bundled with the executable, replacing the skill file on success.

Use `cardinal-cli skill -o .claude/skills/cardinal/SKILL.md` for Claude Code, or `cardinal-cli skill -o "$HOME/.agents/skills/cardinal/SKILL.md"` to share the skill across projects in Codex. Start a new agent session and ask it to use the Cardinal skill.

Give SQL once as a positional argument, -q TEXT, -f FILE or UTF-8 stdin. Pass -- before SQL that starts with a dash. Use --timeout in seconds, subject to driver support. The default 0 leaves the driver's timeout unchanged. Use --read-only as an additional best-effort check and a database account with the appropriate privileges. The SQL classifier may reject valid queries or accept statements with side effects.

```sh
cardinal-cli tables -c demo --like 'sales%'
cardinal-cli columns orders -c demo --schema public
cardinal-cli query -c demo 'select * from orders where id=?' --params '[100]'
cardinal-cli export -c demo -f report.sql --format jsonl -o rows.jsonl
cardinal-cli import incoming -c demo -f data.csv --null NULL
```

Output defaults to JSON when piped and a table on a terminal. CSV, TSV and JSONL can stream one row at a time. Use --no-header and --null TEXT as needed. For table output, `--max-width N` limits each escaped field to N Unicode code points, including a final ellipsis when truncated. Terminal display width can vary. For streaming SQL output, --max-rows 0 means unlimited. Other formats accept 1 through 1,000,000 rows per result, default 1,000. JSON and table output buffer rows. --format is explicit, regardless of filename. With -o, stdout contains a JSON completion receipt. Existing files are replaced only after successful output. Streamed stdout may contain a prefix if a later operation fails. Check the exit code.

CSV uses doubled quotes and supports multiline quoted fields. The importer treats an unquoted --null marker as SQL NULL. Use the same --null marker on export and import. CSV markers cannot contain commas, quotes or line breaks because those characters require quoting. A quoted marker stays literal text. Without --null all input fields are strings. Binary fields are hex on export. Import does not decode binary fields. Native values and coercion depend on the target column and driver. For scripts, use a transactional engine and avoid explicit transaction commands inside --atomic. Some engines implicitly commit DDL.

## Driver support and bulk transfers

Start with `cardinal-cli info -c demo`. A NULL property means the driver did not report a value. A supported function may still fail for a specific object, server or account. Catalog operations accept `--schema` and `--catalog` where applicable. Permission listings can be incomplete.

```sh
cardinal-cli references customers -c demo --schema public
cardinal-cli procedure-params calculate_total -c demo
cardinal-cli native-sql -c demo 'SELECT {fn UCASE(denomination)} FROM items'
cardinal-cli serve -c demo --isolation read-committed
cardinal-cli import incoming -c demo -f data.csv --batch-size 100
cardinal-cli export -c demo -f report.sql -o rows.csv --fetch-size 128
```

- Isolation applies to one connection. Choose `read-uncommitted`, `read-committed`, `repeatable-read` or `serializable` when the driver supports it.
- Imports reuse a prepared INSERT. Parameter arrays require driver support for individual row results. If setup is unsupported, Cardinal uses one row at a time. An execution error triggers rollback without replaying the batch. Use a transactional database.
- CSV, TSV and JSONL exports can fetch blocks of bounded columns. Long, binary or unknown-width fields use ordinary fetching. If a driver truncates a bound value, the export fails and preserves the existing destination. Retry with `--fetch-size 1`.
- Both sizes default to 1 and accept 1 through 1,000. Cardinal can reduce the effective size to limit memory use. Measure with your own driver and data.

## Desktop execution

The desktop automatically tries native ODBC polling for queries, scripts, paging, table browsing and catalog lookups. Check **ODBC → Connection information** or `cardinal-cli info` for `async_mode`. The driver can advertise `statement`, `connection` or `none`. This describes support, not whether a particular call completes asynchronously.

When polling is unavailable, Cardinal uses a worker. Set `CARDINAL_ODBC_ASYNC=0` before launching the desktop to force that path if a driver blocks the UI. Connecting, transaction control, applying edits and other blocking work still use a worker. Cancellation waits for the driver to finish the pending operation. The CLI and JSON Lines session keep their existing execution model.

## Desktop workflow

- Use **Connection setup → DSN → Browse** to pick a registered data source. Remove an explicit Driver or FileDSN first.
- After connecting, open **ODBC** for connection information, data types, procedures, SQL translation or transaction isolation. Preview native SQL uses the selection or current statement. Finish any transaction before changing isolation.
- Right-click a table for incoming references, outgoing foreign keys and table or column privileges.

- Type part of an installed driver's name or path to filter suggestions as you type. Use Down or Up to highlight a match and Enter to select it, or click a match. Escape dismisses the list. You can also enter a custom driver name or library path. Enter the remaining connection attributes, such as `Database=:memory:` for SQLite. Save remembers the driver for both desktop and CLI connections. An explicit `Driver`, `DSN` or `FILEDSN` in the string takes precedence.
- Open Connection setup for fields specific to the driver. Leave all fields empty and choose Apply to insert the driver template. Otherwise Apply updates the connection string and preserves other options. The string wraps visually and shows the password. To avoid storing credentials, replace the entire string with a [reference](SECURITY.md#saved-connections).
- Use Copy error to copy a full diagnostic, including text beyond the visible preview.
- Use Connections → New workspace for an independent connection, transaction, schema and group of tabs. Switch through the same menu. Secondary sessions reload by workspace number when opened again. The active database label is separate from the profile form.
- Ctrl+T creates a tab. Ctrl+W prompts before discarding modified text. Files opens the path controls for Open and Save as. Ctrl+O and Ctrl+S reveal those controls. Saving to an existing path replaces it.
- Ctrl+F reveals literal find, replace all and go-to-line. Ctrl+Space requests completion. Ctrl+/ toggles comments. Ctrl+H shows history.
- Run and F5 execute the selection or the whole script. Ctrl+Enter runs the selection or the statement at the cursor. Parameters / timeout accepts a JSON array for a single statement. The parameter box applies to the workspace until cleared.
- --sql opens a fresh tab. --run requires an explicit connection and explicit SQL. Startup captures that SQL and its tab before connecting.
- Begin transaction switches off autocommit. Commit and Rollback return to autocommit. Closing the application prompts before discarding pending changes. Query cancellation depends on the ODBC driver.
- Double-click a table to open a new `SELECT *` result tab without changing your SQL. This uses the same primary-key check as Open editable table. Right-click for keys, indexes, columns, foreign keys and an editable table. Expand a table to load columns for templates. The foreign-keys result can display outgoing column mappings as a diagram.
- Use the sun or moon in the top-right corner to switch between light and dark mode for all workspaces.
- The desktop **max rows** limit defaults to 10,000. With a limit above 1,000, single read-only queries load in pages of 1,000. Scroll near the bottom to fetch the next page, choose **Load more** for one page or **Load all** to read up to the original limit. With a sort or filter active, use the buttons to fetch more. Sorting, filtering, copying and exporting use loaded rows. History records the first page and its elapsed time.
- Each workspace has one cursor. **Stop** keeps the loaded rows and lets queued column lookups resume. Another database command in that workspace also ends paging and marks the partial result truncated. Startup SQL, multi-statement scripts and editable tables still load up to the limit in one pass.
- Ctrl+G jumps to a numbered row in the active result and selects it. Numbers start at 1 and follow the current filter and sort order.
- Sort with column headers, filter loaded values and use Ctrl/Shift to select rows. Right-click a cell for copy and inspection. Copy TSV uses visible selected rows, or all visible rows when none are selected.
- Open editable table requires a primary key. Right-click a non-key, non-binary cell to stage an edit. Apply and commit uses a dedicated transaction and checks the key and previous value. Each update must affect exactly one row. Reload after commit for driver conversions and triggers. Staged edits are in memory. Use a transactional database.
- Snapshot captures the loaded result. Compare to snapshot checks column metadata and row multiplicities in either workspace. Compare columns results for table structure. Truncated results are rejected. Comparisons use text representations, ignore row order and keep duplicate counts.
- Export loaded writes the original loaded rows, independent of filters, selections and uncommitted grid edits. Use .tsv or .jsonl for those formats, otherwise CSV. Use CLI export for complete streaming exports.

## Storage and compatibility

Set CARDINAL_HOME to an explicit profile directory. The default directory is `cardinal` under XDG_DATA_HOME or ~/.local/share on Linux, ~/Library/Application Support on macOS and APPDATA on Windows. If the new directory is absent, Cardinal uses the most recent available predecessor directory in place. For a custom profile, set `CARDINAL_HOME` to its existing path. Existing connections.json, history.json and session.json files are supported. Back up profiles before upgrading. Use separate directories for isolated test runs.

By default, history retains 1,000 entries. The GUI periodically saves open documents. Concurrent session conflicts create recovered-*.json files. Connections and history use locked read-modify-write with same-directory replacements. No OS keychain integration is included.

Get drivers shows the download folder above the list. Use Copy path to copy it. Vendor downloads opens the supplier’s site. Install is available for supported archives in installer-enabled builds.

drivers.json is embedded by CMake. A profile-local drivers.json overrides it. The optional installer fetches the configured HTTPS archive, extracts the named library to a new directory and records it in installed_drivers.json. Vendor download URLs, library dependencies and platform support can change. Direct driver dependencies must be available to the system.
