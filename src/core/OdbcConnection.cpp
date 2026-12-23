#include "OdbcConnection.h"
#include "Unicode.h"
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include <sql.h>
#include <sqlext.h>
#include <algorithm>
#include <charconv>
using namespace std::chrono;

namespace {
using Wide = std::vector<SQLWCHAR>;
static_assert(sizeof(SQLWCHAR) == 2, "Use a UTF-16 ODBC driver manager");

Wide wide(const std::string &s) {
    Wide out;
    out.reserve(s.size() + 1);
    for (size_t i = 0; i < s.size();) {
        auto c = unicode::next(s, i);
        if (c > 0xffff) {
            c -= 0x10000;
            out.push_back(SQLWCHAR(0xd800 + (c >> 10)));
            c = 0xdc00 + (c & 1023);
        }
        out.push_back(SQLWCHAR(c));
    }
    out.push_back(0);
    return out;
}

std::string narrow(const SQLWCHAR *data, size_t n) {
    std::string s;
    s.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        char32_t c = data[i];
        if (c >= 0xd800 && c <= 0xdbff && i + 1 < n)
            c = unicode::pair(c, data[++i]);
        unicode::append(s, c);
    }
    return s;
}

Json diagnostics(SQLSMALLINT type, SQLHANDLE h) {
    Json list = Json::array();
    for (SQLSMALLINT i = 1; i < 128; ++i) {
        SQLWCHAR state[6]{}, text[4096]{};
        SQLINTEGER native = 0;
        SQLSMALLINT len = 0;
        if (!SQL_SUCCEEDED(SQLGetDiagRecW(type, h, i, state, &native, text, 4096, &len)))
            break;
        list.push_back({{"sqlstate", narrow(state, 5)},
                        {"native_code", native},
                        {"message", narrow(text, std::clamp<int>(len, 0, 4095))}});
    }
    return list;
}

void check(SQLRETURN rc, SQLSMALLINT kind, SQLHANDLE h, Json *warnings = nullptr, bool chunks = false) {
    if (rc == SQL_SUCCESS)
        return;
    auto d = diagnostics(kind, h);
    if (rc == SQL_SUCCESS_WITH_INFO) {
        if (warnings)
            for (auto &x : d)
                if (!chunks || x.at("sqlstate") != "01004")
                    warnings->push_back(x);
        return;
    }
    if (d.empty())
        throw DbError("ODBC operation failed (return " + std::to_string(rc) + ")");
    Json info = d.elements().front();
    info["diagnostics"] = d;
    throw DbError(info["message"].get<std::string>(), info);
}

void *makeEnv() {
    SQLHENV h = nullptr;
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &h)))
        throw DbError("Cannot allocate ODBC environment");
    try {
        check(SQLSetEnvAttr(h, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0), SQL_HANDLE_ENV, h);
    } catch (...) {
        SQLFreeHandle(SQL_HANDLE_ENV, h);
        throw;
    }
    return h;
}

std::string info(SQLHDBC dbc, SQLUSMALLINT id) {
    SQLWCHAR buf[512]{};
    SQLSMALLINT len = 0;
    if (!SQL_SUCCEEDED(SQLGetInfoW(dbc, id, buf, sizeof buf, &len)))
        return {};
    return narrow(buf, std::clamp<int>(len / 2, 0, 511));
}

std::string category(int type) {
    switch (type) {
    case SQL_TINYINT:
    case SQL_SMALLINT:
    case SQL_INTEGER:
    case SQL_BIGINT:
        return "integer";
    case SQL_FLOAT:
    case SQL_REAL:
    case SQL_DOUBLE:
        return "float";
    case SQL_NUMERIC:
    case SQL_DECIMAL:
        return "decimal";
    case SQL_TYPE_DATE:
    case SQL_DATE:
        return "date";
    case SQL_TYPE_TIME:
    case SQL_TIME:
        return "time";
    case SQL_TYPE_TIMESTAMP:
    case SQL_TIMESTAMP:
        return "timestamp";
    case SQL_BIT:
        return "bool";
    case SQL_BINARY:
    case SQL_VARBINARY:
    case SQL_LONGVARBINARY:
        return "binary";
    default:
        return "text";
    }
}

SQLULEN decimalPrecision(const std::string &s, SQLSMALLINT &scale) {
    size_t digits = 0;
    bool point = false;
    for (size_t k = 0; k < s.size(); ++k) {
        char ch = s[k];
        if (k == 0 && (ch == '-' || ch == '+'))
            continue;
        if (ch == '.' && !point) {
            point = true;
            continue;
        }
        if (ch < '0' || ch > '9' || ++digits > 38)
            throw std::invalid_argument("Invalid decimal");
        if (point)
            ++scale;
    }
    if (!digits)
        throw std::invalid_argument("Invalid decimal");
    return digits;
}

struct Bound {
    SQLLEN length = 0;
    int64_t integer = 0;
    double real = 0;
    unsigned char bit = 0;
    Wide text;

    void bind(SQLHSTMT h, int i, const Json &param, Json &warnings) {
        SQLSMALLINT c = SQL_C_CHAR, type = SQL_VARCHAR, scale = 0;
        SQLULEN size = 1;
        SQLPOINTER ptr = &bit;
        const bool typed = param.is_object();
        const std::string hint = typed ? param.at("type").get<std::string>() : "";
        const auto &v = typed ? param.at("value") : param;
        if (typed && hint == "bigint" && !v.is_string())
            throw std::invalid_argument("bigint needs a string");
        if (typed && (!v.is_string() || (hint != "bigint" && hint != "decimal" && hint != "text")))
            throw std::invalid_argument("Expected bigint, decimal or text with string value");
        if (v.is_null())
            length = SQL_NULL_DATA;
        else if (v.is_boolean()) {
            bit = v.get<bool>();
            c = SQL_C_BIT;
            type = SQL_BIT;
        } else if (hint == "bigint" || v.is_number_integer()) {
            if (hint == "bigint") {
                const auto &s = v.get<std::string>();
                auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), integer);
                if (ec != std::errc{} || p != s.data() + s.size())
                    throw std::invalid_argument("Invalid bigint");
            } else {
                if (v.is_number_unsigned() && v.get<uint64_t>() > INT64_MAX)
                    throw std::invalid_argument("Integer exceeds BIGINT");
                integer = v.get<int64_t>();
            }
            ptr = &integer;
            c = SQL_C_SBIGINT;
            type = SQL_BIGINT;
            size = 19;
        } else if (v.is_number_float()) {
            real = v.get<double>();
            ptr = &real;
            c = SQL_C_DOUBLE;
            type = SQL_DOUBLE;
            size = 15;
        } else if (v.is_string()) {
            const auto &s = v.get<std::string>();
            text = wide(s);
            length = (text.size() - 1) * 2;
            ptr = text.data();
            c = SQL_C_WCHAR;
            type = SQL_WVARCHAR;
            size = std::max<size_t>(1, text.size() - 1);
            if (hint == "decimal") {
                size = decimalPrecision(s, scale);
                type = SQL_DECIMAL;
            }
        } else
            throw std::invalid_argument("Unsupported parameter");
        check(SQLBindParameter(h, i, SQL_PARAM_INPUT, c, type, size, scale, ptr, length > 0 ? length + 2 : 0,
                               &length),
              SQL_HANDLE_STMT, h, &warnings);
    }
};

