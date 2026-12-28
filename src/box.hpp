// box.hpp - THE BOX API: the agreement between a box and the rest of Glider.
//
// To make a new kind of box you:
//   1. inherit from Box
//   2. describe its ports and settings in the constructor
//   3. override whichever of process / wake / draw_face you need
//   4. add it to the list in boxes.cpp
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "value.hpp"

struct Group;
class Box;
struct Connection;
class Unit;  // the half of a sound box that lives on the sound thread: see audio.hpp

// How an output behaves when it sends several things at the same instant.
//
//   Value - only the latest matters (a slider position, a picture)
//   Event - every single one matters, in order (the notes of a chord, a bang)
//   Auto  - "whatever I was given": Event if an event made the box run, Value
//           otherwise. This is the default, so a chord can pass through "add"
//           and come out as a chord without "add" knowing anything about it.
enum class Flow { Auto, Value, Event };

struct Port {
    int key;          // stable ID that wires refer to (not the screen position)
    std::string name;
    Type type;
    bool triggers;    // true: a value arriving here runs the box.
                      // false: "store only" - remember it for next time.
    Flow flow = Flow::Auto;  // only meaningful for outputs
    std::string about;       // what it's for, in a few words
};

// A setting is a named number or text that is saved with the document.
struct Setting {
    std::string name;
    Value value;
    std::string about;
};

// What a box is handed when it runs: how it reads inputs and sends outputs.
// This is an "abstract interface": the engine supplies the real implementation,
// so boxes never need to know how wires work.
class Context {
public:
    virtual ~Context() = default;
    virtual void emit(int output_key, Value v) = 0;
    // The time, in seconds, that this is MEANT to be happening. It is not the
    // time on the wall: the screen only refreshes every 16 ms or so, but a clock
    // tick due at 1.125 s sees exactly 1.125 here.
    virtual double now() const = 0;
    // How many seconds ago that was. Sound uses this to put a note exactly where it
    // belongs, instead of wherever the screen refresh happened to fall.
    virtual double late() const { return 0; }
    // Is this because somebody just did something, rather than because time has passed?
    // Then sound shouldn't wait: see When in audio.hpp.
    virtual bool by_hand() const { return false; }
    // Ask for wake() to be called at a later time. Replaces any earlier request.
    virtual void wake_at(double time) = 0;
};

class Box {
public:
    virtual ~Box() = default;

    // ---- identity and layout (saved in the file) ----
    int id = 0;              // unique within its group
    std::string type_name;   // e.g. "clock"
    std::string name;        // e.g. "clock-1", unique within its group. Wires use the
                             // id, so a box can be renamed freely.
    float x = 0, y = 0;      // position on the canvas
    Group* home = nullptr;   // the group we're in

    std::string about;       // what this kind of box does. Not saved: it describes the
                             // type, so it comes from the code.
    std::vector<Port> inputs;
    std::vector<Port> outputs;
    std::vector<Setting> settings;

    bool resizable = false;  // can its corner be dragged? If so, it needs settings called
                             // "width" and "height", where a height of 0 means "whatever
                             // suits the contents". See draw_sized().

    std::vector<std::string> tucked;  // settings that aren't on the face, but in the menu you
                             // get by right-clicking

    // ---- running state (NOT saved) ----
    std::map<int, Value> held;      // latest value seen on each input
    std::set<int> arrived;          // inputs that got something for THIS process() call
    std::map<int, Value> last_out;  // latest value sent from each output
    // Keep only lightweight observations. Large values live in last_out alone.
    struct Observation {
        double time;
        unsigned long long wave;
        bool event;
        std::optional<double> number;
    };
    struct Trace {
        std::deque<Observation> recent;
        std::map<int, std::string> inputs;  // origin at delivery, even if later rewired
    };
    std::map<int, Trace> traces;
    bool fire = false;              // "please call my wake() soon". Set by the UI, and
                                    // whenever a setting is changed from outside.

    // Runs when a triggering input receives something. If two inputs receive
    // something from the same cause, this is called ONCE with both available.
    // If several events arrive at the same instant, it is called once for each.
    virtual void process(Context&) {}

    // Runs after `fire` is set, or at a time requested with wake_at(). For boxes
    // that start things off by themselves (clock, button, number).
    virtual void wake(Context&) {}

    // Our settings were just replaced, by opening a file or by undo. Only needed by a box
    // whose ports depend on them.
    virtual void restored() {}

    // Draw the inside of the box. `zoom` scales any sizes you choose yourself.
    // Return true if you changed a saved setting.
    virtual bool draw_face(float /*zoom*/) { return false; }

