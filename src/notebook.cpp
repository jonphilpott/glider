// notebook.cpp - see notebook.hpp.
//
// WHEN DOES A CELL RUN? When you ask it to, with Shift+Enter. A cell marked "live" also
// runs whenever something arrives at the input, or when a cell it depends on runs. So
// moving a slider runs the slider's cell, and then the live cells that use its value.
#include "notebook.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "imgui.h"
#include "imgui_stdlib.h"
#include "markdown.hpp"
#include "patch.hpp"
#include "syntax.hpp"
#include "theme.hpp"

static const int patient_limit = 5000;  // ms for a cell you ran yourself; live ones get run_limit

static bool blank(const std::string& s) { return s.find_first_not_of(" \n\t") == std::string::npos; }

NotebookBox::NotebookBox() {
    about = "A page of notes and Scheme. Double-click its title to open it fully. Shift+Enter runs a cell.";
    add_input("in", Type::Any, "the value `in` stands for; also runs the live cells");
    add_output("out", Type::Any, "the result of each cell as it runs, or whatever (emit out value) sends");
    add_setting("cells", "", "everything on the page");
    add_setting("width", 300.0, "how wide it is on the canvas");
    add_setting("height", 0.0, "how tall it is on the canvas, or 0 to suit what's on the page");
    add_setting("colour", "white", "the paper: white, yellow, green, pink or blue");
    resizable = true;
}

NoteBox::NoteBox() {
    about = "A sticky note. Click it to write; it understands Markdown.";
    inputs.clear();
    outputs.clear();
    *setting("cells") = "((text \"\"))";
    *setting("width") = 220.0;
}

// ------------------------------------------------------- saving and loading ---
// The page is saved as one piece of Scheme data:
//   ((text "# Notes") (code "(+ 1 2)" "3") (live "(* in 2)") (code "(slider 1 20)" "5" 5.0))
// After a cell's answer come the positions of its controls, with #t for a shown box.
// A live cell's answer isn't saved, as it could change many times a second and each
// change would count as an edit to the patch.

static SCM symbol(const char* name) { return scm_from_utf8_symbol(name); }

void NotebookBox::write_cells() {
    static SCM writer = scheme_procedure("glider-write");
    SCM list = SCM_EOL;
    // Leave out the empty cell that's always waiting at the end.
    size_t count = cells.size();
    if (count && !cells.back().text && blank(cells.back().entry.source)) --count;
    for (size_t i = count; i-- > 0;) {
        const Cell& c = cells[i];
        SCM source = to_scheme_text(c.entry.source);
        if (c.text) {
            list = scm_cons(scm_list_2(symbol("text"), source), list);
            continue;
        }
        SCM rest = SCM_EOL;
        for (size_t k = c.controls.size(); k-- > 0;)
            rest = scm_cons(c.controls[k].kind == "show" ? SCM_BOOL_T : scm_from_double(c.controls[k].position), rest);
        // Not run since the file was opened? Then keep what the file said.
        if (c.controls.empty() && c.interactive) {
            rest = scm_list_1(SCM_BOOL_T);
            for (size_t k = c.positions.size(); k-- > 0;) rest = scm_cons(scm_from_double(c.positions[k]), rest);
        }
        bool keep = !c.entry.live && c.entry.result.size() <= 300;
        rest = scm_cons(source, scm_cons(to_scheme_text(keep ? c.entry.result : ""), rest));
        list = scm_cons(scm_cons(symbol(c.entry.live ? "live" : "code"), rest), list);
    }
    written = count ? from_scheme_text(scm_call_1(writer, list)) : "";
    *setting("cells") = written;
    changed = true;
}

