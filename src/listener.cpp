// listener.cpp - see listener.hpp.
#include "listener.hpp"

#include <algorithm>
#include <cmath>

#include "imgui.h"
#include "imgui_stdlib.h"
#include "inspector.hpp"
#include "theme.hpp"

// -------------------------------------------------------------- brackets ---

int open_brackets(const std::string& s) {
    int depth = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '(' || c == '[') ++depth;
        else if (c == ')' || c == ']') --depth;
        else if (c == ';') {  // a comment: skip to the end of the line
            while (i < s.size() && s[i] != '\n') ++i;
        } else if (c == '#' && i + 2 < s.size() && s[i + 1] == '\\') {
            i += 2;  // a character such as #\( isn't a bracket
        } else if (c == '"') {
            for (++i; i < s.size() && s[i] != '"'; ++i)
                if (s[i] == '\\') ++i;
            if (i >= s.size()) return depth + 1;  // still inside the text
        }
    }
    return depth;
}

// Too many ) is a mistake to report, not a reason to wait for more.
bool brackets_closed(const std::string& s) { return open_brackets(s) <= 0; }

// --------------------------------------------------------------- running ---

static SCM item(SCM vector, int n) { return scm_c_vector_ref(vector, n); }

Outcome run_scheme(const Kept& session, SCM code, const Value* arriving, double time, SCM world, SCM positions,
                   int limit, Entry& entry) {
    static SCM eval = listener_procedure("glider-eval");
    Outcome out;
    SCM result;
    {
        SCM in = arriving ? scm_list_1(to_scheme(*arriving)) : SCM_EOL;
        TimeLimit until(limit);
        result = scm_call_6(eval, session.get(), code, in, scm_from_double(time), world, positions);
    }
    entry.error = from_scheme_text(item(result, 0));
    out.stopped = scm_is_true(item(result, 1));
    entry.printed = from_scheme_text(item(result, 2));
    for (SCM l = item(result, 3); scm_is_pair(l); l = scm_cdr(l)) out.sent.push_back(from_scheme(scm_cdar(l)));
    entry.result = from_scheme_text(item(result, 4));
    entry.value.reset();
    if (scm_is_pair(item(result, 5))) entry.value = from_scheme(scm_car(item(result, 5)));
    out.changes = item(result, 6);
    out.controls = item(result, 7);
    return out;
}

// --------------------------------------------------------------- drawing ---

namespace {

// ImGui calls this while a text field is being edited, which is the only time its
// contents can safely be altered.
struct Typing {
    Transcript& page;
    bool enter = false;
    std::string submitted;
};

int typing(ImGuiInputTextCallbackData* data) {
    auto& t = *static_cast<Typing*>(data->UserData);

    // 1. Asked about each new character. Swallow Enter, and deal with it below, once
    //    everything typed this frame has gone in. Shift+Enter and pasted text go
    //    through as ordinary new lines.
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) {
        bool pressed = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (data->EventChar != '\n' || !pressed || ImGui::GetIO().KeyShift) return 0;
        t.enter = true;
        return 1;  // "ignore this character"
    }

    std::string text(data->Buf, data->BufTextLen);
    auto replace = [&](const std::string& with) {
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, with.c_str());
    };

    // 2. Enter: run it if it's finished, otherwise carry on to a new line.
    if (t.enter) {
        t.enter = false;
        if (!brackets_closed(text)) {
            data->InsertChars(data->CursorPos, "\n");
        } else if (text.find_first_not_of(" \n\t") != std::string::npos) {
            t.submitted = text;
            t.page.recall = 0;
            replace("");
        }
        return 0;
    }

    // 3. Up and down bring back earlier lines, unless you're moving around in
    //    something with several lines of its own.
    auto& entries = t.page.entries;
    auto recalled = [&] { return t.page.recall ? entries[entries.size() - t.page.recall].source : std::string(); };
    t.page.recall = std::min(t.page.recall, entries.size());
    bool free = text.find('\n') == std::string::npos || text == recalled();
    if (free && ImGui::IsKeyPressed(ImGuiKey_UpArrow) && t.page.recall < entries.size()) {
        ++t.page.recall;
        replace(recalled());
    } else if (free && ImGui::IsKeyPressed(ImGuiKey_DownArrow) && t.page.recall > 0) {
        --t.page.recall;
        replace(recalled());
    }
    return 0;
}

