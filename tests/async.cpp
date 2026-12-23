// Exercise polling against SQLite even when its driver only supports synchronous execution.
#include "OdbcConnection.h"
#ifdef TEST_DESKTOP_POLLING
#include "../src/gui/App.h"
#endif
#include <sql.h>
#include <sqlext.h>
#include <iostream>

#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition))                                                                                    \
            throw std::runtime_error(#condition);                                                            \
    } while (false)

namespace {
SQLUINTEGER mode = SQL_AM_NONE;
bool reject = false, delayed = false, cancelled = false;
int executions = 0, polls = 0, fetches = 0, chunks = 0, more = 0;
SQLWCHAR *sqlBuffer = nullptr;
SQLPOINTER dataBuffer = nullptr;
SQLLEN *lengthBuffer = nullptr;
std::thread::id owner;
bool expectWorker = false;
} // namespace

extern "C" {
SQLRETURN __real_SQLGetInfoW(SQLHDBC, SQLUSMALLINT, SQLPOINTER, SQLSMALLINT, SQLSMALLINT *);

SQLRETURN __wrap_SQLGetInfoW(SQLHDBC h, SQLUSMALLINT key, SQLPOINTER p, SQLSMALLINT n, SQLSMALLINT *len) {
    if (key != SQL_ASYNC_MODE)
        return __real_SQLGetInfoW(h, key, p, n, len);
    *static_cast<SQLUINTEGER *>(p) = mode;
    return SQL_SUCCESS;
}

SQLRETURN __real_SQLSetStmtAttr(SQLHSTMT, SQLINTEGER, SQLPOINTER, SQLINTEGER);

SQLRETURN __wrap_SQLSetStmtAttr(SQLHSTMT h, SQLINTEGER key, SQLPOINTER p, SQLINTEGER n) {
    if (key != SQL_ATTR_ASYNC_ENABLE)
        return __real_SQLSetStmtAttr(h, key, p, n);
    CHECK(mode == SQL_AM_STATEMENT);
    return reject ? SQL_ERROR : SQL_SUCCESS;
}

SQLRETURN __real_SQLGetStmtAttr(SQLHSTMT, SQLINTEGER, SQLPOINTER, SQLINTEGER, SQLINTEGER *);

SQLRETURN __wrap_SQLGetStmtAttr(SQLHSTMT h, SQLINTEGER key, SQLPOINTER p, SQLINTEGER n, SQLINTEGER *len) {
    if (key != SQL_ATTR_ASYNC_ENABLE)
        return __real_SQLGetStmtAttr(h, key, p, n, len);
    *static_cast<SQLULEN *>(p) = SQL_ASYNC_ENABLE_ON;
    return SQL_SUCCESS;
}

SQLRETURN __real_SQLSetConnectAttr(SQLHDBC, SQLINTEGER, SQLPOINTER, SQLINTEGER);

SQLRETURN __wrap_SQLSetConnectAttr(SQLHDBC h, SQLINTEGER key, SQLPOINTER p, SQLINTEGER n) {
    if (key != SQL_ATTR_ASYNC_ENABLE)
        return __real_SQLSetConnectAttr(h, key, p, n);
    CHECK(mode == SQL_AM_CONNECTION);
    return reject ? SQL_ERROR : SQL_SUCCESS;
}

SQLRETURN __real_SQLGetConnectAttrW(SQLHDBC, SQLINTEGER, SQLPOINTER, SQLINTEGER, SQLINTEGER *);

SQLRETURN __wrap_SQLGetConnectAttrW(SQLHDBC h, SQLINTEGER key, SQLPOINTER p, SQLINTEGER n, SQLINTEGER *len) {
    if (key != SQL_ATTR_ASYNC_ENABLE)
        return __real_SQLGetConnectAttrW(h, key, p, n, len);
    *static_cast<SQLULEN *>(p) = SQL_ASYNC_ENABLE_ON;
    return SQL_SUCCESS;
}

SQLRETURN __real_SQLExecDirectW(SQLHSTMT, SQLWCHAR *, SQLINTEGER);

SQLRETURN __wrap_SQLExecDirectW(SQLHSTMT h, SQLWCHAR *sql, SQLINTEGER n) {
    CHECK((std::this_thread::get_id() != owner) == expectWorker);
    if (delayed) {
        if (!sqlBuffer)
            sqlBuffer = sql;
        CHECK(sqlBuffer == sql);
        if (++polls <= 2)
            return SQL_STILL_EXECUTING;
        sqlBuffer = nullptr;
        if (cancelled)
            return SQL_ERROR;
    }
    ++executions;
    return __real_SQLExecDirectW(h, sql, n);
}

SQLRETURN __wrap_SQLCancel(SQLHSTMT) {
    cancelled = true;
    return SQL_SUCCESS;
}

SQLRETURN __real_SQLFetch(SQLHSTMT);

SQLRETURN __wrap_SQLFetch(SQLHSTMT h) {
    if (delayed && ++fetches % 2)
        return SQL_STILL_EXECUTING;
    return __real_SQLFetch(h);
}

SQLRETURN __real_SQLGetData(SQLHSTMT, SQLUSMALLINT, SQLSMALLINT, SQLPOINTER, SQLLEN, SQLLEN *);

SQLRETURN __wrap_SQLGetData(SQLHSTMT h, SQLUSMALLINT c, SQLSMALLINT type, SQLPOINTER p, SQLLEN n,
                            SQLLEN *len) {
    if (delayed) {
        if (++chunks % 2) {
            dataBuffer = p;
            lengthBuffer = len;
            return SQL_STILL_EXECUTING;
        }
        CHECK(dataBuffer == p && lengthBuffer == len);
    }
    return __real_SQLGetData(h, c, type, p, n, len);
}

SQLRETURN __real_SQLMoreResults(SQLHSTMT);

SQLRETURN __wrap_SQLMoreResults(SQLHSTMT h) {
    if (delayed && ++more % 2)
        return SQL_STILL_EXECUTING;
    return __real_SQLMoreResults(h);
}
}

