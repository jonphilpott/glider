// emacs.cpp - see emacs.hpp.
#include "emacs.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

#include "images.hpp"
#include "imgui_internal.h"
#include "syntax.hpp"

// ------------------------------------------------------- finding the way ---

// Letters like é take several bytes, all of them 128 or more, and those count as part of a
// word. So this works a byte at a time without ever stopping in the middle of a letter.
static bool in_word(char c) { return std::isalnum((unsigned char)c) || (unsigned char)c >= 128; }

int word_after(const std::string& s, int at) {
    const int size = (int)s.size();
    while (at < size && !in_word(s[at])) ++at;
    while (at < size && in_word(s[at])) ++at;
    return at;
}

int word_before(const std::string& s, int at) {
    while (at > 0 && !in_word(s[at - 1])) --at;
    while (at > 0 && in_word(s[at - 1])) --at;
    return at;
}

namespace {

// Scheme cut into pieces: each bracket, name, number and "piece of text", but not the spaces
// and comments between them.
struct Piece {
    int start;    // including anything stuck on the front, like the ' of '(a b)
    int body;     // where the bracket itself is, say
    int end;
    int partner;  // for a bracket, as in Syntax
};

std::vector<Piece> pieces(const std::string& s, const Syntax& syntax) {
    std::vector<Piece> out;
    const int size = (int)s.size();
    auto ends = [&](int i) { return i >= size || std::strchr(" \t\r\n()[]\";", s[i]) || syntax.ink[i] == Ink::Comment; };
    for (int i = 0; i < size;) {
        // 1. Skip what's in between.
        if (syntax.ink[i] == Ink::Comment || std::strchr(" \t\r\n", s[i])) {
            ++i;
            continue;
        }
        // 2. Whatever is stuck on the front: ' ` , @ and the # of #(1 2 3).
        const int start = i;
        while (i < size && std::strchr("'`,@", s[i])) ++i;
        if (i + 1 < size && s[i] == '#' && s[i + 1] == '(') ++i;
        const int body = i;
        // 3. The thing itself.
        int partner = Syntax::not_a_bracket;
        if (i < size && s[i] == '"') {
            for (++i; i < size && s[i] != '"'; ++i)
                if (s[i] == '\\') ++i;
            i = std::min(i + 1, size);
        } else if (i < size && syntax.partner[i] != Syntax::not_a_bracket) {
            partner = syntax.partner[i++];
        } else {
            if (i + 2 < size && s[i] == '#' && s[i + 1] == '\\') i += 3;  // #\( is a letter, not a bracket
            while (!ends(i)) ++i;
            // Never stand still, or we'd be here for ever.
            if (i == start) ++i;
        }
        out.push_back({start, body, i, partner});
    }
    return out;
}

}  // namespace

int expression_after(const std::string& s, int at) {
    for (const Piece& p : pieces(s, read_syntax(s))) {
        if (p.end <= at) continue;
        if (p.partner == Syntax::not_a_bracket) return p.end;
        // An opening bracket's partner is further on. At a closing one there's nothing more
        // inside these brackets, so stay put. The same goes for one that has no partner.
        return p.partner > p.body ? p.partner + 1 : at;
    }
    return (int)s.size();
}

int expression_before(const std::string& s, int at) {
    const std::vector<Piece> all = pieces(s, read_syntax(s));
    for (size_t i = all.size(); i-- > 0;) {
        const Piece& p = all[i];
        if (p.start >= at) continue;
        if (p.partner == Syntax::not_a_bracket) return p.start;
        if (p.partner < 0 || p.partner > p.body) return at;
        for (const Piece& other : all)
            if (other.body == p.partner) return other.start;
    }
    return 0;
}

// -------------------------------------------------- cutting and yanking ---

// Everything cut lately, the newest last. Emacs calls it the "kill ring", because Alt+Y goes
// through it and round to the start again. The newest is also on the desktop's clipboard, so
// other programs can paste it.
static std::vector<std::string> ring;
static const size_t ring_size = 60;

