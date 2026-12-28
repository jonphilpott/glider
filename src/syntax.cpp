// syntax.cpp - see syntax.hpp.
#include "syntax.hpp"

#include <algorithm>
#include <cstring>
#include <set>

#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "emacs.hpp"
#include "help.hpp"
#include "theme.hpp"

// -------------------------------------------------------------- reading ---

static bool ends_word(char c) { return std::strchr(" \t\r\n()[]\";", c) != nullptr; }  // also true for '\0'

static bool is_keyword(const std::string& word) {
    static const std::set<std::string> keywords = {
        "define", "define*", "define-syntax", "define-syntax-rule", "define-values", "define-record-type",
        "define-inlinable", "lambda", "lambda*", "case-lambda", "let", "let*", "letrec", "letrec*", "let-values",
        "let*-values", "receive", "if", "cond", "case", "when", "unless", "else", "=>", "and", "or", "begin", "do",
        "set!", "quote", "quasiquote", "match", "match-lambda", "match-let", "parameterize", "use-modules",
        "syntax-rules", "let-syntax", "delay", "catch"};
    return keywords.count(word) > 0;
}

// Go through the text once, from left to right, always knowing whether we're inside a
// comment, some text in quotes, or ordinary code. This doesn't understand Scheme; it
// just splits it into pieces, which is known as "lexing".
Syntax read_syntax(const std::string& s) {
    Syntax out;
    out.ink.assign(s.size(), Ink::Plain);
    out.partner.assign(s.size(), Syntax::not_a_bracket);
    auto paint = [&](size_t from, size_t to, Ink ink) {
        for (size_t i = from; i < to && i < s.size(); ++i) out.ink[i] = ink;
    };

    // Brackets still waiting for a partner, the most recent last. A closing bracket
    // always belongs to the most recent one, so a list used as a "stack" (last in,
    // first out) is all it takes to pair them up.
    std::vector<size_t> waiting;

    size_t i = 0;
    while (i < s.size()) {
        const size_t start = i;
        const char c = s[i], next = i + 1 < s.size() ? s[i + 1] : '\0';
        if (c == ';') {  // a comment, up to the end of the line
            while (i < s.size() && s[i] != '\n') ++i;
            paint(start, i, Ink::Comment);
        } else if (c == '#' && next == '|') {  // a comment over several lines: #| ... |#
            size_t end = s.find("|#", i + 2);
            if (end == std::string::npos) ++out.open;
            i = end == std::string::npos ? s.size() : end + 2;
            paint(start, i, Ink::Comment);
        } else if (c == '#' && next == ';') {  // #; hides just the next thing
            i += 2;
            paint(start, i, Ink::Comment);
        } else if (c == '#' && next == '\\') {  // a character: #\a, #\space, #\(
            i += 3;                             // at least one letter, whatever it is
            while (i < s.size() && !ends_word(s[i])) ++i;
            i = std::min(i, s.size());
            paint(start, i, Ink::Text);
        } else if (c == '"') {
            for (++i; i < s.size() && s[i] != '"'; ++i)
                if (s[i] == '\\') ++i;  // so that \" doesn't end it
            if (i >= s.size()) ++out.open;
            i = std::min(i + 1, s.size());
            paint(start, i, Ink::Text);
        } else if (c == '(' || c == '[') {
            out.ink[i] = Ink::Bracket;
            out.partner[i] = Syntax::alone;  // until we find it one
            waiting.push_back(i);
            ++i;
        } else if (c == ')' || c == ']') {
            out.ink[i] = Ink::Bracket;
            out.partner[i] = Syntax::alone;
            if (!waiting.empty() && s[waiting.back()] == (c == ')' ? '(' : '[')) {
                out.partner[i] = (int)waiting.back();
                out.partner[waiting.back()] = (int)i;
                waiting.pop_back();
            }
            ++i;
        } else if (ends_word(c)) {  // a space
            ++i;
        } else {
            while (i < s.size() && std::strchr("'`,@", s[i])) ++i;  // 'quoted things
            const size_t word = i;
            while (i < s.size() && !ends_word(s[i])) ++i;
            if (is_keyword(s.substr(word, i - word))) paint(word, i, Ink::Keyword);
        }
    }
    out.open += (int)waiting.size();
    return out;
}

