// document.hpp - the open document, its library, and saving/loading.
// Nothing here draws anything, so it can all be tested without a window.
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "engine.hpp"
#include "listener.hpp"
#include "group.hpp"
#include "recovery.hpp"
#include "script.hpp"

class NotebookBox;

// Read or write a whole file. Writing is all or nothing: a crash half-way leaves the old one.
bool write_file(const std::string& file, const std::string& text);
bool read_file(const std::string& file, std::string& text);

class Document {
public:
    explicit Document(std::string library_dir);
    ~Document();
    Document(const Document&) = delete;

    std::unique_ptr<Group> root;
    std::string path;    // "" until saved or opened
    std::string error;   // last problem or warning, for the status bar
    std::string note;    // good news, for the same place. The app shows it and clears it.
    bool dirty = false;  // unsaved changes?

    void clear();
    bool open(const std::string& file);
    // For the recovery copy (recovery.hpp): put whatever is unsaved into `r`, and later take it
    // back out. `folder` is where the copy was, in case there are images with it.
    void rescue(Rescue& r) const;
    bool recover(const Rescue& r, const std::string& folder);
    const std::string& drafts_folder() const { return drafts; }
    bool save(const std::string& file);
    void step(double now);
    Engine& runtime() { return engine; }

    // Tell the document that boxes, wires or settings in `where` were edited.
    void changed(Group& where);

    // Remains available when another document is opened.
    std::string box_clipboard;
    bool clipboard_pending = false;
    std::string copy_boxes(const Group& from, const std::set<int>& ids) const;
    std::set<int> paste_boxes(Group& into, const std::string& text, float x, float y, bool pending = false);
    GroupBox* group_boxes(Group& where, const std::set<int>& ids, float bottom);

    // ---- undo ----
    // Call when the user has finished doing something (let go of the mouse, left
    // a text field). If anything changed since last time, that's one undo step.
    void checkpoint();
    bool undo();
    bool redo();
    bool can_undo() const { return at > 0; }
    bool can_redo() const { return at + 1 < history.size(); }

    // ---- making boxes ----
    // Any kind of box by name, native or Scheme; nullptr if there's no such thing.
    std::unique_ptr<Box> make_box(const std::string& type_name);
    // The Scheme boxes in the library folder.
    std::vector<std::string> script_names() const;
    // Their code, so it can be edited here. write_code returns what went wrong, or "".
    bool read_code(const std::string& name, std::string& text) const;
    std::string write_code(const std::string& name, const std::string& text);
    std::string code_error(const std::string& name) const { return scripts.error(name); }
    // A notebook with a (box ...) in it can become a file in the library, and a box from the
    // library can become a notebook, with its code in the document.
    bool save_to_library(NotebookBox& page, const std::string& name);
    NotebookBox* bring_code_in(Group& where, ScriptBox& box);
    // What a kind of box does, for the "add box" menu.
    std::string about_type(const std::string& type);

    // ---- files that go with the document ----
    // Pasted images are kept in a folder called "images" beside it. If it hasn't been saved
    // yet there's no such place, so they wait in a temporary one until it is.
    std::string keep_image(const std::string& png);  // returns its name, or "" and sets `error`
    // Where the file that a link or an image names really is, or "" if there isn't one.
    std::string find_file(const std::string& name) const;

    // ---- the listener panel (commands.cpp) ----
    // Run a line that can see and change `where`. Afterwards, `where` may have been
    // replaced by a new copy, so look it up again.
    Entry evaluate(Group& where, const std::string& source);
    const Kept& panel_names() const { return panel_session; }  // what's been defined there

    // ---- code inside documents (commands.cpp) ----
    // A document can hold Scheme, inside its notebooks. Just opening a file
    // must never run it, so those boxes wait until the user says so.
    bool code_waiting();
    void allow_code();

    // ---- the library of reusable groups ----
    // Edits to library groups update every open copy at once, but only reach the
    // disk when the document is saved.
    std::vector<std::string> library_names() const;
    bool save_to_library(Group& parent, GroupBox& box, const std::string& name);
    GroupBox* add_from_library(Group& into, const std::string& name);
    void detach_from_library(Group& parent, GroupBox& box);

    // ---- text form ----
    std::string to_text(const Group& p) const;
    // `in_use` holds the library groups we are already inside, so that a group
    // can't contain itself and recurse for ever.
    std::unique_ptr<Group> from_text(const std::string& text, std::set<std::string> in_use);

private:
    // Everything needed to go back to an earlier moment, as text.
    struct Snapshot {
        std::string text;
        std::map<std::string, std::string> library;
    };

    std::string library_dir;
    Scripts scripts;
    Engine engine;
    bool stale = true;  // does the engine need rebuilding?
    double last_time = 0;

    Kept panel_session;        // the names defined in the listener panel
    bool code_allowed = true;  // may notebooks run?
    struct Sending {
        Group* group;
        int box, key;
        Value value;
    };
    void apply(Group& where, SCM change, std::vector<Sending>& sendings);
    void rouse_notebooks();
    void introduce_boxes();

    // Library groups in use, by name: our version, and what is on the disk.
    std::map<std::string, std::string> library, on_disk;

    std::vector<Snapshot> history;  // history[at] is the present
    size_t at = 0;
    bool unrecorded = false;  // changed since the last checkpoint?
    Snapshot saved;           // as it was when last saved or opened

    std::vector<std::string> warnings;  // collected while loading

    std::string drafts;  // the temporary folder, once there is one
    bool make_drafts();
    bool carry_images(const Group& from, const std::string& folder) const;

    std::string library_file(const std::string& name) const;
    const std::string& library_text(const std::string& name);
    void sync_library(GroupBox& edited);
    void reload_scripts();
    std::unique_ptr<Group> read_group(SCM form, const std::set<std::string>& in_use);
    std::unique_ptr<Group> load_library_group(const std::string& name, const std::set<std::string>& in_use,
                                              std::string& reason);
    Snapshot snapshot() const;
    void start_history();
    bool restore(const Snapshot& s);
    void report_warnings();
};
