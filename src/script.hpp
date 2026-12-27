// script.hpp - boxes written in Scheme.
//
// Each library/NAME.scm file defines a kind of box called NAME. The Scheme half of
// the machinery, including everything a box author can use, is scheme/glider.scm.
#pragma once

#include <libguile.h>

#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "box.hpp"
#include "patch.hpp"

// GARBAGE COLLECTION. Scheme frees memory by itself once nothing refers to it. To
// find out, it searches its own data and our stack (local variables), but it can't
// see inside C++ objects made with "new". So anything Scheme-owned that we keep in
// an object must be registered, or it could vanish while we still need it. A Kept
// does that for as long as it exists.
class Kept {
public:
    Kept() = default;
    explicit Kept(SCM value) : it(scm_gc_protect_object(value)), set(true) {}
    ~Kept() { drop(); }
    Kept(const Kept&) = delete;
    // "Moving" hands the value from one Kept to another without copying it.
    Kept(Kept&& other) noexcept { swap(other); }
    Kept& operator=(Kept&& other) noexcept {
        swap(other);
        return *this;
    }
    explicit operator bool() const { return set; }
    SCM get() const { return it; }

private:
    SCM it = SCM_BOOL_F;
    bool set = false;
    void swap(Kept& other) {
        std::swap(it, other.it);
        std::swap(set, other.set);
    }
    void drop() {
        if (set) scm_gc_unprotect_object(it);
        set = false;
    }
};

// Start Guile (safe to call repeatedly) and fetch one of glider.scm's procedures.
void start_scheme();
SCM scheme_procedure(const char* name);
SCM listener_procedure(const char* name);  // the same, from listener.scm
SCM to_scheme_text(const std::string& s);
std::string from_scheme_text(SCM s);

// Values cross between the two languages in a few plain shapes; these match
// value->plain and plain->value in glider.scm.
SCM to_scheme(const Value& v);
Value from_scheme(SCM s);
// Is it the very same value? Lists, grids and things are compared by identity, which
// is quick, and enough because they never change once sent.
bool same_value(const Value& a, const Value& b);

// A Scheme value that C++ can't look inside.
struct Thing {
    explicit Thing(SCM s) : it(s) {}
    Kept it;
    mutable std::string text;  // how it prints, worked out the first time it's needed.
                               // ("mutable": may change even in a const Thing.)
};
std::string thing_text(const Thing& t);

// Anything that runs Scheme must have one of these alive while it does: after `ms`
// milliseconds the Scheme code is stopped with an error.
struct TimeLimit {
    explicit TimeLimit(int ms);
    ~TimeLimit();
};
const int run_limit = 1000;    // for a box to do its work
const int load_limit = 10000;  // for compiling a file

// What one .scm file says. Shared by every box made from it.
struct Script {
    std::string name, file;
    std::string error;       // why the latest version of the file won't load, or ""
    Kept definition;         // the last version that DID load, if there was one
    int version = 0;         // goes up each time a new version loads
    std::string about;
    std::vector<Port> inputs, outputs;
    struct Knob {
        Setting setting;
        bool shown;
    };
    std::vector<Knob> knobs;
    bool has_face = false, has_mouse = false;

    long long stamp = 0;     // the file's modification time and size when last read
    long long size = -1;
};

class ScriptBox : public Box {
public:
    explicit ScriptBox(std::shared_ptr<Script> s);
    void process(Context& ctx) override;
    void wake(Context& ctx) override;
    bool draw_face(float zoom) override;

    // The file has never loaded properly, so we don't even know our own ports.
    bool broken() const { return version == 0; }
    // Switch to the script's newest version, keeping our state.
    void update();
    // Start again from scratch.
    void restart();

    const std::shared_ptr<Script> script;
    std::string error;    // the last thing that went wrong while running

private:
    int version = 0;      // which version of the script we are running
    Kept instance;        // our own set of Scheme variables
    bool halted = false;  // took too long, so don't run again until changed
    bool starting = true;
    double due = -1;      // when we asked to be woken, or -1

    std::map<int, Value> given;       // the inputs, as Scheme last saw them
    std::vector<Setting> known;       // and the settings
    struct Mouse {
        int kind;  // 0 press, 1 drag, 2 release
        double x, y;
    };
    std::deque<Mouse> mouse;
    double mouse_x = 0, mouse_y = 0;
    bool changed_by_mouse = false;    // a mouse handler altered a setting

    struct Shape {
        int kind;
        float a, b, c, d;
        int fill, stroke;
        Value extra;
    };
    std::vector<Shape> shapes;        // the recorded drawing of our face
    float face_width = 0, face_height = 0;
    bool redraw = true;

    void create(SCM old_instance);
    void run(Context& ctx, int operation, SCM arrived, double x = 0, double y = 0);
    SCM news();
    void record_face();
    void paint_face(float zoom);
};

// The folder of .scm files.
class Scripts {
public:
    explicit Scripts(std::string folder) : folder(std::move(folder)) {}
    // Create a box, or nullptr if there is no such file.
    std::unique_ptr<Box> make(const std::string& name);
    std::vector<std::string> names() const;
    // What a kind of box does, in a few words. Reads the file but doesn't run it.
    std::string about(const std::string& name);
    // Re-read any files that have changed. True if there were any.
    bool refresh();

private:
    std::string folder;
    std::map<std::string, std::shared_ptr<Script>> loaded;
    std::map<std::string, std::pair<long long, std::string>> abouts;  // file time, words
};
