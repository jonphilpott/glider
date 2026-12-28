#include "app.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "emacs.hpp"
#include "help.hpp"
#include "images.hpp"
#include "imgui_stdlib.h"
#include "inspector.hpp"
#include "markdown.hpp"
#include "notebook.hpp"
#include "syntax.hpp"
#include "theme.hpp"

// The README lives beside the library folder. Help shows some of its chapters.
App::App(std::string library_dir) : doc(library_dir), readme((std::filesystem::path(library_dir).parent_path() / "README.md").string()) {}

// Anything that would throw work away goes through here first. Library code belongs to no
// document in particular, so it's only in danger from leaving altogether.
void App::start(Action a) {
    if (doc.dirty || (a == Action::Quit && !unsaved_code().empty())) {
        waiting = a;
        ask_discard = true;
    } else {
        perform(a);
    }
}

void App::perform(Action a) {
    if (a == Action::New) {
        doc.clear();
        views = {View{}};
        current = 0;
    } else if (a == Action::Open) {
        saving = false;
        path_text = "examples/";
        ask_path = true;
    } else if (a == Action::Follow) {
        if (!doc.open(next_file)) return;
        views = {View{}};
        current = 0;
        if (!next_box.empty()) show_box(next_box);
    } else if (a == Action::Quit) {
        quit = true;
    }
}

void App::request_quit() { start(Action::Quit); }

void App::save() {
    if (doc.path.empty()) save_as();
    else doc.save(doc.path);
}

void App::save_as() {
    saving = true;
    path_text = doc.path.empty() ? "examples/untitled.glider" : doc.path;
    ask_path = true;
}

// The notebook a tab is showing, or nullptr if it's an ordinary canvas.
static NotebookBox* notebook_of(Group& root, const View& view) {
    Group* p = view.page ? follow(root, view.route) : nullptr;
    return p ? dynamic_cast<NotebookBox*>(p->find(view.page)) : nullptr;
}

void App::open_tab(std::vector<int> route, int page) {
    for (size_t i = 0; i < views.size(); ++i)
        if (views[i].route == route && views[i].page == page && views[i].code.empty()) {
            select = (int)i;
            return;
        }
    View v;
    v.route = std::move(route);
    v.page = page;
    views.push_back(v);
    select = (int)views.size() - 1;
}

// ----------------------------------------------------------------- links ---

// [words](https://...) opens your browser, [words](other.glider) another document,
// [words](#life-1) goes to a box, and [words](other.glider#life-1) does both.
void App::follow_link(const std::string& where) {
    // 1. The web. A document may have come from someone else, and the desktop will happily open
    //    all sorts of things besides web pages, so these are the only kinds it's asked to.
    for (const char* kind : {"https://", "http://", "mailto:"})
        if (where.rfind(kind, 0) == 0) {
            if (desktop.browse) desktop.browse(where);
            return;
        }
    // 2. A box in this document.
    const size_t hash = where.find('#');
    const std::string file = where.substr(0, hash), box = hash == std::string::npos ? "" : where.substr(hash + 1);
    if (file.empty()) return show_box(box);
    // 3. Another document, looked for from where this one is.
    if (std::filesystem::path(file).extension() != ".glider") {
        doc.error = "links can lead to web pages, .glider files and #boxes, but not " + where;
        return;
    }
    next_file = doc.find_file(file);
    next_box = box;
    if (next_file.empty()) doc.error = "there is no " + file + " beside this document";
    else start(Action::Follow);  // which asks first if there's anything unsaved
}

// Find a box by name, in this group or any inside it. `route` becomes the way to its group.
static Box* find_named(Group& group, const std::string& name, std::vector<int>& route) {
    for (auto& box : group.boxes)
        if (box->name == name) return box.get();
    for (auto& box : group.boxes)
        if (auto* inner = dynamic_cast<GroupBox*>(box.get())) {
            route.push_back(box->id);
            if (Box* found = find_named(*inner->contents, name, route)) return found;
            route.pop_back();
        }
    return nullptr;
}

