// patch.hpp - a patch is boxes plus wires. A patch can also BE a box.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "box.hpp"

struct Wire {
    int from_box, from_key;  // an output port
    int to_box, to_key;      // an input port
    bool operator==(const Wire& o) const {
        return from_box == o.from_box && from_key == o.from_key && to_box == o.to_box && to_key == o.to_key;
    }
};

class PatchBox;

struct Patch {
    std::vector<std::unique_ptr<Box>> boxes;
    std::vector<Wire> wires;
    int next_id = 1;
    int face_box = 0;            // which inner box is "shown on parent" (0 = none)
    PatchBox* owner = nullptr;   // the box that contains us; nullptr for the top patch

    Box* find(int id) const;
    Box* find_named(const std::string& name) const;
    Box* add(std::unique_ptr<Box> box);  // gives it an id and a name if it has none
    // Change a box's name. False if it isn't usable, or is already taken.
    bool rename(Box& box, const std::string& name);
    void remove(int id);                 // also removes its wires
    bool connect(const Wire& w);         // false if the ports don't exist or types clash
    void disconnect(const Wire& w);
};

// A box that contains a patch. Its ports mirror the "in", "out" and "param"
// boxes placed inside it.
class PatchBox : public Box {
public:
    std::unique_ptr<Patch> contents;
    std::string library;        // library name, or "" for a one-off patch
    std::string missing;        // why the library patch couldn't be loaded, or ""
    Patch* parent = nullptr;    // the patch this box sits in

    PatchBox();
    Patch* inner() override { return contents.get(); }
    bool draw_face(float zoom) override;
};

// Box names are typed in Scheme, as in (set 'life-1 'size 64), so they can use only
// letters, numbers, - and _.
bool valid_box_name(const std::string& name);

// Stands in for a box whose type we don't know. It does nothing, but it keeps its
// wires and details, so saving the patch again loses nothing.
class MissingBox : public Box {
public:
    std::string extras;  // the parts of the file we didn't understand, as text
    bool draw_face(float zoom) override;
};

// Does this wire carry events? Looks through patch boundaries to find out.
// (Only used for drawing: event cables are dotted.)
bool carries_events(const Patch& patch, const Wire& wire);

// Does this wire carry sound? (Drawn as a thicker cable.)
bool carries_signal(const Patch& patch, const Wire& wire);

// Settings only ever hold numbers or text; are these two the same?
bool same_setting(const Value& a, const Value& b);

// Rebuild a patch box's ports and settings from what is inside it, then remove
// any wires that now point at a port which no longer exists. Works recursively.
void refresh_ports(Patch& patch);
