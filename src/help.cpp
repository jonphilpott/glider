// help.cpp - see help.hpp.
#include "help.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "box.hpp"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "markdown.hpp"
#include "theme.hpp"

namespace {

// ----------------------------------------------------------- looking up ---

struct Meaning {
    std::string example, words;
    bool known() const { return !example.empty(); }
};

const Kept* names = nullptr;   // the page's own names, or nullptr. Only used while it's being drawn
SCM names_of = SCM_BOOL_F;     // the page that `remembered` is about (only compared, never used)
std::map<std::string, Meaning> remembered;
double forget_at = 0;

// This is asked many times a second about the same few words, so remember the answers for a
// moment. Not for longer, as a slider may have moved or a function been changed.
const Meaning& meaning(const std::string& name, bool quoted) {
    const SCM page = names && *names ? names->get() : SCM_BOOL_F;
    const double now = ImGui::GetTime();
    if (!scm_is_eq(page, names_of) || now > forget_at) {
        remembered.clear();
        names_of = page;
        forget_at = now + 0.5;
    }
    const std::string key = (quoted ? "'" : "") + name;
    auto it = remembered.find(key);
    if (it != remembered.end()) return it->second;

    static SCM explain = listener_procedure("glider-explain");
    Meaning m;
    TimeLimit limit(run_limit);
    SCM found = scm_call_3(explain, page, to_scheme_text(name), scm_from_bool(quoted));
    if (scm_is_pair(found) && scm_is_string(scm_car(found)))
        m = {from_scheme_text(scm_car(found)), from_scheme_text(scm_cdr(found))};
    return remembered[key] = m;
}

// ------------------------------------------------------------- the state ---

Meaning typing;          // the call that the cursor is in
int typing_input = -1;   // and which of its inputs
std::string typing_name;
Meaning pointing;        // the word under the mouse
std::string pointing_name;

struct Entry {
    std::string name, example, words, details;  // `details` lines up in columns
};
struct Subject {
    std::string name, kind;  // kind: "Guides", "Things to call" or "Boxes"
    std::string guide;       // some Markdown, if it's a guide
    std::vector<Entry> entries;
};
bool open = false, fresh = false;
std::string search;
std::vector<Subject> subjects;
size_t chosen = 0;

bool ends_word(char c) { return std::strchr(" \t\r\n()[]\";", c) != nullptr; }
bool is_quote(char c) { return c && std::strchr("'`,@", c) != nullptr; }

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

}  // namespace

// ------------------------------------------------------ reading the code ---

std::vector<Call> calls_around(const std::string& s, const Syntax& syntax, int cursor) {
    std::vector<Call> calls;
    cursor = std::clamp(cursor, 0, (int)s.size());

    // 1. Find the brackets we're inside, going backwards. A complete (...) on the way is
    //    skipped in one jump, thanks to `partner`.
    struct Inside {
        int bracket, item;  // where it opens, and which thing in it we're at
        std::string head;   // the first thing in it, if that's a plain word
    };
    std::vector<Inside> around;
    for (int i = cursor - 1; i >= 0; --i) {
        if (syntax.ink[i] != Ink::Bracket) continue;
        if (s[i] == ')' || s[i] == ']') {
            if (syntax.partner[i] >= 0) i = syntax.partner[i];
            continue;
        }
        // 2. Count the things between that bracket and us. The cursor is AT a thing if it's
        //    touching it, and otherwise at the one about to be typed.
        Inside in{i, -1, ""};
        for (int k = i + 1; k <= cursor;) {
            while (k < cursor && (std::isspace((unsigned char)s[k]) || syntax.ink[k] == Ink::Comment)) ++k;
            ++in.item;
            if (k >= cursor) break;
            const int start = k;
            while (k < (int)s.size() && is_quote(s[k])) ++k;
            if (k < (int)s.size() && syntax.ink[k] == Ink::Bracket) {
                if (syntax.partner[k] < 0) break;  // not closed, so we're inside it
                k = syntax.partner[k] + 1;
            } else if (k < (int)s.size() && syntax.ink[k] == Ink::Text) {
                while (k < (int)s.size() && syntax.ink[k] == Ink::Text) ++k;
            } else {
                while (k < (int)s.size() && !ends_word(s[k])) ++k;
                if (in.item == 0) in.head = s.substr(start, k - start);
            }
            if (k >= cursor) break;
        }
        around.push_back(in);
    }

    // 3. Keep the ones that are calls. These aren't:
    for (size_t n = 0; n < around.size(); ++n) {
        const Inside& in = around[n];
        // - '(1 2 3), and everything inside it
        if (in.bracket > 0 && (s[in.bracket - 1] == '\'' || s[in.bracket - 1] == '`')) {
            calls.clear();
            continue;
        }
        const std::string outer = n + 1 < around.size() ? around[n + 1].head : "";
        const int place = n + 1 < around.size() ? around[n + 1].item : -1;
        // - the inputs in (lambda (a b) ...) and (define (f a b) ...)
        if (place == 1 && (outer.rfind("lambda", 0) == 0 || outer.rfind("define", 0) == 0)) continue;
        // - (a 1) in (let ((a 1)) ...). There may be a name first: (let loop ((a 1)) ...)
        if (n + 2 < around.size() && outer.empty()) {
            const Inside& two = around[n + 2];
            if ((two.head.rfind("let", 0) == 0 || two.head == "do") && (two.item == 1 || two.item == 2)) continue;
        }
        if (!in.head.empty() && !is_quote(in.head[0])) calls.push_back({in.head, in.item - 1});
    }
    return calls;
}