// The setting may change behind our back: when a patch is opened, or by undo.
void NotebookBox::read_cells() {
    const std::string now = str("cells");
    if (now == written) return;
    written = now;
    static SCM reader = scheme_procedure("glider-read");
    std::vector<Cell> old = std::move(cells);
    cells.clear();

    // Careful here: a patch file could contain anything.
    for (SCM l = scm_call_1(reader, to_scheme_text(now)); scm_is_pair(l); l = scm_cdr(l)) {
        SCM c = scm_car(l);
        if (!scm_is_pair(c)) continue;
        std::string kind;
        if (scm_is_symbol(scm_car(c))) {
            kind = from_scheme_text(scm_symbol_to_string(scm_car(c)));
            c = scm_cdr(c);
        }
        if (!scm_is_pair(c) || !scm_is_string(scm_car(c))) continue;
        const std::string source = from_scheme_text(scm_car(c));
        SCM rest = scm_cdr(c);
        // Files from before there were notebooks say ("source" live).
        if (kind.empty() && scm_is_pair(rest) && scm_is_symbol(scm_car(rest))) kind = "live";

        // 1. If we already have this cell, keep it, with its answer and controls.
        Cell cell;
        for (Cell& o : old)
            if (o.id && o.text == (kind == "text") && o.entry.source == source) {
                cell = std::move(o);
                o.id = 0;
                break;
            }
        if (!cell.id) {
            cell.id = next_id++;
            cell.text = kind == "text";
            cell.entry.source = cell.ran = source;
        }
        // 2. What the file says about it.
        const bool live = kind == "live";
        if (live != cell.entry.live) {
            cell.entry.live = live;
            cell.code = Kept();
            cell.wanted = live && awake;
        }
        if (!cell.text && scm_is_pair(rest)) {
            if (!cell.entry.value && cell.entry.result.empty()) cell.entry.result = from_scheme_text(scm_car(rest));
            std::vector<double> positions;
            for (rest = scm_cdr(rest); scm_is_pair(rest); rest = scm_cdr(rest)) {
                cell.interactive = true;
                if (scm_is_real(scm_car(rest))) positions.push_back(scm_to_double(scm_car(rest)));
            }
            // Undo moves sliders back, too.
            if (positions != cell.positions && awake && !cell.controls.empty()) cell.wanted = true;
            cell.positions = positions;
        }
        cells.push_back(std::move(cell));
    }
    for (Cell& c : cells)
        if (c.wanted) fire = true;
}

size_t NotebookBox::add_cell(size_t at, bool text) {
    Cell c;
    c.id = next_id++;
    c.text = c.editing = text;
    at = std::min(at, cells.size());
    cells.insert(cells.begin() + at, std::move(c));
    return at;
}

// Put the cursor in a cell.
void NotebookBox::go_to(size_t i, bool end) {
    focus = landing_in = cells[i].id;
    landing = end ? 2 : 1;
    if (cells[i].text) cells[i].editing = true;
}

// Scroll the page, if need be, so that the cursor stays in sight. `top` is where the cell
// begins on the screen, and `y` how far down it the cursor is.
//
// ImGui does scroll to a cell on entering it, but that isn't enough. Leaving some text
// turns it back into headings and so on, usually taller than its source was, which then
// pushes the cell below off the page. Nor does ImGui know about moving within a cell. So
// we watch for the cursor moving, and then keep an eye on it until things settle down.
void NotebookBox::follow_cursor(const Cell& cell, float top, float y) {
    if (current != cell.id || cursor_y != y) following = 6;
    current = cell.id;
    cursor_y = y;
    if (ImGui::GetIO().MouseWheel != 0) following = 0;  // the wheel can always go and look elsewhere
    if (!following) return;
    --following;
    // Not while an answer is being brought into view, nor under a mouse button, where
    // moving the page would select some text.
    if (jump || ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::GetScrollMaxY() <= 0) return;
    const float line = ImGui::GetFontSize(), spare = 2 * line;  // a little beyond, for comfort
    const float above = ImGui::GetWindowPos().y - (top + y - spare);
    const float below = top + y + line + spare - (ImGui::GetWindowPos().y + ImGui::GetWindowHeight());
    if (above > 0) ImGui::SetScrollY(ImGui::GetScrollY() - above);
    else if (below > 0) ImGui::SetScrollY(ImGui::GetScrollY() + below);
}

// --------------------------------------------------------------- running ---

bool NotebookBox::asleep() {
    if (awake || rousing) return false;
    read_cells();
    // Nobody needs to give permission for plain notes.
    return std::any_of(cells.begin(), cells.end(), [](const Cell& c) { return !c.text && !blank(c.entry.source); });
}

void NotebookBox::rouse() {
    if (awake || rousing) return;
    rousing = true;
    fire = true;
}

void NotebookBox::run_all() {
    all = true;
    fire = true;
}

void NotebookBox::type(const std::string& code) {
    read_cells();
    size_t at = cells.size();
    if (at && !cells.back().text && blank(cells.back().entry.source)) --at;
    at = add_cell(at, false);
    cells[at].entry.source = code;
    cells[at].wanted = true;
    fire = true;
}

