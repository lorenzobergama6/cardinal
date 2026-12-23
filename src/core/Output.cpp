#include "Output.h"
#include "Unicode.h"
#include <charconv>
#include <cmath>
#include <string_view>

namespace {
Json value(const Cell &v, const std::string &type) {
    if (!v)
        return nullptr;
    auto &s = *v;
    auto last = s.data() + s.size();
    if (type == "integer") {
        int64_t n;
        auto [p, ec] = std::from_chars(s.data(), last, n);
        if (ec == std::errc{} && p == last && n > -9007199254740992LL && n < 9007199254740992LL)
            return n;
    }
    if (type == "float") {
        double n;
        auto [p, ec] = std::from_chars(s.data(), last, n);
        if (ec == std::errc{} && p == last && std::isfinite(n))
            return n;
    }
    if (type == "bool") {
        const auto lower = lowerCase(s);
        if (s == "1" || lower == "true")
            return true;
        if (s == "0" || lower == "false")
            return false;
    }
    return s;
}

void appendEscaped(std::string &out, std::string_view text) {
    for (char ch : text) {
        switch (ch) {
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\\':
            out += "\\\\";
            break;
        default:
            out += ch;
        }
    }
}
} // namespace

Json rowJson(const QueryResult &r, const Row &row, bool object) {
    Json j = object ? Json::object() : Json::array();
    if (!object)
        j.elements().reserve(row.size());
    for (size_t i = 0; i < row.size(); ++i) {
        auto x = value(row[i], r.types.at(i));
        if (!object)
            j.push_back(std::move(x));
        else {
            std::string key = r.columns.at(i);
            for (int n = 2; j.contains(key); ++n)
                key = r.columns[i] + "_" + std::to_string(n);
            j[key] = std::move(x);
        }
    }
    return j;
}

Json resultJson(const QueryResult &r) {
    Json result = {{"ok", true},
                   {"columns", r.metadata},
                   {"rows", Json::array()},
                   {"row_count", r.count},
                   {"affected_rows", r.affected},
                   {"message", r.message},
                   {"elapsed_ms", r.elapsedMs},
                   {"truncated", r.truncated},
                   {"has_more", r.more},
                   {"warnings", r.warnings}};
    auto &rows = result["rows"].elements();
    rows.reserve(r.rows.size());
    for (auto &row : r.rows)
        rows.push_back(rowJson(r, row));
    auto &cols = result["columns"];
    if (cols.empty())
        for (size_t i = 0; i < r.columns.size(); ++i)
            cols.push_back({{"name", r.columns[i]}, {"type", r.types[i]}});
    return result;
}

std::string delimited(const Row &row, bool csv, const std::string &nullText) {
    std::string out;
    for (size_t i = 0; i < row.size(); ++i) {
        if (i)
            out += csv ? ',' : '\t';
        const auto &s = row[i] ? *row[i] : nullText;
        if (csv) {
            bool quote = s.find_first_of(",\"\r\n") != std::string::npos || (row[i] && s == nullText);
            if (quote)
                out += '"';
            for (char ch : s) {
                if (ch == '"')
                    out += ch;
                out += ch;
            }
            if (quote)
                out += '"';
        } else
            appendEscaped(out, s);
    }
    return out;
}

void writeRow(std::ostream &f, const QueryResult &r, const Row *row, std::string_view format, bool header,
              const std::string &nullText, int width) {
    if (format == "jsonl") {
        if (row)
            f << rowJson(r, *row, true).dump() << '\n';
        return;
    }
    Row names;
    if (!row) {
        if (!header)
            return;
        names.assign(r.columns.begin(), r.columns.end());
        row = &names;
    }
    if (format == "table") {
        std::string s;
        for (size_t i = 0; i < row->size(); ++i) {
            s.clear();
            const auto &cell = (*row)[i];
            // One extra code point distinguishes an exact fit from truncation.
            // Four bytes per code point bounds the work for very large fields.
            auto text = cell ? std::string_view(*cell) : std::string_view("NULL");
            appendEscaped(s, text.substr(0, 4 * size_t(width) + 1));
            if (s.size() > size_t(width)) {
                size_t p = 0, last = 0;
                for (int n = 0; n < width && p < s.size(); ++n) {
                    last = p;
                    unicode::next(s, p);
                }
                if (p < s.size())
                    s.replace(last, std::string::npos, "…");
            }
            if (i)
                f << " | ";
            f << s;
        }
        f << '\n';
        return;
    }
    f << delimited(*row, format == "csv", nullText) << '\n';
}