std::pair<int, int> input_in(const std::string& e, int n) {
    if (n < 0 || e.empty() || e[0] != '(') return {0, 0};
    // 1. Split the example into its inputs. A [ only says that something is optional, but
    //    (a b), 'a and #:edge value each count as one.
    std::vector<std::pair<int, int>> inputs;
    bool repeats = false;
    int i = 1;
    while (i < (int)e.size() && !ends_word(e[i])) ++i;  // the name of the thing itself
    while (i < (int)e.size() && e[i] != ')') {
        if (e[i] == ' ' || e[i] == '[' || e[i] == ']') {
            ++i;
            continue;
        }
        const int start = i;
        const bool keyword = e.compare(i, 2, "#:") == 0;
        while (i < (int)e.size() && is_quote(e[i])) ++i;
        int depth = 0;
        for (; i < (int)e.size(); ++i) {
            if (e[i] == '(') ++depth;
            if (e[i] == ')' && depth-- == 0) break;
            if (depth == 0 && (e[i] == ']' || (e[i] == ' ' && !keyword))) break;
        }
        if (e.compare(start, i - start, "...") == 0) repeats = true;
        else if (!keyword) inputs.push_back({start, i});  // these can come in any order, so don't guess
    }
    if (n < (int)inputs.size()) return inputs[n];
    return repeats && !inputs.empty() ? inputs.back() : std::pair<int, int>{0, 0};
}

void help_names(const Kept* session) { names = session; }

void help_typing(const std::string& text, const Syntax& syntax, int cursor) {
    // In the middle of a comment or some words, there's nothing to say.
    if (cursor > 0 && cursor < (int)text.size() && syntax.ink[cursor] == syntax.ink[cursor - 1] &&
        (syntax.ink[cursor] == Ink::Comment || syntax.ink[cursor] == Ink::Text))
        return;
    // The innermost call that we know about. It's not always the innermost of all: halfway
    // through typing a name, say.
    for (const Call& c : calls_around(text, syntax, cursor)) {
        const Meaning& m = meaning(c.name, false);
        if (!m.known()) continue;
        typing = m;
        typing_name = c.name;
        typing_input = c.input;
        return;
    }
}

void help_mouse(const std::string& s, const Syntax& syntax, int letter) {
    if (letter < 0 || letter >= (int)s.size() || ends_word(s[letter])) return;
    if (syntax.ink[letter] != Ink::Plain && syntax.ink[letter] != Ink::Keyword) return;
    int from = letter, to = letter;
    while (from > 0 && !ends_word(s[from - 1])) --from;
    while (to < (int)s.size() && !ends_word(s[to])) ++to;
    const bool quoted = s[from] == '\'';
    while (from < to && is_quote(s[from])) ++from;
    const std::string word = s.substr(from, to - from);
    if (word.empty()) return;
    const Meaning& m = meaning(word, quoted);
    if (!m.known()) return;
    pointing = m;
    pointing_name = word;
}

// --------------------------------------------------------------- drawing ---

void begin_help() {
    typing = pointing = Meaning{};
    typing_name.clear();
    pointing_name.clear();
    names = nullptr;
}

