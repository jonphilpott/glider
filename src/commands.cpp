// commands.cpp - how the listener panel sees and changes the canvas.
//
// Scheme never calls C++ while it is running (see script.cpp). So each line goes:
//   1. describe the canvas, as plain Scheme data
//   2. run the line, which may ask for changes
//   3. make the changes, in order
// If any change can't be made, all of them are undone. A line works completely or
// not at all.
#include <map>
#include <algorithm>
#include <stdexcept>

#include "document.hpp"
#include "notebook.hpp"

// ------------------------------------------------- 1. describing the canvas --
// The shapes are explained in listener.scm, under "the canvas, as we see it".

static SCM text(const std::string& s) { return to_scheme_text(s); }

static SCM describe_ports(const std::vector<Port>& ports, const std::map<int, Value>& values) {
    SCM list = SCM_EOL;
    for (size_t i = ports.size(); i-- > 0;) {
        auto v = values.find(ports[i].key);
        SCM value = v == values.end() ? SCM_EOL : scm_list_1(to_scheme(v->second));
        list = scm_cons(scm_cons(text(ports[i].name),
                                 scm_cons(text(type_name_of(ports[i].type)), scm_cons(text(ports[i].about), value))),
                        list);
    }
    return list;
}

static SCM describe_group(const Group& p) {
    SCM boxes = SCM_EOL, wires = SCM_EOL;
    for (size_t i = p.boxes.size(); i-- > 0;) {
        Box& b = *p.boxes[i];
        SCM settings = SCM_EOL;
        for (size_t s = b.settings.size(); s-- > 0;)
            settings = scm_cons(scm_list_3(text(b.settings[s].name), to_scheme(b.settings[s].value), text(b.settings[s].about)),
                                settings);
        SCM inside = b.inner() ? describe_group(*b.inner()) : SCM_BOOL_F;
        boxes = scm_cons(scm_vector(scm_list_n(text(b.name), text(b.type_name), text(b.about),
                                               describe_ports(b.inputs, b.held), describe_ports(b.outputs, b.last_out),
                                               settings, inside, SCM_UNDEFINED)),
                         boxes);
    }
    auto port_name = [](const std::vector<Port>& ports, int key) {
        for (const Port& port : ports)
            if (port.key == key) return port.name;
        return std::string("?");
    };
    for (size_t i = p.wires.size(); i-- > 0;) {
        const Wire& w = p.wires[i];
        Box *from = p.find(w.from_box), *to = p.find(w.to_box);
        if (!from || !to) continue;
        wires = scm_cons(scm_list_4(text(from->name), text(port_name(from->outputs, w.from_key)), text(to->name),
                                    text(port_name(to->inputs, w.to_key))),
                         wires);
    }
    return scm_list_2(boxes, wires);
}

// ----------------------------------------------------- 3. making the changes ---

using Trouble = std::runtime_error;

// "group-1/life-2" is the box life-2 inside group-1. `home` becomes the group it's in.
static Box& locate(Group& start, const std::string& path, Group*& home) {
    home = &start;
    size_t from = 0;
    while (true) {
        size_t slash = path.find('/', from);
        Box* b = home->find_named(path.substr(from, slash - from));
        if (!b) throw Trouble("there is no box called " + path);
        if (slash == std::string::npos) return *b;
        if (!b->inner()) throw Trouble(b->name + " isn't a group, so there is nothing inside it");
        home = b->inner();
        from = slash + 1;
    }
}

static Port port_called(const Box& b, const std::vector<Port>& ports, const std::string& name, const char* kind) {
    for (const Port& p : ports)
        if (name.empty() || p.name == name) return p;
    std::string message = b.name + " has no " + kind;
    if (!name.empty()) message += " called " + name;
    for (size_t i = 0; i < ports.size(); ++i) message += (i ? ", " : "; it has ") + ports[i].name;
    throw Trouble(message);
}

