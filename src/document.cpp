// document.cpp - documents are saved as s-expressions, like this:
//
//   (document
//     (box 1 "clock" (at 40 40) (name "clock-1") (set "seconds" 0.5))
//     (box 2 "view" (at 40 160) (name "view-1"))
//     (wire 1 0 2 0))
//
// Native ports are numbered; ports of Scheme boxes are written by name, as in
// (wire 1 0 2 "seed").
//
// We let Guile do the parsing, since reading nested brackets is what Scheme does
// best. The file itself is only READ, never run. (The Scheme boxes it
// mentions do run, but only ones already in your library folder.)
#include "document.hpp"

#include "audio.hpp"
#include "notebook.hpp"

#include <unistd.h>  // mkdtemp: on macOS it lives here

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

Document::Document(std::string dir) : library_dir(std::move(dir)), scripts(library_dir) {
    start_scheme();
    introduce_boxes();
    clear();
}

Document::~Document() {
    std::error_code ec;
    if (!drafts.empty()) fs::remove_all(drafts, ec);  // we made it, and only we put things in it
}

void Document::clear() {
    engine = Engine{};
    root = std::make_unique<Group>();
    path.clear();
    error.clear();
    library.clear();
    on_disk.clear();
    dirty = false;
    stale = true;
    code_allowed = true;  // there's nothing here but what the user is about to type
    start_history();
}

static bool notebooks_reshaped(Group& p);

void Document::step(double now) {
    if (scripts.refresh()) reload_scripts();
    if (stale) {
        engine.rebuild(*root);
        if (code_allowed) rouse_notebooks();  // any that are new
        stale = false;
    }
    engine.step(now);
    last_time = engine.now();
    // Has a notebook just become a box, or a different one? Then its ports are new.
    if (notebooks_reshaped(*root)) reload_scripts();
    audio().tidy();
}

// ----------------------------------------------------------------- writing ---

static std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') out += "\\n";
        else out += c;
    }
    return out + "\"";
}

static std::string number_text(double d) {
    if (!std::isfinite(d)) d = 0;
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%.17g", d);  // enough digits to be exact
    return buffer;
}

// A port is written by name if its key was made from its name, else as a number.
static std::string port_text(const std::vector<Port>* ports, int key) {
    if (ports)
        for (const Port& p : *ports)
            if (p.key == key && key == port_key(p.name)) return quote(p.name);
    return std::to_string(key);
}

// `heading` is "document" for the whole thing, and "group" for one inside it.
static void write_group(std::ostringstream& out, const Group& p, const std::string& indent, const char* heading, const std::set<int>* ids = nullptr) {
    out << "(" << heading;
    if (!ids && p.face_box) out << "\n" << indent << "  (face " << p.face_box << ")";
    for (auto& b : p.boxes) {
        if (ids && !ids->count(b->id)) continue;
        out << "\n" << indent << "  (box " << b->id << " " << quote(b->type_name) << " (at " << number_text(b->x)
            << " " << number_text(b->y) << ") (name " << quote(b->name) << ")";
        for (auto& s : b->settings) {
            out << " (set " << quote(s.name) << " ";
            if (auto* n = s.value.number()) out << number_text(*n);
            else out << quote(s.value.text() ? *s.value.text() : "");
            out << ")";
        }
        if (auto* gb = dynamic_cast<const GroupBox*>(b.get())) {
            // A library group is stored by name; a one-off is stored in full.
            if (!gb->library.empty()) out << " (library " << quote(gb->library) << ")";
            else {
                out << "\n" << indent << "    ";
                write_group(out, *gb->contents, indent + "    ", "group");
            }
        }
        if (auto* mystery = dynamic_cast<const MissingBox*>(b.get())) out << mystery->extras;
        out << ")";
    }
    for (const Wire& w : p.wires) {
        if (ids && (!ids->count(w.from_box) || !ids->count(w.to_box))) continue;
        Box *from = p.find(w.from_box), *to = p.find(w.to_box);
        out << "\n" << indent << "  (wire " << w.from_box << " " << port_text(from ? &from->outputs : nullptr, w.from_key)
            << " " << w.to_box << " " << port_text(to ? &to->inputs : nullptr, w.to_key) << ")";
    }
    out << ")";
}

std::string Document::to_text(const Group& p) const {
    std::ostringstream out;
    write_group(out, p, "", "document");
    out << "\n";
    return out.str();
}

// Write to a temporary file and then rename it over the old one, so a crash
// half-way through can't leave a half-written file.
bool write_file(const std::string& file, const std::string& text) {
    std::string temp = file + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary);
        out << text;
        out.flush();
        if (!out) return false;
    }  // the file closes here, at the end of the block
    std::error_code ec;
    fs::rename(temp, file, ec);
    return !ec;
}