// A single buffer is reused across columns and remains in the read coroutine while polling.
struct CellReader {
    Wide text;
    std::string result;

    bool append(SQLWCHAR *buf, SQLLEN n, bool binary, SQLRETURN rc) {
        constexpr SQLLEN bufferBytes = 4096 * sizeof(SQLWCHAR);
        const SQLLEN cap = bufferBytes - (binary ? 0 : 2);
        bool more = rc == SQL_SUCCESS_WITH_INFO && (n == SQL_NO_TOTAL || n > cap);
        if (!more && (n < 0 || n > cap))
            throw DbError("Invalid ODBC field length");
        if (binary) {
            auto p = reinterpret_cast<unsigned char *>(buf);
            constexpr char hex[] = "0123456789abcdef";
            for (SQLLEN k = 0; k < (more ? cap : n); ++k) {
                result += hex[p[k] >> 4];
                result += hex[p[k] & 15];
            }
        } else {
            if (!more && n % 2)
                throw DbError("Odd UTF-16 field length");
            size_t len = more ? std::find(buf, buf + 4095, 0) - buf : n / 2;
            if (more && !len)
                throw DbError("No progress reading long value");
            // Only chunked fields need storage across calls (including split surrogate pairs).
            if (!more && text.empty()) {
                result = narrow(buf, len);
                return false;
            }
            text.insert(text.end(), buf, buf + len);
        }
        return more;
    }

    std::string finish() { return text.empty() ? std::move(result) : narrow(text.data(), text.size()); }
};

// Keep bound buffers alive until the statement is unbound or freed, including on exceptions.
struct Rowset {
    struct Column {
        size_t stride;
        Wide data;
        std::vector<SQLLEN> lengths;

        Cell value(size_t row) const {
            const auto bytes = lengths[row];
            if (bytes == SQL_NULL_DATA)
                return {};
            if (bytes < 0 || bytes % 2 || size_t(bytes) / 2 >= stride)
                throw DbError("Invalid or truncated rowset value. Retry with --fetch-size 1.");
            return narrow(data.data() + row * stride, size_t(bytes) / 2);
        }
    };

    std::vector<Column> columns;
    std::vector<SQLUSMALLINT> status;
    SQLULEN fetched = 0, index = 0;
    bool arraySet = false, countSet = false, statusSet = false;

    bool bind(SQLHSTMT h, const std::vector<size_t> &strides, size_t count) {
        // Bound results cannot be mixed portably with SQLGetData on a block cursor.
        size_t rowBytes = sizeof(SQLUSMALLINT);
        for (auto stride : strides)
            rowBytes += stride * sizeof(SQLWCHAR) + sizeof(SQLLEN);
        count = std::min(count, (8 * 1024 * 1024) / rowBytes);
        if (count < 2)
            return false;
        status.resize(count);
        arraySet = SQL_SUCCEEDED(SQLSetStmtAttr(h, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)count, 0));
        SQLULEN actual = 0;
        if (!arraySet || !SQL_SUCCEEDED(SQLGetStmtAttr(h, SQL_ATTR_ROW_ARRAY_SIZE, &actual, 0, nullptr)) ||
            actual != count)
            return false;
        countSet = SQL_SUCCEEDED(SQLSetStmtAttr(h, SQL_ATTR_ROWS_FETCHED_PTR, &fetched, 0));
        statusSet = SQL_SUCCEEDED(SQLSetStmtAttr(h, SQL_ATTR_ROW_STATUS_PTR, status.data(), 0));
        if (!countSet || !statusSet)
            return false;
        columns.reserve(strides.size());
        for (auto stride : strides) {
            columns.push_back({stride, Wide(stride * count), std::vector<SQLLEN>(count)});
            auto &col = columns.back();
            if (SQLBindCol(h, SQLUSMALLINT(columns.size()), SQL_C_WCHAR, col.data.data(),
                           SQLLEN(stride * sizeof(SQLWCHAR)), col.lengths.data()) != SQL_SUCCESS)
                return false;
        }
        return true;
    }

    void reset(SQLHSTMT h) {
        if (!columns.empty())
            check(SQLFreeStmt(h, SQL_UNBIND), SQL_HANDLE_STMT, h);
        if (statusSet)
            check(SQLSetStmtAttr(h, SQL_ATTR_ROW_STATUS_PTR, nullptr, 0), SQL_HANDLE_STMT, h);
        if (countSet)
            check(SQLSetStmtAttr(h, SQL_ATTR_ROWS_FETCHED_PTR, nullptr, 0), SQL_HANDLE_STMT, h);
        if (arraySet)
            check(SQLSetStmtAttr(h, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)1, 0), SQL_HANDLE_STMT, h);
    }

    bool next(SQLHSTMT h, Json &warnings) {
        if (index == fetched) {
            index = fetched = 0;
            auto rc = SQLFetch(h);
            if (rc == SQL_NO_DATA)
                return false;
            const auto before = warnings.size();
            check(rc, SQL_HANDLE_STMT, h, &warnings);
            for (size_t i = before; i < warnings.size(); ++i)
                if (warnings[i].at("sqlstate") == "01004")
                    throw DbError("Truncated rowset value. Retry with --fetch-size 1.");
            if (!fetched || fetched > status.size())
                throw DbError("Invalid ODBC rowset size");
        }
        auto state = status[index++];
        if (state != SQL_ROW_SUCCESS && state != SQL_ROW_SUCCESS_WITH_INFO)
            throw DbError("ODBC rowset fetch failed");
        return true;
    }
};
} // namespace

