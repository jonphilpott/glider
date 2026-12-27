// help.hpp - explaining things, without being asked and when asked.
//
//   - A line along the bottom of the window shows how to call whatever you're typing. Lisp
//     machines had one too.
//   - Rest the mouse on a word of Scheme, and it's explained.
//   - The Help window (F1) has everything, to browse and search.
//
// None of the explanations are here. They're beside the things they explain: (document! ...)
// in the .scm files, (doc ...) in library boxes, `about` in the C++ ones, and the README.
#pragma once

#include <string>
#include <vector>

#include "script.hpp"
#include "syntax.hpp"

// ---- for whoever is drawing Scheme ----
// Whose names does it use? A page's own, so that its functions and sliders can be explained
// too, or nobody's in particular (nullptr). Stays that way until the next call.
void help_names(const Kept* session);
// Someone is typing here, with the cursor at this position in the text.
void help_typing(const std::string& text, const Syntax& syntax, int cursor);
// The mouse is resting on this letter of it.
void help_mouse(const std::string& text, const Syntax& syntax, int letter);

// ---- for app.cpp ----
void begin_help();                 // at the start of each frame
void draw_help_line(float width);  // the line along the bottom
void draw_help_tip();              // the explanation beside the mouse. Do this last
void toggle_help();                // open the window, at whatever you were typing or pointing to
void draw_help(const std::string& readme);  // the window, if it's open. `readme` is a file name

// ---- the parts that can be tested on their own ----
// The calls that a position is inside, the innermost first. In (map (f 1) |x) it's just map, at
// its second input, which is number 1. At the name itself, the number is -1.
struct Call {
    std::string name;
    int input;
};
std::vector<Call> calls_around(const std::string& text, const Syntax& syntax, int cursor);
// Where input number `n` is in an example such as "(evolve world view rule [#:edge value])", as
// a (start, end). The last one repeats if it's followed by "...". (0, 0) if there isn't one.
std::pair<int, int> input_in(const std::string& example, int n);
