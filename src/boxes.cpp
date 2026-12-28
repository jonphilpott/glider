// boxes.cpp - the built-in boxes. Each is also a worked example of the Box API.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <random>

#include "audio.hpp"
#include "box.hpp"
#include "controls.hpp"
#include "data.hpp"
#include "drawing.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "notebook.hpp"
#include "group.hpp"
#include "synth.hpp"
#include "theme.hpp"

// ---------------------------------------------------------- names and keys ---

// "FNV-1a", a well-known small hash: it stirs the letters of the name into a
// number, so that different names very nearly always give different numbers.
int port_key(const std::string& name) {
    uint32_t h = 2166136261u;
    for (unsigned char c : name) h = (h ^ c) * 16777619u;
    return (int)((h & 0x3fffffff) | 0x40000000);  // large, but never negative
}

bool valid_library_name(const std::string& name) {
    for (unsigned char c : name)
        if (!std::isalnum(c) && c != '-' && c != '_' && c != ' ') return false;
    return !name.empty();
}

std::string time_stamp() {
    const std::time_t now = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d-%H%M%S", std::localtime(&now));
    return text;
}

// ---------------------------------------------------------------- widgets ---
// Little helpers that edit a setting and report whether it changed.

bool number_widget(Box& box, const char* name, float zoom, float speed) {
    Value* v = box.setting(name);
    double d = box.num(name);
    ImGui::SetNextItemWidth(90 * zoom);
    if (!v) return false;
    bool changed = ImGui::DragScalar(name, ImGuiDataType_Double, &d, speed, nullptr, nullptr, "%g");
    underline(90 * zoom);
    if (changed) *v = std::isfinite(d) ? d : 0.0;
    return changed;
}

bool text_widget(Box& box, const char* name, float zoom) {
    Value* v = box.setting(name);
    std::string s = box.str(name);
    ImGui::SetNextItemWidth(90 * zoom);
    if (!v) return false;
    bool changed = ImGui::InputText(name, &s);
    underline(90 * zoom);
    if (changed) *v = s;
    return changed;
}

bool draw_sized(Box& box, float zoom, float most, float& tall, const std::function<bool(float)>& contents) {
    const float width = (float)std::clamp(box.num("width", 300), min_box_width, max_box_width) * zoom;
    const bool chosen = box.num("height") > 0;  // or left to suit the contents?
    if (chosen) most = (float)std::clamp(box.num("height"), min_box_height, max_box_height);
    const ImVec2 start = ImGui::GetCursorScreenPos();

    // Anything too tall scrolls, rather than stretching the box down the canvas. While
    // it fits, it's drawn directly, so the box can still be dragged by it.
    const bool scrolls = tall > most;
    if (scrolls) {
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 10 * zoom);
        ImGui::BeginChild("contents", ImVec2(width, most * zoom));
    }
    bool changed = false;
    // Out of sight, ImGui skips the contents, and we'd measure nothing.
    if (!ImGui::GetCurrentWindow()->SkipItems) {
        const float top = ImGui::GetCursorPosY();
        changed = contents(scrolls ? width - 14 * zoom : width);
        tall = (ImGui::GetCursorPosY() - top) / zoom;
    }
    if (scrolls) {
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (chosen) {
        // Contents smaller than the box: leave the rest blank.
        ImGui::SetCursorScreenPos(ImVec2(start.x + width, start.y + most * zoom));
        ImGui::Dummy(ImVec2(0, 0));
    }
    return changed;
}

// ------------------------------------------------------------------ boxes ---

// Press it (or send it anything) and it says "go".
struct ButtonBox : Box {
    ButtonBox() {
        about = "Sends a bang when you press it, or when anything arrives.";
        add_input("in", Type::Bang, "press the button");
        add_output("bang", Type::Bang, "one for every press", Flow::Event);
    }
    void wake(Context& ctx) override { ctx.emit(0, Bang{}); }
    void process(Context& ctx) override { ctx.emit(0, Bang{}); }
    bool draw_face(float zoom) override {
        // A pill-shaped, outlined button.
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 100.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button("bang", ImVec2(60 * zoom, 0))) fire = true;
        ImGui::PopStyleVar(2);
        return false;  // pressing a button changes nothing that gets saved
    }
};