void draw_help_line(float width) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float s = ui_scale(), size = ImGui::GetFontSize();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // Its room is kept even when there's nothing to say, or the page would jump up and down as
    // you click in and out of cells.
    ImGui::Dummy(ImVec2(width, size + 8 * s));
    if (!typing.known()) return;
    draw->AddLine(at, ImVec2(at.x + width, at.y), theme().line);
    ImVec2 pen(at.x + 4 * s, at.y + 5 * s);
    draw->PushClipRect(at, ImVec2(at.x + width, at.y + size + 10 * s), true);
    auto write = [&](ImFont* font, ImU32 colour, const std::string& words) {
        if (!font) font = ImGui::GetFont();
        draw->AddText(font, size, pen, colour, words.data(), words.data() + words.size());
        pen.x += font->CalcTextSizeA(size, FLT_MAX, 0, words.data(), words.data() + words.size()).x;
    };
    // How to call it, with the input you're on in bold, and then what it does.
    const auto [from, to] = input_in(typing.example, typing_input);
    write(fonts().mono, theme().ink, typing.example.substr(0, from));
    write(fonts().mono_bold, theme().ink, typing.example.substr(from, to - from));
    write(fonts().mono, theme().ink, typing.example.substr(to));
    pen.x += 16 * s;
    std::string words = typing.words.substr(0, typing.words.find(". "));
    std::replace(words.begin(), words.end(), '\n', ' ');
    write(fonts().sans, theme().ink3, words);
    draw->PopClipRect();
}

