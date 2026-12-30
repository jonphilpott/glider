// theme.hpp - every colour and font in one place.
//
// The look follows the BuddhaBox patch editor: black ink on white paper,
// hairline rules, serif headings, no colour. Emphasis comes from weight, line
// thickness and type. Dark mode is the same thing inverted.
#pragma once

#include "imgui.h"

// What to call the shortcut key in labels. (ImGui makes ImGuiMod_Ctrl mean Cmd on a Mac.)
#ifdef __APPLE__
#define SHORTCUT_KEY "Cmd"
#else
#define SHORTCUT_KEY "Ctrl"
#endif

struct Theme {
    ImU32 paper;  // background
    ImU32 ink;    // text, outlines, wires
    ImU32 ink2;   // secondary text
    ImU32 ink3;   // quiet text, captions
    ImU32 line;   // hairlines
    ImU32 wash;   // barely-there fill for hover
};

// A font left as nullptr means "keep whatever is current", so everything still
// works if a font file is missing (and in the tests, which load none).
struct Fonts {
    ImFont* sans = nullptr;
    ImFont* bold = nullptr;
    ImFont* serif = nullptr;
    ImFont* italic = nullptr;          // matched to sans, to go in the middle of a sentence
    ImFont* heading_italic = nullptr;  // the same letters, matched to serif
    ImFont* mono = nullptr;   // for Scheme, where lining things up matters
    ImFont* mono_bold = nullptr;
};

const Theme& theme();

// Paper colours for notebooks and sticky notes: the one place where there's any colour.
// Each is pale in light mode and deep in dark mode, so that the ink still shows up.
struct Paper {
    const char* name;
    ImU32 light, dark;
};
extern const Paper papers[5];
ImU32 paper_colour(const char* name);  // ordinary paper if there's no such colour
Fonts& fonts();
bool is_dark();
void set_dark(bool dark);  // also restyles Dear ImGui
// How big everything is: 1 is normal, 2 is twice the size. This is separate from
// zooming the canvas, which leaves the menus alone. Sizes given in pixels should be
// multiplied by it.
float ui_scale();
void set_ui_scale(float scale);
void load_fonts();         // call once, after ImGui::CreateContext()

// Draw a hairline under the input box just submitted, `width` pixels wide.
void underline(float width);
// A rounded button that inverts when the mouse is over it.
bool pill(const char* label);
// The Glider mark: the five live cells of a Life glider.
void draw_glider(ImDrawList* draw, ImVec2 top_left, float size, ImU32 colour);

// A colour made more see-through: 255 leaves it as it is, and 0 is invisible.
inline ImU32 faded(ImU32 c, int shade) {
    const ImU32 alpha = ((c >> IM_COL32_A_SHIFT) & 0xFF) * shade / 255;
    return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}