int bracket_beside(const Syntax& syntax, const std::string& s, int cursor) {
    auto is = [&](int i, const char* kinds) {
        return i >= 0 && i < (int)s.size() && syntax.partner[i] != Syntax::not_a_bracket && std::strchr(kinds, s[i]);
    };
    // Where there are two to choose from, prefer the one whose contents are on the other
    // side of it: just after a ), or just before a (.
    if (is(cursor - 1, ")]")) return cursor - 1;
    if (is(cursor, "([")) return cursor;
    if (is(cursor - 1, "([")) return cursor - 1;
    if (is(cursor, ")]")) return cursor;
    return -1;
}

// --------------------------------------------------------------- drawing ---

// Call f(begin, end) for each line as it appears on the screen, after wrapping. This
// uses ImGui's own function in the same way its text field does, so that what we draw
// and where it puts the cursor always agree.
template <class F>
static void each_line(const std::string& text, float wrap, F f) {
    const char *at = text.data(), *end = at + text.size();
    while (at < end) {
        const char* stop = ImFontCalcWordWrapPositionEx(ImGui::GetFont(), ImGui::GetFontSize(), at, end, wrap,
                                                        ImDrawTextFlags_WrapKeepBlanks);
        f(at, stop);
        at = stop < end && *stop == '\n' ? stop + 1 : stop;
    }
}

static int count_lines(const std::string& text, float wrap) {
    int lines = 0;
    each_line(text, wrap, [&](const char*, const char*) { ++lines; });
    // A new line at the very end has nothing on it yet, but the cursor can go there.
    return text.empty() || text.back() == '\n' ? lines + 1 : lines;
}

// `cursor` is where the user is typing, or -1 if they aren't.
static void paint_scheme(ImDrawList* draw, ImVec2 at, const std::string& text, float wrap, int cursor) {
    const Syntax syntax = read_syntax(text);
    const int here = cursor < 0 ? -1 : bracket_beside(syntax, text, cursor);
    const int there = here < 0 ? -1 : syntax.partner[here];
    ImFont* font = ImGui::GetFont();
    ImFont* bold = fonts().mono_bold ? fonts().mono_bold : font;
    const float size = ImGui::GetFontSize();

    each_line(text, wrap, [&](const char* line, const char* stop) {
        float x = at.x;
        for (const char* p = line; p < stop;) {
            // 1. Gather a run of letters that look the same. Brackets go one at a time.
            const int i = (int)(p - text.data());
            const Ink ink = syntax.ink[i];
            const char* q = p + 1;
            if (ink != Ink::Bracket)
                while (q < stop && syntax.ink[q - text.data()] == ink) ++q;

            // 2. Choose how it looks. Widths always come from the ordinary font, since
            //    that's what ImGui goes by when placing the cursor.
            const float wide = font->CalcTextSizeA(size, FLT_MAX, 0, p, q).x;
            ImU32 colour = theme().ink;
            ImFont* with = font;
            if (ink == Ink::Keyword) with = bold;
            if (ink == Ink::Text) colour = theme().ink2;
            if (ink == Ink::Comment) colour = theme().ink3;
            if (ink == Ink::Bracket) {
                colour = theme().ink3;
                const ImVec2 low(x, at.y), high(x + wide, at.y + size);
                // One without a partner is a mistake, so it's drawn as white on black.
                // But while you're typing, a ( that isn't closed YET is quite normal.
                const bool alone = syntax.partner[i] == Syntax::alone;
                const bool closing = *p == ')' || *p == ']';
                if (alone && (closing || cursor < 0)) {
                    draw->AddRectFilled(low, high, theme().ink);
                    colour = theme().paper;
                } else if (i == here || i == there) {
                    draw->AddRectFilled(low, high, theme().line);
                    colour = theme().ink;
                    with = bold;
                }
            }
            draw->AddText(with, size, ImVec2(x, at.y), colour, p, q);
            x += wide;
            p = q;
        }
        at.y += size;
    });
}