struct NumberBox : Box {
    NumberBox() {
        about = "A number you can drag, or double-click to type.";
        add_input("set", Type::Any, "a number replaces this one; anything else sends it again");
        add_output("value", Type::Number, "the number, whenever it changes");
        add_setting("value", 0.0, "the number");
        fire = true;  // announce our value when first created or loaded
    }
    void wake(Context& ctx) override { ctx.emit(0, num("value")); }
    void process(Context& ctx) override {
        // A number replaces our value; a bang just repeats it.
        if (const Value* in = input(0))
            if (in->number()) *setting("value") = *in->number();
        ctx.emit(0, num("value"));
    }
    // Changing a setting makes the canvas set `fire`, so wake() then announces
    // the new value. Faces don't need to do anything about it.
    bool draw_face(float zoom) override { return number_widget(*this, "value", zoom); }
};

struct ClockBox : Box {
    double next = -1;  // when the next tick is due, or -1 if stopped
    ClockBox() {
        about = "Sends a bang at regular intervals, with exact timing.";
        add_output("bang", Type::Bang, "one per tick", Flow::Event);
        add_setting("seconds", 0.5, "the time between ticks");
        add_setting("running", 1.0, "1 to run, 0 to stop");
        fire = true;  // start as soon as we are created or loaded
    }
    // Called when a tick is due, and also when someone edits our settings.
    void wake(Context& ctx) override {
        if (num("running") == 0) {
            next = -1;
            return;
        }
        double interval = std::max(0.001, num("seconds", 0.5));
        // Just switched on: tick as soon as we can, but as something timed and not by hand,
        // or the sound of the first tick would come early compared with all the others.
        if (next < 0) next = ctx.now() + 0.0005;
        if (ctx.now() >= next && !ctx.by_hand()) {
            ctx.emit(0, Bang{});
            // Count on from when this tick was DUE, so errors never build up.
            next += interval;
        }
        // If the clock was just made faster, don't sit out the old long wait.
        next = std::min(next, ctx.now() + interval);
        ctx.wake_at(next);
    }
    bool draw_face(float zoom) override {
        bool running = num("running") != 0;
        bool changed = number_widget(*this, "seconds", zoom, 0.01f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);  // so the empty box is visible
        if (ImGui::Checkbox("running", &running)) {
            *setting("running") = running ? 1.0 : 0.0;
            changed = true;
        }
        ImGui::PopStyleVar();
        return changed;
    }
};

struct CounterBox : Box {
    double count = 0;
    CounterBox() {
        about = "Counts how many things have arrived.";
        add_input("count", Type::Bang, "add one");
        add_input("reset", Type::Bang, "back to 0");
        add_output("n", Type::Number, "the count so far");
    }
    void process(Context& ctx) override {
        if (arrived.count(1)) count = 0;
        else if (arrived.count(0)) count += 1;
        ctx.emit(0, count);
    }
    bool draw_face(float) override {
        ImGui::Text("%g", count);
        return false;
    }
};

// Two triggering inputs: a good demonstration that a box runs once even when
// both inputs change together.
struct AddBox : Box {
    AddBox() {
        about = "Adds two numbers.";
        add_input("a", Type::Number, "the first number");
        add_input("b", Type::Number, "the second number");
        add_output("sum", Type::Number, "a + b");
    }
    void process(Context& ctx) override {
        double sum = 0;
        for (int i = 0; i < 2; ++i)
            if (const Value* v = input(i))
                if (v->number()) sum += *v->number();
        ctx.emit(0, sum);
    }
};

struct RegionBox : Box {
    RegionBox() {
        about = "A named area behind boxes. Drag its lower right corner to resize.";
        add_setting("width", 440.0, "width");
        add_setting("height", 320.0, "height");
        add_setting("colour", std::string("blue"), "paper");
    }
};

