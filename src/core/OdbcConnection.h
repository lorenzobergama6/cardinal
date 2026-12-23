#pragma once
#include "Common.h"
#include "DbTask.h"
#include <mutex>
#include <memory>
#include <atomic>
using Cell = std::optional<std::string>;
using Row = std::vector<Cell>;

struct QueryResult {
    std::vector<std::string> columns, types;
    Json metadata = Json::array(), warnings = Json::array(), affected = nullptr;
    std::vector<Row> rows;
    int64_t elapsedMs = 0, count = 0;
    bool truncated = false, more = false;
    std::string message;
    int indexOf(const std::string &key) const;
};

struct DbError : std::runtime_error {
    Json details;

    explicit DbError(std::string msg, Json data = Json::object())
        : runtime_error(msg), details(std::move(data)) {}
};

using RowSink = std::function<void(const QueryResult &, const Row *)>;

struct Options {
    int limit = 1000, timeout = 0;
    Json params = Json::array();
    RowSink sink;
    int fetchSize = 1;
    bool scrollable = false;
};

struct OdbcConnection {
    OdbcConnection();
    ~OdbcConnection();
    OdbcConnection(const OdbcConnection &) = delete;
    void connect(const std::string &, bool readOnly = false);
    void disconnect();
    void enableAsync();

    bool canPoll() const { return polling; }

    // Inputs and result storage must outlive the task, including while cancellation drains.
    DbTask queryTask(const std::string &, const Options &, std::vector<QueryResult> &, bool page = false);
    DbTask fetchTask(QueryResult &, int limit, int absoluteRow = 0);
    DbTask metadataTask(QueryResult &, std::string op, std::string schema = "", std::string table = "",
                        int limit = 10000, std::string catalog = "", std::vector<std::string> fields = {});
    bool cancel();
    std::string dbmsName() const;
    std::string quote(std::string) const;
    std::string quoteQualified(const std::string &schema, const std::string &table) const;

    bool manual() const { return transaction; }

    void control(std::string op);
    std::vector<QueryResult> execute(const std::string &, const Options &options = {});
    QueryResult metadata(std::string op, std::string schema = "", std::string table = "", int limit = 10000,
                         std::string catalog = "", std::initializer_list<std::string> fields = {});
    QueryResult open(const std::string &, const Options &);
    QueryResult fetch(int limit, int absoluteRow = 0);
    void close();
    static std::vector<std::string> systemDrivers();
    static QueryResult dataSources();
    QueryResult connectionInfo();
    QueryResult nativeSql(const std::string &sql);
    void setIsolation(const std::string &level);
    void insertRows(const std::string &sql, const std::function<bool(Row &)> &next, int timeout,
                    int batchSize);

  private:
    struct Statement;
    std::unique_ptr<Statement> stmt;
    void *environment = nullptr;
    void *dbc = nullptr;
    std::mutex guard;
    void *active = nullptr;
    std::atomic<bool> transaction = false, cancelled = false;
    std::string name, delimiter, escape;
    Statement &allocate();
    bool polling = false, perStatement = false;
    DbTask read(QueryResult &, int limit, bool page, const std::vector<std::string> &fields,
                int absoluteRow = 0);
    DbTask start(const std::string &, const Options &);
    void requireConnection() const;
    void checkCancelled() const;
    void finishStatement();
};
