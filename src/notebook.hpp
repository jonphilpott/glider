// notebook.hpp - a page of cells, each holding Scheme or some Markdown text.
//
// It is a box like any other: small on the canvas, with an input and an output, or
// opened as a full page in a tab of its own. Edit any cell, press Shift+Enter, and its
// answer appears underneath.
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
};

class NotebookBox : public Box {
public:
    NotebookBox();
    void process(Context& ctx) override;
    void wake(Context& ctx) override;
    bool draw_face(float zoom) override;
    // The full page, in its own tab. Like draw_face, true if something changed.
    bool draw_page();

    // A saved patch can contain code. It must not run just because the file was
    // opened, so a notebook stays asleep until the document lets it start.
    bool asleep();
    void rouse();
    void run_all();                      // from the top, forgetting every definition
    void type(const std::string& code);  // add a cell and run it

    std::vector<Cell> cells;

private:
    Kept session;           // our private Scheme names
    std::string written;    // the "cells" setting as we last read or wrote it
    bool awake = false, rousing = false, all = false;
    bool changed = false;   // we altered our setting, so the patch needs saving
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
