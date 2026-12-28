// notebook.hpp - a page of cells, each holding Scheme or some Markdown text.
//
// It is a box like any other: small on the canvas, with an input and an output, or
// opened as a full page in a tab of its own. Edit any cell, press Shift+Enter, and its
// answer appears underneath.
//
// Cells can also say what sort of box the page is, in the same words as a file in library/:
// (in freq number), (setting ...), (on freq ...), (face ...), (sound ...) and so on. They can
// be spread over as many cells as you like. The page gets those ports, knobs and face, and
// can make sound. Inside, we keep a ScriptBox (script.hpp), the same as those from the
// library, and pass everything on to it. listener.scm explains the Scheme side, under
// "declarations".
#pragma once

#include <string>
#include <vector>

#include "box.hpp"
#include "listener.hpp"

// A control that a cell asked for: (slider ...), (toggle ...), (choice ...) or a box
// put on the page with (show ...). See "controls" in listener.scm.
struct Control {
    std::string kind;
    std::string name;                 // what the cell defines it as, if anything
    double position = 0, low = 0, high = 1;
    double step = 0;                  // 0 for a slider that moves smoothly
    std::vector<std::string> labels;  // the options of a choice
    std::string box;                  // the box to show
};

struct Cell {
    int id = 0;               // so that ImGui can tell cells apart as they move about
    bool text = false;        // Markdown, not Scheme
    Entry entry;              // the source and its answer
    std::string ran;          // the source as it was last run. If they differ, the
                              // answer is out of date, and is drawn faintly.
    std::vector<Control> controls;
    std::vector<double> positions;  // to give the controls next time it runs
    bool interactive = false; // had controls when saved, so run it on opening
    bool editing = false;     // text only: showing the source, not the result
    bool wanted = false;      // please run this
    Kept code;                // if live: the cell, compiled
    bool folded = false;      // show only the first line of the source
    bool outdated = false;    // something it used has changed since it ran. Live cells just run
                              // again, but for the others that's up to you. Not saved.

    // Its part in the box that the page makes. See glider-survey in listener.scm.
    bool declares = false;    // some of the box is in here
    bool feeds = false;       // it defines something that the box uses
    bool has_face = false, has_sound = false;
    std::vector<std::string> names;    // the inputs and settings declared here
    std::vector<std::string> listens;  // those that it uses. If it's live, it runs when they change
};

class NotebookBox : public Box {
public:
    NotebookBox();
    void process(Context& ctx) override;
    void wake(Context& ctx) override;
    bool draw_face(float zoom) override;
    // The full page, in its own tab. Like draw_face, true if something changed.
    bool draw_page();

    // A saved document can contain code. It must not run just because the file was
    // opened, so a notebook stays asleep until the document lets it start.
    bool asleep();
    void rouse();
    void run_all();                      // from the top, forgetting every definition
    void type(const std::string& code);  // add a cell and run it

    std::vector<std::string> images();   // the names of the files that its text shows

    std::vector<Cell> cells;

    // ---- being a box ----
    SoundPort sound_port(bool output, int key) override;
    void inner_sounds(std::vector<std::shared_ptr<Unit>>& units, std::vector<Connection>& wires) override;
    void restored() override;
    bool is_box() const { return part != nullptr; }
    // Folded up on the canvas: only the controls, knobs and faces, and not the page behind them?
    bool folded() { return str("shows") != "page"; }
    // The page as a file for the library, with its text as comments. Throws if it can't be.
    std::string library_text() const;
    // Become a page holding a library file, with that script's ports.
    void hold(const Script& script, const std::string& code);
    std::string problem() const;    // whatever is wrong with the box, if anything
    bool over_mark = false;         // the mouse is over the mark of a cell, which has its own menu
    bool reshaped = false;   // our ports or sounds have changed: the document must look again
    bool sticky = false;     // a sticky note, with no ports of its own

protected:
    std::string page_about;  // what `about` says when we aren't a box

private:
    std::shared_ptr<Script> script;   // what the declarations said, when last they worked
    std::unique_ptr<ScriptBox> part;  // and the box they made
    std::string built;                // the cells it was made from
    std::string starts;               // what it does at the start, to see if that changes
    bool renewed = false;             // every definition was forgotten since
    bool lost = false;                // cells with declarations in have gone, or come back
    struct Fault {                    // something wrong, and the cell it's in (or 0)
        int cell = 0;
        std::string message;
    };
    Fault build_fault;                // why the latest declarations can't be used
    Fault find_fault(const std::string& message) const;
    std::vector<std::pair<std::string, Value>> unsent;  // to outputs that don't exist yet
    std::vector<Setting> heard;       // the settings, when live cells last looked at them
    void survey();
    void build();
    bool adopt(SCM parts);
    void drop_part();
    void rebuild_ports();
    void mark_waking_inputs();        // which inputs run the page when something arrives
    void give_settings();             // from us to the part
    void take_settings();             // and back
    bool draw_extras(Cell& cell, float width, float zoom);
    void send(Context& ctx, const Port& port, const Value& v, bool event);
    void send_unsent(Context& ctx);
    void run_listeners(Context& ctx, const std::vector<std::string>& changed);

    Kept session;           // our private Scheme names
    std::string written;    // the "cells" setting as we last read or wrote it
    bool awake = false, rousing = false, all = false;
    bool changed = false;   // we altered our setting, so the document needs saving
    int next_id = 1;
    int focus = 0;          // the id of the cell to put the cursor in, or 0
    int landing = 0;        // where to put it: 1 for the start, 2 for the end, 0 for anywhere
    int landing_in = 0;     // the cell that's meant for, as the one being left is still
                            // listening for a frame or so, and mustn't take it
    int current = 0;        // the id of the cell last written in
    float cursor_y = 0;     // how far down that cell the cursor is
    int following = 0;      // for this many more frames, keep the cursor in sight
    float height = 0;       // of the cells when last drawn, before zooming
    int jump = 0, jump_to = 0;  // for this many more frames, scroll to this cell

    void read_cells();
    void write_cells();
    size_t add_cell(size_t at, bool text);
    void go_to(size_t i, bool end);
    void follow_cursor(const Cell& cell, float top, float y);
    void run_cell(Context& ctx, size_t i);
    void run_with_dependents(Context& ctx, size_t i);
    void make_live(Cell& cell);
    bool draw_cells(float width, float zoom);
    bool draw_controls(Cell& cell, float width, float zoom);
};

// A notebook that starts with an empty text cell and has no ports: a sticky note.
class NoteBox : public NotebookBox {
public:
    NoteBox();
};
