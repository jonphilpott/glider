// app.hpp - the menu bar, tabs and dialogs around the canvas.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "recovery.hpp"

class App {
public:
    explicit App(std::string library_dir);

    Document doc;
    bool quit = false;

    void toggle_panel();
    void select_tab(int i) { select = i; }
    const Transcript& panel_page() const { return panel; }
    void frame(double now);  // run the document and draw everything once

    // Keep a copy of unsaved work in this folder, and offer whatever earlier runs left there.
    // Without this there's no recovery, which is what we want when just taking a picture.
    void use_recovery(const std::string& folder);

    // ---- a picture of the whole canvas (main.cpp takes it) ----
    std::string picture_file;             // if it isn't "", please take one and call this
    void ask_for_picture();
    ImVec2 picture_size() const;          // how much room it needs
    void draw_picture();                  // instead of frame()
    void picture_taken(const std::string& problem);
    void request_quit();     // asks first if there are unsaved changes

private:
    enum class Action { None, New, Open, Follow, Quit };

    // The code of a library box, open in a tab. Kept if the tab is closed before it's saved.
    struct Code {
        std::string text, saved;   // as it is here, and as it was in the file
        bool changed_elsewhere = false;
        std::string trouble;       // from trying to save it
        double looked = 0;         // when we last checked the file
    };
    std::map<std::string, Code> codes;    // by the name of the box
    void open_code(const std::string& name);
    void save_code(const std::string& name);
    void draw_code(const std::string& name);
    std::string unsaved_code() const;     // the names of any not saved

    // ---- recovery ----
    std::unique_ptr<Recovery> recovery;
    std::vector<Recovery::Found> found;   // what earlier runs left, while we're offering it
    double copy_due = -1;                 // when to write our next copy, or -1
    bool copy_failed = false;             // so as to complain once, and not every few seconds
    void look_after_copy(double now);
    bool write_copy();
    bool recover(const Recovery::Found& from);
    void draw_found();

    std::string readme;                   // the file, for the Help window
    std::string note;                     // good news, shown for a few seconds
    double note_until = 0;

    std::vector<View> views{View{}};  // views[0] is the document itself
    int current = 0;                  // which tab is showing
    int select = -1;                  // a tab we want to switch to
    Action waiting = Action::None;    // held while we ask "discard changes?"
    bool ask_discard = false;
    bool ask_path = false;
    bool saving = false;  // is the path dialog for saving or opening?
    std::string path_text;

    std::string shown;                // the document that `images` has the pictures for
    std::string next_file, next_box;  // for Action::Follow: open this, and go to that box in it
    void follow_link(const std::string& where);
    void show_box(const std::string& name);

    void start(Action a);
    void perform(Action a);
    void draw_header();
    int step_ms = 10;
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
