#include "app.hpp"

#include <algorithm>

#include "imgui_stdlib.h"
#include "inspector.hpp"
#include "notebook.hpp"
#include "theme.hpp"

// Anything that would throw work away goes through here first.
void App::start(Action a) {
    if (doc.dirty) {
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
        path_text = "patches/";
        ask_path = true;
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
    path_text = doc.path.empty() ? "patches/untitled.glider" : doc.path;
    ask_path = true;
}

// The notebook a tab is showing, or nullptr if it's an ordinary canvas.
static NotebookBox* notebook_of(Patch& root, const View& view) {
    Patch* p = view.page ? follow(root, view.route) : nullptr;
    return p ? dynamic_cast<NotebookBox*>(p->find(view.page)) : nullptr;
}

void App::open_tab(std::vector<int> route, int page) {
    for (size_t i = 0; i < views.size(); ++i)
        if (views[i].route == route && views[i].page == page) {
            select = (int)i;
            return;
        }
    View v;
    v.route = std::move(route);
    v.page = page;
    views.push_back(v);
    select = (int)views.size() - 1;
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

// A place to type Scheme that can see and change the patch on show.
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
    ImGui::BeginChild("listener", ImVec2(0, 0));
    if (panel.entries.empty()) {
        ImGui::PushFont(fonts().italic, 0);
        ImGui::TextDisabled("This listener can see and change the patch. Try (boxes), or (help).");
        ImGui::PopFont();
    }
    ImVec2 room = ImGui::GetContentRegionAvail();
    std::string line = draw_transcript(panel, room.x - 8 * ui_scale(), room.y - 4 * ui_scale(), ui_scale());
    ImGui::EndChild();

    if (line.empty()) return;
    if (Patch* p = follow(*doc.root, views[current].route)) panel.entries.push_back(doc.evaluate(*p, line));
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
    // A patch's own Scheme waits for this, so that merely opening a file can't run it. It
    // comes first so that it's never off the edge of a narrow window, and is greyed out
    // instead of vanishing, as otherwise "New" would jump under the mouse.
    ImGui::BeginDisabled(!doc.code_waiting());
    if (pill("Run")) doc.allow_code();
    ImGui::EndDisabled();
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

    ImGui::SameLine(0, 24 * s);
    ImGui::PushFont(fonts().italic, 0);
    ImGui::TextDisabled("%s%s", doc.path.empty() ? "untitled" : doc.path.c_str(), doc.dirty ? "  (unsaved)" : "");
    if (!doc.error.empty()) {
        ImGui::SameLine(0, 24 * s);
        ImGui::Text("Problem: %s", doc.error.c_str());
    }
    ImGui::PopFont();

    // The rule under the header, right across the window.
    float y = ImGui::GetCursorScreenPos().y + 2;
    ImVec2 window = ImGui::GetWindowPos();
    draw->AddLine(ImVec2(window.x, y), ImVec2(window.x + ImGui::GetWindowWidth(), y), theme().ink);
    ImGui::Dummy(ImVec2(0, 6));
}

void App::frame(double now) {
    doc.step(now);

    // --- keyboard shortcuts ---
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal)) save();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) start(Action::Open);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_N, ImGuiInputFlags_RouteGlobal)) start(Action::New);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, ImGuiInputFlags_RouteGlobal)) set_dark(!is_dark());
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
    if (!ImGui::GetIO().WantTextInput) {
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
    // Close tabs whose patch box has gone (deleted, or a different file opened).
    for (size_t i = views.size(); i-- > 1;)
        if (!follow(*doc.root, views[i].route) || (views[i].page && !notebook_of(*doc.root, views[i]))) views.erase(views.begin() + i);

    int opened = 0;
    std::vector<int> opened_from;
    if (ImGui::BeginTabBar("tabs")) {
        int close = -1;
        for (size_t i = 0; i < views.size(); ++i) {
            View& view = views[i];
            std::string label = "top";
            for (size_t n = 0; n < view.route.size(); ++n) label += " / " + std::to_string(view.route[n]);
            if (Patch* p = follow(*doc.root, view.route))
                if (p->owner && !p->owner->library.empty()) label += " " + p->owner->library;
            NotebookBox* notebook = notebook_of(*doc.root, view);
            if (notebook) label = notebook->name;
            // The part after ### is the tab's identity, so renaming is harmless.
            label += "###tab";
            for (int id : view.route) label += "." + std::to_string(id);
            if (view.page) label += "/" + std::to_string(view.page);

            bool keep = true;
            ImGuiTabItemFlags flags = select == (int)i ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(label.c_str(), i == 0 ? nullptr : &keep, flags)) {
                current = (int)i;
                Patch* p = follow(*doc.root, view.route);
                if (p && notebook) {
                    ImGui::PushID(view.page);  // so each page remembers its own scrolling
                    ImGui::BeginChild("page", ImVec2(0, show_panel ? -panel_height * ui_scale() : 0));
                    if (notebook->draw_page()) {
                        notebook->fire = true;
                        doc.changed(*p);
                    }
                    ImGui::EndChild();
                    ImGui::PopID();
                } else if (p) {
                    ImGui::BeginChild("canvas", ImVec2(0, show_panel ? -panel_height * ui_scale() : 0), ImGuiChildFlags_None,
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
    if (opened) {
        // A notebook opens as a page; a patch box as another canvas.
        Patch* p = follow(*doc.root, opened_from);
        if (p && dynamic_cast<NotebookBox*>(p->find(opened))) {
            open_tab(opened_from, opened);
        } else {
            opened_from.push_back(opened);
            open_tab(opened_from);
        }
    }

    // --- dialogs ---
    if (ask_discard) {
        ImGui::OpenPopup("Unsaved changes");
        ask_discard = false;
    }
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Throw away the changes to this patch?");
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
        ImGui::TextUnformatted(saving ? "Save patch as:" : "Open patch:");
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

    // One undo step per action: wait until the mouse is up and no field is being
    // edited, so a whole drag or a whole word counts as one.
    if (!ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) doc.checkpoint();
}
