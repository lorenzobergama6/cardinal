#include "Drivers.h"
#include "Protocol.h"
#include "Skill.h"
#include <iostream>
#include <map>

#include <algorithm>
#include <charconv>
#ifdef _WIN32
#include <io.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <unistd.h>
#endif

namespace cli {
constexpr auto help = "Cardinal " CARDINAL_VERSION R"( | ODBC client
cardinal-cli COMMAND [OPTIONS]
  capabilities | version | drivers | dsns | install-driver NAME
  skill [-o PATH]       Install the Cardinal agent skill in .agents/skills/cardinal/SKILL.md
  connections list | connections add NAME -s CS | connections remove NAME
  Use env:CARDINAL_DB_NAME for CS to keep credentials out of saved profiles.
  test | info | types | schemas | catalogs | tables | procedures [--schema S] [--like PATTERN]
  columns | describe | keys | indexes | foreign-keys TABLE [--schema S] [--catalog C]
  references | privileges | column-privileges TABLE [--schema S] [--catalog C]
  procedure-params NAME [--schema S] [--catalog C]
  ddl TABLE | explain [SQL] | native-sql [SQL]
  import TABLE -f CSV [--schema S] [--null TEXT] [--batch-size 1..1000]
  query [SQL] | script [SQL] | export [SQL] -o PATH [--fetch-size 1..1000]
  isolation LEVEL       Test a session isolation level on this connection
  serve                 One JSON request per line on one persistent connection
Connection: -c NAME / -s CS or CARDINAL_CONNECTION / CARDINAL_CONNECTION_STRING
SQL: positional, -q SQL, -f FILE or stdin. Use --params '[1,"abc",null]' with ?
--format json|jsonl|csv|tsv|table   JSON when piped, CSV for export
--max-rows N   1..1000000, 0 streams all rows for CSV/TSV/JSONL
--timeout SEC  --read-only  --pretty  --no-header  --max-width N  --null TEXT
--isolation LEVEL  read-uncommitted, read-committed, repeatable-read or serializable
--atomic       Wrap a script in one transaction
--output PATH  Replace file only on success
Examples:
  cardinal-cli query -c local 'select ?' --params '[42]'
  cardinal-cli serve -c local --read-only
  {"id":1,"op":"query","sql":"select ?","params":[42]}
  {"id":2,"op":"open","sql":"select * from t","max_rows":20}
  {"id":3,"op":"fetch","max_rows":20}
  {"op":"close_cursor"}  {"op":"quit"}
Exit 0 success, 1 usage, 2 connection, 3 query, 4 driver, 5 I/O.
)";

struct Args {
    std::string cmd, format = isatty(fileno(stdout)) ? "table" : "json";
    std::map<std::string, std::string> opt;
    std::vector<std::string> pos;

    bool has(const std::string &key) const { return opt.contains(key); }

    std::string get(const std::string &key, std::string fallback = "") const {
        auto it = opt.find(key);
        if (it != opt.end())
            return it->second;
        return fallback;
    }
};

void require(bool ok, std::string msg) {
    if (!ok)
        throw std::invalid_argument(msg);
}