void App::show_box(const std::string& name) {
    // The same name may be used in several groups, so try the one we're looking at first.
    std::vector<int> route = views[current].route;
    Group* here = follow(*doc.root, route);
    Box* box = here ? find_named(*here, name, route) : nullptr;
    if (!box) {
        route.clear();
        box = find_named(*doc.root, name, route);
    }
    if (!box) {
        doc.error = "there is no box called " + name;
        return;
    }
    open_tab(route);
    View& view = views[select];
    const float s = ui_scale();
    view.selected = {box->id};
    view.wire_selected = false;
    // Near the top left, as a notebook is often taller than the window.
    view.pan = ImVec2(60 * s - box->x * view.zoom * s, 60 * s - box->y * view.zoom * s);
    doc.error.clear();
}

// ----------------------------------------------------------- library code ---
// A box from the library has its code in a file, shared by every box made from it. This is a
// page for editing it, looking and working much like a notebook with one cell.

void App::open_code(const std::string& name) {
    for (size_t i = 0; i < views.size(); ++i)
        if (views[i].code == name) {
            select = (int)i;
            return;
        }
    if (!codes.count(name)) {
        Code c;
        if (!doc.read_code(name, c.text)) {
            doc.error = "cannot read the code of " + name;
            return;
        }
        c.saved = c.text;
        codes[name] = c;
    }
    View v;
    v.code = name;
    views.push_back(v);
    select = (int)views.size() - 1;
}

void App::save_code(const std::string& name) {
    Code& c = codes[name];
    c.trouble = doc.write_code(name, c.text);
    if (!c.trouble.empty()) return;
    c.saved = c.text;
    c.changed_elsewhere = false;
}

std::string App::unsaved_code() const {
    std::string names;
    for (auto& entry : codes)
        if (entry.second.text != entry.second.saved) names += (names.empty() ? "" : ", ") + entry.first;
    return names;
}