static std::vector<Control> read_controls(SCM list) {
    std::vector<Control> controls;
    for (; scm_is_pair(list); list = scm_cdr(list)) {
        SCM c = scm_car(list);
        Control control;
        control.kind = from_scheme_text(scm_car(c));
        c = scm_cdr(c);
        control.name = from_scheme_text(scm_car(c));
        c = scm_cdr(c);
        if (control.kind == "show") {
            control.box = from_scheme_text(scm_car(c));
        } else {
            control.position = scm_to_double(scm_car(c));
            c = scm_cdr(c);
            if (control.kind == "slider") {
                control.low = scm_to_double(scm_car(c));
                control.high = scm_to_double(scm_cadr(c));
                control.step = scm_to_double(scm_caddr(c));
            } else {
                for (; scm_is_pair(c); c = scm_cdr(c)) control.labels.push_back(from_scheme_text(scm_car(c)));
            }
        }
        controls.push_back(control);
    }
    return controls;
}

// Compile a live cell, so that running it is quick.
void NotebookBox::make_live(Cell& cell) {
    static SCM prepare = listener_procedure("glider-prepare");
    TimeLimit limit(run_limit);
    SCM result = scm_call_2(prepare, session.get(), to_scheme_text(cell.entry.source));
    cell.entry.error = from_scheme_text(scm_car(result));
    cell.code = cell.entry.error.empty() ? Kept(scm_cdr(result)) : Kept();
    cell.ran = cell.entry.source;
}

void NotebookBox::run_cell(Context& ctx, size_t i) {
    Cell& cell = cells[i];
    if (cell.text || blank(cell.entry.source)) return;
    if (cell.entry.live && !cell.code) return;  // it wouldn't compile, and says why

    // 1. Run it. A live cell runs what was compiled, not what is being typed now.
    SCM positions = SCM_EOL;
    for (size_t k = cell.positions.size(); k-- > 0;) positions = scm_cons(scm_from_double(cell.positions[k]), positions);
    SCM code = cell.entry.live ? cell.code.get() : to_scheme_text(cell.entry.source);
    Outcome out = run_scheme(session, code, input(0), ctx.now(), SCM_BOOL_F, positions,
                             cell.entry.live ? run_limit : patient_limit, cell.entry);
    if (!cell.entry.live) cell.ran = cell.entry.source;

    // 2. Its controls. If it went wrong half-way, keep the old ones, or there'd be no
    //    slider left with which to move back to somewhere that works.
    std::vector<Control> controls = read_controls(out.controls);
    if (cell.entry.error.empty() || controls.size() >= cell.controls.size()) cell.controls = controls;
    cell.positions.clear();
    for (const Control& c : cell.controls)
        if (c.kind != "show") cell.positions.push_back(c.position);
    cell.interactive = !cell.controls.empty();

    // 3. Don't let a live cell freeze everything again at every tick.
    if (out.stopped && cell.entry.live) {
        cell.entry.live = false;
        cell.code = Kept();
        write_cells();
    }

    // 4. Send the results. Several sent at once is a chord, and every note matters, so
    //    they go as events. (See Flow in box.hpp: as plain values, only the last would
    //    be heard.) A single result follows whatever ran us, as with other boxes.
    if (outputs.empty()) return;  // a sticky note
    outputs[0].flow = Flow::Event;
    for (const Value& v : out.sent) ctx.emit(0, v);
    outputs[0].flow = Flow::Auto;
    if (out.sent.empty() && cell.entry.value && cell.entry.error.empty()) {
        // Sounds and procedures always go as events. Otherwise, if two live cells ran, only
        // the lower one's result would arrive, and a synth might never see its sound.
        if (cell.entry.value->thing()) outputs[0].flow = Flow::Event;
        ctx.emit(0, *cell.entry.value);
        outputs[0].flow = Flow::Auto;
    }
}

// Run a cell, and then any live ones that depend on it.
void NotebookBox::run_with_dependents(Context& ctx, size_t i) {
    run_cell(ctx, i);
    static SCM affected = listener_procedure("glider-affected");
    SCM texts = SCM_EOL;
    for (size_t k = cells.size(); k-- > 0;) texts = scm_cons(to_scheme_text(cells[k].text ? "" : cells[k].entry.source), texts);
    for (SCM l = scm_call_2(affected, texts, scm_from_size_t(i)); scm_is_pair(l); l = scm_cdr(l)) {
        size_t k = scm_to_size_t(scm_car(l));
        if (k < cells.size() && cells[k].entry.live) run_cell(ctx, k);
    }
}

