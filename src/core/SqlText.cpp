#include "SqlText.h"
#include "Common.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <set>

namespace sqltext {

static constexpr std::string_view keywords[]{
    "add",       "all",        "alter",    "and",          "any",     "as",       "asc",
    "begin",     "between",    "by",       "case",         "cast",    "check",    "column",
    "commit",    "constraint", "create",   "cross",        "current", "database", "default",
    "delete",    "desc",       "describe", "distinct",     "drop",    "else",     "end",
    "escape",    "except",     "exists",   "explain",      "false",   "fetch",    "first",
    "following", "for",        "foreign",  "from",         "full",    "grant",    "group",
    "having",    "if",         "ilike",    "in",           "index",   "inner",    "insert",
    "intersect", "into",       "is",       "join",         "key",     "last",     "lateral",
    "left",      "like",       "limit",    "materialized", "natural", "not",      "null",
    "nulls",     "offset",     "on",       "or",           "order",   "outer",    "over",
    "partition", "pivot",      "pragma",   "preceding",    "primary", "qualify",  "range",
    "recursive", "references", "replace",  "returning",    "right",   "rollback", "rollup",
    "row",       "rows",       "schema",   "select",       "set",     "show",     "table",
    "temp",      "temporary",  "then",     "top",          "true",    "truncate", "unbounded",
    "union",     "unique",     "unpivot",  "update",       "use",     "using",    "values",
    "view",      "when",       "where",    "window",       "with"};

static_assert(std::ranges::is_sorted(keywords));

static constexpr std::string_view functionNames[]{
    "avg",        "coalesce", "concat",      "count",      "current_date", "current_timestamp",
    "date_trunc", "extract",  "greatest",    "least",      "length",       "lower",
    "ltrim",      "max",      "min",         "now",        "nullif",       "round",
    "row_number", "rank",     "dense_rank",  "rtrim",      "substr",       "substring",
    "sum",        "trim",     "upper",       "abs",        "floor",        "ceil",
    "replace",    "cast",     "strftime",    "string_agg", "group_concat", "array_agg",
    "lag",        "lead",     "first_value", "last_value", "ifnull",       "iif"};

static bool identStart(unsigned char c) {
    return std::isalpha(c) || c == '_' || c >= 0x80;
}

static bool identPart(unsigned char c) {
    return std::isalnum(c) || c == '_' || c == '$' || c >= 0x80;
}

Dialect dialect(std::string dbms) {
    dbms = lowerCase(dbms);
    if (dbms.contains("mysql") || dbms.contains("mariadb"))
        return Dialect::MySQL;
    if (dbms.contains("oracle"))
        return Dialect::Oracle;
    if (dbms.contains("postgres"))
        return Dialect::PostgreSQL;
    if (dbms.contains("sql server"))
        return Dialect::SqlServer;
    if (dbms.contains("sqlite"))
        return Dialect::SQLite;
    return Dialect::Generic;
}

static constexpr bool firstOnLine(std::string_view s, int i) {
    auto a = s.rfind('\n', i);
    return s.find_first_not_of(" \t\r", a == std::string::npos ? 0 : a + 1) == size_t(i);
}

std::vector<Token> tokenize(const std::string &s, Dialect mode) {
    const bool mysql = mode == Dialect::MySQL;
    std::string delimiter = ";";
    std::vector<Token> out;
    const int n = int(s.size());
    int i = 0;
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isspace(c)) {
            ++i;
            continue;
        }
        const int st = i;
        if (mysql && (c == 'd' || c == 'D') && lowerCase(s.substr(i, 9)) == "delimiter" && i + 9 < n &&
            std::isspace((unsigned char)s[i + 9]) && firstOnLine(s, i)) {
            auto end = s.find('\n', i);
            auto token = s.find_first_not_of(" \t", i + 9);
            if (token < end) {
                delimiter = s.substr(token, s.find_first_of(" \t\r\n", token) - token);
                i = end == std::string::npos ? n : int(end);
                out.push_back({st, i, Tok::Directive});
                continue;
            }
        }
        if (mysql && delimiter != ";" && s.compare(i, delimiter.size(), delimiter) == 0) {
            i += int(delimiter.size());
            out.push_back({st, i, Tok::Delimiter});
        } else if ((mysql && c == '#') || (c == '-' && i + 1 < n && s[i + 1] == '-' &&
                                           (!mysql || i + 2 >= n || std::isspace((unsigned char)s[i + 2])))) {
            while (i < n && s[i] != '\n')
                ++i;
            out.push_back({st, i, Tok::Comment});
        } else if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            int depth = 1;
            while (i < n && depth) {
                if ((mode == Dialect::Generic || mode == Dialect::PostgreSQL || mode == Dialect::SqlServer) &&
                    s.compare(i, 2, "/*") == 0) {
                    ++depth;
                    i += 2;
                } else if (s.compare(i, 2, "*/") == 0) {
                    --depth;
                    i += 2;
                } else
                    ++i;
            }
            out.push_back({st, i, Tok::Comment});
        } else if (c == '\'') {
            const bool backslash =
                mysql || (mode == Dialect::PostgreSQL && i > 0 && (s[i - 1] == 'e' || s[i - 1] == 'E'));
            for (++i; i < n; ++i) {
                if (backslash && s[i] == '\\' && i + 1 < n) {
                    ++i;
                    continue;
                }
                if (s[i] == '\'') {
                    if (i + 1 < n && s[i + 1] == '\'') {
                        ++i;
                        continue;
                    }
                    ++i;
                    break;
                }
            }
            out.push_back({st, i, Tok::String});
        } else if (c == '"' || c == '`' ||
                   (c == '[' &&
                    (mode == Dialect::SqlServer || mode == Dialect::SQLite || mode == Dialect::Generic))) {
            const char q = c == '[' ? ']' : char(c);
            for (++i; i < n; ++i) {
                if (s[i] == q) {
                    if (i + 1 < n && s[i + 1] == q) {
                        ++i;
                        continue;
                    }
                    ++i;
                    break;
                }
            }
            out.push_back({st, i, Tok::QuotedIdent});
        } else if (!mysql && c == '$' && i + 1 < n &&
                   (s[i + 1] == '$' || identStart(static_cast<unsigned char>(s[i + 1])))) {
            int j = i + 1; // $tag$ ... $tag$
            while (j < n && s[j] != '$' && identPart(static_cast<unsigned char>(s[j])))
                ++j;
            if (j < n && s[j] == '$') {
                std::string tag = s.substr(i, j - i + 1);
                size_t close = s.find(tag, size_t(j) + 1);
                i = close == std::string::npos ? n : int(close + tag.size());
                out.push_back({st, i, Tok::String});
            } else {
                ++i;
                out.push_back({st, i, Tok::Punct});
            }
        } else if (std::isdigit(c) ||
                   (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
            ++i;
            while (i < n) {
                unsigned char d = static_cast<unsigned char>(s[i]);
                if (std::isalnum(d) || d == '.' || d == '_')
                    ++i;
                else if ((d == '+' || d == '-') && (s[i - 1] == 'e' || s[i - 1] == 'E') && i + 1 < n &&
                         std::isdigit(static_cast<unsigned char>(s[i + 1])))
                    ++i;
                else
                    break;
            }
            out.push_back({st, i, Tok::Number});
        } else if (identStart(c)) {
            while (i < n && identPart(static_cast<unsigned char>(s[i]))) {
                if (mysql && delimiter != ";" && s.compare(i, delimiter.size(), delimiter) == 0)
                    break;
                ++i;
            }
            std::string w = lowerCase(s.substr(st, i - st));
            Tok t = Tok::Normal;
            if (std::ranges::binary_search(keywords, w))
                t = Tok::Keyword;
            else {
                int j = i;
                while (j < n && (s[j] == ' ' || s[j] == '\t'))
                    ++j;
                if (j < n && s[j] == '(')
                    t = Tok::Function;
            }
            out.push_back({st, i, t});
        } else {
            ++i;
            out.push_back({st, i, Tok::Punct});
        }
    }
    return out;
}

