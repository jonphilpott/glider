// markdown.cpp - the useful tenth of Markdown.
//
// ImGui can wrap text, but only in one font at a time. A sentence with a **bold** word
// in it needs two. So we do the wrapping ourselves: cut the text into words, each with
// its own font, and lay them out one after another, starting a new line whenever the
// next word doesn't fit.
#include "markdown.hpp"

#include <cctype>
#include <sstream>
#include <vector>

#include "imgui.h"
#include "syntax.hpp"
#include "theme.hpp"

namespace {

struct Word {
    std::string text;
    ImFont* font;
    bool space;  // is there a space before it? ("**un**usual" has none in the middle)
};

// Cut a paragraph into words, working out which are bold and so on.
void split(const std::string& s, ImFont* normal, std::vector<Word>& words) {
    std::string word;
    bool space = false;
    auto finish = [&](ImFont* font) {
        if (!word.empty()) words.push_back({word, font, space});
        if (!word.empty()) space = false;
        word.clear();
    };
    for (size_t i = 0; i < s.size();) {
        // 1. A marker only counts if there's a matching one later, so that
        //    "2 * 3" and lone stars are left alone.
        const char* marker = nullptr;
        ImFont* font = nullptr;
        if (s.compare(i, 2, "**") == 0) marker = "**", font = fonts().bold;
        else if (s[i] == '*') marker = "*", font = normal == fonts().serif ? fonts().heading_italic : fonts().italic;
        else if (s[i] == '`') marker = "`", font = fonts().mono;
        if (marker) {
            size_t length = std::string(marker).size(), start = i + length, end = s.find(marker, start);
            if (end != std::string::npos && end > start && s[start] != ' ') {
                finish(normal);
                // What's between the markers may be several words.
                for (size_t k = start; k < end; ++k) {
                    if (s[k] == ' ') {
                        finish(font);
                        space = true;
                    } else {
                        word += s[k];
                    }
                }
                finish(font);
                i = end + length;
                continue;
            }
        }
        // 2. An ordinary letter or space.
        if (s[i] == ' ') {
            finish(normal);
            space = true;
        } else {
            word += s[i];
        }
        ++i;
    }
    finish(normal);
}

// Lay out words within `width`, `indent` in from the left.
void draw_words(const std::vector<Word>& words, float width, float indent, float size, ImU32 colour) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float line = size * 1.35f;
    float x = indent, y = 0;
    for (const Word& w : words) {
        ImFont* font = w.font ? w.font : ImGui::GetFont();
        const char *begin = w.text.data(), *end = begin + w.text.size();
        float gap = w.space && x > indent ? size * 0.27f : 0;
        float wide = font->CalcTextSizeA(size, 1e9f, 0, begin, end).x;
        if (x > indent && x + gap + wide > width) {
            x = indent;
            y += line;
            gap = 0;
        }
        draw->AddText(font, size, ImVec2(at.x + x + gap, at.y + y), colour, begin, end);
        x += gap + wide;
    }
    ImGui::Dummy(ImVec2(width, y + line));  // tell ImGui how much room that took
}

}  // namespace

void draw_markdown(const std::string& text, float width) {
    const float size = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, size * 0.3f));
    std::istringstream lines(text);
    std::string line, paragraph, block;
    bool code = false, scheme = false, item = false;  // are we in some code? Is the paragraph a list item?
    float hang = 0;  // how far in from the left the paragraph is

    auto body = [&](const std::string& s, float indent, ImFont* font, ImU32 colour) {
        std::vector<Word> words;
        split(s, font, words);
        draw_words(words, width, indent, size, colour);
    };
    // Neighbouring lines join up into one paragraph.
    auto finish = [&] {
        if (!paragraph.empty()) body(paragraph, hang, fonts().sans, theme().ink);
        paragraph.clear();
        hang = 0;
        item = false;
    };

    while (std::getline(lines, line)) {
        // 1. Between ``` marks, everything is code, exactly as written. ```scheme is drawn as
        //    it is in a cell.
        size_t start = line.find_first_not_of(' ');
        if (start != std::string::npos && line.compare(start, 3, "```") == 0) {
            finish();
            if (code && scheme && !block.empty()) {
                block.pop_back();  // the last new line
                draw_scheme(block, width);
            }
            block.clear();
            code = !code;
            scheme = code && line.compare(start + 3, 6, "scheme") == 0;
            continue;
        }
        if (code) {
            if (scheme) {
                block += line + "\n";
                continue;
            }
            ImGui::PushFont(fonts().mono, 0);
            ImGui::TextUnformatted(line.c_str());
            ImGui::PopFont();
            continue;
        }

        // 2. Lines that mean something special by how they begin.
        if (start == std::string::npos) {  // blank: the end of a paragraph
            finish();
            ImGui::Dummy(ImVec2(0, size * 0.3f));
            continue;
        }
        size_t hashes = 0, digits = start;
        while (line[hashes] == '#') ++hashes;
        while (digits < line.size() && std::isdigit((unsigned char)line[digits])) ++digits;
        const float indent = (start / 2 + 1) * size * 1.2f;

        if (hashes && hashes <= 4 && line[hashes] == ' ') {
            finish();
            const float bigger[] = {2.0f, 1.5f, 1.2f, 1.0f};
            std::vector<Word> words;
            split(line.substr(hashes + 1), fonts().serif, words);
            draw_words(words, width, 0, size * bigger[hashes - 1], theme().ink);
        } else if (line == "---") {
            finish();
            ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x, at.y + size / 2), ImVec2(at.x + width, at.y + size / 2), theme().line);
            ImGui::Dummy(ImVec2(width, size));
        } else if (line.compare(start, 2, "- ") == 0 || line.compare(start, 2, "* ") == 0) {
            finish();
            ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + indent - size * 0.6f, at.y + size * 0.68f), size * 0.14f, theme().ink);
            paragraph = line.substr(start + 2);
            hang = indent;
            item = true;
        } else if (digits > start && line.compare(digits, 2, ". ") == 0) {
            finish();
            ImVec2 at = ImGui::GetCursorScreenPos();
            std::string number = line.substr(start, digits - start + 1);
            ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + indent - size * 1.1f, at.y), theme().ink2, number.c_str());
            paragraph = line.substr(digits + 2);
            hang = indent + size * 0.3f;
            item = true;
        } else if (line.compare(start, 2, "> ") == 0) {
            finish();
            body(line.substr(start + 2), size, fonts().italic, theme().ink2);
        } else {
            // 3. Otherwise, more of a paragraph, or of a list item if it's set in from the left.
            if (item && start == 0) finish();
            if (!paragraph.empty()) paragraph += ' ';
            paragraph += line.substr(start);
        }
    }
    finish();
    if (code && !block.empty()) draw_scheme(block, width);  // the closing ``` hasn't been typed yet
    ImGui::PopStyleVar();
}