void NotebookBox::process(Context& ctx) {
    if (!awake || !session) return;
    for (size_t i = 0; i < cells.size(); ++i)
        if (cells[i].entry.live) run_cell(ctx, i);
}

void NotebookBox::wake(Context& ctx) {
    read_cells();
    static SCM is_definition = listener_procedure("glider-definition?");
    static SCM mentions_in = listener_procedure("glider-mentions-in?");
    static SCM maker = listener_procedure("glider-session");
    bool ran = false;

    // 1. "Run all" starts with a clean slate. That's the point of it: it shows whether
    //    the page still works without something you defined earlier and then deleted.
    if (all || !session) {
        TimeLimit limit(run_limit);
        session = Kept(scm_call_0(maker));
        for (Cell& c : cells) c.code = Kept();
    }

    // 2. Opening a patch, or running everything. When opening, only definitions, live
    //    cells and those with controls run: enough for the page to work. The rest stays
    //    as it was, since nobody wants last week's (delete-file ...) to happen again.
    if (all || rousing) {
        const bool everything = all;
        all = rousing = false;
        awake = true;
        for (size_t i = 0; i < cells.size(); ++i) {
            Cell& c = cells[i];
            if (c.text || blank(c.entry.source)) continue;
            const bool asked = c.wanted;  // run by hand at this very moment
            c.wanted = false;
            if (!everything && !asked && !c.entry.live && !c.interactive &&
                scm_is_false(scm_call_1(is_definition, to_scheme_text(c.entry.source)))) continue;
            if (c.entry.live) make_live(c);
            // A live cell that needs an input can wait until there is one.
            bool waiting = c.entry.live && !input(0) && scm_is_true(scm_call_1(mentions_in, to_scheme_text(c.entry.source)));
            if (!waiting) run_cell(ctx, i);
            ran = ran || everything || asked;
            if (everything && !c.entry.error.empty()) break;  // the rest would only fail too
        }
    }

    // 3. Whatever was asked for since last time.
    for (size_t i = 0; i < cells.size(); ++i) {
        Cell& c = cells[i];
        if (!c.wanted) continue;
        c.wanted = false;
        if (c.entry.live && (!c.code || c.ran != c.entry.source)) make_live(c);
        bool waiting = c.entry.live && !input(0) && scm_is_true(scm_call_1(mentions_in, to_scheme_text(c.entry.source)));
        if (!waiting) run_with_dependents(ctx, i);
        ran = true;
    }
    if (ran) write_cells();
}

// --------------------------------------------------------------- drawing ---