bool read_file(const std::string& file, std::string& text) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream all;
    all << in.rdbuf();
    text = all.str();
    return true;
}

// ----------------------------------------------------------------- reading ---
// Guile gives us a linked list. scm_car is "the first item" and scm_cdr is "the
// rest of the list". Asking for the scm_car of something that isn't a list would
// raise a Scheme error, which must never happen here (see script.cpp), so
// everything goes through these careful helpers instead.

static SCM item(SCM list, int n) {
    for (; n > 0 && scm_is_pair(list); --n) list = scm_cdr(list);
    if (!scm_is_pair(list)) throw std::runtime_error("document: something is missing");
    return scm_car(list);
}

static std::string word(SCM list) {
    SCM head = item(list, 0);
    return scm_is_symbol(head) ? from_scheme_text(scm_symbol_to_string(head)) : "";
}

static double lerp(double a, double b, double t) { return a + (b - a) * t; }

static double as_number(SCM p) {
    if (!scm_is_real(p)) throw std::runtime_error("document: expected a number");
    return scm_to_double(p);
}

static std::string as_text(SCM p) {
    if (!scm_is_string(p)) throw std::runtime_error("document: expected some text");
    return from_scheme_text(p);
}

// Turn a piece of Scheme data back into text.
static std::string as_source(SCM p) {
    static SCM writer = scheme_procedure("glider-write");
    return from_scheme_text(scm_call_1(writer, p));
}

// Some boxes don't know their own ports: stand-ins, and Scheme boxes whose file
// has never worked. Invent the ones their wires need.
static bool ports_unknown(Box& box) {
    if (auto* gb = dynamic_cast<GroupBox*>(&box)) return !gb->missing.empty();
    if (auto* sb = dynamic_cast<ScriptBox*>(&box)) return sb->broken();
    return dynamic_cast<MissingBox*>(&box) != nullptr;
}
static void add_port_if_missing(Box& box, std::vector<Port>& ports, int key, const std::string& name) {
    if (!ports_unknown(box)) return;
    for (const Port& p : ports)
        if (p.key == key) return;
    ports.push_back({key, name, Type::Any, true, Flow::Auto, "unknown"});
}

// What a list of boxes and wires begins with. Both used to be called patches, and files from
// then still open.
static bool is_heading(const std::string& word) { return word == "document" || word == "group" || word == "patch"; }