int QueryResult::indexOf(const std::string &key) const {
    const auto needle = lowerCase(key);
    for (size_t i = 0; i < columns.size(); ++i)
        if (lowerCase(columns[i]) == needle)
            return int(i);
    return -1;
}

struct OdbcConnection::Statement {
    SQLHSTMT h = nullptr;
    RowSink sink;
    int fetchSize = 1;
    bool scrollable = false;
    std::optional<Rowset> block;
    std::vector<Bound> bound;
    Json warnings = Json::array();
    std::optional<Row> pending;

    ~Statement() {
        if (h)
            SQLFreeHandle(SQL_HANDLE_STMT, h);
    }

    void verify(SQLRETURN rc) { check(rc, SQL_HANDLE_STMT, h, &warnings); }
};

OdbcConnection::OdbcConnection() = default;

OdbcConnection::~OdbcConnection() {
    disconnect();
}

void OdbcConnection::connect(const std::string &cs, bool readOnly) {
    disconnect();
    try {
        environment = makeEnv();
        check(SQLAllocHandle(SQL_HANDLE_DBC, environment, &dbc), SQL_HANDLE_ENV, environment);
        SQLSetConnectAttr(dbc, SQL_ATTR_LOGIN_TIMEOUT, (SQLPOINTER)10, 0);
        if (readOnly)
            check(SQLSetConnectAttr(dbc, SQL_ATTR_ACCESS_MODE, (SQLPOINTER)SQL_MODE_READ_ONLY, 0),
                  SQL_HANDLE_DBC, dbc);
        auto w = wide(cs);
        check(SQLDriverConnectW(dbc, nullptr, w.data(), SQL_NTS, nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT),
              SQL_HANDLE_DBC, dbc);
        name = info(dbc, SQL_DBMS_NAME);
        delimiter = trim(info(dbc, SQL_IDENTIFIER_QUOTE_CHAR));
        escape = info(dbc, SQL_SEARCH_PATTERN_ESCAPE);
    } catch (...) {
        disconnect();
        throw;
    }
}

static SQLUINTEGER asyncMode(SQLHDBC dbc) {
    SQLUINTEGER mode = SQL_AM_NONE;
    auto rc = SQLGetInfoW(dbc, SQL_ASYNC_MODE, &mode, sizeof mode, nullptr);
    return SQL_SUCCEEDED(rc) ? mode : SQL_AM_NONE;
}

void OdbcConnection::enableAsync() {
    requireConnection();
    if (stmt || polling)
        return;
    auto mode = asyncMode(dbc);
    perStatement = mode == SQL_AM_STATEMENT;
    polling = perStatement;
    if (mode == SQL_AM_CONNECTION) {
        SQLULEN enabled = SQL_ASYNC_ENABLE_OFF;
        if (!SQL_SUCCEEDED(SQLSetConnectAttr(dbc, SQL_ATTR_ASYNC_ENABLE, (SQLPOINTER)SQL_ASYNC_ENABLE_ON, 0)))
            return;
        polling = SQL_SUCCEEDED(
                      SQLGetConnectAttrW(dbc, SQL_ATTR_ASYNC_ENABLE, &enabled, sizeof enabled, nullptr)) &&
                  enabled == SQL_ASYNC_ENABLE_ON;
        if (!polling)
            check(SQLSetConnectAttr(dbc, SQL_ATTR_ASYNC_ENABLE, (SQLPOINTER)SQL_ASYNC_ENABLE_OFF, 0),
                  SQL_HANDLE_DBC, dbc);
    }
}

void OdbcConnection::disconnect() {
    polling = perStatement = false;
    close();
    if (dbc) {
        if (transaction)
            SQLEndTran(SQL_HANDLE_DBC, dbc, SQL_ROLLBACK);
        SQLDisconnect(dbc);
        SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        dbc = nullptr;
    }
    if (environment) {
        SQLFreeHandle(SQL_HANDLE_ENV, environment);
        environment = nullptr;
    }
    transaction = false;
    name.clear();
    delimiter.clear();
    escape.clear();
}

void OdbcConnection::requireConnection() const {
    if (!dbc)
        throw DbError("Not connected");
}

std::string OdbcConnection::dbmsName() const {
    return name;
}

std::string OdbcConnection::quote(std::string s) const {
    if (s.empty() || s.contains('\0'))
        throw std::invalid_argument("Invalid identifier");
    if (delimiter.empty()) {
        if (s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") !=
            std::string::npos)
            throw DbError("The driver does not provide identifier quoting");
        return s;
    }
    auto end = delimiter == "[" ? "]" : delimiter;
    for (size_t i = 0; (i = s.find(end, i)) != std::string::npos; i += end.size() * 2)
        s.insert(i, end);
    return delimiter + s + end;
}

std::string OdbcConnection::quoteQualified(const std::string &schema, const std::string &table) const {
    return (schema.empty() ? "" : quote(schema) + ".") + quote(table);
}

void OdbcConnection::control(std::string op) {
    requireConnection();
    if (stmt)
        throw DbError("Close the current cursor first");
    if (op == "begin") {
        if (transaction)
            throw DbError("Transaction already open");
    } else {
        if (op != "commit" && op != "rollback")
            throw std::invalid_argument("Unknown transaction operation");
        if (!transaction)
            throw DbError("No active transaction");
        check(SQLEndTran(SQL_HANDLE_DBC, dbc, op == "commit" ? SQL_COMMIT : SQL_ROLLBACK), SQL_HANDLE_DBC,
              dbc);
    }
    check(SQLSetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT,
                            (SQLPOINTER)(uintptr_t)(op == "begin" ? SQL_AUTOCOMMIT_OFF : SQL_AUTOCOMMIT_ON),
                            0),
          SQL_HANDLE_DBC, dbc);
    transaction = op == "begin";
}