// Named after the object in Pure Data, where it is short for MIDI to frequency.
struct MtofBox : Box {
    MtofBox() {
        about = "Turns a MIDI note number into a pitch in Hz.";
        add_input("note", Type::Number, "60 is middle C, and each semitone is 1. Fractions are fine");
        add_output("hz", Type::Number, "its pitch: 69 is 440 Hz");
    }
    void process(Context& ctx) override {
        const Value* v = input(0);
        // Each octave is 12 notes, and doubles the frequency.
        if (v && v->number()) ctx.emit(0, 440 * std::pow(2.0, (*v->number() - 69) / 12));
    }
};

// A random grid, so there is something two-dimensional to look at.
struct NoiseBox : Box {
    std::mt19937 rng{std::random_device{}()};  // a good random number generator
    NoiseBox() {
        about = "Makes a square grid of random cells.";
        add_input("go", Type::Bang, "make a new grid");
        add_output("grid", Type::Grid, "the cells, each 0 or 1");
        add_setting("size", 16.0, "cells along each side, up to 128");
        add_setting("density", 0.4, "the share of cells that are alive, 0 to 1");
    }
    void process(Context& ctx) override {
        auto grid = std::make_shared<Grid>();
        grid->width = grid->height = (int)std::clamp(num("size", 16), 1.0, 128.0);
        std::bernoulli_distribution alive(std::clamp(num("density", 0.4), 0.0, 1.0));
        grid->cells.resize((size_t)grid->width * grid->height);
        for (auto& cell : grid->cells) cell = alive(rng);
        ctx.emit(0, GridPtr(std::move(grid)));
    }
    bool draw_face(float zoom) override {
        bool size = number_widget(*this, "size", zoom, 1.0f);
        bool density = number_widget(*this, "density", zoom, 0.01f);
        return size || density;
    }
};

struct ViewBox : Box {
    float tall = 0;  // how tall the contents were when last drawn, before zooming
    ViewBox() {
        about = "Shows whatever arrives.";
        add_input("show", Type::Any, "anything at all");
        add_setting("width", 274.0, "how wide it can be on the canvas");
        add_setting("height", 0.0, "how tall it is, or 0 to suit what it's showing");
        resizable = true;
    }
    bool draw_face(float zoom) override {
        const Value* v = input(0);
        // Words scroll once there are a few lines, but half a drawing is no use to anyone.
        return draw_sized(*this, zoom, v && v->drawing() ? 600 : 200, tall, [&](float width) {
            if (!v) {
                ImGui::TextDisabled("nothing yet");
                return false;
            }
            float picture = zoom;
            if (num("height") > 0) {
                // Make a picture as large as will fit. Half a pixel less than the room there
                // is keeps rounding from making it "too tall", and scrolling.
                const float room = (float)std::clamp(num("height"), min_box_height, max_box_height) * zoom -
                                   ImGui::GetStyle().ItemSpacing.y - 0.5f;
                auto fit = [&](float w, float h) { return w > 0 && h > 0 ? std::max(0.01f, std::min(width / w, room / h)) : zoom; };
                // draw_value makes the longer side of a grid 160 pixels at a zoom of 1.
                if (auto* g = v->grid())
                    picture = fit((float)(*g)->width, (float)(*g)->height) * std::max((*g)->width, (*g)->height) / 160;
                if (auto* d = v->drawing()) picture = fit((*d)->width, (*d)->height);
            }
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
            draw_value(*v, picture, width);
            ImGui::PopTextWrapPos();
            return false;
        });
    }
};

void (*play_note)(const Note& note) = nullptr;

// A crude beep, so that timing can be judged by ear.
struct BeepBox : Box {
    BeepBox() {
        about = "Plays a plain beep, with nothing to set up. For proper sound, start with pluck or osc, and a speaker.";
        add_input("note", Type::Number, "play this MIDI note: 60 is middle C");
        add_setting("seconds", 0.3, "how long a note lasts");
        add_setting("volume", 0.3, "0 to 1");
    }
    void process(Context& ctx) override {
        const Value* v = input(0);
        if (!v || !v->number() || !play_note) return;
        play_note({*v->number(), num("seconds"), num("volume"), ctx.late(), ctx.by_hand()});
    }
    bool draw_face(float zoom) override {
        bool seconds = number_widget(*this, "seconds", zoom, 0.01f);
        bool volume = number_widget(*this, "volume", zoom, 0.01f);
        return seconds || volume;
    }
};

