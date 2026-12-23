#include "Unicode.h"
#include "Editor.h"
#include "Theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "imgui_internal.h"

using sqltext::Tok;

static ImU32 colorFor(Tok t) {
    switch (t) {
    case Tok::Keyword:
        return ImGui::GetColorU32(ImGuiCol_TextLink);
    case Tok::Function:
        return lightTheme() ? IM_COL32(136, 73, 4, 255) : IM_COL32(222, 192, 115, 255);
    case Tok::String:
        return lightTheme() ? IM_COL32(20, 107, 50, 255) : IM_COL32(153, 217, 140, 255);
    case Tok::Number:
        return lightTheme() ? IM_COL32(135, 44, 153, 255) : IM_COL32(217, 153, 242, 255);
    case Tok::Comment:
        return lightTheme() ? IM_COL32(80, 105, 91, 255) : IM_COL32(115, 133, 122, 255);
    case Tok::QuotedIdent:
        return lightTheme() ? IM_COL32(0, 98, 115, 255) : IM_COL32(115, 217, 217, 255);
    case Tok::Delimiter:
    case Tok::Directive:
    case Tok::Punct:
        return lightTheme() ? IM_COL32(66, 77, 95, 255) : IM_COL32(179, 184, 191, 255);
    default:
        return lightTheme() ? IM_COL32(30, 39, 54, 255) : IM_COL32(219, 222, 227, 255);
    }
}

static bool isWordChar(unsigned char c) {
    return std::isalnum(c) || c == '_' || c >= 0x80;
}

// ---------------------------------------------------------------- text model

void Editor::setText(const std::string &t) {
    text_ = t;
    cur_ = anchor_ = 0;
    ++version_;
    undo_.clear();
    redo_.clear();
    acOpen_ = false;
    scrollToCursor_ = true;
}

void Editor::ensureLines() const {
    if (linesVersion_ == version_)
        return;
    lineStarts_.clear();
    lineStarts_.push_back(0);
    for (int i = 0; i < int(text_.size()); ++i)
        if (text_[i] == '\n')
            lineStarts_.push_back(i + 1);
    linesVersion_ = version_;
}

void Editor::ensureTokens() {
    if (tokensVersion_ == version_)
        return;
    ensureLines();
    tokens_ = sqltext::tokenize(text_, dialect_);
    statements_ = sqltext::splitStatements(text_, dialect_, tokens_);
    maxLineW_ = 0;
    for (int l = 0; l < lineCount(); ++l)
        maxLineW_ = std::max(maxLineW_,
                             ImGui::CalcTextSize(text_.data() + lineStart(l), text_.data() + lineEnd(l)).x);
    tokensVersion_ = version_;
}

int Editor::lineCount() const {
    ensureLines();
    return int(lineStarts_.size());
}

int Editor::lineOf(int off) const {
    ensureLines();
    return int(std::upper_bound(lineStarts_.begin(), lineStarts_.end(), off) - lineStarts_.begin()) - 1;
}

int Editor::lineStart(int line) const {
    ensureLines();
    return lineStarts_[std::clamp(line, 0, int(lineStarts_.size()) - 1)];
}

int Editor::lineEnd(int line) const {
    ensureLines();
    line = std::clamp(line, 0, int(lineStarts_.size()) - 1);
    return line + 1 < int(lineStarts_.size()) ? lineStarts_[line + 1] - 1 : int(text_.size());
}

int Editor::prevChar(int off) const {
    if (off <= 0)
        return 0;
    --off;
    while (off > 0 && (static_cast<unsigned char>(text_[off]) & 0xC0) == 0x80)
        --off;
    return off;
}

int Editor::nextChar(int off) const {
    const int n = int(text_.size());
    if (off >= n)
        return n;
    ++off;
    while (off < n && (static_cast<unsigned char>(text_[off]) & 0xC0) == 0x80)
        ++off;
    return off;
}