namespace {

// ImGui calls this while a cell is being edited, which is the only time its contents
// can safely be altered. (The listener panel has a similar one, in listener.cpp.)
struct Editing {
    bool enter = false, run = false;
    bool scheme = true;
    int* landing = nullptr;  // see NotebookBox::landing
};

int editing(ImGuiInputTextCallbackData* data) {
    auto& e = *static_cast<Editing*>(data->UserData);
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
    if (e.enter) {
        e.enter = false;
        // Start the new line two spaces in for every bracket still open.
        int depth = e.scheme ? read_syntax(std::string(data->Buf, data->CursorPos)).open : 0;
        data->InsertChars(data->CursorPos, ("\n" + std::string(2 * depth, ' ')).c_str());
    }
    return 0;
}

// Edit a cell's source. True if it was edited; `run` says if Shift+Enter was pressed, and
// `leaving` is as for edit_field.
bool edit_source(std::string& text, float width, bool scheme, bool focus, int* landing, bool& run, int& leaving,
                 float& cursor_y) {
    Editing state;
    state.scheme = scheme;
    state.landing = landing;
    if (focus) ImGui::SetKeyboardFocusHere();
    bool edited = edit_field("##source", text, width, FLT_MAX, scheme, editing, &state, &leaving, &cursor_y);
    run = state.run;
    // A reminder, where it can't get in the way.
    if (text.empty() && ImGui::IsItemActive()) {
        const ImVec2 at = ImGui::GetItemRectMin(), padding = ImGui::GetStyle().FramePadding;
        const float size = ImGui::GetFontSize();
        ImFont* font = fonts().italic ? fonts().italic : ImGui::GetFont();
        ImGui::GetWindowDrawList()->AddText(font, size, ImVec2(at.x + padding.x + size, at.y + padding.y), theme().ink3,
                                            scheme ? "Ctrl+T for text" : "Ctrl+T for Scheme");
    }
    return edited;
}

// The mark to the left of a cell: a ring for Scheme, filled if live, or three short
// lines for text. Clicking it opens the cell's menu.
bool cell_mark(const Cell& cell, float zoom) {
    ImVec2 at = ImGui::GetCursorScreenPos();
    float tall = ImGui::GetTextLineHeight() + ImGui::GetStyle().FramePadding.y * 2;
    bool clicked = ImGui::InvisibleButton("mark", ImVec2(16 * zoom, tall));
    bool over = ImGui::IsItemHovered();
    ImVec2 c(at.x + 5 * zoom, at.y + tall / 2);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImU32 ink = over ? theme().ink : theme().ink3;
    if (cell.text) {
        for (int i = -1; i <= 1; ++i)
            draw->AddLine(ImVec2(c.x - 4 * zoom, c.y + i * 3 * zoom), ImVec2(c.x + 4 * zoom, c.y + i * 3 * zoom), ink);
    } else {
        if (cell.entry.live) draw->AddCircleFilled(c, 4 * zoom, theme().ink);
        draw->AddCircle(c, 4 * zoom, cell.entry.live ? theme().ink : ink, 0, 1.2f);
    }
    if (over) ImGui::SetTooltip("%s", cell.text ? "Text. Click for its menu." : cell.entry.live ? "Live. Click for its menu." : "Scheme. Click for its menu.");
    return clicked;
}

// Released without having dragged anywhere?
bool clicked_on_item() {
    ImVec2 moved = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0);
    return ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
           std::fabs(moved.x) + std::fabs(moved.y) < 4;
}

}  // namespace

