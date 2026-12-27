// drawing.hpp - pictures made of shapes, as recorded by (draw ...) or a box's face.
//
// The commands, and what each one records, are under "drawing" in scheme/glider.scm.
// This half turns a recording into triangles for ImGui, afresh in every frame. Since
// it's kept as shapes and not as pixels, it is sharp at any size.
#pragma once

#include <string>
#include <vector>

#include "imgui.h"
#include "script.hpp"
#include "value.hpp"

struct Shape {
    // These numbers also appear in glider.scm.
    enum Kind {
        Line = 0,         // x y, x y, ...
        Polygon = 1,      // the same, but joined up
        Rect = 2,         // x y width height
        RoundedRect = 3,  // x y width height radius
        Ellipse = 4,      // x y radius-x radius-y
        Arc = 5,          // x y radius start end
        Curve = 6,        // x y, then for each piece: two control points and an end point
        Point = 7,        // x y
        ClosedCurve = 8,  // as Curve
        Text = 9,         // x y size align
        Cells = 10,       // x y width height
    };
    int kind = 0;
    float matrix[6] = {1, 0, 0, 1, 0, 0};  // where it goes; explained in glider.scm
    std::vector<float> n;                  // the numbers listed above
    long long fill = 0, stroke = 0;        // colours, or 0 for none
    float weight = 1;                      // the thickness of its lines
    Value extra;                           // the text, or the grid
};

struct Drawing {
    float width = 0, height = 0;
    std::vector<Shape> shapes;
    Kept original;  // the Scheme version, to hand back if it returns to Scheme
};

// Understand a drawing in the form that value->plain gives it.
DrawingPtr read_drawing(SCM plain);

// Save it as an SVG file, replacing any there already. Returns what went wrong, or "".
std::string save_svg(const Drawing& drawing, const std::string& file);

// Somewhere to type a file's name, and a button to save the drawing there. `name` is what
// to suggest, such as "view-1".
void svg_saver(const Drawing& drawing, const std::string& name);

// Paint with the top left corner at `at`, `zoom` times its natural size. Anything beyond
// its edges is cut off.
void paint_drawing(const Drawing& drawing, ImVec2 at, float zoom);
