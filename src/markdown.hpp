// markdown.hpp - draws the text cells of a notebook.
#pragma once

#include <string>

// Headings, lists, quotes, code, rules, **bold**, *italic* and `code`. Draws at the
// cursor, wrapping to `width` pixels.
void draw_markdown(const std::string& text, float width);
