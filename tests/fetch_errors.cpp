// Wrap calls made by the static core, leaving the real driver manager in place.
#include "OdbcConnection.h"
#include <sql.h>
#include <sqlext.h>
#include <iostream>

namespace {
enum class Fail { None, Fetch, Data, Describe, More, Cancel };
OdbcConnection *cancelTarget = nullptr;
Fail mode = Fail::None;
int calls = 0;
} // namespace

extern "C" {
SQLRETURN __real_SQLFetch(SQLHSTMT);

SQLRETURN __wrap_SQLFetch(SQLHSTMT h) {
    if (mode == Fail::Fetch && ++calls == 2)
        return SQL_ERROR;
    return __real_SQLFetch(h);
}

SQLRETURN __real_SQLGetData(SQLHSTMT, SQLUSMALLINT, SQLSMALLINT, SQLPOINTER, SQLLEN, SQLLEN *);

SQLRETURN __wrap_SQLGetData(SQLHSTMT h, SQLUSMALLINT c, SQLSMALLINT t, SQLPOINTER b, SQLLEN n, SQLLEN *len) {
    if (mode == Fail::Data && ++calls == 2)
        return SQL_ERROR;
    return __real_SQLGetData(h, c, t, b, n, len);
}

SQLRETURN __real_SQLDescribeColW(SQLHSTMT, SQLUSMALLINT, SQLWCHAR *, SQLSMALLINT, SQLSMALLINT *,
                                 SQLSMALLINT *, SQLULEN *, SQLSMALLINT *, SQLSMALLINT *);

SQLRETURN __wrap_SQLDescribeColW(SQLHSTMT h, SQLUSMALLINT i, SQLWCHAR *b, SQLSMALLINT n, SQLSMALLINT *l,
                                 SQLSMALLINT *t, SQLULEN *s, SQLSMALLINT *d, SQLSMALLINT *a) {
    if (mode == Fail::Describe)
        return SQL_ERROR;
    return __real_SQLDescribeColW(h, i, b, n, l, t, s, d, a);
}

SQLRETURN __real_SQLMoreResults(SQLHSTMT);

SQLRETURN __wrap_SQLMoreResults(SQLHSTMT h) {
    if (mode == Fail::More)
        return SQL_ERROR;
    const auto rc = __real_SQLMoreResults(h);
    // Simulate cancellation while the final driver call is returning.
    if (mode == Fail::Cancel && rc == SQL_NO_DATA)
        cancelTarget->cancel();
    return rc;
}
}

int main() {
    auto driver = env("CARDINAL_TEST_SQLITE_DRIVER");
    if (driver.empty())
        return 77;
    OdbcConnection db;
    db.connect("Driver={" + driver + "};Database=:memory:");
    cancelTarget = &db;
    for (auto fail : {Fail::Fetch, Fail::Data, Fail::Describe, Fail::More, Fail::Cancel}) {
        calls = 0;
        mode = fail;
        try {
            db.execute("select 1 union all select 2");
            std::cerr << "Expected failure";
            return 1;
        } catch (const DbError &e) {
            if (fail == Fail::Cancel && e.details.value("sqlstate", "") != "HY008")
                return 1;
        }
        mode = Fail::None;
        if (db.execute("select 3").at(0).rows.at(0).at(0) != "3")
            return 1;
    }
    // Fail after the first rowset (or scalar row). Never replay data already delivered to the sink.
    Options stream;
    stream.fetchSize = 2;
    std::vector<Row> delivered;
    stream.sink = [&](const QueryResult &, const Row *row) {
        if (row)
            delivered.push_back(*row);
    };
    const std::string sql = "select 1 union all select 2 union all select 3";
    calls = 0;
    mode = Fail::Fetch;
    try {
        db.execute(sql, stream);
        return 1;
    } catch (const DbError &) {
        if (calls != 2 ||
            (delivered != std::vector<Row>{{"1"}} && delivered != std::vector<Row>{{"1"}, {"2"}}))
            return 1;
    }
    mode = Fail::None;
    delivered.clear();
    db.execute(sql, stream);
    if (delivered != std::vector<Row>{{"1"}, {"2"}, {"3"}})
        return 1;
    auto page = db.open("select 1 union all select 2", Options{.limit = 1, .sink = {}});
    if (!page.more)
        return 1;
    mode = Fail::Cancel;
    try {
        db.fetch(1);
        return 1;
    } catch (const DbError &e) {
        if (e.details.value("sqlstate", "") != "HY008")
            return 1;
    }
    mode = Fail::None;
    if (db.cancel() || db.execute("select 4").at(0).rows.at(0).at(0) != "4")
        return 1;
    db.disconnect();
    if (!db.dbmsName().empty() || db.manual())
        return 1;
    try {
        db.execute("select 4");
        return 1;
    } catch (const DbError &) {
    }
    db.connect("Driver={" + driver + "};Database=:memory:");
    if (db.execute("select 5").at(0).rows.at(0).at(0) != "5")
        return 1;
}
