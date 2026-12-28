// markdown.hpp - draws the text cells of a notebook.
#pragma once

#include <string>
#include <vector>

// Headings, lists, quotes, code, rules, **bold**, *italic*, `code`, [links](where), and, on a
// line of its own, ![an image](file.png). Draws at the cursor, wrapping to `width` pixels.
// True if the mouse is on a link, so that a click there isn't taken to mean something else.
bool draw_markdown(const std::string& text, float width);

// The link under the mouse, and the one that was clicked, or "". app.cpp deals with them, as
// they may lead to another document, and it wouldn't do to swap that while drawing this one.
struct Links {
    std::string over, followed;
};
extern Links links;

// The files that the images in some text come from.
std::vector<std::string> images_in(const std::string& text);
