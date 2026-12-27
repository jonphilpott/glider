// listener.cpp - see listener.hpp.
#include "listener.hpp"

#include <algorithm>
#include <cmath>

#include "imgui.h"
#include "imgui_stdlib.h"
#include "inspector.hpp"
#include "theme.hpp"

// -------------------------------------------------------------- brackets ---

bool brackets_closed(const std::string& s) {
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
            if (i >= s.size()) return false;  // still inside the text
        }
    }
    return depth <= 0;  // too many ) is a mistake to report, not a reason to wait
}

// --------------------------------------------------------------- running ---

static SCM item(SCM vector, int n) { return scm_c_vector_ref(vector, n); }

Outcome run_scheme(const Kept& session, SCM code, const Value* arriving, double time, SCM world, int limit, Entry& entry) {
    static SCM eval = listener_procedure("glider-eval");
    Outcome out;
    SCM result;
    {
        SCM in = arriving ? scm_list_1(to_scheme(*arriving)) : SCM_EOL;
        TimeLimit until(limit);
        result = scm_call_5(eval, session.get(), code, in, scm_from_double(time), world);
    }
    entry.error = from_scheme_text(item(result, 0));
    out.stopped = scm_is_true(item(result, 1));
    entry.printed = from_scheme_text(item(result, 2));
    for (SCM l = item(result, 3); scm_is_pair(l); l = scm_cdr(l)) out.sent.push_back(from_scheme(scm_cdar(l)));
    entry.result = from_scheme_text(item(result, 4));
    entry.value.reset();
    if (scm_is_pair(item(result, 5))) entry.value = from_scheme(scm_car(item(result, 5)));
    out.changes = item(result, 6);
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

// A small ring, filled in when the entry is live.
bool live_mark(bool on, float zoom) {
    float size = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton("live", ImVec2(16 * zoom, size));
    ImVec2 centre(at.x + 5 * zoom, at.y + size / 2);
    bool over = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (on) draw->AddCircleFilled(centre, 4 * zoom, theme().ink);
    draw->AddCircle(centre, 4 * zoom, on || over ? theme().ink : theme().line, 0, 1.2f);
    if (over) ImGui::SetTooltip(on ? "Live: runs whenever something arrives. Click to stop."
                                   : "Click to make this line live, so it runs whenever something arrives.");
    return clicked;
}

void wrapped(const std::string& text, ImU32 colour) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
}

}  // namespace

Asked draw_transcript(Transcript& t, float width, float most, float zoom, bool in_box) {
    Asked asked;
    const float indent = 16 * zoom;
    ImGui::PushFont(fonts().mono, 0);

    // 1. If the entries were too tall last time, put them in a window of their own that
    //    scrolls. (While they fit, we don't, so the box can still be dragged by them.)
    //    A new entry might make them too tall, which we only find out by drawing it, so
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
        if (in_box) {
            if (live_mark(e.live, zoom)) asked.toggle_live = (int)i;
        } else {
            ImGui::TextDisabled(">");
        }
        ImGui::SameLine(0, 0);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (in_box ? 0 : indent - ImGui::GetItemRectSize().x));
        ImGui::BeginGroup();
        wrapped(e.source, theme().ink);
        if (!e.printed.empty()) wrapped(e.printed, theme().ink2);
        if (!e.error.empty()) {
            wrapped("Problem: " + e.error, theme().ink2);
        } else if (e.value) {
            ImGui::BeginGroup();
            // Pictures as pictures. Everything else reads better the way Scheme writes it.
            if (e.value->grid()) draw_value(*e.value, zoom);
            else wrapped(e.result, theme().ink2);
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
    asked.line = state.submitted;
    ImGui::PopFont();
    return asked;
}

// ----------------------------------------------------------- the box itself ---

ListenerBox::ListenerBox() {
    about = "Type Scheme here. Mark a line as live and it runs whenever something arrives.";
    add_input("in", Type::Any, "the value `in` stands for; also runs the live line");
    add_output("out", Type::Any, "the latest result, or whatever (emit out value) sends");
    add_setting("history", "", "what has been typed, and which line is live");
}

bool ListenerBox::asleep() const { return !awake && !rousing && !settings[0].value.text()->empty(); }

void ListenerBox::rouse() {
    if (awake || rousing) return;
    rousing = true;
    fire = true;
}

void ListenerBox::type(const std::string& line) {
    waiting.push_back(line);
    fire = true;
}

void ListenerBox::clear_history() {
    page.entries.clear();
    live_code = Kept();
    write_history();
}

// The history is saved as ("source" "result") or ("source" live), one per entry. A
// live line's result isn't saved, as it could change many times a second and each
// change would count as an edit to the patch.
void ListenerBox::write_history() {
    static SCM writer = scheme_procedure("glider-write");
    static SCM live = scm_gc_protect_object(scm_from_utf8_symbol("live"));
    SCM list = SCM_EOL;
    for (size_t i = page.entries.size(); i-- > 0;) {
        const Entry& e = page.entries[i];
        SCM second = e.live ? live : to_scheme_text(e.result.size() > 300 ? "" : e.result);
        list = scm_cons(scm_list_2(to_scheme_text(e.source), second), list);
    }
    written = page.entries.empty() ? "" : from_scheme_text(scm_call_1(writer, list));
    settings[0].value = written;
    changed = true;
}