    // Only group boxes contain another group; everyone else returns nullptr.
    virtual Group* inner() { return nullptr; }

    // Only for boxes with signal ports: those in synth.cpp, and Scheme boxes that ask.
    std::shared_ptr<Unit> unit;
    // Which unit does one of our signal ports belong to, and what's its number there?
    // Usually they share one unit, and are numbered by their keys.
    struct SoundPort {
        std::shared_ptr<Unit> unit;
        int number;
    };
    virtual SoundPort sound_port(bool /*output*/, int key) { return {unit, key}; }
    // Called before the sound engine first meets our unit, once any settings are loaded.
    virtual void plug_in() {}
    // Main thread. Take the next ordinary value or bang from output 0 of a sound
    // converter, up to (but excluding) the first sample still being rendered.
    virtual bool read_sound(long long /*until*/, long long& /*sample*/, Value&) { return false; }
    // Any more units that we have inside, and how they're wired. If that changes, set
    // `rewired`, and this will be called again.
    virtual void inner_sounds(std::vector<std::shared_ptr<Unit>>&, std::vector<Connection>&) {}
    bool rewired = false;

    // ---- small helpers for box authors ----
    // Every box, port and setting must say what it is for. The hover help, the
    // "add box" menu and (describe ...) all show these, and a test checks for them.
    void add_input(const std::string& name, Type t, const std::string& about, bool triggers = true) {
        inputs.push_back({(int)inputs.size(), name, t, triggers, Flow::Auto, about});
    }
    void add_output(const std::string& name, Type t, const std::string& about, Flow flow = Flow::Auto) {
        outputs.push_back({(int)outputs.size(), name, t, true, flow, about});
    }
    void add_setting(const std::string& name, Value v, const std::string& about = "") {
        settings.push_back({name, std::move(v), about});
    }

    const Value* input(int key) const {
        auto it = held.find(key);
        return it == held.end() ? nullptr : &it->second;
    }
    Value* setting(const std::string& name) {
        for (auto& s : settings)
            if (s.name == name) return &s.value;
        return nullptr;
    }
    // Fetch a setting as a number or text, with a fallback if it's missing.
    double num(const std::string& name, double fallback = 0) {
        Value* v = setting(name);
        return v && v->number() ? *v->number() : fallback;
    }
    std::string str(const std::string& name, const std::string& fallback = "") {
        Value* v = setting(name);
        return v && v->text() ? *v->text() : fallback;
    }
};

// Ports of Scheme boxes, and any port saved by name, are identified by a number
// worked out from the name. It is always large, so it can't be confused with the
// 0, 1, 2... of native boxes or the ids used by groups.
int port_key(const std::string& name);

// Library names are limited to letters, numbers, space, - and _, so that a group
// file can't point outside the library folder.
bool valid_library_name(const std::string& name);

// How small and how large a resizable box can be, before zooming.
constexpr double min_box_width = 100, max_box_width = 1600, min_box_height = 40, max_box_height = 1600;

// Draw the contents of a resizable box, scrolling if they're too tall for it. `most` is
// the tallest it gets if no height is set, and `tall` is where to remember how tall the
// contents were last time. `contents` is given the width it can use, in pixels.
bool draw_sized(Box& box, float zoom, float most, float& tall, const std::function<bool(float)>& contents);

// Edit a setting with the mouse or keyboard; true if it changed.
bool number_widget(Box& box, const char* name, float zoom, float speed = 0.1f);
bool text_widget(Box& box, const char* name, float zoom);
// Paint a grid's cells into a rectangle of the screen (sizes in pixels).
struct ImVec2;
void draw_grid(const Grid& grid, ImVec2 at, float width, float height);

// How the "beep" box makes a noise. main.cpp plugs in the real sound code; the
// tests plug in something silent. `late` is how long ago the note was due.
struct Note;  // in audio.hpp
extern void (*play_note)(const Note& note);

// A line in the list of native boxes. The shelf is its place in the "add box" menu.
struct BoxKind {
    const char* name;
    std::unique_ptr<Box> (*make)();
    const char* shelf;
};
// "2026-12-26-221530", for naming files. Sorted by name, they're in order of age.
std::string time_stamp();
// Create a native box by name; returns nullptr for an unknown name.
std::unique_ptr<Box> make_box(const std::string& type_name);
// Every native box name, and the same arranged for the menu: (shelf, names).
const std::vector<std::string>& box_types();
const std::vector<std::pair<std::string, std::vector<std::string>>>& box_shelves();
// Draw any value in a way that suits its type (used by the "view" box).
void draw_value(const Value& v, float zoom, float width = 0);  // text wraps at `width`
// The same in a few words, on one line.
std::string brief(const Value& v);
