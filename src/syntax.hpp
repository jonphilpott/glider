// syntax.hpp - showing Scheme nicely: what's a comment, what's text, and which bracket
// goes with which.
//
// There are no colours, in keeping with the rest of Glider. Keywords are bold, comments
// and brackets are quiet, and a bracket beside the cursor lights up with its partner.
#pragma once

#include <string>
#include <vector>

#include "imgui.h"

enum class Ink : unsigned char { Plain, Keyword, Text, Comment, Bracket };

struct Syntax {
    std::vector<Ink> ink;      // one for every byte of the text
    std::vector<int> partner;  // for a bracket, the position of the one it goes with, or
                               // `alone`. For anything else, `not_a_bracket`.
    int open = 0;              // how many brackets, quotes or comments aren't finished

    static constexpr int alone = -1, not_a_bracket = -2;
};
Syntax read_syntax(const std::string& text);

// Which bracket is the cursor beside? -1 for none.
int bracket_beside(const Syntax& syntax, const std::string& text, int cursor);

// Draw some Scheme at the cursor, wrapped to `width`.
void draw_scheme(const std::string& text, float width);

// A field for editing several lines, exactly as tall as its contents, unless they're
// taller than `most`, when it scrolls. True if it was edited. `callback` is as for
// ImGui::InputTextMultiline. `leaving` becomes -1 or 1 if an arrow key was pressed that
// should go to whatever is above or below: at the first or last line, or with Ctrl.
// `cursor_y` becomes how far down the field the cursor's line is, if it's being edited.
bool edit_field(const char* id, std::string& text, float width, float most, bool scheme,
                ImGuiInputTextCallback callback, void* user_data, int* leaving = nullptr, float* cursor_y = nullptr);
// A callback for edit_field that types like a programmer's editor: Enter starts a new line,
// indented to suit, and Shift+Enter sets `run` instead. Its user_data is one of these.
struct Typist {
    bool enter = false, run = false;
    bool scheme = true;
    std::string paste;       // put this in, on a line of its own
    int* landing = nullptr;  // if it's 1 or 2, put the cursor at the start or the end
};
int typist(ImGuiInputTextCallbackData* data);

// How tall edit_field will be.
float field_height(const std::string& text, float width, bool scheme);