OdbcConnection::Statement &OdbcConnection::allocate() {
    requireConnection();
    if (stmt)
        throw DbError("Fetch or close the open cursor first");
    auto next = std::make_unique<Statement>();
    check(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &next->h), SQL_HANDLE_DBC, dbc);
    if (polling && perStatement) {
        SQLULEN enabled = SQL_ASYNC_ENABLE_OFF;
        polling = SQL_SUCCEEDED(
                      SQLSetStmtAttr(next->h, SQL_ATTR_ASYNC_ENABLE, (SQLPOINTER)SQL_ASYNC_ENABLE_ON, 0)) &&
                  SQL_SUCCEEDED(SQLGetStmtAttr(next->h, SQL_ATTR_ASYNC_ENABLE, &enabled, 0, nullptr)) &&
                  enabled == SQL_ASYNC_ENABLE_ON;
    }
    std::lock_guard lock(guard);
    cancelled = false;
    active = next->h;
    stmt = std::move(next);
    return *stmt;
}

bool OdbcConnection::cancel() {
    std::lock_guard lock(guard);
    if (active) {
        cancelled = true;
        SQLCancel(active);
        return true;
    }
    return false;
}

void OdbcConnection::close() {
    std::lock_guard lock(guard);
    active = nullptr;
    stmt.reset();
}

void OdbcConnection::checkCancelled() const {
    if (cancelled)
        throw DbError("Cancelled", {{"sqlstate", "HY008"}});
}

void OdbcConnection::finishStatement() {
    // Close under the cancellation lock before checking for a late request.
    close();
    checkCancelled();
}

void OdbcConnection::insertRows(const std::string &sql, const std::function<bool(Row &)> &next, int timeout,
                                int batchSize) {
    if (polling)
        throw DbError("Bulk import requires a synchronous connection");
    if (!manual() || stmt)
        throw DbError("Import requires an open transaction and no cursor");
    if (batchSize < 1 || batchSize > 1000 || sql.contains('\0') || isBlank(sql))
        throw std::invalid_argument("Invalid insert statement or batch size");
    Row row;
    if (!next(row))
        return;
    if (row.empty() || row.size() > 32767)
        throw std::invalid_argument("Invalid import column count");

    // Require per-set status reporting so a partial failure cannot be mistaken for success.
    SQLUINTEGER counts = 0;
    if (batchSize > 1 &&
        (!SQL_SUCCEEDED(SQLGetInfoW(dbc, SQL_PARAM_ARRAY_ROW_COUNTS, &counts, sizeof counts, nullptr)) ||
         counts != SQL_PARC_BATCH))
        batchSize = 1;

    struct Column {
        size_t stride;
        Wide data;
        std::vector<SQLLEN> lengths;

        SQLRETURN bind(SQLHSTMT h, size_t index, const Row *rows, size_t n) {
            if (n > 1)
                data.resize(n * stride);
            lengths.resize(n);
            size_t width = 1;
            for (size_t i = 0; i < n; ++i) {
                const auto &value = rows[i][index];
                auto text = value ? wide(*value) : Wide{0};
                width = std::max(width, text.size() - 1);
                lengths[i] = value ? SQLLEN((text.size() - 1) * sizeof(SQLWCHAR)) : SQL_NULL_DATA;
                if (n == 1) {
                    stride = text.size();
                    data = std::move(text);
                } else
                    std::copy(text.begin(), text.end(), data.data() + i * stride);
            }
            return SQLBindParameter(h, SQLUSMALLINT(index + 1), SQL_PARAM_INPUT, SQL_C_WCHAR, SQL_WVARCHAR,
                                    width, 0, data.data(), stride * sizeof(SQLWCHAR), lengths.data());
        }
    };

    std::vector<Column> columns(row.size());
    std::vector<Row> rows(batchSize);
    std::vector<SQLUSMALLINT> status(batchSize);
    SQLULEN processed = 0;
    auto query = wide(sql);
    auto prepare = [&] {
        auto &s = allocate();
        if (timeout)
            s.verify(SQLSetStmtAttr(s.h, SQL_ATTR_QUERY_TIMEOUT, (SQLPOINTER)(uintptr_t)timeout, 0));
        s.verify(SQLPrepareW(s.h, query.data(), SQL_NTS));
        SQLSMALLINT n = 0;
        if (SQL_SUCCEEDED(SQLNumParams(s.h, &n)) && size_t(n) != columns.size())
            throw std::invalid_argument("Parameter count mismatch");
    };
    auto setArraySize = [&](size_t n) {
        SQLULEN actual = 0;
        auto h = stmt->h;
        return SQL_SUCCEEDED(SQLSetStmtAttr(h, SQL_ATTR_PARAM_STATUS_PTR, status.data(), 0)) &&
               SQL_SUCCEEDED(SQLSetStmtAttr(h, SQL_ATTR_PARAMS_PROCESSED_PTR, &processed, 0)) &&
               SQL_SUCCEEDED(SQLSetStmtAttr(h, SQL_ATTR_PARAMSET_SIZE, (SQLPOINTER)n, 0)) &&
               SQL_SUCCEEDED(SQLGetStmtAttr(h, SQL_ATTR_PARAMSET_SIZE, &actual, 0, nullptr)) && actual == n;
    };
    try {
        prepare();
        bool eof = false;
        do {
            checkCancelled();
            for (auto &col : columns)
                col.stride = 1;
            size_t count = 0;
            bool oversized = false;
            do {
                if (row.size() != columns.size())
                    throw std::invalid_argument("Import column count mismatch");
                size_t bytes = 0;
                for (size_t c = 0; c < columns.size(); ++c) {
                    auto &stride = columns[c].stride;
                    if (row[c])
                        stride = std::max(stride, row[c]->size() + 1);
                    bytes += stride * sizeof(SQLWCHAR) + sizeof(SQLLEN) + sizeof(Cell);
                }
                rows[count++] = std::move(row);
                // Avoid padding a whole batch to the width of one unusually large field.
                oversized = bytes > (16 * 1024 * 1024) / count;
                if (oversized || count == size_t(batchSize))
                    break;
                eof = !next(row);
            } while (!eof);

            size_t n = oversized ? 1 : count;
            if (batchSize > 1 && !setArraySize(n)) {
                // Discard partially applied attributes. Never replay a batch after SQLExecute.
                finishStatement();
                batchSize = 1;
                n = 1;
                prepare();
            }
            auto &s = *stmt;
            for (size_t first = 0; first < count; first += n) {
                for (size_t c = 0; c < columns.size(); ++c)
                    s.verify(columns[c].bind(s.h, c, rows.data() + first, n));
                checkCancelled();
                processed = 0;
                std::fill_n(status.begin(), n, SQL_PARAM_UNUSED);
                auto rc = SQLExecute(s.h);
                if (rc != SQL_NO_DATA)
                    s.verify(rc);
                while ((rc = SQLMoreResults(s.h)) != SQL_NO_DATA)
                    s.verify(rc);
                auto succeeded = [](SQLUSMALLINT code) {
                    return code == SQL_PARAM_SUCCESS || code == SQL_PARAM_SUCCESS_WITH_INFO;
                };
                if (n > 1 && (processed != n || !std::all_of(status.begin(), status.begin() + n, succeeded)))
                    throw DbError("Driver did not confirm every row in the import batch");
                s.verify(SQLFreeStmt(s.h, SQL_RESET_PARAMS));
                s.warnings = Json::array();
            }
        } while (!eof && next(row));
        finishStatement();
    } catch (...) {
        close();
        throw;
    }
}