// Which letter is under the mouse? -1 if none.
static int letter_under_mouse(ImVec2 at, const std::string& text, float wrap) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float size = ImGui::GetFontSize();
    int found = -1;
    each_line(text, wrap, [&](const char* line, const char* stop) {
        if (mouse.y >= at.y && mouse.y < at.y + size && mouse.x >= at.x) {
            // Add up the widths of the letters until they reach the mouse.
            float x = at.x;
            for (const char* p = line; p < stop && found < 0;) {
                const char* next = p + 1;
                while (next < stop && ((unsigned char)*next & 0xC0) == 0x80) ++next;  // the rest of a letter like é
                x += ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0, p, next).x;
                if (mouse.x < x) found = (int)(p - text.data());
                p = next;
            }
        }
        at.y += size;
    });
    return found;
}

// If the mouse is resting on a word of what was just drawn, explain it. But not if you're
// typing, as the mouse is often left lying on top of the very thing you're working on.
static double last_typed = 0;  // when any field was last edited
static void explain_under_mouse(ImVec2 at, const std::string& text, float wrap) {
    static double last_moved = 0;
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) last_moved = ImGui::GetTime();
    if (last_moved <= last_typed || ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_Stationary | ImGuiHoveredFlags_AllowWhenOverlappedByItem)) return;
    const int letter = letter_under_mouse(at, text, wrap);
    if (letter >= 0) help_mouse(text, read_syntax(text), letter);
}

void draw_scheme(const std::string& text, float width) {
    ImGui::PushFont(fonts().mono, 0);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, count_lines(text, width) * ImGui::GetFontSize()));
    // A long history is mostly off the top of the panel, so don't waste time on it.
    if (ImGui::IsItemVisible()) paint_scheme(ImGui::GetWindowDrawList(), at, text, width, -1);
    explain_under_mouse(at, text, width);
    ImGui::PopFont();
}

// --------------------------------------------------------------- editing ---

// ImGui wraps at the field's right edge, less the scrollbar (see edit_field), and leaves
// padding only on the left.
static float wrap_width(float width) { return width - ImGui::GetStyle().FramePadding.x - 1; }

float field_height(const std::string& text, float width, bool scheme) {
    if (scheme) ImGui::PushFont(fonts().mono, 0);
    float height = count_lines(text, wrap_width(width)) * ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2 + 1;
    if (scheme) ImGui::PopFont();
    return height;
}

// Pass everything on to the real callback, but note where the cursor is.
struct Watching {
    ImGuiInputTextCallback callback;
    void* user_data;
    int cursor = -1;
};
static int watch(ImGuiInputTextCallbackData* data) {
    auto& w = *static_cast<Watching*>(data->UserData);
    data->UserData = w.user_data;
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter && emacs_stray(data->EventChar)) return 1;
    if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways) emacs_change(data);
    int result = w.callback(data);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways) w.cursor = data->CursorPos;
    return result;
}

// Which line is the cursor on? Count them as they're shown, as a long one may be wrapped
// over several.
static int line_of(const std::string& text, float wrap, int cursor) {
    if (cursor >= (int)text.size()) return count_lines(text, wrap) - 1;
    int line = -1, on = 0;
    each_line(text, wrap, [&](const char* begin, const char*) {
        ++line;
        if (begin - text.data() <= cursor) on = line;
    });
    return on;
}

// Is an arrow key (or Ctrl+N or Ctrl+P) about to take the cursor out of this field? This must be asked before
// the field deals with the key itself, since by then the cursor will have moved.
static int going(const char* id, const std::string& text, float width) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiInputTextState* state = ImGui::GetInputTextState(ImGui::GetID(id));
    if (!state || ImGui::GetActiveID() != ImGui::GetID(id) || io.KeyShift || io.KeyAlt) return 0;
    if (emacs_selecting(ImGui::GetID(id))) return 0;  // a selection can't go beyond its cell
    const int arrow = ImGui::IsKeyPressed(ImGuiKey_DownArrow) - ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    if (arrow && io.KeyCtrl) return arrow;
    const int way = arrow ? arrow : emacs_line();
    if (!way) return 0;
    const int on = line_of(text, wrap_width(width), state->GetCursorPos());
    const int last = count_lines(text, wrap_width(width)) - 1;
    return (way < 0 && on == 0) || (way > 0 && on == last) ? way : 0;
}

