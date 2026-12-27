// document.cpp - patch files are s-expressions, like this:
//
//   (patch
//     (box 1 "clock" (at 40 40) (set "seconds" 0.5))
//     (box 2 "view" (at 40 160))
//     (wire 1 0 2 0))
//
// We let s7 do the parsing, since reading nested brackets is what Scheme does
// best. The file is only READ, never run.
#include "document.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "s7.h"

namespace fs = std::filesystem;

Document::Document(std::string dir) : library_dir(std::move(dir)), scheme(s7_init()) {
    // A tiny Scheme function that reads one expression from a string and returns
    // #f instead of failing if the brackets are wrong.
    s7_eval_c_string(scheme,
                     "(define (glider-read text)"
                     "  (catch #t (lambda () (with-input-from-string text read))"
                     "            (lambda args #f)))");
    clear();
}

Document::~Document() { s7_free(scheme); }

void Document::clear() {
    root = std::make_unique<Patch>();
    path.clear();
    error.clear();
    library.clear();
    on_disk.clear();
    dirty = false;
    stale = true;
    start_history();
}

void Document::step(double now) {
    if (stale) {
        engine.rebuild(*root);
        stale = false;
    }
    engine.step(now);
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

static void write_patch(std::ostringstream& out, const Patch& p, const std::string& indent) {
    out << "(patch";
    if (p.face_box) out << "\n" << indent << "  (face " << p.face_box << ")";
    for (auto& b : p.boxes) {
        out << "\n" << indent << "  (box " << b->id << " " << quote(b->type_name) << " (at " << number_text(b->x)
            << " " << number_text(b->y) << ")";
        for (auto& s : b->settings) {
            out << " (set " << quote(s.name) << " ";
            if (auto* n = s.value.number()) out << number_text(*n);
            else out << quote(s.value.text() ? *s.value.text() : "");
            out << ")";
        }
        if (auto* pb = dynamic_cast<const PatchBox*>(b.get())) {
            // A library patch is stored by name; a one-off is stored in full.
            if (!pb->library.empty()) out << " (library " << quote(pb->library) << ")";
            else {
                out << "\n" << indent << "    ";
                write_patch(out, *pb->contents, indent + "    ");
            }
        }
        if (auto* mystery = dynamic_cast<const MissingBox*>(b.get())) out << mystery->extras;
        out << ")";
    }
    for (const Wire& w : p.wires)
        out << "\n" << indent << "  (wire " << w.from_box << " " << w.from_key << " " << w.to_box << " " << w.to_key << ")";
    out << ")";
}

std::string Document::to_text(const Patch& p) const {
    std::ostringstream out;
    write_patch(out, p, "");
    out << "\n";
    return out.str();
}

// Write to a temporary file and then rename it over the old one, so a crash
// half-way through can't leave a half-written patch.
static bool write_file(const std::string& file, const std::string& text) {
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

static bool read_file(const std::string& file, std::string& text) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream all;
    all << in.rdbuf();
    text = all.str();
    return true;
}

// ----------------------------------------------------------------- reading ---
// s7 gives us a linked list. s7_car is "the first item" and s7_cdr is "the
// rest of the list".

static s7_pointer item(s7_pointer list, int n) {
    for (; n > 0 && s7_is_pair(list); --n) list = s7_cdr(list);
    if (!s7_is_pair(list)) throw std::runtime_error("patch file: something is missing");
    return s7_car(list);
}

static std::string word(s7_pointer list) {
    s7_pointer head = item(list, 0);
    return s7_is_symbol(head) ? s7_symbol_name(head) : "";
}

static double as_number(s7_scheme* sc, s7_pointer p) {
    if (!s7_is_real(p)) throw std::runtime_error("patch file: expected a number");
    return s7_number_to_real(sc, p);
}

static std::string as_text(s7_pointer p) {
    if (!s7_is_string(p)) throw std::runtime_error("patch file: expected some text");
    return s7_string(p);
}

// Turn a piece of Scheme data back into text.
static std::string as_source(s7_scheme* sc, s7_pointer p) {
    char* c = s7_object_to_c_string(sc, p);  // s7 hands us memory we must free
    std::string s = c ? c : "";
    std::free(c);
    return s;
}

// A stand-in box has no ports of its own, so invent the ones its wires need.
static void add_port_if_missing(Box& box, std::vector<Port>& ports, int key) {
    auto* pb = dynamic_cast<PatchBox*>(&box);
    if (!dynamic_cast<MissingBox*>(&box) && !(pb && !pb->missing.empty())) return;
    for (const Port& p : ports)
        if (p.key == key) return;
    ports.push_back({key, "?", Type::Any});
}

// `load_library` turns a library name into its contents, or returns nullptr and
// fills in the reason.
//
// Two kinds of trouble are treated differently. Text that isn't a patch at all
// throws an error, and nothing is loaded. A patch that merely mentions something
// we don't have still loads, with a stand-in and a warning.
template <class Loader>
static std::unique_ptr<Patch> read_patch(s7_scheme* sc, s7_pointer form, Loader& load_library,
                                         std::vector<std::string>& warnings) {
    if (!s7_is_pair(form) || word(form) != "patch") throw std::runtime_error("not a Glider patch");
    auto patch = std::make_unique<Patch>();
    std::vector<Wire> wires;

    // 1. Read every entry. Wires wait until all the ports exist.
    for (s7_pointer rest = s7_cdr(form); s7_is_pair(rest); rest = s7_cdr(rest)) {
        s7_pointer entry = s7_car(rest);
        std::string kind = word(entry);
        if (kind == "face") {
            patch->face_box = (int)as_number(sc, item(entry, 1));
        } else if (kind == "wire") {
            int n[4];
            for (int i = 0; i < 4; ++i) n[i] = (int)as_number(sc, item(entry, i + 1));
            wires.push_back({n[0], n[1], n[2], n[3]});
        } else if (kind == "box") {
            int id = (int)as_number(sc, item(entry, 1));
            std::string type = as_text(item(entry, 2));
            std::unique_ptr<Box> box = make_box(type);
            MissingBox* mystery = nullptr;
            if (!box) {
                box = std::make_unique<MissingBox>();
                box->type_name = type;
                mystery = static_cast<MissingBox*>(box.get());
                warnings.push_back("unknown box \"" + type + "\"");
            }
            if (id <= 0 || patch->find(id)) throw std::runtime_error("patch file: bad box id");
            box->id = id;
            auto* pb = dynamic_cast<PatchBox*>(box.get());

            // Skip "box", the id and the type; what's left are the details.
            for (s7_pointer d = s7_cdr(s7_cdr(s7_cdr(entry))); s7_is_pair(d); d = s7_cdr(d)) {
                s7_pointer detail = s7_car(d);
                std::string what = word(detail);
                if (what == "at") {
                    box->x = (float)as_number(sc, item(detail, 1));
                    box->y = (float)as_number(sc, item(detail, 2));
                } else if (mystery) {
                    mystery->extras += " " + as_source(sc, detail);  // keep it word for word
                } else if (what == "set") {
                    std::string name = as_text(item(detail, 1));
                    s7_pointer v = item(detail, 2);
                    Value value = s7_is_string(v) ? Value(as_text(v)) : Value(as_number(sc, v));
                    if (Value* existing = box->setting(name)) *existing = value;
                    else if (pb) box->add_setting(name, value);
                } else if (what == "library" && pb) {
                    pb->library = as_text(item(detail, 1));
                    auto contents = load_library(pb->library, pb->missing);
                    if (contents) {
                        pb->contents = std::move(contents);
                        pb->contents->owner = pb;
                    } else {
                        warnings.push_back("library patch \"" + pb->library + "\": " + pb->missing);
                    }
                } else if (what == "patch" && pb) {
                    pb->contents = read_patch(sc, detail, load_library, warnings);
                    pb->contents->owner = pb;
                }
            }
            patch->add(std::move(box));
        }
    }

    // 2. Now that inner patches are loaded, work out the patch boxes' ports.
    refresh_ports(*patch);

    // 3. Connect, counting any wires that no longer make sense.
    int lost = 0;
    for (const Wire& w : wires) {
        if (Box* from = patch->find(w.from_box)) add_port_if_missing(*from, from->outputs, w.from_key);
        if (Box* to = patch->find(w.to_box)) add_port_if_missing(*to, to->inputs, w.to_key);
        bool duplicate = std::find(patch->wires.begin(), patch->wires.end(), w) != patch->wires.end();
        if (!duplicate && !patch->connect(w)) ++lost;
    }
    if (lost) warnings.push_back(std::to_string(lost) + (lost == 1 ? " wire" : " wires") + " could not be reconnected");
    return patch;
}

std::unique_ptr<Patch> Document::from_text(const std::string& text, std::set<std::string> in_use) {
    s7_pointer reader = s7_name_to_value(scheme, "glider-read");
    s7_pointer form = s7_call(scheme, reader, s7_list(scheme, 1, s7_make_string(scheme, text.c_str())));
    // s7 has a garbage collector: tell it we are still using this data.
    s7_int guard = s7_gc_protect(scheme, form);

    // A "lambda" (unnamed function) that loads a library patch by name. It calls
    // from_text again, remembering that we are now inside that library patch.
    auto load = [this, &in_use](const std::string& name, std::string& reason) -> std::unique_ptr<Patch> {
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
    };

    std::unique_ptr<Patch> result;
    try {
        result = read_patch(scheme, form, load, warnings);
    } catch (const std::exception& e) {
        error = e.what();
    }
    s7_gc_unprotect_at(scheme, guard);
    return result;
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
    // Read library patches afresh, but be ready to put things back.
    auto old_library = std::move(library), old_disk = std::move(on_disk);
    library.clear();
    on_disk.clear();
    warnings.clear();
    auto loaded = from_text(text, {});
    if (!loaded) {
        library = std::move(old_library);
        on_disk = std::move(old_disk);
        return false;  // the current patch is untouched
    }
    root = std::move(loaded);
    path = file;
    report_warnings();
    dirty = false;
    stale = true;
    start_history();
    return true;
}

bool Document::save(const std::string& file) {
    checkpoint();
    // 1. Any library patches we have edited.
    for (auto& entry : library) {
        if (on_disk[entry.first] == entry.second) continue;
        if (!write_file(library_file(entry.first), entry.second)) {
            error = "cannot write library patch " + entry.first;
            return false;
        }
        on_disk[entry.first] = entry.second;
    }
    // 2. The patch itself.
    if (!write_file(file, to_text(*root))) {
        error = "cannot write " + file;
        return false;
    }
    path = file;
    error.clear();
    dirty = false;
    saved = snapshot();
    return true;
}

// ----------------------------------------------------------------- library ---

std::string Document::library_file(const std::string& name) const {
    // Names are restricted so they can't point outside the library folder.
    bool ok = !name.empty();
    for (unsigned char c : name) ok = ok && (std::isalnum(c) || c == '-' || c == '_' || c == ' ');
    if (!ok) throw std::runtime_error("library names may use letters, numbers, space, - and _");
    return library_dir + "/" + name + ".glider";
}

// Our current version of a library patch, reading it from disk the first time.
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

// The names of the library patches that `p` sits inside.
static std::set<std::string> enclosing_libraries(const Patch& p) {
    std::set<std::string> names;
    for (PatchBox* o = p.owner; o; o = o->parent ? o->parent->owner : nullptr)
        if (!o->library.empty()) names.insert(o->library);
    return names;
}

void Document::changed(Patch& where) {
    dirty = true;
    stale = true;
    unrecorded = true;
    refresh_ports(*root);
    // Is this edit inside a library patch? Find the nearest one.
    for (PatchBox* o = where.owner; o; o = o->parent ? o->parent->owner : nullptr) {
        if (o->library.empty()) continue;
        // Never replace a library patch with the empty stand-in for it.
        if (o->missing.empty()) sync_library(*o);
        break;
    }
    refresh_ports(*root);
}

// Make `fresh` take over the running state of `old`, so that editing one copy of
// a library patch (or pressing undo) doesn't reset counters and pictures.
static void keep_state(Patch& old, Patch& fresh) {
    for (auto& slot : fresh.boxes) {
        if (dynamic_cast<MissingBox*>(slot.get())) continue;  // no state, and its ports may differ
        for (auto& previous : old.boxes) {
            if (!previous || previous->id != slot->id || previous->type_name != slot->type_name) continue;
            if (slot->inner()) {
                keep_state(*previous->inner(), *slot->inner());
            } else {
                // Keep the old object (it has the state) with the new layout.
                previous->x = slot->x;
                previous->y = slot->y;
                // If a setting is now different, the box must act on it, just as
                // if the user had typed it here. Otherwise it would SHOW the new
                // value while still sending the old one.
                bool same = previous->settings.size() == slot->settings.size();
                for (size_t i = 0; same && i < slot->settings.size(); ++i)
                    same = same_setting(previous->settings[i].value, slot->settings[i].value);
                if (!same) previous->fire = true;
                previous->settings = slot->settings;
                slot = std::move(previous);
            }
            break;
        }
    }
}

// Every patch box anywhere under `p` that uses the library patch `name`.
static void find_copies(Patch& p, const std::string& name, std::vector<PatchBox*>& out) {
    for (auto& b : p.boxes)
        if (auto* pb = dynamic_cast<PatchBox*>(b.get())) {
            if (pb->library == name) out.push_back(pb);
            else find_copies(*pb->contents, name, out);
        }
}

// One copy of a library patch was edited: refresh all the others.
void Document::sync_library(PatchBox& edited) {
    std::string body = to_text(*edited.contents);
    if (library[edited.library] == body) return;
    library[edited.library] = body;

    std::vector<PatchBox*> copies;
    find_copies(*root, edited.library, copies);
    for (PatchBox* copy : copies) {
        if (copy == &edited || !copy->missing.empty()) continue;
        std::set<std::string> in_use = enclosing_libraries(*copy->parent);
        in_use.insert(copy->library);
        auto fresh = from_text(body, in_use);
        if (!fresh) continue;
        keep_state(*copy->contents, *fresh);
        fresh->owner = copy;
        copy->contents = std::move(fresh);
    }
    warnings.clear();  // already reported when the patch was opened
}

bool Document::save_to_library(Patch& parent, PatchBox& box, const std::string& name) {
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
    error.clear();
    changed(parent);
    return true;
}

PatchBox* Document::add_from_library(Patch& into, const std::string& name) {
    auto box = make_box("patch");
    auto* pb = static_cast<PatchBox*>(box.get());
    warnings.clear();
    try {
        std::set<std::string> in_use = enclosing_libraries(into);
        if (in_use.count(name)) throw std::runtime_error("\"" + name + "\" cannot contain itself");
        in_use.insert(name);
        auto contents = from_text(library_text(name), in_use);
        if (!contents) return nullptr;
        // The same trap one level down: a patch that contains a patch we're in.
        for (const std::string& w : warnings)
            if (w.find("cannot contain itself") != std::string::npos) throw std::runtime_error(w);
        contents->owner = pb;
        pb->contents = std::move(contents);
        pb->library = name;
    } catch (const std::exception& e) {
        error = e.what();
        warnings.clear();
        return nullptr;
    }
    report_warnings();
    into.add(std::move(box));
    return pb;
}

void Document::detach_from_library(Patch& parent, PatchBox& box) {
    if (!box.missing.empty()) return;  // there is nothing to detach
    box.library.clear();
    changed(parent);
}

// -------------------------------------------------------------------- undo ---
// Patches are small, so the simplest scheme works well: remember the whole thing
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
