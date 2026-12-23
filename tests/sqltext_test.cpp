#include "SqlText.h"
#include <cstdio>
#include <cstdlib>

using namespace sqltext;
static int failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                      \
            ++failures;                                                                                      \
        }                                                                                                    \
    } while (0)

static void testTokenizer() {
    std::string s = "SELECT a, 'it''s', 1.5e-3 /* c */ -- tail\nFROM \"T x\" WHERE count(*) > 0";
    auto t = tokenize(s);
    auto type = [&](const char *text) {
        size_t p = s.find(text);
        for (auto &k : t)
            if (k.start == int(p))
                return k.type;
        return Tok::Punct;
    };
    CHECK(type("SELECT") == Tok::Keyword);
    CHECK(type("a,") == Tok::Normal);
    CHECK(type("'it''s'") == Tok::String); // doubled quote stays one token
    CHECK(type("1.5e-3") == Tok::Number);  // exponent sign stays in the number
    CHECK(type("/* c */") == Tok::Comment);
    CHECK(type("-- tail") == Tok::Comment);
    CHECK(type("\"T x\"") == Tok::QuotedIdent);
    CHECK(type("count") == Tok::Function);
    // dollar quoting hides semicolons
    auto d = tokenize("select $$a;b$$");
    CHECK(d.size() == 2 && d[1].type == Tok::String);
    // unterminated constructs run to the end instead of crashing
    CHECK(tokenize("select 'abc").back().type == Tok::String);
    CHECK(tokenize("/* abc").back().type == Tok::Comment);
}

static void testSplitter() {
    std::string s = "select 1;\n-- only a comment\n;\nselect ';' as x, \"a;b\" from t; /* c; */ select 3\n";
    auto st = splitStatements(s);
    CHECK(st.size() == 3);
    if (st.size() == 3) {
        CHECK(st[0].text(s) == "select 1");
        CHECK(st[1].text(s) == "select ';' as x, \"a;b\" from t");
        CHECK(st[2].text(s) == "select 3"); // same-line comment after ";" is not part of the next statement
    }
    {
        std::string c = "select 1; -- tail\n-- lead\nselect 2";
        auto cs = splitStatements(c);
        CHECK(cs.size() == 2);
        if (cs.size() == 2)
            CHECK(cs[1].text(c) == "-- lead\nselect 2"); // comment on its own line leads the next one
    }
    CHECK(splitStatements("   \n -- nothing\n").empty());
    CHECK(splitStatements("select $f$ a; b $f$; select 2").size() == 2);

    std::string t = "select 1;\n\nselect 2;";
    CHECK(statementAt(t, 3)->text(t) == "select 1");
    CHECK(statementAt(t, 9)->text(t) == "select 1");  // right after ';'
    CHECK(statementAt(t, 10)->text(t) == "select 1"); // blank line -> previous
    CHECK(statementAt(t, 14)->text(t) == "select 2");
    CHECK(statementAt(t, int(t.size()))->text(t) == "select 2");
    CHECK(!statementAt("", 0).has_value());
    std::string mysql =
        "DELIMITER $$\nCREATE PROCEDURE p() BEGIN SELECT 1; SELECT 2; END$$\nDELIMITER ;\nSELECT 3;";
    auto parts = splitStatements(mysql, Dialect::MySQL);
    CHECK(parts.size() == 2);
    if (parts.size() == 2)
        CHECK(parts[0].text(mysql) == "CREATE PROCEDURE p() BEGIN SELECT 1; SELECT 2; END");
    CHECK(splitStatements("BEGIN test(); more(); END;\n/\nSELECT 1;", Dialect::Oracle).size() == 2);
    CHECK(splitStatements("select 'a\\';b';select 2", Dialect::MySQL).size() == 2);
    CHECK(splitStatements("select E'a\\';b';select 2", Dialect::PostgreSQL).size() == 2);
    std::string packed = "SELECT 1;SELECT 2;";
    CHECK(statementAt(packed, 9)->text(packed) == "SELECT 2");
    CHECK(splitStatements("SELECT [a;b] FROM t; SELECT 2;").size() == 2);
    CHECK(splitStatements("SELECT 1 /* outer /* inner */ ; */; SELECT 2;").size() == 2);
    CHECK(splitStatements("CREATE TRIGGER tr AFTER INSERT ON t BEGIN SELECT CASE WHEN 1 THEN 1 END; SELECT "
                          "2; END; SELECT 3;")
              .size() == 2);
    const std::string script = "  SELECT 1; -- note\n  SELECT 2;  ";
    auto cached = splitStatements(script, Dialect::Generic, tokenize(script));
    CHECK(cached.size() == 2);
    for (int cursor = 0; cursor <= int(script.size()); ++cursor) {
        auto current = statementAt(cached, cursor);
        CHECK(current && current->text(script) == (cursor < 22 ? "SELECT 1" : "SELECT 2"));
    }
    CHECK(splitStatements("select 1\nGO\nselect 2").size() == 2);
}

static SchemaView schema() {
    static std::vector<std::string> users{"id", "name", "email"}, orders{"id", "user_id", "total"};
    SchemaView sv;
    sv.tables = {"public.users", "public.orders", "products"};
    sv.columns = [](const std::string &t) -> const std::vector<std::string> * {
        if (t == "public.users")
            return &users;
        if (t == "public.orders")
            return &orders;
        return nullptr; // "products": not loaded yet
    };
    return sv;
}

static bool has(const CompletionResult &r, const std::string &text) {
    for (auto &i : r.items)
        if (i.text == text)
            return true;
    return false;
}

static void testCompletion() {
    auto sv = schema();
    std::string q = "select u. from public.users u join public.orders o on o.user_id = u.id";
    auto r = complete(q, 9, sv);                                    // after "u."
    CHECK(has(r, "name") && has(r, "email") && !has(r, "user_id")); // alias -> users columns only
    CHECK(r.replaceStart == 9);

    q = "select o.to from public.users u, public.orders o";
    r = complete(q, 11, sv); // "o.to" -> orders.total
    CHECK(r.items.size() == 1 && r.items[0].text == "total");
    CHECK(r.replaceStart == 9);

    q = "select * from pro";
    r = complete(q, int(q.size()), sv);
    CHECK(!r.items.empty() && r.items[0].text == "products" &&
          r.items[0].kind == 't'); // table ranks first after FROM
    CHECK(has(r, "PRO") == false);

    q = "select na from public.users";
    r = complete(q, 9, sv);
    CHECK(has(r, "name")); // column of a table used later in the statement

    q = "sel";
    r = complete(q, 3, sv);
    CHECK(has(r, "select")); // lower-case prefix -> lower-case keyword
    q = "SEL";
    CHECK(has(complete(q, 3, sv), "SELECT"));

    CHECK(complete("select ", 7, sv).items.empty()); // no prefix, not forced
    CHECK(!complete("select ", 7, sv, true).items.empty());
    CHECK(complete("select 'us", 10, sv).items.empty()); // inside a string
    CHECK(complete("-- us", 5, sv).items.empty());       // inside a comment

    q = "select x. from products x"; // table with unloaded columns: no crash, no items
    CHECK(complete(q, 9, sv).items.empty());

    q = "select * from public."; // schema qualifier -> tables of that schema
    r = complete(q, int(q.size()), sv);
    CHECK(has(r, "users") && has(r, "orders") && !has(r, "products"));
}

int main() {
    testTokenizer();
    testSplitter();
    testCompletion();
    std::printf(failures ? "%d FAILURE(S)\n" : "all sqltext tests passed\n", failures);
    return failures ? 1 : 0;
}