std::vector<Statement> splitStatements(const std::string &text, Dialect mode) {
    return splitStatements(text, mode, tokenize(text, mode));
}

std::vector<Statement> splitStatements(const std::string &text, Dialect mode,
                                       const std::vector<Token> &tokens) {
    std::vector<Statement> out;
    int start = -1, last = -1, lastSemiEnd = -1;
    bool hasCode = false;
    bool create = false, trigger = false, body = false;
    int cases = 0;
    bool custom = false, plsql = false;
    auto flush = [&](int delimiterEnd) {
        lastSemiEnd = delimiterEnd;
        if (hasCode)
            out.push_back({start, last});
        start = last = -1;
        hasCode = create = trigger = body = plsql = false;
        cases = 0;
    };
    for (const Token &t : tokens) {
        if (t.type == Tok::Directive || t.type == Tok::Delimiter) {
            flush(t.end);
            if (t.type == Tok::Directive)
                custom = text[text.find_last_not_of(" \r\t", t.end - 1)] != ';';
            continue;
        }
        if (mode == Dialect::Oracle && text[t.start] == '/' && t.type == Tok::Punct &&
            firstOnLine(text, t.start) && text.find_first_not_of(" \t\r", t.end) == text.find('\n', t.end)) {
            flush(t.end);
            continue;
        }
        if (t.type == Tok::Normal || t.type == Tok::Keyword || t.type == Tok::Function) {
            auto word = lowerCase(text.substr(t.start, t.end - t.start));
            if ((mode == Dialect::SqlServer || mode == Dialect::Generic) && word == "go") {
                auto b = text.find('\n', t.end);
                if (firstOnLine(text, t.start) && text.find_first_not_of(" \t\r", t.end) == b) {
                    flush(t.end);
                    continue;
                }
            }
            if (mode == Dialect::Oracle &&
                ((!hasCode && (word == "declare" || word == "begin")) ||
                 (create && (word == "procedure" || word == "function" || word == "trigger" ||
                             word == "package" || word == "type"))))
                plsql = true;
            if (!hasCode)
                create = word == "create";
            else if (create && !trigger) {
                if (word == "trigger")
                    trigger = true;
                else if (word != "temp" && word != "temporary" && word != "or" && word != "replace")
                    create = false;
            }
            if (trigger && word == "begin")
                body = true;
            if (body && word == "case")
                ++cases;
            if (body && word == "end") {
                if (cases)
                    --cases;
                else
                    body = false;
            }
        }
        if (!custom && !plsql && !body && t.type == Tok::Punct && text[t.start] == ';') {
            flush(t.end);
            continue;
        }
        // a comment on the same line as the previous ';' is a trailing comment of that statement
        if (start < 0 && t.type == Tok::Comment && lastSemiEnd >= 0 &&
            text.find('\n', size_t(lastSemiEnd)) >= size_t(t.start))
            continue;
        if (start < 0)
            start = t.start;
        last = t.end;
        if (t.type != Tok::Comment)
            hasCode = true;
    }
    flush(last);
    return out;
}