void App::draw_code(const std::string& name) {
    Code& c = codes[name];
    const float s = ui_scale();

    // 1. Has some other editor written to the file? If nothing here would be lost, just take
    //    it. Otherwise, it's not for us to say which is right.
    if (ImGui::GetTime() - c.looked > 0.5) {
        c.looked = ImGui::GetTime();
        std::string now;
        if (doc.read_code(name, now) && now != c.saved) {
            if (c.text == c.saved || c.text == now) {
                c.text = c.saved = now;
                c.changed_elsewhere = false;
            } else {
                c.changed_elsewhere = true;
            }
        }
    }

    // 2. The title and buttons.
    const float room = ImGui::GetContentRegionAvail().x, width = std::min(room - 40 * s, 860 * s);
    ImGui::Indent((room - width) / 2);
    ImGui::Dummy(ImVec2(0, 8 * s));
    ImGui::PushFont(fonts().serif, 28 * s);
    ImGui::TextUnformatted(name.c_str());
    ImGui::PopFont();
    bool save = false;
    ImGui::BeginDisabled(c.text == c.saved && !c.changed_elsewhere);
    if (pill(c.changed_elsewhere ? "Save this one" : "Save")) save = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shift+Enter. Every %s box changes at once, in every document.", name.c_str());
    ImGui::SameLine();
    if (pill(c.changed_elsewhere ? "Take the other" : "Undo all changes")) {
        doc.read_code(name, c.saved);
        c.text = c.saved;
        c.changed_elsewhere = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::PushFont(fonts().italic, 0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", c.changed_elsewhere ? "The file has been changed by something else as well."
                              : c.text != c.saved ? "not saved yet"
                                                  : "in the library, for every document to use");
    ImGui::PopFont();

    // 3. What's wrong with it, if anything. The last version that worked is still running.
    const std::string wrong = !c.trouble.empty() ? c.trouble : doc.code_error(name);
    if (!wrong.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextUnformatted(wrong.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Dummy(ImVec2(0, 6 * s));

    // 4. The code. It scrolls by itself, and so keeps the cursor in sight.
    Typist state;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    edit_field("##code", c.text, width, std::max(100 * s, ImGui::GetContentRegionAvail().y - 8 * s), true, typist, &state);
    if (state.run || save) save_code(name);
    ImGui::Unindent((room - width) / 2);
}

// --------------------------------------------------------------- recovery ---

void App::use_recovery(const std::string& folder) {
    recovery = std::make_unique<Recovery>(folder);
    found = recovery->find();
}

bool App::write_copy() {
    Rescue r;
    doc.rescue(r);
    for (auto& entry : codes)
        if (entry.second.text != entry.second.saved) r.code[entry.first] = {entry.second.text, entry.second.saved};
    return recovery->keep(r, doc.drafts_folder());
}

// Called every frame. There should be a copy exactly when there's something to lose.
void App::look_after_copy(double now) {
    if (!recovery) return;
    // 1. Nothing to lose, or leaving on purpose. (You were asked before `quit` was set.)
    if (quit || (!doc.dirty && unsaved_code().empty())) {
        recovery->drop();
        copy_due = -1;
        return;
    }
    // 2. Otherwise, one every few seconds. Turning the document into text is quick, but not so
    //    quick that we'd want to do it for every letter typed.
    const double every = 5;
    if (copy_due < 0) copy_due = now + every;
    if (now < copy_due) return;
    copy_due = now + every;
    const bool fine = write_copy();
    if (!fine && !copy_failed) doc.error = "cannot keep a recovery copy of unsaved work";
    copy_failed = !fine;
}

// Bring back what an earlier run left. False if it's still there to try again.
bool App::recover(const Recovery::Found& from) {
    // 1. Another Glider may have got to it while we were asking.
    Recovery::Claim claim(from);
    if (!claim) {
        doc.error = "another Glider has taken that copy";
        return false;
    }
    // 2. The document. If only library code was unsaved, there isn't one.
    if (!from.rescue.text.empty()) {
        if (!doc.recover(from.rescue, from.folder)) return false;
        views = {View{}};
        current = 0;
    }
    // 3. Library code, each in a tab. Because we keep what the file said back then, the tab
    //    will notice by itself if the file has been changed since.
    for (auto& entry : from.rescue.code) {
        Code c;
        c.text = entry.second.text;
        c.saved = entry.second.saved;
        codes[entry.first] = c;
        open_code(entry.first);
    }
    // 4. Only throw the old copy away once there's a new one, so there's never a moment
    //    without either.
    if (write_copy()) claim.remove();
    doc.note = "recovered, but not saved yet";
    return true;
}

void App::draw_found() {
    if (!found.empty() && !ImGui::IsPopupOpen("Unsaved work")) ImGui::OpenPopup("Unsaved work");
    if (!ImGui::BeginPopupModal("Unsaved work", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("Glider stopped before this was saved:");
    size_t gone = found.size();  // the one to take off the list, if any
    bool done = false;
    for (size_t i = 0; i < found.size(); ++i) {
        const Recovery::Found& f = found[i];
        // 1. What it is.
        std::string what;
        if (!f.rescue.text.empty()) what = f.rescue.path.empty() ? "an untitled document" : f.rescue.path;
        for (auto& entry : f.rescue.code) what += (what.empty() ? "library code: " : ", ") + entry.first;
        ImGui::Separator();
        ImGui::TextUnformatted(what.c_str());
        ImGui::TextDisabled("%s%s", f.when.c_str(), f.file_is_newer ? ". The file has been saved since then." : "");
        // 2. What to do with it. Recovering changes nothing on the disk until you save.
        ImGui::PushID((int)i);
        if (ImGui::Button("Recover")) {
            recover(f);
            done = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            Recovery::Claim claim(f);
            claim.remove();
            gone = i;
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Button("Ask me next time")) done = true;
    if (gone < found.size()) found.erase(found.begin() + gone);
    if (done) found.clear();  // any others are still on the disk, and will be offered next time
    if (found.empty()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// --------------------------------------------------------------- pictures ---
// The whole canvas, including whatever is off the screen. main.cpp calls draw_picture()
// where it would usually call frame(), having pretended that the window is just big enough.

static constexpr float picture_margin = 30;  // in canvas units

void App::ask_for_picture() {
    std::string base = doc.path.empty() ? "untitled" : std::filesystem::path(doc.path).stem().string();
    const std::string start = "pictures/" + base + "-" + time_stamp();
    picture_file = start + ".png";
    std::error_code ec;
    for (int n = 2; std::filesystem::exists(picture_file, ec); ++n) picture_file = start + "-" + std::to_string(n) + ".png";
}

ImVec2 App::picture_size() const {
    const View& v = views[current];
    const float s = ui_scale();
    return ImVec2(std::ceil((v.all_to.x - v.all_from.x + 2 * picture_margin) * s),
                  std::ceil((v.all_to.y - v.all_from.y + 2 * picture_margin) * s));
}

void App::draw_picture() {
    Group* p = follow(*doc.root, views[current].route);
    if (!p) return;
    View view = views[current];  // a copy, so that where you were looking isn't disturbed
    view.zoom = 1;
    view.pan = ImVec2((picture_margin - view.all_from.x) * ui_scale(), (picture_margin - view.all_from.y) * ui_scale());
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("picture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    wait_for_images = true;
    draw_canvas(doc, *p, view, true);
    wait_for_images = false;
    ImGui::End();
    // Boxes that had never been on the screen may have changed size, now that they are.
    views[current].all_from = view.all_from;
    views[current].all_to = view.all_to;
}

void App::picture_taken(const std::string& problem) {
    if (problem.empty()) {
        doc.note = "saved " + picture_file;
        doc.error.clear();
    } else {
        doc.error = problem;
    }
    picture_file.clear();
}

// Make everything bigger or smaller, keeping what's on each canvas in place.
void App::resize_interface(float scale) {
    float before = ui_scale();
    set_ui_scale(scale);
    for (View& v : views) {
        v.pan.x *= ui_scale() / before;
        v.pan.y *= ui_scale() / before;
    }
}

void App::toggle_panel() {
    show_panel = !show_panel;
    panel.focus = show_panel;
}

// The room kept at the bottom of the window for the help line.
static float foot() { return ImGui::GetFontSize() + 14 * ui_scale(); }

// A place to type Scheme that can see and change the canvas on show.
void App::draw_panel() {
    // 1. The rule along the top, which can be dragged to change the height.
    ImVec2 at = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    ImGui::InvisibleButton("split", ImVec2(width, 7 * ui_scale()));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActive()) {
        float most = ImGui::GetWindowHeight() / ui_scale() - 200;
        panel_height = std::clamp(panel_height - ImGui::GetIO().MouseDelta.y / ui_scale(), 80.0f, std::max(80.0f, most));
    }
    ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x + width, at.y), theme().ink);

    // 2. The page itself.
    ImGui::BeginChild("listener", ImVec2(0, -foot()));
    help_names(&doc.panel_names());
    if (panel.entries.empty()) {
        ImGui::PushFont(fonts().italic, 0);
        ImGui::TextDisabled("This listener can see and change the canvas. Try (boxes), or (help).");
        ImGui::PopFont();
    }
    ImVec2 room = ImGui::GetContentRegionAvail();
    std::string line = draw_transcript(panel, room.x - 8 * ui_scale(), room.y - 4 * ui_scale(), ui_scale());
    help_names(nullptr);
    ImGui::EndChild();

    if (line.empty()) return;
    if (Group* p = follow(*doc.root, views[current].route)) panel.entries.push_back(doc.evaluate(*p, line));
}

// The top bar: mark, serif title, pill buttons, the file name, and an ink rule.
void App::draw_header() {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec2 at = ImGui::GetCursorScreenPos();
    const float s = ui_scale();
    draw_glider(draw, ImVec2(at.x + 4 * s, at.y + 2 * s), 24 * s, theme().ink);
    ImGui::Dummy(ImVec2(32 * s, 28 * s));
    ImGui::SameLine();
    ImGui::PushFont(fonts().serif, 22 * s);
    ImGui::TextUnformatted("Glider");
    ImGui::PopFont();
    ImGui::SameLine(0, 24 * s);
    // A document's own Scheme waits for this, so that merely opening a file can't run it. It
    // comes first so that it's never off the edge of a narrow window, and is greyed out
    // instead of vanishing, as otherwise "New" would jump under the mouse.
    ImGui::BeginDisabled(!doc.code_waiting());
    if (pill("Run")) doc.allow_code();
    ImGui::EndDisabled();
    ImGui::SameLine();
    Engine& runtime = doc.runtime();
    if (pill(runtime.paused ? "Resume" : "Pause")) runtime.paused = !runtime.paused;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("F6 pauses ordinary computation. Audio continues.");
    ImGui::SameLine();
    if (pill("New")) start(Action::New);
    ImGui::SameLine();
    if (pill("Open...")) start(Action::Open);
    ImGui::SameLine();
    if (pill("Save")) save();
    ImGui::SameLine();
    if (pill("Save as...")) save_as();
    ImGui::SameLine();
    ImGui::BeginDisabled(!doc.can_undo());
    if (pill("Undo")) doc.undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!doc.can_redo());
    if (pill("Redo")) doc.redo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (pill(is_dark() ? "Light" : "Dark")) set_dark(!is_dark());
    ImGui::SameLine();
    if (pill("-")) resize_interface(ui_scale() - 0.1f);
    ImGui::SameLine();
    if (pill("+")) resize_interface(ui_scale() + 0.1f);
    ImGui::SameLine();
    if (pill("Listener")) toggle_panel();
    ImGui::SameLine();
    if (pill("Help")) toggle_help();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("F1. With the cursor or the mouse on a word of Scheme, goes straight to it.");
    ImGui::SameLine();
    const View& view = views[current];
    Group* shown = view.page || !view.code.empty() ? nullptr : follow(*doc.root, view.route);
    ImGui::BeginDisabled(!shown || shown->boxes.empty());
    if (pill("Picture")) ask_for_picture();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save a picture of the whole canvas, as a PNG file in pictures/.");

    ImGui::SameLine(0, 24 * s);
    ImGui::PushFont(fonts().italic, 0);
    if (!doc.note.empty()) {
        note = doc.note;
        note_until = ImGui::GetTime() + 6;
        doc.note.clear();
    }
    if (ImGui::GetTime() < note_until) ImGui::TextUnformatted(note.c_str());
    else ImGui::TextDisabled("%s%s", doc.path.empty() ? "untitled" : doc.path.c_str(), doc.dirty ? "  (unsaved)" : "");
    if (!doc.error.empty()) {
        ImGui::SameLine(0, 24 * s);
        ImGui::Text("Problem: %s", doc.error.c_str());
    }
    ImGui::PopFont();

    if (runtime.paused) {
        ImGui::Text("Paused   %.4f s   wave %llu", runtime.now(), runtime.waves());
        ImGui::SameLine();
        if (pill("Wave")) runtime.request(Engine::Advance::Wave);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("F7. Process pending input and feedback once at the current time.");
        ImGui::SameLine();
        if (pill("Event")) runtime.request(Engine::Advance::Event);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("F8. Run pending controls or jump to the next scheduled time.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90 * s);
        ImGui::DragInt("##milliseconds", &step_ms, 1, 1, 1000, "%d ms", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        if (pill("Advance")) runtime.request(Engine::Advance::Time, step_ms / 1000.);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Run everything due in this interval. Audio continues independently.");
    }

    // The rule under the header, right across the window.
    float y = ImGui::GetCursorScreenPos().y + 2;
    ImVec2 window = ImGui::GetWindowPos();
    draw->AddLine(ImVec2(window.x, y), ImVec2(window.x + ImGui::GetWindowWidth(), y), theme().ink);
    ImGui::Dummy(ImVec2(0, 6));
}

void App::frame(double now) {
    auto& runtime = doc.runtime();
    if (ImGui::Shortcut(ImGuiKey_F6, ImGuiInputFlags_RouteGlobal)) runtime.paused = !runtime.paused;
    if (runtime.paused) {
        if (ImGui::Shortcut(ImGuiKey_F7, ImGuiInputFlags_RouteGlobal)) runtime.request(Engine::Advance::Wave);
        if (ImGui::Shortcut(ImGuiKey_F8, ImGuiInputFlags_RouteGlobal)) runtime.request(Engine::Advance::Event);
    }
    doc.step(now);
    // Before it's forgotten: F1 asks about whatever was being pointed at in the last frame.
    if (ImGui::Shortcut(ImGuiKey_F1, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverActive)) toggle_help();
    begin_help();
    begin_images();
    if (shown != doc.path) forget_images();  // a different document, so different pictures
    shown = doc.path;
    files.find = [this](const std::string& name) { return doc.find_file(name); };
    files.keep = [this](const std::string& png) { return doc.keep_image(png); };
    links = Links{};

    // --- keyboard shortcuts ---
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal)) {
        // Whatever you're looking at is what you'd expect to be saved.
        const std::string code = views[current].code;
        if (code.empty()) save();
        else save_code(code);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) start(Action::Open);
    // While you're writing, these two mean what they do in Emacs. See emacs.cpp.
    if (!emacs_writing()) {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_N, ImGuiInputFlags_RouteGlobal)) start(Action::New);
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, ImGuiInputFlags_RouteGlobal)) set_dark(!is_dark());
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_L, ImGuiInputFlags_RouteGlobal)) toggle_panel();
    // "+" is on the "=" key, so accept it with or without Shift.
    const ImGuiInputFlags repeat = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat;
    float bigger = 0;
    for (ImGuiKeyChord k : {ImGuiMod_Ctrl | ImGuiKey_Equal, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal,
                            ImGuiMod_Ctrl | ImGuiKey_KeypadAdd})
        if (ImGui::Shortcut(k, repeat)) bigger = 0.1f;
    for (ImGuiKeyChord k : {ImGuiMod_Ctrl | ImGuiKey_Minus, ImGuiMod_Ctrl | ImGuiKey_KeypadSubtract})
        if (ImGui::Shortcut(k, repeat)) bigger = -0.1f;
    if (bigger != 0) resize_interface(ui_scale() + bigger);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_0, ImGuiInputFlags_RouteGlobal)) resize_interface(1);
    // While typing, Ctrl+Z belongs to the text field.
    if (!ImGui::GetIO().WantTextInput && !emacs_writing()) {
        const ImGuiInputFlags held = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, held)) doc.undo();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, held)) doc.redo();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, held)) doc.redo();
    }

    // --- one window filling the screen ---
    ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(screen->WorkPos);
    ImGui::SetNextWindowSize(screen->WorkSize);
    // NoScrollWithMouse: if the header doesn't fit (a small window, a long file name), the
    // wheel would otherwise slide this whole window sideways, instead of the canvas.
    ImGui::Begin("main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse);

    draw_header();

    // --- tabs ---
    // Close tabs whose group box has gone (deleted, or a different file opened).
    for (size_t i = views.size(); i-- > 1;)
        if (!follow(*doc.root, views[i].route) || (views[i].page && !notebook_of(*doc.root, views[i]))) views.erase(views.begin() + i);

    const float below = -foot() - (show_panel ? panel_height * ui_scale() : 0);  // measured from the bottom
    int opened = 0;
    std::vector<int> opened_from;
    if (ImGui::BeginTabBar("tabs")) {
        int close = -1;
        for (size_t i = 0; i < views.size(); ++i) {
            View& view = views[i];
            std::string label = "top";
            for (size_t n = 0; n < view.route.size(); ++n) label += " / " + std::to_string(view.route[n]);
            if (Group* p = follow(*doc.root, view.route))
                if (p->owner && !p->owner->library.empty()) label += " " + p->owner->library;
            NotebookBox* notebook = notebook_of(*doc.root, view);
            if (notebook) label = notebook->name;
            if (!view.code.empty()) label = view.code + (codes[view.code].text != codes[view.code].saved ? " *" : "");
            // The part after ### is the tab's identity, so renaming is harmless.
            label += "###tab";
            for (int id : view.route) label += "." + std::to_string(id);
            if (view.page) label += "/" + std::to_string(view.page);
            if (!view.code.empty()) label += "=" + view.code;

            bool keep = true;
            ImGuiTabItemFlags flags = select == (int)i ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(label.c_str(), i == 0 ? nullptr : &keep, flags)) {
                current = (int)i;
                Group* p = follow(*doc.root, view.route);
                if (!view.code.empty()) {
                    ImGui::PushID(view.code.c_str());
                    ImGui::BeginChild("code", ImVec2(0, below));
                    draw_code(view.code);
                    ImGui::EndChild();
                    ImGui::PopID();
                } else if (p && notebook) {
                    ImGui::PushID(view.page);  // so each page remembers its own scrolling
                    ImGui::BeginChild("page", ImVec2(0, below));
                    if (notebook->draw_page()) {
                        notebook->fire = true;
                        doc.changed(*p);
                    }
                    ImGui::EndChild();
                    ImGui::PopID();
                } else if (p) {
                    ImGui::BeginChild("canvas", ImVec2(0, below), ImGuiChildFlags_None,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
                    opened = draw_canvas(doc, *p, view);
                    if (opened) opened_from = view.route;
                    ImGui::EndChild();
                }
                ImGui::EndTabItem();
            }
            if (!keep) close = (int)i;
        }
        select = -1;
        if (close > 0) views.erase(views.begin() + close);
        ImGui::EndTabBar();
    }
    if (show_panel) draw_panel();
    draw_help_line(ImGui::GetContentRegionAvail().x);
    if (opened) {
        // Notebooks and library boxes open as a page; a group box as another canvas.
        Group* p = follow(*doc.root, opened_from);
        if (auto* script = p ? dynamic_cast<ScriptBox*>(p->find(opened)) : nullptr) {
            open_code(script->script->name);
        } else
        if (p && dynamic_cast<NotebookBox*>(p->find(opened))) {
            open_tab(opened_from, opened);
        } else {
            opened_from.push_back(opened);
            open_tab(opened_from);
        }
    }

    // --- dialogs ---
    draw_found();
    if (ask_discard) {
        ImGui::OpenPopup("Unsaved changes");
        ask_discard = false;
    }
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string code = waiting == Action::Quit ? unsaved_code() : "";
        if (doc.dirty || code.empty()) ImGui::TextUnformatted("Throw away the changes to this document?");
        if (!code.empty()) ImGui::Text("Throw away the changes to library code: %s?", code.c_str());
        if (ImGui::Button("Discard")) {
            ImGui::CloseCurrentPopup();
            perform(waiting);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (ask_path) {
        ImGui::OpenPopup("File");
        ask_path = false;
    }
    if (ImGui::BeginPopupModal("File", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(saving ? "Save document as:" : "Open document:");
        ImGui::SetNextItemWidth(400 * ui_scale());
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool ok = ImGui::InputText("##path", &path_text, ImGuiInputTextFlags_EnterReturnsTrue);
        ok |= ImGui::Button(saving ? "Save" : "Open");
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        if (ok) {
            if (saving) {
                doc.save(path_text);
            } else if (doc.open(path_text)) {
                views = {View{}};
                current = 0;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::End();
    draw_inspector();
    draw_help(readme);
    draw_help_tip();
    if (!links.over.empty()) ImGui::SetTooltip("%s", links.over.c_str());
    if (!links.followed.empty()) follow_link(links.followed);

    // One undo step per action: wait until the mouse is up and no field is being
    // edited, so a whole drag or a whole word counts as one.
    if (!ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) doc.checkpoint();
    look_after_copy(now);
}