int Editor::wordLeft(int off) const {
    while (off > 0 && !isWordChar(text_[off - 1]))
        off = prevChar(off);
    while (off > 0 && isWordChar(text_[off - 1]))
        off = prevChar(off);
    return off;
}

int Editor::wordRight(int off) const {
    const int n = int(text_.size());
    while (off < n && !isWordChar(text_[off]))
        off = nextChar(off);
    while (off < n && isWordChar(text_[off]))
        off = nextChar(off);
    return off;
}

// CalcTextSize rounds each width up. Keep fractional advances across tokens and mouse hits.
static float textWidth(const char *first, const char *last) {
    return ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0, first, last).x;
}

float Editor::xOf(int line, int off) const {
    int ls = lineStart(line);
    if (off <= ls)
        return 0;
    return textWidth(text_.data() + ls, text_.data() + off);
}

int Editor::offsetAt(int line, float x) const {
    int ls = lineStart(line), le = lineEnd(line), p = ls;
    float acc = 0;
    while (p < le) {
        int np = nextChar(p);
        float w = textWidth(text_.data() + p, text_.data() + np);
        if (x < acc + w * 0.5f)
            break;
        acc += w;
        p = np;
    }
    return p;
}

int Editor::cursorLine() const {
    return lineOf(cur_) + 1;
}

int Editor::cursorColumn() const {
    int ls = lineStart(lineOf(cur_)), n = 0;
    for (int p = ls; p < cur_; p = nextChar(p))
        ++n;
    return n + 1;
}

std::string Editor::selection() const {
    if (!hasSel())
        return {};
    int a = std::min(cur_, anchor_), b = std::max(cur_, anchor_);
    return text_.substr(size_t(a), size_t(b - a));
}

std::vector<std::string> Editor::statementsForRun(bool script) const {
    if (hasSel())
        return sqltext::scriptText(selection(), dialect_);
    if (script)
        return sqltext::scriptText(text_, dialect_);
    std::vector<std::string> statements;
    if (auto part = sqltext::statementAt(text_, cur_, dialect_))
        statements.push_back(part->text(text_));
    return statements;
}

// ---------------------------------------------------------------- editing

void Editor::pushUndo(int kind) {
    const double now = ImGui::GetTime();
    const bool coalesce = kind == lastEditKind_ && kind != 3 && now - lastEditTime_ < 1.0 && !undo_.empty();
    if (!coalesce) {
        undo_.push_back({text_, cur_, anchor_});
        if (undo_.size() > 200)
            undo_.erase(undo_.begin());
    }
    redo_.clear();
    lastEditKind_ = kind;
    lastEditTime_ = now;
}

void Editor::replaceRange(int a, int b, const std::string &s, int kind) {
    pushUndo(kind);
    text_.replace(size_t(a), size_t(b - a), s);
    cur_ = anchor_ = a + int(s.size());
    ++version_;
    scrollToCursor_ = true;
    wantX_ = -1;
    blinkReset_ = ImGui::GetTime();
}

void Editor::deleteSelection() {
    if (!hasSel())
        return;
    replaceRange(std::min(cur_, anchor_), std::max(cur_, anchor_), "", 3);
}

void Editor::insertAtCursor(const std::string &s) {
    replaceRange(std::min(cur_, anchor_), std::max(cur_, anchor_), s, 3);
}

void Editor::moveTo(int off, bool select) {
    cur_ = std::clamp(off, 0, int(text_.size()));
    if (!select)
        anchor_ = cur_;
    scrollToCursor_ = true;
    blinkReset_ = ImGui::GetTime();
    acOpen_ = false;
    wantX_ = -1;
}

void Editor::undo() {
    if (undo_.empty())
        return;
    redo_.push_back({text_, cur_, anchor_});
    Snap s = std::move(undo_.back());
    undo_.pop_back();
    text_ = s.text;
    cur_ = s.cur;
    anchor_ = s.anchor;
    ++version_;
    scrollToCursor_ = true;
    acOpen_ = false;
    lastEditKind_ = 0;
}

