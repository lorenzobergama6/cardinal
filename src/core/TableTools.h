#pragma once
#include "OdbcConnection.h"

struct Change {
    std::string sql;
    Json params;
};

struct TableView {
    std::string target;
    std::vector<int> keys;
    int generation = 0;
    bool editable(int column, const QueryResult &) const;
    Change update(const OdbcConnection &, const QueryResult &, int row, int column, const Cell &value) const;
};

DbTask readTableTask(OdbcConnection &db, std::string schema, std::string table, QueryResult &out, int limit,
                     int generation, TableView &view);
TableView readTable(OdbcConnection &, std::string schema, std::string table, QueryResult &out, int limit,
                    int generation);
std::vector<int> tableKeys(const QueryResult &meta, const QueryResult &data);
void applyChanges(OdbcConnection &, const std::vector<Change> &changes);
QueryResult compareResults(const QueryResult &left, const QueryResult &right);
