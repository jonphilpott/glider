// controls.cpp - boxes you work with the mouse: slider, knob, toggle, menu, pad, keyboard.
//
// They all follow the same pattern:
//   - what you've chosen is a SETTING, so it's saved with the document;
//   - draw_face() changes the setting and returns true;
//   - the canvas then sets `fire`, so wake() sends the new value;
//   - a value that ARRIVES moves the control, just as if you had, and is passed on.
//
// ImGui's own widgets would do most of this, but wouldn't look like the rest of Glider. So
// each lays an InvisibleButton over its area, which does the hard part (once pressed, it
// keeps hold of the mouse, even outside), and draws itself.
#include "controls.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "imgui.h"
#include "theme.hpp"

namespace {

// How far x is from a to b: 0 at a, and 1 at b. It works just as well if b is the smaller.
double part_way(double x, double a, double b) { return a == b ? 0 : std::clamp((x - a) / (b - a), 0.0, 1.0); }

// Keep within a range, and on a step if there is one. Steps are counted from `low`.
double settle(double x, double low, double high, double step) {
    if (!std::isfinite(x)) x = low;
    if (step > 0) x = low + std::round((x - low) / step) * step;
    return std::clamp(x, std::min(low, high), std::max(low, high));
}

// A number with no line under it, for the ends of a range. Drag it, or double-click to type.
bool small_number(Box& box, const char* name, float width, float align) {
    double d = box.num(name);
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", d);
    // Push it over to the right if asked. (ImGui always draws these in the middle.)
    const float spare = width - ImGui::CalcTextSize(text).x - ImGui::GetStyle().FramePadding.x * 2;
    if (spare > 0) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + spare * align);
        width -= spare;
    }
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleColor(ImGuiCol_Text, theme().ink3);
    const float speed = (float)std::max(0.01, std::fabs(d) * 0.01);
    const bool changed = ImGui::DragScalar((std::string("##") + name).c_str(), ImGuiDataType_Double, &d, speed, nullptr, nullptr, "%.4g");
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s: drag, or double-click to type", name);
    if (changed) *box.setting(name) = std::isfinite(d) ? d : 0.0;
    return changed;
}

// ---------------------------------------------------------- slider and knob ---

struct RangeBox : Box {
    RangeBox() {
        add_input("set", Type::Any, "a number moves it there; anything else sends the value again");
        add_output("value", Type::Number, "from low to high");
        add_setting("value", 0.5, "where it is now");
        add_setting("low", 0.0, "the number at one end");
        add_setting("high", 1.0, "the number at the other end");
        add_setting("step", 0.0, "move in steps of this size, or 0 to move smoothly");
        tucked = {"step"};
        fire = true;  // say where we are when first created or loaded
    }
    double settled(double x) { return settle(x, num("low"), num("high"), num("step")); }
    void wake(Context& ctx) override {
        // The range may just have been changed, leaving us outside it.
        *setting("value") = settled(num("value"));
        ctx.emit(0, num("value"));
    }
    void process(Context& ctx) override {
        if (const Value* in = input(0))
            if (in->number()) *setting("value") = *in->number();
        wake(ctx);
    }
    bool move_to(double part) {
        const double low = num("low"), wanted = settled(low + std::clamp(part, 0.0, 1.0) * (num("high") - low));
        if (wanted == num("value")) return false;
        *setting("value") = wanted;
        return true;
    }
    // Along the bottom: the low end, where we are, and the high end.
    bool range_row(float width) {
        const float left = ImGui::GetCursorPosX(), end = width * 0.3f;
        bool changed = small_number(*this, "low", end, 0);
        char text[32];
        std::snprintf(text, sizeof text, "%.4g", num("value"));
        ImGui::SameLine();
        ImGui::SetCursorPosX(left + (width - ImGui::CalcTextSize(text).x) / 2);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        ImGui::SameLine();
        ImGui::SetCursorPosX(left + width - end);
        return small_number(*this, "high", end, 1) || changed;
    }
};

struct SliderBox : RangeBox {
    SliderBox() { about = "A slider. Drag it to send a number. Its two ends can be changed underneath."; }
    bool draw_face(float zoom) override {
        const ImVec2 at = ImGui::GetCursorScreenPos(), size(160 * zoom, 18 * zoom);
        ImGui::InvisibleButton("slider", size);
        const bool moved = ImGui::IsItemActive() && move_to((ImGui::GetIO().MousePos.x - at.x) / size.x);
        const float full = size.x * (float)part_way(num("value"), num("low"), num("high"));
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(at, ImVec2(at.x + full, at.y + size.y), theme().ink);
        draw->AddRect(at, ImVec2(at.x + size.x, at.y + size.y), theme().ink);
        return range_row(size.x) || moved;
    }
};