// The setting may change behind our back: when a patch is opened, or by undo.
void ListenerBox::read_history() {
    const std::string now = str("history");
    if (now == written) return;
    static SCM reader = scheme_procedure("glider-read");
    std::vector<Entry> old = std::move(page.entries);
    page.entries.clear();
    // Careful here: a patch file could contain anything.
    for (SCM l = scm_call_1(reader, to_scheme_text(now)); scm_is_pair(l); l = scm_cdr(l)) {
        SCM e = scm_car(l);
        if (!scm_is_pair(e) || !scm_is_string(scm_car(e)) || !scm_is_pair(scm_cdr(e))) continue;
        Entry entry;
        entry.source = from_scheme_text(scm_car(e));
        size_t i = page.entries.size();
        if (i < old.size() && old[i].source == entry.source) entry = old[i];  // keep its result
        entry.live = scm_is_symbol(scm_cadr(e));
        if (!entry.value) entry.result = from_scheme_text(scm_cadr(e));
        page.entries.push_back(entry);
    }
    page.recall = 0;
    written = now;
    relive = awake;
}

void ListenerBox::run(Context& ctx, SCM code, Entry& entry, bool quietly) {
    if (!session) {
        static SCM maker = listener_procedure("glider-session");
        TimeLimit limit(run_limit);
        session = Kept(scm_call_0(maker));
    }
    Outcome out = run_scheme(session, code, input(0), ctx.now(), SCM_BOOL_F, run_limit, entry);
    if (out.stopped && entry.live) {
        // Don't freeze again at every tick.
        entry.live = false;
        live_code = Kept();
        write_history();
    }
    if (quietly) return;
    // Several sent at once is a chord, and every note matters, so they go as events.
    // (See Flow in box.hpp: as plain values, only the last would be heard.) A single
    // result is left to follow whatever ran us, as with other boxes.
    outputs[0].flow = Flow::Event;
    for (const Value& v : out.sent) ctx.emit(0, v);
    outputs[0].flow = Flow::Auto;
    if (out.sent.empty() && entry.value && entry.error.empty()) ctx.emit(0, *entry.value);
}

void ListenerBox::prepare_live() {
    live_code = Kept();
    if (!session) return;
    for (Entry& e : page.entries) {
        if (!e.live) continue;
        static SCM prepare = listener_procedure("glider-prepare");
        TimeLimit limit(run_limit);
        SCM result = scm_call_2(prepare, session.get(), to_scheme_text(e.source));
        e.error = from_scheme_text(scm_car(result));
        if (e.error.empty()) live_code = Kept(scm_cdr(result));
        return;  // there is only ever one
    }
}

void ListenerBox::run_live(Context& ctx) {
    if (!live_code) return;
    for (Entry& e : page.entries)
        if (e.live) {
            run(ctx, live_code.get(), e, false);
            return;
        }
}

void ListenerBox::process(Context& ctx) {
    if (awake) run_live(ctx);
}

void ListenerBox::wake(Context& ctx) {
    read_history();
    // 1. Starting up. Only definitions are run again, because the live line may need
    //    them. Everything else in the history stays history: nobody wants last
    //    week's (delete-file ...) to happen again.
    if (rousing) {
        rousing = false;
        awake = relive = true;
        static SCM is_definition = listener_procedure("glider-definition?");
        for (Entry& e : page.entries) {
            SCM source = to_scheme_text(e.source);
            if (scm_is_true(scm_call_1(is_definition, source))) run(ctx, source, e, true);
        }
    }

    // 2. Whatever has been typed.
    while (!waiting.empty()) {
        Entry e;
        e.source = waiting.front();
        waiting.pop_front();
        run(ctx, to_scheme_text(e.source), e, false);
        page.entries.push_back(std::move(e));
        write_history();
    }

    // 3. A new live line. Show its answer now if there's something to work on.
    if (relive) {
        relive = false;
        prepare_live();
        if (input(0)) run_live(ctx);
    }
}

bool ListenerBox::draw_face(float zoom) {
    read_history();
    Asked asked = draw_transcript(page, 260 * zoom, 200 * zoom, zoom, true);
    if (asleep()) ImGui::TextDisabled("Not running yet: press Run at the top.");
    if (!asked.line.empty()) type(asked.line);
    if (asked.toggle_live >= 0) {
        for (size_t i = 0; i < page.entries.size(); ++i)
            page.entries[i].live = (int)i == asked.toggle_live && !page.entries[i].live;
        relive = awake;
        // Without a session there'd be nothing to compile it in.
        if (!session) session = Kept(scm_call_0(listener_procedure("glider-session")));
        write_history();
    }
    bool result = changed;
    changed = false;
    return result;
}
