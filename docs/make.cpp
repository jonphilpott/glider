// make.cpp - writes the HTML documentation:  make docs
//
// Most of what the docs say is already written down somewhere, and a second copy would soon be
// wrong. So this gathers it, just as the Help window does (see gather in src/help.cpp):
//   - the guides are chapters of README.md
//   - the boxes, with their ports and settings, come from the boxes themselves
//   - the Scheme reference comes from the (document! ...) lines in scheme/
// Only docs/start.md is written specially. The look is in style.css, and what moves is in
// glider.js.
//
// The results are plain files, with no server or libraries needed: open docs/index.html.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "document.hpp"
#include "script.hpp"
#include "syntax.hpp"

using std::string;

// ---------------------------------------------------------------- words ---

// "Escaping": <, > and & mean something in HTML, so write them another way when we just want
// to show them. Quotes matter too, inside title="...".
static string safe(const string& s) {
    string out;
    for (char c : s) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

// For the end of a web address. `string->text?` would otherwise be read as a question.
static string in_address(const string& s) {
    string out;
    for (unsigned char c : s) {
        char hex[4];
        if (std::isalnum(c) || std::strchr("-_.~!*", c)) out += (char)c;
        else std::snprintf(hex, sizeof hex, "%%%02X", c), out += hex;
    }
    return out;
}

// "Using the canvas" -> "using-the-canvas", for file names and headings.
static string slug(const string& title) {
    string out;
    for (unsigned char c : title) {
        if (std::isalnum(c)) out += (char)std::tolower(c);
        else if (!out.empty() && out.back() != '-') out += '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out;
}

static string read_all(const string& file) {
    std::ifstream in(file);
    if (!in) {
        std::fprintf(stderr, "docs: can't read %s\n", file.c_str());
        std::exit(1);
    }
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}

// Where to find things that are mentioned in `code`. Filled in before any page is written.
static std::map<string, string> places;

// ------------------------------------------------------ Markdown to HTML ---

// Scheme, marked up by the same code that draws it in a notebook: keywords are bold, and
// comments and brackets are quiet.
static string scheme(const string& code) {
    const Syntax syntax = read_syntax(code);
    string out;
    for (size_t i = 0; i < code.size();) {
        size_t end = i + 1;
        while (end < code.size() && syntax.ink[end] == syntax.ink[i]) ++end;
        const string piece = safe(code.substr(i, end - i));
        switch (syntax.ink[i]) {
            case Ink::Keyword: out += "<b>" + piece + "</b>"; break;
            case Ink::Text: out += "<span class=s>" + piece + "</span>"; break;
            case Ink::Comment: out += "<span class=c>" + piece + "</span>"; break;
            case Ink::Bracket: out += "<span class=p>" + piece + "</span>"; break;
            default: out += piece;
        }
        i = end;
    }
    return out;
}

static string cell(const string& code, bool is_scheme) {
    return "<div class=cell><button class=ring title=\"Copy\" aria-label=\"Copy this code\"></button><pre>" +
           (is_scheme ? scheme(code) : safe(code)) + "</pre></div>\n";
}

// `code`, **bold**, *italic* and [links](where), in the middle of a line. What boxes and Scheme
// say about themselves isn't Markdown, and is full of names like *~, so there it's only `code`.
static string inline_marks(const string& s, bool only_code = false) {
    string out;
    for (size_t i = 0; i < s.size();) {
        // 1. Code comes first, as a * inside it is just a *.
        if (s[i] == '`') {
            const size_t end = s.find('`', i + 1);
            if (end != string::npos) {
                const string code = s.substr(i + 1, end - i - 1);
                const auto place = places.find(code);
                const string shown = "<code>" + safe(code) + "</code>";
                out += place == places.end() ? shown : "<a href=\"" + place->second + "\">" + shown + "</a>";
                i = end + 1;
                continue;
            }
        }
        if (only_code) {
            out += safe(s.substr(i++, 1));
            continue;
        }
        // 2. Emphasis. The marks must hug the words, or 2 * 3 * 4 would be italic.
        for (const char* mark : {"**", "*"}) {
            const size_t n = std::strlen(mark);
            if (s.compare(i, n, mark) != 0 || i + n >= s.size() || s[i + n] == ' ') continue;
            const size_t end = s.find(mark, i + n);
            if (end == string::npos || s[end - 1] == ' ') continue;
            const string tag = n == 2 ? "strong" : "em";
            out += "<" + tag + ">" + inline_marks(s.substr(i + n, end - i - n)) + "</" + tag + ">";
            i = end + n;
            goto next;
        }
        // 3. Links.
        if (s[i] == '[') {
            const size_t middle = s.find("](", i), end = middle == string::npos ? middle : s.find(')', middle);
            if (end != string::npos) {
                out += "<a href=\"" + safe(s.substr(middle + 2, end - middle - 2)) + "\">" + inline_marks(s.substr(i + 1, middle - i - 1)) + "</a>";
                i = end + 1;
                continue;
            }
        }
        out += safe(s.substr(i, 1));
        ++i;
    next:;
    }
    return out;
}

static size_t indent_of(const string& line) { return std::min(line.find_first_not_of(' '), line.size()); }
// "- " or "12. ": how long is the mark at the start of a list's item? 0 if there isn't one.
static size_t bullet(const string& s) {
    if (s.compare(0, 2, "- ") == 0) return 2;
    size_t i = 0;
    while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
    return i && s.compare(i, 2, ". ") == 0 ? i + 2 : 0;
}

struct Heading { string id, words; };

// Only what README.md uses. An item in a list can hold paragraphs and code of its own, so this
// takes the item's lines, without their indent, and calls itself: "recursion".
static string markdown(const std::vector<string>& lines, std::vector<Heading>* headings) {
    string out;
    for (size_t i = 0; i < lines.size();) {
        const string& line = lines[i];
        // 1. A gap.
        if (indent_of(line) == line.size()) {
            ++i;
            continue;
        }
        // 2. Code: between ``` marks, or indented by four.
        if (line.compare(0, 3, "```") == 0) {
            string code;
            for (++i; i < lines.size() && lines[i].compare(0, 3, "```") != 0; ++i) code += lines[i] + "\n";
            ++i;
            if (!code.empty()) code.pop_back();
            out += cell(code, line == "```scheme");
            continue;
        }
        if (indent_of(line) >= 4) {
            string code;
            for (; i < lines.size() && indent_of(lines[i]) >= 4; ++i) code += lines[i].substr(4) + "\n";
            code.pop_back();
            out += cell(code, false);
            continue;
        }
        // 3. A heading. ### in a chapter is the second level on its page.
        if (line.compare(0, 4, "### ") == 0) {
            const Heading h{slug(line.substr(4)), line.substr(4)};
            if (headings) headings->push_back(h);
            out += "<h2 id=\"" + h.id + "\">" + inline_marks(h.words) + "</h2>\n";
            ++i;
            continue;
        }
        // 4. A picture on a line of its own.
        if (line.compare(0, 2, "![") == 0) {
            const size_t middle = line.find("](");
            out += "<img src=\"" + safe(line.substr(middle + 2, line.size() - middle - 3)) + "\" alt=\"" + safe(line.substr(2, middle - 2)) + "\">\n";
            ++i;
            continue;
        }
        // 5. A list: gather each item's lines, and do those by themselves.
        if (const size_t first = bullet(line)) {
            const string tag = line[0] == '-' ? "ul" : "ol";
            out += "<" + tag + ">\n";
            while (i < lines.size() && bullet(lines[i])) {
                std::vector<string> item{lines[i].substr(bullet(lines[i]))};
                for (++i; i < lines.size(); ++i) {
                    const size_t in = indent_of(lines[i]);
                    if (in == lines[i].size()) {   // a gap belongs to the item if more of it follows
                        if (i + 1 < lines.size() && indent_of(lines[i + 1]) >= 2 && indent_of(lines[i + 1]) < lines[i + 1].size()) item.push_back("");
                        else break;
                    } else if (in >= 2) item.push_back(lines[i].substr(std::min(in, first)));
                    else break;
                }
                string inside = markdown(item, nullptr);
                // A lone paragraph doesn't need the space round it that <p> has.
                if (inside.compare(0, 3, "<p>") == 0 && inside.find("<p>", 1) == string::npos) {
                    inside.erase(0, 3);
                    inside.erase(inside.find("</p>"), 4);
                }
                out += "<li>" + inside + "</li>\n";
                while (i + 1 < lines.size() && lines[i].empty() && bullet(lines[i + 1])) ++i;
            }
            out += "</" + tag + ">\n";
            continue;
        }
        // 6. A paragraph, up to a gap or the start of something else.
        string words;
        for (; i < lines.size() && indent_of(lines[i]) < lines[i].size() && lines[i].compare(0, 3, "```") != 0 &&
               (words.empty() || !bullet(lines[i])); ++i)
            words += (words.empty() ? "" : "\n") + lines[i];
        out += "<p>" + inline_marks(words) + "</p>\n";
    }
    return out;
}

static std::vector<string> lines_of(const string& text) {
    std::vector<string> lines;
    std::istringstream in(text);
    for (string line; std::getline(in, line);) lines.push_back(line);
    return lines;
}

// ---------------------------------------------------------------- pages ---

struct Page {
    string file, title, kind;      // kind: which heading it's under, down the side
    string body;
    std::vector<Heading> headings; // shown down the side while you're on the page
};
static std::vector<Page> pages;
static std::vector<std::array<string, 4>> found;   // for searching: name, kind, address, words

static const char* mark =   // the five live cells, as in draw_glider in src/theme.cpp
    "<svg viewBox=\"0 0 3 3\" aria-hidden=true><circle cx=1.5 cy=.5 r=.42 /><circle cx=2.5 cy=1.5 r=.42 />"
    "<circle cx=.5 cy=2.5 r=.42 /><circle cx=1.5 cy=2.5 r=.42 /><circle cx=2.5 cy=2.5 r=.42 /></svg>";

static string head(const string& title, const string& file) {
    auto pill = [&](const char* to, const char* words) {
        return string("<a class=\"pill wide\" href=\"") + to + "\"" + (file == to ? " aria-current=page" : "") + ">" + words + "</a>\n";
    };
    return "<!DOCTYPE html>\n<!-- Written by docs/make.cpp. Don't edit this: change what it came from, and run `make docs`. -->\n"
           "<html lang=en>\n<head>\n<meta charset=utf-8>\n<meta name=viewport content=\"width=device-width, initial-scale=1\">\n"
           "<title>" + safe(title) + "</title>\n<link rel=stylesheet href=style.css>\n"
           // This runs before anything is drawn, or a dark page would flash white first.
           "<script>{ let t; try { t = localStorage.getItem('glider-docs-theme'); } catch {}\n"
           "document.documentElement.dataset.theme = t || (matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light'); }</script>\n"
           "</head>\n<body>\n<header class=bar>\n<a class=brand href=index.html>" + mark + "Glider</a>\n" +
           pill("start.html", "First steps") + pill("examples.html", "Examples") + pill("boxes.html", "Boxes") + pill("scheme.html", "Scheme") +
           (file == "index.html" ? "" : "<button class=\"pill narrow\" id=subjects aria-expanded=false>Subjects</button>\n") +
           "<button class=pill id=dark>Dark</button>\n</header>\n";
}

static void save_page(const string& name, const string& text) {
    std::ofstream out("docs/" + name);
    out << text;
    out.close();
    if (!out) {
        std::fprintf(stderr, "docs: can't write docs/%s\n", name.c_str());
        std::exit(1);
    }
}

static string side(const Page& here) {
    string out = "<aside class=side>\n<input class=search id=search type=search placeholder=\"search  /\" aria-label=\"Search the docs\" autocomplete=off>\n"
                 "<div id=found hidden></div>\n<nav>\n", kind;
    for (const Page& p : pages) {
        if (p.kind != kind) out += "<b>" + (kind = p.kind) + "</b>\n";
        out += "<a href=\"" + p.file + "\"" + (&p == &here ? " aria-current=page" : "") + ">" + safe(p.title) + "</a>\n";
    }
    return out + "</nav>\n</aside>\n";
}

static void write_page(size_t n) {
    const Page& p = pages[n];
    const bool last = n + 1 == pages.size();
    string out = head(p.title + " - Glider", p.file) + "<div class=desk>\n" + side(p) + "<main>\n<article class=\"box page\">\n"
                 "<div class=\"ports in\"><span class=port></span></div>\n<div class=title>notebook <i>" + slug(p.title) + "</i></div>\n<h1>" + safe(p.title) + "</h1>\n";
    if (p.headings.size() > 2) {
        out += "<div class=jump>";
        for (const Heading& h : p.headings) out += "<a class=pill href=\"#" + h.id + "\">" + safe(h.words) + "</a>\n";
        out += "</div>\n";
    }
    out += p.body + (last ? "" : "<div class=\"ports out\"><span class=port></span></div>\n") + "</article>\n";
    // A wire leads on to the next page. It's stretched to fit, but its line isn't.
    if (!last)
        out += "<svg class=onward viewBox=\"0 0 100 90\" preserveAspectRatio=none aria-hidden=true>"
               "<path vector-effect=non-scaling-stroke d=\"M50 6C50 50 91 40 91 90\" /></svg>\n"
               "<a class=\"box next\" href=\"" + pages[n + 1].file + "\"><div class=\"ports in\"><span class=port></span></div><small>next</small><span>" + safe(pages[n + 1].title) + "</span></a>\n";
    save_page(p.file, out + "</main>\n</div>\n<script src=search.js></script>\n<script src=glider.js></script>\n</body>\n</html>\n");
}

// ------------------------------------------------------------ the boxes ---

static string setting_text(const Value& v) {
    if (auto* t = v.text()) return *t;
    if (!v.number()) return "";
    char number[32];
    std::snprintf(number, sizeof number, "%g", *v.number());
    return number;
}

// A box as it looks on the canvas, and beside it, what everything on it is for.
static string draw_box(Box& b, const string& name) {
    // 1. Some settings are only for the box's own use, such as the cells of a notebook. On the
    //    canvas a control shows its value as a slider or a button, but that's beyond us here.
    auto ports = [](const std::vector<Port>& list, bool output) {
        string out = string("<div class=\"ports ") + (output ? "out" : "in") + "\">";
        for (const Port& p : list)
            out += string("<span class=\"port") + (!output && !p.triggers ? " quiet" : "") + "\" title=\"" + safe(p.name + ": " + p.about) + "\"></span>";
        return list.empty() ? "" : out + "</div>";
    };
    string knobs;
    int shown = 0;
    for (const Setting& s : b.settings) {
        const string now = setting_text(s.value);
        if (now.size() > 14 || ++shown > 6) continue;
        knobs += "<div class=knob><span>" + safe(now) + "</span><span>" + safe(s.name) + "</span></div>";
    }
    string out = "<section class=\"entry kind\" id=\"" + safe(name) + "\">\n<div class=\"box model\">" + ports(b.inputs, false) +
                 "<div class=title><a href=\"#" + in_address(name) + "\">" + safe(name) + "</a></div>" + knobs + ports(b.outputs, true) + "</div>\n"
                 "<div class=words><p>" + inline_marks(b.about, true) + "</p>\n";
    // 2. The same again in words, as a tooltip is no use on a phone, or to a screen reader.
    string plugs;
    auto list = [&](const char* title, const std::vector<Port>& some) {
        if (!some.empty()) plugs += string("<dt class=group>") + title + "</dt>";
        for (const Port& p : some) plugs += "<dt>" + safe(p.name) + "<small>" + type_name_of(p.type) + "</small></dt><dd>" + inline_marks(p.about, true) + "</dd>\n";
    };
    list("in", b.inputs);
    list("out", b.outputs);
    if (!b.settings.empty()) plugs += "<dt class=group>settings</dt>";
    for (const Setting& s : b.settings) plugs += "<dt>" + safe(s.name) + "</dt><dd>" + inline_marks(s.about, true) + "</dd>\n";
    if (!plugs.empty()) out += "<dl class=plugs>" + plugs + "</dl>\n";
    return out + "</div>\n</section>\n";
}

// ----------------------------------------------------------- everything ---

int main() {
    Document document("library");
    TimeLimit limit(load_limit);

    // 1. Ask the Scheme half for everything that's documented: ((subject entry ...) ...) and
    //    ((box ...) ...). See glider-help in scheme/listener.scm.
    SCM everything = scm_call_0(listener_procedure("glider-help"));
    struct Entry { string name, example, words; };
    std::vector<std::pair<string, std::vector<Entry>>> subjects;
    for (SCM l = scm_car(everything); scm_is_pair(l); l = scm_cdr(l)) {
        subjects.push_back({from_scheme_text(scm_caar(l)), {}});
        for (SCM e = scm_cdar(l); scm_is_pair(e); e = scm_cdr(e))
            subjects.back().second.push_back({from_scheme_text(scm_car(scm_car(e))), from_scheme_text(scm_cadr(scm_car(e))), from_scheme_text(scm_caddr(scm_car(e)))});
    }
    auto shelves = box_shelves();
    std::set<string> native(box_types().begin(), box_types().end());
    std::vector<string> library;
    for (SCM l = scm_cdr(everything); scm_is_pair(l); l = scm_cdr(l)) {
        const string name = from_scheme_text(scm_caar(l));
        if (!native.count(name)) library.push_back(name);
    }
    if (!library.empty()) shelves.push_back({"library", library});

    // 2. Note where everything will be, so that any mention of it can be a link. A few names,
    //    such as `noise`, are both a box and a procedure. The box wins, as the guides are
    //    mostly about those.
    for (auto& [subject, entries] : subjects)
        for (const Entry& e : entries) places[e.name] = "scheme.html#" + in_address(e.name);
    for (auto& [shelf, names] : shelves)
        for (const string& name : names) places[name] = "boxes.html#" + in_address(name);
    // Except these: in a guide, `in` is nearly always a notebook's, and not a group's.
    places.erase("in");
    places.erase("out");
    std::vector<string> examples;
    for (auto& f : std::filesystem::directory_iterator("examples"))
        if (f.path().extension() == ".glider") examples.push_back(f.path().stem().string());
    std::sort(examples.begin(), examples.end());
    for (const string& name : examples) places["examples/" + name + ".glider"] = "examples.html#" + name;

    // 3. First steps, and then the guides: chapters of the README, which begin with "## ".
    const string readme = read_all("README.md");
    std::map<string, std::vector<string>> chapters;
    string chapter;
    for (const string& line : lines_of(readme)) {
        if (line.compare(0, 3, "## ") == 0) chapter = line.substr(3);
        else chapters[chapter].push_back(line);
    }
    auto add_guide = [&](const string& file, const string& title, const string& kind, const std::vector<string>& lines) {
        Page p{file, title, kind, "", {}};
        p.body = markdown(lines, &p.headings);
        found.push_back({title, "guide", file, ""});
        for (const Heading& h : p.headings) found.push_back({h.words, title, file + "#" + h.id, ""});
        pages.push_back(p);
    };
    add_guide("start.html", "First steps", "Start here", lines_of(read_all("docs/start.md")));
    pages.push_back({"examples.html", "Examples", "Start here", "", {}});
    const size_t examples_at = pages.size() - 1;
    for (const char* title : {"Using the canvas", "Notebooks", "Keys for writing", "Writing a box in Scheme", "Sound", "Working with data",
                              "Inspecting a running patch", "The listener panel", "How documents behave", "If Glider stops suddenly"}) {
        if (!chapters.count(title)) {
            std::fprintf(stderr, "docs: README.md has no chapter called \"%s\" any more\n", title);
            return 1;
        }
        add_guide(slug(title) + ".html", title, "Guides", chapters[title]);
    }

    // 4. The examples. What each one shows is said beside its name in "Running it".
    string gallery = "<p>These come with Glider, and each is meant to be changed. Open one, press <strong>Run</strong>, and move something. "
                     "The pictures were taken while they ran.</p>\n<div class=gallery>\n";
    std::map<string, string> shows;
    for (const string& line : chapters["Running it"]) {
        const size_t from = line.find("examples/"), to = line.find(".glider ", from), words = line.find("# ");
        if (from != string::npos && to != string::npos && words != string::npos) shows[line.substr(from + 9, to - from - 9)] = line.substr(words + 2);
    }
    for (const string& name : examples) {
        const string picture = "pictures/" + name + ".png", file = "examples/" + name + ".glider";
        const bool has_picture = std::filesystem::exists("docs/" + picture);
        if (!has_picture) std::fprintf(stderr, "docs: no picture of %s. Press Picture while it runs, and put the file in docs/pictures\n", name.c_str());
        string words = shows[name];
        if (words.empty()) std::fprintf(stderr, "docs: README.md doesn't say what %s shows\n", file.c_str());
        else words[0] = (char)std::toupper((unsigned char)words[0]);
        gallery += "<section class=\"box shot\" id=\"" + name + "\"><div class=title>view <i>" + name + "</i></div>\n" +
                   (has_picture ? "<a class=pic href=\"" + picture + "\"><img src=\"" + picture + "\" alt=\"The " + name + " example\"></a>\n" : "") +
                   (words.empty() ? "" : "<p>" + inline_marks(words) + ".</p>\n") + "<code>./glider " + file + "</code></section>\n";
        found.push_back({name, "example", "examples.html#" + name, words});
    }
    pages[examples_at].body = gallery + "</div>\n";
    found.push_back({"Examples", "guide", "examples.html", ""});

    // 5. The two reference pages.
    Page boxes{"boxes.html", "Boxes", "Reference", "<p>Every kind of box, as it looks when you add it. Inputs are along the top and outputs along the bottom. "
               "A grey ring marks an input that is only stored: a value arriving there doesn't run the box.</p>\n", {}};
    for (auto& [shelf, names] : shelves) {
        boxes.headings.push_back({slug("shelf " + shelf), shelf});
        boxes.body += "<h2 id=\"" + boxes.headings.back().id + "\">" + safe(shelf) + "</h2>\n";
        for (const string& name : names) {
            auto box = document.make_box(name);
            if (!box) continue;
            boxes.body += draw_box(*box, name);
            found.push_back({name, "box", "boxes.html#" + in_address(name), box->about});
        }
    }
    pages.push_back(boxes);

    Page procedures{"scheme.html", "Scheme", "Reference", "<p>What Glider adds to Guile, for notebooks and boxes. Square brackets mark what you can leave out. "
                    "Everything in <a href=\"https://www.gnu.org/software/guile/manual/\">Guile itself</a> is there too.</p>\n", {}};
    for (auto& [subject, entries] : subjects) {
        procedures.headings.push_back({slug("about " + subject), subject});
        procedures.body += "<h2 id=\"" + procedures.headings.back().id + "\">" + safe(subject) + "</h2>\n";
        for (const Entry& e : entries) {
            const string at = "scheme.html#" + in_address(e.name);
            procedures.body += "<section class=entry id=\"" + safe(e.name) + "\"><h3><a href=\"" + at + "\">" + safe(e.example) + "</a></h3><p>" + inline_marks(e.words, true) + "</p></section>\n";
            found.push_back({e.name, "Scheme", at, e.words});
        }
    }
    pages.push_back(procedures);

    // 6. Write it all down. The search index is a script, because a page opened straight from a
    //    folder isn't allowed to read other files, but may always run a script.
    for (size_t n = 0; n < pages.size(); ++n) write_page(n);
    string index = "// Written by docs/make.cpp.\nconst INDEX = [\n";
    auto quoted = [](const string& s) {
        string out = "\"";
        for (char c : s) {
            if (c == '"' || c == '\\') out += '\\';
            if (c == '\n') out += ' ';
            else out += c;
        }
        return out + "\"";
    };
    for (auto& f : found) index += "[" + quoted(f[0]) + "," + quoted(f[1]) + "," + quoted(f[2]) + "," + quoted(f[3]) + "],\n";
    save_page("search.js", index + "];\n");

    // The front page is written by hand, in front.html. It only needs the bar along the top.
    save_page("index.html", head("Glider", "index.html") + read_all("docs/front.html") + "<script src=glider.js></script>\n</body>\n</html>\n");
    std::printf("docs: %zu pages, %zu things to search for. Open docs/index.html\n", pages.size() + 1, found.size());
}