std::vector<std::string> scriptText(const std::string &text, Dialect mode) {
    std::vector<std::string> statements;
    for (const auto &part : splitStatements(text, mode))
        statements.push_back(part.text(text));
    return statements;
}

std::optional<Statement> statementAt(const std::vector<Statement> &statements, int offset) {
    if (statements.empty())
        return std::nullopt;
    // Whitespace belongs to the previous statement until the next statement starts.
    auto next = std::ranges::upper_bound(statements, offset, {}, &Statement::start);
    return next == statements.begin() ? statements.front() : *std::prev(next);
}

std::optional<Statement> statementAt(const std::string &text, int offset, Dialect mode) {
    return statementAt(splitStatements(text, mode), offset);
}

// ---------------------------------------------------------------- completion

static constexpr std::string lastPart(const std::string &dotted) {
    size_t p = dotted.rfind('.');
    return p == std::string::npos ? dotted : dotted.substr(p + 1);
}

static constexpr std::string unquote(std::string s) {
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '`') && s.back() == s.front())
        return s.substr(1, s.size() - 2);
    return s;
}

static bool startsWithCI(const std::string &text, const std::string &lowerPrefix) {
    if (text.size() < lowerPrefix.size())
        return false;
    for (size_t i = 0; i < lowerPrefix.size(); ++i)
        if (char(std::tolower(static_cast<unsigned char>(text[i]))) != lowerPrefix[i])
            return false;
    return true;
}