static std::string clipboard() {
    const char* words = ImGui::GetClipboardText();
    std::string out;
    // Leave out anything a text field couldn't show, such as the \r in text from Windows.
    for (const char* c = words ? words : ""; *c; ++c) {
        if (*c == '\t') out += "  ";
        else if (*c == '\n' || (unsigned char)*c >= 32) out += *c;
    }
    return out;
}

static void add_to_ring(const std::string& words) {
    if (words.empty() || (!ring.empty() && ring.back() == words)) return;
    ring.push_back(words);
    if (ring.size() > ring_size) ring.erase(ring.begin());
}

// ----------------------------------------------------------------- keys ---

// ImGui's names for these are hidden inside imgui_widgets.cpp, so here are the few we need.
// If an update ever changes them, the tests will notice.
static const int field_up = 0x200002, field_down = 0x200003, field_undo = 0x20000A, with_shift = 0x400000;

namespace {
enum class Did { Nothing, Cut, Yank };

// Only one field can be written in at a time, so there's only one of these.
struct State {
    ImGuiID field = 0;
    bool selecting = false;  // since Ctrl+Space
    // What the last key did. Several cuts in a row make one long piece, and Alt+Y only means
    // something straight after Ctrl+Y.
    Did last = Did::Nothing;
    bool acted = false;      // was there one of our keys this time?
    int cursor = 0;          // where it was left
    // A change to make: replace what's between these two with `words`.
    bool change = false;
    int from = 0, to = 0;
    std::string words;
    // What Ctrl+Y put in, and which piece of the ring it was.
    int yank_from = 0, yank_to = 0;
    size_t yanked = 0;
} now;

int last_written = -1000;  // which frame
}  // namespace

static bool pressed(ImGuiKeyChord mods, ImGuiKey key) {
    return ImGui::GetIO().KeyMods == mods && ImGui::IsKeyPressed(key);
}

int emacs_line() { return pressed(emacs_ctrl(), ImGuiKey_N) - pressed(emacs_ctrl(), ImGuiKey_P); }
bool emacs_selecting(ImGuiID field) { return now.selecting && now.field == field; }

// Not just "is a field active?". Ctrl+N at the end of a cell leads into the next one, and for a
// moment in between, neither is. A second quick Ctrl+N mustn't start a new document.
bool emacs_writing() { return ImGui::GetFrameCount() - last_written <= 10; }

bool emacs_stray(unsigned int letter) {
    // On a Mac, Option changes what a key types: Option+F is a "florin" sign rather than f.
    // These are what our Option keys produce (US and UK layouts): f b d y w < > and space.
    if (ImGui::GetIO().ConfigMacOSXBehaviors && ImGui::GetIO().KeyAlt)
        for (unsigned int typed : {0x192, 0x222B, 0x2202, 0xA5, 0x2211, 0xAF, 0x2D8, 0xA0})
            if (letter == typed) return true;
    // Only plain letters, as on many keyboards Alt Gr is how you type things like @ and é.
    return ImGui::GetIO().KeyAlt && letter < 128 && (std::isalpha((int)letter) || std::strchr(" <>", (int)letter));
}