// ImGui can edit text, but only draw it in one colour. So for Scheme we ask it to draw
// the text in an invisible one, leaving us just the cursor and the selection, and put
// our own letters in exactly the same places.
bool edit_field(const char* id, std::string& text, float width, float most, bool scheme,
                ImGuiInputTextCallback callback, void* user_data, int* leaving, float* cursor_y) {
    if (scheme) ImGui::PushFont(fonts().mono, 0);
    if (leaving) *leaving = going(id, text, width);
    // Left to itself, ImGui takes Escape to mean "undo everything since I clicked here".
    // Losing a page of writing to a stray key would be awful, so we get in first and stop
    // editing. The text is already safe, as it's updated with every key.
    if (ImGui::GetActiveID() == ImGui::GetID(id) && ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::ClearActiveID();
    emacs_before(ImGui::GetID(id), scheme, leaving && *leaving);
    const float height = std::min(most, field_height(text, width, scheme));
    // The field rarely needs to scroll, so take back the room ImGui leaves for a scrollbar.
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, scheme ? ImVec4(0, 0, 0, 0) : ImGui::GetStyle().Colors[ImGuiCol_Text]);
    Watching w{callback, user_data};
    // After Ctrl+Space, moving selects. For the ordinary arrow keys, that's what holding Shift
    // does, so for the moment, tell the field that it's held.
    ImGuiIO& io = ImGui::GetIO();
    const bool shift = io.KeyShift;
    if (emacs_selecting(ImGui::GetID(id)))
        for (ImGuiKey key : {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home,
                             ImGuiKey_End, ImGuiKey_PageUp, ImGuiKey_PageDown})
            if (ImGui::IsKeyPressed(key)) io.KeyShift = true;
    bool edited = ImGui::InputTextMultiline(id, &text, ImVec2(width, height),
                                            ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackAlways |
                                                ImGuiInputTextFlags_WordWrap,
                                            watch, &w);
    io.KeyShift = shift;
    emacs_after(ImGui::GetID(id), edited);
    ImGui::PopStyleColor();
    if (edited) last_typed = ImGui::GetTime();
    if (cursor_y && w.cursor >= 0)
        *cursor_y = line_of(text, wrap_width(width), w.cursor) * ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y;
    // The field is a small window inside ours, so ask that window where its text begins.
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (scheme && ImGui::IsItemVisible() && !window->DC.ChildWindows.empty()) {
        ImGuiWindow* field = window->DC.ChildWindows.back();
        const ImVec2 padding = ImGui::GetStyle().FramePadding, start = field->DC.CursorStartPos;
        const ImVec2 at(start.x + padding.x, start.y + padding.y);
        const ImRect& clip = field->InnerClipRect;
        float wrap = field->ContentRegionRect.Max.x - at.x - (field->ScrollbarY ? 0 : 1);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(clip.Min, clip.Max, true);
        const int cursor = ImGui::IsItemActive() ? w.cursor : -1;
        paint_scheme(draw, at, text, std::max(1.0f, wrap), cursor);
        draw->PopClipRect();
        if (cursor >= 0) help_typing(text, read_syntax(text), cursor);
        explain_under_mouse(at, text, std::max(1.0f, wrap));
    }
    ImGui::PopStyleVar();
    if (scheme) ImGui::PopFont();
    return edited;
}

// ImGui calls this while a field is being edited, which is the only time its contents can
// safely be altered. (The listener panel has a similar one, in listener.cpp.)
int typist(ImGuiInputTextCallbackData* data) {
    auto& e = *static_cast<Typist*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) {
        bool pressed = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (data->EventChar != '\n' || !pressed) return 0;  // pasted text goes straight in
        if (ImGui::GetIO().KeyShift) e.run = true;
        else e.enter = true;
        return 1;  // "ignore this character"
    }
    if (e.landing && *e.landing) {
        data->CursorPos = *e.landing == 2 ? data->BufTextLen : 0;
        data->SelectionStart = data->SelectionEnd = data->CursorPos;
        *e.landing = 0;
    }
    if (!e.paste.empty()) {
        const int at = data->CursorPos;
        const bool begins = at == 0 || data->Buf[at - 1] == '\n';
        data->InsertChars(at, ((begins ? "" : "\n") + e.paste + "\n").c_str());
        e.paste.clear();
    }
    if (e.enter) {
        e.enter = false;
        // Start the new line two spaces in for every bracket still open.
        int depth = e.scheme ? read_syntax(std::string(data->Buf, data->CursorPos)).open : 0;
        data->InsertChars(data->CursorPos, ("\n" + std::string(2 * depth, ' ')).c_str());
    }
    return 0;
}
