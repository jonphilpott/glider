// markdown.cpp - the useful tenth of Markdown.
//
// ImGui can wrap text, but only in one font at a time. A sentence with a **bold** word
// in it needs two. So we do the wrapping ourselves: cut the text into words, each with
// its own font, and lay them out one after another, starting a new line whenever the
// next word doesn't fit.
#include "markdown.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <vector>

#include "images.hpp"
#include "imgui.h"
#include "syntax.hpp"
#include "theme.hpp"

Links links;

namespace {

struct Word {
    std::string text;
    ImFont* font;
    bool space;  // is there a space before it? ("**un**usual" has none in the middle)
    std::string link;  // where it leads, if it's part of one
};

// If there's a [something](somewhere) at `at`, find both and where it ends. A web address can
// have brackets of its own, so count them.
bool read_link(const std::string& s, size_t at, std::string& words, std::string& where, size_t& end) {
    if (at >= s.size() || s[at] != '[') return false;
    const size_t middle = s.find("](", at);
    if (middle == std::string::npos) return false;
    int depth = 1;
    for (end = middle + 2; end < s.size(); ++end) {
        if (s[end] == '(') ++depth;
        if (s[end] == ')' && --depth == 0) break;
    }
    if (depth || end == middle + 2) return false;
    words = s.substr(at + 1, middle - at - 1);
    where = s.substr(middle + 2, end - middle - 2);
    ++end;
    return true;
}

// Is this whole line an image? They don't go in the middle of a sentence: flowing text round
// pictures is the sort of thing that browsers are for.
bool read_image(const std::string& line, std::string& words, std::string& file) {
    const size_t start = line.find_first_not_of(' ');
    size_t end = 0;
    return start != std::string::npos && line[start] == '!' && read_link(line, start + 1, words, file, end) &&
           line.find_first_not_of(" \r", end) == std::string::npos;
}

// The length of a bare web address at `at`, or 0. The full stop after one isn't part of it.
size_t address_length(const std::string& s, size_t at) {
    if (s.compare(at, 7, "http://") != 0 && s.compare(at, 8, "https://") != 0) return 0;
    size_t end = std::min(s.size(), s.find_first_of(" <>\"", at));
    while (std::string(".,;:!?'*").find(s[end - 1]) != std::string::npos) --end;
    const std::string address = s.substr(at, end - at);
    if (address.back() == ')' && std::count(address.begin(), address.end(), '(') < std::count(address.begin(), address.end(), ')')) --end;
    return end - at > 8 ? end - at : 0;
}

// Cut a paragraph into words, working out which are bold and so on.
void split(const std::string& s, ImFont* normal, std::vector<Word>& words) {
    std::string word;
    bool space = false;
    auto finish = [&](ImFont* font) {
        if (!word.empty()) words.push_back({word, font, space, ""});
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
        // 2. A link. Its words may be bold and so on, so split them in the same way.
        std::string inside, where;
        size_t end = 0;
        if (s[i] == '[' && (i == 0 || s[i - 1] != '!') && read_link(s, i, inside, where, end)) {
            finish(normal);
            const size_t first = words.size();
            split(inside.empty() ? where : inside, normal, words);
            for (size_t k = first; k < words.size(); ++k) words[k].link = where;
            if (first < words.size()) words[first].space = space, space = false;
            i = end;
            continue;
        }
        if (const size_t length = word.empty() || word == "(" ? address_length(s, i) : 0) {
            finish(normal);
            words.push_back({s.substr(i, length), normal, space, s.substr(i, length)});
            space = false;
            i += length;
            continue;
        }
        // 3. An ordinary letter or space.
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

// Lay out words within `width`, `indent` in from the left. True if the mouse is on a link.
bool draw_words(const std::vector<Word>& words, float width, float indent, float size, ImU32 colour) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float line = size * 1.35f;
    float x = indent, y = 0;
    std::string under;  // the link that the mouse is on
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    for (size_t i = 0; i < words.size(); ++i) {
        const Word& w = words[i];
        ImFont* font = w.font ? w.font : ImGui::GetFont();
        std::string text = w.text;
        auto measure = [&] { return font->CalcTextSizeA(size, 1e9f, 0, text.data(), text.data() + text.size()).x; };
        float gap = w.space && x > indent ? size * 0.27f : 0;
        float wide = measure();
        // A full stop stays with the word before it, even if it pokes out a little.
        const bool stuck = !w.space && text.size() <= 2;
        if (x > indent && x + gap + wide > width && !stuck) {
            x = indent;
            y += line;
            gap = 0;
        }
        // Web addresses can be longer than the page. Resting the mouse on it shows the rest.
        if (!w.link.empty() && x + gap + wide > width && text.size() > 4) {
            const float room = width - x - gap - size * 0.4f;
            size_t keep = std::max<size_t>(1, (size_t)(text.size() * std::max(0.0f, room / wide)));
            for (; keep > 1; --keep) {
                while (keep > 1 && ((unsigned char)w.text[keep] & 0xC0) == 0x80) --keep;  // not half a letter
                text = w.text.substr(0, keep) + "...";
                if (measure() <= room) break;
            }
            wide = measure();
        }
        const ImVec2 from(at.x + x + gap, at.y + y);
        draw->AddText(font, size, from, colour, text.data(), text.data() + text.size());
        if (!w.link.empty()) {
            // Underlined, and so is the space before it if that's in the middle of the link.
            const bool joined = gap > 0 && i > 0 && words[i - 1].link == w.link;
            const float left = from.x - (joined ? gap : 0), under_it = std::round(from.y + size * 1.02f);
            draw->AddLine(ImVec2(left, under_it), ImVec2(from.x + wide, under_it), faded(colour, 130), std::max(1.0f, size / 14));
            if (mouse.x >= left && mouse.x < from.x + wide && mouse.y >= from.y && mouse.y < from.y + line) under = w.link;
        }
        x += gap + wide;
    }
    ImGui::Dummy(ImVec2(width, y + line));  // tell ImGui how much room that took

    // The mouse may be in the right place, but over something that's on top of us.
    if (under.empty() || !ImGui::IsItemHovered()) return false;
    links.over = under;
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 moved = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0);  // moving a box by its text isn't a click
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && std::fabs(moved.x) + std::fabs(moved.y) < 4) links.followed = under;
    return true;
}