void wrapped(const std::string& text, ImU32 colour) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
}

}  // namespace

void draw_answer(const Entry& e, float zoom, bool faded) {
    const ImU32 ink = faded ? theme().ink3 : theme().ink2;
    if (!e.printed.empty()) wrapped(e.printed, ink);
    if (!e.error.empty()) {
        wrapped("Problem: " + e.error, ink);
    } else if (e.value) {
        ImGui::BeginGroup();
        // Pictures as pictures. Everything else reads better the way Scheme writes it.
        if (e.value->grid()) draw_value(*e.value, zoom);
        else wrapped(e.result, ink);
        ImGui::EndGroup();
        // Click to look inside. (Not if the mouse moved: that was a drag.)
        if (ImGui::IsItemHovered()) {
            underline(ImGui::GetItemRectSize().x);
            ImVec2 moved = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0);
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && std::fabs(moved.x) + std::fabs(moved.y) < 4)
                inspect("result", *e.value);
        }
    } else if (!e.result.empty()) {
        wrapped(e.result, theme().ink3);  // remembered from last time, not a real value
    }
}

std::string draw_transcript(Transcript& t, float width, float most, float zoom) {
    const float indent = 16 * zoom;
    ImGui::PushFont(fonts().mono, 0);

    // 1. If the entries were too tall last time, put them in a window of their own that
    //    scrolls. A new entry might make them too tall, which we only find out by drawing it, so
    //    allow a few frames to scroll to it.
    if (t.entries.size() > t.drawn) t.jump = 3;
    t.drawn = t.entries.size();
    const bool scrolls = t.height > most;
    float text_width = width;
    if (scrolls) {
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 10 * zoom);
        ImGui::BeginChild("entries", ImVec2(width, most));
        text_width -= 14 * zoom;
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_width);
    const float top = ImGui::GetCursorPosY();

    // 2. The entries.
    for (size_t i = 0; i < t.entries.size(); ++i) {
        Entry& e = t.entries[i];
        // Bring the start of the newest entry to the top, so that a long answer is read
        // from its beginning. If it's short, this simply scrolls as far as it will go.
        if (scrolls && t.jump && i + 1 == t.entries.size())
            ImGui::SetScrollFromPosY(ImGui::GetCursorScreenPos().y - ImGui::GetWindowPos().y, 0.0f);
        ImGui::PushID((int)i);
        ImGui::TextDisabled(">");
        ImGui::SameLine(0, 0);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent - ImGui::GetItemRectSize().x);
        ImGui::BeginGroup();
        wrapped(e.source, theme().ink);
        draw_answer(e, zoom, false);
        ImGui::EndGroup();
        ImGui::PopID();
    }

    t.height = ImGui::GetCursorPosY() - top;
    if (t.jump) --t.jump;
    ImGui::PopTextWrapPos();
    if (scrolls) {
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }

    // 3. The line being typed. It grows as you add lines.
    ImGui::TextDisabled(">");
    ImGui::SameLine(0, 0);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent - ImGui::GetItemRectSize().x);
    if (t.focus) ImGui::SetKeyboardFocusHere();
    t.focus = false;
    Typing state{t, false, ""};
    int lines = 1 + (int)std::count(t.typed.begin(), t.typed.end(), '\n');
    ImVec2 size(width - indent, ImGui::GetTextLineHeight() * std::min(lines, 20) + ImGui::GetStyle().FramePadding.y * 2);
    ImGui::InputTextMultiline("##typed", &t.typed, size,
                              ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackAlways, typing, &state);
    underline(size.x);
    ImGui::PopFont();
    return state.submitted;
}