DbTask OdbcConnection::start(const std::string &sql, const Options &options) {
    if (sql.contains('\0') || isBlank(sql))
        throw std::invalid_argument("Invalid or empty SQL");
    if (!options.params.is_array() || options.params.size() > 32767)
        throw std::invalid_argument("Expected params array");
    const bool requested = polling;
    auto &s = allocate();
    if (requested && !polling)
        co_await std::suspend_always{}; // Migrate to the worker before submitting SQL.
    s.sink = options.sink;
    s.fetchSize = options.fetchSize;
    if (options.scrollable)
        s.verify(SQLSetStmtAttr(s.h, SQL_ATTR_CURSOR_TYPE, (SQLPOINTER)SQL_CURSOR_STATIC, 0));
    auto w = wide(sql);
    if (options.timeout)
        s.verify(SQLSetStmtAttr(s.h, SQL_ATTR_QUERY_TIMEOUT, (SQLPOINTER)(uintptr_t)options.timeout, 0));
    SQLRETURN rc;
    checkCancelled();
    if (options.params.empty()) {
        while ((rc = SQLExecDirectW(s.h, w.data(), SQL_NTS)) == SQL_STILL_EXECUTING)
            co_await std::suspend_always{};
    } else {
        while ((rc = SQLPrepareW(s.h, w.data(), SQL_NTS)) == SQL_STILL_EXECUTING)
            co_await std::suspend_always{};
        s.verify(rc);
        checkCancelled();
        SQLSMALLINT n = 0;
        while ((rc = SQLNumParams(s.h, &n)) == SQL_STILL_EXECUTING)
            co_await std::suspend_always{};
        if (SQL_SUCCEEDED(rc) && size_t(n) != options.params.size())
            throw std::invalid_argument("Parameter count mismatch");
        s.bound.resize(options.params.size());
        for (size_t i = 0; i < s.bound.size(); ++i)
            s.bound[i].bind(s.h, i + 1, options.params[i], s.warnings);
        checkCancelled();
        while ((rc = SQLExecute(s.h)) == SQL_STILL_EXECUTING)
            co_await std::suspend_always{};
    }
    if (rc != SQL_NO_DATA)
        s.verify(rc);
    if (options.scrollable) {
        SQLULEN type = SQL_CURSOR_FORWARD_ONLY;
        s.verify(SQLGetStmtAttr(s.h, SQL_ATTR_CURSOR_TYPE, &type, 0, nullptr));
        if (type != SQL_CURSOR_STATIC && type != SQL_CURSOR_KEYSET_DRIVEN)
            throw DbError("The driver did not provide an absolute-position cursor");
        s.scrollable = true;
    }
}