void emacs_before(ImGuiID field, bool scheme, bool leaving) {
    ImGuiInputTextState* state = ImGui::GetInputTextState(field);
    const bool active = state && ImGui::GetActiveID() == field;
    if (!active) {
        if (now.field != field) return;
        // It was just left. If that was on purpose, Glider's own keys work again at once.
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) last_written = -1000;
        now = State{};
        return;
    }
    if (now.field != field) {
        now = State{};
        now.field = field;
        now.cursor = state->GetCursorPos();
    }
    last_written = ImGui::GetFrameCount();
    now.acted = now.change = false;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) now.selecting = false;

    // The field has its own ideas about these two (select everything, and redo). ImGui gives
    // each shortcut to whoever asks most insistently, so ask on behalf of nobody in particular.
    const ImGuiInputFlags insist = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverActive;
    for (ImGuiKey key : {ImGuiKey_A, ImGuiKey_Y}) ImGui::SetShortcutRouting(emacs_ctrl() | key, insist, ImHashStr("emacs"));

    const std::string text(state->GetText(), state->TextLen);
    const int size = (int)text.size(), at = state->GetCursorPos();
    // With nothing selected, ImGui leaves old numbers in there, so go by the cursor instead.
    const bool some = state->HasSelection();
    const int low = some ? std::min(state->GetSelectionStart(), state->GetSelectionEnd()) : at;
    const int high = some ? std::max(state->GetSelectionStart(), state->GetSelectionEnd()) : at;
    const ImGuiKeyChord ctrl = emacs_ctrl(), alt = ImGuiMod_Alt, both = ctrl | alt;

    // --- What the keys can do ---
    auto acted = [&](Did what = Did::Nothing) {
        now.acted = true;
        now.last = what;
        state->CursorFollow = true;  // scroll to it
        state->CursorAnimReset();    // and don't blink just yet
    };
    // Move the cursor, taking the end of the selection along if we're selecting.
    auto go = [&](int to) {
        const int anchor = now.selecting ? state->GetSelectionStart() : to;
        // Up and down try to stay in the same column. This is how to make the field forget
        // which one that was, now that we've moved.
        state->SelectAll();
        state->SetSelection(anchor, to);
        acted();
    };
    auto replace = [&](int from, int to, const std::string& words) {
        now.change = true;
        now.from = from;
        now.to = to;
        now.words = words;
        now.selecting = false;
    };
    auto remember = [&](int from, int to) {
        const std::string words = text.substr(from, to - from);
        if (now.last == Did::Cut && !ring.empty()) {
            // Straight after another cut, so join them up, in the order they were in the text.
            ring.back() = to <= at && from < at ? words + ring.back() : ring.back() + words;
        } else {
            add_to_ring(clipboard());  // something copied elsewhere shouldn't be lost
            add_to_ring(words);
        }
        ImGui::SetClipboardText(ring.back().c_str());
    };
    auto cut = [&](int from, int to) {
        if (from == to) return;
        remember(from, to);
        replace(from, to, "");
        acted(Did::Cut);
    };
    auto yank = [&](int from, int to, size_t which) {
        replace(from, to, ring[which]);
        now.yanked = which;
        now.yank_from = from;
        now.yank_to = from + (int)ring[which].size();
        acted(Did::Yank);
    };
    // The ends of the line, going by real new lines rather than where a long one is wrapped.
    auto line_start = [&] {
        const size_t n = at ? text.rfind('\n', at - 1) : std::string::npos;
        return n == std::string::npos ? 0 : (int)n + 1;
    };
    auto line_end = [&] {
        const size_t n = text.find('\n', at);
        return n == std::string::npos ? size : (int)n;
    };
    // One letter along, which may be several bytes: all but the first look like 10xxxxxx.
    auto inside_letter = [&](int i) { return i > 0 && i < size && ((unsigned char)text[i] & 0xC0) == 0x80; };
    auto letter_after = [&] {
        int i = std::min(at + 1, size);
        while (inside_letter(i)) ++i;
        return i;
    };
    auto letter_before = [&] {
        int i = std::max(at - 1, 0);
        while (inside_letter(i)) --i;
        return i;
    };
    // Prose has apostrophes and stray quotes, which mean nothing as Scheme. So there, whole
    // expressions are just words.
    auto next_expression = [&](int from) { return scheme ? expression_after(text, from) : word_after(text, from); };

    // --- 1. Moving ---
    if (pressed(ctrl, ImGuiKey_A)) go(line_start());
    else if (pressed(ctrl, ImGuiKey_E)) go(line_end());
    else if (pressed(ctrl, ImGuiKey_F)) go(letter_after());
    else if (pressed(ctrl, ImGuiKey_B)) go(letter_before());
    else if (pressed(alt, ImGuiKey_F)) go(word_after(text, at));
    else if (pressed(alt, ImGuiKey_B)) go(word_before(text, at));
    else if (pressed(alt | ImGuiMod_Shift, ImGuiKey_Comma)) go(0);       // that is, <
    else if (pressed(alt | ImGuiMod_Shift, ImGuiKey_Period)) go(size);  // and >
    else if (pressed(both, ImGuiKey_F)) go(next_expression(at));
    else if (pressed(both, ImGuiKey_B)) go(scheme ? expression_before(text, at) : word_before(text, at));
    else if (const int way = emacs_line()) {
        if (!leaving) {
            // The field already knows how to do this, with long lines wrapped and all.
            if (!now.selecting) state->ClearSelection();
            state->OnKeyPressed((way > 0 ? field_down : field_up) | (now.selecting ? with_shift : 0));
            acted();
        }
    }
    // --- 2. Selecting ---
    else if (pressed(ctrl, ImGuiKey_Space)) {
        now.selecting = true;
        state->ClearSelection();
        acted();
    } else if (pressed(both, ImGuiKey_Space)) {
        // Again and again takes in one more each time.
        state->SetSelection(low, next_expression(high));
        now.selecting = true;
        acted();
    } else if (pressed(ctrl, ImGuiKey_G)) {
        now.selecting = false;
        state->ClearSelection();
        acted();
    } else if (pressed(alt, ImGuiKey_W)) {
        if (some) {
            now.last = Did::Nothing;
            remember(low, high);
        }
        now.selecting = false;
        state->ClearSelection();
        acted();
    }
    // --- 3. Cutting ---
    else if (pressed(ctrl, ImGuiKey_W)) cut(low, high);
    else if (pressed(ctrl, ImGuiKey_K)) cut(at, line_end() > at ? line_end() : std::min(at + 1, size));  // or the new line itself
    else if (pressed(alt, ImGuiKey_D)) cut(at, word_after(text, at));
    else if (pressed(both, ImGuiKey_K)) cut(at, next_expression(at));
    else if (pressed(alt, ImGuiKey_Backspace)) {
        // The field will see Backspace too, and we can't stop it. But it deletes whatever is
        // selected, so all we have to do is select the right thing.
        const int from = word_before(text, at);
        if (from != at) remember(from, at);
        state->SetSelection(from, at);
        now.selecting = false;
        acted(Did::Cut);
    } else if (pressed(ctrl, ImGuiKey_D)) {
        replace(low, some ? high : letter_after(), "");
        acted();
    }
    // --- 4. Putting it back ---
    else if (pressed(ctrl, ImGuiKey_Y)) {
        const std::string copied = clipboard();
        // An image was copied since. In a notebook, that's pasted instead: see pasted_image().
        const bool image = copied.empty() && desktop.copied_png && !desktop.copied_png().empty();
        add_to_ring(copied);
        if (!ring.empty() && !image) yank(low, high, ring.size() - 1);
    } else if (pressed(alt, ImGuiKey_Y)) {
        if (now.last == Did::Yank && now.yank_to <= size) yank(now.yank_from, now.yank_to, (now.yanked + ring.size() - 1) % ring.size());
    } else if (pressed(ctrl, ImGuiKey_Slash)) {
        now.selecting = false;
        state->OnKeyPressed(field_undo);
        state->ClearSelection();
        acted();
    }
}

void emacs_change(ImGuiInputTextCallbackData* data) {
    if (!now.change || data->ID != now.field) return;
    now.change = false;
    const int from = std::min(now.from, data->BufTextLen), to = std::min(now.to, data->BufTextLen);
    if (to > from) data->DeleteChars(from, to - from);
    if (!now.words.empty()) data->InsertChars(from, now.words.c_str());
    data->CursorPos = from + (int)now.words.size();
    data->SelectionStart = data->SelectionEnd = data->CursorPos;
}

void emacs_after(ImGuiID field, bool edited) {
    ImGuiInputTextState* state = ImGui::GetInputTextState(field);
    if (!state || now.field != field) return;
    // Anything else you do, such as typing or pressing an arrow, ends a run of cuts.
    if (!now.acted && (edited || state->GetCursorPos() != now.cursor)) now.last = Did::Nothing;
    if (edited) now.selecting = false;
    now.cursor = state->GetCursorPos();
}
