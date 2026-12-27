// app.hpp - the menu bar, tabs and dialogs around the canvas.
#pragma once

#include <string>
#include <vector>

#include "canvas.hpp"

class App {
public:
    explicit App(std::string library_dir) : doc(std::move(library_dir)) {}

    Document doc;
    bool quit = false;

    void toggle_panel();
    void select_tab(int i) { select = i; }
    const Transcript& panel_page() const { return panel; }
    void frame(double now);  // run the patch and draw everything once
    void request_quit();     // asks first if there are unsaved changes

private:
    enum class Action { None, New, Open, Quit };

    std::vector<View> views{View{}};  // views[0] is the top patch
    int current = 0;                  // which tab is showing
    int select = -1;                  // a tab we want to switch to
    Action waiting = Action::None;    // held while we ask "discard changes?"
    bool ask_discard = false;
    bool ask_path = false;
    bool saving = false;  // is the path dialog for saving or opening?
    std::string path_text;

    void start(Action a);
    void perform(Action a);
    void draw_header();
    void save();
    void save_as();
    void open_tab(std::vector<int> route, int page = 0);

    // The listener panel along the bottom.
    bool show_panel = false;
    float panel_height = 240;    // before ui_scale
    Transcript panel;
    void draw_panel();
    void resize_interface(float scale);
};
