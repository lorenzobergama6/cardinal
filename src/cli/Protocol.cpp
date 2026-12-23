#include "Protocol.h"
#include "SqlText.h"
#include <algorithm>
#include <iostream>
#include <thread>
#include <condition_variable>
#include <deque>
#include <syncstream>

namespace cli {

Json failure(std::string code, const std::exception &e) {
    Json data = Json::object();
    if (auto d = dynamic_cast<const DbError *>(&e))
        data = d->details;
    data["message"] = e.what();
    data["code"] = code;
    return {{"ok", false}, {"error", data}};
}

Json capabilities() {
    return {{"ok", true},
            {"version", CARDINAL_VERSION},
            {"protocol_version", 1},
            {"metadata", Json::Array(meta.begin(), meta.end())},
            {"requires_table", Json::Array(tableOps.begin(), tableOps.end())},
            {"commands", Json::array({"version", "capabilities", "skill", "drivers", "install-driver",
                                      "connections", "test", "query", "script", "export", "serve", "ddl",
                                      "explain", "import", "dsns", "info", "native-sql", "isolation"})},
            {"serve_ops", Json::array({"ping", "capabilities", "query", "script", "open", "fetch",
                                       "close_cursor", "begin", "commit", "rollback", "quit", "cancel", "ddl",
                                       "explain", "info", "dsns", "native-sql", "isolation"})},
            {"paging",
             {{"open", "One cursor per session"},
              {"fetch", "Continue while has_more is true"},
              {"close_cursor", "Discard remaining rows"}}},
            {"values",
             {{"decimal", "string"},
              {"integer", "number or string outside the safe JSON integer range"},
              {"binary", "hex string"},
              {"null", nullptr}}},
            {"request_fields",
             {{"id", "echoed unchanged"},
              {"sql", "string"},
              {"params", "array"},
              {"max_rows", "1..1000000"},
              {"timeout", "seconds, 0..86400"},
              {"atomic", "script only"},
              {"scrollable", "open only, boolean"},
              {"row", "fetch only, 1-based position on a scrollable cursor"},
              {"level", "isolation only, read-uncommitted/read-committed/repeatable-read/serializable"},
              {"like", "search pattern"},
              {"catalog", "string"},
              {"schema", "string"},
              {"table", "string"}}},
            {"formats", Json::Array(formats.begin(), formats.end())},
            {"default_max_rows", 1000},
            {"max_rows", 1000000},
            {"params", Json::array({"null", "boolean", "number", "string",
                                    Json{{"type", "bigint"}, {"value", "9007199254740993"}},
                                    Json{{"type", "decimal"}, {"value", "123.45"}}})},
            {"examples", Json::array({Json{{"id", 1}, {"sql", "select ?"}, {"params", Json::array({42})}},
                                      Json{{"id", 2}, {"op", "columns"}, {"table", "orders"}}})},
            {"exit_codes",
             {{"usage", 1}, {"connection_failed", 2}, {"query_failed", 3}, {"driver", 4}, {"io", 5}}}};
}

// A vector initializer list would copy every row of a cursor page.
static std::vector<QueryResult> singleResult(QueryResult result) {
    std::vector<QueryResult> results;
    results.push_back(std::move(result));
    return results;
}

std::vector<QueryResult> request(OdbcConnection &db, const Json &j, Options opts, bool readOnly) {
    require(j.is_object(), "Expected an object");
    static constexpr std::string_view fields[]{"sql",     "op",    "id",         "params",  "max_rows",
                                               "timeout", "table", "schema",     "catalog", "like",
                                               "atomic",  "level", "scrollable", "row"};
    for (auto &[key, v] : j.items())
        require(std::ranges::contains(fields, key), "Unknown field " + key);
    std::string op = j.value("op", j.contains("sql") ? "query" : "");
    require(!j.contains("sql") || op == "query" || op == "script" || op == "open" || op == "explain" ||
                op == "native-sql",
            "Unexpected sql field");
    require(!j.contains("params") || op == "query" || op == "open" || op == "explain",
            "Unexpected params field");
    if (j.contains("max_rows")) {
        require(j.at("max_rows").is_number_integer(), "Expected integer max_rows");
        opts.limit = number(j.at("max_rows").dump(), 1, 1000000);
    }
    if (j.contains("timeout"))
        opts.timeout = number(j.at("timeout").dump(), 0, 86400);
    opts.params = j.value("params", Json::array());
    require(opts.params.is_array(), "Expected params array");
    require(!j.contains("atomic") || op == "script", "atomic requires script");
    require(!j.contains("level") || op == "isolation", "level requires isolation");
    require(!j.contains("scrollable") || op == "open", "scrollable requires open");
    require(!j.contains("row") || op == "fetch", "row requires fetch");
    if (op == "info")
        return singleResult(db.connectionInfo());
    if (op == "dsns")
        return singleResult(OdbcConnection::dataSources());
    if (op == "native-sql") {
        const auto &sql = j.at("sql").get<std::string>();
        require(!isBlank(sql), "Missing SQL");
        return singleResult(db.nativeSql(sql));
    }
    if (op == "isolation") {
        db.setIsolation(j.at("level").get<std::string>());
        return {};
    }
    if (op == "ddl") {
        std::string table = j.at("table").get<std::string>();
        require(!table.empty(), "Missing table");
        auto engine = lowerCase(db.dbmsName());
        std::string schema = j.value("schema", "");
        if (engine.contains("sqlite")) {
            opts.params = Json::array({table});
            return db.execute("SELECT sql FROM " + (schema.empty() ? "" : db.quote(schema) + ".") +
                                  "sqlite_master WHERE name=? AND type IN ('table','view')",
                              opts);
        }
        if (engine.contains("mysql") || engine.contains("mariadb"))
            return db.execute("SHOW CREATE TABLE " + db.quoteQualified(schema, table), opts);
        throw std::invalid_argument("DDL supports SQLite and MySQL/MariaDB");
    }
    if (std::ranges::contains(meta, op)) {
        auto table = j.value("table", j.value("like", ""));
        if (std::ranges::contains(tableOps, op))
            require(!table.empty(), "Missing table");
        return singleResult(
            db.metadata(op, j.value("schema", ""), table, opts.limit, j.value("catalog", "")));
    }
    if (op == "fetch") {
        int row = 0;
        if (j.contains("row")) {
            require(j.at("row").is_number_integer(), "Expected an integer row");
            row = number(j.at("row").dump(), 1, 2147483647);
        }
        return singleResult(db.fetch(opts.limit, row));
    }
    if (op == "close_cursor") {
        db.close();
        return {};
    }
    if (op == "begin" || op == "commit" || op == "rollback") {
        db.control(op);
        return {};
    }
    require(op == "query" || op == "open" || op == "script" || op == "explain", "Unknown operation");
    std::string sql = j.value("sql", "");
    require(!isBlank(sql), "Missing SQL");
    if (readOnly) {
        auto reason = checkReadOnly(sql);
        if (!reason.empty())
            throw Rejected(reason);
    }
    if (op == "explain") {
        auto engine = lowerCase(db.dbmsName());
        require(engine.contains("sqlite") || engine.contains("mysql") || engine.contains("mariadb") ||
                    engine.contains("postgres") || engine.contains("duckdb"),
                "Unsupported EXPLAIN dialect");
        require(sqltext::splitStatements(sql, sqltext::dialect(db.dbmsName())).size() == 1,
                "Explain expects one statement");
        return db.execute((engine.contains("sqlite") ? "EXPLAIN QUERY PLAN " : "EXPLAIN ") + sql, opts);
    }
    if (op == "open") {
        opts.scrollable = j.value("scrollable", false);
        return singleResult(db.open(sql, opts));
    }
    if (op == "query")
        return db.execute(sql, opts);
    require(opts.params.empty(), "Use query for parameter binding");
    auto parts = sqltext::splitStatements(sql, sqltext::dialect(db.dbmsName()));
    require(!parts.empty(), "No statements");
    bool atomic = j.value("atomic", false);
    if (atomic)
        db.control("begin");
    std::vector<QueryResult> out;
    int index = 0;
    try {
        for (auto &p : parts) {
            ++index;
            auto result = db.execute(p.text(sql), opts);
            for (auto &r : result)
                out.push_back(std::move(r));
        }
        if (atomic)
            db.control("commit");
    } catch (DbError &e) {
        e.details["statement_index"] = index;
        if (atomic && db.manual())
            db.control("rollback");
        throw;
    } catch (...) {
        if (atomic && db.manual())
            db.control("rollback");
        throw;
    }
    return out;
}

Json envelope(const std::vector<QueryResult> &results) {
    if (results.empty())
        return {{"ok", true}};
    if (results.size() == 1)
        return resultJson(results.front());
    Json batch = {{"ok", true}, {"results", Json::array()}};
    auto &sets = batch["results"].elements();
    sets.reserve(results.size());
    for (auto &r : results)
        sets.push_back(resultJson(r));
    return batch;
}

void line(const Json &j) {
    std::osyncstream(std::cout) << j.dump(-1, true) << std::endl;
}

void serve(OdbcConnection &db, const Options &options, bool ro) {
    line({{"ok", true},
          {"event", "ready"},
          {"dbms", db.dbmsName()},
          {"protocol_version", 1},
          {"read_only", ro}});
    // A single worker owns the connection. Cancel is the only out-of-band operation.
    std::mutex m;
    std::condition_variable cv;

    // Queue parse errors too, so replies stay in request order.
    struct Request {
        Json body;
        std::string parseError;
    };

    std::deque<Request> queue;
    bool eof = false;
    std::jthread worker([&](std::stop_token stop) {
        for (;;) {
            Request input;
            {
                std::unique_lock lock(m);
                cv.wait(lock, [&] { return stop.stop_requested() || eof || !queue.empty(); });
                if (queue.empty())
                    break;
                input = std::move(queue.front());
                queue.pop_front();
                cv.notify_all();
            }
            const auto &j = input.body;
            Json response;
            bool quit = false;
            try {
                if (!input.parseError.empty())
                    throw std::invalid_argument(input.parseError);
                require(j.is_object(), "Expected JSON object");
                auto op = j.value("op", "");
                if (op == "ping")
                    response = {{"ok", true}, {"message", "pong"}};
                else if (op == "quit") {
                    quit = true;
                    response = {{"ok", true}, {"message", "bye"}};
                } else if (op == "capabilities")
                    response = capabilities();
                else
                    response = envelope(request(db, j, options, ro));
            } catch (const Rejected &e) {
                response = failure("read_only", e);
            } catch (const DbError &e) {
                response = failure("query_failed", e);
            } catch (const std::exception &e) {
                response = failure("usage", e);
            }
            if (j.contains("id"))
                response["id"] = j.at("id");
            response["transaction"] = db.manual();
            line(response);
            if (quit)
                break;
        }
    });
    for (std::string input; std::getline(std::cin, input);) {
        if (isBlank(input))
            continue;
        Request item;
        auto &j = item.body;
        try {
            j = Json::parse(input);
        } catch (const std::invalid_argument &e) {
            item.parseError = e.what();
        }
        std::string op;
        if (j.contains("op") && j["op"].is_string())
            op = j["op"].get<std::string>();
        if (op == "cancel") {
            Json answer = {{"ok", true}, {"requested", db.cancel()}, {"transaction", db.manual()}};
            if (j.contains("id"))
                answer["id"] = j["id"];
            line(answer);
            continue;
        }
        std::unique_lock lock(m);
        cv.wait(lock, [&] { return queue.size() < 64; });
        queue.push_back(std::move(item));
        cv.notify_all();
        if (op == "quit")
            break;
    }
    {
        std::lock_guard lock(m);
        eof = true;
    }
    cv.notify_all();
    worker.join();
}

} // namespace cli
