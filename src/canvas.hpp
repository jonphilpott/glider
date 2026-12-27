// canvas.hpp - draws one patch and turns mouse and keys into edits.
#pragma once

#include <string>
#include <vector>

#include "document.hpp"
#include "imgui.h"

// What we remember about one tab. A tab is identified by the chain of patch box
// ids leading to it (empty = the top patch), NOT by a pointer: boxes can be
// deleted or reloaded at any time, which would leave a pointer "dangling"
// (pointing at memory that has been freed).
struct View {
    std::vector<int> route;
    int page = 0;  // a notebook box in that patch, if this tab shows its page
    ImVec2 pan{40, 40};
    float zoom = 1.0f;

    int selected_box = 0;
    bool wire_selected = false;
    Wire selected_wire{};

    // What the mouse is currently doing.
    enum class Drag { None, Box, Pan, Wire } drag = Drag::None;
    Wire pending{};            // the half-made wire while dragging
    bool from_output = true;   // which end we started from
    bool moved = false;
    ImVec2 resize_from{0, 0};  // the size of a box when its corner was picked up

    ImVec2 popup_at{0, 0};     // patch position for a newly added box
    int menu_box = 0;          // box the right-click menu is about
    std::string filter;        // text typed into the "add box" menu
    std::string library_name;  // text typed into "save to library"
    std::string new_name;      // text typed into "rename"
};

// Find the patch a route leads to; nullptr if it no longer exists.
Patch* follow(Patch& root, const std::vector<int>& route);

// Draw the canvas into the current ImGui window. If the user asks to open a
// patch box or a notebook, its id is returned; otherwise 0.
int draw_canvas(Document& doc, Patch& patch, View& view);