static const std::string *findTable(const SchemaView &sv, const std::string &name) {
    std::string n = lowerCase(unquote(name));
    for (const auto &t : sv.tables)
        if (lowerCase(t) == n)
            return &t;
    for (const auto &t : sv.tables)
        if (lowerCase(lastPart(t)) == lastPart(n))
            return &t;
    return nullptr;
}

// alias (lowercase) or bare table name (lowercase) -> table name as written in the statement
static std::map<std::string, std::string> referencedTables(const std::string &stmt) {
    std::map<std::string, std::string> out;
    auto toks = tokenize(stmt);
    auto word = [&](const Token &t) { return lowerCase(stmt.substr(t.start, t.end - t.start)); };
    auto isName = [&](const Token &t) { return t.type == Tok::Normal || t.type == Tok::QuotedIdent; };
    for (size_t i = 0; i < toks.size(); ++i) {
        if (toks[i].type != Tok::Keyword)
            continue;
        std::string kw = word(toks[i]);
        if (kw != "from" && kw != "join" && kw != "update" && kw != "into")
            continue;
        size_t j = i + 1;
        for (;;) { // name [AS] alias [, name [AS] alias ...]
            if (j >= toks.size() || !isName(toks[j]))
                break;
            std::string name = unquote(stmt.substr(toks[j].start, toks[j].end - toks[j].start));
            ++j;
            while (j + 1 < toks.size() && toks[j].type == Tok::Punct && stmt[toks[j].start] == '.' &&
                   isName(toks[j + 1])) {
                name += "." + unquote(stmt.substr(toks[j + 1].start, toks[j + 1].end - toks[j + 1].start));
                j += 2;
            }
            std::string alias;
            if (j < toks.size() && toks[j].type == Tok::Keyword && word(toks[j]) == "as")
                ++j;
            if (j < toks.size() && isName(toks[j])) {
                alias = unquote(stmt.substr(toks[j].start, toks[j].end - toks[j].start));
                ++j;
            }
            out[lowerCase(lastPart(name))] = name;
            if (!alias.empty())
                out[lowerCase(alias)] = name;
            if (kw == "from" && j < toks.size() && toks[j].type == Tok::Punct && stmt[toks[j].start] == ',') {
                ++j;
                continue;
            }
            break;
        }
    }
    return out;
}