// True if one was moved, so the cell should run again.
bool NotebookBox::draw_controls(Cell& cell, float width, float zoom) {
    bool moved = false;
    // With several in one cell, say which is which, in a column down the left.
    float column = 0;
    if (cell.controls.size() > 1)
        for (const Control& c : cell.controls)
            if (!c.name.empty()) column = std::max(column, ImGui::CalcTextSize(c.name.c_str()).x + 10 * zoom);
    column = std::min(column, width / 2);
    const float left = ImGui::GetCursorPosX(), whole = width;
    for (size_t i = 0; i < cell.controls.size(); ++i) {
        Control& c = cell.controls[i];
        ImGui::PushID((int)i);
        width = whole;
        if (column > 0 && c.kind != "show") {
            ImGui::TextDisabled("%s", c.name.c_str());
            ImGui::SameLine(left + column);
            width = whole - column;
        }
        if (c.kind == "slider") {
            ImVec2 at = ImGui::GetCursorScreenPos(), size(std::min(180 * zoom, width), 14 * zoom);
            ImGui::InvisibleButton("slider", size);
            if (ImGui::IsItemActive() && c.high > c.low) {
                double part = std::clamp((ImGui::GetIO().MousePos.x - at.x) / (double)size.x, 0.0, 1.0);
                double wanted = c.low + part * (c.high - c.low);
                // Settle on a step here too, or holding the mouse still between two
                // steps would look like a change in every frame.
                if (c.step > 0) wanted = std::clamp(c.low + c.step * std::round((wanted - c.low) / c.step), c.low, c.high);
                if (wanted != c.position) {
                    c.position = wanted;
                    moved = true;
                }
            }
            ImDrawList* draw = ImGui::GetWindowDrawList();
            float full = c.high > c.low ? (float)((c.position - c.low) / (c.high - c.low)) : 0;
            draw->AddRectFilled(at, ImVec2(at.x + size.x * full, at.y + size.y), theme().ink);
            draw->AddRect(at, ImVec2(at.x + size.x, at.y + size.y), theme().ink);
            ImGui::SameLine(0, 8 * zoom);
            ImGui::Text("%.4g", c.position);
        } else if (c.kind == "toggle") {
            bool on = c.position != 0;
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);  // so the empty box is visible
            if (ImGui::Checkbox("##toggle", &on)) {
                c.position = on;
                moved = true;
            }
            ImGui::PopStyleVar();
        } else if (c.kind == "choice") {
            size_t now = (size_t)c.position;
            ImGui::SetNextItemWidth(std::min(180 * zoom, width));
            if (ImGui::BeginCombo("##choice", now < c.labels.size() ? c.labels[now].c_str() : "")) {
                for (size_t k = 0; k < c.labels.size(); ++k) {
                    ImGui::PushID((int)k);
                    if (ImGui::Selectable(c.labels[k].c_str(), k == now) && k != now) {
                        c.position = (double)k;
                        moved = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            underline(std::min(180 * zoom, width));
        } else if (c.kind == "show") {
            Box* b = home ? home->find_named(c.box) : nullptr;
            if (!b) {
                ImGui::TextDisabled("there is no box called %s", c.box.c_str());
            } else if (dynamic_cast<NotebookBox*>(b)) {
                // It might contain this one, and we'd be drawing for ever.
                ImGui::TextDisabled("a notebook can't be shown in a notebook");
            } else {
                ImGui::BeginGroup();
                if (b->draw_face(zoom)) {
                    b->fire = true;  // let it act on its new setting
                    changed = true;
                }
                ImGui::EndGroup();
            }
        }
        ImGui::PopID();
    }
    if (moved) {
        cell.positions.clear();
        for (const Control& c : cell.controls)
            if (c.kind != "show") cell.positions.push_back(c.position);
    }
    return moved;
}

// Returns true if anything was changed that should be saved.
bool NotebookBox::draw_cells(float width, float zoom) {
    // 1. There's always an empty cell waiting at the end, except on a sticky note.
    if (!outputs.empty() && (cells.empty() || cells.back().text || !blank(cells.back().entry.source))) add_cell(cells.size(), false);
    if (cells.empty()) add_cell(0, true);

    // Changing the list while going through it would be asking for trouble, so
    // requests are noted here and carried out afterwards.
    enum { nothing, remove, up, down, code_below, text_below, convert } action = nothing;
    size_t subject = 0;
    bool edited = false;
    const float indent = 16 * zoom, inner = width - indent;

    for (size_t i = 0; i < cells.size(); ++i) {
        Cell& c = cells[i];
        ImGui::PushID(c.id);
        // Bring a cell that has just run to the top, so that a long answer is read
        // from its beginning. If it's short, this scrolls as far as it will go.
        if (jump && jump_to == c.id)
            ImGui::SetScrollFromPosY(ImGui::GetCursorScreenPos().y - ImGui::GetWindowPos().y, 0.0f);

        // 2. The mark and its menu.
        if (cell_mark(c, zoom)) ImGui::OpenPopup("cell");
        if (ImGui::BeginPopup("cell")) {
            auto choose = [&](const char* label, decltype(action) what) {
                if (ImGui::Selectable(label)) action = what, subject = i;
            };
            if (!c.text) {
                if (ImGui::Selectable("run  (Shift+Enter)")) c.wanted = fire = true;
                if (ImGui::MenuItem("live", nullptr, c.entry.live)) {
                    c.entry.live = !c.entry.live;
                    c.code = Kept();
                    c.wanted = fire = true;
                    edited = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Run it whenever something arrives, or something it uses changes.");
                ImGui::Separator();
            }
            choose("add Scheme below", code_below);
            choose("add text below", text_below);
            choose("move up", up);
            choose("move down", down);
            choose(c.text ? "turn into Scheme" : "turn into text", convert);
            choose("delete", remove);
            ImGui::EndPopup();
        }
        ImGui::SameLine(0, 0);

        ImGui::BeginGroup();
        const bool focus_here = focus == c.id;
        if (focus_here) focus = 0;
        bool run = false, active = false;
        int leaving = 0;
        const float top = ImGui::GetCursorScreenPos().y;
        float y = 0;
        int* land = landing_in == c.id ? &landing : nullptr;
        if (c.text) {
            // 3. Text shows its Markdown until you click it.
            if (c.editing) {
                edited |= edit_source(c.entry.source, inner, false, focus_here, land, run, leaving, y);
                active = ImGui::IsItemActive();
                if (run || ImGui::IsItemDeactivated()) c.editing = false;
            } else {
                ImGui::BeginGroup();
                if (blank(c.entry.source)) ImGui::TextDisabled("Click to write.");
                else draw_markdown(c.entry.source, inner);
                ImGui::EndGroup();
                if (clicked_on_item()) {
                    c.editing = true;
                    focus = c.id;
                }
            }
        } else {
            // 4. Scheme: the source, any controls, then the answer.
            ImGui::PushFont(fonts().mono, 0);
            edited |= edit_source(c.entry.source, inner, true, focus_here, land, run, leaving, y);
            active = ImGui::IsItemActive();
            if (run) {
                c.wanted = fire = true;
                jump = 3;
                jump_to = c.id;
            }
            if (draw_controls(c, inner, zoom)) c.wanted = fire = true;
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
            draw_answer(c.entry, inner, zoom, c.ran != c.entry.source);
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
        }
        ImGui::EndGroup();
        ImGui::PopID();

        // 5. Keys that lead elsewhere. Shift+Enter goes to the next cell of Scheme, so
        //    that pressing it repeatedly runs down the page, without opening up the text.
        if (active) follow_cursor(c, top, y);
        if (run) {
            size_t next = i + 1;
            while (next < cells.size() && cells[next].text) ++next;
            if (next < cells.size()) go_to(next, false);
        } else if (leaving < 0 && i > 0) {
            go_to(i - 1, true);
        } else if (leaving > 0 && i + 1 < cells.size()) {
            go_to(i + 1, false);
        }
        if (active && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_T, false)) action = convert, subject = i;
    }
    if (jump) --jump;

    // 6. Now rearrange.
    if (action == remove) cells.erase(cells.begin() + subject);
    if (action == up && subject > 0) std::swap(cells[subject], cells[subject - 1]);
    if (action == down && subject + 1 < cells.size()) std::swap(cells[subject], cells[subject + 1]);
    if (action == code_below || action == text_below) focus = cells[add_cell(subject + 1, action == text_below)].id;
    if (action == convert) {
        // Its answer is kept, though not shown, in case it's turned back again.
        Cell& c = cells[subject];
        c.text = !c.text;
        // If it was being typed in, it still is: ImGui knows it by the same id.
        c.editing = c.text && (current == c.id || blank(c.entry.source));
        // Two empty cells at the end is one too many.
        if (subject + 2 == cells.size() && !c.text && blank(c.entry.source) && !cells.back().text && blank(cells.back().entry.source))
            cells.pop_back();
    }
    if (edited || action != nothing) write_cells();

    bool result = changed;
    changed = false;
    return result;
}

bool NotebookBox::draw_face(float zoom) {
    read_cells();
    bool result = draw_sized(*this, zoom, 320, height, [&](float width) { return draw_cells(width, zoom); });
    if (asleep()) ImGui::TextDisabled("Not running yet: press Run at the top.");
    return result;
}

bool NotebookBox::draw_page() {
    read_cells();
    const float s = ui_scale();
    // The colour goes behind everything, right to the edges.
    const ImVec2 corner = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(corner, ImVec2(corner.x + size.x, corner.y + size.y), paper_colour(str("colour").c_str()));
    // A column no wider than is comfortable to read, in the middle of the page.
    const float room = ImGui::GetContentRegionAvail().x, width = std::min(room - 40 * s, 760 * s);
    ImGui::Indent((room - width) / 2);
    ImGui::Dummy(ImVec2(0, 8 * s));
    ImGui::PushFont(fonts().serif, 28 * s);
    ImGui::TextUnformatted(name.c_str());
    ImGui::PopFont();
    if (pill("Run all")) run_all();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget every definition, then run each cell from the top.");
    ImGui::SameLine();
    auto append = [&](bool text) {
        size_t at = cells.size();
        if (at && !cells.back().text && blank(cells.back().entry.source)) --at;  // before the empty one
        focus = cells[add_cell(at, text)].id;
    };
    if (pill("+ Text")) append(true);
    // With the cursor nowhere, an arrow key returns to where you were.
    const bool arrow = ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    if (arrow && !cells.empty() && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
        size_t i = 0;
        while (i < cells.size() && cells[i].id != current) ++i;
        go_to(i < cells.size() ? i : 0, false);
    }
    ImGui::Dummy(ImVec2(0, 8 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 7 * s));
    bool result = draw_cells(width, s);
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, 200 * s));  // room to scroll the last cell up to a comfortable height
    ImGui::Unindent((room - width) / 2);
    return result;
}
