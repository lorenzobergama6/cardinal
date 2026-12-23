# Cardinal agent protocol 1

Use the CLI as a subprocess with UTF-8 input and output. Set CARDINAL_CONNECTION to a saved profile or pass CARDINAL_CONNECTION_STRING through the subprocess environment. Keep progress and diagnostic stderr separate from stdout.

Run `cardinal-cli skill` from your project directory to install the bundled Agent Skill at `.agents/skills/cardinal/SKILL.md`. This offline command returns a JSON receipt containing `ok` and `output` and is available on the command line only. Use `-o PATH` to choose another skill file. Reinstalling replaces that file on success.

## Choose a mode

- Discover commands without connecting with `cardinal-cli capabilities` or `cardinal-cli --help --format json`. The metadata list applies to both command-line and session requests.
- For one operation use `cardinal-cli query --format json --params '[42]' 'SELECT ?'`. Pass an argv list rather than interpolating SQL into a shell command. Omit the positional query to read SQL from stdin.
- For multiple requests launch `cardinal-cli serve --read-only --timeout 30 --max-rows 100`. The timeout requires driver support. Remove --read-only only when writes are intended.
- For bulk transfer use `cardinal-cli export -f report.sql --format jsonl -o rows.jsonl`. Check the JSON receipt, including truncated, and process exit status.

See [examples/agent.py](examples/agent.py) for a runnable client. The sample query uses SELECT without FROM, supported by SQLite.

## JSON representation

Cardinal accepts UTF-8 and JSON Unicode escapes, including paired UTF-16 surrogates. Documents may contain up to 128 nested arrays and objects. For repeated object keys, the last value wins. Use unique keys for portability.

Integer tokens must fit a signed or unsigned 64-bit integer. Fractional and exponent forms must fit a finite double. Use a string ID for larger identifiers and typed decimal strings for exact fractions. A binding can have a narrower range than its JSON representation. Malformed input produces a usage error. Match the error code rather than the parser's diagnostic text.

## Handshake and requests

Wait for the first line before sending a request. A successful connection produces an event such as

```json
{"ok":true,"event":"ready","dbms":"SQLite","protocol_version":1,"read_only":true}
```

A startup failure returns an error object and closes the process. Send one compact JSON object followed by a newline and flush. Include a distinct string or integer id. Match by id, particularly when cancelling. A request error leaves the session available. An empty line is ignored.

```jsonl
{"id":1,"op":"capabilities"}
{"id":2,"op":"tables","schema":"public","like":"order%"}
{"id":3,"op":"columns","table":"orders","schema":"public"}
{"id":4,"op":"keys","table":"orders","schema":"public"}
{"id":5,"sql":"SELECT id, amount FROM public.orders WHERE id = ?","params":[42]}
{"id":6,"op":"open","sql":"SELECT id FROM public.orders ORDER BY id","max_rows":100}
```

The example assumes the referenced schema and objects exist. If reply 6 has has_more=true, send `{"id":7,"op":"fetch","max_rows":100}`. Repeat only while has_more remains true. Otherwise the cursor is already closed. To stop early send `{"id":8,"op":"close_cursor"}`. One open cursor is allowed per session. Paging expects a single result set. Use query to receive multiple results from one batch.

| Operation | Inputs and meaning |
| --- | --- |
| ping, capabilities, quit | Check protocol liveness, discover fields, close the session |
| query | sql, optional params, timeout and max_rows. Implied when sql is present without op |
| script | sql, optional atomic boolean, timeout and max_rows per statement. Stops on error |
| open, fetch, close_cursor | Start a paged query, read the next page, discard remaining rows |
| begin, commit, rollback | Explicit ODBC transaction control. Commit and rollback restore autocommit |
| cancel | Request cancellation of the current driver operation. Does not target a queued request by id |
| catalogs, schemas, tables, procedures | Optional catalog, schema and like filters as appropriate |
| columns, describe, keys, indexes, foreign-keys | table, optional schema and catalog |
| info | Return property and value pairs for the open connection. Unknown values are null |
| dsns | Enumerate local data source names and descriptions. The CLI also offers this offline |
| types | Driver-supported SQL types |
| references, privileges, column-privileges | table, optional schema and catalog. References shows incoming foreign keys |
| procedure-params | Pass the procedure name in table, with optional schema and catalog |
| native-sql | Translate sql without executing it. Returns a single sql column |
| isolation | Set level on the current connection outside a transaction with no open cursor |
| ddl | table, optional schema on supported engines |
| explain | sql and optional params on supported engines |