int number(std::string value, int lo, int hi) {
    int n = 0;
    auto [p, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
    require(ec == std::errc{} && p == value.data() + value.size() && n >= lo && n <= hi,
            "Expected integer " + std::to_string(lo) + ".." + std::to_string(hi));
    return n;
}

void parse(Args &a, int argc, char **argv) {
    const std::map<std::string, std::string> aliases{{"-c", "connection"}, {"-s", "connection-string"},
                                                     {"-q", "sql"},        {"-f", "file"},
                                                     {"-o", "output"},     {"-h", "help"}};
    constexpr std::string_view valued[]{
        "connection", "connection-string", "sql",      "file",   "output", "params",  "timeout",
        "max-rows",   "max-width",         "format",   "schema", "like",   "catalog", "null",
        "batch-size", "fetch-size",        "isolation"};
    constexpr std::string_view flags[]{"read-only", "pretty", "help", "no-header", "atomic", "version"};
    bool positional = false;
    for (int i = 1; i < argc; ++i) {
        std::string token = argv[i];
        if (!positional && token == "--") {
            positional = true;
            continue;
        }
        if (positional || !token.starts_with("-") || token == "-") {
            if (a.cmd.empty())
                a.cmd = token;
            else
                a.pos.push_back(token);
            continue;
        }
        auto eq = token.find('=');
        auto key = token.substr(0, eq);
        if (aliases.contains(key))
            key = aliases.at(key);
        else if (key.starts_with("--"))
            key.erase(0, 2);
        require(!a.has(key), "Duplicate option " + key);
        if (std::ranges::contains(flags, key)) {
            require(eq == std::string::npos, "Flag takes no value");
            a.opt[key] = "1";
            continue;
        }
        require(std::ranges::contains(valued, key), "Unknown option " + key);
        require(eq != std::string::npos || (i + 1 < argc && !std::string(argv[i + 1]).starts_with("--") &&
                                            !aliases.contains(argv[i + 1])),
                "Missing value for " + key);
        a.opt[key] = eq == std::string::npos ? argv[++i] : token.substr(eq + 1);
        require(key == "null" || !a.opt[key].empty(), "Empty value for " + key);
    }
    if (a.has("version"))
        a.cmd = "version";
    if (a.cmd == "exec")
        a.cmd = "query";
    if (a.cmd == "serve" || a.cmd == "capabilities" || a.cmd == "skill")
        a.format = "json";
    else
        a.format = a.get("format", a.cmd == "export" ? "csv" : a.format);
    require(std::ranges::contains(formats, a.format), "Invalid format");
    if (a.cmd == "import" || a.format == "csv")
        require(a.get("null").find_first_of(",\"\r\n") == std::string::npos,
                "CSV --null cannot contain commas, quotes or line breaks");
    require(!(a.has("connection") && a.has("connection-string")), "Choose one connection");
    require(!a.has("atomic") || a.cmd == "script", "--atomic requires script");
}

std::string connection(const Args &a) {
    auto name = a.get("connection", env("CARDINAL_CONNECTION"));
    auto raw = a.get("connection-string", env("CARDINAL_CONNECTION_STRING"));
    if (!a.has("connection") && !raw.empty())
        return connectionForOpen(raw, {});
    require(!name.empty(), "Provide -c NAME, -s CS or CARDINAL_CONNECTION_STRING");
    auto c = ConnectionStore::get(name);
    require(c.has_value(), "Unknown connection " + name);
    return connectionForOpen(c->connectionString, c->driver);
}

// Parse one RFC-style record including escaped quotes and embedded line breaks.
bool csvRecord(std::istream &f, Row &row, const std::optional<std::string> &nullMarker) {
    row.clear();
    if (f.peek() == EOF)
        return false;
    for (;;) {
        std::string field;
        bool quoted = f.peek() == '"';
        if (quoted) {
            f.get();
            for (;;) {
                int next = f.get();
                require(next != EOF, "Unclosed quoted CSV field");
                if (next == '"') {
                    if (f.peek() != '"')
                        break;
                    f.get();
                }
                field += char(next);
            }
        } else {
            while (f.peek() != EOF && f.peek() != ',' && f.peek() != '\n' && f.peek() != '\r') {
                int ch = f.get();
                require(ch != '"', "Unexpected CSV quote");
                field += char(ch);
            }
        }
        row.push_back(!quoted && nullMarker && field == *nullMarker ? Cell{} : Cell{field});
        int end = f.get();
        if (end == ',')
            continue;
        if (end == '\r' && f.peek() == '\n')
            f.get();
        require(end == EOF || end == '\n' || end == '\r', "Invalid CSV separator");
        return true;
    }
}

QueryResult importCsv(OdbcConnection &db, const Args &a, int timeout, int batchSize) {
    std::ifstream f(a.get("file"), std::ios::binary);
    if (!f)
        throw std::ios_base::failure("Cannot read CSV");
    f.exceptions(std::ios::badbit);
    Row header;
    require(csvRecord(f, header, {}), "CSV header required");
    std::string sql = "INSERT INTO " + (a.has("schema") ? db.quote(a.get("schema")) + "." : "") +
                      db.quote(a.pos[0]) + " (",
                marks;
    for (auto &col : header) {
        require(col && !col->empty(), "Empty CSV column name");
        if (!marks.empty()) {
            sql += ",";
            marks += ",";
        }
        sql += db.quote(*col);
        marks += "?";
    }
    sql += ") VALUES (" + marks + ")";
    std::optional<std::string> marker;
    if (a.has("null"))
        marker = a.get("null");
    int64_t count = 0;
    db.control("begin");
    try {
        auto next = [&](Row &row) {
            if (!csvRecord(f, row, marker))
                return false;
            require(row.size() == header.size(),
                    "Column count mismatch in record " + std::to_string(count + 2));
            ++count;
            return true;
        };
        db.insertRows(sql, next, timeout, batchSize);
        db.control("commit");
    } catch (...) {
        if (db.manual())
            db.control("rollback");
        throw;
    }
    QueryResult r;
    r.affected = count;
    r.message = std::to_string(count) + " rows imported";
    return r;
}

QueryResult local(const Args &a) {
    QueryResult r;
    auto &p = a.pos;
    if (a.cmd == "dsns")
        return OdbcConnection::dataSources();
    if (a.cmd == "drivers") {
        r.columns = {"name", "source", "installed", "downloadable", "path", "description", "template"};
        r.types = {"text", "text", "bool", "bool", "text", "text", "text"};
        for (auto &d : listDrivers())
            r.rows.push_back({d.name, d.source, d.installed ? "1" : "0", d.downloadable ? "1" : "0", d.path,
                              d.description, d.tmpl});
    } else if (a.cmd == "install-driver") {
        require(p.size() == 1, "Expected driver name");
        r.columns = {"name", "path"};
        r.types = {"text", "text"};
        r.rows = {{p[0], installDriver(p[0])}};
    } else if (a.cmd == "version") {
        r.columns = {"version"};
        r.types = {"text"};
        r.rows = {{CARDINAL_VERSION}};
    } else {
        std::string sub = p.empty() ? "list" : p.front();
        if (sub == "list") {
            require(p.size() <= 1, "Unexpected argument");
            r.columns = {"name", "connection_string"};
            r.types = {"text", "text"};
            for (auto &c : ConnectionStore::load())
                r.rows.push_back({c.name, "***"});
        } else {
            require(p.size() == 2, "Expected connections add/remove NAME");
            if (sub == "add") {
                ConnectionStore::upsert(
                    {p[1], a.get("connection-string", env("CARDINAL_CONNECTION_STRING")), {}});
                r.message = "Saved";
            } else {
                require(sub == "remove", "Unknown connection operation");
                require(ConnectionStore::remove(p[1]), "Unknown connection");
                r.message = "Removed";
            }
        }
    }
    r.count = r.rows.size();
    if (r.message.empty())
        r.message = std::to_string(r.count) + " row(s)";
    return r;
}
} // namespace cli

