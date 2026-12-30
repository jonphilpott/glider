// notebook.cpp - see notebook.hpp.
//
// WHEN DOES A CELL RUN? When you ask it to, with Shift+Enter. A cell marked "live" also
// runs whenever something arrives at the input, or when a cell it depends on runs. So
// moving a slider runs the slider's cell, and then the live cells that use its value.
//
// (in ...), (on ...), (sound ...) and the like are different: they say what the page does as
// a box, and once the cell has been run they are in force until it's changed. If they use
// that slider's value, they notice it without being live.
#include "notebook.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <stdexcept>

#include "imgui.h"
#include "imgui_internal.h"  // for GetActiveID and ClearActiveID
#include "imgui_stdlib.h"
#include "markdown.hpp"
#include "group.hpp"
#include "syntax.hpp"
#include "help.hpp"
#include "images.hpp"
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
    add_setting("shows", "page", "what's on the canvas: the whole page, or folded, which leaves its controls and face");
    // Saved so that wires have something to hold on to when the file is opened, as the
    // Scheme that says what the ports are won't have run yet.
    add_setting("ports", "", "the ports that it declares");
    page_about = about;
    resizable = true;
}
// The settings above. Any after these were declared on the page.
static constexpr size_t own_settings = 6;

NoteBox::NoteBox() {
    about = "A sticky note. Click it to write; it understands Markdown.";
    inputs.clear();
    outputs.clear();
    page_about = about;
    sticky = true;
    *setting("cells") = "((text \"\"))";
    *setting("width") = 220.0;
}

// ------------------------------------------------------- saving and loading ---
// The page is saved as one piece of Scheme data:
//   ((text "# Notes") (code "(+ 1 2)" "3") (live "(* in 2)") (folded (code "(slider 1 20)" "5" 5.0)))
// After a cell's answer come the positions of its controls, with #t for a shown box.
// A live cell's answer isn't saved, as it could change many times a second and each
// change would count as an edit to the document.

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
        auto add = [&](SCM cell) { list = scm_cons(c.folded ? scm_list_2(symbol("folded"), cell) : cell, list); };
        if (c.text) {
            add(scm_list_2(symbol("text"), source));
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
        add(scm_cons(symbol(c.entry.live ? "live" : "code"), rest));
    }
    written = count ? from_scheme_text(scm_call_1(writer, list)) : "";
    *setting("cells") = written;
    changed = true;
}