// ------------------------------------------------ boxes used inside groups ---
// "in" and "out" do nothing when run: the engine sees straight through them.

struct InBox : Box {
    InBox() {
        about = "Inside a group: makes an input on the group box.";
        add_output("from outside", Type::Any, "whatever reaches the group box here");
        add_setting("name", "in", "what to call the input");
    }
    bool draw_face(float zoom) override { return text_widget(*this, "name", zoom); }
};

struct OutBox : Box {
    OutBox() {
        about = "Inside a group: makes an output on the group box.";
        add_input("to outside", Type::Any, "sent out of the group box here");
        add_setting("name", "out", "what to call the output");
    }
    bool draw_face(float zoom) override { return text_widget(*this, "name", zoom); }
};

// Like "in", but the value is typed into the group box on the outside, so each
// copy of a group can be set up differently.
struct ParamBox : Box {
    ParamBox() {
        about = "Inside a group: makes a setting on the group box, so each copy can differ.";
        add_output("value", Type::Any, "the setting, whenever it changes");
        add_setting("name", "param", "what to call the setting");
        add_setting("default", 0.0, "its value until someone changes it");
        fire = true;
    }
    void wake(Context& ctx) override {
        // refresh_ports() leaves the outer box's value under the key -1.
        const Value* outer = input(-1);
        ctx.emit(0, outer ? *outer : *setting("default"));
    }
    bool draw_face(float zoom) override {
        bool name = text_widget(*this, "name", zoom);
        bool def = number_widget(*this, "default", zoom);
        return name || def;
    }
};

// ------------------------------------------------------------- placeholder ---

bool MissingBox::draw_face(float) {
    ImGui::TextDisabled("missing");
    return false;
}

// ---------------------------------------------------------------- registry ---

template <class T>
static std::unique_ptr<Box> create() {
    return std::make_unique<T>();
}

// To add a box, add one line here. (Sliders and
// so on are listed in controls.cpp, and those that make sound in synth.cpp.) The
// menu shows the shelves in the order they first appear.
static const BoxKind registry[] = {
    {"button", create<ButtonBox>, "control"},   {"number", create<NumberBox>, "control"},
    {"clock", create<ClockBox>, "time"},        {"counter", create<CounterBox>, "time"},
    {"add", create<AddBox>, "values"},          {"mtof", create<MtofBox>, "values"},
    {"noise", create<NoiseBox>, "values"},      {"view", create<ViewBox>, "values"},
    {"region", create<RegionBox>, "pages"},
    {"notebook", create<NotebookBox>, "pages"}, {"note", create<NoteBox>, "pages"},
    {"group", create<GroupBox>, "groups"},     {"in", create<InBox>, "groups"},
    {"out", create<OutBox>, "groups"},         {"param", create<ParamBox>, "groups"},
    {"beep", create<BeepBox>, "sound: sources"},
};

std::unique_ptr<Box> make_box(const std::string& type_name) {
    // Boxes that have been renamed. Old files still open, and are saved with the new name.
    static const std::map<std::string, std::string> renamed = {{"*~", "gain"}, {"+~", "sum"}, {"-~", "difference"}, {"synth", "play"}, {"patch", "group"}};
    auto now = renamed.find(type_name);
    const std::string& name = now == renamed.end() ? type_name : now->second;

    auto make = [&](const BoxKind& kind) {
        auto box = kind.make();
        box->type_name = name;
        return box;
    };
    for (const BoxKind& kind : registry)
        if (name == kind.name) return make(kind);
    for (const BoxKind& kind : data_boxes())
        if (name == kind.name) return make(kind);
    for (const BoxKind& kind : control_boxes())
        if (name == kind.name) return make(kind);
    for (const BoxKind& kind : sound_boxes())
        if (name == kind.name) return make(kind);
    return nullptr;
}