void Editor::redo() {
    if (redo_.empty())
        return;
    undo_.push_back({text_, cur_, anchor_});
    Snap s = std::move(redo_.back());
    redo_.pop_back();
    text_ = s.text;
    cur_ = s.cur;
    anchor_ = s.anchor;
    ++version_;
    scrollToCursor_ = true;
    acOpen_ = false;
    lastEditKind_ = 0;
}

void Editor::indentLines(bool outdent) {
    int a = std::min(cur_, anchor_), b = std::max(cur_, anchor_);
    int l1 = lineOf(a), l2 = lineOf(b);
    if (l2 > l1 && b == lineStart(l2))
        --l2; // selection ends at the start of a line: exclude it
    pushUndo(3);
    for (int l = l2; l >= l1; --l) { // bottom-up keeps earlier line starts valid
        int ls = lineStart(l);
        if (!outdent) {
            if (lineEnd(l) == ls)
                continue; // leave blank lines alone
            text_.insert(size_t(ls), "    ");
            if (cur_ >= ls)
                cur_ += 4;
            if (anchor_ >= ls)
                anchor_ += 4;
        } else {
            int n = 0;
            while (n < 4 && ls + n < int(text_.size()) && text_[ls + n] == ' ')
                ++n;
            if (n == 0 && ls < int(text_.size()) && text_[ls] == '\t')
                n = 1;
            if (!n)
                continue;
            text_.erase(size_t(ls), size_t(n));
            if (cur_ > ls)
                cur_ -= std::min(n, cur_ - ls);
            if (anchor_ > ls)
                anchor_ -= std::min(n, anchor_ - ls);
        }
    }
    ++version_;
    scrollToCursor_ = true;
}

void Editor::toggleComment() {
    int a = std::min(cur_, anchor_), b = std::max(cur_, anchor_);
    int l1 = lineOf(a), l2 = lineOf(b);
    if (l2 > l1 && b == lineStart(l2))
        --l2;
    bool allCommented = true;
    int minIndent = 1 << 20;
    bool any = false;
    for (int l = l1; l <= l2; ++l) {
        int p = lineStart(l), e = lineEnd(l), ind = 0;
        while (p + ind < e && text_[p + ind] == ' ')
            ++ind;
        if (p + ind >= e)
            continue; // blank
        any = true;
        minIndent = std::min(minIndent, ind);
        if (text_.compare(size_t(p + ind), 2, "--") != 0)
            allCommented = false;
    }
    if (!any)
        return;
    pushUndo(3);
    for (int l = l2; l >= l1; --l) {
        int p = lineStart(l), e = lineEnd(l), ind = 0;
        while (p + ind < e && text_[p + ind] == ' ')
            ++ind;
        if (p + ind >= e)
            continue;
        if (allCommented) {
            int n = 2 + ((p + ind + 2 < e && text_[p + ind + 2] == ' ') ? 1 : 0);
            text_.erase(size_t(p + ind), size_t(n));
            if (cur_ > p + ind)
                cur_ -= std::min(n, cur_ - (p + ind));
            if (anchor_ > p + ind)
                anchor_ -= std::min(n, anchor_ - (p + ind));
        } else {
            int pos = p + minIndent;
            text_.insert(size_t(pos), "-- ");
            if (cur_ >= pos)
                cur_ += 3;
            if (anchor_ >= pos)
                anchor_ += 3;
        }
    }
    ++version_;
}

// ---------------------------------------------------------------- autocomplete

int Editor::identPrefixLen() const {
    int p = cur_;
    while (p > 0 && isWordChar(static_cast<unsigned char>(text_[p - 1])))
        --p;
    return cur_ - p;
}

