#include "group.hpp"

#include <algorithm>
#include <cctype>

#include "imgui.h"

Box* Group::find(int id) const {
    for (auto& b : boxes)
        if (b->id == id) return b.get();
    return nullptr;
}

Box* Group::find_named(const std::string& name) const {
    for (auto& b : boxes)
        if (b->name == name) return b.get();
    return nullptr;
}

bool valid_box_name(const std::string& name) {
    for (unsigned char c : name)
        if (!std::isalnum(c) && c != '-' && c != '_') return false;
    return !name.empty();
}

bool Group::rename(Box& box, const std::string& name) {
    if (box.name == name) return true;
    if (!valid_box_name(name) || find_named(name)) return false;
    box.name = name;
    return true;
}

// "life-1", "life-2" and so on: the first that's free. A copy of a library group is
// called after the library group, as a row of boxes called "group-7" helps nobody.
// (glider's add-box, in listener.scm, picks names in the same way.)
static std::string free_name(const Group& group, const Box& box) {
    auto* gb = dynamic_cast<const GroupBox*>(&box);
    std::string base = gb && !gb->library.empty() ? gb->library : box.type_name;
    for (char& c : base)
        if (!std::isalnum((unsigned char)c) && c != '-' && c != '_') c = '-';
    for (int n = 1;; ++n) {
        std::string name = base + "-" + std::to_string(n);
        if (!group.find_named(name)) return name;
    }
}

Box* Group::add(std::unique_ptr<Box> box) {
    if (box->id == 0) box->id = next_id;
    if (!valid_box_name(box->name) || find_named(box->name)) box->name = free_name(*this, *box);
    next_id = std::max(next_id, box->id + 1);
    if (auto* gb = dynamic_cast<GroupBox*>(box.get())) gb->parent = this;
    box->home = this;
    boxes.push_back(std::move(box));
    return boxes.back().get();
}

void Group::remove(int id) {
    // std::erase_if arrives in C++20; this is the C++17 spelling of the same
    // thing ("erase-remove idiom"): shuffle the keepers forward, chop the tail.
    wires.erase(std::remove_if(wires.begin(), wires.end(),
                               [id](const Wire& w) { return w.from_box == id || w.to_box == id; }),
                wires.end());
    boxes.erase(std::remove_if(boxes.begin(), boxes.end(),
                               [id](const std::unique_ptr<Box>& b) { return b->id == id; }),
                boxes.end());
    if (face_box == id) face_box = 0;
}

static const Port* find_port(const std::vector<Port>& ports, int key) {
    for (auto& p : ports)
        if (p.key == key) return &p;
    return nullptr;
}

// Sound may go in and out of groups, whose ports take anything as we can't tell what's on
// the other side. And boxes we know nothing about must keep whatever wires they had.
static bool passes_through(Box& box) {
    return box.inner() || box.type_name == "out" || dynamic_cast<MissingBox*>(&box);
}

bool Group::connect(const Wire& w) {
    Box* from = find(w.from_box);
    Box* to = find(w.to_box);
    if (!from || !to) return false;
    const Port* out = find_port(from->outputs, w.from_key);
    const Port* in = find_port(to->inputs, w.to_key);
    if (!out || !in) return false;
    if (!can_connect(out->type, in->type) && !(out->type == Type::Signal && passes_through(*to))) return false;
    if (std::find(wires.begin(), wires.end(), w) != wires.end()) return false;
    wires.push_back(w);
    return true;
}

void Group::disconnect(const Wire& w) {
    wires.erase(std::remove(wires.begin(), wires.end(), w), wires.end());
}

GroupBox::GroupBox() {
    type_name = "group";
    about = "A box made of boxes. Double-click its title to open it.";
    contents = std::make_unique<Group>();
    contents->owner = this;
}

bool GroupBox::draw_face(float zoom) {
    // "Graph on parent": borrow the face of one chosen inner box.
    if (!missing.empty()) {
        ImGui::TextDisabled("%s", missing.c_str());
        return false;
    }
    Box* face = contents->find(contents->face_box);
    if (!face || !face->draw_face(zoom)) return false;
    face->fire = true;  // let the inner box react to its new setting
    return true;
}