void Document::apply(Group& where, SCM change, std::vector<Sending>& sendings) {
    SCM items[6];
    int count = 0;
    for (SCM l = change; scm_is_pair(l) && count < 6; l = scm_cdr(l)) items[count++] = scm_car(l);
    auto word = [&](int n) { return n < count ? from_scheme_text(items[n]) : std::string(); };
    const std::string what = word(0);
    Group* home = &where;

    if (what == "add") {
        // Beside whatever is furthest right, unless we were told where.
        float x = 40, y = 40;
        for (auto& b : where.boxes)
            if (b->x + 220 > x) {
                x = b->x + 220;
                y = b->y;
            }
        const std::string type = word(1);
        Box* added = nullptr;
        auto library = library_names();
        if (auto made = make_box(type)) added = where.add(std::move(made));
        else if (std::find(library.begin(), library.end(), type) != library.end()) added = add_from_library(where, type);
        else throw Trouble("there is no kind of box called " + type);
        if (!added) throw Trouble(error);
        if (!where.rename(*added, word(2))) throw Trouble("the name " + word(2) + " is taken");
        added->x = scm_is_real(items[3]) ? (float)scm_to_double(items[3]) : x;
        added->y = scm_is_real(items[4]) ? (float)scm_to_double(items[4]) : y;
    } else if (what == "connect" || what == "disconnect") {
        Group* other;
        Box& from = locate(where, word(1), home);
        Box& to = locate(where, word(3), other);
        if (home != other) throw Trouble(from.name + " and " + to.name + " are in different groups");
        const Port out = port_called(from, from.outputs, word(2), "output");
        const Port in = port_called(to, to.inputs, word(4), "input");
        Wire w{from.id, out.key, to.id, in.key};
        bool there = std::find(home->wires.begin(), home->wires.end(), w) != home->wires.end();
        if (what == "connect") {
            if (!there && !home->connect(w))
                throw Trouble("can't connect " + from.name + " to " + to.name + ": " + out.name + " sends a " +
                              type_name_of(out.type) + " but " + in.name + " wants a " + type_name_of(in.type));
        } else {
            if (!there) throw Trouble("there is no such wire");
            home->disconnect(w);
        }
    } else {
        Box& b = locate(where, word(1), home);
        if (what == "set") {
            Value* old = b.setting(word(2));
            if (!old) throw Trouble(b.name + " has no setting called " + word(2));
            Value value = from_scheme(items[3]);
            // Changing the kind would confuse the box, which expects one or the other.
            // Settings of group boxes can hold either.
            if (value.data.index() != old->data.index() && !b.inner())
                throw Trouble(word(2) + " must be " + (old->text() ? "text" : "a number"));
            *old = value;
            b.fire = true;
        } else if (what == "send") {
            const Port in = port_called(b, b.inputs, word(2), "input");
            sendings.push_back({home, b.id, in.key, from_scheme(items[3])});
            return;  // nothing about the canvas itself has changed
        } else if (what == "remove") {
            home->remove(b.id);
        } else if (what == "rename") {
            if (!valid_box_name(word(2))) throw Trouble("a box's name can use only letters, numbers, - and _");
            if (!home->rename(b, word(2))) throw Trouble("the name " + word(2) + " is taken");
        } else if (what == "move") {
            b.x = (float)scm_to_double(items[2]);
            b.y = (float)scm_to_double(items[3]);
        }
    }
    changed(*home);
}

Entry Document::evaluate(Group& where, const std::string& source) {
    Entry entry;
    entry.source = source;
    checkpoint();  // whatever came before is its own undo step
    if (!panel_session) panel_session = Kept(scm_call_0(listener_procedure("glider-session")));

    const int limit = 5000;  // more patient than with boxes, as this happens only once
    Outcome out = run_scheme(panel_session, to_scheme_text(source), nullptr, last_time, describe_group(where), SCM_BOOL_F, limit,
                             entry);
    if (!entry.error.empty() || !scm_is_pair(out.changes)) return entry;

    Snapshot before = snapshot();
    std::vector<Sending> sendings;
    try {
        for (SCM l = out.changes; scm_is_pair(l); l = scm_cdr(l)) apply(where, scm_car(l), sendings);
    } catch (const std::exception& e) {
        entry.error = std::string(e.what()) + ". Nothing was changed.";
        entry.value.reset();
        // Careful: this replaces the whole document, so `where` no longer exists.
        restore(before);
        unrecorded = false;
        return entry;
    }
    for (const Sending& s : sendings)
        if (s.group->find(s.box)) engine.send(*s.group, s.box, s.key, s.value);
    checkpoint();
    return entry;
}

// ----------------------------------------------- permission to run notebooks ---

static void find_notebooks(Group& p, std::vector<NotebookBox*>& out) {
    for (auto& b : p.boxes) {
        if (auto* l = dynamic_cast<NotebookBox*>(b.get())) out.push_back(l);
        if (Group* inside = b->inner()) find_notebooks(*inside, out);
    }
}

bool Document::code_waiting() {
    if (code_allowed) return false;
    std::vector<NotebookBox*> all;
    find_notebooks(*root, all);
    return std::any_of(all.begin(), all.end(), [](NotebookBox* l) { return l->asleep(); });
}

void Document::allow_code() {
    code_allowed = true;
    rouse_notebooks();
}

void Document::rouse_notebooks() {
    std::vector<NotebookBox*> all;
    find_notebooks(*root, all);
    for (NotebookBox* l : all) l->rouse();
}

// ----------------------------------------------------- what boxes are there? ---

std::string Document::about_type(const std::string& type) {
    // The menu asks at every frame, and making a delay or a reverb isn't cheap.
    static std::map<std::string, std::string> native;
    auto known = native.find(type);
    if (known != native.end()) return known->second;
    if (auto box = ::make_box(type)) return native[type] = box->about;
    return scripts.about(type);
}

// Tell listener.scm about our native boxes, which it can't read for itself.
void Document::introduce_boxes() {
    SCM cards = SCM_EOL;
    for (const std::string& type : box_types()) {
        auto b = ::make_box(type);
        auto ports = [](const std::vector<Port>& from) {
            SCM list = SCM_EOL;
            for (size_t i = from.size(); i-- > 0;)
                list = scm_cons(scm_list_3(text(from[i].name), text(type_name_of(from[i].type)), text(from[i].about)), list);
            return list;
        };
        SCM settings = SCM_EOL;
        for (size_t i = b->settings.size(); i-- > 0;)
            settings = scm_cons(scm_list_3(text(b->settings[i].name), to_scheme(b->settings[i].value), text(b->settings[i].about)),
                                settings);
        cards = scm_cons(scm_list_5(text(type), text(b->about), ports(b->inputs), ports(b->outputs), settings), cards);
    }
    scm_call_2(listener_procedure("glider-setup"), text(library_dir), cards);
}