CompletionResult complete(const std::string &text, int cursor, const SchemaView &schema, bool force) {
    CompletionResult res;
    cursor = std::clamp(cursor, 0, int(text.size()));

    const auto tokens = tokenize(text);
    for (const Token &t : tokens) { // never complete inside strings / comments
        if (t.type == Tok::Comment && t.start < cursor && cursor <= t.end)
            return res;
        if (t.type == Tok::String && t.start < cursor) {
            const bool closed = text[t.end - 1] == text[t.start] && t.end - t.start >= 2;
            if (cursor < t.end || (cursor == t.end && !closed))
                return res;
        }
    }

    int ps = cursor;
    while (ps > 0 && identPart(static_cast<unsigned char>(text[ps - 1])))
        --ps;
    const std::string prefix = text.substr(ps, cursor - ps);
    const auto lowerPrefix = lowerCase(prefix);
    res.replaceStart = ps;

    std::string qualifier;
    if (ps > 0 && text[ps - 1] == '.') {
        int qe = ps - 1, qs = qe;
        while (qs > 0 && identPart(static_cast<unsigned char>(text[qs - 1])))
            --qs;
        qualifier = text.substr(qs, qe - qs);
        if (qualifier.empty())
            return res;
    } else if (prefix.empty() && !force) {
        return res;
    }

    std::string stmtText;
    if (auto st = statementAt(splitStatements(text, Dialect::Generic, tokens), cursor))
        stmtText = text.substr(st->start, st->end - st->start);
    const auto refs = referencedTables(stmtText);

    // previous significant word decides whether tables or columns are more likely
    bool wantTables = false;
    {
        int p = ps;
        while (p > 0 && std::isspace(static_cast<unsigned char>(text[p - 1])))
            --p;
        int e = p;
        while (p > 0 && identPart(static_cast<unsigned char>(text[p - 1])))
            --p;
        std::string w = lowerCase(text.substr(p, e - p));
        wantTables = (w == "from" || w == "join" || w == "into" || w == "update" || w == "table");
    }

    struct Scored {
        Completion c;
        int rank;
    };

    std::vector<Scored> found;
    auto add = [&](const std::string &txt, const std::string &detail, char kind, int rank) {
        if (!startsWithCI(txt, lowerPrefix))
            return;
        if (txt == prefix)
            return;
        found.push_back({{txt, detail, kind}, rank});
    };

    if (!qualifier.empty()) {
        const auto unquoted = unquote(qualifier);
        const auto lowerQualifier = lowerCase(unquoted);
        auto it = refs.find(lowerQualifier);
        const auto &tname = it != refs.end() ? it->second : unquoted;
        if (const std::string *realName = findTable(schema, tname)) {
            if (schema.columns)
                if (const auto *cols = schema.columns(*realName))
                    for (const auto &c : *cols)
                        add(c, lastPart(*realName), 'c', 0);
        } else { // "schema." -> tables in that schema
            std::string pre = lowerQualifier + ".";
            for (const auto &t : schema.tables)
                if (startsWithCI(t, pre))
                    add(t.substr(pre.size()), "table", 't', 0);
        }
    } else {
        const int colRank = wantTables ? 2 : 0, tabRank = wantTables ? 0 : 1;
        for (const auto &t : schema.tables)
            add(t, "table", 't', tabRank);
        std::set<std::string> seenTables;
        for (const auto &[alias, tname] : refs) {
            const std::string *real = findTable(schema, tname);
            if (!real || !seenTables.insert(*real).second)
                continue;
            if (schema.columns)
                if (const auto *cols = schema.columns(*real))
                    for (const auto &c : *cols)
                        add(c, lastPart(*real), 'c', colRank);
        }
        const bool upper = !prefix.empty() && std::isupper(static_cast<unsigned char>(prefix[0]));
        auto cased = [&](std::string w) {
            if (upper || prefix.empty())
                for (char &ch : w)
                    ch = char(std::toupper(static_cast<unsigned char>(ch)));
            return w;
        };
        for (const auto &k : keywords)
            if (k.starts_with(lowerPrefix) && k != lowerPrefix)
                found.push_back({{cased(std::string(k)), "keyword", 'k'}, 3});
        for (const auto &f : functionNames)
            if (f.starts_with(lowerPrefix) && f != lowerPrefix)
                found.push_back({{cased(std::string(f)), "function", 'f'}, 4});
    }

    std::stable_sort(found.begin(), found.end(), [](const Scored &a, const Scored &b) {
        if (a.rank != b.rank)
            return a.rank < b.rank;
        if (a.c.text.size() != b.c.text.size())
            return a.c.text.size() < b.c.text.size();
        return a.c.text < b.c.text;
    });
    std::set<std::string> seen;
    for (auto &f : found) {
        if (!seen.insert(f.c.text + "|" + f.c.detail).second)
            continue;
        res.items.push_back(std::move(f.c));
        if (res.items.size() >= 60)
            break;
    }
    return res;
}

} // namespace sqltext