// Two kinds of trouble are treated differently. Text that isn't a document at all
// throws an error, and nothing is loaded. A document that merely mentions something
// we don't have still loads, with a stand-in and a warning.
//
// `in_use` holds the library groups we are already inside.
std::unique_ptr<Group> Document::read_group(SCM form, const std::set<std::string>& in_use) {
    if (!scm_is_pair(form) || !is_heading(word(form))) throw std::runtime_error("not a Glider document");
    auto group = std::make_unique<Group>();
    struct NamedWire {
        Wire wire;
        std::string from_name, to_name;
    };
    std::vector<NamedWire> wires;

    // 1. Read every entry. Wires wait until all the ports exist.
    for (SCM rest = scm_cdr(form); scm_is_pair(rest); rest = scm_cdr(rest)) {
        SCM entry = scm_car(rest);
        std::string kind = word(entry);
        if (kind == "face") {
            group->face_box = (int)as_number(item(entry, 1));
        } else if (kind == "wire") {
            // A port is a number, or a name.
            auto port = [&](int n, std::string& name) {
                SCM p = item(entry, n);
                name = scm_is_string(p) ? as_text(p) : "?";
                return scm_is_string(p) ? port_key(name) : (int)as_number(p);
            };
            NamedWire w;
            w.wire.from_box = (int)as_number(item(entry, 1));
            w.wire.from_key = port(2, w.from_name);
            w.wire.to_box = (int)as_number(item(entry, 3));
            w.wire.to_key = port(4, w.to_name);
            wires.push_back(w);
        } else if (kind == "box") {
            int id = (int)as_number(item(entry, 1));
            std::string type = as_text(item(entry, 2));
            // Notebooks began as "listener" boxes, which called their setting "history".
            const bool old_listener = type == "listener";
            if (old_listener) type = "notebook";
            std::unique_ptr<Box> box = make_box(type);
            MissingBox* mystery = nullptr;
            if (!box) {
                box = std::make_unique<MissingBox>();
                box->type_name = type;
                mystery = static_cast<MissingBox*>(box.get());
                warnings.push_back("unknown box \"" + type + "\"");
            }
            if (id <= 0 || group->find(id)) throw std::runtime_error("document: bad box id");
            box->id = id;
            auto* gb = dynamic_cast<GroupBox*>(box.get());
            double old_slider = -1;  // sliders used to save how far along they were, 0 to 1

            // Skip "box", the id and the type; what's left are the details.
            for (SCM d = scm_cdr(scm_cdr(scm_cdr(entry))); scm_is_pair(d); d = scm_cdr(d)) {
                SCM detail = scm_car(d);
                std::string what = word(detail);
                if (what == "at") {
                    box->x = (float)as_number(item(detail, 1));
                    box->y = (float)as_number(item(detail, 2));
                } else if (what == "name") {
                    box->name = as_text(item(detail, 1));  // add() replaces it if unusable
                } else if (mystery) {
                    mystery->extras += " " + as_source(detail);  // keep it word for word
                } else if (what == "set") {
                    std::string name = as_text(item(detail, 1));
                    if (old_listener && name == "history") name = "cells";
                    SCM v = item(detail, 2);
                    Value value = scm_is_string(v) ? Value(as_text(v)) : Value(as_number(v));
                    if (Value* existing = box->setting(name)) *existing = value;
                    // Groups get their settings from inside, later on.
                    // So do notebooks, if the box written in them has any.
                    else if (gb || ports_unknown(*box) || dynamic_cast<NotebookBox*>(box.get())) box->add_setting(name, value);
                    else if (type == "slider" && name == "at" && value.number()) old_slider = *value.number();
                } else if (what == "library" && gb) {
                    gb->library = as_text(item(detail, 1));
                    auto contents = load_library_group(gb->library, in_use, gb->missing);
                    if (contents) {
                        gb->contents = std::move(contents);
                        gb->contents->owner = gb;
                    } else {
                        warnings.push_back("library group \"" + gb->library + "\": " + gb->missing);
                    }
                } else if (is_heading(what) && gb) {
                    gb->contents = read_group(detail, in_use);
                    gb->contents->owner = gb;
                }
            }
            if (old_slider >= 0) *box->setting("value") = lerp(box->num("low"), box->num("high"), old_slider);
            box->restored();
            group->add(std::move(box));
        }
    }

    // 2. Now that inner groups are loaded, work out the group boxes' ports.
    refresh_ports(*group);

    // 3. Connect, counting any wires that no longer make sense.
    int lost = 0;
    // A name usually leads straight to a port. But a box that has since moved from Scheme
    // to C++ numbers its ports instead, so then look for one called that.
    auto named = [](const std::vector<Port>& ports, int& key, const std::string& name) {
        for (const Port& p : ports)
            if (p.key == key) return;
        for (const Port& p : ports)
            if (p.name == name) key = p.key;
    };
    for (NamedWire& n : wires) {
        Wire& w = n.wire;
        if (Box* from = group->find(w.from_box)) named(from->outputs, w.from_key, n.from_name);
        if (Box* to = group->find(w.to_box)) named(to->inputs, w.to_key, n.to_name);
        if (Box* from = group->find(w.from_box)) add_port_if_missing(*from, from->outputs, w.from_key, n.from_name);
        if (Box* to = group->find(w.to_box)) add_port_if_missing(*to, to->inputs, w.to_key, n.to_name);
        bool duplicate = std::find(group->wires.begin(), group->wires.end(), w) != group->wires.end();
        if (!duplicate && !group->connect(w)) ++lost;
    }
    if (lost) warnings.push_back(std::to_string(lost) + (lost == 1 ? " wire" : " wires") + " could not be reconnected");
    return group;
}

// Load a library group by name, or return nullptr and say why.
std::unique_ptr<Group> Document::load_library_group(const std::string& name, const std::set<std::string>& in_use,
                                                    std::string& reason) {
    if (in_use.count(name)) {
        reason = "cannot contain itself";
        return nullptr;
    }
    std::set<std::string> deeper = in_use;
    deeper.insert(name);
    try {
        auto p = from_text(library_text(name), deeper);
        if (!p) reason = error;
        return p;
    } catch (const std::exception& e) {
        reason = e.what();
        return nullptr;
    }
}