// An image, at its own size or as wide as there's room for.
void draw_image(const std::string& words, const std::string& name, float width, float indent) {
    const float size = ImGui::GetFontSize(), room = std::max(1.0f, width - indent);
    const std::string file = files.find ? files.find(name) : "";
    const Image* picture = file.empty() ? nullptr : &image(file);
    if (!picture || !picture->problem.empty()) {
        const std::string trouble = "(" + (words.empty() ? "" : words + ": ") + name + " is " + (picture ? picture->problem : "missing") + ")";
        std::vector<Word> said;
        std::istringstream in(trouble);
        for (std::string word; in >> word;) said.push_back({word, fonts().italic, true, ""});
        draw_words(said, width, indent, size, theme().ink2);
        return;
    }
    // Letters are 14 high when nothing's zoomed, so this makes images grow along with them.
    const float s = std::min(size / 14, room / picture->width);
    const ImVec2 at = ImGui::GetCursorScreenPos(), from(at.x + indent, at.y);
    const ImVec2 to(from.x + picture->width * s, from.y + picture->height * s);
    ImGui::Dummy(ImVec2(width, to.y - at.y));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // Some screens have several dots to each unit of size, and so do pictures of the canvas.
    if (ImTextureData* copy = copy_for(*picture, (to.x - from.x) * ImGui::GetIO().DisplayFramebufferScale.x))
        draw->AddImage(copy->GetTexRef(), from, to);
    draw->AddRect(from, to, theme().line);  // or a white one would have no edges
}

}  // namespace

std::vector<std::string> images_in(const std::string& text) {
    std::vector<std::string> found;
    std::istringstream lines(text);
    std::string words, file;
    for (std::string line; std::getline(lines, line);)
        if (read_image(line, words, file)) found.push_back(file);
    return found;
}

bool draw_markdown(const std::string& text, float width) {
    const float size = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, size * 0.3f));
    std::istringstream lines(text);
    std::string line, paragraph, block;
    bool code = false, scheme = false, item = false;  // are we in some code? Is the paragraph a list item?
    bool on_link = false;
    float hang = 0;  // how far in from the left the paragraph is

    auto body = [&](const std::string& s, float indent, ImFont* font, ImU32 colour) {
        std::vector<Word> words;
        split(s, font, words);
        on_link |= draw_words(words, width, indent, size, colour);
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
        std::string words_for_it, file;

        if (hashes && hashes <= 4 && line[hashes] == ' ') {
            finish();
            const float bigger[] = {2.0f, 1.5f, 1.2f, 1.0f};
            std::vector<Word> words;
            split(line.substr(hashes + 1), fonts().serif, words);
            on_link |= draw_words(words, width, 0, size * bigger[hashes - 1], theme().ink);
        } else if (read_image(line, words_for_it, file)) {
            const float in = item && start > 0 ? hang : 0;  // under a list item, if set in from the left
            finish();
            draw_image(words_for_it, file, width, in);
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
    return on_link;
}