using namespace cli;

int main(int argc, char **argv) {
    Args a;
    int status = 1;
    try {
        parse(a, argc, argv);
        if (a.has("help") || a.cmd == "help") {
            if (a.get("format") == "json")
                line(capabilities());
            else
                std::cout << help;
            return 0;
        }
        if (a.cmd == "capabilities") {
            line(capabilities());
            return 0;
        }
        if (a.cmd == "skill") {
            require(a.pos.empty(), "skill takes no positional arguments");
            for (const auto &[key, value] : a.opt)
                require(key == "output" || key == "format", "Unexpected skill option " + key);
            require(a.get("format", "json") == "json", "skill uses JSON");
            const fs::path path = a.get("output", ".agents/skills/cardinal/SKILL.md");
            status = 5;
            if (path.has_parent_path())
                fs::create_directories(path.parent_path());
            atomicWrite(path, [](std::ostream &out) { out << cardinalSkill; });
            line({{"ok", true}, {"output", path.string()}});
            return 0;
        }
        std::string_view cmd = a.cmd;
        constexpr std::string_view offlineCommands[]{"connections", "drivers", "dsns", "install-driver",
                                                     "version"};
        bool offline = std::ranges::contains(offlineCommands, cmd);
        constexpr std::string_view sqlCommands[]{"native-sql", "explain", "query", "export", "script"};
        bool sql = std::ranges::contains(sqlCommands, cmd);
        constexpr std::string_view otherCommands[]{"test", "ddl", "import", "serve", "info", "isolation"};
        bool other = std::ranges::contains(otherCommands, cmd);
        bool metaCmd = std::ranges::contains(meta, cmd);
        require(sql || offline || metaCmd || other, "Unknown command. Run --help or capabilities");
        if (!sql) {
            require(!a.has("params") && !a.has("sql") && (!a.has("file") || cmd == "import"),
                    "Unexpected SQL option");
        }
        if (cmd == "import")
            require(a.has("file"), "import requires -f CSV");
        if (cmd == "script" || cmd == "native-sql")
            require(!a.has("params"), std::format("{} does not bind parameters", cmd));
        require(!a.has("batch-size") || cmd == "import", "--batch-size requires import");
        require(!a.has("isolation") || (!offline && cmd != "isolation"),
                "--isolation requires a database operation");
        if (offline && cmd != "connections" && cmd != "install-driver")
            require(a.pos.empty(), "Unexpected argument");
        bool stream =
            sql && cmd != "native-sql" && (a.format == "csv" || a.format == "tsv" || a.format == "jsonl");
        require(!a.has("fetch-size") || (cmd == "export" && stream),
                "--fetch-size requires a CSV, TSV or JSONL export");
        int batchSize = number(a.get("batch-size", "1"), 1, 1000);
        int width = number(a.get("max-width", "60"), 8, 1000000);
        Options opts;
        opts.fetchSize = number(a.get("fetch-size", "1"), 1, 1000);
        opts.limit =
            number(a.get("max-rows", cmd == "export" && stream ? "0" : "1000"), stream ? 0 : 1, 1000000);
        opts.timeout = number(a.get("timeout", "0"), 0, 86400);
        Json j = {{"op", cmd == "export" ? "query" : cmd}};
        if (sql) {
            require(int(a.has("sql")) + a.has("file") + !a.pos.empty() <= 1, "Use one SQL source");
            std::string text;
            if (a.has("sql"))
                text = a.get("sql");
            else if (!a.pos.empty()) {
                for (auto &part : a.pos) {
                    if (!text.empty())
                        text += ' ';
                    text += part;
                }
            } else if (a.has("file") && a.get("file") != "-") {
                status = 5;
                text = readFile(a.get("file"));
                status = 1;
            } else {
                require(!isatty(fileno(stdin)), "Missing SQL");
                text.assign(std::istreambuf_iterator<char>(std::cin), {});
            }
            require(!isBlank(text), "Missing SQL");
            j["sql"] = std::move(text);
            if (a.has("params")) {
                j["params"] = Json::parse(a.get("params"));
                require(j["params"].is_array(), "Expected params array");
            }
            if (a.has("atomic"))
                j["atomic"] = true;
        } else if (!offline) {
            if (cmd == "isolation") {
                require(a.pos.size() == 1, "Expected isolation level");
                j["level"] = a.pos[0];
            } else if (std::ranges::contains(tableOps, cmd)) {
                require(a.pos.size() == 1, "Expected table name");
                j["table"] = a.pos[0];
            } else
                require(a.pos.empty(), "Unexpected argument");
            for (std::string key : {"schema", "like", "catalog"})
                if (a.has(key))
                    j[key] = a.get(key);
        }
        require(cmd != "export" || a.has("output"), "export requires -o PATH");
        require(cmd != "serve" || !a.has("output"), "serve uses stdout");
        OdbcConnection db;
        if (!offline) {
            auto cs = connection(a);
            status = 2;
            db.connect(cs, a.has("read-only"));
            status = 3;
            if (a.has("isolation"))
                db.setIsolation(a.get("isolation"));
            if (cmd == "serve") {
                serve(db, opts, a.has("read-only"));
                return 0;
            }
        }
        int64_t written = 0;
        bool truncated = false;
        auto run = [&](std::ostream &out) {
            std::vector<QueryResult> results;
            const bool header = !a.has("no-header");
            const auto nullText = a.get("null");
            auto print = [&](const QueryResult &r, const Row *row) {
                writeRow(out, r, row, a.format, header, nullText, width);
                if (!out)
                    throw std::ios_base::failure("Output failed");
            };
            if (stream)
                opts.sink = print;
            if (offline) {
                status = cmd == "install-driver" ? 4 : 5;
                results.push_back(local(a));
            } else if (cmd == "test") {
                QueryResult r;
                r.columns = {"dbms"};
                r.types = {"text"};
                r.rows = {{db.dbmsName()}};
                r.count = 1;
                r.message = "Connection OK";
                results.push_back(std::move(r));
            } else if (cmd == "import") {
                if (a.has("read-only"))
                    throw Rejected("Import requires writes");
                status = 3;
                results.push_back(importCsv(db, a, opts.timeout, batchSize));
            } else {
                status = 3;
                results = request(db, j, opts, a.has("read-only"));
            }
            status = 5;
            for (auto &r : results) {
                written += r.count;
                truncated |= r.truncated;
            }
            if (a.format == "json")
                out << envelope(results).dump(a.has("pretty") ? 2 : -1) << '\n';
            else
                for (auto &r : results) {
                    if (!stream && !r.columns.empty()) {
                        print(r, nullptr);
                        for (auto &row : r.rows)
                            print(r, &row);
                    }
                    std::cerr << r.message << " (" << r.elapsedMs << " ms)\n";
                    if (!r.warnings.empty())
                        std::cerr << r.warnings.dump() << '\n';
                }
            out.flush();
            if (!out)
                throw std::ios_base::failure("Output failed");
        };
        if (a.has("output")) {
            status = 5;
            atomicWrite(a.get("output"), run);
            line({{"ok", true},
                  {"output", a.get("output")},
                  {"row_count", written},
                  {"truncated", truncated}});
        } else
            run(std::cout);
        return 0;
    } catch (const std::exception &e) {
        if (dynamic_cast<const std::invalid_argument *>(&e))
            status = 1;
        if (dynamic_cast<const std::ios_base::failure *>(&e))
            status = 5;
        bool rejected = dynamic_cast<const Rejected *>(&e);
        if (rejected)
            status = 3;
        const char *codes[] = {"", "usage", "connection_failed", "query_failed", "driver", "io"};
        auto error = failure(rejected ? "read_only" : codes[status], e);
        if (a.has("output") || a.format == "json" || a.cmd == "serve")
            line(error);
        else
            std::cerr << error.dump(-1, true) << '\n';
        return status;
    }
}