DbTask OdbcConnection::read(QueryResult &r, int limit, bool page, const std::vector<std::string> &fields,
                            int absoluteRow) {
    auto &s = *stmt;
    checkCancelled();
    SQLSMALLINT n = 0;
    SQLRETURN rc;
    while ((rc = SQLNumResultCols(s.h, &n)) == SQL_STILL_EXECUTING)
        co_await std::suspend_always{};
    s.verify(rc);
    if (!n) {
        SQLLEN affected = -1;
        while ((rc = SQLRowCount(s.h, &affected)) == SQL_STILL_EXECUTING)
            co_await std::suspend_always{};
        s.verify(rc);
        if (affected >= 0)
            r.affected = affected;
        r.message = affected >= 0 ? std::to_string(affected) + " row(s) affected" : "OK";
    } else {
        std::vector<int> ordinals;
        std::vector<size_t> strides;
        bool batch = !polling && s.fetchSize > 1 && s.sink && !page && fields.size() == 0;
        for (int i = 1; i <= n; ++i) {
            Wide label(256);
            SQLSMALLINT len = 0, type = 0, scale = 0, nullable = 0;
            SQLULEN size = 0;
            auto describe = [&] {
                return SQLDescribeColW(s.h, i, label.data(), SQLSMALLINT(label.size()), &len, &type, &size,
                                       &scale, &nullable);
            };
            while ((rc = describe()) == SQL_STILL_EXECUTING)
                co_await std::suspend_always{};
            if (rc == SQL_SUCCESS_WITH_INFO && len >= 256 && len < 32767) {
                label.resize(len + 1);
                while ((rc = describe()) == SQL_STILL_EXECUTING)
                    co_await std::suspend_always{};
            }
            s.verify(rc);
            if (len < 0 || size_t(len) >= label.size())
                throw DbError("Invalid column name length");
            auto column = narrow(label.data(), len);
            if (fields.size() && std::ranges::none_of(fields, [&](const std::string &field) {
                    return lowerCase(column) == lowerCase(field);
                }))
                continue;
            ordinals.push_back(i);
            r.columns.push_back(std::move(column));
            r.types.push_back(category(type));
            if (batch) {
                const bool boundedText =
                    type == SQL_CHAR || type == SQL_VARCHAR || type == SQL_WCHAR || type == SQL_WVARCHAR;
                if (r.types.back() == "binary" || (r.types.back() == "text" && !boundedText) || !size ||
                    size > 2048)
                    batch = false;
                else
                    strides.push_back(std::max<size_t>(128, 2 * size + 1));
            }
            Json col = {{"name", r.columns.back()},
                        {"type", r.types.back()},
                        {"odbc_type", type},
                        {"precision", size},
                        {"scale", scale},
                        {"nullable",
                         nullable == SQL_NULLABLE_UNKNOWN ? Json(nullptr) : Json(nullable == SQL_NULLABLE)}};
            SQLWCHAR native[256]{};
            SQLSMALLINT bytes = 0;
            while ((rc = SQLColAttributeW(s.h, i, SQL_DESC_TYPE_NAME, native, sizeof native, &bytes,
                                          nullptr)) == SQL_STILL_EXECUTING)
                co_await std::suspend_always{};
            if (SQL_SUCCEEDED(rc) && bytes > 0 && bytes < 512)
                col["db_type"] = narrow(native, bytes / 2);
            if (r.types.back() == "binary")
                col["encoding"] = "hex";
            r.metadata.push_back(col);
        }
        // Only fall back before fetching. Never re-execute a partially exported query.
        if (batch && !s.block.emplace().bind(s.h, strides, s.fetchSize)) {
            s.block->reset(s.h);
            s.block.reset();
        }
        if (s.sink)
            s.sink(r, nullptr);
        // Cached rows can complete synchronously. Share the frame with rendering even then.
        auto slice = steady_clock::now();
        size_t chunks = 0;
        for (;;) {
            checkCancelled();
            Row row;
            if (s.pending) {
                row = std::move(*s.pending);
                s.pending.reset();
            } else {
                if (s.block) {
                    if (!s.block->next(s.h, s.warnings))
                        break;
                } else {
                    while ((rc = absoluteRow ? SQLFetchScroll(s.h, SQL_FETCH_ABSOLUTE, absoluteRow)
                                             : SQLFetch(s.h)) == SQL_STILL_EXECUTING)
                        co_await std::suspend_always{};
                    absoluteRow = 0;
                    if (rc == SQL_NO_DATA)
                        break;
                    s.verify(rc);
                }
                if (!page && limit && r.count >= limit) {
                    r.truncated = true;
                    break;
                }
                row.reserve(ordinals.size());
                for (size_t c = 0; c < ordinals.size(); ++c) {
                    if (s.block) {
                        row.push_back(s.block->columns[c].value(s.block->index - 1));
                        continue;
                    }
                    const bool binary = r.types[c] == "binary";
                    CellReader reader;
                    SQLLEN length = 0;
                    SQLWCHAR buf[4096]{};
                    do {
                        if (polling && ++chunks % 128 == 0 &&
                            steady_clock::now() - slice >= milliseconds(4)) {
                            co_await std::suspend_always{};
                            slice = steady_clock::now();
                        }
                        checkCancelled();
                        while ((rc = SQLGetData(s.h, ordinals[c], binary ? SQL_C_BINARY : SQL_C_WCHAR, buf,
                                                sizeof buf, &length)) == SQL_STILL_EXECUTING)
                            co_await std::suspend_always{};
                        if (rc == SQL_NO_DATA)
                            break;
                        check(rc, SQL_HANDLE_STMT, s.h, &s.warnings, true);
                    } while (length != SQL_NULL_DATA && reader.append(buf, length, binary, rc));
                    row.push_back(length == SQL_NULL_DATA ? Cell{} : Cell{reader.finish()});
                }
            }
            if (page && limit && r.count >= limit) {
                s.pending = std::move(row);
                r.more = true;
                break;
            }
            ++r.count;
            if (s.sink)
                s.sink(r, &row);
            else
                r.rows.push_back(std::move(row));
        }
        if (s.block) {
            s.block->reset(s.h);
            s.block.reset();
        }
        r.message = std::to_string(r.count) + " row(s)" + (r.truncated ? " (truncated)" : "");
    }
    checkCancelled();
    r.warnings = std::exchange(s.warnings, Json::array());
}

std::vector<QueryResult> OdbcConnection::execute(const std::string &sql, const Options &options) {
    std::vector<QueryResult> results;
    queryTask(sql, options, results).run();
    return results;
}

DbTask OdbcConnection::queryTask(const std::string &sql, const Options &options,
                                 std::vector<QueryResult> &results, bool page) {
    if (stmt)
        throw DbError("Fetch or close the open cursor first");
    auto begin = steady_clock::now();
    try {
        co_await start(sql, options);
        const std::vector<std::string> fields;
        for (;;) {
            auto &result = results.emplace_back();
            if (page) {
                co_await fetchTask(result, options.limit);
                co_return;
            }
            co_await read(result, options.limit, false, fields);
            SQLRETURN rc;
            while ((rc = SQLMoreResults(stmt->h)) == SQL_STILL_EXECUTING)
                co_await std::suspend_always{};
            if (rc == SQL_NO_DATA)
                break;
            stmt->verify(rc);
        }
        results.front().elapsedMs = duration_cast<milliseconds>(steady_clock::now() - begin).count();
    } catch (...) {
        close();
        throw;
    }
    finishStatement();
}

QueryResult OdbcConnection::open(const std::string &sql, const Options &options) {
    std::vector<QueryResult> results;
    queryTask(sql, options, results, true).run();
    return std::move(results.front());
}

QueryResult OdbcConnection::fetch(int limit, int absoluteRow) {
    QueryResult result;
    fetchTask(result, limit, absoluteRow).run();
    return result;
}

DbTask OdbcConnection::fetchTask(QueryResult &r, int limit, int absoluteRow) {
    if (!stmt)
        throw DbError("No open cursor");
    if (absoluteRow) {
        if (!stmt->scrollable || absoluteRow < 1)
            throw std::invalid_argument("Absolute fetch requires a scrollable cursor and a positive row");
        stmt->pending.reset(); // Ignore the previous page's lookahead only after validating the seek.
    }
    try {
        r = QueryResult{};
        const std::vector<std::string> fields;
        co_await read(r, limit, true, fields, absoluteRow);
        if (!r.more) {
            SQLRETURN rc;
            while ((rc = SQLMoreResults(stmt->h)) == SQL_STILL_EXECUTING)
                co_await std::suspend_always{};
            if (rc != SQL_NO_DATA) {
                stmt->verify(rc);
                throw DbError("Paging requires a single result set");
            }
            finishStatement();
        }
    } catch (...) {
        close();
        throw;
    }
}

QueryResult OdbcConnection::nativeSql(const std::string &sql) {
    requireConnection();
    if (sql.contains('\0') || isBlank(sql))
        throw std::invalid_argument("Invalid or empty SQL");
    auto input = wide(sql);
    Wide output(4096);
    SQLINTEGER length = 0;
    auto translate = [&] {
        return SQLNativeSqlW(dbc, input.data(), SQL_NTS, output.data(), SQLINTEGER(output.size()), &length);
    };
    auto rc = translate();
    if (SQL_SUCCEEDED(rc) && length >= SQLINTEGER(output.size()) && length < INT32_MAX) {
        output.resize(size_t(length) + 1);
        rc = translate();
    }
    QueryResult result;
    check(rc, SQL_HANDLE_DBC, dbc, &result.warnings);
    if (length < 0 || size_t(length) >= output.size())
        throw DbError("Invalid translated SQL length");
    result.columns = {"sql"};
    result.types = {"text"};
    result.rows.push_back({narrow(output.data(), length)});
    result.count = 1;
    result.message = "Translated SQL";
    return result;
}