Normal queries are serialized. Cancel is processed separately and can reply before the interrupted query. Its requested field indicates the presence of a statement when the cancel request arrived. Wait for the original reply to determine the outcome. Driver support varies. Ping checks the process, not the database server. Use a simple engine-appropriate query for a database round trip.

## Optional ODBC operations

Check `capabilities` for operations implemented by Cardinal, then `info` for properties reported by the connected driver. For example, `{"op":"isolation","level":"serializable"}` requests serializable isolation. The other level names are `read-uncommitted`, `read-committed` and `repeatable-read`. Check the `isolation` property for the current setting. Handle driver errors even when a function is advertised.

To visit rows out of order, explicitly request a scrollable cursor. For example, on a result with more than 100 rows, these requests read rows 1–10, then 51–60, then 1–10.

```jsonl
{"id":11,"op":"open","sql":"SELECT id FROM orders ORDER BY id","scrollable":true,"max_rows":10}
{"id":12,"op":"fetch","row":51,"max_rows":10}
{"id":13,"op":"fetch","row":1,"max_rows":10}
{"id":14,"op":"close_cursor"}
```

`row` is a positive, one-based integer up to 2,147,483,647. Omit it to continue sequentially. The cursor closes as soon as `has_more` is false, including when a seek passes the end. Use stable ordering and a read-only query. Drivers can reject scrollability. Cardinal never retries the SQL automatically.

## Parameters and types

The params array binds positional question marks. Use native JSON null, boolean, string, signed 64-bit integer and floating-point values. For exact values use typed strings, particularly if your language parses JSON numbers as double.

```json
{"id":"exact","op":"query","sql":"SELECT ?, ?","params":[{"type":"bigint","value":"9007199254740993"},{"type":"decimal","value":"1234567890.0100"}]}
```

Decimal parameters accept up to 38 digits. Database coercion can still affect returned precision. Use a string for text. Identifiers are SQL syntax and cannot be substituted through a value placeholder.

A single successful result has ok, columns, rows, row_count, affected_rows, truncated, has_more, message, elapsed_ms and warnings. Session replies include transaction and the supplied id. Rows are arrays aligned by ordinal with columns so joined columns can share a name. Multiple results use a top-level results array of these objects. The first result carries the elapsed time for an entire ODBC execution. Metadata and cursor pages may report zero elapsed time.

- SQL NULL becomes JSON null. Decimal, time and date values are strings. Binary fields use lowercase hex. Large integers outside the safe JavaScript range are strings. Non-convertible driver text is preserved.
- row_count counts returned rows. affected_rows describes DML and can be null when unknown.
- truncated=true means the configured limit discarded additional rows. Use open from the start when pagination is needed. Avoid resubmitting writes to recover output.
- --format jsonl is a row stream, distinct from serve. Duplicate column labels receive suffixes such as id_2. Prefer the JSON envelope for metadata or multiple result boundaries.

## Errors and transactions

```json
{"id":"a","ok":false,"transaction":false,"error":{"code":"query_failed","message":"Example database error","sqlstate":"HY000","native_code":1}}
```

Inspect error.code. When available, diagnostics includes the ODBC records, sqlstate and native_code. Script statement_index is one-based. A failed operation may have had effects already. Check transaction state, roll back an open transaction if appropriate, and avoid blindly retrying writes. A disconnect rolls back an unfinished manual transaction. Database-specific implicit commits and nontransactional tables are outside that guarantee.

| Exit | Meaning |
| --- | --- |
| 0 | Command completed or session ended normally |
| 1 | Invalid arguments, request or parameters |
| 2 | Connection failed |
| 3 | Query failed or rejected |
| 4 | Driver installation failed |
| 5 | File or output failure |

Errors go to stdout for JSON envelopes, serve and file receipts. For direct table, CSV, TSV or JSONL streams, errors go to stderr. Check per-request ok inside serve even if the process exits with 0.