void Editor::refreshCompletion(bool force) {
    if (!schema_) {
        acOpen_ = false;
        return;
    }
    ac_ = sqltext::complete(text_, cur_, *schema_, force);
    acOpen_ = !ac_.items.empty();
    acSel_ = 0;
    acFirst_ = 0;
}

void Editor::acceptCompletion(int idx) {
    if (idx < 0 || idx >= int(ac_.items.size()))
        return;
    const std::string item = ac_.items[size_t(idx)].text;
    replaceRange(ac_.replaceStart, cur_, item, 3);
    acOpen_ = false;
}

// ---------------------------------------------------------------- input

int Editor::offsetFromMouse(ImVec2 origin, float gutterW) const {
    ImVec2 m = ImGui::GetIO().MousePos;
    int line = std::clamp(int(std::floor((m.y - origin.y) / lineH_)), 0, lineCount() - 1);
    return offsetAt(line, std::max(0.0f, m.x - (origin.x + gutterW)));
}

void Editor::handleKeyboard(float pageLines) {
    ImGuiIO &io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl, shift = io.KeyShift, alt = io.KeyAlt;
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    bool typedIdent = false, handledByAc = false;

    // ---- autocomplete navigation takes precedence
    if (acOpen_) {
        const int n = int(ac_.items.size());
        if (pressed(ImGuiKey_DownArrow)) {
            acSel_ = (acSel_ + 1) % n;
            handledByAc = true;
        } else if (pressed(ImGuiKey_UpArrow)) {
            acSel_ = (acSel_ + n - 1) % n;
            handledByAc = true;
        } else if (pressed(ImGuiKey_PageDown)) {
            acSel_ = std::min(n - 1, acSel_ + 8);
            handledByAc = true;
        } else if (pressed(ImGuiKey_PageUp)) {
            acSel_ = std::max(0, acSel_ - 8);
            handledByAc = true;
        } else if ((pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) && !ctrl) {
            acceptCompletion(acSel_);
            handledByAc = true;
        } else if (pressed(ImGuiKey_Tab) && !shift) {
            acceptCompletion(acSel_);
            handledByAc = true;
        } else if (pressed(ImGuiKey_Escape)) {
            acOpen_ = false;
            handledByAc = true;
        }
    }

    // ---- typed characters
    if (!ctrl || alt) {
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
            unsigned int c = io.InputQueueCharacters[i];
            if (c < 32 || c == 127)
                continue;
            std::string s;
            unicode::append(s, c);
            replaceRange(std::min(cur_, anchor_), std::max(cur_, anchor_), s, 1);
            if (c < 128 && (isWordChar(static_cast<unsigned char>(c)) || c == '.'))
                typedIdent = true;
            else
                acOpen_ = false;
        }
    }
    if (handledByAc)
        goto done;

    // ---- shortcuts
    if (ctrl && pressed(ImGuiKey_A)) {
        anchor_ = 0;
        cur_ = int(text_.size());
        acOpen_ = false;
    } else if (ctrl && pressed(ImGuiKey_C)) {
        if (hasSel())
            ImGui::SetClipboardText(selection().c_str());
    } else if (ctrl && pressed(ImGuiKey_X)) {
        if (hasSel()) {
            ImGui::SetClipboardText(selection().c_str());
            deleteSelection();
        }
    } else if (ctrl && pressed(ImGuiKey_V)) {
        if (const char *clip = ImGui::GetClipboardText()) {
            std::string s;
            for (const char *p = clip; *p; ++p) {
                if (*p == '\r')
                    continue;
                if (*p == '\t')
                    s += "    ";
                else
                    s += *p;
            }
            if (!s.empty())
                replaceRange(std::min(cur_, anchor_), std::max(cur_, anchor_), s, 3);
        }
    } else if (ctrl && !shift && pressed(ImGuiKey_Z))
        undo();
    else if ((ctrl && pressed(ImGuiKey_Y)) || (ctrl && shift && pressed(ImGuiKey_Z)))
        redo();
    else if (ctrl && pressed(ImGuiKey_Slash))
        toggleComment();
    else if (ctrl && pressed(ImGuiKey_Space))
        refreshCompletion(true);
    else if (pressed(ImGuiKey_LeftArrow)) {
        if (hasSel() && !shift && !ctrl)
            moveTo(std::min(cur_, anchor_), false);
        else
            moveTo(ctrl ? wordLeft(cur_) : prevChar(cur_), shift);
    } else if (pressed(ImGuiKey_RightArrow)) {
        if (hasSel() && !shift && !ctrl)
            moveTo(std::max(cur_, anchor_), false);
        else
            moveTo(ctrl ? wordRight(cur_) : nextChar(cur_), shift);
    } else if (pressed(ImGuiKey_UpArrow) || pressed(ImGuiKey_DownArrow) || pressed(ImGuiKey_PageUp) ||
               pressed(ImGuiKey_PageDown)) {
        const bool up =
            ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) || ImGui::IsKeyPressed(ImGuiKey_PageUp, true);
        const bool page =
            ImGui::IsKeyPressed(ImGuiKey_PageUp, true) || ImGui::IsKeyPressed(ImGuiKey_PageDown, true);
        const int step = page ? std::max(1, int(pageLines) - 1) : 1;
        int line = lineOf(cur_);
        const float keepX = wantX_ >= 0 ? wantX_ : xOf(line, cur_);
        int target = std::clamp(line + (up ? -step : step), 0, lineCount() - 1);
        int off = (up && line == 0)                  ? 0
                  : (!up && line == lineCount() - 1) ? int(text_.size())
                                                     : offsetAt(target, keepX);
        moveTo(off, shift);
        wantX_ = keepX;
    } else if (pressed(ImGuiKey_Home))
        moveTo(ctrl ? 0 : lineStart(lineOf(cur_)), shift);
    else if (pressed(ImGuiKey_End))
        moveTo(ctrl ? int(text_.size()) : lineEnd(lineOf(cur_)), shift);
    else if ((pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) && !ctrl) {
        int ls = lineStart(lineOf(std::min(cur_, anchor_))), ind = 0;
        while (ls + ind < int(text_.size()) && text_[ls + ind] == ' ')
            ++ind;
        replaceRange(std::min(cur_, anchor_), std::max(cur_, anchor_), "\n" + std::string(size_t(ind), ' '),
                     3);
        acOpen_ = false;
    } else if (pressed(ImGuiKey_Backspace)) {
        if (hasSel())
            deleteSelection();
        else if (cur_ > 0)
            replaceRange(ctrl ? wordLeft(cur_) : prevChar(cur_), cur_, "", 2);
        if (acOpen_)
            refreshCompletion(false);
    } else if (pressed(ImGuiKey_Delete)) {
        if (hasSel())
            deleteSelection();
        else if (cur_ < int(text_.size()))
            replaceRange(cur_, ctrl ? wordRight(cur_) : nextChar(cur_), "", 2);
        acOpen_ = false;
    } else if (pressed(ImGuiKey_Tab)) {
        if (shift)
            indentLines(true);
        else if (hasSel() && lineOf(cur_) != lineOf(anchor_))
            indentLines(false);
        else
            replaceRange(std::min(cur_, anchor_), std::max(cur_, anchor_), "    ", 3);
        acOpen_ = false;
    } else if (pressed(ImGuiKey_Escape))
        acOpen_ = false;

    // auto-open completion while typing identifiers
    if (typedIdent) {
        const bool afterDot = cur_ > 0 && text_[cur_ - 1] == '.';
        if (afterDot || identPrefixLen() >= 2)
            refreshCompletion(false);
        else
            acOpen_ = false;
    }