struct KnobBox : RangeBox {
    double held_at = 0;  // how far round it is while being dragged, before any steps
    KnobBox() { about = "A knob. Drag it up and down to send a number, or hold Shift for fine changes."; }
    bool draw_face(float zoom) override {
        const float width = 116 * zoom, radius = 23 * zoom;
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(corner.x + width / 2 - radius, corner.y));
        ImGui::InvisibleButton("knob", ImVec2(radius * 2, radius * 2));

        // 1. The whole range is a drag of 150 pixels. We keep our own count of how far it's
        //    gone, or small movements would be lost whenever there are steps.
        bool moved = false;
        if (ImGui::IsItemActivated()) held_at = part_way(num("value"), num("low"), num("high"));
        if (ImGui::IsItemActive() && ImGui::GetIO().MouseDelta.y != 0) {
            const float full = (ImGui::GetIO().KeyShift ? 1500 : 150) * ui_scale();
            held_at = std::clamp(held_at - ImGui::GetIO().MouseDelta.y / full, 0.0, 1.0);
            moved = move_to(held_at);
        }

        // 2. It turns three quarters of a circle, from bottom left round to bottom right.
        //    Angles are in radians, clockwise from three o'clock.
        const float pi = 3.14159265f, from = 0.75f * pi, turn = 1.5f * pi;
        const float now = from + turn * (float)part_way(num("value"), num("low"), num("high"));
        const ImVec2 c(corner.x + width / 2, corner.y + radius);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PathArcTo(c, radius - 2 * zoom, from, from + turn);
        draw->PathStroke(theme().line, 3 * zoom);
        draw->PathArcTo(c, radius - 2 * zoom, from, now);
        draw->PathStroke(theme().ink, 3 * zoom);
        draw->AddCircle(c, radius - 7 * zoom, theme().ink, 0, 1.2f * zoom);
        const ImVec2 way(std::cos(now), std::sin(now));
        draw->AddLine(ImVec2(c.x + way.x * 5 * zoom, c.y + way.y * 5 * zoom),
                      ImVec2(c.x + way.x * (radius - 7 * zoom), c.y + way.y * (radius - 7 * zoom)), theme().ink, 2 * zoom);

        ImGui::SetCursorScreenPos(ImVec2(corner.x, corner.y + 2 * radius));
        return range_row(width) || moved;
    }
};

// ---------------------------------------------------------- toggle and menu ---