// Look back along a wire, through the edges of any groups, for an output that passes `test`.
template<class Test>
static bool comes_from(const Group& group, const Wire& wire, const Test& test, int depth) {
    if (depth > 64) return false;  // a loop made only of group ports
    Box* from = group.find(wire.from_box);
    if (!from) return false;

    // The source is a group: look at what feeds its "out" box inside.
    if (Group* inside = from->inner()) {
        for (const Wire& w : inside->wires)
            if (w.to_box == wire.from_key && comes_from(*inside, w, test, depth + 1)) return true;
        return false;
    }
    // The source is an "in" box: look at what feeds our group from outside.
    if (from->type_name == "in") {
        if (!group.owner || !group.owner->parent) return false;
        const Group& outside = *group.owner->parent;
        for (const Wire& w : outside.wires)
            if (w.to_box == group.owner->id && w.to_key == from->id && comes_from(outside, w, test, depth + 1))
                return true;
        return false;
    }
    const Port* port = find_port(from->outputs, wire.from_key);
    return port && test(*from, *port);
}
std::string output_path(const Box& box, int key) {
    std::string name = box.name;
    for (auto* g = box.home; g && g->owner; g = g->owner->parent)
        name = g->owner->name + "/" + name;
    if (const Port* port = find_port(box.outputs, key)) name += "." + port->name;
    return name;
}

std::vector<WireSource> wire_sources(const Group& group, const Wire& wire) {
    std::vector<WireSource> sources;
    comes_from(group, wire, [&](Box& box, const Port& port) {
        sources.push_back({&box, &port});
        return false;  // include every source feeding a shared boundary port
    }, 0);
    return sources;
}

bool carries_events(const Group& group, const Wire& wire) {
    return comes_from(group, wire, [](Box&, const Port& p) { return p.flow == Flow::Event; }, 0);
}
bool carries_signal(const Group& group, const Wire& wire) {
    return comes_from(group, wire, [](Box&, const Port& p) { return p.type == Type::Signal; }, 0);
}

bool same_setting(const Value& a, const Value& b) {
    if (a.number() && b.number()) return *a.number() == *b.number();
    if (a.text() && b.text()) return *a.text() == *b.text();
    return false;
}

void refresh_ports(Group& group) {
    for (auto& box : group.boxes) {
        auto* gb = dynamic_cast<GroupBox*>(box.get());
        // A group we couldn't load has only the ports its wires implied.
        if (!gb || !gb->missing.empty()) continue;

        // 1. Deepest groups first, so their ports are right before ours.
        refresh_ports(*gb->contents);

        // 2. Collect the in/out boxes, ordered left to right as they appear on
        //    screen (the same rule Pure Data uses).
        std::vector<Box*> inner;
        for (auto& b : gb->contents->boxes) inner.push_back(b.get());
        std::stable_sort(inner.begin(), inner.end(), [](Box* a, Box* b) { return a->x < b->x; });

        std::vector<Setting> old_settings = std::move(gb->settings);
        gb->inputs.clear();
        gb->outputs.clear();
        gb->settings.clear();

        // 3. Build the outer ports. The inner box's id is used as the port key,
        //    so dragging boxes around inside never rewires the outside.
        for (Box* b : inner) {
            if (b->type_name == "in") {
                gb->inputs.push_back({b->id, b->str("name", "in"), Type::Any, true, Flow::Auto, "an input of this group"});
            } else if (b->type_name == "out") {
                gb->outputs.push_back({b->id, b->str("name", "out"), Type::Any, true, Flow::Auto, "an output of this group"});
            } else if (b->type_name == "param") {
                // 4. Each "param" box becomes a setting on the outside. Keep any
                //    value this particular copy already had.
                std::string name = b->str("name", "param");
                Value value = b->setting("default") ? *b->setting("default") : Value(0.0);
                for (auto& s : old_settings)
                    if (s.name == name) value = s.value;
                gb->add_setting(name, value, "a setting of this group");

                // Pass the value down to the "param" box (under the key -1), and
                // ask it to announce it, but only if it has actually changed.
                const Value* had = b->input(-1);
                if (!had || !same_setting(*had, value)) {
                    b->held[-1] = value;
                    b->fire = true;
                }
            }
        }
    }

    // 5. Drop wires whose ports have disappeared.
    auto dead = [&group](const Wire& w) {
        Box* from = group.find(w.from_box);
        Box* to = group.find(w.to_box);
        return !from || !to || !find_port(from->outputs, w.from_key) || !find_port(to->inputs, w.to_key);
    };
    group.wires.erase(std::remove_if(group.wires.begin(), group.wires.end(), dead), group.wires.end());
}

bool Group::insert_on_wire(Wire wire, int id) {
    Box* box = find(id);
    if (!box || std::find(wires.begin(), wires.end(), wire) == wires.end()) return false;
    for (const Wire& w : wires)
        if (w.from_box == id || w.to_box == id) return false;
    for (const Port& input : box->inputs) {
        Wire first{wire.from_box, wire.from_key, id, input.key};
        if (!connect(first)) continue;
        for (const Port& output : box->outputs)
            if (connect({id, output.key, wire.to_box, wire.to_key})) {
                disconnect(wire);
                return true;
            }
        disconnect(first);
    }
    return false;
}
