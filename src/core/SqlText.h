#pragma once
// SQL text utilities shared by the editor: lexer (highlighting), statement splitting, completion.
// Pure std::string / UTF-8 byte offsets - independent of the GUI.
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace sqltext {

enum class Dialect { Generic, SQLite, PostgreSQL, MySQL, SqlServer, Oracle };
Dialect dialect(std::string dbms);
enum class Tok : unsigned char {
    Normal,
    Keyword,
    Function,
    String,
    Number,
    Comment,
    QuotedIdent,
    Punct,
    Delimiter,
    Directive
};

struct Token {
    int start, end;
    Tok type;
}; // [start, end) byte offsets; whitespace is not tokenized

std::vector<Token> tokenize(const std::string &text, Dialect mode = Dialect::Generic);

struct Statement {
    int start, end; // trimmed extent, excluding the terminating ';'

    constexpr std::string text(const std::string &source) const { return source.substr(start, end - start); }
};

// Splits on ';' outside strings/comments/dollar-quotes. Comment-only fragments are dropped.
std::vector<Statement> splitStatements(const std::string &text, Dialect mode = Dialect::Generic);
// Reuse the lexer output for the same text and dialect.
std::vector<Statement> splitStatements(const std::string &text, Dialect mode,
                                       const std::vector<Token> &tokens);
// Materialize executable text for work that outlives the source buffer.
std::vector<std::string> scriptText(const std::string &text, Dialect mode);
// Statement under the cursor; if the cursor is between statements, the previous one (else the first).
std::optional<Statement> statementAt(const std::vector<Statement> &statements, int offset);
std::optional<Statement> statementAt(const std::string &text, int offset, Dialect mode = Dialect::Generic);

struct SchemaView {
    std::vector<std::string> tables; // display names, e.g. "public.users" or "users"
    // Column names of a table, or nullptr if not loaded yet (the callee may start loading them).
    std::function<const std::vector<std::string> *(const std::string &table)> columns;
};

struct Completion {
    std::string text;   // what to insert
    std::string detail; // e.g. owning table
    char kind;          // 'c' column, 't' table, 'k' keyword, 'f' function
};

struct CompletionResult {
    int replaceStart = 0; // replace [replaceStart, cursor) with the chosen item's text
    std::vector<Completion> items;
};

// `force` allows an empty prefix (Ctrl+Space); otherwise a prefix or a "qualifier." is required.
CompletionResult complete(const std::string &text, int cursor, const SchemaView &schema, bool force = false);

} // namespace sqltext