void draw_help_tip() {
    if (!pointing.known()) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(420 * ui_scale());
    ImGui::PushFont(fonts().mono_bold, 0);
    ImGui::TextUnformatted(pointing.example.c_str());
    ImGui::PopFont();
    if (!pointing.words.empty()) ImGui::TextUnformatted(pointing.words.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// ------------------------------------------------------------ the window ---

// Gather everything there is. Done each time the window opens, as the library may have changed.
static void gather(const std::string& readme) {
    subjects.clear();

    // 1. The guides are chapters of the README, which begin with "## ".
    std::ifstream file(readme);
    std::map<std::string, std::string> chapters;
    std::string line, chapter;
    while (std::getline(file, line)) {
        if (line.compare(0, 3, "## ") == 0) chapter = line.substr(3);
        else chapters[chapter] += line + "\n";
    }
    for (const char* title : {"Using the canvas", "Inspecting a running patch", "Working with data", "Notebooks", "Writing a box in Scheme", "Sound", "The listener panel", "If Glider stops suddenly", "How documents behave"})
        if (chapters.count(title)) subjects.push_back({title, "Guides", "# " + std::string(title) + "\n" + chapters[title], {}});

    // 2. Things to call, by subject.
    static SCM everything = listener_procedure("glider-help");
    TimeLimit limit(load_limit);
    SCM all = scm_call_0(everything);
    for (SCM l = scm_car(all); scm_is_pair(l); l = scm_cdr(l)) {
        Subject subject{from_scheme_text(scm_caar(l)), "Things to call", "", {}};
        for (SCM e = scm_cdar(l); scm_is_pair(e); e = scm_cdr(e)) {
            SCM one = scm_car(e);
            subject.entries.push_back({from_scheme_text(scm_car(one)), from_scheme_text(scm_cadr(one)), from_scheme_text(scm_caddr(one)), ""});
        }
        subjects.push_back(std::move(subject));
    }

    // 3. Boxes, on the same shelves as in the "add box" menu. Any not on one are the library's.
    std::map<std::string, Entry> boxes;
    for (SCM l = scm_cdr(all); scm_is_pair(l); l = scm_cdr(l)) {
        SCM one = scm_car(l);
        const std::string name = from_scheme_text(scm_car(one));
        boxes[name] = {name, name, from_scheme_text(scm_cadr(one)), from_scheme_text(scm_caddr(one))};
    }
    auto shelves = box_shelves();
    for (auto& shelf : shelves) {
        Subject subject{shelf.first, "Boxes", "", {}};
        for (const std::string& name : shelf.second) {
            auto it = boxes.find(name);
            if (it == boxes.end()) continue;
            subject.entries.push_back(it->second);
            boxes.erase(it);
        }
        subjects.push_back(std::move(subject));
    }
    Subject library{"library", "Boxes", "", {}};
    for (auto& box : boxes) library.entries.push_back(box.second);
    if (!library.entries.empty()) subjects.push_back(std::move(library));
}

void toggle_help() {
    // F1 on a word goes to that word, even if the window's open already.
    const std::string word = !pointing_name.empty() ? pointing_name : typing_name;
    if (open && word.empty()) {
        open = false;
        return;
    }
    fresh = !open;
    open = true;
    search = word;
}

static void draw_entry(const Entry& e, float width) {
    const float s = ui_scale();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::PushFont(fonts().mono_bold, 0);
    ImGui::TextUnformatted(e.example.c_str());
    ImGui::PopFont();
    ImGui::TextUnformatted(e.words.c_str());
    if (!e.details.empty()) {
        ImGui::PushFont(fonts().mono, ImGui::GetStyle().FontSizeBase * 0.85f);
        ImGui::PushStyleColor(ImGuiCol_Text, theme().ink2);
        ImGui::TextUnformatted(e.details.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 8 * s));
}

void draw_help(const std::string& readme) {
    if (!open) return;
    if (fresh) gather(readme);
    const float s = ui_scale();
    ImGui::SetNextWindowSize(ImVec2(760 * s, 560 * s), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    if (ImGui::Begin("Help", &open, ImGuiWindowFlags_NoCollapse)) {
        // 1. The search field.
        if (fresh) ImGui::SetKeyboardFocusHere();
        fresh = false;
        const float side = 190 * s;
        ImGui::SetNextItemWidth(side);
        ImGui::InputTextWithHint("##search", "search", &search);
        underline(side);
        ImGui::Dummy(ImVec2(0, 4 * s));

        // 2. The subjects, down the left. Choosing one puts an end to searching.
        static bool to_top = false;
        ImGui::BeginChild("subjects", ImVec2(side, 0));
        std::string kind;
        for (size_t i = 0; i < subjects.size(); ++i) {
            ImGui::PushID((int)i);
            if (subjects[i].kind != kind) {
                if (!kind.empty()) ImGui::Dummy(ImVec2(0, 6 * s));
                kind = subjects[i].kind;
                ImGui::PushFont(fonts().bold, 0);
                ImGui::TextUnformatted(kind.c_str());
                ImGui::PopFont();
            }
            if (ImGui::Selectable(subjects[i].name.c_str(), search.empty() && chosen == i)) {
                chosen = i;
                search.clear();
                to_top = true;
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::SameLine(0, 20 * s);

        // 3. On the right, what was found, or else the chosen subject.
        ImGui::BeginChild("explanations", ImVec2(0, 0));
        static std::string searched;
        if (to_top || search != searched) ImGui::SetScrollY(0);
        to_top = false;
        searched = search;
        const float width = ImGui::GetContentRegionAvail().x - 12 * s;
        if (!search.empty()) {
            const std::string wanted = lower(search);
            auto has = [&](const std::string& in) { return lower(in).find(wanted) != std::string::npos; };
            int found = 0;
            // The thing itself first, then names that contain it, then anything that mentions it.
            for (int pass = 0; pass < 3; ++pass)
                for (const Subject& subject : subjects)
                    for (const Entry& e : subject.entries) {
                        const int rank = lower(e.name) == wanted ? 0 : has(e.name) ? 1 : has(e.example) || has(e.words) || has(e.details) ? 2 : 3;
                        if (rank != pass || ++found > 40) continue;
                        draw_entry(e, width);
                    }
            if (found > 40) ImGui::TextDisabled("and %d more", found - 40);
            bool any = false;
            for (size_t i = 0; i < subjects.size(); ++i) {
                if (subjects[i].guide.empty() || !has(subjects[i].guide)) continue;
                if (!any) ImGui::TextDisabled("%s", "It's also mentioned in:");
                any = true;
                ImGui::PushID((int)i);
                if (pill(subjects[i].name.c_str())) {
                    chosen = i;
                    search.clear();
                    to_top = true;
                }
                ImGui::PopID();
            }
            if (!found && !any) ImGui::TextDisabled("Nothing mentions that.");
        } else if (chosen < subjects.size()) {
            const Subject& subject = subjects[chosen];
            if (!subject.guide.empty()) {
                help_names(nullptr);
                draw_markdown(subject.guide, width);
            } else {
                ImGui::PushFont(fonts().serif, 28 * s);
                ImGui::TextUnformatted(subject.name.c_str());
                ImGui::PopFont();
                ImGui::Dummy(ImVec2(0, 4 * s));
                for (const Entry& e : subject.entries) draw_entry(e, width);
            }
        }
        ImGui::EndChild();
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape)) open = false;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}