int main() try {
    auto driver = env("CARDINAL_TEST_SQLITE_DRIVER");
    if (driver.empty())
        return 77;
    owner = std::this_thread::get_id();
    OdbcConnection db;
    const std::string cs = "Driver={" + driver + "};Database=:memory:";
    const std::string sql = "select 42 union all select 43";
    Options options;
    options.limit = 1;
    for (auto support : {SQL_AM_STATEMENT, SQL_AM_CONNECTION}) {
        mode = support;
        db.connect(cs);
        reject = true;
        db.enableAsync();
        std::vector<QueryResult> sets;
        auto fallback = db.queryTask(sql, options, sets);
        executions = 0;
        if (support == SQL_AM_STATEMENT) {
            CHECK(!fallback.poll());
            CHECK(executions == 0);
        }
        CHECK(!db.canPoll());
        fallback.run();
        CHECK(executions == 1 && sets.front().truncated);

        db.connect(cs);
        reject = false;
        db.enableAsync();
        CHECK(db.canPoll());
        delayed = true;
        polls = executions = fetches = chunks = more = 0;
        sets.clear();
        auto task = db.queryTask(sql, options, sets, true);
        int yields = 0;
        while (!task.poll()) {
            CHECK(++yields < 30);
        }
        CHECK(yields >= 6 && executions == 1);
        CHECK(sets.front().more && sets.front().rows.at(0).at(0) == "42");
        QueryResult page;
        auto next = db.fetchTask(page, 1);
        CHECK(!next.poll());
        next.run();
        CHECK(!page.more && page.rows.at(0).at(0) == "43" && more == 2);

        polls = 0;
        auto pending = db.queryTask(sql, options, sets);
        CHECK(!pending.poll());
        CHECK(db.cancel());
        CHECK(!pending.poll());
        try {
            pending.run();
            return 1;
        } catch (const DbError &) {
            CHECK(cancelled && polls == 3 && executions == 1);
        }
        delayed = cancelled = false;
        CHECK(db.execute("select 7").front().rows.at(0).at(0) == "7");
        db.disconnect();
        CHECK(!db.canPoll());
    }
#ifdef TEST_DESKTOP_POLLING
    const auto home =
        fs::current_path() /
        ("async-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    setenv("CARDINAL_HOME", home.c_str(), 1);
    setenv("CARDINAL_PRIVATE_SQL", "1", 1);
    {
        App app;
        mode = SQL_AM_STATEMENT;
        app.db.connect(cs);
        app.db.enableAsync();
        app.connected = true;
        delayed = true;
        executions = polls = 0;
        app.startStatements(app.cur().id, {sql}, false);
        for (int i = 0; app.running && i < 50; ++i) {
            CHECK(!app.worker.joinable());
            app.poll();
        }
        CHECK(!app.running && !app.statusErr && executions == 1 && polls == 3);
        CHECK(app.cur().results.at(0).res.rows.at(1).at(0) == "43");

        // Refusing async on the next handle transfers the unsent operation to a worker.
        delayed = false;
        reject = expectWorker = true;
        executions = 0;
        app.startStatements(app.cur().id, {"select 99"}, false);
        for (int i = 0; app.running && i < 2000; ++i) {
            app.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(!app.running && !app.statusErr && executions == 1 && !app.db.canPoll());
        CHECK(app.cur().results.at(0).res.rows.at(0).at(0) == "99");
    }
    fs::remove_all(home);
#endif
} catch (const std::exception &e) {

    std::cerr << e.what() << '\n';
    return 1;
}