struct ToggleBox : Box {
    ToggleBox() {
        about = "A switch. Sends 1 when it goes on and 0 when it goes off.";
        add_input("set", Type::Any, "a number switches it on, or off if it's 0; a bang flips it");
        add_output("on", Type::Number, "1 or 0");
        add_setting("on", 0.0, "1 for on, 0 for off");
        fire = true;
    }
    void wake(Context& ctx) override { ctx.emit(0, num("on") != 0 ? 1.0 : 0.0); }
    void process(Context& ctx) override {
        const Value* in = input(0);
        if (!in) return;
        if (in->number()) *setting("on") = *in->number() != 0 ? 1.0 : 0.0;
        else if (in->is_bang()) *setting("on") = num("on") != 0 ? 0.0 : 1.0;
        wake(ctx);
    }
    bool draw_face(float zoom) override {
        const ImVec2 at = ImGui::GetCursorScreenPos(), size(44 * zoom, 22 * zoom);
        const bool flipped = ImGui::InvisibleButton("toggle", size);
        if (flipped) *setting("on") = num("on") != 0 ? 0.0 : 1.0;
        const bool on = num("on") != 0;
        // A pill with a dot at one end, filled in when it's on.
        const float r = size.y / 2;
        const ImVec2 end(at.x + size.x, at.y + size.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (on) draw->AddRectFilled(at, end, theme().ink, r);
        draw->AddRect(at, end, theme().ink, r);
        draw->AddCircleFilled(ImVec2(on ? end.x - r : at.x + r, at.y + r), r - 4 * zoom, on ? theme().paper : theme().ink);
        return flipped;
    }
};

struct MenuBox : Box {
    MenuBox() {
        about = "A menu of things to send. Right-click it to say what they are.";
        add_input("set", Type::Any, "a number picks by position, counting from 0; text picks by name; a bang sends it again");
        add_output("choice", Type::Any, "what's chosen, as a number if it looks like one, or else as text");
        add_output("position", Type::Number, "where it is in the list, counting from 0");
        add_setting("position", 0.0, "which is chosen, counting from 0");
        add_setting("options", std::string("one, two, three"), "what to choose from, with commas in between");
        tucked = {"options"};
        fire = true;
    }
    std::vector<std::string> options() {
        std::vector<std::string> list;
        const std::string all = str("options");
        for (size_t from = 0; from <= all.size();) {
            const size_t comma = std::min(all.find(',', from), all.size());
            // Without the spaces at either end.
            const std::string item = all.substr(from, comma - from);
            const size_t a = item.find_first_not_of(' '), b = item.find_last_not_of(' ');
            if (a != std::string::npos) list.push_back(item.substr(a, b - a + 1));
            from = comma + 1;
        }
        return list;
    }
    size_t chosen(size_t count) { return count ? (size_t)settle(num("position"), 0, (double)count - 1, 1) : 0; }
    void wake(Context& ctx) override {
        const auto list = options();
        if (list.empty()) return;
        const size_t now = chosen(list.size());
        char* end = nullptr;
        const double number = std::strtod(list[now].c_str(), &end);
        // Did it read right to the end? Then the whole of it was a number.
        const bool is_number = end != list[now].c_str() && !*end && std::isfinite(number);
        ctx.emit(1, (double)now);
        ctx.emit(0, is_number ? Value(number) : Value(list[now]));
    }
    void process(Context& ctx) override {
        const Value* in = input(0);
        const auto list = options();
        if (!in || list.empty()) return;
        if (in->number()) {
            *setting("position") = settle(*in->number(), 0, (double)list.size() - 1, 1);
        } else if (in->text()) {
            const auto at = std::find(list.begin(), list.end(), *in->text());
            if (at == list.end()) return;
            *setting("position") = (double)(at - list.begin());
        }
        wake(ctx);
    }
    bool draw_face(float zoom) override {
        const auto list = options();
        const size_t now = chosen(list.size());
        bool changed = false;
        ImGui::SetNextItemWidth(110 * zoom);
        if (ImGui::BeginCombo("##menu", list.empty() ? "" : list[now].c_str())) {
            for (size_t i = 0; i < list.size(); ++i) {
                ImGui::PushID((int)i);
                if (ImGui::Selectable(list[i].c_str(), i == now) && i != now) {
                    *setting("position") = (double)i;
                    changed = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        underline(110 * zoom);
        return changed;
    }
};

// --------------------------------------------------------------------- pad ---

struct PadBox : Box {
    PadBox() {
        about = "Two sliders in one: drag about inside the square. Right-click it to set the ranges.";
        add_input("x", Type::Number, "move it across");
        add_input("y", Type::Number, "move it up or down");
        add_output("x", Type::Number, "how far across");
        add_output("y", Type::Number, "how far up");
        add_setting("x", 0.5, "how far across it is");
        add_setting("y", 0.5, "how far up it is");
        add_setting("left", 0.0, "x at the left edge");
        add_setting("right", 1.0, "x at the right edge");
        add_setting("bottom", 0.0, "y at the bottom");
        add_setting("top", 1.0, "y at the top");
        tucked = {"left", "right", "bottom", "top"};
        fire = true;
    }
    void wake(Context& ctx) override {
        *setting("x") = settle(num("x"), num("left"), num("right"), 0);
        *setting("y") = settle(num("y"), num("bottom"), num("top"), 0);
        ctx.emit(0, num("x"));
        ctx.emit(1, num("y"));
    }
    void process(Context& ctx) override {
        for (int key : arrived)
            if (input(key)->number()) *setting(key == 0 ? "x" : "y") = *input(key)->number();
        wake(ctx);
    }
    bool draw_face(float zoom) override {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float size = 150 * zoom;
        ImGui::InvisibleButton("pad", ImVec2(size, size));
        bool moved = false;
        if (ImGui::IsItemActive()) {
            const ImVec2 m = ImGui::GetIO().MousePos;
            const double across = std::clamp((m.x - at.x) / size, 0.0f, 1.0f), up = std::clamp(1 - (m.y - at.y) / size, 0.0f, 1.0f);
            const double x = num("left") + across * (num("right") - num("left"));
            const double y = num("bottom") + up * (num("top") - num("bottom"));
            moved = x != num("x") || y != num("y");
            *setting("x") = x;
            *setting("y") = y;
        }
        const ImVec2 end(at.x + size, at.y + size);
        const ImVec2 spot(at.x + size * (float)part_way(num("x"), num("left"), num("right")),
                          end.y - size * (float)part_way(num("y"), num("bottom"), num("top")));
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddLine(ImVec2(spot.x, at.y), ImVec2(spot.x, end.y), theme().line);
        draw->AddLine(ImVec2(at.x, spot.y), ImVec2(end.x, spot.y), theme().line);
        draw->AddRect(at, end, theme().ink);
        draw->AddCircleFilled(spot, 5 * zoom, theme().ink);
        ImGui::TextDisabled("%.4g, %.4g", num("x"), num("y"));
        return moved;
    }
};

// ---------------------------------------------------------------- keyboard ---

struct KeyboardBox : Box {
    int down = -1;             // the note being held with the mouse, or -1
    std::vector<int> pressed;  // notes to send at the next wake(), where -1 is letting go
    KeyboardBox() {
        about = "Piano keys. Send the note through mtof to a sound's freq, and the gate to an envelope.";
        add_output("note", Type::Number, "the MIDI note of each key pressed: 60 is middle C", Flow::Event);
        add_output("gate", Type::Number, "1 when a key goes down, and 0 when it's let go", Flow::Event);
        add_setting("first", 48.0, "the lowest note, which is rounded down to a C");
        add_setting("octaves", 2.0, "how many, from 1 to 6");
        tucked = {"first", "octaves"};
    }
    void wake(Context& ctx) override {
        // The note goes first, so that a synth is in tune before its envelope opens.
        for (int note : pressed) {
            if (note >= 0) ctx.emit(0, (double)note);
            ctx.emit(1, note >= 0 ? 1.0 : 0.0);
        }
        pressed.clear();
    }
    bool draw_face(float zoom) override {
        const int octaves = (int)std::clamp(num("octaves", 2), 1.0, 6.0);
        const int first = 12 * (int)std::floor(std::clamp(num("first", 48), 0.0, 108.0) / 12);
        const int whites = 7 * octaves + 1;  // and one more C to finish on
        const float wide = 15 * zoom, tall = 72 * zoom, narrow = 9 * zoom, half = 45 * zoom;
        const ImVec2 at = ImGui::GetCursorScreenPos(), size(wide * whites, tall);
        ImGui::InvisibleButton("keys", size);

        // 1. Which key is the mouse on? The black ones are on top, so look at those first.
        //    Within an octave, the white keys are these many semitones up from C:
        static const int steps[7] = {0, 2, 4, 5, 7, 9, 11};
        auto note_of = [&](int white) { return first + 12 * (white / 7) + steps[white % 7]; };
        // Is there a black key between this white one and the next? Not after E or B.
        auto black_after = [&](int white) { return white + 1 < whites && white % 7 != 2 && white % 7 != 6; };
        int over = -1;
        const ImVec2 m(ImGui::GetIO().MousePos.x - at.x, ImGui::GetIO().MousePos.y - at.y);
        if (m.x >= 0 && m.x < size.x && m.y >= 0 && m.y < size.y) {
            over = note_of(std::min(whites - 1, (int)(m.x / wide)));
            for (int w = 0; w < whites; ++w)
                if (black_after(w) && m.y < half && std::fabs(m.x - wide * (w + 1)) < narrow / 2) over = note_of(w) + 1;
        }
        // 2. Sliding along with the button held plays each key you come to.
        const int now = !ImGui::IsItemActive() ? -1 : over >= 0 ? over : down;
        if (now != down) {
            pressed.push_back(now);
            down = now;
            fire = true;
        }

        // 3. Draw the white keys, then the black ones over them. In dark mode it's the other
        //    way about, like everything else.
        ImDrawList* draw = ImGui::GetWindowDrawList();
        for (int w = 0; w < whites; ++w) {
            const ImVec2 a(at.x + wide * w, at.y), b(a.x + wide, at.y + tall);
            if (note_of(w) == down) draw->AddRectFilled(a, b, theme().line);
            draw->AddRect(a, b, theme().ink);
        }
        for (int w = 0; w < whites; ++w) {
            if (!black_after(w)) continue;
            const float x = at.x + wide * (w + 1);
            draw->AddRectFilled(ImVec2(x - narrow / 2, at.y), ImVec2(x + narrow / 2, at.y + half),
                                note_of(w) + 1 == down ? theme().ink3 : theme().ink);
        }
        return false;  // playing a note changes nothing that gets saved
    }
};

template <class T>
std::unique_ptr<Box> create() {
    return std::make_unique<T>();
}

}  // namespace

const std::vector<BoxKind>& control_boxes() {
    static const std::vector<BoxKind> all = {
        {"toggle", create<ToggleBox>, "control"}, {"slider", create<SliderBox>, "control"},
        {"knob", create<KnobBox>, "control"},     {"pad", create<PadBox>, "control"},
        {"menu", create<MenuBox>, "control"},     {"keyboard", create<KeyboardBox>, "control"},
    };
    return all;
}