constexpr std::initializer_list<std::pair<SQLUINTEGER, const char *>> isolationLevels{
    {SQL_TXN_READ_UNCOMMITTED, "read-uncommitted"},
    {SQL_TXN_READ_COMMITTED, "read-committed"},
    {SQL_TXN_REPEATABLE_READ, "repeatable-read"},
    {SQL_TXN_SERIALIZABLE, "serializable"}};

void OdbcConnection::setIsolation(const std::string &level) {
    requireConnection();
    if (transaction || stmt)
        throw DbError("Finish the transaction and close any cursor before changing isolation");
    SQLUINTEGER requested = 0;
    for (auto [bit, label] : isolationLevels)
        if (level == label)
            requested = bit;
    if (!requested)
        throw std::invalid_argument("Unknown transaction isolation level");
    SQLUINTEGER supported = 0;
    check(SQLGetInfoW(dbc, SQL_TXN_ISOLATION_OPTION, &supported, sizeof supported, nullptr), SQL_HANDLE_DBC,
          dbc);
    if (!(supported & requested))
        throw DbError("Driver does not support isolation level " + level);
    check(SQLSetConnectAttr(dbc, SQL_ATTR_TXN_ISOLATION, (SQLPOINTER)(uintptr_t)requested, 0), SQL_HANDLE_DBC,
          dbc);
    // Drivers can substitute a different level and still report success with information.
    SQLUINTEGER actual = 0;
    check(SQLGetConnectAttrW(dbc, SQL_ATTR_TXN_ISOLATION, &actual, sizeof actual, nullptr), SQL_HANDLE_DBC,
          dbc);
    if (actual != requested)
        throw DbError("Driver substituted a different transaction isolation level");
}

QueryResult OdbcConnection::metadata(std::string op, std::string schema, std::string table, int limit,
                                     std::string catalog, std::initializer_list<std::string> fields) {
    QueryResult result;
    metadataTask(result, op, schema, table, limit, catalog, fields).run();
    return result;
}

DbTask OdbcConnection::metadataTask(QueryResult &result, std::string op, std::string schema,
                                    std::string table, int limit, std::string catalog,
                                    std::vector<std::string> fields) {
    const bool requested = polling;
    auto &s = allocate();
    if (requested && !polling)
        co_await std::suspend_always{};
    try {
        auto pattern = [&](std::string input) {
            if (escape.size() != 1)
                return input;
            std::string out;
            for (char c : input) {
                if (c == '%' || c == '_' || c == escape[0])
                    out += escape;
                out += c;
            }
            return out;
        };
        const bool enumerating = op == "schemas" || op == "catalogs";
        const bool columns = op == "columns" || op == "describe";
        // SQLColumnPrivileges and SQLForeignKeys accept literal identifiers, unlike SQLTablePrivileges.
        const bool patternName = columns || op == "privileges" || op == "procedure-params";
        auto a = wide(op == "catalogs" ? "%" : catalog),
             b = wide(op == "schemas" ? "%" : (patternName || op == "tables" ? pattern(schema) : schema)),
             c = wide(patternName ? pattern(table) : table), types = wide("TABLE,VIEW");
        auto ptr = [&](Wide &w) { return w.size() == 1 && !enumerating ? nullptr : w.data(); };
        auto A = ptr(a), B = ptr(b), C = ptr(c);
        SQLSMALLINT al = A ? SQL_NTS : 0, bl = B ? SQL_NTS : 0, cl = C ? SQL_NTS : 0;
        auto catalogCall = [&]() -> SQLRETURN {
            if (op == "tables" || enumerating)
                return SQLTablesW(s.h, A, al, B, bl, C, cl, enumerating ? nullptr : types.data(),
                                  enumerating ? 0 : SQL_NTS);
            if (columns)
                return SQLColumnsW(s.h, A, al, B, bl, C, cl, nullptr, 0);
            if (op == "keys")
                return SQLPrimaryKeysW(s.h, A, al, B, bl, C, cl);
            if (op == "indexes")
                return SQLStatisticsW(s.h, A, al, B, bl, C, cl, SQL_INDEX_ALL, SQL_QUICK);
            if (op == "foreign-keys")
                return SQLForeignKeysW(s.h, nullptr, 0, nullptr, 0, nullptr, 0, A, al, B, bl, C, cl);
            if (op == "references")
                return SQLForeignKeysW(s.h, A, al, B, bl, C, cl, nullptr, 0, nullptr, 0, nullptr, 0);
            if (op == "types")
                return SQLGetTypeInfoW(s.h, SQL_ALL_TYPES);
            if (op == "privileges")
                return SQLTablePrivilegesW(s.h, A, al, B, bl, C, cl);
            if (op == "column-privileges")
                return SQLColumnPrivilegesW(s.h, A, al, B, bl, C, cl, nullptr, 0);
            if (op == "procedure-params")
                return SQLProcedureColumnsW(s.h, A, al, B, bl, C, cl, nullptr, 0);
            if (op == "procedures")
                return SQLProceduresW(s.h, A, al, B, bl, C, cl);
            throw std::invalid_argument("Unknown metadata command");
        };
        checkCancelled();
        SQLRETURN rc;
        while ((rc = catalogCall()) == SQL_STILL_EXECUTING)
            co_await std::suspend_always{};
        s.verify(rc);
        result = QueryResult{};
        co_await read(result, limit, false, fields);
        finishStatement();
    } catch (...) {
        close();
        throw;
    }
}

std::vector<std::string> OdbcConnection::systemDrivers() {
    auto h = makeEnv();
    std::vector<std::string> out;
    try {
        SQLWCHAR desc[1024]{}, attrs[2048]{};
        SQLSMALLINT n = 0, len = 0;
        for (auto dir = SQL_FETCH_FIRST;; dir = SQL_FETCH_NEXT) {
            auto rc = SQLDriversW(h, dir, desc, 1024, &n, attrs, 2048, &len);
            if (rc == SQL_NO_DATA)
                break;
            check(rc, SQL_HANDLE_ENV, h);
            out.push_back(narrow(desc, std::clamp<int>(n, 0, 1023)));
        }
    } catch (...) {
        SQLFreeHandle(SQL_HANDLE_ENV, h);
        throw;
    }
    SQLFreeHandle(SQL_HANDLE_ENV, h);
    return out;
}