done:;
}

// ---------------------------------------------------------------- draw

void Editor::draw(const char *id, ImVec2 size, const sqltext::SchemaView &schema) {
    schema_ = &schema;
    ImGuiIO &io = ImGui::GetIO();
    lineH_ = ImGui::GetTextLineHeight();
    charW_ = ImGui::CalcTextSize("M").x;
    if (blinkReset_ < 0)
        blinkReset_ = ImGui::GetTime();
    ensureTokens();

    ImGui::PushStyleColor(ImGuiCol_ChildBg,
                          lightTheme() ? ImVec4(1, 1, 1, 1) : ImVec4(0.085f, 0.095f, 0.115f, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(id, size, ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar();
    ImGuiWindow *win = ImGui::GetCurrentWindow();
    const ImRect inner = win->InnerRect;

    const float gutterW = ImGui::CalcTextSize(std::to_string(lineCount()).c_str()).x + 24;
    const ImVec2 origin = ImGui::GetCursorScreenPos(); // top-left of the scrolled content
    ImGui::Dummy(ImVec2(gutterW + maxLineW_ + 80, float(lineCount()) * lineH_ + 24));

    // ---- mouse
    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool overAc = acOpen_ && ImGui::IsMouseHoveringRect(acRectMin_, acRectMax_, false);
    const bool overText = ImGui::IsWindowHovered() && inner.Contains(io.MousePos) && !popupOpen && !overAc;
    if (overText)
        ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (ImGui::IsMouseClicked(0)) {
        dragging_ = false;
        if (overText) {
            active_ = true;
            acOpen_ = false;
            blinkReset_ = ImGui::GetTime();
            wantX_ = -1;
            int off = offsetFromMouse(origin, gutterW); // a click in the gutter lands at column 0
            if (io.MouseClickedCount[0] >= 3) {
                int l = lineOf(off);
                anchor_ = lineStart(l);
                cur_ = std::min(int(text_.size()), lineEnd(l) + 1);
            } else if (io.MouseClickedCount[0] == 2) {
                int a = off, b = off;
                while (a > 0 && isWordChar(static_cast<unsigned char>(text_[a - 1])))
                    --a;
                while (b < int(text_.size()) && isWordChar(static_cast<unsigned char>(text_[b])))
                    ++b;
                anchor_ = a;
                cur_ = b;
            } else {
                cur_ = off;
                if (!io.KeyShift)
                    anchor_ = off;
                dragging_ = true;
            }
        } else if (!overAc) {
            active_ = false;
            acOpen_ = false;
        }
    }
    if (dragging_) {
        if (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0)) {
            dragging_ = ImGui::IsMouseDown(0);
            cur_ = offsetFromMouse(origin, gutterW);
            scrollToCursor_ = true;
        } else
            dragging_ = false;
    }
    if (popupOpen)
        active_ = false;

    // ---- keyboard
    if (active_)
        handleKeyboard(inner.GetHeight() / lineH_);
    if (!active_)
        acOpen_ = false;
    cur_ = std::clamp(cur_, 0, int(text_.size()));
    anchor_ = std::clamp(anchor_, 0, int(text_.size()));
    ensureTokens();

    if (retryAc_) { // columns finished loading while the user was typing
        retryAc_ = false;
        if (active_ && !acOpen_ && cur_ > 0 && ImGui::GetTime() - lastEditTime_ < 3.0 &&
            (text_[cur_ - 1] == '.' || identPrefixLen() >= 2))
            refreshCompletion(false);
    }

    // ---- scroll into view
    const int curLine = lineOf(cur_);
    if (scrollToCursor_) {
        scrollToCursor_ = false;
        const float cy = float(curLine) * lineH_, sy = ImGui::GetScrollY(), vh = inner.GetHeight();
        if (cy < sy)
            ImGui::SetScrollY(cy);
        else if (cy + lineH_ > sy + vh)
            ImGui::SetScrollY(cy + lineH_ - vh);
        const float cx = xOf(curLine, cur_), sx = ImGui::GetScrollX(), vw = inner.GetWidth() - gutterW;
        if (cx < sx + 10)
            ImGui::SetScrollX(std::max(0.0f, cx - 40));
        else if (cx > sx + vw - 20)
            ImGui::SetScrollX(cx - vw + 40);
    }

    const auto statement = sqltext::statementAt(statements_, cur_);
    const int stmtL1 = statement ? lineOf(statement->start) : -1;
    const int stmtL2 = statement ? lineOf(statement->end) : -1;

    // ---- paint
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 textOrigin(origin.x + gutterW, origin.y);
    const int first = std::max(0, int(std::floor((inner.Min.y - origin.y) / lineH_)));
    const int last = std::min(lineCount() - 1, int(std::ceil((inner.Max.y - origin.y) / lineH_)));
    const int selA = std::min(cur_, anchor_), selB = std::max(cur_, anchor_);
    const ImU32 selCol = ImGui::GetColorU32(ImGuiCol_TextSelectedBg),
                curLineCol = lightTheme() ? IM_COL32(179, 0, 27, 15) : IM_COL32(255, 255, 255, 12);

    auto tokIt = std::lower_bound(tokens_.begin(), tokens_.end(), lineStart(first),
                                  [](const sqltext::Token &t, int off) { return t.end <= off; });
    for (int l = first; l <= last; ++l) {
        const int ls = lineStart(l), le = lineEnd(l);
        const float y = textOrigin.y + float(l) * lineH_;
        if (active_ && !hasSel() && l == curLine)
            dl->AddRectFilled(ImVec2(inner.Min.x, y), ImVec2(inner.Max.x, y + lineH_), curLineCol);
        if (selB > ls && selA <= le && hasSel()) { // selection rect (incl. the newline)
            float x1 = selA > ls ? xOf(l, selA) : 0;
            float x2 = selB <= le ? xOf(l, selB) : xOf(l, le) + charW_;
            dl->AddRectFilled(ImVec2(textOrigin.x + x1, y), ImVec2(textOrigin.x + x2, y + lineH_), selCol);
        }
        // coloured segments
        float x = textOrigin.x;
        int pos = ls;
        auto drawSeg = [&](int a, int b, ImU32 col) {
            if (b <= a)
                return;
            dl->AddText(ImVec2(x, y), col, text_.data() + a, text_.data() + b);
            x += textWidth(text_.data() + a, text_.data() + b);
        };
        while (tokIt != tokens_.end() && tokIt->end <= ls)
            ++tokIt;
        for (auto it = tokIt; it != tokens_.end() && it->start < le; ++it) {
            int s = std::max(it->start, ls), e = std::min(it->end, le);
            if (e <= s)
                continue;
            drawSeg(pos, s, colorFor(Tok::Normal));
            drawSeg(s, e, colorFor(it->type));
            pos = e;
        }
        drawSeg(pos, le, colorFor(Tok::Normal));
    }
    // cursor
    if (active_ && std::fmod(ImGui::GetTime() - blinkReset_, 1.06) < 0.6) {
        const float cx = textOrigin.x + xOf(curLine, cur_), cy = textOrigin.y + float(curLine) * lineH_;
        dl->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + 1.5f, cy + lineH_), ImGui::GetColorU32(ImGuiCol_Text));
    }
    // gutter (fixed to the left edge, painted over horizontally scrolled text)
    dl->AddRectFilled(ImVec2(inner.Min.x, inner.Min.y), ImVec2(inner.Min.x + gutterW, inner.Max.y),
                      lightTheme() ? IM_COL32(241, 244, 249, 255) : IM_COL32(24, 27, 33, 255));
    for (int l = first; l <= last; ++l) {
        const float y = textOrigin.y + float(l) * lineH_;
        const std::string num = std::to_string(l + 1);
        const float w = ImGui::CalcTextSize(num.c_str()).x;
        dl->AddText(ImVec2(inner.Min.x + gutterW - 12 - w, y),
                    l == curLine ? ImGui::GetColorU32(ImGuiCol_Text) : IM_COL32(100, 106, 118, 255),
                    num.c_str());
        if (l >= stmtL1 && l <= stmtL2 && stmtL1 >= 0)
            dl->AddRectFilled(ImVec2(inner.Min.x + gutterW - 5, y),
                              ImVec2(inner.Min.x + gutterW - 2, y + lineH_),
                              ImGui::GetColorU32(ImGuiCol_TextLink));
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // ---- autocomplete popup (a real ImGui window so clicks never fall through to widgets below)
    if (acOpen_ && active_) {
        const int n = int(ac_.items.size());
        constexpr int kVisible = 10;
        if (acSel_ < acFirst_)
            acFirst_ = acSel_;
        if (acSel_ >= acFirst_ + kVisible)
            acFirst_ = acSel_ - kVisible + 1;
        const ImVec2 acPos(textOrigin.x + xOf(lineOf(ac_.replaceStart), ac_.replaceStart),
                           textOrigin.y + float(curLine + 1) * lineH_);
        ImGui::SetNextWindowPos(acPos, ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 1));
        const ImGuiWindowFlags f = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse;
        int clicked = -1;
        if (ImGui::Begin("##ac_popup", nullptr, f)) {
            for (int i = acFirst_; i < std::min(n, acFirst_ + kVisible); ++i) {
                const auto &it = ac_.items[size_t(i)];
                ImGui::PushID(i);
                if (ImGui::Selectable("##it", i == acSel_, ImGuiSelectableFlags_SpanAvailWidth,
                                      ImVec2(330, 0)))
                    clicked = i;
                ImVec4 kc = ImGui::ColorConvertU32ToFloat4(colorFor(it.kind == 'c'   ? Tok::String
                                                                    : it.kind == 't' ? Tok::Keyword
                                                                    : it.kind == 'f' ? Tok::Function
                                                                                     : Tok::Punct));
                ImGui::SameLine(6);
                ImGui::TextColored(kc, "%c", it.kind);
                ImGui::SameLine(26);
                ImGui::TextUnformatted(it.text.c_str());
                ImGui::SameLine(200);
                ImGui::TextDisabled("%s", it.detail.c_str());
                ImGui::PopID();
            }
            if (n > kVisible)
                ImGui::TextDisabled("  %d/%d  (Up/Down, Tab/Enter, Esc)", acSel_ + 1, n);
            acRectMin_ = ImGui::GetWindowPos();
            acRectMax_ =
                ImVec2(acRectMin_.x + ImGui::GetWindowWidth(), acRectMin_.y + ImGui::GetWindowHeight());
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        if (clicked >= 0) {
            acceptCompletion(clicked);
            active_ = true;
        }
    }
}

bool Editor::findNext(const std::string &needle) {
    if (needle.empty())
        return false;
    auto idx = text_.find(needle, std::max(cur_, anchor_));
    if (idx == std::string::npos)
        idx = text_.find(needle);
    if (idx == std::string::npos)
        return false;
    anchor_ = int(idx);
    cur_ = int(idx + needle.size());
    scrollToCursor_ = true;
    acOpen_ = false;
    return true;
}

void Editor::replaceAll(const std::string &from, const std::string &to) {
    if (from.empty())
        return;
    std::string result;
    size_t last = 0;
    for (size_t p = 0; (p = text_.find(from, last)) != std::string::npos;) {
        result.append(text_, last, p - last);
        result += to;
        last = p + from.size();
    }
    if (last) {
        result.append(text_, last);
        replaceRange(0, int(text_.size()), result, 3);
        acOpen_ = false;
    }
}

void Editor::goToLine(int line) {
    moveTo(lineStart(std::clamp(line, 1, lineCount()) - 1), false);
}
