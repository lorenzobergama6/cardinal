#pragma once
#include "Output.h"
#include <array>

namespace cli {

inline constexpr auto meta = std::to_array<std::string_view>(
    {"catalogs", "column-privileges", "columns", "describe", "foreign-keys", "indexes", "keys", "privileges",
     "procedure-params", "procedures", "references", "schemas", "tables", "types"});

inline constexpr auto tableOps = std::to_array<std::string_view>(
    {"column-privileges", "columns", "ddl", "describe", "foreign-keys", "import", "indexes", "keys",
     "privileges", "procedure-params", "references"});

inline constexpr auto formats = std::to_array<std::string_view>({"json", "csv", "tsv", "jsonl", "table"});

void require(bool ok, std::string msg);
int number(std::string value, int lo, int hi);

struct Rejected : std::runtime_error {
    using runtime_error::runtime_error;
};

Json failure(std::string code, const std::exception &e);
Json capabilities();
Json envelope(const std::vector<QueryResult> &results);

void line(const Json &);
void serve(OdbcConnection &, const Options &, bool);

std::vector<QueryResult> request(OdbcConnection &, const Json &, Options, bool);

} // namespace cli