std::unique_ptr<Group> Document::from_text(const std::string& text, std::set<std::string> in_use) {
    static SCM reader = scheme_procedure("glider-read");
    // `form` is a local variable, so the garbage collector can see we're using it.
    SCM form = scm_call_1(reader, to_scheme_text(text));
    try {
        return read_group(form, in_use);
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
}

// ----------------------------------------------------------- Scheme boxes ---

std::unique_ptr<Box> Document::make_box(const std::string& type_name) {
    if (auto native = ::make_box(type_name)) return native;
    return scripts.make(type_name);
}

std::vector<std::string> Document::script_names() const {
    std::vector<std::string> names = scripts.names();
    // A native box of the same name would win, so don't offer the script.
    auto& native = box_types();
    names.erase(std::remove_if(names.begin(), names.end(), [&](const std::string& n) {
        return std::find(native.begin(), native.end(), n) != native.end();
    }), names.end());
    return names;
}

static bool notebooks_reshaped(Group& p) {
    bool any = false;
    for (auto& b : p.boxes) {
        if (auto* n = dynamic_cast<NotebookBox*>(b.get())) {
            any = any || n->reshaped;
            n->reshaped = false;
        }
        if (Group* inside = b->inner()) any = notebooks_reshaped(*inside) || any;
    }
    return any;
}

// Bring every Scheme box in `p` up to date. Returns the groups that lost a wire,
// because its port was removed from the file or now carries something else.
static void update_scripts(Group& p, std::vector<Group*>& lost) {
    for (auto& b : p.boxes) {
        if (auto* s = dynamic_cast<ScriptBox*>(b.get())) s->update();
        if (Group* inside = b->inner()) update_scripts(*inside, lost);
    }
    std::vector<Wire> wires = std::move(p.wires);
    p.wires.clear();
    for (const Wire& w : wires) p.connect(w);  // refuses any that no longer fit
    if (p.wires.size() != wires.size()) lost.push_back(&p);
}

void Document::reload_scripts() {
    std::vector<Group*> lost;
    refresh_ports(*root);
    update_scripts(*root, lost);
    stale = true;
    if (lost.empty()) return;
    changed(*lost[0]);  // rewriting other copies of a library group may delete the rest
    error = "a Scheme box changed its ports, so some wires were removed";
}

// ---- reading and writing their code, without leaving Glider

static std::string script_file(const std::string& folder, const std::string& name) {
    if (!valid_library_name(name)) throw std::runtime_error("library names may use letters, numbers, space, - and _");
    return folder + "/" + name + ".scm";
}

bool Document::read_code(const std::string& name, std::string& text) const {
    return valid_library_name(name) && read_file(script_file(library_dir, name), text);
}

// Every box made from it changes at the next step(), as it would if the file had been
// written by any other editor.
std::string Document::write_code(const std::string& name, const std::string& text) {
    try {
        std::string file = script_file(library_dir, name);
        // If it's a link to somewhere else, write over what it leads to, not the link.
        std::error_code ec;
        const fs::path real = fs::canonical(file, ec);
        if (!ec) file = real.string();
        return write_file(file, text) ? "" : "cannot write " + file;
    } catch (const std::exception& e) {
        return e.what();
    }
}

bool Document::save_to_library(NotebookBox& page, const std::string& name) {
    std::error_code ec;
    try {
        const std::string file = script_file(library_dir, name);
        auto& native = box_types();
        if (fs::exists(file) || std::find(native.begin(), native.end(), name) != native.end())
            throw std::runtime_error("there is already a box called \"" + name + "\"");
        fs::create_directories(library_dir, ec);
        if (!write_file(file, page.library_text())) throw std::runtime_error("cannot write " + file);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    error.clear();
    note = "\"" + name + "\" is now in the add menu, under library";
    return true;
}

// The box is swapped for a notebook with the same code in it. Ports of both are identified
// by name, so the wires don't notice.
NotebookBox* Document::bring_code_in(Group& where, ScriptBox& box) {
    std::string text;
    if (box.broken() || !read_code(box.script->name, text)) {
        error = "cannot use " + box.script->file;
        return nullptr;
    }
    auto page = std::make_unique<NotebookBox>();
    page->type_name = "notebook";
    page->id = box.id;
    page->name = box.name;
    page->x = box.x;
    page->y = box.y;
    page->home = &where;
    page->hold(*box.script, text);
    for (const Setting& s : box.settings) page->add_setting(s.name, s.value, s.about);
    page->restored();
    NotebookBox* made = page.get();
    for (auto& slot : where.boxes)
        if (slot.get() == &box) {
            slot = std::move(page);
            break;
        }
    changed(where);
    return made;
}

// Show what went wrong while loading, if anything did.
void Document::report_warnings() {
    error.clear();
    for (size_t i = 0; i < warnings.size(); ++i) {
        if (i == 3) {
            error += "; and " + std::to_string(warnings.size() - 3) + " more";
            break;
        }
        error += (i ? "; " : "") + warnings[i];
    }
    warnings.clear();
}

bool Document::open(const std::string& file) {
    std::string text;
    if (!read_file(file, text)) {
        error = "cannot read " + file;
        return false;
    }
    // Read library groups afresh, but be ready to put things back.
    auto old_library = std::move(library), old_disk = std::move(on_disk);
    library.clear();
    on_disk.clear();
    warnings.clear();
    auto loaded = from_text(text, {});
    if (!loaded) {
        library = std::move(old_library);
        on_disk = std::move(old_disk);
        return false;  // the current document is untouched
    }
    engine = Engine{};
    root = std::move(loaded);
    path = file;
    report_warnings();
    dirty = false;
    stale = true;
    code_allowed = false;
    code_allowed = !code_waiting();  // nothing to ask about if there's no code in it
    start_history();
    return true;
}

// ---------------------------------------------------------------- recovery ---

void Document::rescue(Rescue& r) const {
    if (!dirty) return;
    std::error_code ec;
    // In full, as the next Glider may be started from a different folder.
    r.path = path.empty() ? "" : fs::absolute(path, ec).string();
    r.text = to_text(*root);
    for (auto& entry : library) {
        auto disk = on_disk.find(entry.first);
        if (disk == on_disk.end() || disk->second != entry.second) r.library.insert(entry);
    }
}

bool Document::recover(const Rescue& r, const std::string& folder) {
    // 1. Our library groups come from the copy, and the rest from the library as usual. We
    //    also need what's in the library now, so that saving knows there's a difference.
    auto old_library = std::move(library), old_disk = std::move(on_disk);
    library = r.library;
    on_disk.clear();
    for (auto& entry : library) read_file(library_file(entry.first), on_disk[entry.first]);
    warnings.clear();
    auto loaded = from_text(r.text, {});
    if (!loaded) {
        library = std::move(old_library);
        on_disk = std::move(old_disk);
        return false;  // the current document is untouched
    }

    // 2. Any images that weren't kept beside a document go back to a temporary folder.
    std::error_code ec;
    bool images = true;
    if (fs::is_directory(folder + "/images", ec)) {
        images = make_drafts();
        if (images) fs::copy(folder + "/images", drafts + "/images", fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        images = images && !ec;
    }

    // 3. From here on it's like open(), except that it still needs saving. Its code waits for
    //    Run as well, which matters more than ever: it may be what caused the crash.
    engine = Engine{};
    root = std::move(loaded);
    path = r.path;
    report_warnings();
    if (!images) error = "recovered, but not all of its images could be copied";
    stale = true;
    code_allowed = false;
    code_allowed = !code_waiting();
    start_history();
    // start_history() believes that what we have now is what's saved. It isn't, and undoing back
    // to here must still count as unsaved. What's saved is whatever is in the real file.
    saved = Snapshot{};
    if (!path.empty()) read_file(path, saved.text);
    dirty = true;
    return true;
}

// ------------------------------------------------------------------ images ---

// The temporary folder. mkdtemp makes a new one that only we can open, replacing the Xs with
// something unique.
bool Document::make_drafts() {
    if (!drafts.empty()) return true;
    std::error_code ec;
    std::string pattern = (fs::temp_directory_path(ec) / "glider-XXXXXX").string();
    if (!mkdtemp(pattern.data())) return false;
    drafts = pattern;
    return true;
}

std::string Document::keep_image(const std::string& png) {
    // 1. Beside the document, or somewhere temporary if it isn't anywhere yet.
    fs::path folder = fs::path(path).parent_path();
    std::error_code ec;
    if (path.empty()) {
        if (!make_drafts()) {
            error = "cannot make a temporary folder for the image";
            return "";
        }
        folder = drafts;
    }
    // 2. Name it after the time. There may have been another this second.
    fs::create_directories(folder / "images", ec);
    const std::string start = "images/" + time_stamp();
    std::string name = start + ".png";
    for (int n = 2; !find_file(name).empty(); ++n) name = start + "-" + std::to_string(n) + ".png";
    if (!write_file((folder / name).string(), png)) {
        error = "cannot write " + (folder / name).string();
        return "";
    }
    return name;
}

std::string Document::find_file(const std::string& name) const {
    std::error_code ec;
    if (name.empty()) return "";
    // The library is last, for images inside a group that came from there. (If `name` begins
    // with a /, then `folder / name` is just `name`.)
    std::vector<fs::path> folders{fs::path(path).parent_path()};
    if (!drafts.empty()) folders.push_back(drafts);
    folders.push_back(library_dir);
    for (const fs::path& folder : folders)
        if (fs::is_regular_file(folder / name, ec)) return (folder / name).string();
    return "";
}

// Copy the images used in a group to where they'll be looked for once it's saved in `folder`.
// Usually they're all there already. False if one couldn't be copied.
bool Document::carry_images(const Group& from, const std::string& folder) const {
    bool fine = true;
    for (auto& box : from.boxes) {
        if (auto* group = dynamic_cast<const GroupBox*>(box.get())) {
            // A group from the library is saved there, so that's where its images go.
            if (group->contents) fine &= carry_images(*group->contents, group->library.empty() ? folder : library_dir);
        } else if (auto* page = dynamic_cast<NotebookBox*>(box.get())) {
            for (const std::string& name : page->images()) {
                // Only what's in or below the folder is ours to copy about.
                const fs::path given(name), to = fs::path(folder) / given;
                if (given.is_absolute() || std::find(given.begin(), given.end(), "..") != given.end()) continue;
                std::error_code ec;
                const std::string now = find_file(name);
                if (now.empty() || fs::exists(to, ec)) continue;
                fs::create_directories(to.parent_path(), ec);
                if (!fs::copy_file(now, to, ec)) fine = false;
            }
        }
    }
    return fine;
}

bool Document::save(const std::string& file) {
    checkpoint();
    // 1. Any library groups we have edited.
    for (auto& entry : library) {
        if (on_disk[entry.first] == entry.second) continue;
        if (!write_file(library_file(entry.first), entry.second)) {
            error = "cannot write library group " + entry.first;
            return false;
        }
        on_disk[entry.first] = entry.second;
    }
    // 2. The document itself.
    if (!write_file(file, to_text(*root))) {
        error = "cannot write " + file;
        return false;
    }
    const bool carried = carry_images(*root, fs::path(file).parent_path().string());
    path = file;
    error = carried ? "" : "saved, but not all of its images could be copied";
    dirty = false;
    saved = snapshot();
    return true;
}

// ----------------------------------------------------------------- library ---

std::string Document::library_file(const std::string& name) const {
    if (!valid_library_name(name)) throw std::runtime_error("library names may use letters, numbers, space, - and _");
    return library_dir + "/" + name + ".glider";
}

// Our current version of a library group, reading it from disk the first time.
const std::string& Document::library_text(const std::string& name) {
    auto it = library.find(name);
    if (it != library.end()) return it->second;
    std::string body;
    if (!read_file(library_file(name), body)) throw std::runtime_error("not in the library");
    on_disk[name] = body;
    return library[name] = body;
}

std::vector<std::string> Document::library_names() const {
    std::vector<std::string> names;
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(library_dir, ec))
        if (entry.path().extension() == ".glider") names.push_back(entry.path().stem().string());
    std::sort(names.begin(), names.end());
    return names;
}

// The names of the library groups that `p` sits inside.
static std::set<std::string> enclosing_libraries(const Group& p) {
    std::set<std::string> names;
    for (GroupBox* o = p.owner; o; o = o->parent ? o->parent->owner : nullptr)
        if (!o->library.empty()) names.insert(o->library);
    return names;
}

// A selection travels as a small document. A saved group remains a reference
// to the library and a local group includes its whole contents.
std::string Document::copy_boxes(const Group& from, const std::set<int>& ids) const {
    std::ostringstream out;
    write_group(out, from, "", "document", &ids);
    return out.str();
}

std::set<int> Document::paste_boxes(Group& into, const std::string& text, float x, float y, bool pending) {
    if (text.empty()) return {};
    const auto enclosing = enclosing_libraries(into);
    auto copy = from_text(text, enclosing);
    if (!copy || copy->boxes.empty()) return {};
    if (!warnings.empty()) {
        report_warnings();
        return {};
    }
    float left = copy->boxes[0]->x, top = copy->boxes[0]->y;
    for (auto& b : copy->boxes) {
        left = std::min(left, b->x);
        top = std::min(top, b->y);
    }
    std::map<int, int> ids;
    std::set<int> added;
    for (auto& b : copy->boxes) {
        int old = b->id;
        b->id = 0;
        b->x += x - left;
        b->y += y - top;
        int id = into.add(std::move(b))->id;
        ids[old] = id;
        added.insert(id);
    }
    for (Wire w : copy->wires) {
        w.from_box = ids.at(w.from_box);
        w.to_box = ids.at(w.to_box);
        into.connect(w);
    }
    changed(into);
    if (pending) {
        code_allowed = false;
        code_allowed = !code_waiting();
    }
    return added;
}

// Move the actual boxes, so counters, notes and sounding voices carry on.
// Every inner port used from outside gets one boundary box, even with fan-out.
GroupBox* Document::group_boxes(Group& where, const std::set<int>& ids, float bottom) {
    if (ids.empty()) return nullptr;
    float left = INFINITY, top = INFINITY;
    for (int id : ids) {
        Box* b = where.find(id);
        if (!b) return nullptr;
        if (b->type_name == "in" || b->type_name == "out" || b->type_name == "param" || where.face_box == id) {
            error = "Leave the parent group's ports, parameters and displayed face outside the selection.";
            return nullptr;
        }
        left = std::min(left, b->x);
        top = std::min(top, b->y);
        bottom = std::max(bottom, b->y + 80);
    }
    auto* group = static_cast<GroupBox*>(where.add(std::make_unique<GroupBox>()));
    group->x = left;
    group->y = top;
    Group& inner = *group->contents;
    for (auto& slot : where.boxes)
        if (ids.count(slot->id)) {
            slot->x -= left;
            slot->y += 120 - top;
            inner.add(std::move(slot));
        }
    where.boxes.erase(std::remove(where.boxes.begin(), where.boxes.end(), nullptr), where.boxes.end());

    using Endpoint = std::pair<int, int>;
    std::map<Endpoint, int> ins, outs;
    std::set<std::string> names;
    auto boundary = [&](bool input, int id, int key) {
        auto& ports = input ? ins : outs;
        int& edge = ports[{id, key}];
        if (!edge) {
            Box* b = inner.find(id);
            auto& list = input ? b->inputs : b->outputs;
            std::string base = input ? "in" : "out";
            for (auto& p : list) if (p.key == key) base = p.name;
            std::string name = base;
            for (int n = 2; !names.insert(name).second; ++n) name = base + "-" + std::to_string(n);
            Box* port = inner.add(make_box(input ? "in" : "out"));
            *port->setting("name") = name;
            port->x = 180 * (ports.size() - 1);
            port->y = input ? 0 : bottom - top + 180;
            edge = port->id;
            if (input) inner.connect({edge, 0, id, key});
            else inner.connect({id, key, edge, 0});
        }
        return edge;
    };
    auto before = std::move(where.wires);
    where.wires.clear();
    for (Wire w : before) {
        bool from = ids.count(w.from_box), to = ids.count(w.to_box);
        if (from && to) {
            inner.wires.push_back(w);
            continue;
        }
        if (from) {
            w.from_key = boundary(false, w.from_box, w.from_key);
            w.from_box = group->id;
        }
        if (to) {
            w.to_key = boundary(true, w.to_box, w.to_key);
            w.to_box = group->id;
        }
        where.wires.push_back(w);
    }
    changed(where);
    return group;
}

void Document::changed(Group& where) {
    dirty = true;
    stale = true;
    unrecorded = true;
    refresh_ports(*root);
    // Is this edit inside a library group? Find the nearest one.
    for (GroupBox* o = where.owner; o; o = o->parent ? o->parent->owner : nullptr) {
        if (o->library.empty()) continue;
        // Never replace a library group with the empty stand-in for it.
        if (o->missing.empty()) sync_library(*o);
        break;
    }
    refresh_ports(*root);
}

// Make `fresh` take over the running state of `old`, so that editing one copy of
// a library group (or pressing undo) doesn't reset counters and pictures.
static void keep_state(Group& old, Group& fresh) {
    for (auto& slot : fresh.boxes) {
        if (ports_unknown(*slot) && !slot->inner()) continue;  // no state, and its ports may differ
        for (auto& previous : old.boxes) {
            if (!previous || previous->id != slot->id || previous->type_name != slot->type_name) continue;
            if (slot->inner()) {
                keep_state(*previous->inner(), *slot->inner());
            } else {
                // Keep the old object (it has the state) with the new layout.
                previous->x = slot->x;
                previous->y = slot->y;
                previous->name = slot->name;
                previous->home = slot->home;
                // If a setting is now different, the box must act on it, just as
                // if the user had typed it here. Otherwise it would SHOW the new
                // value while still sending the old one.
                bool same = previous->settings.size() == slot->settings.size();
                for (size_t i = 0; same && i < slot->settings.size(); ++i)
                    same = same_setting(previous->settings[i].value, slot->settings[i].value);
                if (!same) previous->fire = true;
                previous->settings = slot->settings;
                previous->restored();
                slot = std::move(previous);
            }
            break;
        }
    }
}

// Every group box anywhere under `p` that uses the library group `name`.
static void find_copies(Group& p, const std::string& name, std::vector<GroupBox*>& out) {
    for (auto& b : p.boxes)
        if (auto* gb = dynamic_cast<GroupBox*>(b.get())) {
            if (gb->library == name) out.push_back(gb);
            else find_copies(*gb->contents, name, out);
        }
}

// One copy of a library group was edited: refresh all the others.
void Document::sync_library(GroupBox& edited) {
    std::string body = to_text(*edited.contents);
    if (library[edited.library] == body) return;
    library[edited.library] = body;

    std::vector<GroupBox*> copies;
    find_copies(*root, edited.library, copies);
    for (GroupBox* copy : copies) {
        if (copy == &edited || !copy->missing.empty()) continue;
        std::set<std::string> in_use = enclosing_libraries(*copy->parent);
        in_use.insert(copy->library);
        auto fresh = from_text(body, in_use);
        if (!fresh) continue;
        keep_state(*copy->contents, *fresh);
        fresh->owner = copy;
        copy->contents = std::move(fresh);
    }
    warnings.clear();  // already reported when the document was opened
}

bool Document::save_to_library(Group& parent, GroupBox& box, const std::string& name) {
    std::string body = to_text(*box.contents);
    try {
        std::string file = library_file(name);
        std::error_code ec;
        fs::create_directories(library_dir, ec);
        if (fs::exists(file)) throw std::runtime_error("the library already has \"" + name + "\"");
        if (!write_file(file, body)) throw std::runtime_error("cannot write " + file);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    library[name] = on_disk[name] = body;
    box.library = name;
    error = carry_images(*box.contents, library_dir) ? "" : "saved, but not all of its images could be copied";
    changed(parent);
    return true;
}

GroupBox* Document::add_from_library(Group& into, const std::string& name) {
    auto box = make_box("group");
    auto* gb = static_cast<GroupBox*>(box.get());
    warnings.clear();
    try {
        std::set<std::string> in_use = enclosing_libraries(into);
        if (in_use.count(name)) throw std::runtime_error("\"" + name + "\" cannot contain itself");
        in_use.insert(name);
        auto contents = from_text(library_text(name), in_use);
        if (!contents) return nullptr;
        // The same trap one level down: a group that contains a group we're in.
        for (const std::string& w : warnings)
            if (w.find("cannot contain itself") != std::string::npos) throw std::runtime_error(w);
        contents->owner = gb;
        gb->contents = std::move(contents);
        gb->library = name;
    } catch (const std::exception& e) {
        error = e.what();
        warnings.clear();
        return nullptr;
    }
    report_warnings();
    into.add(std::move(box));
    return gb;
}

void Document::detach_from_library(Group& parent, GroupBox& box) {
    if (!box.missing.empty()) return;  // there is nothing to detach
    box.library.clear();
    changed(parent);
}

// -------------------------------------------------------------------- undo ---
// Documents are small, so the simplest scheme works well: remember the whole thing
// as text after every action. Undo loads the previous text, then keep_state()
// hands over the running boxes so nothing visibly restarts.

Document::Snapshot Document::snapshot() const { return {to_text(*root), library}; }

void Document::start_history() {
    history = {snapshot()};
    at = 0;
    saved = history[0];
    unrecorded = false;
}

void Document::checkpoint() {
    if (!unrecorded) return;
    unrecorded = false;
    Snapshot now = snapshot();
    if (now.text == history[at].text && now.library == history[at].library) return;
    history.resize(at + 1);  // a new action forgets anything we could have redone
    history.push_back(std::move(now));
    if (history.size() > 200) history.erase(history.begin());
    at = history.size() - 1;
}

bool Document::restore(const Snapshot& s) {
    auto newer = library;
    library = s.library;
    warnings.clear();
    auto fresh = from_text(s.text, {});
    if (!fresh) {
        library = std::move(newer);
        return false;
    }
    warnings.clear();
    keep_state(*root, *fresh);
    root = std::move(fresh);
    refresh_ports(*root);
    stale = true;
    error.clear();

    // Have we arrived back at what is saved on disk?
    dirty = s.text != saved.text;
    for (auto& entry : library) {
        auto disk = on_disk.find(entry.first);
        if (disk != on_disk.end() && disk->second != entry.second) dirty = true;
    }
    return true;
}

bool Document::undo() {
    checkpoint();
    if (!can_undo() || !restore(history[at - 1])) return false;
    --at;
    return true;
}

bool Document::redo() {
    checkpoint();  // if something new was done, this correctly empties "redo"
    if (!can_redo() || !restore(history[at + 1])) return false;
    ++at;
    return true;
}
