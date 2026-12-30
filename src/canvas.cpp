// canvas.cpp
//
// Dear ImGui is an "immediate mode" toolkit: there are no button or window
// objects that live between frames. Every frame we describe the whole screen
// again from our own data, and ImGui tells us what was clicked.
//
// Two kinds of coordinates appear here:
//   canvas coordinates  - where a box is saved; unaffected by scrolling or zoom
//   screen coordinates - pixels in the window
//   screen = canvas_origin + pan + position * zoom
#include "canvas.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>

#include "drawing.hpp"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "inspector.hpp"
#include "wire_info.hpp"
#include "notebook.hpp"
#include "theme.hpp"

namespace {

struct Rect {
    ImVec2 min, max;
    bool contains(ImVec2 p) const { return p.x >= min.x && p.x < max.x && p.y >= min.y && p.y < max.y; }
};

struct PortHit {
    int box, key;
    bool output;
    ImVec2 pos;
    const Port* port;
    const Value* now;  // the latest value there, or nullptr
};

ImVec2 operator+(ImVec2 a, ImVec2 b) { return ImVec2(a.x + b.x, a.y + b.y); }
ImVec2 operator-(ImVec2 a, ImVec2 b) { return ImVec2(a.x - b.x, a.y - b.y); }
ImVec2 operator*(ImVec2 a, float s) { return ImVec2(a.x * s, a.y * s); }

// Wires are Bezier curves: two end points plus two "control points" that pull
// the line straight down out of an output and straight down into an input.
void curve_points(ImVec2 a, ImVec2 b, float zoom, ImVec2 out[4]) {
    float pull = std::max(30 * zoom, std::fabs(b.y - a.y) * 0.5f);
    out[0] = a;
    out[1] = ImVec2(a.x, a.y + pull);
    out[2] = ImVec2(b.x, b.y - pull);
    out[3] = b;
}

// Draw a wire. `dash` and `gap` are in pixels; gap 0 means a solid line.
void draw_curve(ImDrawList* draw, const ImVec2 c[4], ImU32 colour, float thick, float dash, float gap) {
    if (gap <= 0) {
        draw->AddBezierCubic(c[0], c[1], c[2], c[3], colour, thick);
        return;
    }
    // Walk along the curve in small steps, drawing only during the "dash" part
    // of each dash-plus-gap cycle.
    // Cut it into pieces no longer than half a dash, or a long wire's dashes come out uneven.
    float rough = 0;  // going by way of the control points is a little further than the curve
    for (int i = 0; i < 3; ++i) rough += std::hypot(c[i + 1].x - c[i].x, c[i + 1].y - c[i].y);
    const int pieces = (int)std::clamp(rough / (dash / 2), 120.0f, 3000.0f);
    ImVec2 last = c[0];
    float travelled = 0;
    for (int i = 1; i <= pieces; ++i) {
        float t = (float)i / pieces, u = 1 - t;
        ImVec2 q = c[0] * (u * u * u) + c[1] * (3 * u * u * t) + c[2] * (3 * u * t * t) + c[3] * (t * t * t);
        float length = std::hypot(q.x - last.x, q.y - last.y);
        if (std::fmod(travelled, dash + gap) < dash) draw->AddLine(last, q, colour, thick);
        travelled += length;
        last = q;
    }
}

// Is `p` close to the curve? Test a series of short points along it.
bool near_curve(ImVec2 p, const ImVec2 c[4], float within) {
    for (int i = 0; i <= 40; ++i) {
        float t = i / 40.0f, u = 1 - t;
        // The cubic Bezier formula: a weighted blend of the four points.
        ImVec2 q = c[0] * (u * u * u) + c[1] * (3 * u * u * t) + c[2] * (3 * u * t * t) + c[3] * (t * t * t);
        float dx = q.x - p.x, dy = q.y - p.y;
        if (dx * dx + dy * dy < within * within) return true;
    }
    return false;
}

// Explain something under the mouse: a bold heading, then a sentence.
void explain(const std::string& heading, const std::string& quiet, const std::string& about, const Value* now) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(320 * ui_scale());
    ImGui::PushFont(fonts().bold, 0);
    ImGui::TextUnformatted(heading.c_str());
    ImGui::PopFont();
    if (!quiet.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", quiet.c_str());
    }
    if (!about.empty()) ImGui::TextUnformatted(about.c_str());
    if (now) {
        ImGui::Separator();
        if (now->is_picture()) draw_value(*now, 0.6f * ui_scale());
        else ImGui::TextUnformatted(brief(*now).c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

}  // namespace

Group* follow(Group& root, const std::vector<int>& route) {
    Group* p = &root;
    for (int id : route) {
        Box* b = p->find(id);
        if (!b || !b->inner()) return nullptr;
        p = b->inner();
    }
    return p;
}

int draw_canvas(Document& doc, Group& group, View& view, bool still) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const ImVec2 mouse = io.MousePos;
    const float z = view.zoom * ui_scale();  // ImGui's own sizes already include ui_scale
    int open_request = 0;
    bool edited = false;  // did anything change that needs saving?
    Group* edited_inside = nullptr;  // the same, for a group box shown on this canvas

    auto to_screen = [&](float x, float y) { return origin + view.pan + ImVec2(x, y) * z; };
    auto to_canvas = [&](ImVec2 s) { return (s - origin - view.pan) * (1.0f / z); };

    // --- 1. Paper and dot grid ----------------------------------------------
    draw->AddRectFilled(origin, origin + area, theme().paper);
    float step = 24 * z;
    for (float x = std::fmod(view.pan.x, step); x < area.x; x += step)
        for (float y = std::fmod(view.pan.y, step); y < area.y; y += step)
            draw->AddRectFilled(origin + ImVec2(x, y), origin + ImVec2(x + 1.5f, y + 1.5f), theme().line);
    if (group.boxes.empty() && !still) {
        // Something friendlier than a blank page.
        ImVec2 centre = origin + area * 0.5f;
        draw_glider(draw, centre - ImVec2(60, 80), 120, theme().line);
        ImGui::PushFont(fonts().italic, 0);
        const char* hint = "Double-click to add a box.";
        draw->AddText(centre + ImVec2(-ImGui::CalcTextSize(hint).x / 2, 60), theme().ink3, hint);
        ImGui::PopFont();
    }

    // --- 2. Boxes -----------------------------------------------------------
    // A box's size isn't known until its contents have been laid out, but its
    // background must appear underneath them. "Channels" let us draw the
    // contents first on layer 1, then the background on layer 0.
    //
    // Each box is a small window of its own. ImGui draws the text fields and scrolling
    // parts of a window after everything else in it, so if the boxes all shared one,
    // those parts would show through any box lying on top. This way each box is finished
    // before the next is begun, and a click goes to whichever box is uppermost.
    std::map<int, Rect> rects;
    std::vector<PortHit> ports;
    bool over_box = false;           // the mouse is over a box, but nothing that scrolls or edits
    const Box* title_hit = nullptr;  // the mouse has been resting on this box's title

    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * view.zoom);
    const ImGuiStyle style = ImGui::GetStyle();  // a copy, so we can scale from it
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, style.FramePadding * view.zoom);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, style.ItemSpacing * view.zoom);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, style.ItemInnerSpacing * view.zoom);

    // Regions sit on the paper, below every wire and box.
    int corner = 0;
    for (auto& b : group.boxes) {
        if (b->type_name != "region") continue;
        ImVec2 a = to_screen(b->x, b->y);
        ImVec2 end = a + ImVec2(b->num("width"), b->num("height")) * z;
        rects[b->id] = {a, end};
        if (b->str("colour") != "none")
            draw->AddRectFilled(a, end, paper_colour(b->str("colour").c_str()), 6*z);
        draw->AddRect(a, end, view.selected.count(b->id) ? theme().ink : theme().ink3, 6*z);
        draw->AddText(a + ImVec2(8, 4)*z, theme().ink, b->name.c_str());
        draw->AddTriangleFilled(end-ImVec2(14,3)*z, end-ImVec2(3,14)*z, end-ImVec2(3,3)*z, theme().ink3);
        if (Rect{end-ImVec2(18,18)*z, end}.contains(mouse)) corner = b->id;
    }
    const ImVec2 margin(8 * z, 8 * z);  // the ports stick out over the edges
    for (auto& owned : group.boxes) {
        Box& box = *owned;
        if (box.type_name == "region") continue;
        // PushID keeps widgets with the same label in different boxes apart.
        ImGui::PushID(box.id);
        ImVec2 top_left = to_screen(box.x, box.y);
        ImVec2 pad(12 * z, 8 * z);

        // The window fits itself to its contents. "Always" is so that boxes out of sight
        // are measured too, because their wires may not be out of sight.
        ImGui::SetCursorScreenPos(top_left - margin);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("box", ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                              ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();
        if (ImGui::IsWindowHovered()) over_box = true;
        ImDrawList* draw = ImGui::GetWindowDrawList();

        draw->ChannelsSplit(2);
        draw->ChannelsSetCurrent(1);
        ImGui::SetCursorScreenPos(top_left + pad);
        ImGui::BeginGroup();
        // Title in bold; a library group adds its name in quiet italics.
        float size = ImGui::GetStyle().FontSizeBase * view.zoom;
        ImGui::PushFont(fonts().bold, size);
        // A notebook that's folded up goes by its own name, like any other box.
        auto* page = dynamic_cast<NotebookBox*>(&box);
        ImGui::TextUnformatted(page && page->folded() ? box.name.c_str() : box.type_name.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) title_hit = &box;
        ImGui::PopFont();
        if (auto* gb = dynamic_cast<GroupBox*>(&box))
            if (!gb->library.empty()) {
                ImGui::PushFont(fonts().italic, size);
                ImGui::PushStyleColor(ImGuiCol_Text, theme().ink3);
                ImGui::TextUnformatted(gb->library.c_str());
                ImGui::PopStyleColor();
                ImGui::PopFont();
            }
        // Notebooks show their names, as a desk covered in things all called "notebook"
        // is no use to anyone.
        if (page && !page->sticky && !page->folded()) {
            ImGui::SameLine();
            ImGui::PushFont(fonts().italic, size);
            ImGui::TextDisabled("%s", box.name.c_str());
            ImGui::PopFont();
        }
        ImGui::BeginGroup();  // to find out how big the face is
        bool face_changed = box.draw_face(z);
        ImGui::EndGroup();
        const ImVec2 face = ImGui::GetItemRectSize();
        if (auto* gb = dynamic_cast<GroupBox*>(&box)) {
            // Settings that came from "param" boxes inside.
            for (auto& s : gb->settings) {
                ImGui::PushID(s.name.c_str());
                ImGui::SetNextItemWidth(90 * z);
                if (auto* n = s.value.number()) {
                    double d = *n;
                    if (ImGui::DragScalar(s.name.c_str(), ImGuiDataType_Double, &d, 0.1f, nullptr, nullptr, "%g")) {
                        s.value = d;
                        edited = true;
                    }
                    underline(90 * z);
                } else if (auto* t = s.value.text()) {
                    std::string text = *t;
                    if (ImGui::InputText(s.name.c_str(), &text)) {
                        s.value = text;
                        edited = true;
                    }
                    underline(90 * z);
                }
                ImGui::PopID();
            }
        }
        ImGui::EndGroup();
        ImVec2 content = ImGui::GetItemRectSize();

        // Wide enough for the contents and for all the ports.
        size_t most_ports = std::max(box.inputs.size(), box.outputs.size());
        float width = std::max({content.x + pad.x * 2, 70 * z, (most_ports + 1) * 22 * z});
        // A resizable one has a little extra at the bottom, for its handle.
        Rect r{top_left, top_left + ImVec2(width, content.y + pad.y * 2 + (box.resizable ? 6 * z : 0))};
        rects[box.id] = r;

        draw->ChannelsSetCurrent(0);
        bool selected = view.selected.count(box.id) && !still;
        const bool notebook = dynamic_cast<NotebookBox*>(&box) != nullptr;
        draw->AddRectFilled(r.min, r.max, notebook ? paper_colour(box.str("colour").c_str()) : theme().paper, 14 * z);
        // Selection is shown by a heavier outline, not by colour.
        draw->AddRect(r.min, r.max, theme().ink, 14 * z, 0, selected ? 2.5f : 1.0f);
        draw->ChannelsMerge();

        if (box.resizable) {
            // Two short lines across the corner. Drag them to resize the box, or
            // double-click to let its contents decide how tall it is again.
            ImGui::SetCursorScreenPos(r.max - ImVec2(18 * z, 14 * z));
            ImGui::InvisibleButton("resize", ImVec2(18 * z, 14 * z));
            const bool held = ImGui::IsItemActive(), over = ImGui::IsItemHovered() || held;
            if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
            const ImU32 ink = over ? theme().ink : theme().ink3;
            for (float n : {14.0f, 9.5f})
                draw->AddLine(r.max - ImVec2(n, 5) * z, r.max - ImVec2(5, n) * z, ink, 1.2f * z);

            if (ImGui::IsItemActivated()) {
                view.resize_from = face * (1 / z);
                view.moved = false;
            }
            const ImVec2 by = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);  // 0 until it's really a drag
            if (held && (by.x != 0 || by.y != 0)) view.moved = true;
            if (held && view.moved) {
                *box.setting("width") = std::clamp(std::round((double)(view.resize_from.x + by.x / z)), min_box_width, max_box_width);
                *box.setting("height") = std::clamp(std::round((double)(view.resize_from.y + by.y / z)), min_box_height, max_box_height);
            }
            // Only the end of a drag counts as an edit, or undo would go back a pixel at a time.
            if (ImGui::IsItemDeactivated() && view.moved) edited = true;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                *box.setting("height") = 0.0;
                edited = true;
            }
        }

        // Spread the ports evenly: inputs on the top edge, outputs on the bottom.
        auto place = [&](const std::vector<Port>& list, bool output) {
            for (size_t i = 0; i < list.size(); ++i) {
                ImVec2 pos(r.min.x + width * (i + 1) / (list.size() + 1), output ? r.max.y : r.min.y);
                auto& values = output ? box.last_out : box.held;
                auto now = values.find(list[i].key);
                ports.push_back({box.id, list[i].key, output, pos, &list[i], now == values.end() ? nullptr : &now->second});
                // An open circle that fills under the mouse. A grey ring marks a
                // "store only" input.
                ImVec2 d = mouse - pos;
                bool over = d.x * d.x + d.y * d.y < 81 * z * z;
                bool quiet = !output && !list[i].triggers;
                draw->AddCircleFilled(pos, 4.5f * z, over ? theme().ink : theme().paper);
                draw->AddCircle(pos, 4.5f * z, quiet ? theme().ink3 : theme().ink, 0, 1.2f);
            }
        };
        place(box.inputs, false);
        place(box.outputs, true);
        // Tell the window how far we drew, as it only knows about widgets.
        ImGui::SetCursorScreenPos(r.max + margin);
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::EndChild();
        ImGui::PopID();

        if (face_changed) {
            // Widgets on a group box's face belong to the group INSIDE. For a
            // library group the value is just this copy's, so the shared
            // version is left alone.
            auto* gb = dynamic_cast<GroupBox*>(&box);
            if (!gb) {
                box.fire = true;  // let the box act on its new setting
                edited = true;
            } else if (gb->library.empty()) {
                edited_inside = gb->inner();
            }
        }
    }
    ImGui::PopStyleVar(3);
    ImGui::PopFont();

    // ImGui asks that a moved cursor is followed by an item, even an empty one.
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(0, 0));

    // The canvas moves by `pan`. Make sure ImGui never thinks there's more of it to scroll
    // to, or it would shift everything when the cursor went into a box near the edge.
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    window->DC.CursorMaxPos = window->DC.IdealMaxPos = window->DC.CursorStartPos;

    // --- 3. Wires -----------------------------------------------------------
    // These belong to the canvas itself, so they pass behind the boxes.
    auto port_at = [&](int box, int key, bool output) -> const PortHit* {
        for (auto& p : ports)
            if (p.box == box && p.key == key && p.output == output) return &p;
        return nullptr;
    };
    const Wire* wire_under_mouse = nullptr;
    ImVec2 low(FLT_MAX, FLT_MAX), high(-FLT_MAX, -FLT_MAX);  // what it all fits in, on the screen
    auto include = [&](ImVec2 p) {
        low = ImVec2(std::min(low.x, p.x), std::min(low.y, p.y));
        high = ImVec2(std::max(high.x, p.x), std::max(high.y, p.y));
    };
    for (auto& r : rects) {
        include(r.second.min);
        include(r.second.max);
    }
    for (const Wire& w : group.wires) {
        const PortHit* a = port_at(w.from_box, w.from_key, true);
        const PortHit* b = port_at(w.to_box, w.to_key, false);
        if (!a || !b) continue;
        ImVec2 c[4];
        curve_points(a->pos, b->pos, z, c);
        // One that goes back up the canvas swings out beyond the boxes at both ends.
        for (int i = 1; i < 16; ++i) include(ImBezierCubicCalc(c[0], c[1], c[2], c[3], i / 16.0f));
        bool selected = view.wire_selected && view.selected_wire == w;
        // Cables carrying events are dotted; everything else is a solid line.
        // Those carrying sound are thick, like the leads they are.
        bool event = carries_events(group, w), sound = carries_signal(group, w);
        draw_curve(draw, c, theme().ink, ((selected ? 3.0f : 1.4f) + (sound ? 1.8f : 0)) * z, 2 * z, event ? 4 * z : 0);
        if (near_curve(mouse, c, 6)) wire_under_mouse = &w;
    }

    if (!group.boxes.empty()) {
        view.all_from = to_canvas(low);
        view.all_to = to_canvas(high);
    }
    if (still) return 0;

    // --- 4. What is under the mouse? ---------------------------------------
    bool hovered = ImGui::IsWindowHovered() || over_box;
    bool on_widget = ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive();

    const PortHit* port_hit = nullptr;
    int box_hit = corner;
    for (auto& b : group.boxes)
        if (b->type_name == "region" && rects[b->id].contains(mouse) && mouse.y < rects[b->id].min.y + 28*z)
            box_hit = b->id;
    for (auto& owned : group.boxes) {  // later boxes are drawn on top, so they win
        if (owned->type_name != "region" && rects[owned->id].contains(mouse)) {
            box_hit = owned->id;
            port_hit = nullptr;  // any port we'd found is underneath this box
        }
        for (auto& p : ports) {
            ImVec2 d = mouse - p.pos;
            if (p.box == owned->id && d.x * d.x + d.y * d.y < 81 * z * z) port_hit = &p;
        }
    }

    if (hovered && port_hit)
        explain(port_hit->port->name, type_name_of(port_hit->port->type), port_hit->port->about, port_hit->now);
    else if (hovered && !box_hit && wire_under_mouse && view.drag == View::Drag::None)
        show_wire_info(group, *wire_under_mouse);
    else if (hovered && title_hit && view.drag == View::Drag::None)
        explain(title_hit->name, title_hit->type_name, title_hit->about, nullptr);

    // Boxes can go without our deleting them: by undo, or from the listener. Forget those, so
    // that "delete these 3 boxes" is always the truth.
    for (auto it = view.selected.begin(); it != view.selected.end();) it = group.find(*it) ? std::next(it) : view.selected.erase(it);

    // --- 5. Mouse -----------------------------------------------------------
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        view.moved = false;
        view.wire_selected = false;
        if (port_hit) {
            view.drag = View::Drag::Wire;
            view.from_output = port_hit->output;
            view.pending = port_hit->output ? Wire{port_hit->box, port_hit->key, 0, 0}
                                            : Wire{0, 0, port_hit->box, port_hit->key};
        } else if (corner && corner == box_hit) {
            view.drag = View::Drag::Resize;
            view.pressed_box = corner;
        } else if (box_hit) {
            // Shift adds a box to those already chosen, or takes it away again. Without it,
            // pressing on one of several must leave the others chosen, as this may be the
            // start of dragging them all. Whether it was is only known on letting go.
            const bool was = view.selected.count(box_hit);
            if (io.KeyShift && !on_widget) {
                if (was) view.selected.erase(box_hit);
                else view.selected.insert(box_hit);
            } else if (!was) {
                view.selected = {box_hit};
            }
            view.pressed_box = io.KeyShift ? 0 : box_hit;
            if (!on_widget && view.selected.count(box_hit)) view.drag = View::Drag::Box;
        } else if (io.KeyShift) {
            view.select_from = to_canvas(mouse);
            view.drag = View::Drag::Select;
        } else if (wire_under_mouse) {
            view.wire_selected = true;
            view.selected_wire = *wire_under_mouse;
            view.selected.clear();
        } else {
            view.selected.clear();
            view.drag = View::Drag::Pan;
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) view.drag = View::Drag::Pan;

    bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    ImVec2 delta = io.MouseDelta;
    if (down && view.drag == View::Drag::Pan) view.pan = view.pan + delta;
    if (down && view.drag == View::Drag::Resize) {
        Box* b = group.find(view.pressed_box);
        if (b && b->type_name == "region") {
            ImVec2 size = to_canvas(mouse) - ImVec2(b->x, b->y);
            *b->setting("width") = double(std::max(100.f, size.x));
            *b->setting("height") = double(std::max(60.f, size.y));
            edited = true;
        }
    }
    if (down && view.drag == View::Drag::Box && (delta.x != 0 || delta.y != 0)) {
        // Every chosen box moves by the same amount, so they stay in formation.
        for (int id : view.selected)
            if (Box* b = group.find(id)) {
                b->x += delta.x / z;
                b->y += delta.y / z;
                view.moved = true;
            }
    }
    if (view.drag == View::Drag::Select) {
        // The corner we started from is remembered in canvas coordinates, so it stays put if
        // the wheel moves the canvas halfway through.
        const ImVec2 from = to_screen(view.select_from.x, view.select_from.y);
        const Rect area_chosen{ImVec2(std::min(from.x, mouse.x), std::min(from.y, mouse.y)),
                               ImVec2(std::max(from.x, mouse.x), std::max(from.y, mouse.y))};
        ImDrawList* front = ImGui::GetForegroundDrawList();
        front->PushClipRect(origin, origin + area);
        front->AddRectFilled(area_chosen.min, area_chosen.max, faded(theme().ink, 12));
        front->AddRect(area_chosen.min, area_chosen.max, theme().ink3);
        front->PopClipRect();
        // Anything it touches is chosen, as well as whatever was chosen before.
        if (!down)
            for (auto& r : rects)
                if (r.second.min.x < area_chosen.max.x && r.second.max.x > area_chosen.min.x &&
                    r.second.min.y < area_chosen.max.y && r.second.max.y > area_chosen.min.y)
                    view.selected.insert(r.first);
    }
    if (view.drag == View::Drag::Wire) {
        ImVec2 a = mouse, b = mouse;
        if (view.from_output) {
            if (auto* p = port_at(view.pending.from_box, view.pending.from_key, true)) a = p->pos;
        } else if (auto* p = port_at(view.pending.to_box, view.pending.to_key, false)) {
            b = p->pos;
        }
        ImVec2 c[4];
        curve_points(a, b, z, c);
        // The one in your hand goes over everything.
        ImDrawList* front = ImGui::GetForegroundDrawList();
        front->PushClipRect(origin, origin + area);
        draw_curve(front, c, theme().ink3, 1.4f * z, 4 * z, 4 * z);
        front->PopClipRect();
    }
    if (!down) {
        if (view.drag == View::Drag::Wire && port_hit && port_hit->output != view.from_output) {
            Wire w = view.pending;
            if (view.from_output) {
                w.to_box = port_hit->box;
                w.to_key = port_hit->key;
            } else {
                w.from_box = port_hit->box;
                w.from_key = port_hit->key;
            }
            if (group.connect(w)) edited = true;
        }
        // Moving boxes matters: left-to-right order decides group port order.
        if (view.drag == View::Drag::Box && view.moved) {
            if (wire_under_mouse && view.selected.size() == 1)
                group.insert_on_wire(*wire_under_mouse, *view.selected.begin());
            edited = true;
        }
        // A click on one of several, without dragging, chooses just that one.
        else if (view.drag == View::Drag::Box && view.pressed_box) view.selected = {view.pressed_box};
        view.drag = View::Drag::None;
    }

    // Zoom with Ctrl and the wheel, keeping the point under the mouse where it is. ImGui
    // never scrolls while Ctrl is down, so this works over a scrolling box as well.
    if (io.KeyCtrl && io.MouseWheel != 0 && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
        ImVec2 keep = to_canvas(mouse);
        view.zoom = std::clamp(view.zoom * std::pow(1.1f, io.MouseWheel), 0.4f, 2.5f);
        view.pan = mouse - origin - keep * (view.zoom * ui_scale());
    } else if (hovered) {
        // The wheel alone moves the canvas: up and down, or sideways with Shift or a
        // sideways wheel. Over something that scrolls, `hovered` is false, because
        // that is a window of its own, and ImGui scrolls it for us.
        ImVec2 turn = io.KeyShift ? ImVec2(io.MouseWheel, 0) : ImVec2(io.MouseWheelH, io.MouseWheel);
        view.pan = view.pan + turn * (60 * ui_scale());
    }

    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !on_widget && !port_hit) {
        Box* b = group.find(box_hit);
        auto* gb = dynamic_cast<GroupBox*>(b);
        // Notebooks and library boxes open only by their titles, as the rest is for working in.
        bool title = b && mouse.y < rects[b->id].min.y + 28 * z;
        if ((gb && gb->missing.empty()) || (title && (dynamic_cast<NotebookBox*>(b) || dynamic_cast<ScriptBox*>(b)))) {
            open_request = b->id;
        } else if (!box_hit) {
            view.insert_at = wire_under_mouse ? *wire_under_mouse : Wire{};
            view.popup_at = to_canvas(mouse);
            view.filter.clear();
            ImGui::OpenPopup("add box");
        }
        view.drag = View::Drag::None;
    }
    auto* page_hit = dynamic_cast<NotebookBox*>(group.find(box_hit));
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !(page_hit && page_hit->over_mark)) {
        if (box_hit) {
            view.menu_box = box_hit;
            if (!view.selected.count(box_hit)) view.selected = {box_hit};
            view.library_name.clear();
            if (Box* b = group.find(box_hit)) view.new_name = b->name;
            ImGui::OpenPopup("box menu");
        } else {
            view.insert_at = wire_under_mouse ? *wire_under_mouse : Wire{};
            view.popup_at = to_canvas(mouse);
            view.filter.clear();
            ImGui::OpenPopup("add box");
        }
    }

    // --- 6. Keys --------------------------------------------------------------
    // WantTextInput is true while typing, when these should go to the text.
    std::set<int> delete_boxes;
    int detach = 0;
    bool duplicate = false, group_selection = false, copy = false, paste = false;
    ImVec2 start(FLT_MAX, FLT_MAX), finish(-FLT_MAX, -FLT_MAX);
    for (int id : view.selected) {
        Rect r = rects.at(id);
        ImVec2 a = to_canvas(r.min), b = to_canvas(r.max);
        start = ImMin(start, a);
        finish = ImMax(finish, b);
    }
    auto fit = [&](ImVec2 a, ImVec2 b) {
        ImVec2 extent = b - a + ImVec2(60, 60);
        view.zoom = std::clamp(std::min(area.x / extent.x, area.y / extent.y) / ui_scale(), 0.4f, 2.5f);
        view.pan = area * 0.5f - (a + b) * (0.5f * view.zoom * ui_scale());
    };
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput) {
        if (io.KeyCtrl && view.drag == View::Drag::None) {
            duplicate = io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_D, false);
            group_selection = ImGui::IsKeyPressed(ImGuiKey_G, false);
            copy = ImGui::IsKeyPressed(ImGuiKey_C, false);
            paste = ImGui::IsKeyPressed(ImGuiKey_V, false);
            if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
                view.filter.clear();
                ImGui::OpenPopup("find box");
            }
        }
        if (!group.boxes.empty() && ImGui::IsKeyPressed(ImGuiKey_Home, false)) {
            if (!io.KeyShift) fit(view.all_from, view.all_to);
            else if (!view.selected.empty()) fit(start, finish);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
            if (view.wire_selected) {
                group.disconnect(view.selected_wire);
                view.wire_selected = false;
                edited = true;
            } else {
                delete_boxes = view.selected;
            }
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            view.wire_selected = false;
            for (auto& owned : group.boxes) view.selected.insert(owned->id);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) view.selected.clear();
    }

    // --- 7. Popup menus -----------------------------------------------------
    if (ImGui::BeginPopup("find box")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool enter = ImGui::InputTextWithHint("##find", "name or type", &view.filter, ImGuiInputTextFlags_EnterReturnsTrue);
        for (auto& b : group.boxes) {
            std::string label = b->name + " (" + b->type_name + ")";
            if (label.find(view.filter) == std::string::npos) continue;
            if (ImGui::Selectable(label.c_str()) || enter) {
                view.selected = {b->id};
                view.wire_selected = false;
                Rect r = rects.at(b->id);
                view.pan = view.pan + origin + area * 0.5f - (r.min + r.max) * 0.5f;
                ImGui::CloseCurrentPopup();
                break;
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("add box")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool enter = ImGui::InputText("##filter", &view.filter, ImGuiInputTextFlags_EnterReturnsTrue);
        std::string chosen;
        bool from_library = false;
        // A name, with what it does in quiet text alongside.
        auto offer = [&](const std::string& name) {
            bool picked = ImGui::Selectable(name.c_str());
            ImGui::SameLine(110 * ui_scale());
            // The first sentence will do here. Hovering over the box gives the rest.
            const std::string about = doc.about_type(name);
            ImGui::TextDisabled("%s", about.substr(0, about.find(". ")).c_str());
            return picked;
        };

        // 1. Everything there is. Those in the library are written in Scheme, and saved
        //    groups are made of other boxes. Both are parts you can make yourself.
        auto shelves = box_shelves();
        shelves.push_back({"library", doc.script_names()});
        const std::string saved = "saved groups";
        shelves.push_back({saved, doc.library_names()});
        auto row = [&](const std::string& shelf, const std::string& name) {
            ImGui::PushID(shelf.c_str());
            if (shelf == saved ? ImGui::Selectable(name.c_str()) : offer(name)) {
                chosen = name;
                from_library = shelf == saved;
            }
            ImGui::PopID();
        };

        // 2. With nothing typed, a menu for each shelf.
        if (view.filter.empty()) {
            for (auto& shelf : shelves)
                if (!shelf.second.empty() && ImGui::BeginMenu(shelf.first.c_str())) {
                    for (const std::string& name : shelf.second) row(shelf.first, name);
                    ImGui::EndMenu();
                }
        } else {
            // 3. Otherwise, a plain list: those whose names match, then those that mention it
            //    in their description. So typing "volume" finds the right box. Enter takes the first.
            bool any = false;
            for (bool by_name : {true, false})
                for (auto& shelf : shelves)
                    for (const std::string& name : shelf.second) {
                        const bool named = name.find(view.filter) != std::string::npos;
                        if (by_name ? !named : named || shelf.first == saved ||
                                                   doc.about_type(name).find(view.filter) == std::string::npos)
                            continue;
                        if (enter && !any) {
                            chosen = name;
                            from_library = shelf.first == saved;
                        }
                        any = true;
                        row(shelf.first, name);
                    }
            if (!any) ImGui::TextDisabled("nothing like that");
        }

        // The list changes width as you type, so keep it from running off the edge.
        const ImGuiViewport* screen = ImGui::GetMainViewport();
        const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        const ImVec2 inside(std::max(screen->WorkPos.x, std::min(at.x, screen->WorkPos.x + screen->WorkSize.x - size.x)),
                            std::max(screen->WorkPos.y, std::min(at.y, screen->WorkPos.y + screen->WorkSize.y - size.y)));
        if (inside.x != at.x || inside.y != at.y) ImGui::SetWindowPos(inside);

        if (!chosen.empty()) {
            Box* added = from_library ? doc.add_from_library(group, chosen) : nullptr;
            if (!from_library)
                if (auto made = doc.make_box(chosen)) added = group.add(std::move(made));
            if (added) {
                added->x = view.popup_at.x;
                added->y = view.popup_at.y;
                if (view.insert_at.from_box) group.insert_on_wire(view.insert_at, added->id);
                view.wire_selected = false;
                view.selected = {added->id};
                edited = true;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("box menu")) {
        Box* b = group.find(view.menu_box);
        if (b) {
            ImGui::SetNextItemWidth(150 * ui_scale());
            bool named = ImGui::InputText("##name", &view.new_name, ImGuiInputTextFlags_EnterReturnsTrue);
            underline(150 * ui_scale());
            ImGui::SameLine();
            if (ImGui::Button("rename") || named) {
                if (group.rename(*b, view.new_name)) edited = true;
                else doc.error = "names can use letters, numbers, - and _, and must be different";
                ImGui::CloseCurrentPopup();
            }
            // Settings that there's no room for on the box.
            for (const std::string& tucked : b->tucked) {
                const Value* v = b->setting(tucked);
                if (!v) continue;
                double d = v->number() ? *v->number() : 0;
                std::string text = v->text() ? *v->text() : "";
                ImGui::SetNextItemWidth(150 * ui_scale());
                const bool altered = v->number() ? ImGui::DragScalar(tucked.c_str(), ImGuiDataType_Double, &d,
                                                                     (float)std::max(0.05, std::fabs(d) * 0.01), nullptr, nullptr, "%g")
                                                 : ImGui::InputText(tucked.c_str(), &text);
                underline(150 * ui_scale());
                for (const Setting& s : b->settings)
                    if (s.name == tucked && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", s.about.c_str());
                if (!altered) continue;
                *b->setting(tucked) = v->number() ? Value(std::isfinite(d) ? d : 0.0) : Value(text);
                b->fire = edited = true;
            }
            // Everything it has sent or been sent, ready to be looked into.
            for (const PortHit& p : ports)
                if (p.box == b->id && p.now) {
                    ImGui::PushID(p.output);
                    if (ImGui::Selectable(("inspect " + p.port->name + ": " + brief(*p.now)).c_str()))
                        inspect(b->name + " " + p.port->name, *p.now);
                    ImGui::PopID();
                }
            // If it has a drawing, offer to save it. What it sent matters more than what it
            // was sent, and ports on the way out are listed after those on the way in.
            const Drawing* picture = nullptr;
            for (const PortHit& p : ports)
                if (p.box == b->id && p.now && p.now->drawing()) picture = p.now->drawing()->get();
            if (picture) svg_saver(*picture, b->name);
            ImGui::Separator();
            if (auto* notebook = dynamic_cast<NotebookBox*>(b)) {
                if (ImGui::Selectable("open")) open_request = b->id;
                if (ImGui::Selectable("run all")) notebook->run_all();
                if (!notebook->sticky && ImGui::MenuItem("folded", nullptr, notebook->folded())) {
                    *notebook->setting("shows") = std::string(notebook->folded() ? "page" : "folded");
                    edited = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show only its controls, knobs and face.");
                if (notebook->is_box()) {
                    ImGui::SetNextItemWidth(150 * ui_scale());
                    bool enter = ImGui::InputTextWithHint("##lib", "library name", &view.library_name, ImGuiInputTextFlags_EnterReturnsTrue);
                    ImGui::SameLine();
                    if ((ImGui::Button("save to library") || enter) && !view.library_name.empty()) {
                        doc.save_to_library(*notebook, view.library_name);
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
            if (dynamic_cast<NotebookBox*>(b) || b->type_name == "region") {
                if (b->type_name == "region" && ImGui::Selectable("no fill")) {
                    *b->setting("colour") = std::string("none");
                    edited = true;
                }
                // A row of papers to choose from.
                const float size = 20 * ui_scale();
                for (const Paper& p : papers) {
                    ImGui::PushID(p.name);
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    if (ImGui::InvisibleButton("paper", ImVec2(size, size))) {
                        *b->setting("colour") = std::string(p.name);
                        edited = true;
                        ImGui::CloseCurrentPopup();
                    }
                    const bool chosen = b->str("colour") == p.name;
                    const bool over = ImGui::IsItemHovered();
                    if (over) ImGui::SetTooltip("%s", p.name);
                    ImDrawList* menu = ImGui::GetWindowDrawList();
                    menu->AddRectFilled(at, at + ImVec2(size, size), paper_colour(p.name), 4 * ui_scale());
                    menu->AddRect(at, at + ImVec2(size, size), chosen || over ? theme().ink : theme().ink3,
                                  4 * ui_scale(), 0, chosen ? 2.5f : 1.0f);
                    ImGui::PopID();
                    ImGui::SameLine();
                }
                ImGui::NewLine();
            }
            if (auto* gb = dynamic_cast<GroupBox*>(b)) {
                if (gb->missing.empty() && ImGui::Selectable("open")) open_request = gb->id;
                if (gb->library.empty()) {
                    ImGui::SetNextItemWidth(150 * ui_scale());
                    bool enter = ImGui::InputTextWithHint("##lib", "library name", &view.library_name,
                                                          ImGuiInputTextFlags_EnterReturnsTrue);
                    ImGui::SameLine();
                    if ((ImGui::Button("save to library") || enter) && !view.library_name.empty()) {
                        doc.save_to_library(group, *gb, view.library_name);
                        ImGui::CloseCurrentPopup();
                    }
                } else if (gb->missing.empty() && ImGui::Selectable("detach from library")) {
                    doc.detach_from_library(group, *gb);
                }
            }
            if (auto* script = dynamic_cast<ScriptBox*>(b)) {
                ImGui::TextDisabled("from the library: %s", script->script->name.c_str());
                if (ImGui::Selectable("open")) open_request = b->id;
                if (ImGui::Selectable("restart")) script->restart();
                if (!script->broken() && ImGui::Selectable("detach from library, as a notebook")) detach = b->id;
            }
            if (group.owner && (!b->inner())) {
                bool shown = group.face_box == b->id;
                if (ImGui::MenuItem("show on parent", nullptr, shown)) {
                    group.face_box = shown ? 0 : b->id;
                    edited = true;
                }
            }
            if (ImGui::MenuItem("duplicate", SHORTCUT_KEY "+Shift+D")) duplicate = true;
            if (ImGui::MenuItem("copy", SHORTCUT_KEY "+C")) copy = true;
            if (ImGui::MenuItem("group selection", SHORTCUT_KEY "+G")) group_selection = true;
            if (view.selected.size() > 1 && ImGui::BeginMenu("arrange")) {
                for (int axis : {0, 1}) {
                    if (ImGui::Selectable(axis ? "align top" : "align left")) {
                        for (int id : view.selected) {
                            Box* item = group.find(id);
                            (axis ? item->y : item->x) = start[axis];
                        }
                        edited = true;
                    }
                    if (view.selected.size() < 3 ||
                        !ImGui::Selectable(axis ? "distribute vertically" : "distribute horizontally")) continue;
                    std::vector<int> order(view.selected.begin(), view.selected.end());
                    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                        return rects.at(a).min[axis] < rects.at(b).min[axis];
                    });
                    auto size = [&](int id) {
                        Rect r = rects.at(id);
                        return (r.max[axis] - r.min[axis]) / z;
                    };
                    float gap = (rects.at(order.back()).min[axis] - rects.at(order.front()).min[axis]) / z;
                    for (size_t i = 1; i < order.size(); ++i) gap -= size(order[i-1]);
                    gap /= order.size() - 1;
                    float pos = start[axis];
                    for (size_t i = 1; i + 1 < order.size(); ++i) {
                        pos += size(order[i-1]) + gap;
                        Box* item = group.find(order[i]);
                        (axis ? item->y : item->x) = pos;
                    }
                    edited = true;
                }
                ImGui::EndMenu();
            }
            if (view.selected.size() > 1 && view.selected.count(b->id)) {
                if (ImGui::Selectable(("delete these " + std::to_string(view.selected.size()) + " boxes").c_str()))
                    delete_boxes = view.selected;
            } else if (ImGui::Selectable("delete")) {
                delete_boxes = {b->id};
            }
        }
        ImGui::EndPopup();
    }

    // --- 8. Apply changes ---------------------------------------------------
    if (edited_inside) doc.changed(*edited_inside);
    if (auto* script = dynamic_cast<ScriptBox*>(group.find(detach))) doc.bring_code_in(group, *script);
    // Deleting is left until last, so nothing above holds a dead pointer.
    for (int id : delete_boxes)
        if (group.find(id)) {
            group.remove(id);
            edited = true;
        }
    if (!delete_boxes.empty()) view.selected.clear();
    if (edited) doc.changed(group);
    if (copy && !view.selected.empty()) {
        doc.box_clipboard = doc.copy_boxes(group, view.selected);
        doc.clipboard_pending = doc.code_waiting();
    }
    if (paste || (duplicate && !view.selected.empty())) {
        ImVec2 at = duplicate ? start + ImVec2(32, 32) : to_canvas(hovered ? mouse : origin + area * 0.5f);
        auto added = doc.paste_boxes(group, duplicate ? doc.copy_boxes(group, view.selected) : doc.box_clipboard, at.x, at.y,
                                     !duplicate && doc.clipboard_pending);
        if (!added.empty()) {
            view.selected = added;
            view.wire_selected = false;
        }
    }
    if (group_selection && !view.selected.empty())
        if (auto* made = doc.group_boxes(group, view.selected, finish.y)) {
            view.selected = {made->id};
            view.wire_selected = false;
        }
    return open_request;
}