// The setting may change behind our back: when a document is opened, or by undo.
void NotebookBox::read_cells() {
    const std::string now = str("cells");
    if (now == written) return;
    written = now;
    static SCM reader = scheme_procedure("glider-read");
    static SCM declares = listener_procedure("glider-declares?");
    std::vector<Cell> old = std::move(cells);
    cells.clear();

    // Careful here: a file could contain anything.
    for (SCM l = scm_call_1(reader, to_scheme_text(now)); scm_is_pair(l); l = scm_cdr(l)) {
        SCM c = scm_car(l);
        if (!scm_is_pair(c)) continue;
        std::string kind;
        bool folded = false;
        for (int i = 0; i < 2 && scm_is_pair(c) && scm_is_symbol(scm_car(c)); ++i) {
            kind = from_scheme_text(scm_symbol_to_string(scm_car(c)));
            c = scm_cdr(c);
            if (kind != "folded") break;
            folded = true;
            if (!scm_is_pair(c) || !scm_is_pair(scm_car(c))) break;
            c = scm_car(c);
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
            // Undo brought it back, so put it back in force.
            if (awake && !cell.text && scm_is_true(scm_call_1(declares, to_scheme_text(source)))) cell.wanted = lost = true;
        }
        cell.folded = folded;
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
    // Undo may have taken some away.
    for (const Cell& o : old)
        if (o.id && o.declares) lost = true;
    if (!awake) lost = false;
    for (Cell& c : cells)
        if (c.wanted || lost) fire = true;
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
    cells[i].folded = false;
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

std::vector<std::string> NotebookBox::images() {
    read_cells();  // we may never have been on the screen
    std::vector<std::string> found;
    for (const Cell& c : cells)
        if (c.text)
            for (std::string& name : images_in(c.entry.source)) found.push_back(name);
    return found;
}

void NotebookBox::rouse() {
    if (awake || rousing) return;
    rousing = true;
    fire = true;
    // Every page in the document is roused before any of them runs. As soon as they do, values
    // start to arrive, perhaps before our own turn. The file doesn't say what the live cells
    // are waiting for, so find out now, or we'd miss whatever came first.
    read_cells();
    survey();
    mark_waking_inputs();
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
    SCM result = scm_call_3(prepare, session.get(), to_scheme_text(cell.entry.source), scm_from_int(cell.id));
    cell.entry.error = from_scheme_text(scm_car(result));
    cell.code = cell.entry.error.empty() ? Kept(scm_cdr(result)) : Kept();
    cell.ran = cell.entry.source;
}

void NotebookBox::run_cell(Context& ctx, size_t i) {
    Cell& cell = cells[i];
    if (cell.text || blank(cell.entry.source)) return;
    if (cell.entry.live && !cell.code) return;  // it wouldn't compile, and says why

    // 1. Run it. A live cell runs what was compiled, not what is being typed now.
    cell.outdated = false;
    SCM positions = SCM_EOL;
    for (size_t k = cell.positions.size(); k-- > 0;) positions = scm_cons(scm_from_double(cell.positions[k]), positions);
    SCM code = cell.entry.live ? cell.code.get() : to_scheme_text(cell.entry.source);
    Outcome out = run_scheme(session, code, input(0), ctx.now(), SCM_BOOL_F, positions,
                             cell.entry.live ? run_limit : patient_limit, cell.entry, cell.id);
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
        mark_waking_inputs();  // it isn't waiting for anything now
        write_cells();
    }

    // 4. Send the results. Several sent at once is a chord, and every note matters, so
    //    they go as events. (See Flow in box.hpp: as plain values, only the last would
    //    be heard.) A single result follows whatever ran us, as with other boxes.
    for (auto& [name, v] : out.sent) unsent.push_back({name, v});
    send_unsent(ctx);
    // The result goes to our own `out`. If the page has declared outputs of its own, there
    // isn't one, and it must say what goes where.
    if (out.sent.empty() && cell.entry.value && cell.entry.error.empty() && !outputs.empty() && outputs[0].key == 0) {
        // Sounds and procedures always go as events. Otherwise, if two live cells ran, only
        // the lower one's result would arrive, and a synth might never see its sound.
        const Value v = *cell.entry.value;
        send(ctx, outputs[0], v, v.thing() != nullptr);
    }
    // 5. If the page's sound or face uses something this defines, they need another look.
    if (part && cell.feeds) {
        part->look_again();
        fire = true;
    }
}

void NotebookBox::send(Context& ctx, const Port& port, const Value& v, bool event) {
    for (Port& p : outputs) {
        if (p.key != port.key) continue;
        const Flow usual = p.flow;
        if (event) p.flow = Flow::Event;
        ctx.emit(p.key, v);
        p.flow = usual;
        return;
    }
}

// Whatever cells sent with (emit ...). An output that was declared a moment ago doesn't exist
// until `build` has made the box, so some may have to wait for that.
void NotebookBox::send_unsent(Context& ctx) {
    std::vector<std::pair<std::string, Value>> waiting;
    for (auto& [name, v] : unsent) {
        auto port = std::find_if(outputs.begin(), outputs.end(), [&, n = name](const Port& p) { return p.name == n; });
        if (port == outputs.end()) waiting.push_back({name, v});
        else if (port->type != Type::Signal) send(ctx, *port, v, true);
    }
    unsent = std::move(waiting);
}

// Something the page declared has changed. Run the live cells that use it.
void NotebookBox::run_listeners(Context& ctx, const std::vector<std::string>& changed) {
    for (size_t i = 0; i < cells.size(); ++i) {
        if (!cells[i].entry.live) continue;
        for (const std::string& name : cells[i].listens)
            if (std::find(changed.begin(), changed.end(), name) != changed.end()) {
                run_cell(ctx, i);
                break;
            }
    }
}

// Run a cell, and then any live ones that depend on it. The others aren't run without being
// asked, as one might be slow, or write a file. But they do say if they're out of date.
void NotebookBox::run_with_dependents(Context& ctx, size_t i) {
    run_cell(ctx, i);
    static SCM affected = listener_procedure("glider-affected");
    SCM texts = SCM_EOL;
    for (size_t k = cells.size(); k-- > 0;) texts = scm_cons(to_scheme_text(cells[k].text ? "" : cells[k].entry.source), texts);
    for (SCM l = scm_call_2(affected, texts, scm_from_size_t(i)); scm_is_pair(l); l = scm_cdr(l)) {
        const size_t k = scm_to_size_t(scm_caar(l));
        if (k >= cells.size()) continue;
        if (cells[k].entry.live) run_cell(ctx, k);
        else if (!cells[k].ran.empty() && scm_is_true(scm_cdar(l))) cells[k].outdated = true;
    }
}

void NotebookBox::process(Context& ctx) {
    if (!awake || !session) {
        // Nothing on the page has run yet, but its knobs can be turned already.
        for (const Port& p : inputs)
            if (p.type == Type::Signal && arrived.count(p.key) && input(p.key)->number())
                if (Value* knob = setting(p.name)) *knob = *input(p.key)->number();
        return;
    }
    // Something at our own `in` is for the live cells.
    if (arrived.count(0))
        for (size_t i = 0; i < cells.size(); ++i)
            if (cells[i].entry.live) run_cell(ctx, i);
    if (!part) return;
    std::set<int> theirs = arrived;
    theirs.erase(0);
    if (theirs.empty()) return;
    part->arrived = std::move(theirs);
    part->held = held;
    give_settings();
    part->process(ctx);
    part->arrived.clear();
    take_settings();
    // The rest are for the handlers, and then for any live cells that use them.
    std::vector<std::string> names;
    for (const Port& p : inputs)
        if (p.key != 0 && p.type != Type::Signal && arrived.count(p.key)) names.push_back(p.name);
    run_listeners(ctx, names);
}

// ------------------------------------------------------------ being a box ---

// The declared ports as Scheme data, for our "ports" setting:
//   ((in "freq" "signal" #t "what it's for") (out "note" "number" 1 "...") ...)
// where #t means that arrivals run the box, and the number is a Flow.
static std::string ports_text(const Script& script) {
    static SCM writer = scheme_procedure("glider-write");
    SCM list = SCM_EOL;
    auto add = [&](const char* kind, const Port& p, SCM extra) {
        list = scm_cons(scm_list_5(symbol(kind), to_scheme_text(p.name), to_scheme_text(type_name_of(p.type)), extra,
                                   to_scheme_text(p.about)), list);
    };
    for (size_t i = script.outputs.size(); i-- > 0;) add("out", script.outputs[i], scm_from_int((int)script.outputs[i].flow));
    for (size_t i = script.inputs.size(); i-- > 0;) add("in", script.inputs[i], scm_from_bool(script.inputs[i].triggers));
    return scm_is_null(list) ? "none" : from_scheme_text(scm_call_1(writer, list));
}

// The ports that the page declares. Until it has declared an input it has a plain `in`, and
// until it has declared an output, a plain `out`. Their keys are 0.
void NotebookBox::rebuild_ports() {
    inputs.clear();
    outputs.clear();
    static SCM reader = scheme_procedure("glider-read");
    // Careful here, as in read_cells: this came from a file.
    for (SCM l = scm_call_1(reader, to_scheme_text(str("ports"))); scm_is_pair(l); l = scm_cdr(l)) {
        SCM parts[5];
        int n = 0;
        for (SCM p = scm_car(l); scm_is_pair(p) && n < 5; p = scm_cdr(p)) parts[n++] = scm_car(p);
        if (n < 5 || !scm_is_symbol(parts[0]) || !scm_is_string(parts[1]) || !scm_is_string(parts[2])) continue;
        const std::string name = from_scheme_text(parts[1]);
        Port port{port_key(name), name, type_called(from_scheme_text(parts[2])), true, Flow::Auto, from_scheme_text(parts[4])};
        if (from_scheme_text(scm_symbol_to_string(parts[0])) == "in") {
            port.triggers = scm_is_true(parts[3]);  // so far, only what the declarations say
            inputs.push_back(port);
        } else {
            if (scm_is_signed_integer(parts[3], 0, 2)) port.flow = (Flow)scm_to_int(parts[3]);
            outputs.push_back(port);
        }
    }
    mark_waking_inputs();
    if (sticky) return;
    if (inputs.empty())
        inputs.push_back({0, "in", Type::Any, true, Flow::Auto, "the value `in` stands for; also runs the live cells"});
    if (outputs.empty())
        outputs.push_back({0, "out", Type::Any, true, Flow::Auto,
                           "the result of each cell as it runs, or whatever (emit out value) sends"});
}

// The engine only runs a box when something arrives at an input whose `triggers` is true.
// Anything else is stored until the box next runs. So who might be waiting for an input?
//   1. The declarations, such as (on x ...). The Scheme side works those out, in glider.scm.
//   2. Live cells. Only we know about them, as being live isn't part of a cell's code.
// Without the second, a page could show a live cell that uses `x`, and never wake up to run it.
//
// We start again from what the declarations say each time, rather than only ever adding to
// it, so that an input goes back to being stored when its last live cell is switched off.
void NotebookBox::mark_waking_inputs() {
    for (Port& p : inputs) {
        // (With no script yet, the page has just been opened, and the port came from the file.)
        if (script)
            for (const Port& declared : script->inputs)
                if (declared.name == p.name) p.triggers = declared.triggers;
        for (const Cell& c : cells)
            if (c.entry.live && std::find(c.listens.begin(), c.listens.end(), p.name) != c.listens.end()) p.triggers = true;
    }
}

// Settings go back and forth by name. The part's come after our own.
void NotebookBox::give_settings() {
    for (Setting& theirs : part->settings)
        for (size_t i = own_settings; i < settings.size(); ++i)
            if (settings[i].name == theirs.name && settings[i].value.data.index() == theirs.value.data.index())
                theirs.value = settings[i].value;
}
void NotebookBox::take_settings() {
    settings.resize(own_settings);
    settings.insert(settings.end(), part->settings.begin(), part->settings.end());
    unit = part->unit;
    rewired = rewired || part->rewired;
    part->rewired = false;
    if (part->fire) fire = true;
}

// Find out what part each cell plays.
void NotebookBox::survey() {
    static SCM surveyor = listener_procedure("glider-survey");
    SCM texts = SCM_EOL;
    // What counts is what was last run, not what's being typed.
    for (size_t k = cells.size(); k-- > 0;) texts = scm_cons(to_scheme_text(cells[k].text ? "" : cells[k].ran), texts);
    auto names = [](SCM list) {
        std::vector<std::string> out;
        for (; scm_is_pair(list); list = scm_cdr(list)) out.push_back(from_scheme_text(scm_car(list)));
        return out;
    };
    size_t i = 0;
    for (SCM l = scm_call_1(surveyor, texts); scm_is_pair(l) && i < cells.size(); l = scm_cdr(l), ++i) {
        SCM about = scm_car(l);
        Cell& c = cells[i];
        c.declares = scm_is_true(scm_c_vector_ref(about, 0));
        c.feeds = scm_is_true(scm_c_vector_ref(about, 1));
        c.listens = names(scm_c_vector_ref(about, 2));
        c.names = names(scm_c_vector_ref(about, 3));
        c.has_face = scm_is_true(scm_c_vector_ref(about, 4));
        c.has_sound = scm_is_true(scm_c_vector_ref(about, 5));
    }
}

// Gather the declarations from every cell, and become the box that they describe.
void NotebookBox::build() {
    survey();
    // A cell may have become live, or stopped, without any declaration changing. Then we'd
    // return early below, so do this first. (If they have changed, rebuild_ports does it again.)
    mark_waking_inputs();
    // 1. Has anything changed since last time? Moving a slider, for one, changes nothing here.
    std::string now;
    bool broken = false;
    SCM ids = SCM_EOL, texts = SCM_EOL;
    for (size_t i = cells.size(); i-- > 0;) {
        const Cell& c = cells[i];
        if (c.text || !c.declares) continue;
        broken = broken || !c.entry.error.empty();
        ids = scm_cons(scm_from_int(c.id), ids);
        texts = scm_cons(to_scheme_text(c.ran), texts);
        now += std::to_string(c.id) + ":" + c.ran + "\n";
    }
    if (now.empty()) {
        build_fault = {};
        if (part || !str("ports").empty()) drop_part();
        built.clear();
        return;
    }
    // If a cell went wrong, it says so itself. What we had before carries on.
    if (broken || (now == built && !renewed)) return;

    // 2. Make the box.
    static SCM maker = listener_procedure("glider-page");
    SCM result;
    {
        TimeLimit limit(load_limit);
        result = scm_call_3(maker, session.get(), ids, texts);
    }
    built = now;
    if (scm_is_true(scm_car(result))) {
        build_fault = find_fault(from_scheme_text(scm_car(result)));
        renewed = true;  // so that running any cell tries again
        return;
    }
    build_fault = {};
    if (!adopt(scm_c_vector_ref(scm_cdr(result), 0))) return;

    // 3. (on-start ...) runs if it's new. The page may well have been a box since its first
    //    cell ran, long before you came to write that one.
    const std::string start = from_scheme_text(scm_c_vector_ref(scm_cdr(result), 1));
    if (renewed) part->restart();
    else if (start != starts) part->start_again();
    starts = start;
    renewed = false;
}

// Scheme says where things went wrong as "cell:7:3:0: message", for line 3 of cell 7.
NotebookBox::Fault NotebookBox::find_fault(const std::string& message) const {
    Fault fault{0, message};
    const size_t at = message.find("cell:");
    int id = 0, line = 0, column = 0, used = 0;
    if (at == std::string::npos || std::sscanf(message.c_str() + at, "cell:%d:%d:%d:%n", &id, &line, &column, &used) != 3 || !used)
        return fault;
    size_t rest = message.find_first_not_of(' ', at + used);
    fault.message = rest == std::string::npos ? "" : message.substr(rest);
    fault.cell = id;
    // Lines are only worth mentioning if there's more than one.
    for (const Cell& c : cells) {
        if (c.id != id) continue;
        const size_t first = c.ran.find_first_not_of(" \n\t"), last = c.ran.find_last_not_of(" \n\t");
        if (first != std::string::npos && c.ran.substr(first, last - first).find('\n') != std::string::npos)
            fault.message = "line " + std::to_string(line) + ": " + fault.message;
    }
    return fault;
}

std::string NotebookBox::problem() const {
    if (!build_fault.message.empty()) return build_fault.message;
    return part ? find_fault(part->problem()).message : "";
}

// Become the box that these say, if we can.
bool NotebookBox::adopt(SCM parts) {
    // 1. Our own settings come first, and two can't share a name.
    Script fresh;
    read_definition(fresh, parts);
    for (const Script::Knob& k : fresh.knobs)
        for (size_t i = 0; i < own_settings; ++i)
            if (settings[i].name == k.setting.name) {
                build_fault = {0, "every notebook has a setting called " + k.setting.name + ", so call yours something else"};
                for (const Cell& c : cells)
                    if (std::find(c.names.begin(), c.names.end(), k.setting.name) != c.names.end()) build_fault.cell = c.id;
                return false;
            }

    // 2. The part sees this as a new version of a file, so it keeps its settings and its
    //    sound as far as it can.
    if (!script) script = std::make_shared<Script>();
    read_definition(*script, parts);
    script->name = name;
    script->label = "cell:";
    if (part) {
        give_settings();
        part->update();
    } else {
        part = std::make_unique<ScriptBox>(script, held);
        give_settings();
    }
    about = script->about.empty() ? page_about : script->about;

    // 3. Take on its ports and settings.
    const std::string ports = ports_text(*script);
    if (str("ports") != ports) {
        *setting("ports") = ports;
        changed = true;
    }
    if (part->settings.size() + own_settings != settings.size()) changed = true;
    rebuild_ports();
    take_settings();
    heard = settings;
    reshaped = fire = true;
    return true;
}

void NotebookBox::drop_part() {
    part.reset();
    script.reset();
    starts.clear();
    unit = nullptr;
    about = page_about;
    settings.resize(own_settings);
    *setting("ports") = "";
    rebuild_ports();
    reshaped = rewired = changed = true;
}

void NotebookBox::restored() {
    // Ports follow the code that's running, not what is typed. So if undo leaves that
    // alone, the ports stay as they are. (If not, `lost` will have it all put together again.)
    if (part) {
        read_cells();
        if (!lost) *setting("ports") = ports_text(*script);
        give_settings();
        take_settings();
    } else if (awake && !str("ports").empty()) {
        lost = fire = true;
    }
    rebuild_ports();
}

Box::SoundPort NotebookBox::sound_port(bool output, int key) {
    // Between undo and running again, we may show a port that the part doesn't have.
    if (!part) return {nullptr, 0};
    const std::vector<Port>& theirs = output ? part->outputs : part->inputs;
    for (const Port& p : theirs)
        if (p.key == key && p.type == Type::Signal) return part->sound_port(output, key);
    return {nullptr, 0};
}
void NotebookBox::inner_sounds(std::vector<std::shared_ptr<Unit>>& units, std::vector<Connection>& wires) {
    if (part) part->inner_sounds(units, wires);
}

void NotebookBox::hold(const Script& from, const std::string& code) {
    static SCM splitter = listener_procedure("glider-split");
    cells.clear();
    for (SCM l = scm_call_1(splitter, to_scheme_text(code)); scm_is_pair(l); l = scm_cdr(l)) {
        Cell& c = cells[add_cell(cells.size(), scm_is_true(scm_caar(l)))];
        c.editing = false;
        c.entry.source = c.ran = from_scheme_text(scm_cdar(l));
    }
    write_cells();
    *setting("ports") = ports_text(from);
}

std::string NotebookBox::library_text() const {
    static SCM writer = listener_procedure("glider-library-text");
    SCM list = SCM_EOL;
    for (size_t i = cells.size(); i-- > 0;) {
        const Cell& c = cells[i];
        SCM positions = SCM_EOL;
        for (size_t k = c.controls.size(); k-- > 0;)
            if (c.controls[k].kind != "show") positions = scm_cons(scm_from_double(c.controls[k].position), positions);
        list = scm_cons(scm_cons(scm_from_bool(c.text), scm_cons(to_scheme_text(c.entry.source), positions)), list);
    }
    TimeLimit limit(run_limit);
    SCM result = scm_call_1(writer, list);
    if (scm_is_true(scm_car(result))) throw std::runtime_error(from_scheme_text(scm_car(result)));
    return from_scheme_text(scm_cdr(result));
}

void NotebookBox::wake(Context& ctx) {
    read_cells();
    static SCM is_definition = listener_procedure("glider-definition?");
    static SCM mentions_in = listener_procedure("glider-mentions-in?");
    static SCM maker = listener_procedure("glider-session");
    static SCM keep = listener_procedure("glider-keep!");
    bool ran = false;

    // 1. "Run all" starts with a clean slate. That's the point of it: it shows whether
    //    the page still works without something you defined earlier and then deleted.
    if (all || !session) {
        TimeLimit limit(run_limit);
        session = Kept(scm_call_0(maker));
        for (Cell& c : cells) c.code = Kept();
        renewed = true;
    }
    // Forget what was declared by cells that have gone, so that others can use the names.
    if (lost) {
        SCM ids = SCM_EOL;
        for (const Cell& c : cells)
            if (!c.text) ids = scm_cons(scm_from_int(c.id), ids);
        scm_call_2(keep, session.get(), ids);
    }

    // 2. Opening a document, or running everything. When opening, only definitions, live
    //    cells and those with controls run: enough for the page to work. The rest stays
    //    as it was, since nobody wants last week's (delete-file ...) to happen again.
    std::vector<int> waiting_cells;
    if (all || rousing) {
        bool everything = all;
        survey();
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
            // Nor can one that uses the page's own inputs run until they have been put back.
            if (c.entry.live && !c.listens.empty()) {
                waiting = true;
                waiting_cells.push_back(c.id);
            }
            if (!waiting) run_cell(ctx, i);
            ran = ran || everything || asked;
            // Something wrong? Most of the rest would only fail too. But carry on with those
            // that define things, as when opening, or half of the page's box would be missing.
            if (everything && !c.entry.error.empty()) everything = false;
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

    // 4. Put the box together, if that has changed, and see if it has anything to do.
    if (ran || lost || renewed) build();
    lost = false;
    if (part) {
        part->held = held;
        part->fire = false;
        give_settings();
        part->wake(ctx);
        take_settings();
        // Has a knob moved? Some live cells may use it.
        std::vector<std::string> moved;
        for (size_t i = own_settings; i < settings.size() && i < heard.size(); ++i)
            if (!same_setting(settings[i].value, heard[i].value)) moved.push_back(settings[i].name);
        heard = settings;
        if (!moved.empty()) run_listeners(ctx, moved);

        // Now for those that had to wait. If nothing has arrived yet, they still do.
        for (size_t i = 0; i < cells.size(); ++i) {
            if (std::find(waiting_cells.begin(), waiting_cells.end(), cells[i].id) == waiting_cells.end()) continue;
            const std::vector<std::string>& uses = cells[i].listens;
            const bool ready = std::none_of(inputs.begin(), inputs.end(), [&](const Port& p) {
                return p.type != Type::Signal && !input(p.key) && std::find(uses.begin(), uses.end(), p.name) != uses.end();
            });
            if (ready) run_cell(ctx, i);
        }
    }

    // 5. Now the outputs are there, send whatever was waiting for them.
    send_unsent(ctx);
    unsent.clear();
}

// --------------------------------------------------------------- drawing ---

namespace {

// Edit a cell's source. True if it was edited; `run` says if Shift+Enter was pressed, and
// `leaving` is as for edit_field.
bool edit_source(std::string& text, float width, bool scheme, bool focus, int* landing, bool& run, int& leaving,
                 float& cursor_y) {
    Typist state;
    state.scheme = scheme;
    state.landing = landing;
    if (focus) ImGui::SetKeyboardFocusHere();
    if (!scheme && ImGui::GetActiveID() == ImGui::GetID("##source")) state.paste = pasted_image();
    bool edited = edit_field("##source", text, width, FLT_MAX, scheme, typist, &state, &leaving, &cursor_y);
    run = state.run;
    // A reminder, where it can't get in the way.
    if (text.empty() && ImGui::IsItemActive()) {
        const ImVec2 at = ImGui::GetItemRectMin(), padding = ImGui::GetStyle().FramePadding;
        const float size = ImGui::GetFontSize();
        ImFont* font = fonts().italic ? fonts().italic : ImGui::GetFont();
        ImGui::GetWindowDrawList()->AddText(font, size, ImVec2(at.x + padding.x + size, at.y + padding.y), theme().ink3,
                                            scheme ? SHORTCUT_KEY "+T for text" : SHORTCUT_KEY "+T for Scheme");
    }
    return edited;
}

// The mark to the left of a cell: a ring for Scheme, filled if live, or three short
// lines for text. Clicking it opens the cell's menu.
bool cell_mark(const Cell& cell, float zoom, bool& menu) {
    ImVec2 at = ImGui::GetCursorScreenPos();
    float tall = ImGui::GetTextLineHeight() + ImGui::GetStyle().FramePadding.y * 2;
    bool clicked = ImGui::InvisibleButton("mark", ImVec2(16 * zoom, tall));
    bool over = ImGui::IsItemHovered();
    menu = over && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    ImVec2 c(at.x + 5 * zoom, at.y + tall / 2);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImU32 ink = over ? theme().ink : theme().ink3;
    if (cell.folded) {
        // A triangle pointing at the line, as if to say that there's more.
        const float r = 4 * zoom;
        const ImVec2 a(c.x - r * 0.7f, c.y - r), b(c.x - r * 0.7f, c.y + r), tip(c.x + r, c.y);
        if (cell.entry.live) draw->AddTriangleFilled(a, tip, b, theme().ink);
        else draw->AddTriangle(a, tip, b, ink, 1.2f);
    } else if (cell.text) {
        for (int i = -1; i <= 1; ++i)
            draw->AddLine(ImVec2(c.x - 4 * zoom, c.y + i * 3 * zoom), ImVec2(c.x + 4 * zoom, c.y + i * 3 * zoom), ink);
    } else {
        if (cell.entry.live) draw->AddCircleFilled(c, 4 * zoom, theme().ink);
        draw->AddCircle(c, 4 * zoom, cell.entry.live ? theme().ink : ink, 0, 1.2f);
    }
    if (over)
        ImGui::SetTooltip("%s. Click to %s, right-click for its menu.",
                          cell.text ? "Text" : cell.entry.live ? "Live" : "Scheme", cell.folded ? "unfold it" : "fold it to a line");
    return clicked;
}

// Put a thin border round whatever `contents` draws, so that a group of controls looks like
// one thing. We can't know how big it is until it's drawn, so the border comes last.
template <class F>
void bordered(float zoom, F contents) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float pad = 8 * zoom;
    ImGui::SetCursorScreenPos(ImVec2(at.x + pad, at.y + pad));
    ImGui::BeginGroup();
    contents();
    ImGui::EndGroup();
    const ImVec2 end(ImGui::GetItemRectMax().x + pad, ImGui::GetItemRectMax().y + pad);
    ImGui::GetWindowDrawList()->AddRect(at, end, theme().ink3, 8 * zoom);
    // Tell ImGui about the room we took, border and all.
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(end.x - at.x, end.y - at.y));
}

// The first line of a folded cell, with some dots if there's more.
void draw_folded(const Cell& cell, float width) {
    const std::string& s = cell.entry.source;
    size_t from = s.find_first_not_of(" \n\t");
    if (from == std::string::npos) from = s.size();
    // Leave out the #s of a heading.
    if (cell.text)
        while (from < s.size() && (s[from] == '#' || s[from] == ' ')) ++from;
    const size_t end = std::min(s.find('\n', from), s.size());
    std::string line = s.substr(from, end - from);
    const bool more = s.find_first_not_of(" \n\t", end) != std::string::npos;
    // Shorten it to fit. (Never in the middle of a letter: in UTF-8, bytes that carry on a
    // letter all begin with the bits 10.)
    const std::string dots = " ...";
    bool cut = more;
    while (!line.empty() && ImGui::CalcTextSize((line + (cut ? dots : "")).c_str()).x > width) {
        do line.pop_back();
        while (!line.empty() && (line.back() & 0xC0) == 0x80);
        cut = true;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", (line + (cut ? dots : "")).c_str());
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
            // (SameLine can take a position itself, but inside a group it adds the group's to it.)
            ImGui::SameLine();
            ImGui::SetCursorPosX(left + column);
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

// A cell's sliders and so on, and any knobs or face that it declares. True if there were any.
bool NotebookBox::draw_extras(Cell& c, float width, float zoom) {
    bool any = false;
    if (!c.controls.empty()) {
        any = true;
        ImGui::PushFont(fonts().mono, 0);
        if (draw_controls(c, width, zoom)) c.wanted = fire = true;
        ImGui::PopFont();
    }
    if (!part) return any;
    give_settings();
    bool knobs = false;
    for (const Script::Knob& k : script->knobs)
        knobs = knobs || (k.shown && std::find(c.names.begin(), c.names.end(), k.setting.name) != c.names.end());
    if (knobs) changed |= part->draw_knobs(zoom, &c.names);
    if (c.has_face && script->has_face) changed |= part->draw_picture(zoom);
    take_settings();
    return any || knobs || (c.has_face && script->has_face);
}

// Returns true if anything was changed that should be saved.
bool NotebookBox::draw_cells(float width, float zoom) {
    // 1. There's always an empty cell waiting at the end, except on a sticky note.
    if (!sticky && (cells.empty() || cells.back().text || !blank(cells.back().entry.source))) add_cell(cells.size(), false);
    if (cells.empty()) add_cell(0, true);

    // Changing the list while going through it would be asking for trouble, so
    // requests are noted here and carried out afterwards.
    enum { nothing, remove, up, down, code_below, text_below, image_below, convert } action = nothing;
    size_t subject = 0;
    bool edited = false;
    std::string pasted;
    const float indent = 16 * zoom, inner = width - indent;
    over_mark = false;
    // Is something wrong with the box? Say so in the cell that it's in, or failing that,
    // the last one that has anything to do with it.
    Fault fault = build_fault;
    if (fault.message.empty() && part) fault = find_fault(part->problem());
    if (!fault.message.empty() && std::none_of(cells.begin(), cells.end(), [&](const Cell& c) { return c.id == fault.cell; }))
        for (const Cell& c : cells)
            if (c.declares) fault.cell = c.id;

    for (size_t i = 0; i < cells.size(); ++i) {
        Cell& c = cells[i];
        ImGui::PushID(c.id);
        // Bring a cell that has just run to the top, so that a long answer is read
        // from its beginning. If it's short, this scrolls as far as it will go.
        if (jump && jump_to == c.id)
            ImGui::SetScrollFromPosY(ImGui::GetCursorScreenPos().y - ImGui::GetWindowPos().y, 0.0f);

        // 2. The mark and its menu.
        bool menu = false;
        if (cell_mark(c, zoom, menu)) {
            c.folded = !c.folded;
            c.editing = false;
            edited = true;
        }
        over_mark = over_mark || ImGui::IsItemHovered();
        if (menu) ImGui::OpenPopup("cell");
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
        if (c.folded) {
            ImGui::PushFont(c.text ? nullptr : fonts().mono, 0);
            draw_folded(c, inner);
            ImGui::PopFont();
            if (clicked_on_item()) {
                go_to(i, false);
                edited = true;
            }
        } else if (c.text) {
            // 3. Text shows its Markdown until you click it.
            if (c.editing) {
                edited |= edit_source(c.entry.source, inner, false, focus_here, land, run, leaving, y);
                active = ImGui::IsItemActive();
                if (run || ImGui::IsItemDeactivated()) c.editing = false;
            } else {
                bool on_link = false;
                ImGui::BeginGroup();
                if (blank(c.entry.source)) ImGui::TextDisabled("Click to write.");
                else on_link = draw_markdown(c.entry.source, inner);
                ImGui::EndGroup();
                if (!on_link && clicked_on_item()) {
                    c.editing = true;
                    focus = c.id;
                }
            }
        } else {
            // 4. Scheme. Help can explain our own names as well.
            help_names(&session);
            ImGui::PushFont(fonts().mono, 0);
            edited |= edit_source(c.entry.source, inner, true, focus_here, land, run, leaving, y);
            active = ImGui::IsItemActive();
            // An image isn't Scheme, so give it a cell of its own.
            if (active) pasted = pasted_image();
            if (active && !pasted.empty()) action = image_below, subject = i;
            if (run) {
                c.wanted = fire = true;
                jump = 3;
                jump_to = c.id;
            }
            ImGui::PopFont();
        }
        // Under it, even when it's folded, come its controls, knobs and face, then the answer.
        if (!c.text) {
            const bool extras = !c.controls.empty() || (part && c.has_face) ||
                                (part && std::any_of(script->knobs.begin(), script->knobs.end(), [&](const Script::Knob& k) {
                                     return k.shown && std::find(c.names.begin(), c.names.end(), k.setting.name) != c.names.end();
                                 }));
            if (extras) bordered(zoom, [&] { draw_extras(c, inner - 16 * zoom, zoom); });
            ImGui::PushFont(fonts().mono, 0);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
            draw_answer(c.entry, inner, zoom, c.outdated || c.ran != c.entry.source);
            // A definition has no answer to turn faint, so it needs telling in words.
            if (c.outdated && !c.entry.live && !c.entry.value && c.entry.result.empty() && c.entry.printed.empty() && c.entry.error.empty()) {
                ImGui::PushFont(fonts().italic, 0);
                ImGui::TextDisabled("Out of date: run it again.");
                ImGui::PopFont();
            }
            if (fault.cell == c.id && c.entry.error.empty() && !fault.message.empty()) {
                Entry wrong;
                wrong.error = fault.message;
                draw_answer(wrong, inner, zoom, c.ran != c.entry.source);
            }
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
            while (next < cells.size() && (cells[next].text || cells[next].folded)) ++next;
            if (next < cells.size()) go_to(next, false);
        } else if (leaving) {
            // Step over anything folded.
            size_t next = i + leaving;
            while (next < cells.size() && cells[next].folded) next += leaving;
            if (next < cells.size()) go_to(next, leaving < 0);  // (before the first wraps round to a huge number)
        }
        if (active && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_T, false)) action = convert, subject = i;
    }
    if (jump) --jump;

    // 6. Now rearrange.
    if (action == remove) {
        if (cells[subject].declares) lost = fire = true;
        cells.erase(cells.begin() + subject);
    }
    if (action == up && subject > 0) std::swap(cells[subject], cells[subject - 1]);
    if (action == down && subject + 1 < cells.size()) std::swap(cells[subject], cells[subject + 1]);
    if (action == code_below || action == text_below) focus = cells[add_cell(subject + 1, action == text_below)].id;
    if (action == image_below) {
        // The empty cell at the end of the page will do.
        if (!blank(cells[subject].entry.source)) subject = add_cell(subject + 1, true);
        Cell& c = cells[subject];
        c.text = true;
        c.entry.source = pasted;
        c.editing = false;
        ImGui::ClearActiveID();
    }
    if (action == convert) {
        // Its answer is kept, though not shown, in case it's turned back again.
        Cell& c = cells[subject];
        c.text = !c.text;
        if (c.declares) lost = fire = true;
        // If it was being typed in, it still is: ImGui knows it by the same id.
        c.editing = c.text && (current == c.id || blank(c.entry.source));
        // Two empty cells at the end is one too many.
        if (subject + 2 == cells.size() && !c.text && blank(c.entry.source) && !cells.back().text && blank(cells.back().entry.source))
            cells.pop_back();
    }
    if (edited || action != nothing) write_cells();
    help_names(nullptr);

    bool result = changed;
    changed = false;
    return result;
}

bool NotebookBox::draw_face(float zoom) {
    read_cells();
    resizable = !folded();
    if (folded()) {
        over_mark = false;
        bool any = false;
        for (Cell& c : cells) {
            ImGui::PushID(c.id);
            any |= draw_extras(c, 320 * zoom, zoom);
            ImGui::PopID();
        }
        const std::string wrong = problem();
        const bool stuck = std::any_of(cells.begin(), cells.end(), [](const Cell& c) { return !c.text && !c.entry.error.empty(); });
        if (asleep()) ImGui::TextDisabled("Press Run at the top.");
        else if (!wrong.empty() || stuck) ImGui::TextDisabled("Something's wrong. Double-click the title.");
        else if (!any && !part) ImGui::TextDisabled("Double-click to open.");
        const bool altered = changed;
        changed = false;
        return altered;
    }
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
    // Everything folded gives an outline of the page.
    ImGui::SameLine();
    const bool all_folded = std::all_of(cells.begin(), cells.end(), [](const Cell& c) { return c.folded || blank(c.entry.source); });
    if (pill(all_folded ? "Unfold all" : "Fold all")) {
        for (Cell& c : cells) {
            c.folded = !all_folded && !blank(c.entry.source);
            c.editing = false;
        }
        write_cells();
    }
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
