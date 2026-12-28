// canvas.hpp - draws one canvas: a document, or the inside of a group, and turns mouse and keys into edits.
#pragma once

#include <set>
#include <string>
#include <vector>

#include "document.hpp"
#include "imgui.h"

// What we remember about one tab. A tab is identified by the chain of group box
// ids leading to it (empty = the document itself), NOT by a pointer: boxes can be
// deleted or reloaded at any time, which would leave a pointer "dangling"
// (pointing at memory that has been freed).
struct View {
    std::vector<int> route;
    int page = 0;  // a notebook box in that group, if this tab shows its page
    std::string code;  // or a library box, if it shows that one's code
    ImVec2 pan{40, 40};
    float zoom = 1.0f;

    std::set<int> selected;      // the ids of the chosen boxes. There may be any number.
    bool wire_selected = false;
    Wire selected_wire{};

    // What the mouse is currently doing.
    enum class Drag { None, Box, Resize, Pan, Wire, Select } drag = Drag::None;
    Wire pending{};            // the half-made wire while dragging
    bool from_output = true;   // which end we started from
    bool moved = false;
    int pressed_box = 0;         // the box the mouse went down on
    ImVec2 select_from{0, 0};    // where a selection rectangle began, in canvas coordinates
    ImVec2 resize_from{0, 0};  // the size of a box when its corner was picked up

    Wire insert_at{};
    ImVec2 popup_at{0, 0};     // canvas position for a newly added box
    int menu_box = 0;          // box the right-click menu is about
    std::string filter;        // text typed into the "add box" menu
    std::string library_name;  // text typed into "save to library"
    std::string new_name;      // text typed into "rename"

    // The corners of the area that everything on the canvas fits in, as of the last frame, in
    // canvas coordinates. For taking a picture of it all.
    ImVec2 all_from{0, 0}, all_to{0, 0};
};

// Find the group a route leads to; nullptr if it no longer exists.
Group* follow(Group& root, const std::vector<int>& route);

// Draw the canvas into the current ImGui window. If the user asks to open a
// group box, a notebook or a library box, its id is returned; otherwise 0. `still` is for
// taking a picture: everything is drawn, but the mouse and the keys do nothing.
int draw_canvas(Document& doc, Group& group, View& view, bool still = false);