const std::vector<std::pair<std::string, std::vector<std::string>>>& box_shelves() {
    static const auto shelves = [] {
        std::vector<std::pair<std::string, std::vector<std::string>>> all;
        auto add = [&](const BoxKind& kind) {
            auto at = std::find_if(all.begin(), all.end(), [&](auto& g) { return g.first == kind.shelf; });
            if (at == all.end()) at = all.insert(all.end(), {kind.shelf, {}});
            at->second.push_back(kind.name);
        };
        for (const BoxKind& kind : registry) add(kind);
        for (const BoxKind& kind : control_boxes()) add(kind);
        for (const BoxKind& kind : data_boxes()) add(kind);
        for (const BoxKind& kind : sound_boxes()) add(kind);
        return all;
    }();
    return shelves;
}

const std::vector<std::string>& box_types() {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> n;
        for (auto& shelf : box_shelves()) n.insert(n.end(), shelf.second.begin(), shelf.second.end());
        return n;
    }();
    return names;
}

// ----------------------------------------------------------- showing values ---

void draw_grid(const Grid& grid, ImVec2 at, float width, float height) {
    if (grid.width <= 0 || grid.height <= 0) return;
    float w = width / grid.width, h = height / grid.height;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int y = 0; y < grid.height; ++y) {
        const size_t row = (size_t)y * grid.width;
        for (int x = 0; x < grid.width;) {
            const uint8_t shade = grid.shade(row + x);
            if (!shade) {
                ++x;
                continue;
            }
            // Draw a run of neighbouring cells that look the same as one rectangle: far
            // fewer shapes, and no hairline gaps between them.
            int end = x;
            while (end < grid.width && grid.shade(row + end) == shade) ++end;
            draw->AddRectFilled(ImVec2(at.x + x * w, at.y + y * h), ImVec2(at.x + end * w, at.y + (y + 1) * h),
                                faded(theme().ink, shade));
            x = end;
        }
    }
}

std::string brief(const Value& v) {
    char text[40];
    if (v.is_bang()) return "bang";
    if (auto* n = v.number()) {
        std::snprintf(text, sizeof text, "%g", *n);
        return text;
    }
    if (auto* s = v.text()) return "\"" + (s->size() > 60 ? s->substr(0, 60) + "..." : *s) + "\"";
    if (auto* l = v.list()) return "list of " + std::to_string((*l)->size());
    if (auto* g = v.grid()) return std::to_string((*g)->width) + "x" + std::to_string((*g)->height) + " grid";
    if (auto* d = v.drawing()) return std::to_string((int)(*d)->width) + "x" + std::to_string((int)(*d)->height) + " drawing";
    return thing_text(**v.thing());
}

void draw_value(const Value& v, float zoom, float width) {
    if (width <= 0) width = 260 * zoom;
    if (v.is_bang()) {
        ImGui::TextUnformatted("bang");
    } else if (auto* n = v.number()) {
        ImGui::Text("%g", *n);
    } else if (auto* s = v.text()) {
        ImGui::TextUnformatted(s->c_str());
    } else if (auto* l = v.list()) {
        ImGui::Text("list of %d", (int)(*l)->size());
        for (size_t i = 0; i < (*l)->size() && i < 8; ++i) draw_value((**l)[i], zoom, width);
    } else if (auto* g = v.grid()) {
        const Grid& grid = **g;
        if (grid.width <= 0 || grid.height <= 0) return;
        float cell = 160 * zoom / std::max(grid.width, grid.height);
        ImVec2 origin = ImGui::GetCursorScreenPos();
        ImVec2 size(cell * grid.width, cell * grid.height);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), theme().line);
        draw_grid(grid, origin, size.x, size.y);
        ImGui::Dummy(size);  // tell ImGui how much room the picture took
    } else if (auto* d = v.drawing()) {
        const Drawing& drawing = **d;
        if (drawing.width <= 0 || drawing.height <= 0) return;
        // Its natural size, unless there isn't room.
        const float scale = std::min(zoom, width / drawing.width);
        const ImVec2 at = ImGui::GetCursorScreenPos(), size(drawing.width * scale, drawing.height * scale);
        ImGui::GetWindowDrawList()->AddRect(at, ImVec2(at.x + size.x, at.y + size.y), theme().line);
        ImGui::Dummy(size);
        if (ImGui::IsItemVisible()) paint_drawing(drawing, at, scale);
    } else if (auto* t = v.thing()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextUnformatted(thing_text(**t).c_str());
        ImGui::PopTextWrapPos();
    }
}