QueryResult OdbcConnection::dataSources() {
    QueryResult result;
    result.columns = {"name", "description"};
    result.types = {"text", "text"};
    auto release = [](SQLHENV h) { SQLFreeHandle(SQL_HANDLE_ENV, h); };
    std::unique_ptr<void, decltype(release)> env(makeEnv(), release);
    for (auto dir = SQL_FETCH_FIRST;; dir = SQL_FETCH_NEXT) {
        SQLWCHAR dsn[1024]{}, description[1024]{};
        SQLSMALLINT n = 0, len = 0;
        auto rc = SQLDataSourcesW(env.get(), dir, dsn, 1024, &n, description, 1024, &len);
        if (rc == SQL_NO_DATA)
            break;
        check(rc, SQL_HANDLE_ENV, env.get(), &result.warnings);
        result.rows.push_back(
            {narrow(dsn, std::clamp<int>(n, 0, 1023)), narrow(description, std::clamp<int>(len, 0, 1023))});
    }
    result.count = result.rows.size();
    result.message = std::to_string(result.count) + " data source(s)";
    return result;
}

QueryResult OdbcConnection::connectionInfo() {
    requireConnection();
    QueryResult result;
    result.columns = {"property", "value"};
    result.types = {"text", "text"};
    // Optional inquiries fail independently. NULL means unknown, distinct from unsupported.
    auto add = [&](std::string key, Cell value) { result.rows.push_back({key, value}); };
    auto text = [&](std::string key, SQLUSMALLINT id) {
        auto value = info(dbc, id);
        add(key, value.empty() ? Cell{} : Cell{value});
    };
    auto yesNo = [&](std::string key, SQLUSMALLINT id) {
        auto value = info(dbc, id);
        add(key, value == "Y" ? Cell{"true"} : value == "N" ? Cell{"false"} : Cell{});
    };
    auto function = [&](std::string key, SQLUSMALLINT id) {
        SQLUSMALLINT supported = 0;
        auto rc = SQLGetFunctions(dbc, id, &supported);
        add(key, SQL_SUCCEEDED(rc) ? Cell{supported ? "true" : "false"} : Cell{});
    };
    auto mode = asyncMode(dbc);
    add("async_mode", mode == SQL_AM_CONNECTION  ? "connection"
                      : mode == SQL_AM_STATEMENT ? "statement"
                                                 : "none");
    text("dbms", SQL_DBMS_NAME);
    text("dbms_version", SQL_DBMS_VER);
    text("driver", SQL_DRIVER_NAME);
    text("driver_version", SQL_DRIVER_VER);
    text("odbc_version", SQL_DRIVER_ODBC_VER);
    text("identifier_quote", SQL_IDENTIFIER_QUOTE_CHAR);
    yesNo("read_only", SQL_DATA_SOURCE_READ_ONLY);
    yesNo("multiple_result_sets", SQL_MULT_RESULT_SETS);
    yesNo("stored_procedures", SQL_PROCEDURES);

    SQLUSMALLINT txn = 0;
    auto rc = SQLGetInfoW(dbc, SQL_TXN_CAPABLE, &txn, sizeof txn, nullptr);
    add("transactions", SQL_SUCCEEDED(rc) ? Cell{txn == SQL_TC_NONE ? "false" : "true"} : Cell{});
    using Flags = std::initializer_list<std::pair<SQLUINTEGER, const char *>>;
    auto describe = [](SQLUINTEGER mask, Flags flags) -> std::string {
        std::string names;
        for (auto [bit, label] : flags) {
            if (mask & bit) {
                if (!names.empty())
                    names += ", ";
                names += label;
            }
        }
        if (!mask)
            return "none";
        return names.empty() ? "other" : names;
    };
    SQLUINTEGER mask = 0;
    rc = SQLGetInfoW(dbc, SQL_TXN_ISOLATION_OPTION, &mask, sizeof mask, nullptr);
    add("isolation_levels", SQL_SUCCEEDED(rc) ? Cell{describe(mask, isolationLevels)} : Cell{});
    rc = SQLGetConnectAttrW(dbc, SQL_ATTR_TXN_ISOLATION, &mask, sizeof mask, nullptr);
    add("isolation", SQL_SUCCEEDED(rc) ? Cell{describe(mask, isolationLevels)} : Cell{});
    const Flags batches{{SQL_BS_SELECT_EXPLICIT, "select"},
                        {SQL_BS_ROW_COUNT_EXPLICIT, "row-count"},
                        {SQL_BS_SELECT_PROC, "procedure-select"},
                        {SQL_BS_ROW_COUNT_PROC, "procedure-row-count"}};
    rc = SQLGetInfoW(dbc, SQL_BATCH_SUPPORT, &mask, sizeof mask, nullptr);
    add("batch_support", SQL_SUCCEEDED(rc) ? Cell{describe(mask, batches)} : Cell{});
    rc = SQLGetInfoW(dbc, SQL_PARAM_ARRAY_ROW_COUNTS, &mask, sizeof mask, nullptr);
    Cell counts;
    if (SQL_SUCCEEDED(rc) && (mask == SQL_PARC_BATCH || mask == SQL_PARC_NO_BATCH))
        counts = mask == SQL_PARC_BATCH ? "individual" : "combined";
    add("parameter_row_counts", counts);

    function("primary_keys", SQL_API_SQLPRIMARYKEYS);
    function("foreign_keys", SQL_API_SQLFOREIGNKEYS);
    function("procedure_columns", SQL_API_SQLPROCEDURECOLUMNS);
    function("table_privileges", SQL_API_SQLTABLEPRIVILEGES);
    function("column_privileges", SQL_API_SQLCOLUMNPRIVILEGES);
    function("type_info", SQL_API_SQLGETTYPEINFO);
    function("native_sql", SQL_API_SQLNATIVESQL);
    function("fetch_scroll", SQL_API_SQLFETCHSCROLL);
    result.count = result.rows.size();
    result.message = std::to_string(result.count) + " connection properties";
    return result;
}
