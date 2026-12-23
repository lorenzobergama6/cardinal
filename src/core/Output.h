#pragma once
#include "OdbcConnection.h"
Json resultJson(const QueryResult &);
Json rowJson(const QueryResult &, const Row &, bool object = false);
std::string delimited(const Row &, bool csv, const std::string &nullText = "");
void writeRow(std::ostream &, const QueryResult &, const Row *, std::string_view format, bool header = true,
              const std::string &nullText = "", int width = 60);
