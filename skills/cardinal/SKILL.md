---
name: cardinal
description: Use cardinal-cli to inspect ODBC database schemas, run parameterized SQL, export query results, and manage persistent JSON Lines database sessions.
---

# Cardinal

Use the installed `cardinal-cli` executable. Discover the installed version and its supported commands with `cardinal-cli capabilities` before relying on optional operations.

## Connect and inspect

- Run `cardinal-cli drivers --format json`, `cardinal-cli dsns --format json`, or `cardinal-cli connections list --format json` to discover available connections without opening a database.
- Use `-c NAME` for a saved profile, `CARDINAL_CONNECTION` for the default profile, or supply `CARDINAL_CONNECTION_STRING` through the subprocess environment. Keep real credentials out of arguments, SQL, logs and skill files. Saved profiles can reference an environment variable such as `env:CARDINAL_DB_REPORTS`.
- Use `cardinal-cli info -c NAME --format json` to identify the DBMS and driver capabilities. Inspect `catalogs`, `schemas`, `tables`, `columns TABLE`, `keys TABLE` and `foreign-keys TABLE` as needed. Pass exact object names with `--catalog` or `--schema` where supported.
- Use `--read-only` for investigation. The SQL filter is advisory and database permissions remain important. Execute changes only when the user requests or authorizes them.

## Run SQL

Prefer an argument list in subprocess code so SQL and JSON are kept intact. For a single query, use explicit JSON output, a row limit and a driver-supported timeout.

```sh
cardinal-cli query -c local --read-only --format json --max-rows 100 --timeout 30 --params '[42]' 'SELECT ? AS answer'
```

The SQL example uses syntax supported by SQLite. Adapt queries to the connected database. Bind values using positional `?` placeholders and a JSON array, including strings, numbers, booleans and null. Use `{"type":"decimal","value":"123.4500"}` or `{"type":"bigint","value":"9007199254740993"}` for exact numeric values. Identifiers need dialect-appropriate quoting.

Inspect the exit status and JSON `ok` field. Rows are arrays aligned with the column metadata by ordinal. Check `truncated`, `warnings` and `affected_rows`. Large integers may be strings, decimals are strings, binary fields are hex strings, and SQL NULL is JSON null. Multiple result sets appear under `results`.

Use `script --atomic -f FILE` for a sequence intended to run in one transaction. Database-specific implicit commits and nontransactional tables can limit rollback. Use `export -f FILE --format jsonl -o PATH` for large results. Check the receipt and truncation status. `--output` replaces its destination on success.

## Persistent sessions

Use `cardinal-cli serve -c NAME --read-only --timeout 30 --max-rows 100` for repeated requests, cursor paging or shared transaction state. Omit `--read-only` when writes are intended.

1. Start the subprocess with UTF-8 stdin and stdout. Keep stderr separate. Wait for the first JSON line and verify `ok`, `event: "ready"` and `protocol_version: 1`.
2. Send one compact JSON object followed by a newline and flush. Match replies to the request `id`. Check every reply's `ok` field even when the process exits successfully.
3. Use `query` for ordinary queries. Use `open` and `fetch` for pages of one result set. Fetch only while `has_more` is true. Send `close_cursor` to discard remaining rows early.
4. Send `quit` when finished.

```jsonl
{"id":1,"op":"tables","schema":"public","like":"order%"}
{"id":2,"op":"columns","schema":"public","table":"orders"}
{"id":3,"op":"open","sql":"SELECT id FROM public.orders ORDER BY id","max_rows":100}
{"id":4,"op":"fetch","max_rows":100}
{"id":5,"op":"quit"}
```

Use real discovered identifiers. Send the fetch request conditionally on the previous reply. One cursor can be open at a time. Requests normally execute serially. A `cancel` request can reply before the interrupted query, so wait for the original ID to determine the outcome.

Check `capabilities` and `info` to discover available operations. Driver support for timeouts, cancellation, scrollable cursors, isolation and metadata varies. For complete session details, consult the Cardinal package's `share/doc/cardinal/AGENT_PROTOCOL.md` or the repository's `AGENT_PROTOCOL.md` when available.

## Handle failures

Use the error `code`, `sqlstate`, `native_code` and diagnostics when present. Exit codes 1 through 5 mean usage, connection, query, driver and I/O failures respectively. A request failure can leave a session usable. Check `transaction` and roll back an open transaction when appropriate. A failed operation may have already modified data, so verify its effects before retrying.
