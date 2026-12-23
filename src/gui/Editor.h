#pragma once
// A small SQL editor widget for Dear ImGui: syntax colours, line numbers, undo/redo, auto-indent,
// statement-at-cursor marker and an autocomplete popup. Text is UTF-8; offsets are byte offsets.
#include <string>
#include <vector>

#include "SqlText.h"
#include "imgui.h"

class Editor {
  public:
    bool findNext(const std::string &);
    void replaceAll(const std::string &, const std::string &);
    void goToLine(int);

    void setDialect(sqltext::Dialect mode) {
        dialect_ = mode;
        tokensVersion_ = -1;
    }

    void setText(const std::string &t);

    const std::string &text() const { return text_; }

    int version() const { return version_; }

    // `schema` feeds the autocomplete.
    void draw(const char *id, ImVec2 size, const sqltext::SchemaView &schema);

    std::string selection() const;
    std::vector<std::string> statementsForRun(bool script) const;
    void insertAtCursor(const std::string &s);

    void focus() {
        active_ = true;
        blinkReset_ = -1;
    } // safe before the ImGui context exists

    void schemaChanged() { retryAc_ = true; } // call when more column info became available

    int cursorLine() const;   // 1-based
    int cursorColumn() const; // 1-based, in characters

  private:
    struct Snap {
        std::string text;
        int cur, anchor;
    };

    // text model
    void ensureLines() const;
    void ensureTokens();
    int lineOf(int off) const;
    int lineStart(int line) const;
    int lineEnd(int line) const;
    int lineCount() const;
    int prevChar(int off) const;
    int nextChar(int off) const;
    int wordLeft(int off) const;
    int wordRight(int off) const;
    float xOf(int line, int off) const;
    int offsetAt(int line, float x) const;

    // editing
    void pushUndo(int kind);
    void replaceRange(int a, int b, const std::string &s, int kind);
    void deleteSelection();

    bool hasSel() const { return cur_ != anchor_; }

    void moveTo(int off, bool select);
    void indentLines(bool outdent);
    void toggleComment();
    void undo();
    void redo();

    // autocomplete
    void refreshCompletion(bool force);
    void acceptCompletion(int idx);
    int identPrefixLen() const;

    // input / drawing helpers
    void handleKeyboard(float pageLines);
    int offsetFromMouse(ImVec2 origin, float gutterW) const;

    sqltext::Dialect dialect_ = sqltext::Dialect::Generic;
    std::string text_;
    int cur_ = 0, anchor_ = 0, version_ = 0;

    mutable std::vector<int> lineStarts_;
    mutable int linesVersion_ = -1;
    std::vector<sqltext::Token> tokens_;
    int tokensVersion_ = -1;
    float maxLineW_ = 0;
    std::vector<sqltext::Statement> statements_;

    bool active_ = false, dragging_ = false, scrollToCursor_ = false;
    double blinkReset_ = 0, lastEditTime_ = 0;
    float wantX_ = -1, lineH_ = 14, charW_ = 7;
    int lastEditKind_ = 0;
    std::vector<Snap> undo_, redo_;

    // completion state
    bool retryAc_ = false;
    bool acOpen_ = false;
    int acSel_ = 0, acFirst_ = 0;
    sqltext::CompletionResult ac_;
    ImVec2 acRectMin_{0, 0}, acRectMax_{0, 0};
    const sqltext::SchemaView *schema_ = nullptr;
};
