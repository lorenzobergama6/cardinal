# Cardinal 0.2.0 validation and release limits

## Release checks

Both Release configurations were built and tested on Linux x86-64 with GCC 14.2, CMake 3.31.6, unixODBC and SQLite ODBC 0.99991. The desktop build used Dear ImGui 1.91.5. Both installed command-line programs returned protocol version 1. The desktop executable also passed its command-line help check.

| Configuration | Passed |
| --- | --- |
| Full GUI and CLI with installer | 6 of 6 CTest groups |
| CLI only without installer | 4 of 4 CTest groups |

The SQLite integration variable was set during both test runs. Each run used disposable data.

- json covers compact and pretty output, 64-bit integer boundaries, floating-point round trips, surrogate pairs, malformed input, the nesting limit and UTF-8 round trips for every Unicode scalar value.
- sqltext covers existing completion, tokenizer and cursor behavior, adjacent statements, brackets, comments, SQLite triggers, GO, PostgreSQL escape strings, MySQL DELIMITER and Oracle slash-terminated blocks.
- cli tests discovery, invalid options, saved profiles, unsupported downloads, read-only checks, typed parameters, Unicode, NULL and empty strings, long text and binary fields, 64-bit values, duplicate labels, truncation, export replacement, structured errors, metadata, transactions, script rollback, cursor lookahead, request IDs, malformed requests, CSV import rollback, SQLite DDL and plans, and the sample agent.
- gui_frames renders headless Dear ImGui frames. It exercises session restore, editor changes, unsaved tab handling, a startup tab switch, independent workspace transactions, table edits with conflict rollback, result comparison and foreign-key mapping display.
- reject_implicit_sql checks that the GUI refuses --run without SQL. Also verified the argument error directly.
- fetch_errors injects failure at SQLFetch, SQLGetData, SQLDescribeColW and SQLMoreResults, then verifies a new query on the same connection.

Earlier local runs before the rename interrupted a long SQLite recursive query using the out-of-band cancel operation and received a driver error and normal quit reply. A JSONL export produced 50,000 lines with the expected first and last row and a non-truncated receipt. An explicitly bound decimal string preserved its fractional zeros in the tested SQLite query.

## Limits and follow-up work

- Live database coverage is SQLite only. Other dialects have lexer tests. Native stored procedures, driver-specific timeouts, transactions, multiple result sets and metadata need additional live backend tests. Driver download and installation were not tested against a live vendor archive.
- Windows x64 CI runs offline tests and verifies the extracted executables. Live Windows database connections, macOS and interactive GLFW rendering remain untested. ImGui frame tests run without an operating-system window. File operations use native narrow paths and Unicode path behavior may differ on Windows.
- Script splitting uses lexical rules rather than full vendor grammars. Use unsplit execution for unsupported procedural syntax. Server modes, nonstandard escaping and client directives can differ. The read-only filter is advisory.
- Grid editing targets direct table reads with identifiable nonbinary keys. It binds replacement values as text or NULL. No general join editor, insert/delete grid, binary editor or row-version tracking. Concurrent changes to the edited cell are detected through database equality semantics.
- Snapshot comparison is for complete loaded results, including metadata results. It does not generate migrations. The relationship diagram covers reported outgoing foreign-key mappings for a table, without a full schema layout engine.
- GUI tabs share the connection of their workspace. Restore secondary workspace sessions by adding those workspaces again in order. Connections are not automatically reopened. Saving to an existing file replaces its contents. Staged grid edits are not part of the session file.
- Ordinary JSON and GUI results are buffered. Grid export uses a copy of the loaded rows. Large files, very wide rows, many result tabs, undo snapshots, sorting and filtering can consume substantial memory or UI time. Navigation currently lists up to 5,000 tables/views. The grid supports 512 columns.
- Further roadmap items include a full SQL formatter, regex search, bookmarks, dedicated BLOB/image viewers, richer procedure and sequence navigation, output parameter binding, driver-specific plugins, project organization and a background task manager. The desktop controller still contains several UI responsibilities in App.h.
