#include "TableTools.h"
#include <algorithm>
#include <map>

bool TableView::editable(int col, const QueryResult &r) const {
    return !keys.empty() && r.types.at(col) != "binary" && std::ranges::find(keys, col) == keys.end();
}

TableView readTable(OdbcConnection &db, std::string schema, std::string table, QueryResult &out, int limit,
                    int generation) {
    TableView view;
    readTableTask(db, schema, table, out, limit, generation, view).run();
    return view;
}

DbTask readTableTask(OdbcConnection &db, std::string schema, std::string table, QueryResult &out, int limit,
                     int generation, TableView &view) {
    view.generation = generation;
    view.target = db.quoteQualified(schema, table);
    Options opts;
    opts.limit = limit;
    const std::string sql = "SELECT * FROM " + view.target;
    std::vector<QueryResult> results;
    co_await db.queryTask(sql, opts, results);
    out = std::move(results.at(0));
}

std::vector<int> tableKeys(const QueryResult &meta, const QueryResult &data) {
    std::vector<int> keys;
    int index = meta.indexOf("COLUMN_NAME");
    if (index < 0 || meta.rows.empty() || meta.truncated)
        throw DbError("Editing requires a complete primary key");
    for (auto &row : meta.rows) {
        auto key = row.at(index).value_or("");
        auto it = std::ranges::find(data.columns, key);
        if (it == data.columns.end() || data.types[it - data.columns.begin()] == "binary")
            throw DbError("Unsupported primary key");
        keys.push_back(int(it - data.columns.begin()));
    }
    return keys;
}

Change TableView::update(const OdbcConnection &db, const QueryResult &result, int row, int column,
                         const Cell &value) const {
    if (!editable(column, result))
        throw DbError("Column is read-only");
    const auto &original = result.rows.at(row);
    auto name = db.quote(result.columns.at(column));
    Change edit{"UPDATE " + target + " SET " + name + " = ? WHERE ", Json::array()};
    edit.params.push_back(value ? Json(*value) : Json(nullptr));
    for (int key : keys) {
        auto &pk = original.at(key);
        if (!pk)
            throw DbError("NULL key cannot identify a row");
        if (edit.params.size() > 1)
            edit.sql += " AND ";
        edit.sql += db.quote(result.columns.at(key)) + " = ?";
        edit.params.push_back(*pk);
    }
    // Verify the original cell in the same statement so a concurrent change is not silently replaced.
    edit.sql += " AND " + name;
    if (original.at(column)) {
        edit.sql += " = ?";
        edit.params.push_back(*original.at(column));
    } else
        edit.sql += " IS NULL";
    return edit;
}

void applyChanges(OdbcConnection &db, const std::vector<Change> &changes) {
    if (changes.empty())
        return;
    db.control("begin");
    try {
        for (auto &edit : changes) {
            Options opts;
            opts.params = edit.params;
            auto results = db.execute(edit.sql, opts);
            if (results.size() != 1 || results[0].affected != 1)
                throw DbError("Expected one affected row. Check for concurrent edits and reload.");
        }
        db.control("commit");
    } catch (...) {
        if (db.manual())
            db.control("rollback");
        throw;
    }
}

QueryResult compareResults(const QueryResult &left, const QueryResult &right) {
    if (left.truncated || right.truncated || left.more || right.more)
        throw DbError("Cannot compare incomplete results");
    QueryResult diff;
    diff.columns = {"kind", "item", "left", "right"};
    diff.types = {"text", "text", "text", "text"};
    auto describe = [](const QueryResult &r, size_t i) -> Cell {
        if (i >= r.columns.size())
            return {};
        if (i < r.metadata.size())
            return r.metadata[i].dump();
        return r.columns[i] + " " + r.types.at(i);
    };
    for (size_t i = 0; i < std::max(left.columns.size(), right.columns.size()); ++i) {
        auto a = describe(left, i), b = describe(right, i);
        if (a != b)
            diff.rows.push_back({"column", std::to_string(i + 1), a, b});
    }
    // Compare as multisets, preserving duplicates and distinguishing NULL from an empty string.
    std::map<std::string, std::pair<int, int>> counts;
    auto key = [](const Row &row) {
        Json values = Json::array();
        for (auto &cell : row)
            values.push_back(cell ? Json(*cell) : Json(nullptr));
        return values.dump();
    };
    for (auto &row : left.rows)
        ++counts[key(row)].first;
    for (auto &row : right.rows)
        ++counts[key(row)].second;
    for (auto &[k, pair] : counts)
        if (pair.first != pair.second)
            diff.rows.push_back({"row", k, std::to_string(pair.first), std::to_string(pair.second)});
    diff.count = diff.rows.size();
    diff.message = std::to_string(diff.count) + " differences";
    return diff;
}
