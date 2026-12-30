// Tests run without a window:  make test
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <sstream>

#include "app.hpp"
#include "audio.hpp"
#include "inspector.hpp"
#include "drawing.hpp"
#include "emacs.hpp"
#include "help.hpp"
#include "images.hpp"
#include "markdown.hpp"
#include "notebook.hpp"
#include "png.hpp"
#include "recovery.hpp"
#include "syntax.hpp"
#include "synth.hpp"
#include "theme.hpp"
#include "imgui_internal.h"  // lets the test ask what the mouse is over

// The pretend keyboard presses Ctrl, so have ImGui treat it as Ctrl on a Mac too, rather than
// swapping it with Cmd.
static void new_context() {
    ImGui::CreateContext();
    ImGui::GetIO().ConfigMacOSXBehaviors = false;
}

static int failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static Box* put(Group& p, const char* type, float x = 0, float y = 0) {
    Box* b = p.add(make_box(type));
    b->x = x;
    b->y = y;
    return b;
}
static double held(Box* b, int key = 0) {
    const Value* v = b->input(key);
    return v && v->number() ? *v->number() : -999;
}

// Counts how often it runs.
struct Probe : Box {
    int runs = 0;
    Probe() {
        type_name = "view";
        add_input("a", Type::Any, "");
        add_input("b", Type::Any, "");
        add_input("quiet", Type::Any, "", false);
    }
    void process(Context&) override { ++runs; }
};

static void test_selection_edits() {
    Document d("build/test-lib");
    Group& g = *d.root;
    Box* source = put(g, "number");
    *source->setting("value") = 69.0;
    Box* a = put(g, "add", 40, 50);
    Box* b = put(g, "mtof", 40, 200);
    Box* sink = put(g, "view");
    Box* other = put(g, "view");
    CHECK(g.connect({source->id, 0, a->id, 0}));
    CHECK(g.connect({a->id, 0, sink->id, 0}));
    CHECK(!g.insert_on_wire(g.wires.back(), other->id));
    CHECK(g.wires.size() == 2);
    CHECK(g.insert_on_wire(g.wires.back(), b->id));
    CHECK(g.connect({b->id, 0, other->id, 0}));
    std::set<int> pair{a->id, b->id};
    auto copies = d.paste_boxes(g, d.copy_boxes(g, pair), 300, 100);
    CHECK(copies.size() == 2 && g.wires.size() == 5);
    CHECK(copies.count(g.wires.back().from_box) && copies.count(g.wires.back().to_box));
    GroupBox* wrapped = d.group_boxes(g, pair, 280);
    CHECK(wrapped && wrapped->inputs.size() == 1 && wrapped->outputs.size() == 1);
    CHECK(g.wires.size() == 4 && wrapped->inner()->wires.size() == 3);
    d.step(0);
    CHECK(held(sink, 0) == 440 && held(other, 0) == 440);
    auto text = d.copy_boxes(g, {wrapped->id});
    d.clear();
    auto pasted = d.paste_boxes(*d.root, text, 20, 30);
    CHECK(pasted.size() == 1 && d.root->boxes.front()->inner()->wires.size() == 3);
}

static void test_run_once() {
    Document d("build/test-lib");
    Group& p = *d.root;
    Box* n = put(p, "number");
    Box* add = put(p, "add");
    Probe* probe = static_cast<Probe*>(p.add(std::make_unique<Probe>()));
    // The same number reaches the probe directly AND through "add".
    CHECK(p.connect({n->id, 0, add->id, 0}));
    CHECK(p.connect({n->id, 0, add->id, 1}));
    CHECK(p.connect({n->id, 0, probe->id, 0}));
    CHECK(p.connect({add->id, 0, probe->id, 1}));
    *n->setting("value") = 21.0;
    d.changed(p);
    d.step(0);
    CHECK(probe->runs == 1);
    CHECK(held(probe, 0) == 21 && held(probe, 1) == 42);

    // A store-only input must not run the box.
    Box* other = put(p, "number");
    CHECK(p.connect({other->id, 0, probe->id, 2}));
    d.changed(p);
    d.step(1);
    d.step(2);
    CHECK(probe->runs == 1);
}

static void test_types_and_loops() {
    Document d("build/test-lib");
    Group& p = *d.root;
    Box* noise = put(p, "noise");
    Box* add = put(p, "add");
    CHECK(!p.connect({noise->id, 0, add->id, 0}));  // grid into number

    // counter -> add -> counter is a loop. It must not hang.
    Box* clock = put(p, "clock");
    Box* counter = put(p, "counter");
    p.connect({clock->id, 0, counter->id, 0});
    p.connect({counter->id, 0, add->id, 0});
    p.connect({add->id, 0, counter->id, 1});
    d.changed(p);
    for (int i = 0; i < 20; ++i) d.step(i * 0.1);
    CHECK(true);
}

static GroupBox* make_doubler(Group& p) {
    auto* gb = static_cast<GroupBox*>(put(p, "group"));
    Group& in = *gb->contents;
    Box* i = put(in, "in", 0);
    Box* k = put(in, "param", 100);
    Box* add = put(in, "add", 0, 100);
    Box* o = put(in, "out", 0, 200);
    in.connect({i->id, 0, add->id, 0});
    in.connect({k->id, 0, add->id, 1});
    in.connect({add->id, 0, o->id, 0});
    refresh_ports(p);
    return gb;
}

static void test_groups_library_and_files() {
    std::filesystem::remove_all("build/test-lib");
    Document d("build/test-lib");
    Group& p = *d.root;
    Box* n = put(p, "number");
    GroupBox* a = make_doubler(p);
    Box* view = put(p, "view");
    CHECK(a->inputs.size() == 1 && a->outputs.size() == 1 && a->settings.size() == 1);
    CHECK(p.connect({n->id, 0, a->id, a->inputs[0].key}));
    CHECK(p.connect({a->id, a->outputs[0].key, view->id, 0}));
    *n->setting("value") = 5.0;
    a->settings[0].value = 100.0;
    d.changed(p);
    d.step(0);
    d.step(1);
    CHECK(held(view) == 105);
    auto sources = wire_sources(p, p.wires.back());
    CHECK(sources.size() == 1 && sources.front().box->type_name == "add");

    // Save and load again.
    CHECK(d.save("build/test.glider"));
    Document e("build/test-lib");
    CHECK(e.open("build/test.glider"));
    CHECK(e.to_text(*e.root) == d.to_text(*d.root));
    e.step(0);
    e.step(1);
    CHECK(held(e.root->find(view->id)) == 105);

    // A bad file must be refused and must not destroy what is open.
    std::string before = e.to_text(*e.root);
    CHECK(!e.from_text("(group (box", {}));
    // Files from when documents and groups were both called patches. Saving brings them up to date.
    auto old = e.from_text("(patch (box 1 \"patch\" (at 0 0) (name \"p\") (patch (box 1 \"number\" (at 0 0)))))", {});
    CHECK(old && old->find(1)->inner() && old->find(1)->inner()->boxes.size() == 1);
    const std::string brought_up = e.to_text(*old);
    CHECK(brought_up.find("(document") == 0 && brought_up.find("(group") != std::string::npos && brought_up.find("patch") == std::string::npos);
    CHECK(e.from_text(brought_up, {})->find(1)->inner()->boxes.size() == 1);
    CHECK(!e.from_text("hello", {}));
    CHECK(e.to_text(*e.root) == before);

    // Library: two copies, edit one, the other follows but keeps its state.
    CHECK(d.save_to_library(p, *a, "doubler"));
    CHECK(!d.save_to_library(p, *a, "doubler"));      // never overwrite
    CHECK(!d.save_to_library(p, *a, "../escape"));
    GroupBox* b = d.add_from_library(p, "doubler");
    CHECK(b != nullptr);
    d.changed(p);
    d.step(1.5);  // let the new copy run, so it has some state to lose
    Box* counter = put(*b->contents, "counter");
    d.changed(*b->contents);
    CHECK(a->contents->find(counter->id) != nullptr);
    Box* add_in_a = a->contents->find(3);
    add_in_a->x = 77;
    d.changed(*a->contents);
    CHECK(b->contents->find(3)->x == 77);
    CHECK(held(b->contents->find(3), 1) != -999);      // state survived
    d.step(2);
    d.step(3);
    CHECK(held(view) == 105);
    CHECK(!d.add_from_library(*a->contents, "doubler"));  // no self-containment

    // Deleting an inner "in" box removes the outside port and its wire.
    size_t wires = p.wires.size();
    a->contents->remove(1);
    d.changed(*a->contents);
    CHECK(a->inputs.empty() && p.wires.size() == wires - 1);
    d.step(4);
}

// Remembers every value it is given, and when.
struct Recorder : Box {
    std::vector<double> got, when;
    std::vector<double> second;  // what input 1 held at the time
    Recorder() {
        type_name = "recorder";
        add_input("in", Type::Any, "");
        add_input("with", Type::Any, "", false);  // store only
    }
    void process(Context& ctx) override {
        const Value* v = input(0);
        got.push_back(v && v->number() ? *v->number() : -1);
        when.push_back(ctx.now());
        second.push_back(::held(this, 1));
    }
};
// Sends a three-note chord, all at once.
struct Chord : Box {
    Chord(Flow flow) {
        type_name = "chord";
        add_input("go", Type::Bang, "");
        add_output("note", Type::Number, "", flow);
    }
    void process(Context& ctx) override {
        for (double n : {60.0, 64.0, 67.0}) ctx.emit(0, n);
    }
};
using Numbers = std::vector<double>;

static void test_stepping() {
    Document d("build/test-lib");
    Engine& runtime = d.runtime();
    Group& g = *d.root;
    Box* clock = put(g, "clock");
    Box* second = put(g, "clock");
    Box* counter = put(g, "counter");
    Box* sink = put(g, "view");
    CHECK(g.connect({clock->id, 0, counter->id, 0}));
    CHECK(g.connect({counter->id, 0, sink->id, 0}));
    d.changed(g);
    d.step(0);
    runtime.paused = true;
    d.step(50);
    CHECK(runtime.now() == 0 && !sink->input(0));
    auto before = runtime.waves();
    runtime.request(Engine::Advance::Event);
    d.step(51);
    CHECK(runtime.waves() == before + 1 && held(sink) == 1);
    CHECK(runtime.now() == 0.0005 && second->last_out.count(0));
    CHECK(counter->traces[0].inputs.count(0) && counter->traces[0].recent.back().event);
    CHECK(counter->traces[0].inputs.at(0) == "clock-1.bang  (bang)");
    runtime.request(Engine::Advance::Time, 1);
    d.step(52);
    CHECK(held(sink) == 3 && runtime.waves() == before + 3);
    d.step(100);
    CHECK(held(sink) == 3);
    runtime.paused = false;
    d.step(100.01);
    CHECK(std::abs(runtime.now() - 1.0105) < 1e-8);
    d.clear();
    CHECK(!runtime.paused && !runtime.waves());
    Box* button = put(*d.root, "button");
    Box* loop = put(*d.root, "counter");
    CHECK(d.root->connect({button->id, 0, loop->id, 0}));
    CHECK(d.root->connect({loop->id, 0, loop->id, 0}));
    runtime.paused = true;
    button->fire = true;
    d.step(0);
    CHECK(loop->last_out.empty());
    for (int i = 1; i <= 80; ++i) {
        runtime.request(Engine::Advance::Wave);
        d.step(i);
        CHECK(runtime.now() == 0 && runtime.waves() == (unsigned)i);
        CHECK(loop->last_out[0].number() && *loop->last_out[0].number() == i);
        d.step(i + 0.5);
    }
    const auto& recent = loop->traces[0].recent;
    CHECK(recent.size() == 64 && recent.front().number == 17 && recent.back().wave == 80);
}

static void test_events() {
    Document d("build/test-lib");
    Group& p = *d.root;
    Box* button = put(p, "button");
    Box* chord = p.add(std::make_unique<Chord>(Flow::Event));
    Box* slider = p.add(std::make_unique<Chord>(Flow::Value));
    Box* add = put(p, "add");
    Box* twelve = put(p, "number");
    *twelve->setting("value") = 12.0;
    auto* direct = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    auto* up = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    auto* latest = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({button->id, 0, chord->id, 0});
    p.connect({button->id, 0, slider->id, 0});
    p.connect({chord->id, 0, direct->id, 0});
    p.connect({chord->id, 0, add->id, 0});
    p.connect({twelve->id, 0, add->id, 1});
    p.connect({add->id, 0, up->id, 0});
    p.connect({chord->id, 0, up->id, 1});  // the original note, by another route
    p.connect({slider->id, 0, latest->id, 0});
    d.changed(p);
    d.step(0);
    direct->got.clear();
    up->got.clear();
    up->second.clear();
    button->fire = true;
    d.step(0.1);
    CHECK(chord->traces[0].recent.size() == 3 && chord->traces[0].recent.back().time == 0.1);
    CHECK((direct->got == Numbers{60, 64, 67}));  // every note, in order
    CHECK((up->got == Numbers{72, 76, 79}));      // and through an ordinary box
    CHECK((up->second == Numbers{60, 64, 67}));   // paired up with the originals
    CHECK((latest->got == Numbers{67}));          // a Value output: latest only

    CHECK(carries_events(p, {chord->id, 0, direct->id, 0}));
    CHECK(!carries_events(p, {twelve->id, 0, add->id, 1}));
}

static void test_time() {
    Document d("build/test-lib");
    Group& p = *d.root;
    Box* clock = put(p, "clock");
    auto* r = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({clock->id, 0, r->id, 0});
    *clock->setting("seconds") = 0.01;  // faster than the screen refreshes
    d.changed(p);
    for (int i = 0; i <= 60; ++i) d.step(i / 60.0);
    CHECK(r->when.size() == 100 || r->when.size() == 101);  // the last is on the boundary
    for (size_t i = 1; i < r->when.size(); ++i) CHECK(std::fabs(r->when[i] - r->when[i - 1] - 0.01) < 1e-9);

    // A long sleep is a pause, not thousands of ticks to catch up on.
    r->when.clear();
    d.step(3600);
    CHECK(r->when.size() < 30);

    // Stopping and restarting from the settings.
    *clock->setting("running") = 0.0;
    clock->fire = true;
    d.step(3600.1);
    r->when.clear();
    d.step(3600.2);
    CHECK(r->when.empty());
    *clock->setting("running") = 1.0;
    clock->fire = true;
    d.step(3600.3);
    d.step(3600.305);  // the first tick is a timed one like the rest, so it's in the next step
    CHECK(r->when.size() == 1);
}

static std::string slurp(const std::string& file) {
    std::ifstream in(file);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

static void test_library_edits() {
    std::filesystem::remove_all("build/test-lib");
    Document d("build/test-lib");
    Group& p = *d.root;
    auto* a = static_cast<GroupBox*>(put(p, "group"));
    Box* n = put(*a->contents, "number");
    Box* o = put(*a->contents, "out");
    a->contents->connect({n->id, 0, o->id, 0});
    d.changed(*a->contents);
    CHECK(d.save_to_library(p, *a, "seven"));
    GroupBox* b = d.add_from_library(p, "seven");
    Box* view = put(p, "view");
    d.changed(p);
    CHECK(p.connect({b->id, b->outputs[0].key, view->id, 0}));
    d.changed(p);
    d.step(0);
    CHECK(d.save("build/lib-test.glider"));
    std::string before = slurp("build/test-lib/seven.glider");

    // Edit copy a. Copy b must SEND the new value, not just show it.
    *n->setting("value") = 7.0;
    n->fire = true;
    d.changed(*a->contents);
    d.step(0.1);
    CHECK(held(view) == 7);

    // The disk is untouched until we save.
    CHECK(slurp("build/test-lib/seven.glider") == before);
    Document other("build/test-lib");
    CHECK(d.save("build/lib-test.glider"));
    CHECK(slurp("build/test-lib/seven.glider") != before);

    // Undo reaches back past the save, in every copy.
    CHECK(d.undo());
    d.step(0.2);
    CHECK(d.dirty);
    CHECK(held(d.root->find(view->id)) == 0);
    CHECK(d.redo());
    CHECK(!d.dirty);
}

static void test_forgiving_loading() {
    std::filesystem::remove_all("build/test-lib");
    {
        std::ofstream f("build/odd.glider");
        f << "(group (box 1 \"number\" (set \"value\" 5))"
             " (box 2 \"theremin\" (at 10 20) (set \"wobble\" 3) (tuning (1 2) \"odd\"))"
             " (box 3 \"view\") (box 4 \"group\" (library \"gone\") (set \"amount\" 9))"
             " (wire 1 0 2 4) (wire 2 7 3 0) (wire 1 0 4 12) (wire 4 13 3 0) (wire 1 9 3 0))";
    }
    Document d("build/test-lib");
    CHECK(d.open("build/odd.glider"));
    CHECK(d.error.find("theremin") != std::string::npos);
    CHECK(d.error.find("gone") != std::string::npos);
    CHECK(d.error.find("1 wire ") != std::string::npos);
    CHECK(d.root->boxes.size() == 4 && d.root->wires.size() == 4);
    d.step(0);

    // Work on it, save it, and nothing we didn't understand has been lost.
    d.root->find(1)->x = 50;
    d.changed(*d.root);
    CHECK(d.save("build/odd2.glider"));
    std::string text = slurp("build/odd2.glider");
    for (const char* part : {"(set \"wobble\" 3)", "(tuning (1 2) \"odd\")", "(library \"gone\")", "(set \"amount\" 9)",
                             "(wire 1 0 2 4)", "(wire 2 7 3 0)", "(wire 4 13 3 0)"})
        CHECK(text.find(part) != std::string::npos);
    CHECK(!std::filesystem::exists("build/test-lib/gone.glider"));

    // Undo works with stand-ins about.
    CHECK(d.undo());
    CHECK(d.root->wires.size() == 4);
    d.step(0.1);
}

static void test_undo() {
    std::filesystem::remove_all("build/test-lib");
    Document d("build/test-lib");
    CHECK(!d.undo());
    Box* clock = put(*d.root, "clock");
    Box* counter = put(*d.root, "counter");
    d.root->connect({clock->id, 0, counter->id, 0});
    int counter_id = counter->id;
    d.changed(*d.root);
    d.checkpoint();
    for (int i = 0; i < 130; ++i) d.step(i / 60.0);
    double n = *counter->last_out[0].number();
    CHECK(n >= 4);

    // Delete a box, then bring it back WITH its wire.
    d.root->remove(clock->id);
    d.changed(*d.root);
    d.checkpoint();
    d.step(2.2);
    CHECK(d.undo());
    CHECK(d.root->boxes.size() == 2 && d.root->wires.size() == 1);
    // The counter was never deleted, so undo must not have reset it.
    CHECK(*d.root->find(counter_id)->last_out[0].number() == n);
    CHECK(d.redo());
    CHECK(d.root->boxes.size() == 1);
    CHECK(!d.redo());

    // Many small changes before a checkpoint are one step.
    for (int i = 0; i < 10; ++i) {
        d.root->boxes[0]->x += 1;
        d.changed(*d.root);
    }
    CHECK(d.undo());
    CHECK(d.root->boxes[0]->x == 0);

    // Doing something new throws the redo away.
    put(*d.root, "view");
    d.changed(*d.root);
    d.checkpoint();
    CHECK(!d.can_redo());
    while (d.undo()) d.step(3);
    CHECK(d.root->boxes.empty() && !d.dirty);
}

// ---------------------------------------------------------- Scheme boxes ---

static const std::string scripts_dir = "build/test-scripts";
static void script(const std::string& name, const std::string& text) {
    std::filesystem::create_directories(scripts_dir);
    std::ofstream(scripts_dir + "/" + name + ".scm") << text;
}
static Box* put(Document& d, const char* type) {
    auto made = d.make_box(type);
    if (!made) return nullptr;
    return d.root->add(std::move(made));
}
static int in_key(Box* b, const std::string& name) {
    for (auto& p : b->inputs) if (p.name == name) return p.key;
    return -1;
}
static int out_key(Box* b, const std::string& name) {
    for (auto& p : b->outputs) if (p.name == name) return p.key;
    return -1;
}
static std::string problem(Box* b) {
    auto* s = dynamic_cast<ScriptBox*>(b);
    return !s ? "not a script" : s->script->error.empty() ? s->error : s->script->error;
}

static void test_scheme_boxes() {
    std::filesystem::remove_all(scripts_dir);
    script("transpose", "(box (in note number) (in amount number 12) (out result number)\n"
                        " (on note (emit result (+ note amount))))");
    script("tally", "(box (in go bang) (out n number) (setting by 1) (state total 0)\n"
                    " (on go (set! total (+ total by)) (emit n total))\n"
                    " (on by (emit n (- by))))");
    Document d(scripts_dir);
    CHECK((d.script_names() == std::vector<std::string>{"tally", "transpose"}));
    Group& p = *d.root;
    Box* button = put(p, "button");
    Box* chord = p.add(std::make_unique<Chord>(Flow::Event));
    Box* up = put(d, "transpose");
    Box* amount = put(p, "number");
    auto* r = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({button->id, 0, chord->id, 0});
    CHECK(p.connect({chord->id, 0, up->id, in_key(up, "note")}));
    CHECK(p.connect({up->id, out_key(up, "result"), r->id, 0}));
    CHECK(up->inputs[0].triggers && !up->inputs[1].triggers);  // nothing waits "on" amount
    d.changed(p);
    d.step(0);
    r->got.clear();
    button->fire = true;
    d.step(0.1);
    CHECK((r->got == Numbers{72, 76, 79}));  // the start value, 12, applies; every note arrives

    // A stored input is up to date by the time something else runs the box.
    *amount->setting("value") = 1.0;
    amount->fire = true;
    CHECK(p.connect({amount->id, 0, up->id, in_key(up, "amount")}));
    d.changed(p);
    d.step(0.2);
    d.step(0.3);
    r->got.clear();
    button->fire = true;
    d.step(0.4);
    CHECK((r->got == Numbers{61, 65, 68}));

    // State, settings, and two boxes of one kind that don't share either.
    Box* t1 = put(d, "tally");
    Box* t2 = put(d, "tally");
    auto* r1 = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({button->id, 0, t1->id, in_key(t1, "go")});
    p.connect({t1->id, out_key(t1, "n"), r1->id, 0});
    *t1->setting("by") = 10.0;
    d.changed(p);
    t1->fire = true;
    d.step(0.5);
    r1->got.clear();
    for (int i = 0; i < 3; ++i) { button->fire = true; d.step(0.6 + i * 0.1); }
    CHECK((r1->got == Numbers{10, 20, 30}));
    CHECK(t2->last_out.empty());
    *t1->setting("by") = 5.0;  // editing a setting runs (on by ...)
    t1->fire = true;
    d.step(0.9);
    CHECK(r1->got.back() == -5);

    // Save and load: ports are written by name.
    CHECK(d.save("build/scheme.glider"));
    CHECK(slurp("build/scheme.glider").find("\"amount\")") != std::string::npos);
    Document e(scripts_dir);
    CHECK(e.open("build/scheme.glider"));
    CHECK(e.to_text(*e.root).size() > 0 && e.root->find(up->id)->inputs.size() == 2);

    // A group file can't reach outside the library for code.
    CHECK(!e.make_box("../test-scripts/tally"));
}

static void test_hot_reload() {
    std::filesystem::remove_all(scripts_dir);
    std::string first = "(box (in go bang) (out n number) (setting by 1) (state total 0)"
                        " (on go (set! total (+ total by)) (emit n total)))";
    script("tally", first);
    Document d(scripts_dir);
    Group& p = *d.root;
    Box* button = put(p, "button");
    Box* t = put(d, "tally");
    auto* r = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({button->id, 0, t->id, in_key(t, "go")});
    p.connect({t->id, out_key(t, "n"), r->id, 0});
    d.changed(p);
    double now = 0;
    auto go = [&] { r->got.clear(); button->fire = true; d.step(now += 0.1); d.step(now += 0.1); };
    go();
    go();
    CHECK(r->got.back() == 2);

    // Edit the file: new behaviour, new port, a new setting, and the same total.
    script("tally", "(box (in extra number) (in go bang) (out n number) (setting by 1) (setting times 100) (state total 0)"
                    " (on go (set! total (+ total by)) (emit n (* times total))))");
    go();
    CHECK(r->got.back() == 300);
    CHECK(t->inputs.size() == 2 && t->setting("times") && p.wires.size() == 2);

    // Break it: the old version carries on and the box says why.
    script("tally", "(box (in go bang) (out n number) (on go (emit n");
    go();
    CHECK(r->got.back() == 400);
    CHECK(problem(t).find("tally.scm") != std::string::npos);

    // Mend it, and we're back where we were.
    script("tally", first);
    go();
    CHECK(r->got.back() == 5 && problem(t).empty());

    // An error while running names the line, and the box survives.
    script("tally", "(box (in go bang) (out n number) (state total 0)\n (on go\n  (set! total (+ total 1))\n"
                    "  (emit n total)\n  (car total)))");
    go();
    CHECK(r->got.back() == 6);
    CHECK(problem(t).find("line 5") != std::string::npos);
    go();
    CHECK(r->got.back() == 7);

    // Remove a port that has a wire: the wire goes, and we are told.
    script("tally", "(box (in go bang) (out other number) (on go (emit other 1)))");
    d.step(now += 0.1);
    CHECK(p.wires.size() == 1 && !d.error.empty());

    // A box that starts out broken keeps its wires and settings until it's mended.
    script("tally", "(box (in go bang)");
    std::ofstream("build/broken.glider") << "(group (box 1 \"button\") (box 2 \"tally\" (set \"by\" 4)) (box 3 \"view\")"
                                            " (wire 1 0 2 \"go\") (wire 2 \"n\" 3 0))";
    Document b(scripts_dir);
    CHECK(b.open("build/broken.glider"));
    b.step(0);
    CHECK(b.root->wires.size() == 2 && !problem(b.root->find(2)).empty());
    std::string text = b.to_text(*b.root);
    CHECK(text.find("(set \"by\" 4)") != std::string::npos && text.find("(wire 1 0 2 \"go\")") != std::string::npos);
    script("tally", first);
    b.step(0.1);
    b.root->find(1)->fire = true;
    b.step(0.2);
    CHECK(b.root->wires.size() == 2 && held(b.root->find(3)) == 4);
}

static void test_runaways() {
    std::filesystem::remove_all(scripts_dir);
    script("spin", "(box (in go bang) (out n number) (on go (emit n 1) (let loop () (loop))))");
    script("deep", "(box (in go bang)\n (define (dig) (+ 1 (dig)))\n (on go (dig)))");
    Document d(scripts_dir);
    Box* button = put(*d.root, "button");
    Box* spin = put(d, "spin");
    Box* deep = put(d, "deep");
    d.root->connect({button->id, 0, spin->id, in_key(spin, "go")});
    d.root->connect({button->id, 0, deep->id, in_key(deep, "go")});
    d.changed(*d.root);
    d.step(0);
    button->fire = true;
    d.step(0.1);  // this must come back
    CHECK(problem(spin).find("too long") != std::string::npos);
    CHECK(spin->last_out.size() == 1);  // what it sent before getting stuck still counts
    CHECK(problem(deep).find("too many") != std::string::npos);

    // Once stopped it stays stopped, rather than freezing on every tick...
    spin->last_out.clear();
    button->fire = true;
    d.step(0.2);
    CHECK(spin->last_out.empty());
    // ...until the file is mended.
    script("spin", "(box (in go bang) (out n number) (on go (emit n 2)))");
    d.step(0.3);
    button->fire = true;
    d.step(0.4);
    CHECK(problem(spin).empty() && spin->last_out.size() == 1);
}

static std::vector<Note> notes;

static void test_scheme_time_and_beep() {
    std::filesystem::remove_all(scripts_dir);
    script("pulse", "(box (out note number event) (state n 0) (on-start (wake-in 0.01))\n"
                    " (on-wake (set! n (+ n 1)) (emit note 60) (emit note 64) (wake-in 0.01)))");
    Document d(scripts_dir);
    Box* pulse = put(d, "pulse");
    Box* beep = put(*d.root, "beep");
    auto* r = static_cast<Recorder*>(d.root->add(std::make_unique<Recorder>()));
    d.root->connect({pulse->id, out_key(pulse, "note"), beep->id, 0});
    d.root->connect({pulse->id, out_key(pulse, "note"), r->id, 0});
    d.changed(*d.root);
    notes.clear();
    play_note = [](const Note& n) { notes.push_back(n); };
    std::vector<double> heard;
    for (int i = 0; i <= 60; ++i) {
        size_t before = notes.size();
        d.step(i / 60.0);
        for (size_t n = before; n < notes.size(); ++n) heard.push_back(i / 60.0 - notes[n].late);
    }
    play_note = nullptr;
    CHECK(r->got.size() >= 196 && r->got[0] == 60 && r->got[1] == 64);
    // Allowing for lateness, the notes land exactly 10 ms apart.
    for (size_t i = 2; i < heard.size(); ++i) CHECK(std::fabs(heard[i] - heard[i - 2] - 0.01) < 1e-9);
}

// The boxes that come with Glider must all load, run and draw.
static void test_supplied_boxes() {
    Document d("library");
    Group& p = *d.root;
    Box* button = put(p, "button");
    Box* noise = put(p, "noise");
    Box* life = put(d, "life");
    Box* scan = put(d, "scan");
    Box* sequencer = put(d, "sequencer");
    Box* slider = put(d, "slider");
    auto* r = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    auto* tune = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    CHECK(p.connect({button->id, 0, life->id, in_key(life, "go")}));
    CHECK(p.connect({life->id, out_key(life, "cells"), scan->id, in_key(scan, "cells")}));
    CHECK(p.connect({button->id, 0, scan->id, in_key(scan, "step")}));
    CHECK(p.connect({scan->id, out_key(scan, "note"), r->id, 0}));
    CHECK(p.connect({button->id, 0, sequencer->id, in_key(sequencer, "step")}));
    CHECK(p.connect({sequencer->id, out_key(sequencer, "note"), tune->id, 0}));
    d.changed(p);
    d.step(0);
    CHECK(*slider->last_out.begin()->second.number() == 0.5);
    for (int i = 1; i <= 8; ++i) { button->fire = true; d.step(i * 0.1); }
    // Rows 0 2 4 7 4 2 (0 3) of the scale, then a rest.
    CHECK((tune->got == Numbers{60, 64, 69, 76, 69, 64, 60, 67}));
    CHECK(!r->got.empty());

    // Does Life really play Life? A "blinker" must turn on its side and back.
    auto grid = std::make_shared<Grid>();
    grid->width = grid->height = 5;
    grid->cells.assign(25, 0);
    grid->cells[11] = grid->cells[12] = grid->cells[13] = 1;
    noise->last_out[0] = GridPtr(grid);
    p.connect({noise->id, 0, life->id, in_key(life, "seed")});
    d.changed(p);
    d.step(1);
    auto cells = [&] { return (*life->last_out.begin()->second.grid())->cells; };
    button->fire = true;
    d.step(1.1);
    std::vector<uint8_t> upright(25, 0);
    upright[7] = upright[12] = upright[17] = 1;
    CHECK(cells() == upright);
    button->fire = true;
    d.step(1.2);
    CHECK(cells() == grid->cells);
    for (Box* b : {life, scan, sequencer}) CHECK(problem(b).empty());
}

// ---------------------------------------------------------------- listeners ---

static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

static void test_names() {
    Document d("build/test-lib");
    Group& p = *d.root;
    Box* a = put(p, "clock");
    Box* b = put(p, "clock");
    CHECK(a->name == "clock-1" && b->name == "clock-2");
    CHECK(!p.rename(*b, "clock-1") && !p.rename(*b, "a b") && !p.rename(*b, "") && !p.rename(*b, "a/b"));
    CHECK(p.rename(*b, "tempo"));
    d.changed(p);
    d.checkpoint();
    CHECK(d.save("build/names.glider"));
    Document e("build/test-lib");
    CHECK(e.open("build/names.glider") && !e.dirty);
    CHECK(e.root->find_named("tempo") && e.root->find_named("tempo")->id == b->id);
    // Undo brings an old name back.
    p.rename(*b, "other");
    d.changed(p);
    d.checkpoint();
    CHECK(d.undo() && d.root->find_named("tempo") && !d.root->find_named("other"));
    // Files from before boxes had names, and files that repeat one, still open.
    std::ofstream("build/old.glider") << "(patch (box 1 \"clock\") (box 2 \"clock\") (box 3 \"clock\" (name \"clock-1\")))";
    CHECK(e.open("build/old.glider"));
    CHECK(e.root->boxes[0]->name == "clock-1" && e.root->boxes[1]->name == "clock-2" && e.root->boxes[2]->name == "clock-3");
}

// Every box, port, setting and function we supply must explain itself.
static void test_everything_is_documented() {
    Document d("library");
    std::vector<std::string> types = box_types();
    for (auto& name : d.script_names()) types.push_back(name);
    for (auto& type : types) {
        auto b = d.make_box(type);
        bool ok = !b->about.empty() && d.about_type(type) == b->about;
        for (auto& p : b->inputs) ok = ok && !p.about.empty();
        for (auto& p : b->outputs) ok = ok && !p.about.empty();
        for (auto& s : b->settings) ok = ok && !s.about.empty();
        if (!ok) std::printf("not fully described: %s\n", type.c_str());
        CHECK(ok);
    }
    SCM missing = scm_call_0(listener_procedure("glider-undocumented"));
    if (!scm_is_null(missing)) { scm_display(missing, scm_current_output_port()); scm_newline(scm_current_output_port()); }
    CHECK(scm_is_null(missing));
}

// ------------------------------------------------------- notebooks as boxes ---

static NotebookBox* put_notebook(Document& d);
static NotebookBox* page_called(Document& d, const char* name) { return dynamic_cast<NotebookBox*>(d.root->find_named(name)); }

// Change a cell and run it again, as if with Shift+Enter.
static void rewrite(NotebookBox* n, const std::string& code) {
    for (Cell& c : n->cells)
        if (!c.text && (c.declares || c.entry.source.find("(box") != std::string::npos)) {
            c.entry.source = code;
            c.wanted = n->fire = true;
            return;
        }
}

static void test_pages_as_boxes() {
    const std::string code =
        "\n (doc \"Adds up.\")\n (in x number \"a number\")\n (in out-loud bang \"say it again\")\n"
        " (out sum number event \"so far\")\n (setting by 1 \"multiplied by this\")\n (state total 0)\n"
        " (on x (set! total (+ total (* by x))) (emit sum total))";
    Document d("library");
    double now = 0;
    auto step = [&] { d.step(now += 0.1); d.checkpoint(); };
    NotebookBox* n = put_notebook(d);
    n->name = "adder";
    Box* source = put(*d.root, "number");
    auto* r = static_cast<Recorder*>(d.root->add(std::make_unique<Recorder>()));
    d.changed(*d.root);
    step();

    // 1. Running the cell gives the page ports and settings, as well as its own.
    n->type(code);
    step();
    CHECK(n->is_box() && n->about == "Adds up." && n->cells[0].entry.error.empty());
    CHECK(n->inputs.size() == 2 && n->outputs.size() == 1 && n->num("by") == 1);
    CHECK(d.root->connect({source->id, 0, n->id, in_key(n, "x")}));
    CHECK(d.root->connect({n->id, out_key(n, "sum"), r->id, 0}));
    *source->setting("value") = 5.0;
    d.changed(*d.root);
    source->fire = true;
    step();
    step();
    const double first = r->got.back();
    CHECK(first == 5);

    // 2. Its settings work, and new code keeps the total, the setting and the wires.
    *n->setting("by") = 10.0;
    n->fire = source->fire = true;
    step();
    CHECK(r->got.back() == first + 50);
    std::string newer = code;
    newer.replace(newer.find("(emit sum total)"), 16, "(emit sum (- total))");
    rewrite(n, newer);
    step();
    source->fire = true;
    step();
    CHECK(r->got.back() == -(first + 100) && n->num("by") == 10 && d.root->wires.size() == 2);

    // 3. A mistake is reported, and the last version carries on.
    rewrite(n, "(in x number) (on y 1)");
    step();
    CHECK(has(n->problem(), "not an input") && n->is_box() && d.root->wires.size() == 2);
    rewrite(n, "(setting width 5)");
    step();
    CHECK(has(n->problem(), "every notebook has a setting called width") && n->num("width") == 300);
    // One that goes wrong as it runs says on which line.
    rewrite(n, "\n (in x number)\n (out sum number event)\n (on x\n  (car x))");
    step();
    source->fire = true;
    step();
    CHECK(has(n->problem(), "line 5"));
    rewrite(n, code);
    step();
    CHECK(n->problem().empty() && n->cells[0].entry.error.empty());

    // 4. Losing a port loses its wire.
    std::string without = code;
    without.replace(without.find("(emit sum total)"), 16, "1");
    without.replace(without.find("(out sum number event \"so far\")"), 31, "");
    rewrite(n, without);
    step();
    step();
    CHECK(d.root->wires.size() == 1 && n->outputs.size() == 1 && n->outputs[0].key == 0);
    rewrite(n, code);
    step();
    d.root->connect({n->id, out_key(n, "sum"), r->id, 0});
    d.changed(*d.root);
    step();

    *n->setting("by") = 10.0;  // the setting went too, when the code didn't have it
    n->fire = true;
    step();

    // 5. Save and open. Before Run, nothing runs, but every wire and setting is there.
    CHECK(d.save("build/box-page.glider"));
    {
        Document e("library");
        CHECK(e.open("build/box-page.glider") && e.code_waiting() && e.root->wires.size() == 2);
        NotebookBox* m = page_called(e, "adder");
        CHECK(!m->is_box() && m->num("by") == 10 && m->inputs.size() == 2);
        for (int i = 0; i < 3; ++i) e.step(i);
        CHECK(!m->is_box());
        e.allow_code();
        e.step(4);
        e.step(5);
        CHECK(m->is_box() && m->num("by") == 10 && !e.dirty);
    }

    // 6. Turn the cell into something else, and it's a plain notebook again.
    rewrite(n, "(+ 1 2)");
    step();
    step();
    CHECK(!n->is_box() && n->inputs.size() == 1 && n->settings.size() == 6 && n->unit == nullptr);

    // 7. A box can wake itself, though a cell can't.
    r->got.clear();
    n->type("(out tick number event) (state n 0) (on-wake (set! n (+ n 1)) (emit tick n) (wake-in 0.1))");
    step();
    n->type("(on-start (wake-in 0.1))");  // written later, but still a start
    step();
    step();
    CHECK(d.root->connect({n->id, out_key(n, "tick"), r->id, 0}));
    d.changed(*d.root);
    for (int i = 0; i < 10; ++i) step();
    CHECK(r->got.size() >= 8);

    // 8. The page follows a slider above, without being live.
    NotebookBox* live = put_notebook(d);
    d.changed(*d.root);
    live->type("(define times (slider 1 9 2))");
    step();
    live->type("(in x number) (out y number) (on x (emit y (* x times)))");
    step();
    CHECK(live->is_box() && live->cells[1].entry.error.empty() && live->problem().empty());
    auto answer = [&] {
        d.evaluate(*d.root, "(send '" + live->name + " 'x 10)");
        step();
        step();
        auto it = live->last_out.find(out_key(live, "y"));
        return it == live->last_out.end() ? 0 : *it->second.number();
    };
    CHECK(answer() == 20);
    live->cells[0].positions = {5};
    live->cells[0].wanted = live->fire = true;
    step();
    CHECK(answer() == 50);
}

// Undo, with the page on the screen as it would be.
static void test_box_page_undo() {
    Document d("library");
    double now = 0;
    auto step = [&] { d.step(now += 0.1); };
    NotebookBox* n = put_notebook(d);
    n->name = "page";
    Box* source = put(*d.root, "number");
    d.changed(*d.root);
    step();
    n->type("(in x number) (out y number) (setting by 2) (on x (emit y (* by x)))");
    step();
    d.root->connect({source->id, 0, n->id, in_key(n, "x")});
    d.changed(*d.root);
    step();
    d.checkpoint();
    // Delete the whole page, and bring it back.
    d.root->remove(n->id);
    d.changed(*d.root);
    step();
    CHECK(d.undo());
    for (int i = 0; i < 3; ++i) step();
    n = page_called(d, "page");
    CHECK(n && n->is_box() && d.root->wires.size() == 1);
    // Delete only the cell. The ports and wire go, and undo returns them.
    CHECK(d.evaluate(*d.root, "(set 'page 'cells \"\")").error.empty());
    for (int i = 0; i < 3; ++i) step();
    CHECK(!n->is_box() && n->inputs.size() == 1 && d.root->wires.empty());
    while (d.can_undo() && d.root->wires.empty()) d.undo();
    for (int i = 0; i < 3; ++i) step();
    n = page_called(d, "page");
    CHECK(n && n->is_box() && n->inputs.size() == 1 && d.root->wires.size() == 1 && n->num("by") == 2);
}

// To the library and back, and changing code that's in there, all without another editor.
static void test_library_code() {
    const std::string folder = "build/test-code";
    std::filesystem::remove_all(folder);
    Document d(folder);
    double now = 0;
    auto step = [&] { d.step(now += 0.1); };
    NotebookBox* n = put_notebook(d);
    d.changed(*d.root);
    step();
    n->type("(define (twice x) (* 2 x))");
    n->type("(+ 1 1)");
    n->type("(doc \"Doubles.\")\n(in x number \"it\") (out y number \"twice it\")\n(setting plus 0 \"and this\")");
    n->type(";; This is it.\n(on x (emit y (+ plus (twice x))))\n(+ 1 1)");
    step();
    CHECK(n->is_box());
    CHECK(d.save_to_library(*n, "double") && !d.save_to_library(*n, "double") && !d.save_to_library(*n, "slider") && !d.save_to_library(*n, "../x"));
    CHECK(d.script_names() == std::vector<std::string>{"double"} && d.about_type("double") == "Doubles.");
    std::string text;
    CHECK(d.read_code("double", text) && has(text, "(define (twice") && has(text, "\n\n;; This is it.\n(on x") && !has(text, "(box") && !has(text, "(+ 1 1)"));
    CHECK(!d.read_code("../../README", text));

    Box* source = put(*d.root, "number");
    Box* b = put(d, "double");
    CHECK(problem(b).empty());
    d.root->connect({source->id, 0, b->id, in_key(b, "x")});
    *b->setting("plus") = 3.0;
    *source->setting("value") = 10.0;
    d.changed(*d.root);
    step();
    step();
    CHECK(*b->last_out[out_key(b, "y")].number() == 23);
    // Change its code here.
    CHECK(d.read_code("double", text));
    text.replace(text.find("(* 2 x)"), 7, "(* 3 x)");
    CHECK(d.write_code("double", text).empty());
    step();
    source->fire = true;
    step();
    CHECK(*b->last_out[out_key(b, "y")].number() == 33);
    CHECK(d.write_code("double", "(in (").empty());
    step();
    CHECK(!d.code_error("double").empty());
    CHECK(d.write_code("double", text).empty());
    step();
    CHECK(d.code_error("double").empty());

    // Bring it into the group: the same box, with the same wires and settings.
    const int id = b->id;
    d.checkpoint();
    NotebookBox* page = d.bring_code_in(*d.root, *static_cast<ScriptBox*>(b));
    CHECK(page && page->id == id && d.root->wires.size() == 1 && page->num("plus") == 3);
    for (int i = 0; i < 3; ++i) step();
    source->fire = true;
    step();
    CHECK(page->is_box() && *page->last_out[out_key(page, "y")].number() == 33 && page->cells.size() == 3);
    // Its page would make the very same file.
    CHECK(page->library_text() == text);
    CHECK(d.undo());
    CHECK(dynamic_cast<ScriptBox*>(d.root->find(id)));
}

// A page's cells share everything: ports, settings and states are ordinary names.
static void test_page_cells() {
    Document d("library");
    double now = 0;
    auto step = [&] { d.step(now += 0.1); d.checkpoint(); };
    NotebookBox* n = put_notebook(d);
    n->name = "page";
    d.changed(*d.root);
    step();
    auto type = [&](const char* code) -> Cell& {
        n->type(code);
        step();
        step();
        size_t i = n->cells.size() - 1;
        while (i && n->cells[i].entry.source != code) --i;
        return n->cells[i];
    };
    auto edit = [&](const char* old, const char* code) -> Cell& {
        for (Cell& c : n->cells)
            if (c.entry.source == old) {
                c.entry.source = code;
                c.wanted = n->fire = true;
                step();
                step();
                return *std::find_if(n->cells.begin(), n->cells.end(), [&](Cell& k) { return k.entry.source == code; });
            }
        CHECK(!"cell found");
        return n->cells[0];
    };
    auto send = [&](const char* line) { CHECK(d.evaluate(*d.root, line).error.empty()); step(); step(); };
    auto sent = [&](const char* port) {
        auto it = n->last_out.find(out_key(n, port));
        return it == n->last_out.end() || !it->second.number() ? -1 : *it->second.number();
    };

    // 1. A port at a time. A plain `in` or `out` stays until there's a declared one.
    type("(in x number)");
    CHECK(n->inputs.size() == 1 && n->inputs[0].name == "x" && n->outputs.size() == 1 && n->outputs[0].key == 0);
    type("(out y number event)");
    CHECK(n->outputs.size() == 1 && n->outputs[0].name == "y");
    type("(state total 100)");
    type("(on x (set! total (+ total x)) (emit y total))");
    send("(send 'page 'x 5)");
    CHECK(sent("y") == 105);

    // 2. Other cells see it all, can change it, and can use the outputs.
    CHECK(type("(list x total)").entry.result == "(5 105)");
    type("(begin (set! total 7) (emit y 1))");
    CHECK(sent("y") == 1);
    send("(send 'page 'x 1)");
    CHECK(sent("y") == 8);

    // 3. New code keeps the state. Changing the state's own line starts it afresh.
    edit("(on x (set! total (+ total x)) (emit y total))", "(on x (set! total (+ total (* 2 x))) (emit y total))");
    send("(send 'page 'x 2)");
    CHECK(sent("y") == 12);
    edit("(state total 100)", "(state total 50)");
    send("(send 'page 'x 3)");
    CHECK(sent("y") == 56);

    // 4. Each name belongs to one cell, and can't be both declared and defined.
    CHECK(has(type("(out x number)").entry.error, "another cell on this page already has"));
    CHECK(has(edit("(out x number)", "(define total 3)").entry.error, "use (set! total ...)"));
    edit("(define total 3)", "'fine");
    send("(send 'page 'x 0)");
    CHECK(sent("y") == 56 && n->problem().empty());

    // 5. Rename an input in one cell and then the other. In between, the cell that's wrong
    //    says so, and the old version carries on.
    edit("(in x number)", "(in pitch number)");
    CHECK(has(n->problem(), "not an input") && n->is_box() && n->inputs[0].name == "x");
    edit("(on x (set! total (+ total (* 2 x))) (emit y total))", "(on pitch (emit y (* 10 pitch)))");
    CHECK(n->problem().empty() && n->inputs.size() == 1 && n->inputs[0].name == "pitch");
    send("(send 'page 'pitch 4)");
    CHECK(sent("y") == 40);
    CHECK(has(edit("(list x total)", "(+ x 1)").entry.error, "nbound variable: x"));

    // 6. A name given up goes back to what it meant before.
    type("(setting length 3)");
    CHECK(type("(+ length 1)").entry.result == "4");
    edit("(setting length 3)", "'gone");
    CHECK(type("(length '(1 2))").entry.result == "2");

    // 7. A live cell runs when an input or a setting that it uses changes, even by way of
    //    another cell.
    type("(setting gain 2)");
    type("(define (louder v) (* gain v))");
    Cell& l = type("(louder pitch)");
    CHECK(l.entry.result == "8");
    l.entry.live = l.wanted = n->fire = true;
    step();
    auto live = [&] { return std::find_if(n->cells.begin(), n->cells.end(), [](Cell& c) { return c.entry.live; })->entry.result; };
    send("(send 'page 'pitch 5)");
    CHECK(live() == "10");
    send("(set 'page 'gain 3)");
    CHECK(live() == "15");

    // 8. "Run all" starts again: states too.
    edit("'gone", "(on-start (emit y 77))");
    CHECK(sent("y") == 77);
    type("(begin (set! total 9) (emit y 2))");
    CHECK(sent("y") == 2);
    edit("(begin (set! total 9) (emit y 2))", "total");
    for (const char* unwanted : {"(begin (set! total 7) (emit y 1))", "(+ x 1)", "(+ length 1)"}) edit(unwanted, "0");
    // (It doesn't matter if something fails on the way.)
    edit("'fine", "(car 5)");
    std::find_if(n->cells.begin(), n->cells.end(), [](Cell& c) { return c.entry.source == "total"; })->entry.source = "'after";
    n->run_all();
    step();
    step();
    for (Cell& c : n->cells) {
        if (c.entry.source == "'after") CHECK(c.entry.result == "9");  // so this one wasn't run
        else if (c.entry.error.empty() == (c.entry.source == "(car 5)")) {
            std::printf("  %s: %s\n", c.entry.source.c_str(), c.entry.error.c_str());
            CHECK(!"right about that cell");
        }
    }
    CHECK(sent("y") == 77 && n->problem().empty());
    CHECK(type("(+ 0 total)").entry.result == "50");
    CHECK(live() == "15");  // it waited until the input was back

    // 9. Folds are saved, and folding isn't running.
    n->cells[1].folded = true;
    n->cells[1].entry.result = "same";
    n->type("'last");
    step();
    CHECK(has(n->str("cells"), "(folded (code \"(out y number event)\""));
    CHECK(d.save("build/folds.glider"));
    Document e("library");
    CHECK(e.open("build/folds.glider"));
    NotebookBox* m = page_called(e, "page");
    CHECK(m->asleep() && m->cells[1].folded && !m->cells[0].folded && m->inputs[0].name == "pitch");

    // 10. The words can't be used in the panel, and an old (box ...) can still be pasted in.
    CHECK(has(d.evaluate(*d.root, "(state x 1)").error, "belongs in a notebook"));
    NotebookBox* old = put_notebook(d);
    d.changed(*d.root);
    old->type("(box (in a number) (out b number) (define (half v) (/ v 2)) (on a (emit b (half a))))");
    step();
    step();
    CHECK(old->is_box() && old->problem().empty() && old->inputs[0].name == "a");

    // 11. A slider becomes a setting in the library. One that can't is refused.
    NotebookBox* s = put_notebook(d);
    d.changed(*d.root);
    s->type("(define speed (slider 1 20 5))\n(define loud (toggle #t))\n(define kind (choice '(saw sine) 1))");
    s->type("(out o any) (on-start (emit o (list speed loud kind)))");
    step();
    step();
    CHECK(s->library_text() == "(setting speed 5)\n(define loud #t)\n(define kind (list-ref (quote (saw sine)) 1))\n\n"
                               "(out o any) (on-start (emit o (list speed loud kind)))\n");
    s->type("(define twice (* 2 (slider 1 5)))");
    step();
    bool refused = false;
    try {
        s->library_text();
    } catch (const std::exception&) {
        refused = true;
    }
    CHECK(refused);

    // 12. A live cell is enough to make an input wake the page, with no (on ...) to help it.
    //     (Step 7 can't show that, as `pitch` has an (on ...) of its own.)
    NotebookBox* w = put_notebook(d);
    w->name = "waker";
    d.changed(*d.root);
    for (const char* code : {"(in a number)", "(in b number)", "(define (twice) (* 2 a))", "(twice)"}) {
        w->type(code);
        step();
        step();
    }
    auto wakes = [&](const NotebookBox* page, const char* name) {
        for (const Port& p : page->inputs)
            if (p.name == name) return p.triggers;
        CHECK(!"input found");
        return false;
    };
    auto last_cell = [&]() -> Cell& {
        return *std::find_if(w->cells.begin(), w->cells.end(), [](Cell& c) { return c.entry.source == "(twice)"; });
    };
    auto set_live = [&](bool live) {  // what the cell's menu does
        last_cell().entry.live = live;
        last_cell().code = Kept();
        last_cell().wanted = w->fire = true;
        step();
        step();
    };
    send("(send 'waker 'a 1)");
    CHECK(!wakes(w, "a") && !wakes(w, "b"));  // nothing is waiting for either yet
    set_live(true);
    CHECK(wakes(w, "a") && !wakes(w, "b"));   // it uses `a`, by way of `twice`, but never `b`
    send("(send 'waker 'a 21)");
    CHECK(last_cell().entry.result == "42");
    // It's still so after saving and opening, although the file doesn't say it.
    CHECK(d.save("build/waker.glider"));
    Document f("library");
    CHECK(f.open("build/waker.glider"));
    NotebookBox* again = page_called(f, "waker");
    again->rouse();
    f.step(1);
    f.step(2);
    CHECK(wakes(again, "a") && !wakes(again, "b"));
    // On opening, something may arrive before the page has had its turn to run. This cell also
    // uses an input that nothing ever reaches, so it's only the arrival that can run it.
    NotebookBox* source = put_notebook(d);
    source->name = "source";
    NotebookBox* sink = put_notebook(d);
    sink->name = "sink";
    d.changed(*d.root);
    source->type("(out o number) (on-start (emit o 21))");
    sink->type("(in a number) (in b number)");
    sink->type("(list a b)");
    step();
    step();
    sink->cells[1].entry.live = true;
    sink->cells[1].wanted = sink->fire = true;
    step();
    step();
    CHECK(d.root->connect({source->id, out_key(source, "o"), sink->id, sink->inputs[0].key}));
    d.changed(*d.root);
    step();
    CHECK(d.save("build/waker.glider"));
    Document g("library");
    CHECK(g.open("build/waker.glider"));
    page_called(g, "source")->rouse();
    page_called(g, "sink")->rouse();
    g.step(1);
    g.step(2);
    CHECK(page_called(g, "sink")->cells[1].entry.result == "(21 #f)");
    // Turn it off, and the input goes back to being stored.
    set_live(false);
    CHECK(!wakes(w, "a"));
    send("(send 'waker 'a 5)");
    CHECK(last_cell().entry.result == "42");
}

static void test_controls() {
    Document d("library");
    Group& p = *d.root;
    double now = 0;
    auto step = [&] { d.step(now += 0.1); };
    auto sent = [](Box* b, int key = 0) { auto* n = b->last_out[key].number(); return n ? *n : -999; };

    // A slider keeps to its range and its steps, whichever way round the ends are.
    Box* source = put(p, "number");
    Box* slider = put(p, "slider");
    Box* knob = put(p, "knob");
    p.connect({source->id, 0, slider->id, 0});
    p.connect({slider->id, 0, knob->id, 0});
    *slider->setting("low") = 10.0;
    *slider->setting("high") = 20.0;
    *slider->setting("step") = 2.5;
    *knob->setting("low") = 100.0;
    *knob->setting("high") = -100.0;
    d.changed(p);
    for (auto& t : std::vector<std::pair<double, double>>{{13, 12.5}, {99, 20}, {-5, 10}}) {
        *source->setting("value") = t.first;
        source->fire = true;
        step();
        CHECK(sent(slider) == t.second && slider->num("value") == t.second && sent(knob) == t.second);
    }

    // A toggle: numbers set it, and bangs flip it.
    Box* toggle = put(p, "toggle");
    Box* button = put(p, "button");
    p.connect({button->id, 0, toggle->id, 0});
    d.changed(p);
    step();
    CHECK(sent(toggle) == 0);
    for (double want : {1, 0, 1}) {
        button->fire = true;
        step();
        CHECK(sent(toggle) == want);
    }

    // A menu sends numbers as numbers and words as words.
    Box* menu = put(p, "menu");
    *menu->setting("options") = std::string(" saw, 440 ,two words,, -3");
    *menu->setting("position") = 1.0;
    d.changed(p);
    menu->fire = true;
    step();
    CHECK(sent(menu) == 440 && sent(menu, 1) == 1);
    d.evaluate(p, "(send '" + menu->name + " 'set \"two words\")");
    step();
    CHECK(menu->last_out[0].text() && *menu->last_out[0].text() == "two words" && sent(menu, 1) == 2);
    d.evaluate(p, "(send '" + menu->name + " 'set 99)");
    step();
    CHECK(sent(menu) == -3);
    *menu->setting("options") = std::string(" , ");
    menu->fire = true;
    step();

    Box* pad = put(p, "pad");
    *pad->setting("right") = 50.0;
    *pad->setting("x") = 80.0;
    d.changed(p);
    pad->fire = true;
    step();
    CHECK(sent(pad, 0) == 50 && sent(pad, 1) == 0.5);

    // Groups from when the slider was written in Scheme, with its ports by name.
    std::ofstream("build/old-slider.glider") << "(patch (box 1 \"slider\" (at 0 0) (set \"at\" 0.25) (set \"low\" 40) (set \"high\" 80))"
                                                " (box 2 \"view\" (at 0 90)) (wire 1 \"value\" 2 0))";
    CHECK(d.open("build/old-slider.glider") && d.error.empty() && d.root->wires.size() == 1);
    step();
    step();
    CHECK(held(d.root->find(2)) == 50);
}

static void test_syntax() {
    CHECK(brackets_closed("(+ 1 2)") && brackets_closed("5") && brackets_closed(")") && brackets_closed(""));
    CHECK(!brackets_closed("(let ((x 1))") && !brackets_closed("(display \"hi)") && !brackets_closed("#| (note"));
    CHECK(brackets_closed("(list #\\( \"(\" \"\\\"(\") ; ("));
    CHECK(brackets_closed("#| ( |# 1") && !brackets_closed("(a #;(b)") && !brackets_closed("(a]"));

    // One letter for each kind: Plain, Keyword, Text, Comment, Bracket.
    auto look = [](const std::string& s) {
        std::string out;
        for (Ink ink : read_syntax(s).ink) out += "PKTCB"[(int)ink];
        return out;
    };
    CHECK(look("(if a \"b\") ; c") == "BKKPPPTTTBPCCC");
    CHECK(look("(iffy 'if #\\( )") == "BPPPPPPKKPTTTPB");
    CHECK(look("a;b\nif") == "PCCPKK");
    CHECK(look("\"a\\\"b\" c") == "TTTTTTPP");
    // Whatever half-typed thing is there, it must stay within the text.
    for (const char* s : {"\"", "\"\\", "#", "#\\", "#\\(", "#|", "#| |", ";", "'", "#;", "\xc3\xa9(\xe2\x82\xac)"}) CHECK(read_syntax(s).ink.size() == std::string(s).size());

    Syntax s = read_syntax("(a [b] \")\") )");
    CHECK(s.partner[0] == 10 && s.partner[10] == 0 && s.partner[3] == 5 && s.partner[5] == 3);
    CHECK(s.partner[12] == Syntax::alone && s.partner[8] == Syntax::not_a_bracket && s.open == 0);
    const std::string t = "(a)(b)";
    Syntax u = read_syntax(t);
    CHECK(bracket_beside(u, t, 0) == 0 && bracket_beside(u, t, 1) == 0 && bracket_beside(u, t, 2) == 2);
    CHECK(bracket_beside(u, t, 3) == 2 && bracket_beside(u, t, 6) == 5 && bracket_beside(u, "", 0) == -1);
}

static void test_emacs() {
    const std::string words = "make-grid (\xc3\xa9t\xc3\xa9)";
    CHECK(word_after(words, 0) == 4 && word_after(words, 4) == 9 && word_after(words, 9) == 16 && word_after(words, 16) == 17);
    CHECK(word_before(words, 17) == 11 && word_before(words, 11) == 5 && word_before(words, 5) == 0 && word_before(words, 0) == 0);

    const std::string s = "(f '(a b) \"x) \\\" y\") ; (c\n  #(1 2) #\\( z";
    const int quote = (int)s.find('\''), text = (int)s.find('"'), comment = (int)s.find(';'), hash = (int)s.find("#("),
              letter = (int)s.find("#\\");
    CHECK(expression_after(s, 0) == comment - 1);             // the whole of the first line
    CHECK(expression_after(s, 1) == 2);                        // f
    CHECK(expression_after(s, 2) == text - 1);                 // '(a b)
    CHECK(expression_after(s, text) == comment - 2);           // text, with a bracket and a quote in it
    CHECK(expression_after(s, comment - 2) == comment - 2);    // nothing more inside these
    CHECK(expression_after(s, comment - 1) == hash + 6);       // over the comment, to #(1 2)
    CHECK(expression_after(s, hash + 6) == letter + 3);        // #\( isn't a bracket
    CHECK(expression_after(s, letter + 3) == (int)s.size() && expression_after(s, (int)s.size()) == (int)s.size());
    CHECK(expression_before(s, (int)s.size()) == letter + 4 && expression_before(s, letter + 4) == letter);
    CHECK(expression_before(s, letter) == hash && expression_before(s, hash) == 0);
    CHECK(expression_before(s, comment - 2) == text && expression_before(s, text) == quote);
    CHECK(expression_before(s, 1) == 1);                       // nothing earlier inside these
    // Half-typed things mustn't upset it.
    for (const char* odd : {"", "(", ")", "'", "#", "#\\", "\"", "\"\\", "(]", "' )", ",@", "#|", "#;"})
        for (int i = 0; i <= (int)std::strlen(odd); ++i) {
            const int after = expression_after(odd, i), before = expression_before(odd, i);
            CHECK(after >= i && after <= (int)std::strlen(odd) && before >= 0 && before <= i);
        }
}

static NotebookBox* put_notebook(Document& d) { return static_cast<NotebookBox*>(d.root->add(d.make_box("notebook"))); }

static void test_notebook() {
    Document d("library");
    Group& p = *d.root;
    Box* n = put(p, "number");
    NotebookBox* a = put_notebook(d);
    NotebookBox* b = put_notebook(d);
    auto* r = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({n->id, 0, a->id, 0});
    p.connect({a->id, 0, r->id, 0});
    d.changed(p);
    double now = 0;
    auto type = [&](NotebookBox* l, const char* line) -> Entry {
        l->type(line);
        d.step(now += 0.1);
        return l->cells.back().entry;
    };
    *n->setting("value") = 7.0;
    n->fire = true;
    d.step(now);

    // Answers, definitions, `in`, printing, and private names.
    CHECK(type(a, "(+ 1 2)").result == "3");
    CHECK(r->got.back() == 3);
    CHECK(type(a, "(define (double x) (* 2 x))").result.empty());
    CHECK(type(a, "(double in)").result == "14");
    CHECK(has(type(b, "(double 1)").error, "Unbound variable: double"));
    CHECK(type(a, "(display \"hi\")").printed == "hi");
    CHECK(type(a, "(define q 1) (+ q 1)").result == "2");
    CHECK(type(a, "(make-grid 3 2)").value->grid());
    CHECK(type(a, "'(1 (2 \"x\"))").value->list());
    Entry f = type(a, "double");
    CHECK(f.value->thing() && has(f.result, "procedure double"));
    // Mistakes.
    CHECK(has(type(a, "(car 5)").error, "car"));
    CHECK(has(type(a, "(let ((x)) 1)").error, "bad let"));
    CHECK(!type(a, "(let ((x)) 1)").error.empty() && !has(type(a, "(let ((x)) 1)").error, "-:1"));
    CHECK(has(type(a, "(quit)").error, "close its window"));
    CHECK(has(type(a, "(wake-in 1)").error, "only works inside"));
    CHECK(has(type(a, "(boxes)").error, "panel"));
    CHECK(has(type(a, "(let loop () (loop))").error, "too long"));
    CHECK(type(a, "(+ 1 1)").result == "2");  // and it carries on
    // Structures that contain themselves mustn't hang or crash anything.
    type(a, "(let ((v (vector 1))) (vector-set! v 0 v) v)");
    type(a, "(let ((l (list 1))) (set-cdr! l l) l)");
    CHECK(type(a, "(* 6 7)").result == "42");

    // Several values at once, as a chord.
    r->got.clear();
    type(a, "(for-each (lambda (n) (emit out n)) '(60 64 67))");
    CHECK((r->got == Numbers{60, 64, 67}));

    // A live line runs on every arrival; (when ...) lets some through.
    a->settings[0].value = "((\"(define (double x) (* 2 x))\" \"\") (\"(when (even? in) (double in))\" live))";
    a->fire = true;
    d.step(now += 0.1);
    r->got.clear();
    for (double v : {2.0, 3.0, 4.0}) {
        *n->setting("value") = v;
        n->fire = true;
        d.step(now += 0.1);
    }
    CHECK((r->got == Numbers{4, 8}));

    // Save it. On opening, nothing runs until we say so. Then only definitions and
    // the live line do.
    std::filesystem::remove("build/evidence");
    type(a, "(define (touch) 1)");
    type(a, "(call-with-output-file \"build/evidence\" (lambda (port) (display 1 port)))");
    CHECK(std::filesystem::exists("build/evidence"));
    std::filesystem::remove("build/evidence");
    d.changed(p);
    CHECK(d.save("build/listener.glider"));
    Document e("library");
    CHECK(e.open("build/listener.glider"));
    CHECK(!e.dirty && e.code_waiting());
    CHECK(slurp("build/listener.glider").find("(box " + std::to_string(a->id) + " \"notebook\"") != std::string::npos);
    auto* again = static_cast<NotebookBox*>(e.root->find(a->id));
    for (int i = 0; i < 5; ++i) e.step(i * 0.1);
    CHECK(again->last_out.empty() && again->asleep());
    e.allow_code();
    e.step(1);
    e.step(1.1);
    CHECK(!e.code_waiting() && again->last_out.count(0) && *again->last_out[0].number() == 8);
    CHECK(!std::filesystem::exists("build/evidence"));
    // The same must be true of a listener buried in a group.
    std::ofstream("build/buried.glider") << "(patch (box 1 \"patch\" (patch (box 1 \"listener\""
        " (set \"history\" \"((\\\"(define x (open-output-file \\\\\\\"build/evidence\\\\\\\"))\\\" \\\"\\\"))\")))))";
    CHECK(e.open("build/buried.glider") && e.code_waiting());
    for (int i = 0; i < 5; ++i) e.step(2 + i * 0.1);
    CHECK(!std::filesystem::exists("build/evidence"));
    e.allow_code();
    e.step(3);
    CHECK(std::filesystem::exists("build/evidence"));
    // Rubbish in the history must do no harm.
    for (const char* bad : {"((", "5", "(1 2)", "((\\\"x\\\"))", "((\\\"x\\\" . 5))", "(\\\"x\\\" . \\\"y\\\")"}) {
        std::ofstream("build/bad.glider") << "(patch (box 1 \"listener\" (set \"history\" \"" << bad << "\")))";
        CHECK(e.open("build/bad.glider"));
        e.allow_code();
        e.step(4);
    }
    // An ordinary group doesn't ask, and a new one lets listeners run at once.
    CHECK(e.open("examples/life.glider") && !e.code_waiting());
}

static void test_notebook_cells() {
    Document d("library");
    Group& p = *d.root;
    Box* n = put(p, "number");
    NotebookBox* b = put_notebook(d);
    auto* r = static_cast<Recorder*>(p.add(std::make_unique<Recorder>()));
    p.connect({n->id, 0, b->id, 0});
    p.connect({b->id, 0, r->id, 0});
    double now = 0;
    auto step = [&] { d.step(now += 0.1); };
    auto type = [&](const char* code) -> Cell& {
        b->type(code);
        step();
        return b->cells.back();
    };
    auto live = [&](size_t i) {
        b->cells[i].entry.live = true;
        b->cells[i].wanted = b->fire = true;
        step();
    };
    auto number = [&](size_t i) { auto& v = b->cells[i].entry.value; return v && v->number() ? *v->number() : -999; };
    auto move = [&](size_t i, double to) {  // as the mouse does
        b->cells[i].positions = {to};
        b->cells[i].wanted = b->fire = true;
        step();
    };
    d.changed(p);
    step();

    // 0: a slider. 1: something defined with it. 2: uses that. 3: unrelated. 4: not live.
    CHECK(type("(define speed (slider 1 20 5))").controls.size() == 1);
    type("(define (twice) (* 2 speed))");
    type("(twice)");
    type("(+ 100 1)");
    type("(* 3 speed)");
    CHECK(number(2) == 10 && number(4) == 15);
    live(2);
    live(3);
    r->got.clear();
    move(0, 7.4);  // whole numbers, as 1 and 20 are
    CHECK(b->cells[0].controls[0].position == 7);
    CHECK(number(2) == 14);           // through the definition in between
    CHECK(number(4) == 15);           // not live, so it waits to be asked
    CHECK(b->cells[4].outdated);      // but says so
    // A procedure looks up `speed` whenever it's called, and the live ones have just run.
    CHECK(!b->cells[0].outdated && !b->cells[1].outdated && !b->cells[2].outdated && !b->cells[3].outdated);
    CHECK((r->got == Numbers{14}));   // and the unrelated live cell stayed quiet
    // Changing any cell by hand has the same effect.
    b->cells[1].entry.source = "(define (twice) (* 20 speed))";
    b->cells[1].wanted = b->fire = true;
    step();
    CHECK(number(2) == 140);

    // The other controls, and a cell that redraws itself.
    CHECK(type("(choice '(a \"b\" 5) 1)").entry.result == "\"b\"");
    move(5, 2);
    CHECK(number(5) == 5 && b->cells[5].controls[0].labels.size() == 3);
    CHECK(type("(toggle)").entry.result == "#f");
    move(6, 1);
    CHECK(b->cells[6].entry.result == "#t");
    CHECK(type("(let ((x (slider 0 1)) (y (slider 0 100 50 25))) (list x y))").controls.size() == 2);
    b->cells[7].positions = {0.25, 60};
    b->cells[7].wanted = b->fire = true;
    step();
    CHECK(b->cells[7].entry.result == "(0.25 50)");
    // If moving a slider breaks the cell, the slider is still there to move back.
    CHECK(type("(let ((n (slider 0 20 5)) (m (slider 1 2))) (vector-ref (make-vector 10 0) n))").controls.size() == 2);
    b->cells[8].positions = {15, 1};
    b->cells[8].wanted = b->fire = true;
    step();
    CHECK(!b->cells[8].entry.error.empty() && b->cells[8].controls.size() == 2);
    CHECK(!type("(do ((i 0 (+ i 1))) ((= i 99)) (slider 0 1))").entry.error.empty());
    b->cells.pop_back();
    b->cells.pop_back();

    // A live definition, driven by the input.
    type("(define doubled (* 2 in))");
    type("(+ 1 doubled)");
    live(8);
    live(9);
    *n->setting("value") = 21.0;
    n->fire = true;
    step();
    step();
    CHECK(number(9) == 43);
    b->cells[8].entry.live = b->cells[9].entry.live = false;

    // Undo puts a slider back, and what depends on it.
    d.changed(p);
    d.checkpoint();
    move(0, 3);
    CHECK(number(2) == 60);
    d.changed(p);
    d.checkpoint();
    CHECK(d.undo());
    step();
    step();
    b = static_cast<NotebookBox*>(d.root->find(b->id));
    CHECK(b->cells[0].controls[0].position == 7 && number(2) == 140);

    // Save and open: sliders keep their positions and everything works once allowed.
    CHECK(d.save("build/notebook.glider"));
    Document e("library");
    CHECK(e.open("build/notebook.glider") && e.code_waiting());
    auto* again = static_cast<NotebookBox*>(e.root->find(b->id));
    e.step(0);
    CHECK(again->cells.size() == b->cells.size() && again->cells[0].controls.empty());
    CHECK(again->cells[4].entry.result == "15" && !again->cells[4].entry.value);  // the old answer, as text
    e.allow_code();
    e.step(0.1);
    CHECK(again->cells[0].controls.size() == 1 && again->cells[0].controls[0].position == 7);
    CHECK(again->cells[2].entry.value && *again->cells[2].entry.value->number() == 140);
    CHECK(!again->cells[4].entry.value);  // an ordinary cell isn't run by opening

    // "Run all" forgets what is no longer on the page, and stops at the first problem.
    type("(define ghost 1)");
    type("ghost");
    type("(+ 1 1)");
    CHECK(b->cells.back().entry.result == "2");
    b->cells.erase(b->cells.end() - 3);  // delete the definition, but its value lingers
    b->cells[b->cells.size() - 2].wanted = b->fire = true;
    step();
    CHECK(b->cells[b->cells.size() - 2].entry.result == "1");
    b->run_all();
    step();
    CHECK(has(b->cells[b->cells.size() - 2].entry.error, "ghost"));

    // Endless live cells are switched off.
    type("(let loop () (loop))");
    live(b->cells.size() - 1);
    CHECK(!b->cells.back().entry.live && has(b->cells.back().entry.error, "too long"));

    // The panel can't have controls. Notes never ask for permission.
    CHECK(has(d.evaluate(*d.root, "(slider 1 2)").error, "notebook"));
    Document f("library");
    Box* note = f.root->add(f.make_box("note"));
    CHECK(note->inputs.empty());
    *note->setting("cells") = "((text \"# Remember the *milk*\"))";
    f.changed(*f.root);
    *note->setting("colour") = "pink";
    *note->setting("height") = 90.0;
    f.changed(*f.root);
    CHECK(f.save("build/note.glider") && f.open("build/note.glider") && !f.code_waiting());
    CHECK(f.root->boxes[0]->str("colour") == "pink" && f.root->boxes[0]->num("height") == 90);
    for (bool dark : {false, true}) {
        new_context();
        set_dark(dark);
        CHECK(paper_colour("pink") != theme().paper && paper_colour("white") == theme().paper);
        CHECK(paper_colour("no such colour") == theme().paper);
        set_dark(false);
        ImGui::DestroyContext();
    }
}

// Send a rule down a wire: anything Scheme has can travel.
static void test_any_value() {
    Document d("library");
    Group& p = *d.root;
    NotebookBox* l = put_notebook(d);
    Box* life = put(d, "life");
    Box* button = put(p, "button");
    Box* view = put(p, "view");
    CHECK(p.connect({l->id, 0, life->id, in_key(life, "rule")}));
    CHECK(p.connect({l->id, 0, view->id, 0}));
    CHECK(p.connect({button->id, 0, life->id, in_key(life, "go")}));
    d.changed(p);
    d.step(0);
    l->type("(lambda (alive n) 1)");
    d.step(0.1);
    CHECK(l->cells.back().entry.result == "#<procedure (alive n)>");
    CHECK(view->input(0) && view->input(0)->thing() && has(brief(*view->input(0)), "procedure"));
    button->fire = true;
    d.step(0.2);
    auto& cells = (*life->last_out.begin()->second.grid())->cells;
    CHECK(problem(life).empty() && std::count(cells.begin(), cells.end(), 1) == 64 * 64);
    // It survives a list, too, and a rule that goes wrong is reported by the box.
    l->type("(lambda (alive n) (car n))");
    d.step(0.3);
    button->fire = true;
    d.step(0.4);
    CHECK(has(problem(life), "car"));
}

// Grids that hold anything, and the general automaton.
static void test_data_boxes() {
    Document d("library");
    CHECK(d.open("examples/data.glider") && d.error.empty());
    d.allow_code();
    d.step(0);
    auto at = [&](int id) -> ListPtr {
        const Value* v = d.root->find(id)->input(0);
        return v && v->list() ? *v->list() : nullptr;
    };
    CHECK(at(2) && at(2)->size() == 16);
    CHECK(at(3) && at(3)->size() == 128);
    Box* curve = d.root->find(1);
    *curve->setting("points") = "-2 0.25 2";
    curve->fire = true;
    d.step(1);
    CHECK(at(2) && at(2)->size() == 3 && *at(2)->front().number() == -1 && *at(2)->back().number() == 1);
    CHECK(d.save("build/data-roundtrip.glider"));
    CHECK(d.open("build/data-roundtrip.glider"));
    d.allow_code();
    d.step(2);
    CHECK(at(2) && at(2)->size() == 3 && *at(2)->at(1).number() == 0.25);
    Box* slider = d.root->find(4);
    Box* history = d.root->find(5);
    *history->setting("length") = 2.;
    for (int i = 1; i <= 3; ++i) {
        *slider->setting("value") = i / 4.;
        slider->fire = true;
        d.step(2+i);
    }
    auto snapshot = at(6);
    CHECK(snapshot && snapshot->size() == 2 && *snapshot->front().number() == 0.5 && *snapshot->back().number() == 0.75);
    Box* clear = put(*d.root, "button");
    CHECK(d.root->connect({clear->id, 0, history->id, 1}));
    d.changed(*d.root);
    clear->fire = true;
    d.step(6);
    CHECK(at(6) && at(6)->empty() && snapshot && snapshot->size() == 2);
}

static void test_automata() {
    Document d("library");
    double now = 0;
    auto run = [&](const std::string& line) {
        Entry e = d.evaluate(*d.root, line);
        d.step(now += 0.1);
        if (!e.error.empty()) return e.error;
        return e.result;
    };
    auto is = [&](const char* line, const std::string& expected) {
        const std::string got = run(line);
        if (got != expected) std::printf("  %s\n    gave %s\n", line, got.c_str());
        CHECK(got == expected);
    };
    d.step(0);

    is("(interpolate #(0 4 8) 3/2)", "6");
    is("(interpolate '(3 4) -1)", "3");
    is("(resample '(0 2 0) 5)", "(0 1 2 1 0)");
    is("(resample #(4) 3)", "#(4 4 4)");
    is("(resample #() 0)", "#()");
    is("(normalize '(-4 2 0))", "(-1 1/2 0)");
    is("(normalize #(0 0))", "#(0 0)");
    is("(smooth '(0 6 0))", "(3 2 3)");
    is("(smooth #(1 3) 100)", "#(2 2)");
    is("(rotate-data '(a b c) -1)", "(c a b)");
    is("(rotate-data #() 4)", "#()");
    is("(grid-row (rows->grid '((a b) (c d))) -1)", "(c d)");
    is("(grid-column (rows->grid '((a b) (c d))) 2)", "(a c)");
    is("(buffer->vector (buffer '((1 2) (3 4))) 1)", "#(3.0 4.0)");
    is("(buffer-rate (vector->buffer #(0 1) #:rate 22050))", "22050");
    // 1. Grids. Bytes stay packed; anything else is unpacked, and nothing is lost.
    is("(bytevector? (grid-cells (grid-build 3 2 (lambda (x y) (+ x y)))))", "#t");
    is("(grid->rows (grid-build 3 2 (lambda (x y) (+ x y))))", "((0 1 2) (1 2 3))");
    is("(grid->rows (grid-build 2 2 (lambda (x y) (if (= x y) 'yes (/ y 2)))))", "((yes 0) (1/2 yes))");
    is("(grid->rows (grid-build 0 0 (lambda (x y) 1)))", "()");
    is("(grid->rows (make-grid 2 1 'a))", "((a a))");
    is("(let* ((a (make-grid 2 2)) (b (grid-copy a))) (grid-set! a 3 0 256) (grid-set! a 0 0 -1) (list (grid->rows a) (grid->rows b)))",
       "(((-1 256) (0 0)) ((0 0) (0 0)))");
    is("(let* ((a (make-grid 2 2 'q)) (b (grid-copy a))) (grid-set! a 0 0 1) (grid-ref b 0 0))", "q");
    is("(neighbours (rows->grid '((0.5 1 1) (1 9 1) (1 1 1))) 1 1)", "7.5");
    is("(neighbours (rows->grid '((2 1 1) (1 9 1) (1 1 1))) 1 1)", "9");
    is("(grid->rows (rows->grid (list '(1 2) #(3 4))))", "((1 2) (3 4))");
    is("(grid->rows (rows->grid '()))", "()");
    CHECK(has(run("(rows->grid '((1 2) (3)))"), "same length"));
    CHECK(has(run("(rows->grid '(5))"), "list or a vector"));

    // 2. One dimension. The answer is the same kind of thing as the question.
    is("(evolve '(0 0 1 0 0) '(-1 1) (lambda (l r) (if (= l r) 0 1)))", "(0 1 0 1 0)");
    is("(evolve #(a b c) '(-1) (lambda (l) l))", "#(c a b)");      // round the edge
    is("(evolve #(1 2 3) '(1) (lambda (r) r))", "#(2 3 1)");
    is("(evolve '(a b c) '(-1) (lambda (l) l) #:edge 'out)", "(out a b)");
    is("(evolve '(1 2 3) '(-4 0 4) list #:edge #f)", "((#f 1 #f) (#f 2 #f) (#f 3 #f))");
    is("(evolve '(1 2 3) '(-4 7) list)", "((3 2) (1 3) (2 1))");   // steps longer than the world
    is("(evolve '() '(-1 0 1) list)", "()");
    is("(evolve '(1 2) '() (lambda () 5))", "(5 5)");
    // Rule 30, as in the books. The middle column begins 1 1 0 1 1 1 0 0 1 1.
    run("(define (wolfram n) (lambda (l me r) (if (logbit? (+ (* 4 l) (* 2 me) r) n) 1 0)))");
    run("(define start (map (lambda (i) (if (= i 20) 1 0)) (iota 41)))");
    is("(map (lambda (row) (list-ref row 20)) (iterate (lambda (row) (evolve row '(-1 0 1) (wolfram 30))) start 9))",
       "(1 1 0 1 1 1 0 0 1 1)");

    // 3. Two dimensions. `evolve` does the same as Life written out by hand, edges and all,
    //    and sees the steps in the order they were given.
    run("(define (life me . others) (let ((n (apply + others))) (if (or (= n 3) (and (= n 2) (= me 1))) 1 0)))");
    run("(define (by-hand w) (grid-build (grid-width w) (grid-height w) (lambda (x y) (apply life (grid-ref w x y) (list (neighbours w x y))))))");
    run("(define soup (grid-build 23 17 (lambda (x y) (random 2))))");
    is("(equal? (iterate by-hand soup 30) (iterate (lambda (w) (evolve w around life)) soup 30))", "#t");
    is("(grid->rows (evolve (rows->grid '((1 2 3) (4 5 6) (7 8 9))) '((-1 0) (0 -1)) list))",
       "(((3 7) (1 8) (2 9)) ((6 1) (4 2) (5 3)) ((9 4) (7 5) (8 6)))");
    is("(grid->rows (evolve (rows->grid '((1 2) (3 4))) '((1 1)) (lambda (n) n) #:edge 0))", "((4 0) (0 0))");
    is("(grid-ref soup 0 0)", run("(begin (evolve soup around life) (grid-ref soup 0 0))"));  // the old one is untouched

    // 4. Mistakes are explained.
    CHECK(has(run("(evolve 5 '(1) list)"), "must be a list, a vector or a grid"));
    CHECK(has(run("(evolve '(1) '((0 0)) list)"), "whole number"));
    CHECK(has(run("(evolve soup '(-1 0) list)"), "(across down)"));
    CHECK(has(run("(evolve soup 5 list)"), "list of steps"));
    CHECK(has(run("(evolve soup around 5)"), "must be a procedure"));

    // 5. iterate, on its own.
    is("(iterate (lambda (x) (* 2 x)) 1 4)", "(1 2 4 8 16)");
    is("(iterate car 5 0)", "(5)");

    // 6. Down a wire and back, through C++, with every cell as it was. And C++ knows how
    //    dark to draw them.
    run("(add-box 'view)");
    run("(send 'view-1 'show (rows->grid '((0 #f 0.0 -3) (1/2 0.25 1 7) (a \"b\" (1 2) #t))))");
    d.step(now += 0.1);
    is("(grid->rows (value 'view-1))", "((0 #f 0.0 -3) (1/2 0.25 1 7) (a \"b\" (1 2) #t))");
    const Value* held = d.root->find_named("view-1")->input(0);
    CHECK(held && held->grid());
    if (held && held->grid()) {
        const Grid& g = **held->grid();
        std::vector<int> shades;
        for (size_t i = 0; i < g.cells.size(); ++i) shades.push_back(g.shade(i));
        CHECK((shades == std::vector<int>{0, 0, 0, 0, 128, 64, 255, 255, 255, 255, 255, 255}));
        CHECK(cell_text(g, 4) == "1/2" && cell_text(g, 8) == "a");
    }
    // Changing one that has been sent doesn't change what was received.
    run("(define g (rows->grid '((0.5 0.5))))");
    run("(begin (send 'view-1 'show g) (grid-set! g 0 0 'changed))");
    run("(let ((v (value 'view-1))) (grid-set! v 1 0 'changed))");
    is("(grid-ref (value 'view-1) 1 0)", "0.5");

    // 7. As SVG: one path for each shade.
    is("(let ((s (drawing->svg (draw 10 10 (lambda (w h) (draw-grid (rows->grid '((0.5 0.5 1) (0 a 0.5))) 0 0 9 6))))))"
       "  (list (string-count s #\\Z) (length (string-split (string-join (string-split s #\\newline) \"\") #\\Z)) (number? (string-contains s \"opacity=\\\"0.5\\\"\"))))",
       "(4 5 #t)");

    // 8. The supplied document runs without a problem.
    Document e("library");
    CHECK(e.open("examples/automata.glider") && e.error.empty());
    CHECK(e.root->wires.size() == 2);
    e.allow_code();
    for (int i = 0; i < 10; ++i) e.step(i * 0.05);
    for (auto& b : e.root->boxes)
        if (auto* page = dynamic_cast<NotebookBox*>(b.get())) {
            CHECK(page->problem().empty());
            for (auto& c : page->cells) {
                if (!c.entry.error.empty()) std::printf("  %s: %s\n", page->name.c_str(), c.entry.error.c_str());
                CHECK(c.entry.error.empty());
            }
        }
}

// Which call is being typed, and which part of its example to show in bold.
static void test_help() {
    // 1. A | marks the cursor. The answer is the calls it's inside, and which input it's at.
    auto calls = [](std::string code) {
        const size_t cursor = code.find('|');
        code.erase(cursor, 1);
        std::string out;
        for (const Call& c : calls_around(code, read_syntax(code), (int)cursor)) out += c.name + std::to_string(c.input) + " ";
        return out;
    };
    auto is = [&](const char* code, const std::string& expected) {
        const std::string got = calls(code);
        if (got != expected) std::printf("  %s\n    gave %s\n", code, got.c_str());
        CHECK(got == expected);
    };
    is("|(map f x)", "");
    is("(map| f x)", "map-1 ");
    is("(map |f x)", "map0 ");
    is("(map f| x)", "map0 ");
    is("(map f |x)", "map1 ");
    is("(map f x |)", "map2 ");
    is("(map (f 1 2) |", "map1 ");
    is("(map (f 1 |2) x)", "f1 map0 ");
    is("(map f x)|", "");
    is("(evolve row '(-1 0 |1) f)", "evolve1 ");         // not a call to -1
    is("(evolve row '(-1 0 1) |)", "evolve2 ");
    is("(define (life me |. others) (+ me 1))", "define0 ");
    is("(define (life me) (+ me |1))", "+1 define1 ");
    is("(lambda (rect| x) 1)", "lambda0 ");              // an input that happens to be called rect
    is("(let ((line| 5)) line)", "let0 ");
    is("(let loop ((line| 5)) line)", "let1 ");
    is("(let ((a (rect 1 |2))) a)", "rect1 let0 ");
    is("(text \"a (b c\" |5 6)", "text1 ");              // brackets in words don't count
    is("(text \"a b| c\" 5 6)", "text0 ");
    is("(map ; a (comment\n f |x)", "map1 ");
    is("(|", "");
    is("())|", "");
    is("(a [b |c])", "b0 a0 ");
    is("|", "");
    // Never read past the end, wherever the cursor is in whatever sort of mess.
    const std::string mess = "(map (f '( \"x (\\\" ) [ ;)\n `(,a) #\\( #| ) |# ) \"open";
    for (size_t n = 0; n <= mess.size(); ++n)
        for (size_t c = 0; c <= n; ++c) calls_around(mess.substr(0, n), read_syntax(mess.substr(0, n)), (int)c);

    // Looking words up, in a library box's code: ours, Guile's, a kind of box, and nonsense.
    Document d("library");
    auto look = [](const char* name, bool quoted = false) {
        SCM found = scm_call_3(listener_procedure("glider-explain"), SCM_BOOL_F, to_scheme_text(name), scm_from_bool(quoted));
        return scm_is_pair(found) && scm_is_string(scm_car(found)) ? from_scheme_text(scm_car(found)) + " | " + from_scheme_text(scm_cdr(found)) : "";
    };
    CHECK(has(look("evolve"), "(evolve world view rule") && has(look("map"), "Gives each thing"));
    CHECK(has(look("string-pad"), "(string-pad s len") && has(look("string-pad"), "| Take that"));
    CHECK(has(look("life", true), "Conway") && look("saw", true).empty() && look("no-such-thing").empty() && look("").empty());

    // 2. The parts of an example.
    auto part = [](const std::string& example, int n) {
        auto [from, to] = input_in(example, n);
        return example.substr(from, to - from);
    };
    CHECK(part("(evolve world view rule [#:edge value])", 1) == "view");
    CHECK(part("(evolve world view rule [#:edge value])", 3).empty());
    CHECK(part("(curve points [closed? [tension]])", 2) == "tension");
    CHECK(part("(map f list ...)", 5) == "list");
    CHECK(part("(let ((name value) ...) body ...)", 0) == "((name value) ...)");
    CHECK(part("(let ((name value) ...) body ...)", 3) == "body");
    CHECK(part("(connect 'from 'to), (connect 'from 'to 'input)", 1) == "'to");
    CHECK(part("(save-svg drawing \"name.svg\")", 1) == "\"name.svg\"");
    CHECK(part("(noise~ ['pink])", 0) == "'pink" && part("(now)", 0).empty() && part("ink", 0).empty() && part("(f a)", -1).empty());
}

// The start of a PNG that claims to be this size. Enough for everything but drawing it.
static std::string pretend_png(int w, int h) {
    std::string s("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
    for (int n : {w, h})
        for (int shift : {24, 16, 8, 0}) s += (char)(n >> shift & 255);
    return s;
}

static void test_images() {
    int w = 0, h = 0;
    CHECK(png_size(pretend_png(300, 200), w, h) && w == 300 && h == 200);
    CHECK(!png_size("", w, h) && !png_size("GIF89a.....................", w, h) && !png_size(pretend_png(300, 200).substr(0, 20), w, h));
    CHECK(!png_size(pretend_png(0, 5), w, h) && !png_size(pretend_png(29000, 29000), w, h) && !png_size(pretend_png(-1, 5), w, h));

    // 0. A picture comes back from its file just as it went in, see-through parts and all.
    //    It isn't square, so mixing up across and down would show.
    {
        Pixels before, after;
        before.width = 31;
        before.height = 17;
        for (int i = 0; i < 31 * 17 * 4; ++i) before.bytes.push_back((unsigned char)(i * 37 + i / 50));
        CHECK(save_png("build/test.png", before));
        std::ifstream in("build/test.png", std::ios::binary);
        std::ostringstream all;
        all << in.rdbuf();
        const std::string png = all.str();
        CHECK(png_size(png, w, h) && w == 31 && h == 17);
        CHECK(unpack_png(png, after) && after.width == 31 && after.height == 17 && after.bytes == before.bytes);
        CHECK(!unpack_png(png.substr(0, png.size() / 2), after) && !unpack_png("", after) && !unpack_png(pretend_png(3, 2), after));
        CHECK(!save_png("build/no such folder/test.png", before));
    }

    // 1. An image is on a line of its own, and may have brackets in its name.
    auto found = images_in("words ![no](a.png)\n![](b.png)\n  ![some words](c (1).png)  \n![](d.png) no\n[link](e.png)\n![](\n![]()\n!");
    CHECK(found.size() == 2 && found[0] == "b.png" && found[1] == "c (1).png");

    // 2. Pasted before the document is saved, they follow it when it is.
    namespace fs = std::filesystem;
    const fs::path place = fs::temp_directory_path() / ("glider-test-images-" + std::to_string(getpid()));
    std::string drafts;
    {
        Document d("library");
        const std::string one = d.keep_image("first"), two = d.keep_image("second"), unused = d.keep_image("third");
        CHECK(!one.empty() && one != two && one.rfind("images/", 0) == 0);
        drafts = fs::path(d.find_file(one)).parent_path().parent_path().string();
        auto* page = static_cast<NotebookBox*>(d.root->add(d.make_box("notebook")));
        *page->setting("cells") = ("((text \"hello\\n![](" + one + ")\") (text \"![](../outside.png)\"))");
        page->restored();
        // One more inside a group.
        auto* group = static_cast<GroupBox*>(d.root->add(d.make_box("group")));
        auto* note = static_cast<NotebookBox*>(group->contents->add(d.make_box("note")));
        *note->setting("cells") = "((text \"![](" + two + ")\"))";
        note->restored();
        d.changed(*d.root);
        fs::create_directories(place / "a");
        fs::create_directories(place / "b");
        CHECK(d.save((place / "a" / "x.glider").string()) && d.error.empty());
        CHECK(fs::exists(place / "a" / one) && fs::exists(place / "a" / two) && !fs::exists(place / "a" / unused));
        CHECK(d.find_file(one) == (place / "a" / one).string());
        // 3. And again if it's saved somewhere else. The new ones go straight there.
        CHECK(d.save((place / "b" / "y.glider").string()) && fs::exists(place / "b" / one) && fs::exists(place / "b" / two));
        const std::string late = d.keep_image("fourth");
        CHECK(fs::exists(place / "b" / late) && !fs::exists(fs::path(drafts) / late));
        CHECK(d.find_file("x.glider").empty() && d.find_file("").empty() && d.find_file("images").empty());
        CHECK(d.find_file("../a/x.glider") != "");
    }
    CHECK(!fs::exists(drafts));  // tidied away
    fs::remove_all(place);
}

static void test_recovery() {
    namespace fs = std::filesystem;
    // 1. The file format. Contents can be anything, and damage is noticed.
    Rescue r;
    r.path = "/a b/c.glider";
    r.text = std::string("(document)\ncode 1 1\n\0x", 22);
    r.library["my group"] = "";
    r.code["life"] = {"new\n", "old"};
    const std::string packed = pack_rescue(r);
    Rescue back;
    CHECK(unpack_rescue(packed, back) && back.path == r.path && back.text == r.text && back.library == r.library);
    CHECK(back.code.size() == 1 && back.code["life"].text == "new\n" && back.code["life"].saved == "old");
    CHECK(!unpack_rescue("", back) && !unpack_rescue("(document)", back) && !unpack_rescue(packed.substr(0, packed.size() - 9), back));
    CHECK(!unpack_rescue("glider-recovery 1\ndocument 9 18446744073709551615\nx", back));
    CHECK(!unpack_rescue("glider-recovery 1\ncode 5 1\n../..x\n", back));  // not a name for the library

    // 2. An App that crashes. Destroying one without quitting leaves the same things behind as
    //    a crash does: a copy, and a lock that nobody holds.
    const std::string place = (fs::temp_directory_path() / ("glider-test-recovery-" + std::to_string(getpid()))).string();
    const std::string copies = place + "/copies", lib = place + "/library";
    fs::create_directories(lib);
    std::ofstream(lib + "/tally.scm") << "(out n number) (on-start (emit n 1))\n";
    auto folders = [&] {
        std::error_code ec;
        int n = 0;
        for (auto& e : fs::directory_iterator(copies, ec)) n += fs::exists(e.path());
        return n;
    };
    new_context();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1000, 700);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    double t = 0;
    // One frame, after letting `seconds` go by.
    auto frame = [&](App& app, double seconds = 1 / 60.0) {
        io.DeltaTime = 1 / 60.0f;
        ImGui::NewFrame();
        app.frame(t += seconds);
        ImGui::Render();
    };
    // Press a button in the recovery dialog. ImGui won't say where a button is, but it will say
    // which one the mouse is over, so sweep the mouse about until it's the one we want.
    auto press = [&](App& app, const char* label, int row) {
        for (int i = 0; i < 3; ++i) frame(app);
        ImGuiWindow* w = ImGui::FindWindowByName("Unsaved work");
        if (!w || !w->Active) return false;
        const ImGuiID id = row < 0 ? w->GetID(label) : ImHashStr(label, 0, ImHashData(&row, sizeof row, w->ID));
        for (float y = w->Pos.y; y < w->Pos.y + w->Size.y; y += 8)
            for (float x = w->Pos.x + 12; x < w->Pos.x + w->Size.x; x += 20) {
                io.AddMousePosEvent(x, y);
                frame(app);
                if (ImGui::GetCurrentContext()->HoveredId != id) continue;
                io.AddMouseButtonEvent(0, true);
                frame(app);
                io.AddMouseButtonEvent(0, false);
                frame(app);
                frame(app);
                return true;
            }
        return false;
    };
    const std::string file = place + "/work.glider";
    std::string image;
    {
        App app(lib);
        app.use_recovery(copies);
        frame(app);
        frame(app, 20);
        CHECK(folders() == 0);  // nothing to lose
        // Untitled, with an image, some code, and an edited library group.
        Group& p = *app.doc.root;
        auto* group = static_cast<GroupBox*>(p.add(app.doc.make_box("group")));
        CHECK(app.doc.save_to_library(p, *group, "shared"));
        put(*group->contents, "counter");
        app.doc.changed(*group->contents);
        image = app.doc.keep_image("a picture");
        auto* page = static_cast<NotebookBox*>(p.add(app.doc.make_box("notebook")));
        *page->setting("cells") = "((text \"![](" + image + ")\") (live \"(+ 1 2)\" \"\"))";
        page->restored();
        app.doc.changed(p);
        frame(app);
        CHECK(folders() == 0);  // not at once
        frame(app, 6);
        CHECK(folders() == 1);
        CHECK(Recovery(copies).find().empty());  // it's still in use, so nobody else may have it
        put(p, "slider");
        app.doc.changed(p);
        frame(app, 6);
    }
    CHECK(folders() == 1 && slurp(lib + "/shared.glider").find("counter") == std::string::npos);
    {
        App app(lib);
        app.use_recovery(copies);
        CHECK(press(app, "Recover", 0));
        CHECK(app.doc.root->boxes.size() == 3 && app.doc.dirty && app.doc.path.empty() && app.doc.error.empty());
        CHECK(app.doc.code_waiting());  // it mustn't run by itself
        CHECK(slurp(app.doc.find_file(image)) == "a picture");
        CHECK(folders() == 1 && Recovery(copies).find().empty());  // the old copy became ours
        // Saving writes everything where it belongs, and the copy goes.
        CHECK(app.doc.save(file) && slurp(place + "/" + image) == "a picture");
        CHECK(slurp(lib + "/shared.glider").find("counter") != std::string::npos);
        frame(app);
        CHECK(folders() == 0);
        // Now crash with changes to a document that does have a file.
        put(*app.doc.root, "button");
        app.doc.changed(*app.doc.root);
        frame(app);
        frame(app, 6);
        CHECK(folders() == 1);
    }
    const std::string before = slurp(file);
    {
        App app(lib);
        app.use_recovery(copies);
        CHECK(press(app, "Ask me next time", -1) && folders() == 1 && app.doc.root->boxes.empty());
    }
    {
        App app(lib);
        app.use_recovery(copies);
        CHECK(press(app, "Recover", 0) && app.doc.path == file && app.doc.root->boxes.size() == 4 && app.doc.dirty);
        CHECK(slurp(file) == before);
        // Undoing back to what was recovered is still unsaved.
        put(*app.doc.root, "slider");
        app.doc.changed(*app.doc.root);
        app.doc.checkpoint();
        CHECK(app.doc.undo() && app.doc.root->boxes.size() == 4 && app.doc.dirty);
        // Leaving on purpose, having been asked, leaves nothing behind.
        app.quit = true;
        frame(app);
        CHECK(folders() == 0);
    }

    // 3. Library code by itself: there's no document to bring back, so none is replaced.
    r = Rescue{};
    r.code["tally"] = {"(out n number) (on-start (emit n 2))\n", slurp(lib + "/tally.scm")};
    { Recovery other(copies); CHECK(other.keep(r, "")); }
    {
        App app(lib);
        CHECK(app.doc.open(file));
        app.use_recovery(copies);
        CHECK(press(app, "Recover", 0) && app.doc.path == file && !app.doc.dirty);
        app.request_quit();
        CHECK(!app.quit);  // the code is unsaved, so it asks
        frame(app);
    }
    CHECK(folders() == 1);

    // 4. Two at once. A copy that has been claimed can't be claimed again. Discard one.
    { Recovery other(copies); r.code["tally"].text = "another"; CHECK(other.keep(r, "")); }
    {
        auto found = Recovery(copies).find();
        CHECK(found.size() == 2);
        if (found.empty()) return;
        Recovery::Claim first(found[0]), second(found[0]);
        CHECK(first && !second);
        second.remove();
        CHECK(folders() == 2);
    }
    {
        App app(lib);
        app.use_recovery(copies);
        CHECK(press(app, "Discard", 0) && folders() == 1);
        CHECK(press(app, "Discard", 0) && folders() == 0);
    }
    ImGui::DestroyContext();
    fs::remove_all(place);
}

// Which cells does a change put out of date? In the listener's own terms: each pair is the
// position of a cell that depends on the first, and whether what it worked out may be wrong.
static void test_outdated() {
    Document d("library");
    auto affected = [](std::vector<const char*> texts) {
        SCM list = SCM_EOL;
        for (size_t i = texts.size(); i-- > 0;) list = scm_cons(to_scheme_text(texts[i]), list);
        SCM out = scm_call_2(listener_procedure("glider-affected"), list, scm_from_int(0));
        return from_scheme_text(scm_object_to_string(out, SCM_UNDEFINED));
    };
    const char* slider = "(define speed (slider 1 20))";
    CHECK(affected({slider, "(define tempo (* 2 speed))", "(+ tempo 1)", "(+ 1 1)"}) == "((1 . #t) (2 . #t))");
    // Through a procedure, which itself stays right.
    CHECK(affected({slider, "(define (twice) (* 2 speed))", "(twice)"}) == "((1 . #f) (2 . #t))");
    CHECK(affected({slider, "(define twice (lambda () (* 2 speed)))"}) == "((1 . #f))");
    // This one is worked out once, although it makes a procedure.
    CHECK(affected({slider, "(define twice (let ((s speed)) (lambda () s)))"}) == "((1 . #t))");
    // Several things in a cell: only those that use it count.
    CHECK(affected({slider, "(define (f) speed) (define k 3)"}) == "((1 . #f))");
    CHECK(affected({slider, "(define (f) speed) (define k (f))"}) == "((1 . #t))");
    // Defining the same name isn't using it. Nor do declarations go out of date.
    CHECK(affected({slider, "(define speed 3)"}) == "((1 . #f))");
    CHECK(affected({slider, "(on note (emit result (* speed note)))"}) == "((1 . #f))");
    CHECK(affected({"(+ 1 2)", "(+ 1 2)"}) == "()");

    // On a page: moving the slider marks a definition, and running it again clears that, but
    // now whatever used the definition is out of date instead.
    NotebookBox* page = put_notebook(d);
    double now = 0;
    auto run = [&](size_t i) {
        page->cells[i].wanted = page->fire = true;
        d.step(now += 0.1);
    };
    d.changed(*d.root);
    d.step(now);
    for (const char* code : {slider, "(define tempo (* 2 speed))", "(+ tempo 1)"}) {
        page->type(code);
        d.step(now += 0.1);
    }
    CHECK(!page->cells[1].outdated && !page->cells[2].outdated);
    page->cells[0].positions = {9};
    run(0);
    CHECK(page->cells[1].outdated && page->cells[2].outdated && page->cells[2].entry.result == "3");
    run(1);
    CHECK(!page->cells[1].outdated && page->cells[2].outdated);
    run(2);
    CHECK(!page->cells[2].outdated && page->cells[2].entry.result == "19");
}

static void test_noise() {
    Document d("library");
    auto run = [&](const char* line) {
        Entry e = d.evaluate(*d.root, line);
        if (!e.error.empty()) std::printf("%s\n", e.error.c_str());
        return e.result;
    };
    CHECK(run("(= (noise 1.3 2.7) (noise 1.3 2.7) (noise 1.3 2.7 0))") == "#t");
    CHECK(run("(list (noise 3 -4) (noise 0 0 5))") == "(0.5 0.5)");
    CHECK(run("(define many (map (lambda (i) (noise (* i 0.37) (* i -0.73) (* i 0.11))) (iota 5000))) (every (lambda (n) (<= 0 n 1)) many)") == "#t");
    CHECK(run("(and (< (apply min many) 0.2) (> (apply max many) 0.8) (< 0.45 (/ (apply + many) 5000) 0.55))") == "#t");
    // Smooth, including across the lines of the graph paper, below 0, and in every direction.
    CHECK(run("(every (lambda (i) (let ((x (* i 0.01))) (every (lambda (f) (< (abs (- (f x) (f (+ x 0.01)))) 0.03))"
              " (list (lambda (x) (noise x 0.4 0.6)) (lambda (y) (noise 0.4 y 0.6)) (lambda (z) (noise 0.4 0.6 z))))))"
              " (iota 1000 -500))") == "#t");
}

static void test_panel() {
    Document d("library");
    double now = 0;
    auto run = [&](const char* line) {
        Entry e = d.evaluate(*d.root, line);
        d.step(now += 0.1);
        return e;
    };
    d.step(0);
    // Build a group by typing.
    CHECK(run("(define c (add-box 'clock)) c").result == "clock-1");
    CHECK(run("(connect c (add-box 'life))").error.empty());
    CHECK(d.root->boxes.size() == 2 && d.root->wires.size() == 1);
    CHECK(run("(boxes)").result == "(clock-1 life-1)");
    CHECK(run("(wires)").result == "((clock-1 bang life-1 go))");
    CHECK(run("(set 'life-1 'size 8)").error.empty());
    CHECK(run("(grid-width (value 'life-1 'cells))").result == "8");
    CHECK(run("(value 'life-1 'size)").result == "8");
    CHECK(run("(move 'life-1 300 200)").error.empty() && d.root->find_named("life-1")->x == 300);

    // One line is one undo step, however much it does.
    size_t boxes = d.root->boxes.size();
    CHECK(run("(for-each (lambda (i) (connect c (add-box 'counter))) (iota 5))").error.empty());
    CHECK(d.root->boxes.size() == boxes + 5 && d.root->find_named("counter-5"));
    CHECK(d.undo() && d.root->boxes.size() == boxes && d.root->wires.size() == 1);
    CHECK(d.redo() && d.root->boxes.size() == boxes + 5);

    // If any part of a line fails, none of it happens.
    std::string before = d.to_text(*d.root);
    for (const char* bad : {"(add-box 'view) (connect 'clock-1 'nobody)", "(add-box 'view) (car 5)", "(remove-box c) (set 'life-1 'size \"big\")",
                            "(rename c 'fred) (add-box 'nonsense)", "(rename 'life-1 'clock-1)", "(rename 'life-1 'a/b)", "(connect 'life-1 c)",
                            "(connect 'life-1 'cells 'counter-1 'nothing)", "(set 'life-1 'nothing 1)", "(set 'life-1 'size 'x)",
                            "(disconnect 'life-1 'counter-1)", "(send 'life-1 'nothing 5)", "(boxes 'life-1)", "(value 'nobody)", "(remove-box 5)"}) {
        Entry e = run(bad);
        if (e.error.empty() || d.to_text(*d.root) != before) std::printf("line should have failed cleanly: %s\n", bad);
        CHECK(!e.error.empty() && d.to_text(*d.root) == before);
    }
    CHECK(has(run("(connect 'life-1 'counter-1 'nothing)").error, "it has count, reset"));

    // Sending, renaming, removing.
    CHECK(run("(define v (add-box 'view)) (send v 'show '(1 2))").error.empty());
    d.step(now += 0.1);
    CHECK(d.root->find_named("view-1")->input(0) && d.root->find_named("view-1")->input(0)->list());
    CHECK(run("(rename 'life-1 'garden) (set 'garden 'size 9)").error.empty() && d.root->find_named("garden")->num("size") == 9);
    CHECK(run("(remove-box 'garden)").error.empty() && !d.root->find_named("garden") && d.root->find_named("clock-1"));

    // Inside a group.
    GroupBox* gb = make_doubler(*d.root);
    d.changed(*d.root);
    CHECK(run(("(boxes '" + gb->name + ")").c_str()).result == "(in-1 param-1 add-1 out-1)");
    CHECK(run(("(set '" + gb->name + "/param-1 'default 5)").c_str()).error.empty());
    CHECK(gb->contents->find_named("param-1")->num("default") == 5);

    // Explaining things.
    auto says = [&](const char* line, const char* words) {
        Entry e = run(line);
        bool ok = e.error.empty() && has(e.result, words);
        if (!ok) std::printf("%s said: %s%s\n", line, e.result.c_str(), e.error.c_str());
        CHECK(ok);
    };
    says("(describe 'clock-1)", "now bang");
    says("(describe 'clock)", "exact timing");
    says("(describe 'life)", "one generation");
    says("(describe 'emit)", "(emit output [value])");
    says("(describe emit)", "(emit output [value])");
    says("(describe 'filter-map)", "PROC");
    says("(describe 'hash-set!)", "Find the entry");
    says("(define (sq x) \"Squares it.\" (* x x)) (describe 'sq)", "Squares it.");
    says("(describe 42)", "42");
    says("(apropos \"grid\")", "scan");
    says("(apropos \"grid\")", "neighbours");
    says("(apropos \"xyzzy\")", "nothing mentions");
    says("(source 'scan)", "(doc \"");
    says("(help)", "apropos");
    CHECK(has(run("(source 'clock)").error, "boxes.cpp"));
    CHECK(has(run("(describe 'xyzzy)").error, "apropos"));
    CHECK(!run("(source '../secret)").error.empty());
    for (auto& t : box_types()) says(("(describe '" + t + ")").c_str(), t.c_str());
    for (auto& t : d.script_names()) says(("(describe '" + t + ")").c_str(), "from ");

    // Looking inside things C++ doesn't understand.
    Entry h = run("(let ((h (make-hash-table))) (hash-set! h 'a (make-grid 2 2)) h)");
    CHECK(h.value && h.value->thing());
    SCM parts = scm_call_1(listener_procedure("glider-inspect"), (*h.value->thing())->it.get());
    CHECK(scm_is_pair(parts) && from_scheme(scm_cdar(parts)).grid());
}

// Drive the real interface with a pretend mouse.
// We draw Scheme's letters ourselves, on top of a field where ImGui's are invisible. If the
// two disagree about where a letter goes, the cursor appears in the wrong place. So draw
// the same words both ways and compare the corners of every letter.
// Fonts that share a sentence must have letters as tall as each other, on the same line.
static void test_fonts_match() {
    new_context();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = ImVec2(800, 600);
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    load_fonts();
    ImGui::NewFrame();
    for (float size : {11.0f, 13.0f, 14.0f, 16.0f, 18.0f, 20.0f, 23.0f, 28.0f, 40.0f}) {
        const ImFontGlyph x = *fonts().sans->GetFontBaked(size)->FindGlyph('x');
        for (ImFont* font : {fonts().italic, fonts().bold, fonts().mono}) {
            // The same baseline, and the top of the x within a pixel. (Not the bottom: an italic x
            // has curly feet, which dip a little below the line.)
            ImFontBaked* baked = font->GetFontBaked(size);
            CHECK(baked->Ascent == fonts().sans->GetFontBaked(size)->Ascent);
            CHECK(std::fabs(baked->FindGlyph('x')->Y0 - x.Y0) <= 1);
        }
    }
    ImGui::EndFrame();
    ImGui::DestroyContext();
    fonts() = {};
}

static void test_letters_line_up() {
    new_context();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800, 600);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    auto ignore = [](ImGuiInputTextCallbackData*) { return 0; };
    std::string text = "plain words that go on for long enough to need wrapping\n  indented\n\nand a few more to finish";
    for (float width : {120.0f, 163.0f, 240.0f, 700.0f}) {
        std::vector<ImVec2> corners[2];
        for (int scheme = 0; scheme < 2; ++scheme)
            for (int i = 0; i < 3; ++i) {  // sizes take a frame to settle
                io.DeltaTime = 1 / 60.0f;
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(800, 600));
                ImGui::Begin("letters");
                ImDrawList* ours = ImGui::GetWindowDrawList();
                const int before = ours->VtxBuffer.Size;
                ImGui::PushFont(fonts().mono, 0);  // the same one both times
                float height = field_height(text, width, scheme);
                edit_field("##field", text, width, 1000, scheme, ignore, nullptr);
                ImGui::PopFont();
                ImGuiWindow* field = ImGui::GetCurrentWindow()->DC.ChildWindows.back();
                CHECK(std::fabs(field->ContentSize.y - height) < 2 || i < 2);  // exactly tall enough
                ImDrawList* list = scheme ? ours : field->DrawList;
                corners[scheme].clear();
                for (int k = scheme ? before : 0; k < list->VtxBuffer.Size; ++k) corners[scheme].push_back(list->VtxBuffer[k].pos);
                ImGui::End();
                ImGui::Render();
            }
        // Four corners for every letter that isn't blank. Our list begins with the field's
        // background as well, so compare from the end.
        const size_t count = 4 * std::count_if(text.begin(), text.end(), [](char c) { return c != ' ' && c != '\n'; });
        CHECK(corners[0].size() == count && corners[1].size() >= count);
        float worst = 0;
        for (size_t k = 1; k <= std::min({count, corners[0].size(), corners[1].size()}); ++k) {
            ImVec2 a = corners[0][corners[0].size() - k], b = corners[1][corners[1].size() - k];
            worst = std::max({worst, std::fabs(a.x - b.x), std::fabs(a.y - b.y)});
        }
        CHECK(worst <= 1);  // a pixel, for rounding
    }
    ImGui::DestroyContext();
}

// Drawings, as values.
static void test_drawing() {
    Document d("library");
    Group& p = *d.root;
    auto run = [&](const std::string& code) { return d.evaluate(p, code); };
    // The shapes that some commands record.
    auto shapes = [&](const std::string& commands) {
        Entry e = run("(draw (lambda (w h) " + commands + "))");
        if (!e.error.empty()) std::printf("  %s\n", e.error.c_str());
        return e.value && e.value->drawing() ? (*e.value->drawing())->shapes : std::vector<Shape>();
    };
    // Where a shape's first point goes, after its transform.
    auto lands = [](const Shape& s, float x, float y) {
        const float* m = s.matrix;
        return std::hypot(m[0] * s.n[0] + m[2] * s.n[1] + m[4] - x, m[1] * s.n[0] + m[3] * s.n[1] + m[5] - y) < 1e-3f;
    };

    // 1. The result is a drawing, and says so.
    Entry e = run("(draw 120 80 (lambda (w h) (line 0 0 w h) (circle 10 10 10)))");
    CHECK(e.error.empty() && e.value && e.value->drawing());
    CHECK(e.result == "#<drawing 120x80, 2 shapes>");
    CHECK((*e.value->drawing())->width == 120 && (*e.value->drawing())->shapes[0].n[3] == 80);

    // 2. Transforms work inside one another, and push and pop put everything back.
    auto s = shapes("(translate 10 20) (push) (rotate (deg 90)) (scale 2) (fill ink) (point 5 0) (pop) (point 5 0)"
                    "(scale 2 -1) (point 5 3) (reset-matrix) (point 5 0)");
    CHECK(s.size() == 4 && lands(s[0], 10, 30) && lands(s[1], 15, 20) && lands(s[2], 20, 17) && lands(s[3], 5, 0));
    CHECK(s.size() == 4 && s[0].fill == 1 && s[1].fill == 0);

    // 3. Points can be numbers, lists, pairs or vectors.
    s = shapes("(line 1 2 3 4) (line '(1 2) '(3 4)) (line '(1 . 2) #(3 4)) (polyline '((1 2) (3 . 4)))"
               "(begin-shape) (vertex 1 2) (vertex '(3 4)) (end-shape)");
    CHECK(s.size() == 5);
    for (const Shape& one : s) CHECK((one.kind == Shape::Line && one.n == std::vector<float>{1, 2, 3, 4}));

    // 4. Colours.
    s = shapes("(fill 1 0 0) (stroke (hsv 1/3 1 1)) (point 0 0) (fill (rgb 0 0 1 0.5)) (point 0 0) (fill (hsv 7.5 1 1)) (no-stroke) (point 0 0)");
    CHECK(s.size() == 3 && s[0].fill == 0x1FF0000FFLL && s[0].stroke == 0x100FF00FFLL);
    CHECK(s.size() == 3 && s[1].fill == 0x10000FF80LL && s[2].fill == 0x100FFFFFFLL && s[2].stroke == 0);

    // 5. A curve passes through its points: every sixth number starts one.
    s = shapes("(curve '((0 0) (10 20) (30 5))) (curve '((0 0) (10 20) (30 5)) #t)");
    CHECK(s.size() == 2 && s[0].n.size() == 14 && s[0].n[6] == 10 && s[0].n[7] == 20 && s[0].n[12] == 30);
    CHECK(s.size() == 2 && s[1].kind == Shape::ClosedCurve && s[1].n.size() == 20 && s[1].n[18] == 0);

    // 6. One drawing inside another moves with it, and leaves the outer pen alone.
    s = shapes("(define little (draw 10 10 (lambda (w h) (translate 1 1) (fill grey) (point 0 0))))"
               "(translate 100 0) (scale 2) (stamp little 5 5) (point 0 0)");
    CHECK(s.size() == 2 && lands(s[0], 112, 12) && s[0].fill == 2 && lands(s[1], 100, 0) && s[1].fill == 0);

    // 7. Mistakes say what to do about them.
    CHECK(has(run("(circle 10 10 10)").error, "(draw (lambda (w h) (circle"));
    CHECK(has(run("(rotate 1)").error, "to draw on"));
    CHECK(has(run("(draw (lambda (w h) (circle 1 2)))").error, "(circle x y radius)"));
    CHECK(has(run("(draw (lambda (w h) (pop)))").error, "no push"));
    CHECK(has(run("(draw (lambda (w h) (fill 7)))").error, "needs a colour"));
    CHECK(has(run("(draw (lambda (w h) (begin-shape)))").error, "end-shape"));
    CHECK(has(run("(draw 5)").error, "lambda"));
    CHECK(has(run("(draw (lambda (w h) (let loop () (point 0 0) (loop))))").error, "200000"));
    CHECK(has(run("(circle 1 1 1)").error, "to draw on"));  // none of those left a pen behind

    // 8. Down a wire, through a Scheme box, and into a view.
    NotebookBox* n = put_notebook(d);
    Box* k = p.add(d.make_box("kaleidoscope"));
    Box* v = put(p, "view");
    CHECK(p.connect({n->id, 0, k->id, port_key("picture")}));
    CHECK(p.connect({k->id, port_key("pattern"), v->id, 0}));
    d.changed(p);
    d.step(0);
    n->type("(draw (lambda (w h) (point 10 0) (line 0 0 5 5)))");
    for (int i = 1; i < 4; ++i) d.step(i * 0.1);
    const Value* shown = v->input(0);
    CHECK(shown && shown->drawing() && (*shown->drawing())->shapes.size() == 12);  // six copies of two
    if (shown && shown->drawing()) CHECK(lands((*shown->drawing())->shapes[0], 160, 150));
    // Or sent explicitly.
    n->type("(emit out (draw 50 60 (lambda (w h) (stamp (draw (lambda (w h) (point 1 1)))))))");
    for (int i = 4; i < 7; ++i) d.step(i * 0.1);
    CHECK(v->input(0)->drawing() && (*v->input(0)->drawing())->shapes.size() == 6);

    // As SVG.
    std::filesystem::create_directories("build/svg");
    std::filesystem::remove("build/svg/a.svg");
    CHECK(has(run("(drawing->svg (draw 30 20 (lambda (w h) (translate 1 2) (line 0 0 3.25 4))))").result,
              "viewBox=\\\"0 0 30 20\\\""));
    e = run("(save-svg (draw 30 20 (lambda (w h) (translate 1 2) (scale 2) (line 0 0 3.25 4) (fill 1 0 0 0.5) (no-stroke)"
            "(rect 0 0 5 5) (text \"a<b&c\" 1 1) (circle 0 0 (/ 1. 0.)) (draw-grid (make-grid 2 2 1) 0 0 4 4)"
            "(polyline '((1 1))) (scale 0) (circle 1 1 1))) \"build/svg/a\")");
    CHECK(e.result == "\"build/svg/a.svg\"");
    std::string svg = slurp("build/svg/a.svg");
    CHECK(has(svg, "<path d=\"M 1 2 L 7.5 10\" fill=\"none\" stroke=\"#111111\" stroke-width=\"2\"/>"));
    CHECK(has(svg, "<path d=\"M 1 2 L 11 2 L 11 12 L 1 12 Z\" fill=\"#ff0000\" fill-opacity=\"0.502\"/>"));
    CHECK(has(svg, ">a&lt;b&amp;c</text>") && !has(svg, "inf") && !has(svg, "nan"));
    CHECK(std::count(svg.begin(), svg.end(), '\n') == 6);  // the three that make no sense are left out
    CHECK(has(run("(save-svg 5 \"build/svg/a.svg\")").error, "drawing") && slurp("build/svg/a.svg") == svg);
    CHECK(!run("(save-svg (draw (lambda (w h) 1)) \"/no/such/place/a.svg\")").error.empty());
    CHECK(has(run("(save-svg (value 'view-1) \"build/svg/view.svg\")").result, "view.svg"));
    CHECK(std::count(svg.begin(), svg.end(), 'Z') >= 3);

    // 9. Painting. Nothing may upset ImGui, however silly.
    new_context();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(900, 900);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    // Paint it, and return the area it covered, not counting edges softened by a pixel.
    auto paint = [&](const std::string& commands, float zoom = 1) {
        ImVec4 box(1e9f, 1e9f, -1e9f, -1e9f);
        Entry e = run("(draw (lambda (w h) " + commands + "))");
        CHECK(e.error.empty());
        for (int i = 0; i < 2 && e.value; ++i) {
            io.DeltaTime = 1 / 60.0f;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(900, 900));
            ImGui::Begin("drawing", nullptr, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoTitleBar);
            ImDrawList* list = ImGui::GetWindowDrawList();
            int first = list->VtxBuffer.Size;
            paint_drawing(**e.value->drawing(), ImVec2(100, 100), zoom);
            box = ImVec4(1e9f, 1e9f, -1e9f, -1e9f);
            for (int k = first; k < list->VtxBuffer.Size; ++k) {
                ImVec2 c = list->VtxBuffer[k].pos;
                CHECK(std::isfinite(c.x) && std::isfinite(c.y));
                box = ImVec4(std::min(box.x, c.x), std::min(box.y, c.y), std::max(box.z, c.x), std::max(box.w, c.y));
            }
            ImGui::End();
            ImGui::Render();
        }
        return box;
    };
    auto covers = [](ImVec4 b, float x, float y, float x2, float y2) {
        bool good = std::fabs(b.x - x) < 2.1f && std::fabs(b.y - y) < 2.1f && std::fabs(b.z - x2) < 2.1f && std::fabs(b.w - y2) < 2.1f;
        if (!good) std::printf("  covered %g %g to %g %g\n", b.x, b.y, b.z, b.w);
        return good;
    };
    CHECK(covers(paint("(fill ink) (circle 50 60 20)"), 130, 140, 170, 180));
    CHECK(covers(paint("(fill ink) (circle 50 60 20)", 2), 160, 180, 240, 260));
    CHECK(covers(paint("(fill ink) (ellipse 50 50 30 10)"), 120, 140, 180, 160));
    CHECK(covers(paint("(translate 50 50) (rotate (deg 90)) (rect 0 0 40 10)"), 140, 150, 150, 190));
    CHECK(covers(paint("(scale -1 1) (fill ink) (rect -40 10 20 30)"), 120, 110, 140, 140));
    CHECK(covers(paint("(rounded-rect 10 10 80 40 15)"), 110, 110, 190, 150));
    CHECK(covers(paint("(regular-polygon 50 50 20 4)"), 130, 130, 170, 170));
    CHECK(covers(paint("(arc 50 50 20 0 (deg 90))"), 150, 150, 170, 170));
    CHECK(covers(paint("(curve '((10 10) (20 20) (30 30)))"), 110, 110, 130, 130));
    CHECK(covers(paint("(draw-grid (make-grid 4 4 1) 20 30 40 40)"), 120, 130, 160, 170));
    CHECK(covers(paint("(background paper)"), 100, 100, 300, 300));
    // Text turned on its side runs downwards, and `right` ends where it's told to.
    ImVec4 across = paint("(text \"glider\" 100 100)"), down = paint("(translate 100 100) (rotate (deg 90)) (text \"glider\" 0 0)");
    CHECK(across.z - across.x > across.w - across.y && down.w - down.y > down.z - down.x);
    CHECK(paint("(text-align 'right) (text \"glider\" 100 100)").z <= 201);
    // Silly things.
    paint("(circle 0 0 0) (circle 5 5 -5) (rect 9 9 -5 -5) (polygon '()) (polyline '((1 1))) (polygon '((1 1) (1 1) (1 1))) (curve '())"
          "(scale 0) (circle 1 1 1) (text \"x\" 1 1)");
    paint("(fill ink) (circle (/ 1. 0.) 0 5) (circle 0 0 1e30) (line 0 0 (sqrt 1e300) 5) (translate (- (/ 0. 0.)) 0) (circle 5 5 5)");
    paint("(fill ink) (stroke-weight 9) (polygon '((0 0) (50 50) (0 50) (50 0))) (stroke-weight -3) (line 0 0 9 9) (text \"\" 0 0) (text \"a\\nb\" 0 0 1000)");
    paint("(fill ink) (let ((many (map (lambda (i) (list (* 90 (cos (* i 0.01))) (* 90 (sin (* i 0.013))))) (iota 30000)))) (polyline many) (polygon many))");
    paint("(do ((i 0 (+ i 1))) ((= i 20000)) (line 0 i i 0))");
    ImGui::DestroyContext();
}

// ----------------------------------------------------------------- sound ---
// No speakers: we pretend the time, ask the engine for sound, and look at the numbers.
static double pretend_time = 1000;

struct Studio {
    Document d;
    Group& p = *d.root;
    std::vector<float> left, right;
    explicit Studio(const std::string& library = "library") : d(library) { audio().clock = [] { return pretend_time; }; }
    ~Studio() {  // let everything fade, so that the next test starts in silence
        d.clear();
        play(0.3);
    }
    Box* add(const char* type, std::vector<std::pair<const char*, Value>> settings = {}) {
        Box* b = p.add(d.make_box(type));
        for (auto& s : settings) *b->setting(s.first) = s.second;
        d.changed(p);
        return b;
    }
    bool wire(Box* a, int out, Box* b, int in) {
        bool ok = p.connect({a->id, a->outputs[out].key, b->id, b->inputs[in].key});
        d.changed(p);
        return ok;
    }
    // Run for a while, just as the real program does: a frame, then some sound.
    void play(double seconds) {
        left.clear();
        right.clear();
        for (int i = 0; i < std::lround(seconds * 60); ++i) {
            float block[1600];
            d.step(pretend_time);
            audio().asked_for(800);
            audio().render(block, 800);
            pretend_time += 1 / 60.0;
            for (int k = 0; k < 800; ++k) {
                left.push_back(block[2 * k]);
                right.push_back(block[2 * k + 1]);
            }
        }
    }
    float peak() const {
        float most = 0;
        for (float x : left) most = std::max(most, std::fabs(x));
        return most;
    }
    float jump() const {  // the largest step between neighbours: a click is a big one
        float most = 0;
        for (size_t i = 1; i < left.size(); ++i) most = std::max(most, std::fabs(left[i] - left[i - 1]));
        return most;
    }
    // How strong is this pitch? Multiply by a wave of that pitch and add it all up: only
    // the part of the sound that keeps in step with it survives.
    double strength(double hz, size_t from = 0) const {
        double a = 0, b = 0;
        for (size_t i = from; i < left.size(); ++i) {
            double w = 0.5 - 0.5 * std::cos(2 * M_PI * (i - from) / (left.size() - from));  // fade the ends
            a += w * left[i] * std::cos(2 * M_PI * hz * i / 48000);
            b += w * left[i] * std::sin(2 * M_PI * hz * i / 48000);
        }
        return 4 * std::hypot(a, b) / (left.size() - from);
    }
};

static void test_sound_engine() {
    // 1. A tone of the right pitch, on both sides, that begins and ends without a click.
    {
        Studio s;
        Box* osc = s.add("osc", {{"freq", 440.0}});
        Box* speaker = s.add("speaker", {{"volume", 0.5}});
        CHECK(s.wire(osc, 0, speaker, 0));
        s.play(0.2);
        CHECK(s.peak() > 0.3 && s.jump() < 0.04 && s.left == s.right);
        s.play(0.5);
        CHECK(s.strength(440) > 0.3 && s.strength(450) < 0.01 && s.strength(880) < 0.02);

        // A number turns the knob, and the box shows it.
        Box* number = s.add("number", {{"value", 660.0}});
        CHECK(s.wire(number, 0, osc, 0));
        s.play(0.2);
        CHECK(s.jump() < 0.06 && osc->num("freq") == 660);
        s.play(0.5);
        CHECK(s.strength(660) > 0.3 && s.strength(440) < 0.01);

        // So does changing the setting.
        *osc->setting("freq") = 330.0;
        osc->fire = true;
        s.play(0.2);
        s.play(0.5);
        CHECK(s.strength(330) > 0.3);

        // Unplug it, and plug it straight back in, before it has finished fading.
        Wire w{osc->id, 0, speaker->id, 0};
        s.p.disconnect(w);
        s.d.changed(s.p);
        float some[400];
        s.d.step(pretend_time);
        audio().render(some, 200);
        s.p.connect(w);
        s.d.changed(s.p);
        s.play(0.2);
        CHECK(s.jump() < 0.04 && s.peak() > 0.3);

        // Delete the oscillator. Its unit must survive the fade, and then be let go.
        std::weak_ptr<Unit> unit = osc->unit;
        s.p.remove(osc->id);
        s.d.changed(s.p);
        s.play(0.1);
        CHECK(s.jump() < 0.04 && !unit.expired());
        s.play(2);
        CHECK(s.peak() < 0.001 && unit.expired());
    }
    // 2. Exact timing. The clock ticks every tenth of a second, which isn't a whole number
    //    of screen refreshes, yet the drum must land on every 4800th sample.
    {
        Studio s;
        Box* clock = s.add("clock", {{"seconds", 0.1}});
        Box* hat = s.add("hihat", {{"decay", 0.0}});
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(clock, 0, hat, 0);
        s.wire(hat, 0, speaker, 0);
        s.play(1.5);
        std::vector<int> hits;
        for (int i = 1; i < (int)s.left.size(); ++i)
            if (std::fabs(s.left[i]) > 0.02 && (hits.empty() || i - hits.back() > 2400)) hits.push_back(i);
        CHECK(hits.size() >= 13);
        for (size_t i = 1; i < hits.size(); ++i) CHECK(std::abs(hits[i] - hits[i - 1] - 4800) <= 3);
        // It begins `delay` later, and one screen refresh can pass before the clock is first asked.
        CHECK(!hits.empty() && std::abs(hits[0] - audio().delay() * 48000) < 900);
    }
    // But pressing a button is heard in the very next block of sound.
    {
        Studio s;
        Box* button = s.add("button");
        Box* hat = s.add("hihat", {{"decay", 0.0}});
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(button, 0, hat, 0);
        s.wire(hat, 0, speaker, 0);
        s.play(0.5);
        button->fire = true;
        s.play(0.1);
        size_t first = 0;
        while (first < s.left.size() && std::fabs(s.left[first]) < 0.02) ++first;
        CHECK(first < 240);  // 5 ms
    }
    // 3. A signal is added to a knob, except for gain, where it multiplies.
    {
        Studio s;
        Box* wobble = s.add("osc", {{"freq", 5.0}});
        Box* depth = s.add("gain", {{"gain", 100.0}});
        Box* osc = s.add("osc", {{"freq", 1000.0}});
        Box* speaker = s.add("speaker", {{"volume", 0.5}});
        s.wire(wobble, 0, depth, 0);
        s.wire(depth, 0, osc, 0);
        s.wire(osc, 0, speaker, 0);
        s.play(0.2);
        s.play(1);
        // Vibrato spreads the tone over neighbours that are 5 Hz apart.
        CHECK(s.strength(1000) < 0.15 && s.strength(1090) > 0.03 && s.strength(910) > 0.03 && s.strength(1300) < 0.002);
    }
    {
        Studio s;
        Box* osc = s.add("osc");
        Box* gain = s.add("gain", {{"gain", 0.5}});
        Box* env = s.add("envelope", {{"attack", 0.01}, {"decay", 0.05}, {"sustain", 0.5}, {"release", 0.05}});
        Box* key = s.add("number", {{"value", 0.0}});
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(osc, 0, gain, 0);
        s.wire(gain, 0, speaker, 0);
        s.play(0.2);
        s.play(0.1);
        CHECK(std::fabs(s.peak() - 0.4) < 0.03);  // unplugged, it's only the knob
        s.wire(env, 0, gain, 1);
        s.wire(key, 0, env, 0);
        s.play(0.2);
        CHECK(s.jump() < 0.03);
        s.play(0.1);
        CHECK(s.peak() < 0.001);                  // closed
        *key->setting("value") = 1.0;
        key->fire = true;
        s.play(0.3);
        CHECK(s.peak() > 0.3 && s.jump() < 0.03);
        s.play(0.1);
        CHECK(std::fabs(s.peak() - 0.2) < 0.03);  // sustaining, at half
        *key->setting("value") = 0.0;
        key->fire = true;
        s.play(0.3);
        s.play(0.1);
        CHECK(s.peak() < 0.001);                  // let go
        Box* button = s.add("button");
        s.wire(button, 0, env, 0);
        button->fire = true;
        s.play(0.3);
        CHECK(s.peak() > 0.3 && std::fabs(s.left.back()) < 0.001);  // a tap, and it's over
    }
    // 4. Loops, and signals that have gone mad.
    {
        Studio s;
        Box* kick = s.add("kick");
        Box* clock = s.add("clock", {{"seconds", 0.2}});
        Box* mix = s.add("mix");
        Box* gain = s.add("gain", {{"gain", 0.9}});
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(clock, 0, kick, 0);
        s.wire(kick, 0, mix, 0);
        s.wire(mix, 0, gain, 0);
        s.wire(gain, 0, mix, 1);  // round again
        s.wire(mix, 0, speaker, 0);
        s.play(0.5);
        CHECK(s.peak() > 0.05 && s.peak() < 1);
        *gain->setting("gain") = 20000.0;
        gain->fire = true;
        s.play(1);
        CHECK(s.peak() <= 1);
        for (float x : s.left) CHECK(std::isfinite(x));
        *gain->setting("gain") = 0.0;
        gain->fire = true;
        s.play(3);
        s.play(0.5);
        CHECK(s.peak() > 0.05 && s.peak() < 0.9);  // recovered
        // A box plugged into itself.
        Box* itself = s.add("gain", {{"gain", 0.5}});
        CHECK(s.wire(itself, 0, itself, 0));
        s.play(0.1);
    }
    // 5. Which wires are allowed, and groups with sound going through them.
    {
        Studio s;
        Box* osc = s.add("osc", {{"freq", 300.0}});
        Box* view = s.add("view");
        Box* note = s.add("notebook");
        Box* speaker = s.add("speaker", {{"volume", 0.5}});
        CHECK(!s.wire(osc, 0, view, 0) && !s.wire(osc, 0, note, 0) && s.wire(note, 0, osc, 0));
        Box* noise = s.add("noise");
        CHECK(!s.wire(noise, 0, speaker, 0));
        auto* gb = static_cast<GroupBox*>(s.add("group"));
        Group& in = *gb->contents;
        Box* a = put(in, "in");
        Box* g = put(in, "gain");
        Box* z = put(in, "out");
        CHECK(in.connect({a->id, 0, g->id, 0}) && in.connect({g->id, 0, z->id, 0}));
        s.d.changed(in);
        CHECK(s.wire(osc, 0, gb, 0) && s.wire(gb, 0, speaker, 0));
        CHECK(carries_signal(s.p, s.p.wires.back()) && carries_signal(in, in.wires[0]));
        CHECK(!carries_signal(s.p, s.p.wires[0]));
        s.play(0.2);
        s.play(0.3);
        CHECK(s.strength(300) > 0.3);
        // Saved and opened again, it sounds the same.
        std::string file = "build/sound.glider";
        CHECK(s.d.save(file));
        CHECK(s.d.open(file) && s.d.error.empty() && s.d.root->wires.size() == 3);
        s.play(0.2);
        s.play(0.3);
        CHECK(s.strength(300) > 0.3);
    }
    // 6. Beeps come through the same engine.
    {
        Studio s;
        s.play(0.1);
        audio().beep({69, 1, 0.5, 0, true});
        s.play(0.5);
        CHECK(s.strength(440, 4800) > 0.05);
    }
    // 7. Thousands of messages, with nobody listening, do no harm.
    {
        Studio s;
        Box* osc = s.add("osc");
        s.d.step(pretend_time);
        for (int i = 0; i < 20000; ++i) audio().turn(*osc->unit, 0, i, {0, true});
        s.play(0.1);
    }
}

// Sounds described in Scheme, and the synth box that plays them.
static void test_synth() {
    auto stereo_synth = [](Studio& s) {
        Box* synth = s.add("play");
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(synth, 0, speaker, 0);
        s.wire(synth, 1, speaker, 1);
        return synth;
    };
    // 1. Smooth changes. Parts that are still there carry on, and only the knobs turn.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        Box* synth = stereo_synth(s);
        s.wire(page, 0, synth, 0);
        auto units = [&] {
            std::vector<UnitPtr> all;
            std::vector<Connection> wires;
            synth->inner_sounds(all, wires);
            return all;
        };
        s.play(0.1);
        page->type("(filter~ (*~ 0.5 (osc~ 300)) 5000)");
        s.play(0.2);
        CHECK(page->cells[0].entry.error.empty() && s.jump() < 0.05);
        s.play(0.5);
        CHECK(s.strength(300) > 0.3 && s.left == s.right);
        const auto before = units();
        page->type("(filter~ (*~ 0.5 (osc~ 400)) 5000)");
        s.play(0.2);
        CHECK(units() == before && s.jump() < 0.05);  // the very same parts
        s.play(0.5);
        CHECK(s.strength(400) > 0.3 && s.strength(300) < 0.01);
        // A part added in front. That fades across.
        page->type("(clip~ (filter~ (*~ 0.5 (osc~ 400)) 5000))");
        s.play(0.2);
        CHECK(s.jump() < 0.08 && units().size() == 5);
        s.play(0.5);
        CHECK(s.strength(400) > 0.25);
        // Things that aren't sounds are ignored, and mistakes leave the sound as it was.
        page->type("5");
        page->type("(osc~ 100 #:shape 'wobbly)");
        s.play(0.3);
        CHECK(s.strength(400) > 0.25 && units().size() == 5);
        // Stereo.
        page->type("(stereo~ (*~ 0.5 (osc~ 300)) (*~ 0.5 (osc~ 500)))");
        s.play(0.2);
        s.play(0.5);
        CHECK(s.strength(300) > 0.3 && s.strength(500) < 0.01);
        s.left = s.right;
        CHECK(s.strength(500) > 0.3 && s.strength(300) < 0.01);
        page->type("(pan~ (osc~ 300) -1)");
        s.play(0.2);
        s.play(0.2);
        CHECK(s.peak() > 0.5);
        s.left = s.right;
        CHECK(s.peak() < 0.001);
        // One sound used twice is one part, even when added to itself.
        page->type("(let ((a (*~ 0.2 (osc~ 300)))) (+~ a a 0))");
        s.play(0.2);
        s.play(0.5);
        CHECK(std::fabs(s.strength(300) - 0.32) < 0.05);
    }
    // Other live cells on the page, before it or after, don't get in the sound's way.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        s.wire(page, 0, stereo_synth(s), 0);
        s.play(0.1);
        page->type("(define hz (slider 100 1000 300))");
        for (const char* text : {"(* hz 2)", "(*~ 0.5 (osc~ hz))", "(* hz 3)"}) {
            page->type(text);
            for (Cell& c : page->cells) c.entry.live = c.entry.source == text || c.entry.live;
        }
        s.d.changed(s.p);
        page->cells[0].positions = {500};
        page->cells[0].wanted = page->fire = true;
        s.play(0.3);
        s.play(0.5);
        CHECK(s.strength(500) > 0.3);
    }
    // 2. Notes.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        Box* synth = stereo_synth(s);
        Box* key = s.add("number", {{"value", 0.0}});
        Box* pitch = s.add("number", {{"value", 300.0}});
        s.wire(page, 0, synth, 0);
        s.wire(key, 0, synth, 2);
        page->type("(*~ 0.5 (osc~ pitch~) (envelope~ #:release 0.05))");
        s.play(0.5);
        CHECK(s.peak() < 0.001);
        *key->setting("value") = 1.0;
        key->fire = true;
        s.play(0.2);
        s.play(0.5);
        CHECK(s.strength(220) > 0.1);
        *key->setting("value") = 0.0;
        key->fire = true;
        s.play(0.3);
        s.play(0.1);
        CHECK(s.peak() < 0.001);
        // Taking it apart is silent too, though the envelope was all that kept it quiet.
        page->type("(filter~ (*~ 0.5 (osc~ pitch~) (envelope~ #:release 0.05)) 8000)");
        s.play(0.3);
        CHECK(s.peak() < 0.001);
        s.wire(pitch, 0, synth, 1);  // a pitch by itself plays a short note
        s.play(0.1);
        CHECK(s.peak() > 0.1);
        s.play(0.5);
        CHECK(std::fabs(s.left.back()) < 0.001);
        page->type("(pluck~)");
        s.play(0.1);
        *pitch->setting("value") = 440.0;
        pitch->fire = true;
        s.play(0.5);
        CHECK(s.strength(440) > 0.01 && s.strength(440) > 100 * s.strength(470));
        // An envelope and a drum given gate~ through something else still hear it.
        page->type("(+~ (kick~ (*~ 1 gate~)) (*~ 0 (osc~ 50)))");
        s.play(0.1);  // the string fades
        s.play(1);
        CHECK(s.peak() < 0.01);
        key->fire = true;
        *key->setting("value") = 1.0;
        s.play(0.2);
        CHECK(s.peak() > 0.2);
    }
    // Sound descriptions use the same sources, modulation and effects as the canvas.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        Box* synth = stereo_synth(s);
        s.wire(page, 0, synth, 0);
        for (auto code : {
                 "(chorus~ (resonator~ (dust~ 60) 330 #:bright (scale~ (wander~ 5) 0.2 0.9)))",
                 "(chorus~ (particle~ 880 #:density 50 #:q 80 #:spread 3))",
                 "(chorus~ (lpg~ (fold~ (osc~ 220) (scale~ (hold~ 8) 0.1 0.5) #:curve 'analog) (osc~ 5 #:shape 'square)))"}) {
            page->type(code);
            CHECK(page->cells[0].entry.error.empty());
            s.play(0.2);
            s.play(1);
            CHECK(s.peak() > 0.001 && s.left != s.right);
        }
    }
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        Box* synth = stereo_synth(s);
        s.wire(page, 0, synth, 0);
        for (auto code : {
                 "(slope~ 330 #:mode 'audio)",
                 "(*~ (osc~ 220) (slope~ 5 #:mode 'ad #:gate (slope~ 4 #:out 'peak)))",
                 "(*~ (osc~ 220) (samplehold~ (follow~ (osc~ 330)) (slope~ 10 #:out 'end)))",
                 "(hihat~ (onset~ (kick~ (slope~ 4 #:out 'peak))))"}) {
            page->type(code);
            CHECK(page->cells[0].entry.error.empty());
            s.play(0.2);
            s.play(1);
            CHECK(s.peak() > 0.01);
        }
    }
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        s.wire(page, 0, stereo_synth(s), 0);
        auto play = [&](const char* text) {
            page->type(text);
            s.play(0.2);
            for (auto& cell : page->cells) CHECK(cell.entry.error.empty());
            s.play(0.5);
        };
        play("(harmonic~ 220 '(0.5 0 0.2))");
        CHECK(s.strength(220) > 0.2 && s.strength(440) < 0.01 && s.strength(660) > 0.08);
        play("(wavetable~ 220 '((0 1 0 -1 0 1 0 -1) (0 1 1 1 0 -1 -1 -1)) 0)");
        CHECK(s.strength(440) > 0.1 && s.strength(220) < 0.01);
        play("(wavetable~ 220 '((0 1 0 -1 0 1 0 -1) (0 1 1 1 0 -1 -1 -1)) 1)");
        CHECK(s.strength(220) > 0.1 && s.strength(440) < 0.01);
        play("(sample~ (buffer '(0 0.5 0 -0.5) #:rate 1200) #:mode 'loop #:speed -1)");
        CHECK(s.strength(300) > 0.2 && s.left == s.right);
        play("(sample~ (buffer-build 48000 (lambda (i) (sin (* tau (/ i 120))))) #:mode 'once)");
        CHECK(s.strength(400) > 0.25);
        // The very same data, even when constructed again, must not restart the take.
        play("(sample~ (buffer-build 48000 (lambda (i) (sin (* tau (/ i 120))))) #:mode 'once)");
        s.play(0.2);
        CHECK(s.peak() < 0.01);
    }
    // With a 64 ms window a 500 Hz sine fits almost exactly 32 times.
    // The two heads agree, so we can check the pitch on each side directly.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        s.wire(page, 0, stereo_synth(s), 0);
        page->type("(shift~ (*~ 0.4 (osc~ 500 #:shape 'sine)) (stereo~ 12 -12) #:size 1)");
        s.play(0.3);
        s.play(0.5);
        CHECK(page->cells[0].entry.error.empty());
        CHECK(s.strength(1000) > 0.27 && s.strength(500) < 0.01);
        s.left = s.right;
        CHECK(s.strength(250) > 0.27 && s.strength(500) < 0.01);
    }
    // 3. Chaos stays within bounds, wanders, and goes round about as often as it says.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        Box* synth = stereo_synth(s);
        s.wire(page, 0, synth, 0);
        page->type("(*~ 0.5 (caddr (chaos~ 10)))");
        s.play(0.2);
        s.play(5);
        int rounds = 0;  // z goes up and down once each time
        for (size_t i = 240; i + 240 < s.left.size(); ++i) {
            bool top = true;
            for (int k = -240; k <= 240 && top; ++k) top = s.left[i] >= s.left[i + k];
            rounds += top && s.left[i] > s.left[i - 1];
        }
        CHECK(rounds > 40 && rounds < 60 && s.peak() < 0.6 && s.peak() > 0.2);
    }
    // 4. Every example in the help for a sound says what it means.
    {
        Document d("library");
        auto says = [&](const char* text) { Entry e = d.evaluate(*d.root, text); return e.error + e.result; };
        CHECK(says("(osc~ 220)") == "#<sound: osc~>");
        CHECK(says("(+~ 1 2 3)") == "6" && says("(*~ 2 3)") == "6" && says("(-~ 5 2)") == "3");
        CHECK(has(says("(filter~ (osc~ 1) (list 1 2))"), "cutoff should be") && has(says("(filter~ (osc~ 1) '(1 2))"), "should be a number or a sound"));
        CHECK(has(says("(pan~ (osc~ 1) 0.5)"), "stereo"));
    }
    // 5. Arithmetic, as boxes and as Scheme, which must agree.
    {
        // Send steady values through, by way of the Scheme versions, and read the result.
        // The speakers' output has steady values taken out, so look at a unit's instead.
        struct Probe : Unit {
            float got[2] = {};
            Probe() : Unit({{}, {}}, 0) {}
            void process(const Sound& s) override { got[0] = s.in[0][s.count - 1], got[1] = s.in[1][s.count - 1]; }
        };
        auto reads = [&](const char* text, double left, double right) {
            Studio s;
            auto* page = static_cast<NotebookBox*>(s.add("notebook"));
            Box* play = s.add("play");
            s.wire(page, 0, play, 0);
            page->type(text);
            s.play(0.3);
            std::vector<UnitPtr> units;
            std::vector<Connection> wires;
            play->inner_sounds(units, wires);
            auto probe = std::make_shared<Probe>();
            units.push_back(play->unit);
            units.push_back(probe);
            wires.push_back({play->unit, 0, probe, 0});
            wires.push_back({play->unit, 1, probe, 1});
            audio().connect(units, wires);
            float some[9600];
            audio().render(some, 4800);
            const bool ok = std::fabs(probe->got[0] - left) < 0.001 && std::fabs(probe->got[1] - right) < 0.001;
            if (!ok) std::printf("  %s gave %g %g\n", text, probe->got[0], probe->got[1]);
            return ok;
        };
        // (+~ 3 (*~ 0 noise)) is a steady 3, made of sound.
        CHECK(reads("(+~ 1 (+~ 3 (*~ 0 (noise~))))", 4, 4));
        CHECK(reads("(-~ (+~ 3 (*~ 0 (noise~))) 1)", 2, 2));
        CHECK(reads("(-~ 10 (+~ 3 (*~ 0 (noise~))))", 7, 7));
        CHECK(reads("(*~ 2 (+~ 3 (*~ 0 (noise~))) (+~ 5 (*~ 0 (noise~))))", 30, 30));
        CHECK(reads("(scale~ (*~ 0 (noise~)) 200 1000)", 600, 600));
        CHECK(reads("(limit~ (+~ 3 (*~ 0 (noise~))) -1 1)", 1, 1));
        CHECK(reads("(crossfade~ (+~ 3 (*~ 0 (noise~))) 0 0.0)", 3, 3));
        CHECK(reads("(crossfade~ (+~ 3 (*~ 0 (noise~))) 7 1)", 7, 7));
        CHECK(reads("(smooth~ (+~ 3 (*~ 0 (noise~))) 0.01)", 3, 3));
        CHECK(reads("(pan~ (+~ 3 (*~ 0 (noise~))) (+~ -1 (*~ 0 (noise~))))", 3 * std::sqrt(2), 0));
        CHECK(reads("(pan~ (stereo~ 3 5) (+~ 0 (*~ 0 (noise~))))", 3, 5));
        // A steady 0 dB signal, 20 dB over the threshold, loses 10 dB at 2:1.
        CHECK(reads("(compressor~ 1 #:threshold -20 #:ratio 2 #:out 'reduction)", 10, 10));
        CHECK(reads("(compressor~ 1 #:threshold -20 #:ratio 2 #:makeup 10)", 1, 1));
        CHECK(reads("(compressor~ 0.1 #:sidechain (stereo~ 1 0) #:threshold -20 #:ratio 2 #:knee 'soft)", 0.031623, 0.1));
        CHECK(reads("(decimate~ (stereo~ 0.2 0.3) 8000)", 0.2, 0.3));
        CHECK(reads("(+~ pitch~ gate~)", 220, 220));
        CHECK(reads("(read~ '((0 1 2 3) (4 5 6 7)) 1.5)", 1.5, 5.5));
        CHECK(reads("(read~ '(1 2 3 4) -1 #:mode 'loop)", 4, 4));
        CHECK(reads("(read~ '(1 2 3 4) -1)", 1, 1));
    }
    // The boxes, and a note gliding.
    {
        Studio s;
        Box* a = s.add("osc", {{"freq", 300.0}});
        Box* minus = s.add("difference");
        Box* plus = s.add("sum");
        Box* times = s.add("gain", {{"gain", 0.5}});
        Box* pan = s.add("pan", {{"position", -1.0}});
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(a, 0, minus, 0);
        s.wire(a, 0, plus, 0);
        s.wire(plus, 0, times, 0);
        s.wire(times, 0, pan, 0);
        s.wire(pan, 0, speaker, 0);
        s.wire(pan, 1, speaker, 1);
        s.play(0.2);
        s.play(0.5);
        CHECK(std::fabs(s.strength(300) - 0.8 * 0.5 * std::sqrt(2)) < 0.05);
        s.left = s.right;
        CHECK(s.peak() < 0.001);
        s.wire(a, 0, minus, 1);  // minus itself
        s.p.disconnect({plus->id, 0, times->id, 0});
        s.wire(minus, 0, times, 0);
        s.play(0.2);
        s.play(0.2);
        CHECK(s.peak() < 0.001);
    }
    // 6. Boxes with new names still open under their old ones.
    {
        Document d("library");
        CHECK(d.make_box("*~")->type_name == "gain" && d.make_box("+~")->type_name == "sum");
        CHECK(d.make_box("-~")->type_name == "difference" && d.make_box("synth")->type_name == "play");
        std::set<std::string> once;
        for (auto& shelf : box_shelves())
            for (auto& name : shelf.second) CHECK(once.insert(name).second);
        CHECK(once.size() == box_types().size() && once.count("gain") && !once.count("*~") && !once.count("+~") && !once.count("-~"));
    }
    // 7. A notebook as an effect: sound goes in to `play`, and one side does for both.
    {
        Studio s;
        auto* page = static_cast<NotebookBox*>(s.add("notebook"));
        Box* synth = stereo_synth(s);
        Box* a = s.add("osc", {{"freq", 300.0}});
        s.wire(page, 0, synth, 0);
        s.wire(a, 0, synth, 3);
        page->type("(*~ 0.5 in~)");
        s.play(0.2);
        s.play(0.3);
        CHECK(s.strength(300) > 0.3 && s.left == s.right);
    }
    // 8. The drone.
    {
        Studio s;
        CHECK(s.d.open("examples/drone.glider"));
        s.d.allow_code();
        s.play(1);
        if (!s.d.error.empty()) std::printf("  %s\n", s.d.error.c_str());
        CHECK(s.d.error.empty());
        auto* page = dynamic_cast<NotebookBox*>(s.d.root->find_named("drone"));
        CHECK(page);
        if (!page) return;
        for (auto& c : page->cells) {
            if (!c.entry.error.empty()) std::printf("  %s\n", c.entry.error.c_str());
            CHECK(c.entry.error.empty());
        }
        s.play(2);
        // D3 and its fifth, and the octaves above and below.
        for (double hz : {73.4, 146.8, 220.2}) CHECK(s.strength(hz) > 0.003 && s.strength(hz) > 4 * s.strength(hz * 1.09));
        CHECK(s.left != s.right && s.peak() < 0.9);
        // Move every control, one after the other, from end to end. It must neither click
        // nor stop nor complain.
        for (auto& c : page->cells)
            for (size_t i = 0; i < c.controls.size(); ++i) {
                const Control control = c.controls[i];
                const double high = control.kind == "slider" ? control.high : (double)control.labels.size() - 1;
                const double low = control.kind == "slider" ? control.low : 0;
                for (double to : {high, low, control.position}) {
                    c.positions.clear();
                    for (auto& k : c.controls) c.positions.push_back(k.position);
                    c.positions[i] = to;
                    c.wanted = page->fire = true;
                    s.play(0.1);
                    CHECK(c.entry.error.empty() && c.controls[i].position == to);
                }
            }
        s.play(1);
        CHECK(s.peak() > 0.02);
        for (float x : s.left)
            if (!std::isfinite(x)) { CHECK(!"finite"); break; }
        s.d.root->remove(page->id);
    }
}

// Boxes with sound ports, written in Scheme.
static void test_scheme_sound() {
    // A folder of our own, as the other half of the tests may be running too.
    const std::string folder = "build/test-sound-scripts";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    auto script = [&](const std::string& name, const std::string& text) { std::ofstream(folder + "/" + name + ".scm") << text; };
    auto edit = [](Studio& s) {
        s.play(0.6);  // the folder is only looked at now and then
    };
    script("tone", "(box (in freq signal 300 \"hz\") (in amount number 0.5) (out out signal) (out done bang)\n"
                   " (setting octave 1) (state n 0) (on amount (set! n (+ n 1)) (emit done))\n"
                   " (sound out (*~ amount (osc~ (*~ freq octave)))))");
    script("both", "(box (in a signal) (in b signal) (out l signal) (out r signal) (sound (l r) (stereo~ b a)))");
    script("tap", "(box (in hit signal) (out out signal) (sound out (kick~ hit)))");
    Studio s(folder);
    Box* tone = s.add("tone");
    Box* both = s.add("both");
    Box* speaker = s.add("speaker", {{"volume", 1.0}});
    auto* r = static_cast<Recorder*>(s.p.add(std::make_unique<Recorder>()));
    CHECK(s.wire(tone, 0, both, 0) && s.wire(both, 1, speaker, 0) && s.wire(both, 0, speaker, 1));
    CHECK(s.wire(tone, 1, r, 0));
    s.play(0.2);
    s.play(0.4);
    CHECK(s.strength(300) > 0.3);
    s.left = s.right;
    CHECK(s.peak() < 0.001);

    // The knob, a number down a wire, a setting, and an ordinary input.
    CHECK(tone->num("freq") == 300);
    *tone->setting("freq") = 400.0;
    tone->fire = true;
    s.play(0.2);
    CHECK(s.jump() < 0.05);
    s.play(0.4);
    CHECK(s.strength(400) > 0.3 && s.strength(300) < 0.01);
    Box* number = s.add("number", {{"value", 500.0}});
    CHECK(s.wire(number, 0, tone, 0));
    s.play(0.2);
    s.play(0.4);
    CHECK(s.strength(500) > 0.3 && tone->num("freq") == 500);
    *tone->setting("octave") = 2.0;
    tone->fire = true;
    s.play(0.2);
    s.play(0.4);
    CHECK(s.strength(1000) > 0.3 && r->got.empty());
    Box* quiet = s.add("number", {{"value", 0.1}});
    CHECK(s.wire(quiet, 0, tone, 1));
    s.play(0.2);
    s.play(0.4);
    CHECK(s.strength(1000) > 0.05 && s.strength(1000) < 0.1 && r->got.size() == 1);

    // Edit the file while it plays. A mistake changes nothing, and is explained.
    const auto unit = tone->unit;
    script("tone", "(box (in freq signal 300) (in amount number 0.5) (out out signal) (out done bang) (setting octave 1)\n"
                   " (sound out (*~ 0.5 (osc~ (*~ 3 freq)))))");
    edit(s);
    CHECK(s.jump() < 0.1 && tone->unit == unit);
    s.play(0.4);
    CHECK(s.strength(1500) > 0.3);
    script("tone", "(box (in freq signal 300) (in amount number 0.5) (out out signal) (out done bang) (setting octave 1)\n"
                   " (sound out (*~ 0.5 (osc~ freq #:shape 'wobbly))))");
    edit(s);
    CHECK(s.strength(1500) > 0.3);
    // New ports, which need a new player.
    script("tone", "(box (in freq signal 300) (in extra signal) (in amount number 0.5) (out out signal) (out done bang) (setting octave 1)\n"
                   " (sound out (*~ 0.5 (osc~ (+~ freq extra)))))");
    edit(s);
    s.play(0.4);
    CHECK(s.strength(500) > 0.3 && tone->unit != unit);

    // A bang at a signal input is one tap, not two, and not zero.
    Box* tap = s.add("tap");
    Box* button = s.add("button");
    s.wire(button, 0, tap, 0);
    s.p.remove(tone->id);
    s.d.changed(s.p);
    s.wire(tap, 0, speaker, 0);
    s.play(0.3);
    s.play(0.1);
    CHECK(s.peak() < 0.001);
    button->fire = true;
    s.play(0.1);
    CHECK(s.peak() > 0.2);
    s.play(2);
    s.play(0.1);
    CHECK(s.peak() < 0.01);

    // Mistakes that can be found while reading the file.
    auto wrong = [&](const char* source, const char* expected) {
        static int n = 0;
        const std::string name = "wrong-" + std::to_string(++n);
        script(name, source);
        auto* b = dynamic_cast<ScriptBox*>(s.d.make_box(name).release());
        std::unique_ptr<ScriptBox> keep(b);
        const bool ok = b && has(b->script->error, expected);
        if (!ok && b) std::printf("  %s: %s\n", source, b->script->error.c_str());
        return ok;
    };
    CHECK(wrong("(box (out o number) (sound o (osc~ 1)))", "not a signal output"));
    CHECK(wrong("(box (in i signal) (on i 5))", "flows all the time"));
    CHECK(wrong("(box (in i signal \"x\" \"y\"))", "must be a number"));
    CHECK(wrong("(box (out o signal) (sound (o) 5))", "should look like"));
    // And those that can't.
    auto fails = [&](const char* name, const char* source, const char* expected) {
        script(name, source);
        auto* b = static_cast<ScriptBox*>(s.add(name));
        s.play(0.05);
        const bool ok = has(b->problem(), expected);
        if (!ok) std::printf("  %s: %s\n", source, b->problem().c_str());
        return ok;
    };
    CHECK(fails("f1", "(box (out o signal) (sound o (pan~ (osc~ 1) 0)))", "only one side"));
    CHECK(fails("f2", "(box (out o signal) (sound o \"hi\"))", "sends a signal"));
    CHECK(fails("f3", "(box (out o signal) (sound o (osc~ pitch~)))", "pitch~"));
    CHECK(fails("f4", "(box (out o signal) (sound o (osc~ 1 #:shape 'wobbly)))", "wobbly"));

    // The README's example.
    {
        script("siren", R"scheme((box
  (doc "A siren.")
  (in speed signal 0.5 "how fast it wails")     ; the start value gives it a knob
  (out out signal "the sound")
  (setting shape "saw" "saw, square, sine...")
  (sound out (osc~ (scale~ (osc~ speed) 400 900) #:shape (string->symbol shape)))))scheme");
        Box* siren = s.add("siren");
        s.wire(siren, 0, speaker, 0);
        s.play(0.5);
        CHECK(problem(siren).empty() && s.peak() > 0.3);
    }

    // The supplied document.
    Studio t;
    CHECK(t.d.open("examples/instruments.glider") && t.d.error.empty());
    t.d.allow_code();
    t.play(0.1);  // while the last test's siren fades
    t.play(2);
    CHECK(t.peak() > 0.1 && t.peak() < 1 && t.jump() < 0.3);
    for (auto& b : t.d.root->boxes)
        if (auto* scheme = dynamic_cast<ScriptBox*>(b.get())) {
            if (!scheme->problem().empty()) std::printf("  %s\n", scheme->problem().c_str());
            CHECK(scheme->problem().empty());
        } else if (auto* page = dynamic_cast<NotebookBox*>(b.get())) {
            for (auto& c : page->cells) {
                if (!c.entry.error.empty()) std::printf("  %s: %s\n", page->name.c_str(), c.entry.error.c_str());
                CHECK(c.entry.error.empty());
            }
            CHECK(page->sticky || (page->is_box() && page->problem().empty()));
        }
    CHECK(t.d.root->wires.size() == 16);
    CHECK(t.d.save("build/instruments.glider") && t.d.open("build/instruments.glider") && t.d.error.empty());
}

static void test_sound_readings() {
    // Five rises in one frame must reach the counter as five distinct events.
    {
        Studio s;
        Box* wave = s.add("slope", {{"rate", 300.0}});
        Box* edge = s.add("edge");
        Box* counter = s.add("counter");
        CHECK(s.wire(wave, 1, edge, 0));
        CHECK(s.wire(edge, 0, counter, 0));
        s.play(0.1);
        auto count = [&] {
            auto* n = counter->last_out[0].number();
            return n ? *n : -1;
        };
        double before = count();
        CHECK(before > 0);
        s.play(1.0 / 60);
        CHECK(count() - before == 5);
        s.play(0.5);
        CHECK(count() - before == 155);
        s.d.step(pretend_time);
        before = count();
        s.d.step(pretend_time);
        CHECK(count() == before);  // no new audio
    }
    // A frame halfway through already rendered sound must not deliver future
    // hits early. The intervals across frame boundaries still match the samples.
    {
        Studio s;
        Box* wave = s.add("slope", {{"rate", 300.0}});
        Box* edge = s.add("edge");
        auto* notes = static_cast<Recorder*>(s.p.add(std::make_unique<Recorder>()));
        CHECK(s.wire(wave, 1, edge, 0));
        CHECK(s.wire(edge, 0, notes, 0));
        s.play(1);
        s.d.step(pretend_time);
        notes->when.clear();
        float buffer[1600];
        audio().render(buffer, 800);
        pretend_time += 0.006;
        s.d.step(pretend_time);
        CHECK(notes->when.size() == 2);
        pretend_time += 1.0 / 60 - 0.006;
        s.d.step(pretend_time);
        CHECK(notes->when.size() == 5);
        for (size_t i = 1; i < notes->when.size(); ++i)
            CHECK(std::fabs((notes->when[i] - notes->when[i - 1]) * sound_rate - 160) < 1.1);
    }
    // The latest number is enough even at two readings per frame.
    {
        Studio s;
        Box* tone = s.add("osc", {{"shape", "sine"}, {"freq", 100.0}});
        Box* follow = s.add("follow");
        Box* bright = s.add("snapshot", {{"rate", 120.0}});
        Box* level = s.add("snapshot");
        Box* counter = s.add("counter");
        CHECK(s.wire(tone, 0, follow, 0));
        CHECK(s.wire(follow, 1, bright, 0));
        CHECK(s.wire(follow, 0, level, 0));
        CHECK(s.wire(bright, 0, counter, 0));
        s.play(0.5);
        auto value = [](Box* b) {
            auto* n = b->last_out[0].number();
            return n ? *n : -1;
        };
        CHECK(value(counter) == 29 && value(level) > 0.1);
        const double low = value(bright);
        CHECK(low >= 0 && low < 0.5);
        *tone->setting("freq") = 6000.0;
        tone->fire = true;
        s.play(0.5);
        CHECK(value(bright) > low + 0.3);
    }
    {
        Studio s;
        CHECK(s.d.open("examples/listen.glider") && s.d.error.empty());
        s.play(2);
        Box* count = s.d.root->find_named("hits");
        CHECK(count && count->last_out[0].number() && *count->last_out[0].number() >= 3);
        CHECK(s.peak() > 0.01);
    }
}

static void test_effects() {
    // A 5 kHz tone folds back to 3 kHz at 8000 samples per second.
    {
        Studio s;
        Box* tone = s.add("osc", {{"shape", "sine"}, {"freq", 5000.0}});
        Box* rate = s.add("decimate", {{"rate", 48000.0}});
        Box* speaker = s.add("speaker", {{"volume", 0.5}});
        CHECK(s.wire(tone, 0, rate, 0) && s.wire(rate, 0, speaker, 0));
        // Match the number of cable fades on both sides before the DC blockers.
        Box* unity = s.add("gain");
        CHECK(s.wire(tone, 0, unity, 0) && s.wire(unity, 0, speaker, 1));
        s.play(0.2);
        s.play(0.3);
        CHECK(s.left == s.right && s.strength(5000) > 0.3);
        *rate->setting("rate") = 8000.0;
        rate->fire = true;
        s.play(0.2);
        s.play(0.3);
        CHECK(s.strength(3000) > 0.15 && s.left != s.right);
    }
    // A silent sidechain overrides self-detection. Disconnecting it restores it.
    {
        Studio s;
        Box* tone = s.add("osc", {{"shape", "sine"}, {"freq", 400.0}});
        Box* silence = s.add("gain");
        Box* compressor = s.add("compressor", {{"threshold", -30.0}, {"ratio", 10.0}});
        Box* speaker = s.add("speaker", {{"volume", 0.5}});
        CHECK(s.wire(tone, 0, compressor, 0) && s.wire(silence, 0, compressor, 1));
        CHECK(s.wire(compressor, 0, speaker, 0));
        s.play(0.5);
        CHECK(s.strength(400) > 0.3);
        s.p.disconnect({silence->id, 0, compressor->id, 1});
        s.d.changed(s.p);
        s.play(0.5);
        CHECK(s.strength(400) < 0.05);
    }
    {
        Studio s;
        CHECK(s.d.open("examples/effects.glider") && s.d.error.empty());
        s.play(1.5);
        Box* meter = s.d.root->find_named("reduction-db");
        CHECK(meter && held(meter, 0) > 0 && s.peak() > 0.01);
    }
}

static void test_sound_boxes() {
    {
        Studio s;
        Box* osc = s.add("osc");
        CHECK(s.wire(osc, 0, s.add("speaker"), 0));
        s.play(0.2);
        float samples[Unit::preview_size];
        CHECK(!osc->unit->preview(0, samples));
        s.d.runtime().paused = true;
        s.play(0.1);
        CHECK(osc->unit->preview(0, samples));
        CHECK(*std::max_element(std::begin(samples), std::end(samples)) > 0.1 && s.peak() > 0.001);
    }
    {
        Studio s;
        CHECK(s.d.open("examples/rain.glider") && s.d.error.empty());
        s.play(2);
        CHECK(s.peak() > 0.01 && s.left != s.right);
    }
    // A low-pass gate stays shut until struck and closes again without a note-off.
    {
        Studio s;
        Box* gate = s.add("lpg", {{"decay", 0.05}});
        Box* button = s.add("button");
        CHECK(s.wire(s.add("osc"), 0, gate, 0));
        CHECK(s.wire(button, 0, gate, 1));
        CHECK(s.wire(gate, 0, s.add("speaker"), 0));
        s.play(0.2);
        CHECK(s.peak() < 0.001);
        button->fire = true;
        s.play(0.1);
        CHECK(s.peak() > 0.01);
        s.play(1);
        s.play(0.1);
        CHECK(s.peak() < 0.001);
    }
    // The two streams must not be copies, even one sample apart.
    {
        Studio s;
        Box* speaker = s.add("speaker");
        for (int i = 0; i < 2; ++i)
            CHECK(s.wire(s.add("dust", {{"density", 48000.0}}), 0, speaker, i));
        s.play(0.3);
        s.play(0.1);
        for (int lag = -1; lag <= 1; ++lag) {
            double difference = 0;
            for (int i = 1; i < (int)s.left.size() - 1; ++i)
                difference += std::fabs(s.left[i] - s.right[i + lag]);
            CHECK(difference / s.left.size() > 0.03);
        }
    }

    // 1. Filters keep what they should.
    for (const char* keep : {"low", "high", "band", "moog", "ms-20"}) {
        Studio s;
        Box* low = s.add("osc", {{"freq", 100.0}});
        Box* high = s.add("osc", {{"freq", 8000.0}});
        Box* filter = s.add("filter", {{"cutoff", 1000.0}, {"kind", keep}, {"resonance", 0.0}});
        Box* speaker = s.add("speaker", {{"volume", 0.5}});
        s.wire(low, 0, filter, 0);
        s.wire(high, 0, filter, 0);  // two wires into one port are added
        s.wire(filter, 0, speaker, 0);
        s.play(0.2);
        s.play(0.5);
        const double a = s.strength(100), b = s.strength(8000);
        if (keep[0] == 'l') CHECK(a > 0.3 && b < 0.02);
        if (keep[0] == 'h') CHECK(b > 0.25 && a < 0.02);
        if (keep[0] == 'm') CHECK(a > 0.1 && b < 0.005);
        if (keep[0] == 'b') CHECK(a < 0.2 && b < 0.2 && a > 0.01 && b > 0.01);
    }
    // 2. A chord, as note numbers, all the way to three strings, in tune.
    {
        Studio s;
        NotebookBox* n = static_cast<NotebookBox*>(s.add("notebook"));
        Box* mtof = s.add("mtof");
        Box* pluck = s.add("pluck");
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(n, 0, mtof, 0);
        s.wire(mtof, 0, pluck, 0);
        s.wire(pluck, 0, speaker, 0);
        s.play(0.1);
        n->type("(for-each (lambda (note) (emit out note)) '(57 61 64))");
        s.play(1);
        for (double hz : {220.0, 277.18, 329.63}) CHECK(s.strength(hz, 9600) > 5 * s.strength(hz * 1.06, 9600));
        CHECK(s.d.evaluate(s.p, "(mtof 69)").result == "440" && s.d.evaluate(s.p, "(round (ftom (mtof 61.0)))").result == "61.0");
    }
    // 3. Echoes arrive when they should.
    {
        Studio s;
        Box* button = s.add("button");
        Box* hat = s.add("hihat", {{"decay", 0.0}});
        Box* delay = s.add("delay", {{"time", 0.25}, {"feedback", 0.5}, {"amount", 1.0}});
        Box* speaker = s.add("speaker", {{"volume", 1.0}});
        s.wire(button, 0, hat, 0);
        s.wire(hat, 0, delay, 0);
        s.wire(delay, 0, speaker, 0);
        s.play(0.5);
        button->fire = true;
        s.play(1);
        auto loudest = [&](double from) {
            float most = 0;
            for (int i = (int)(from * 48000); i < (from + 0.05) * 48000; ++i) most = std::max(most, std::fabs(s.left[i]));
            return most;
        };
        CHECK(loudest(0) > 0.2 && loudest(0.25) > 0.2 && loudest(0.50) > 0.1);
        CHECK(loudest(0.15) < 0.02 && loudest(0.50) < 0.8 * loudest(0.25));
    }
    // 4. Every sound box is happy with every setting at its extremes, and wild signals.
    for (auto& kind : sound_boxes()) {
        Studio s;
        Box* b = s.add(kind.name);
        Box* wild = s.add("osc", {{"freq", 3000.0}});
        Box* more = s.add("gain", {{"gain", 20000.0}});
        Box* clock = s.add("clock", {{"seconds", 0.05}});
        Box* speaker = s.add("speaker");
        s.wire(wild, 0, more, 0);
        for (double extreme : {-1e9, 1e9, 0.0}) {
            for (Setting& one : b->settings)
                if (one.value.number()) one.value = extreme;
            b->fire = true;
            s.play(0.1);
        }
        for (size_t i = 0; i < b->inputs.size(); ++i) {
            s.wire(more, 0, b, (int)i);
            s.wire(clock, 0, b, (int)i);
        }
        if (!b->outputs.empty()) s.wire(b, 0, speaker, 0);
        s.play(0.3);
        CHECK(s.peak() <= 1);
        for (float x : s.left)
            if (!std::isfinite(x)) { CHECK(!"finite"); break; }
    }
    // 5. Random editing while it plays: a stand-in for a restless afternoon.
    {
        Studio s;
        std::mt19937 rng(7);
        auto pick = [&](int n) { return (int)(rng() % n); };
        for (int turn = 0; turn < 300; ++turn) {
            auto& boxes = s.p.boxes;
            if (boxes.size() < 12 && pick(2)) s.add(sound_boxes()[pick((int)sound_boxes().size())].name);
            else if (boxes.size() > 2 && !pick(5)) s.p.remove(boxes[pick((int)boxes.size())]->id);
            else if (s.p.wires.size() && !pick(3)) s.p.disconnect(s.p.wires[pick((int)s.p.wires.size())]);
            else if (boxes.size() > 1) {
                Box *a = boxes[pick((int)boxes.size())].get(), *b = boxes[pick((int)boxes.size())].get();
                if (!a->outputs.empty() && !b->inputs.empty()) s.wire(a, pick((int)a->outputs.size()), b, pick((int)b->inputs.size()));
            }
            s.d.changed(s.p);
            s.play(0.05);
            CHECK(s.peak() <= 1);
        }
    }
}

static void test_interface() {
    new_context();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1000, 700);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;  // we draw nothing
    {
        set_dark(false);
        App app("library");
        double t = 0;
        auto frame = [&] {
            io.DeltaTime = 1 / 60.0f;
            ImGui::NewFrame();
            app.frame(t += 1 / 60.0);
            ImGui::Render();
        };
        auto move = [&](ImVec2 at) { io.AddMousePosEvent(at.x, at.y); frame(); frame(); };
        auto press = [&](int button, bool down) { io.AddMouseButtonEvent(button, down); frame(); frame(); };
        auto wait = [&] { for (int i = 0; i < 40; ++i) frame(); };  // no accidental double-clicks

        Group& p = *app.doc.root;
        Box* n = put(p, "number", 100, 100);
        Box* v = put(p, "view", 100, 300);
        app.doc.changed(p);
        frame();
        frame();

        // Where is the canvas? Ask for the window ImGui made for it.
        ImVec2 origin(-1, -1);
        io.AddMousePosEvent(500, 500);
        frame();
        ImGui::NewFrame();
        app.frame(t);
        ImGui::Render();
        for (float y = 0; y < 120 && origin.y < 0; y += 1) {
            io.AddMousePosEvent(500, y);
            frame();
            frame();
            if (ImGuiWindow* w = ImGui::GetCurrentContext()->HoveredWindow)
                if (std::string(w->Name).find("canvas") != std::string::npos) origin = w->Pos;
        }
        CHECK(origin.y >= 0);
        auto at = [&](float x, float y) { return ImVec2(origin.x + 40 + x, origin.y + 40 + y); };

        // Drag a box by its title.
        move(at(115, 108));
        press(0, true);
        move(at(165, 128));
        press(0, false);
        CHECK(n->x == 150 && n->y == 120);
        wait();

        // Drag a wire from the number's output to the view's input. Both boxes
        // have one port, in the middle; find the box widths by probing.
        auto find_port = [&](Box* b, bool output) {
            for (float dy = output ? 100.0f : 0.0f; dy >= -10; dy -= output ? 1 : 11)
                for (float dx = 0; dx < 250; dx += 3) {
                    move(at(b->x + dx, b->y + dy));
                    ImGuiContext& g = *ImGui::GetCurrentContext();
                    for (ImGuiWindow* w : g.Windows)
                        if (w->Active && (w->Flags & ImGuiWindowFlags_Tooltip)) return at(b->x + dx, b->y + dy);
                }
            return ImVec2(-1, -1);
        };
        ImVec2 out = find_port(n, true);
        ImVec2 in = find_port(v, false);
        CHECK(out.x >= 0 && in.x >= 0);
        move(out);
        press(0, true);
        move(in);
        press(0, false);
        if (p.wires.size() != 1)
            std::printf("origin %g,%g  n %g,%g v %g,%g  out %g,%g  in %g,%g\n", origin.x, origin.y, n->x, n->y, v->x, v->y, out.x, out.y, in.x, in.y);
        CHECK(p.wires.size() == 1);
        wait();

        // Hover the midpoint of the cable. Pausing leaves it inspectable.
        move({(out.x + in.x) / 2, (out.y + in.y) / 2});
        auto function_key = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true);
            frame();
            io.AddKeyEvent(key, false);
            frame();
        };
        function_key(ImGuiKey_F6);
        CHECK(app.doc.runtime().paused);
        auto tick = app.doc.runtime().waves();
        n->fire = true;
        frame();
        CHECK(app.doc.runtime().waves() == tick);
        function_key(ImGuiKey_F7);
        CHECK(app.doc.runtime().waves() == tick + 1);
        function_key(ImGuiKey_F6);
        CHECK(!app.doc.runtime().paused);
        wait();

        // Select the box and press Delete.
        move(at(n->x + 15, n->y + 8));
        press(0, true);
        press(0, false);
        io.AddKeyEvent(ImGuiKey_Delete, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Delete, false);
        frame();
        CHECK(p.boxes.size() == 1 && p.wires.empty());
        wait();

        // Ctrl+Z brings it back, wire and all; then redo.
        auto chord = [&](ImGuiKey key) {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(key, true);
            frame();
            frame();
            io.AddKeyEvent(key, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
            frame();
        };
        chord(ImGuiKey_Z);
        CHECK(app.doc.root->boxes.size() == 2 && app.doc.root->wires.size() == 1);
        chord(ImGuiKey_Y);
        CHECK(app.doc.root->boxes.size() == 1);

        // Help: the line at the bottom, resting the mouse on a word, and F1.
        {
            Document& doc = app.doc;
            const size_t before = doc.root->boxes.size();
            auto* page = static_cast<NotebookBox*>(doc.root->add(doc.make_box("notebook")));
            page->x = 500;
            page->y = 60;
            page->type("(define (wolfram n) (lambda (l me r) n))");
            page->type("(evolve (wolfram 30) list)");
            doc.changed(*doc.root);
            wait();
            auto window = [&](const char* name) -> ImGuiWindow* {
                for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                    if (w->Active && !w->Hidden && std::string(w->Name).find(name) != std::string::npos) return w;
                return nullptr;
            };
            // The word under the mouse, according to F1, which searches for it.
            const float x = 500 + 12 + 16;
            ImVec2 spot(-1, -1);
            for (float y = 95; y < 200 && spot.y < 0; y += 5) {  // below the title, which has one of its own
                move(at(x + 30, y));
                wait();
                if (window("##Tooltip")) spot = at(x + 30, y);
            }
            CHECK(spot.y >= 0);
            // It goes away while typing, even if the mouse is still there.
            press(0, true);
            press(0, false);
            wait();
            io.AddInputCharacter(' ');
            wait();
            CHECK(!window("##Tooltip"));
            io.AddKeyEvent(ImGuiKey_F1, true); frame(); io.AddKeyEvent(ImGuiKey_F1, false); frame(); frame();
            CHECK(window("Help"));
            move(at(5, 5));
            press(0, true);
            press(0, false);
            wait();
            io.AddKeyEvent(ImGuiKey_F1, true); frame(); io.AddKeyEvent(ImGuiKey_F1, false); frame(); frame();
            CHECK(!window("Help"));
            doc.root->remove(page->id);
            doc.changed(*doc.root);
            wait();
            CHECK(doc.root->boxes.size() == before);
        }

        // Links and images on a sticky note, and pasting an image.
        {
            const size_t before = app.doc.root->boxes.size();
            std::string browsed, copied, clipboard;
            desktop.browse = [&](const std::string& a) { browsed = a; };
            desktop.copied_png = [&] { return copied; };
            desktop.read_png = [](const std::string& png, Pixels& out) {
                if (!png_size(png, out.width, out.height)) return false;
                out.bytes.assign((size_t)out.width * out.height * 4, 0);
                return true;
            };
            ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
            auto old_get = platform.Platform_GetClipboardTextFn;
            platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* { return ""; };
            auto write = [&](Box* b, const std::string& markdown) {
                std::string quoted;
                for (char c : markdown) quoted += c == '\n' ? "\\n" : c == '"' ? "\\\"" : std::string(1, c);
                *b->setting("cells") = "((text \"" + quoted + "\"))";
                static_cast<NotebookBox*>(b)->restored();
                app.doc.changed(*app.doc.root);
                wait();
            };
            Box* note = put(*app.doc.root, "note", 500, 60);
            const int id = note->id;
            auto page = [&] { return static_cast<NotebookBox*>(app.doc.root->find(id)); };
            auto click = [&](ImVec2 p) { move(p); frame(); press(0, true); press(0, false); wait(); };
            const ImVec2 first = at(500 + 12 + 16 + 8, 60 + 34);  // the first letters of the note

            // 1. Clicking a link follows it, and doesn't start editing.
            for (const char* text : {"[here](https://example.com/a_(b)) and", "https://example.com/a_(b). And", "[**here**](https://example.com/a_(b))"}) {
                browsed.clear();
                write(note, text);
                click(first);
                if (browsed != "https://example.com/a_(b)") std::printf("  %s went to %s\n", text, browsed.c_str());
                CHECK(browsed == "https://example.com/a_(b)" && !page()->cells[0].editing);
            }
            // 2. Only to the web, though.
            browsed.clear();
            for (const char* text : {"[here](file:///etc/passwd)", "[here](javascript:alert)", "[here](/bin/ls)", "[here](nowhere.glider)", "[here](#nobody)"}) {
                app.doc.error.clear();
                write(note, text);
                click(first);
                CHECK(browsed.empty() && !app.doc.error.empty());
            }
            // 3. To another box. That moves the view, so go somewhere else and come back: a box
            //    at 20,20 is where showing it leaves the view just as it was.
            Box* far = put(*app.doc.root, "button", 900, 700);
            Box* near = put(*app.doc.root, "button", 20, 20);
            write(note, "[there](#" + far->name + ")");
            app.doc.error.clear();
            click(first);
            CHECK(app.doc.error.empty());
            write(note, "[back](#" + near->name + ")");
            note->x += 900 - 20;  // the same place on the screen, now that the view has moved
            note->y += 700 - 20;
            click(first);
            CHECK(app.doc.error.empty());
            note->x -= 900 - 20;
            note->y -= 700 - 20;
            write(note, "[here](https://back.where.we.began)");
            click(first);
            CHECK(browsed == "https://back.where.we.began");
            for (int gone : {far->id, near->id, id}) app.doc.root->remove(gone);

            // 4. Paste into a cell of Scheme: the image gets a cell of its own.
            Box* second = put(*app.doc.root, "notebook", 500, 60);
            const int sheet_id = second->id;
            app.doc.changed(*app.doc.root);
            wait();
            auto* sheet = static_cast<NotebookBox*>(second);
            sheet->type("(+ 1 2)");
            wait();
            copied = pretend_png(600, 300);
            auto paste = [&] {
                io.AddKeyEvent(ImGuiMod_Ctrl, true);
                io.AddKeyEvent(ImGuiKey_V, true);
                frame();
                io.AddKeyEvent(ImGuiKey_V, false);
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                wait();
            };
            paste();  // nothing's being edited
            CHECK(sheet->cells.size() == 2);
            click(at(500 + 60, 60 + 34));  // the first cell
            CHECK(io.WantTextInput);
            paste();
            CHECK(sheet->cells.size() == 3 && !sheet->cells[0].text && sheet->cells[1].text);
            size_t pictures = 0;
            for (const Cell& c : sheet->cells) pictures += c.text ? images_in(c.entry.source).size() : 0;
            CHECK(pictures == 1);
            for (const Cell& c : sheet->cells)
                if (c.text)
                    for (const std::string& name : images_in(c.entry.source)) {
                        wait_for_images = true;
                        const Image im = image(app.doc.find_file(name));
                        wait_for_images = false;
                        CHECK(im.width == 600 && im.height == 300 && im.textures.size() == 4);  // 600, 300, 150 and 75 wide
                        CHECK(copy_for(im, 1000)->Width == 600 && copy_for(im, 301)->Width == 600);
                        CHECK(copy_for(im, 300)->Width == 300 && copy_for(im, 10)->Width == 75);
                    }
            CHECK(ImGui::GetCurrentContext()->UserTextures.Size == 4);
            // And into some text, where it gets a line of its own.
            Cell& prose = sheet->cells[1];
            prose.entry.source = "ab";
            click(at(500 + 12 + 16 + 200, 60 + 60));
            for (float y = 40; y < 140 && !prose.editing; y += 6) click(at(500 + 12 + 16 + 200, 60 + y));
            CHECK(prose.editing);
            paste();
            CHECK(prose.entry.source.rfind("![](images/", 0) == 0 && has(prose.entry.source, ")\nab"));
            click(at(5, 5));
            app.doc.root->remove(sheet_id);
            app.doc.changed(*app.doc.root);
            forget_images();
            wait();
            CHECK(ImGui::GetCurrentContext()->UserTextures.Size == 0);  // given back

            // Put everything back for the next tests.
            platform.Platform_GetClipboardTextFn = old_get;
            desktop = Desktop{};
            app.doc.error.clear();
            CHECK(app.doc.root->boxes.size() == before);
        }

        // A quick stroke fills even the points between two mouse readings.
        {
            Box* curve = put(*app.doc.root, "curve", 620, 70);
            int id = curve->id;
            app.doc.changed(*app.doc.root);
            wait();
            move(at(640, 115));
            press(0, true);
            move(at(875, 175));
            press(0, false);
            wait();
            CHECK(curve->x == 620 && !curve->str("points").empty());
            auto values = curve->last_out.at(0).list();
            CHECK(values && (*values)->size() == 64 && *(*values)->at(16).number() > 0 &&
                  *(*values)->at(48).number() < 0);
            chord(ImGuiKey_Z);
            CHECK(app.doc.root->find(id) && app.doc.root->find(id)->str("points").empty());
            app.doc.root->remove(id);
            app.doc.changed(*app.doc.root);
            wait();
        }

        // Several boxes at once.
        {
            Group& all = *app.doc.root;
            const size_t before = all.boxes.size();
            Box* a = put(all, "button", 700, 60);
            Box* b = put(all, "button", 700, 160);
            Box* c = put(all, "button", 700, 260);
            const int ids[] = {a->id, b->id, c->id};
            app.doc.changed(all);
            wait();
            auto box = [&](int i) { return app.doc.root->find(ids[i]); };
            auto title = [&](int i) { return at(box(i)->x + 14, box(i)->y + 12); };
            auto places = [&](float ax, float ay, float bx, float by, float cx, float cy) {
                const float want[] = {ax, ay, bx, by, cx, cy};
                bool right = true;
                for (int i = 0; i < 3; ++i) right = right && box(i)->x == want[2 * i] && box(i)->y == want[2 * i + 1];
                if (!right) for (int i = 0; i < 3; ++i) std::printf("  box %d is at %g,%g\n", i, box(i)->x, box(i)->y);
                return right;
            };
            auto shift = [&](bool down) { io.AddKeyEvent(ImGuiMod_Shift, down); frame(); frame(); };
            auto drag = [&](ImVec2 from, ImVec2 by) {
                move(from);
                press(0, true);
                move(ImVec2(from.x + by.x, from.y + by.y));
                press(0, false);
                wait();
            };
            // Shift and drag round the first two, then drag one: both move, and not the third.
            // The canvas itself stays where it is.
            shift(true);
            drag(at(680, 40), ImVec2(60, 135));
            shift(false);
            drag(title(0), ImVec2(30, 10));
            CHECK(places(730, 70, 730, 170, 700, 260));
            // It's one step to undo.
            chord(ImGuiKey_Z);
            CHECK(places(700, 60, 700, 160, 700, 260));
            chord(ImGuiKey_Y);
            CHECK(places(730, 70, 730, 170, 700, 260));
            // Shift and click adds the third, and takes the first away.
            shift(true);
            drag(title(2), ImVec2(0, 0));
            drag(title(0), ImVec2(0, 0));
            shift(false);
            drag(title(1), ImVec2(-10, 5));
            CHECK(places(730, 70, 720, 175, 690, 265));
            // A plain click on one of them chooses only that.
            drag(title(1), ImVec2(0, 0));
            drag(title(1), ImVec2(10, 0));
            CHECK(places(730, 70, 730, 175, 690, 265));
            // A click on nothing chooses nothing, so Delete does nothing.
            drag(at(900, 500), ImVec2(0, 0));
            io.AddKeyEvent(ImGuiKey_Delete, true); frame(); io.AddKeyEvent(ImGuiKey_Delete, false); frame();
            CHECK(app.doc.root->boxes.size() == before + 3);
            // Duplicate a pair, group the copies, then undo just those two edits.
            shift(true);
            drag(at(680, 40), ImVec2(100, 155));
            chord(ImGuiKey_D);
            shift(false);
            CHECK(app.doc.root->boxes.size() == before + 5);
            chord(ImGuiKey_G);
            CHECK(app.doc.root->boxes.size() == before + 4);
            CHECK(app.doc.root->boxes.back()->inner());
            chord(ImGuiKey_Z);
            CHECK(app.doc.root->boxes.size() == before + 5);
            chord(ImGuiKey_Z);
            CHECK(app.doc.root->boxes.size() == before + 3);
            // Choose all three, and delete them.
            shift(true);
            drag(at(680, 40), ImVec2(100, 260));
            shift(false);
            io.AddKeyEvent(ImGuiKey_Delete, true); frame(); io.AddKeyEvent(ImGuiKey_Delete, false); frame();
            CHECK(app.doc.root->boxes.size() == before);
            chord(ImGuiKey_Z);
            CHECK(app.doc.root->boxes.size() == before + 3);
            // Ctrl+A is everything there is, and Escape is nothing.
            chord(ImGuiKey_A);
            io.AddKeyEvent(ImGuiKey_Escape, true); frame(); io.AddKeyEvent(ImGuiKey_Escape, false); frame();
            io.AddKeyEvent(ImGuiKey_Delete, true); frame(); io.AddKeyEvent(ImGuiKey_Delete, false); frame();
            CHECK(app.doc.root->boxes.size() == before + 3);
            chord(ImGuiKey_A);
            io.AddKeyEvent(ImGuiKey_Delete, true); frame(); io.AddKeyEvent(ImGuiKey_Delete, false); frame();
            CHECK(app.doc.root->boxes.empty());
            chord(ImGuiKey_Z);
            for (int id : ids) app.doc.root->remove(id);
            app.doc.changed(*app.doc.root);
            CHECK(app.doc.root->boxes.size() == before);
            wait();
        }

        // Click a slider, then drag it.
        {
            Document& doc = app.doc;
            Box* s = doc.root->add(doc.make_box("slider"));
            s->x = 600;
            s->y = 300;
            doc.changed(*doc.root);
            frame();
            frame();
            io.AddKeyEvent(ImGuiKey_Escape, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Escape, false);
            // Search down the box for its face, which is the last thing in it.
            ImVec2 spot(-1, -1);
            double before = s->num("value");
            for (float y = 50; y > 20 && s->num("value") == before; y -= 4) {
                spot = at(600 + 12 + 40, 300 + y);
                move(spot);
                press(0, true);
                press(0, false);
                wait();
            }
            CHECK(std::fabs(s->num("value") - 0.25) < 0.02);  // 40 along a face 160 wide
            CHECK(doc.can_undo());
            float x = s->x;
            move(spot);
            press(0, true);
            move(ImVec2(spot.x + 80, spot.y));
            press(0, false);
            CHECK(std::fabs(s->num("value") - 0.75) < 0.02);
            CHECK(s->x == x);  // it was the slider that moved, not the box
            CHECK(std::fabs(*s->last_out.begin()->second.number() - 0.75) < 0.02);
        }

        // The other controls, and a sequencer that's written on a page.
        {
            Document& doc = app.doc;
            Group& root = *doc.root;
            auto add = [&](const char* type, float x, float y) {
                Box* b = root.add(doc.make_box(type));
                b->x = x;
                b->y = y;
                return b;
            };
            Box* keys = add("keyboard", 420, 40);
            Box* knob = add("knob", 420, 200);
            Box* pad = add("pad", 420, 340);
            auto* heard = static_cast<Recorder*>(root.add(std::make_unique<Recorder>()));
            auto* gate = static_cast<Recorder*>(root.add(std::make_unique<Recorder>()));
            heard->x = gate->x = 5000;
            root.connect({keys->id, 0, heard->id, 0});
            root.connect({keys->id, 1, gate->id, 0});
            doc.changed(root);
            wait();
            // Press the first white key, slide to the next, and let go. The keys begin below
            // the title, 12 across from the edge of the box, and are 15 wide.
            move(at(420 + 12 + 7, 40 + 90));
            press(0, true);
            move(at(420 + 12 + 22, 40 + 90));
            press(0, false);
            CHECK((heard->got == Numbers{48, 50}) && (gate->got == Numbers{1, 1, 0}));
            CHECK(keys->x == 420);
            wait();
            // Up is more. 75 pixels is half of the knob's range.
            move(at(420 + 12 + 58, 200 + 50));
            press(0, true);
            move(at(420 + 12 + 58, 200 + 50 - 30));
            press(0, false);
            CHECK(std::fabs(knob->num("value") - 0.7) < 0.03 && knob->y == 200);
            wait();
            move(at(420 + 12 + 15, 340 + 40));
            press(0, true);
            press(0, false);
            CHECK(std::fabs(pad->num("x") - 0.1) < 0.02 && pad->num("y") > 0.8);
            wait();
            const size_t before = root.boxes.size();
            for (Box* b : {keys, knob, pad, (Box*)heard, (Box*)gate}) root.remove(b->id);
            CHECK(root.boxes.size() == before - 5);

            std::string code;
            CHECK(doc.read_code("sequencer", code));
            auto* page = static_cast<NotebookBox*>(add("notebook", 420, 40));
            doc.changed(root);
            frame();
            page->type(code);
            *page->setting("shows") = std::string("folded");
            wait();
            CHECK(page->is_box() && page->cells[0].entry.error.empty());
            const std::string pattern = page->str("pattern");
            move(at(420 + 12 + 8, 40 + 100));
            press(0, true);
            press(0, false);
            CHECK(page->str("pattern") != pattern && page->x == 420);
            wait();

            // Unfold it. A click on a cell's mark folds that cell, and a click on what's left
            // of it opens it again. A right-click is for the cell's menu, not the box's.
            CHECK(!page->resizable);
            *page->setting("shows") = std::string("page");
            frame();
            frame();
            CHECK(page->resizable && !page->cells[0].folded);
            auto press_escape = [&] {
                io.AddKeyEvent(ImGuiKey_Escape, true);
                frame();
                io.AddKeyEvent(ImGuiKey_Escape, false);
                frame();
            };
            const ImVec2 mark = at(420 + 12 + 5, 40 + 40);
            move(mark);
            press(0, true);
            press(0, false);
            CHECK(page->cells[0].folded && page->x == 420 && has(page->str("cells"), "(folded (code"));
            press(1, true);
            press(1, false);
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
            // The next click only puts the menu away.
            move(at(420 + 60, 20));
            press(0, true);
            press(0, false);
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0 && page->cells[0].folded);
            wait();
            move(at(420 + 12 + 60, 40 + 40));
            press(0, true);
            press(0, false);
            CHECK(!page->cells[0].folded && page->is_box());
            press_escape();
            press_escape();
            wait();

            // Taking a picture draws all of it, and does nothing else.
            const std::string now = doc.to_text(root);
            const ImVec2 usual = io.DisplaySize;
            for (int i = 0; i < 3; ++i) {
                io.DisplaySize = app.picture_size();
                ImGui::NewFrame();
                app.draw_picture();
                ImGui::Render();
            }
            CHECK(app.picture_size().x > 700 && app.picture_size().x < 3000);
            io.DisplaySize = usual;
            frame();
            frame();
            CHECK(doc.to_text(root) == now);
            root.remove(page->id);
            doc.changed(root);
            wait();
        }

        // Double-click a library box's title to edit its code, right here.
        {
            const std::string file = "library/test-only.scm", first = "(box (doc \"x\") (out y number) (on-start (emit y 1)))";
            struct Tidy { std::string file; ~Tidy() { std::filesystem::remove(file); } } tidy{file};
            std::ofstream(file) << first;
            Document& doc = app.doc;
            Box* b = doc.root->add(doc.make_box("test-only"));
            b->x = 420;
            b->y = 40;
            doc.changed(*doc.root);
            wait();
            move(at(420 + 20, 40 + 16));
            for (int i = 0; i < 2; ++i) {
                io.AddMouseButtonEvent(0, true);
                frame();
                io.AddMouseButtonEvent(0, false);
                frame();
            }
            for (int i = 0; i < 5; ++i) frame();
            // The cursor is already in the code. Go to the end and add a comment.
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_End, true);
            frame();
            io.AddKeyEvent(ImGuiKey_End, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
            io.AddInputCharactersUTF8(" ; hello");
            frame();
            frame();
            std::string text;
            CHECK(doc.read_code("test-only", text) && text == first);  // not until it's saved
            io.AddKeyEvent(ImGuiMod_Shift, true);
            io.AddKeyEvent(ImGuiKey_Enter, true);
            io.AddInputCharacter('\n');
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            io.AddKeyEvent(ImGuiMod_Shift, false);
            frame();
            CHECK(doc.read_code("test-only", text) && text == first + " ; hello");
            app.select_tab(0);
            frame();
            frame();
            doc.root->remove(b->id);
            doc.changed(*doc.root);
            wait();
        }

        // Double-click empty space, type a name, press Enter.
        move(at(500, 100));
        press(0, true);
        press(0, false);
        press(0, true);
        press(0, false);
        io.AddInputCharactersUTF8("group");
        frame();
        frame();
        io.AddKeyEvent(ImGuiKey_Enter, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Enter, false);
        frame();
        CHECK(app.doc.root->boxes.size() == 3 && app.doc.root->boxes.back()->inner());
        wait();

        // Double-click the new group box to open it.
        if (app.doc.root->boxes.back()->inner()) {
            Box* gb = app.doc.root->boxes.back().get();
            move(at(gb->x + 15, gb->y + 8));
            for (int i = 0; i < 2; ++i) { press(0, true); press(0, false); }
            wait();
        }

        // Make everything bigger, then put it back.
        chord(ImGuiKey_Equal);
        chord(ImGuiKey_Equal);
        CHECK(std::fabs(ui_scale() - 1.2f) < 0.001f && std::fabs(ImGui::GetStyle().FontSizeBase - 16.8f) < 0.01f);
        chord(ImGuiKey_Minus);
        CHECK(std::fabs(ui_scale() - 1.1f) < 0.001f);
        chord(ImGuiKey_0);
        CHECK(ui_scale() == 1);

        // A long answer in a notebook scrolls instead of stretching the box. Only Ctrl
        // and the wheel zoom.
        auto window = [&](const char* name) -> ImGuiWindow* {
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                if (w->Active && std::string(w->Name).find(name) != std::string::npos) return w;
            return nullptr;
        };
        auto enter = [&] {
            io.AddKeyEvent(ImGuiKey_Enter, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            frame();
            frame();
        };
        auto type = [&](const char* text) { io.AddInputCharactersUTF8(text); frame(); };
        auto shift_enter = [&] {
            io.AddKeyEvent(ImGuiMod_Shift, true);
            io.AddKeyEvent(ImGuiKey_Enter, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            io.AddKeyEvent(ImGuiMod_Shift, false);
            frame();
            frame();
        };
        {
            app.select_tab(0);
            auto* l = static_cast<NotebookBox*>(app.doc.root->add(app.doc.make_box("notebook")));
            l->x = 20;
            l->y = 330;
            app.doc.changed(*app.doc.root);
            l->type("(help)");
            for (int i = 0; i < 6; ++i) frame();
            ImGuiWindow* page = window("/contents");
            CHECK(page && page->Size.y == 320);
            if (page) {
                float size = page->Size.y;
                page->Scroll.y = 0;
                move(ImVec2(page->Pos.x + 100, page->Pos.y + 100));
                io.AddMouseWheelEvent(0, -3);
                for (int i = 0; i < 10; ++i) frame();
                CHECK(page->Scroll.y > 30 && page->Size.y == size);
                float at_rest = page->Scroll.y;
                io.AddKeyEvent(ImGuiMod_Ctrl, true);
                io.AddMouseWheelEvent(0, 1);
                for (int i = 0; i < 4; ++i) frame();
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                frame();
                CHECK(std::fabs(page->Size.y - 352) < 1.5f);  // zoomed in by a tenth
                CHECK(std::fabs(page->Scroll.y - at_rest) < 1);
            }
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddMouseWheelEvent(0, -1);  // zoom back out
            for (int i = 0; i < 4; ++i) frame();
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();

            // Open it as a page, and write in it with the keyboard.
            l->cells.clear();
            *l->setting("cells") = "((text \"# Title\\n\\nSome **bold** words, *slanted* ones, `code`,\\n- a list\\n1. a number\\n> quote\\n```\\n(code)\\n```\\n---\\n2 * 3 ** 4\"))";
            app.doc.changed(*app.doc.root);
            wait();
            ImVec2 title(origin.x + 40 + 20 + 15, origin.y + 40 + 330 + 12);
            move(title);
            for (int i = 0; i < 2; ++i) { press(0, true); press(0, false); }
            wait();
            page = window("/page");
            CHECK(page != nullptr);
            CHECK(l->cells.size() == 2 && l->cells[0].text);  // an empty cell is waiting
            if (page) {
                // Click in the empty cell: look for it down the page.
                float x = page->Pos.x + page->Size.x / 2;
                for (float y = page->Pos.y + 100; y < page->Pos.y + 640 && !io.WantTextInput; y += 8) {
                    if (l->cells[0].editing) break;
                    ImGui::GetCurrentContext()->HoveredWindow = nullptr;
                    move(ImVec2(x, y));
                    ImGuiWindow* w = ImGui::GetCurrentContext()->HoveredWindow;
                    if (!w || std::string(w->Name).find("##source") == std::string::npos) continue;
                    press(0, true);
                    press(0, false);
                }
                CHECK(io.WantTextInput);
                type("(define (f x)");
                enter();                  // stays in the cell, and indents
                type("(* x x))");
                shift_enter();            // runs it and goes to the next cell
                CHECK(l->cells[1].entry.source == "(define (f x)\n  (* x x))");
                type("(f 9)");
                shift_enter();
                frame();
                CHECK(l->cells.size() == 4 && l->cells[2].entry.result == "81");
                type("(list (slider 1 20) (toggle) (choice '(a b)) (show 'clock-1))");
                shift_enter();
                frame();
                CHECK(l->cells[3].controls.size() == 4 && l->cells[3].entry.error.empty());
                CHECK(app.doc.dirty);
            }
            // Moving about with the keyboard.
            auto key = [&](ImGuiKey k, bool ctrl = false) {
                io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
                io.AddKeyEvent(k, true);
                frame();
                io.AddKeyEvent(k, false);
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                for (int i = 0; i < 4; ++i) frame();
            };
            l->cells.clear();
            *l->setting("cells") = "((text \"one\\ntwo\") (code \"(+ 1\\n 2)\" \"\") (code \"5\" \"\"))";
            app.doc.changed(*app.doc.root);
            wait();
            // Type a letter to see where the cursor is.
            auto source = [&](size_t i) { return i < l->cells.size() ? l->cells[i].entry.source : "none"; };
            CHECK(l->cells.size() == 4);
            io.AddMousePosEvent(5, 5);
            io.AddMouseButtonEvent(0, true); frame(); io.AddMouseButtonEvent(0, false); frame();
            key(ImGuiKey_DownArrow);  // from nowhere, to the first
            CHECK(l->cells[0].editing);
            type("A");
            CHECK(source(0) == "Aone\ntwo");
            key(ImGuiKey_DownArrow);  // to its second line
            type("B");
            CHECK(source(0) == "Aone\ntBwo" || source(0) == "Aone\nBtwo" || source(0) == "Aone\ntwBo");
            key(ImGuiKey_DownArrow);  // and out of the bottom
            CHECK(!l->cells[0].editing);
            type("C");
            CHECK(source(1) == "C(+ 1\n 2)");
            key(ImGuiKey_DownArrow, true);  // straight past its second line
            type("D");
            CHECK(source(2) == "D5");
            key(ImGuiKey_UpArrow);  // arriving from below, at the end
            type("E");
            CHECK(source(1) == "C(+ 1\n 2)E");
            key(ImGuiKey_UpArrow, true);
            type("F");
            CHECK(l->cells[0].editing && source(0).back() == 'F');
            key(ImGuiKey_UpArrow, true);  // nowhere further to go
            CHECK(l->cells[0].editing);
            // Shift+Enter in text goes on to the next Scheme.
            shift_enter();
            frame();
            CHECK(!l->cells[0].editing);
            type("G");
            CHECK(source(1)[0] == 'G');

            // Change what an empty cell is, and back, and carry on typing in it.
            key(ImGuiKey_DownArrow, true);
            key(ImGuiKey_DownArrow, true);
            key(ImGuiKey_T, true);
            CHECK(l->cells.size() == 5 && l->cells[3].text && l->cells[3].editing && !l->cells[4].text);
            key(ImGuiKey_T, true);
            CHECK(l->cells.size() == 4 && !l->cells[3].text);
            key(ImGuiKey_T, true);
            type("# Hello");
            CHECK(source(3) == "# Hello" && l->cells[3].text);
            key(ImGuiKey_DownArrow);
            type("(+ 2 2)");
            shift_enter();
            frame();
            CHECK(l->cells[4].entry.result == "4");
            key(ImGuiKey_UpArrow, true);  // turning it back finds its answer still there
            key(ImGuiKey_T, true);
            CHECK(l->cells[4].text && source(4) == "(+ 2 2)");
            key(ImGuiKey_T, true);
            CHECK(!l->cells[4].text && l->cells[4].entry.result == "4");

            // Escape stops editing, but nothing written is lost.
            key(ImGuiKey_UpArrow, true);
            type("XYZ");
            std::string kept = source(3);
            CHECK(kept.find("XYZ") != std::string::npos);
            key(ImGuiKey_Escape);
            CHECK(!io.WantTextInput && source(3) == kept && !l->cells[3].editing);
            key(ImGuiKey_DownArrow);  // back to the same cell
            CHECK(l->cells[3].editing);
            key(ImGuiKey_Escape);

            // Emacs's keys. A * shows where the cursor is.
            {
                ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
                auto old_get = platform.Platform_GetClipboardTextFn;
                auto old_set = platform.Platform_SetClipboardTextFn;
                static std::string copied;
                copied.clear();
                platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* { return copied.c_str(); };
                platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* words) { copied = words; };
                const std::string keep = l->str("cells");
                auto start_with = [&](const std::string& cells) {
                    if (io.WantTextInput) key(ImGuiKey_Escape);
                    *l->setting("cells") = cells;
                    l->restored();
                    app.doc.changed(*app.doc.root);
                    wait();
                    io.AddMousePosEvent(5, 5);
                    io.AddMouseButtonEvent(0, true); frame(); io.AddMouseButtonEvent(0, false); frame();
                    key(ImGuiKey_DownArrow);
                    CHECK(io.WantTextInput);
                };
                enum { ctrl = 1, alt = 2, shift = 4 };
                auto hit = [&](int mods, ImGuiKey k) {
                    auto hold = [&](bool down) {
                        if (mods & ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, down);
                        if (mods & alt) io.AddKeyEvent(ImGuiMod_Alt, down);
                        if (mods & shift) io.AddKeyEvent(ImGuiMod_Shift, down);
                    };
                    hold(true);
                    io.AddKeyEvent(k, true);
                    // Some desktops send the letter as well.
                    if ((mods & alt) && k >= ImGuiKey_A && k <= ImGuiKey_Z) io.AddInputCharacter('a' + (k - ImGuiKey_A));
                    frame(); frame();
                    io.AddKeyEvent(k, false);
                    hold(false);
                    frame(); frame();
                };
                auto state = [&] { return ImGui::GetInputTextState(ImGui::GetActiveID()); };
                auto look = [&] {
                    std::string s = state() ? state()->GetText() : "nothing";
                    return state() ? s.insert(state()->GetCursorPos(), "*") : s;
                };
                auto chosen = [&]() -> std::string {
                    if (!state() || !state()->HasSelection()) return "";
                    const int a = state()->GetSelectionStart(), b = state()->GetSelectionEnd();
                    return std::string(state()->GetText()).substr(std::min(a, b), std::abs(a - b));
                };
                const size_t pages = app.doc.root->boxes.size();
                const bool was_dark = is_dark();
                start_with("((code \"(let ((x 1))\\n  (+ x \\\"\303\251\\\"))\\nend\" \"\") (code \"next\" \"\"))");
                CHECK(look() == "*(let ((x 1))\n  (+ x \"\303\251\"))\nend");

                // Moving. None of these are the field's or Glider's idea of the same key.
                hit(ctrl, ImGuiKey_E); CHECK(look().find("1))*\n") != std::string::npos);
                hit(ctrl, ImGuiKey_A); CHECK(look()[0] == '*' && chosen().empty());
                hit(ctrl, ImGuiKey_F); hit(ctrl, ImGuiKey_F); CHECK(look().substr(0, 4) == "(l*e");
                hit(ctrl, ImGuiKey_B); CHECK(look().substr(0, 4) == "(*le");
                hit(alt, ImGuiKey_F); CHECK(look().substr(0, 6) == "(let* ");
                hit(alt, ImGuiKey_B); CHECK(look().substr(0, 4) == "(*le");
                hit(ctrl, ImGuiKey_N); CHECK(look().find("\n * (+") != std::string::npos || look().find("\n* ") != std::string::npos);
                hit(ctrl, ImGuiKey_P); CHECK(look().substr(0, 4) == "(*le");
                hit(alt | shift, ImGuiKey_Period); CHECK(look().substr(look().size() - 4) == "end*");
                hit(ctrl, ImGuiKey_P); hit(ctrl, ImGuiKey_E);
                for (int i = 0; i < 4; ++i) hit(ctrl, ImGuiKey_B);
                CHECK(look().find("\"*\303\251\"") != std::string::npos);  // over both bytes of the accent
                hit(alt | shift, ImGuiKey_Comma); CHECK(look()[0] == '*');
                hit(ctrl | alt, ImGuiKey_F); CHECK(look().find("*\nend") != std::string::npos);
                hit(ctrl | alt, ImGuiKey_B); CHECK(look()[0] == '*');
                CHECK(app.doc.root->boxes.size() == pages && is_dark() == was_dark && look().size() == 31);

                // Off the end, into the next cell, and pressing it again too soon does no harm.
                hit(alt | shift, ImGuiKey_Period);
                io.AddKeyEvent(ImGuiMod_Ctrl, true);
                for (int i = 0; i < 4; ++i) { io.AddKeyEvent(ImGuiKey_N, true); frame(); io.AddKeyEvent(ImGuiKey_N, false); frame(); }
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                for (int i = 0; i < 4; ++i) frame();
                CHECK(app.doc.root->boxes.size() == pages && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && look() == "*");

                // Cutting. Several in a row make one piece, whichever way they go.
                start_with("((code \"one two\\nthree\\nfour (five six)\" \"\"))");
                hit(ctrl, ImGuiKey_K); hit(ctrl, ImGuiKey_K);
                CHECK(look() == "*three\nfour (five six)" && copied == "one two\n");
                hit(alt, ImGuiKey_F);
                hit(alt, ImGuiKey_Backspace);
                CHECK(look() == "*\nfour (five six)" && copied == "three");
                hit(alt, ImGuiKey_D);
                CHECK(look() == "* (five six)" && copied == "three\nfour");
                hit(ctrl | alt, ImGuiKey_K);
                CHECK(look() == "*" && copied == "three\nfour (five six)");
                // Putting it back, then trying the one before, and round again.
                hit(ctrl, ImGuiKey_Y); CHECK(look() == "three\nfour (five six)*");
                hit(alt, ImGuiKey_Y); CHECK(look() == "one two\n*");
                hit(ctrl, ImGuiKey_Slash); CHECK(look().find("three") != std::string::npos);
                hit(alt, ImGuiKey_Y); CHECK(look().find("three") != std::string::npos);  // too late now
                copied = "from\r\nelsewhere";
                hit(alt | shift, ImGuiKey_Comma);
                hit(ctrl, ImGuiKey_Y); CHECK(look().substr(0, 16) == "from\nelsewhere*t");
                hit(ctrl, ImGuiKey_A); hit(ctrl, ImGuiKey_D); CHECK(look().substr(0, 11) == "from\n*lsewh");
                CHECK(l->cells[0].entry.source.substr(0, 10) == "from\nlsewh" && is_dark() == was_dark);

                // Selecting, with our keys and with the arrows.
                start_with("((code \"one two (three four) five\" \"\"))");
                hit(ctrl, ImGuiKey_Space);
                hit(alt, ImGuiKey_F); CHECK(chosen() == "one");
                key(ImGuiKey_RightArrow); key(ImGuiKey_RightArrow); CHECK(chosen() == "one t");
                key(ImGuiKey_LeftArrow); CHECK(chosen() == "one ");
                hit(alt, ImGuiKey_W); CHECK(copied == "one " && chosen().empty() && look()[4] == '*');
                key(ImGuiKey_RightArrow); CHECK(chosen().empty());
                hit(ctrl, ImGuiKey_Space); hit(ctrl, ImGuiKey_E); hit(ctrl, ImGuiKey_G); CHECK(chosen().empty());
                hit(ctrl, ImGuiKey_A);
                hit(ctrl | alt, ImGuiKey_Space); hit(ctrl | alt, ImGuiKey_Space); hit(ctrl | alt, ImGuiKey_Space);
                CHECK(chosen() == "one two (three four)");
                hit(ctrl, ImGuiKey_W); CHECK(look() == "* five" && copied == "one two (three four)");
                hit(ctrl, ImGuiKey_W); CHECK(look() == "* five");  // nothing selected, nothing cut
                hit(alt, ImGuiKey_F); CHECK(look() == " five*" && chosen().empty());

                // In text, brackets and quotes mean nothing. Afterwards, the keys are Glider's.
                start_with("((text \"don't (stop\"))");
                hit(ctrl | alt, ImGuiKey_F); CHECK(look() == "don*'t (stop");
                key(ImGuiKey_Escape);
                hit(ctrl, ImGuiKey_D); CHECK(is_dark() != was_dark);
                hit(ctrl, ImGuiKey_D); CHECK(is_dark() == was_dark);

                platform.Platform_GetClipboardTextFn = old_get;
                platform.Platform_SetClipboardTextFn = old_set;
                *l->setting("cells") = keep;
                l->restored();
                app.doc.changed(*app.doc.root);
                wait();
            }

            // The page follows the cursor. Text is taller once it's been turned from source
            // into headings, which used to push the cell below it out of sight.
            {
                std::string keep = l->str("cells"), many = "(";
                for (int i = 0; i < 24; ++i) many += "(code \"" + std::to_string(i) + "\" \"\")";
                *l->setting("cells") = many + "(text \"# One\\n# Two\\n# Three\\n# Four\\n# Five\\n# Six\"))";
                app.doc.changed(*app.doc.root);
                wait();
                ImGuiWindow* page = window("/page");
                auto in_sight = [&] {
                    const ImGuiPlatformImeData& at = ImGui::GetCurrentContext()->PlatformImeData;  // where the cursor is
                    return io.WantTextInput && at.InputPos.y >= page->InnerRect.Min.y &&
                           at.InputPos.y + at.InputLineHeight <= page->InnerRect.Max.y;
                };
                CHECK(l->cells.size() == 26);
                for (int i = 0; i < 26 + 6; ++i) {
                    key(ImGuiKey_DownArrow);
                    CHECK(in_sight());
                }
                type("9");
                CHECK(source(25) == "9");  // we did get to the empty one
                for (int i = 0; i < 60; ++i) enter();  // a cell taller than the page
                CHECK(in_sight());
                for (int i = 0; i < 58; ++i) key(ImGuiKey_UpArrow);
                CHECK(in_sight());
                for (int i = 0; i < 12; ++i) key(ImGuiKey_UpArrow, true);
                CHECK(in_sight());
                // But the wheel can still look elsewhere.
                move(ImVec2(page->Pos.x + 20, page->Pos.y + 200));
                float was = page->Scroll.y;
                io.AddMouseWheelEvent(0, -4);
                wait();
                CHECK(page->Scroll.y > was + 50);
                key(ImGuiKey_Escape);
                *l->setting("cells") = keep;
                app.doc.changed(*app.doc.root);
                wait();
            }

            // One box lying on another. The page scrolls, so it's the awkward kind.
            app.select_tab(0);
            l->type("(help)");
            Box* top = put(*app.doc.root, "number", l->x + 60, l->y + 60);
            app.doc.changed(*app.doc.root);
            io.AddMousePosEvent(5, 5);
            wait();
            page = window("/contents");
            CHECK(page != nullptr);
            if (page) {
                // ImGui draws lists in this order, each on top of the last.
                ImDrawData* data = ImGui::GetDrawData();
                int under = -1, over = -1;
                ImVec2 on(origin.x + 40 + top->x + 20, origin.y + 40 + top->y + 12);
                move(on);
                ImGuiWindow* hit = ImGui::GetCurrentContext()->HoveredWindow;
                for (int i = 0; i < data->CmdLists.Size; ++i) {
                    if (data->CmdLists[i] == page->DrawList) under = i;
                    if (hit && data->CmdLists[i] == hit->DrawList) over = i;
                }
                CHECK(page->Rect().Contains(on));   // they really do overlap
                CHECK(under >= 0 && over > under);
                // Dragging the one on top moves that one alone.
                float x = top->x, lx = l->x;
                press(0, true);
                move(ImVec2(on.x + 30, on.y));
                press(0, false);
                CHECK(std::fabs(top->x - x - 30) < 1.5f && l->x == lx);
                // Out of sight, a box keeps its size.
                float tall = page->Size.y;
                l->y += 5000;
                wait();
                l->y -= 5000;
                frame();
                frame();
                page = window("/contents");
                CHECK(page && page->Size.y == tall);
            }
            app.doc.root->remove(top->id);
            app.doc.changed(*app.doc.root);
            wait();
            // Resize it by its corner.
            l->y = 40;  // so that the corner is on the screen
            wait();
            page = window("/contents");
            if (page) {
                auto corner = [&] { ImVec2 m = page->ParentWindow->Rect().Max; return ImVec2(m.x - 8 - 7, m.y - 8 - 7); };
                auto drag = [&](float x, float y) {
                    ImVec2 from = corner();
                    move(from);
                    press(0, true);
                    move(ImVec2(from.x + x / 2, from.y + y / 2));
                    move(ImVec2(from.x + x, from.y + y));
                    press(0, false);
                    wait();
                };
                const float x = l->x, w = l->num("width");
                app.doc.checkpoint();
                CHECK(l->num("height") == 0 && page->Size.y == 320);
                drag(60, -100);
                CHECK(std::fabs(l->num("width") - w - 60) < 2 && std::fabs(l->num("height") - 220) < 2 && l->x == x);
                CHECK(std::fabs(page->Size.y - 220) < 2 && std::fabs(page->Size.x - w - 60) < 2);
                drag(-2000, -2000);  // no smaller than is sensible
                CHECK(l->num("width") == min_box_width && l->num("height") == min_box_height);
                move(corner());
                for (int i = 0; i < 2; ++i) { press(0, true); press(0, false); }
                wait();
                CHECK(l->num("height") == 0 && page->Size.y == 320);
            }
            app.doc.root->remove(l->id);
            app.doc.changed(*app.doc.root);  // before the next frame, or the engine would run a dead box
            app.select_tab(0);
            for (int i = 0; i < 4; ++i) frame();
            CHECK(!window("/page"));  // its tab has gone too

            // A picture grows to fill its view, without needing to scroll, at any zoom.
            {
                Box* v = put(*app.doc.root, "view", 20, 330);
                auto grid = std::make_shared<Grid>();
                grid->width = 20;
                grid->height = 10;
                grid->cells.assign(200, 1);
                v->held[0] = GridPtr(grid);
                *v->setting("width") = 400.0;
                *v->setting("height") = 300.0;
                app.doc.changed(*app.doc.root);
                for (int i = 0; i < 6; ++i) frame();
                ImGuiWindow* box = nullptr;
                for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                    if (w->Active && std::string(w->Name).find("/box") != std::string::npos && std::fabs(w->Size.x - 440) < 2) box = w;
                CHECK(box && box->Size.y > 300);  // 400, with 12 and 8 each side
                float widest = 0;
                if (box)
                    for (const ImDrawVert& c : box->DrawList->VtxBuffer) widest = std::max(widest, c.pos.x - box->Pos.x - 20);
                CHECK(widest >= 399);
                CHECK(!window("/contents"));
                app.doc.root->remove(v->id);
                app.doc.changed(*app.doc.root);
                frame();
            }

            // A view scrolls too. Elsewhere, the wheel moves the canvas: up and down,
            // or sideways with Shift.
            Box* v = put(*app.doc.root, "view", 20, 330);
            std::string poem;
            for (int i = 0; i < 100; ++i) poem += "line\n";
            v->held[0] = poem;
            app.doc.changed(*app.doc.root);
            auto shown = [&]() -> ImGuiWindow* {
                for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                    if (w->Active && std::string(w->Name).find("/contents") != std::string::npos) return w;
                return nullptr;
            };
            for (int i = 0; i < 4; ++i) frame();
            ImGuiWindow* w = shown();
            CHECK(w && std::fabs(w->Size.y - 200) < 1.5f);
            if (w) {
                auto turn = [&](float by) {
                    io.AddMouseWheelEvent(0, by);
                    for (int i = 0; i < 10; ++i) frame();
                };
                ImVec2 was = w->Pos;
                move(ImVec2(w->Pos.x + 50, w->Pos.y + 50));
                turn(-2);
                CHECK(w->Scroll.y > 0 && w->Pos.y == was.y);
                move(ImVec2(960, 660));
                turn(1);
                CHECK(std::fabs(w->Pos.y - was.y - 60) < 1.5f && std::fabs(w->Pos.x - was.x) < 1.5f);
                io.AddKeyEvent(ImGuiMod_Shift, true);
                turn(-1);
                io.AddKeyEvent(ImGuiMod_Shift, false);
                frame();
                CHECK(std::fabs(w->Pos.x - was.x + 60) < 1.5f && std::fabs(w->Pos.y - was.y - 60) < 1.5f);
            }
            v->held[0] = 5.0;  // short again: back to an ordinary box
            for (int i = 0; i < 4; ++i) frame();
            CHECK(!shown());
            app.doc.root->remove(v->id);
            app.doc.changed(*app.doc.root);
            frame();
        }

        // Open the panel, type a line, and press Enter. An unfinished line doesn't run.
        size_t count = app.doc.root->boxes.size();
        chord(ImGuiKey_L);
        frame();
        app.select_tab(0);
        frame();
        frame();
        type("(add-box");
        enter();
        CHECK(app.doc.root->boxes.size() == count);
        type(" 'clock)");
        enter();
        CHECK(app.doc.root->boxes.size() == count + 1 && app.panel_page().entries.size() == 1);
        CHECK(app.panel_page().entries[0].source == "(add-box\n 'clock)" && app.panel_page().typed.empty());
        // The up arrow brings it back, ready to run again.
        io.AddKeyEvent(ImGuiKey_UpArrow, true);
        frame();
        io.AddKeyEvent(ImGuiKey_UpArrow, false);
        frame();
        CHECK(app.panel_page().typed == app.panel_page().entries[0].source);
        // So do Ctrl+N and Ctrl+P, as in Emacs.
        chord(ImGuiKey_N);
        CHECK(app.panel_page().typed.empty());
        chord(ImGuiKey_P);
        CHECK(app.panel_page().typed == app.panel_page().entries[0].source);
        enter();
        CHECK(app.doc.root->boxes.size() == count + 2);
        inspect("a list", ListPtr(std::make_shared<List>(List{1.0, "two", GridPtr(std::make_shared<Grid>())})));
        for (int i = 0; i < 5; ++i) frame();
        chord(ImGuiKey_L);

        app.request_quit();
        CHECK(!app.quit);  // unsaved changes: it must ask first
        frame();
    }
    ImGui::DestroyContext();
}

static void test_buffers() {
    {
        Studio s;
        auto eval = [&](const char* code) { return s.d.evaluate(s.p, code); };
        CHECK(eval("(let* ((a (buffer #(1 2))) (b (buffer-set a 1 3))) (list (= (buffer-ref a 1) 2) (= (buffer-ref b 1) 3)))").result == "(#t #t)");
        CHECK(!eval("(buffer '((1 2) (1)))").error.empty());
        CHECK(!eval("(load-wav \"build/no-such-wave.wav\")").error.empty());
        Box* a = s.add("osc", {{"freq", 220.0}});
        Box* b = s.add("osc", {{"freq", 440.0}});
        Box* take = s.add("write", {{"seconds", 0.2}});
        Box* play = s.add("sample", {{"mode", "loop"}, {"speed", 0.5}});
        Box* speaker = s.add("speaker");
        Box* start = s.add("button");
        CHECK(s.wire(a, 0, take, 0) && s.wire(b, 0, take, 1));
        CHECK(s.wire(start, 0, take, 2) && s.wire(take, 0, play, 2));
        CHECK(s.wire(play, 0, speaker, 0) && s.wire(play, 1, speaker, 1));
        s.play(0.1);
        start->fire = true;
        s.play(0.4);
        CHECK(eval("(buffer-length (value 'write-1 'data))").result == "9600");
        s.play(0.5);
        CHECK(s.strength(110) > 0.1);
        s.left = s.right;
        CHECK(s.strength(220) > 0.1 && s.strength(110) < 0.01);
    }
    for (auto file : {"examples/waves.glider", "examples/samples.glider"}) {
        Studio s;
        CHECK(s.d.open(file) && s.d.error.empty());
        s.d.allow_code();
        s.play(0.2);
        s.play(1);
        for (auto& box : s.d.root->boxes)
            if (auto* page = dynamic_cast<NotebookBox*>(box.get()))
                for (auto& cell : page->cells) CHECK(cell.entry.error.empty());
        CHECK(s.peak() > 0.01);
    }
}

// Look for trouble in every box, including those inside groups.
static void find_trouble(Group& p, const std::string& file) {
    auto fault = [&](const Box& b, const std::string& what) {
        if (what.empty()) return;
        std::printf("%s, %s: %s\n", file.c_str(), b.name.c_str(), what.c_str());
        ++failures;
    };
    for (auto& box : p.boxes) {
        if (auto* page = dynamic_cast<NotebookBox*>(box.get())) {
            fault(*box, page->problem());
            for (auto& cell : page->cells) fault(*box, cell.entry.error);
        } else if (auto* script = dynamic_cast<ScriptBox*>(box.get())) {
            fault(*box, script->problem());
        }
        if (Group* inner = box->inner()) find_trouble(*inner, file);
    }
}

// Whatever is in the examples folder must open, run and be silent or sane. New ones are
// found by themselves.
static void test_examples() {
    int count = 0;
    for (auto& entry : std::filesystem::directory_iterator("examples")) {
        if (entry.path().extension() != ".glider") continue;
        ++count;
        const std::string file = entry.path().string();
        Studio s;
        const bool opened = s.d.open(file) && s.d.error.empty();
        if (!opened) std::printf("%s: %s\n", file.c_str(), s.d.error.c_str());
        CHECK(opened);
        s.d.allow_code();
        s.play(1.5);
        find_trouble(*s.d.root, file);
        CHECK(std::isfinite(s.peak()) && s.peak() <= 1);
        CHECK(!s.d.dirty);  // merely watching it isn't a change
    }
    CHECK(count >= 19);
}

static void test_recorder() {
    std::filesystem::remove_all("build/test-recordings");
    Studio s;
    Box* osc = s.add("osc", {{"freq", 440.0}});
    Box* recorder = s.add("recorder", {{"folder", "build/test-recordings"}});
    CHECK(s.wire(osc, 0, recorder, 0));  // the left side only, so it's used for both
    s.play(0.2);
    s.d.evaluate(s.p, "(send '" + recorder->name + " 'record 1)");
    s.play(0.5);
    s.d.evaluate(s.p, "(send '" + recorder->name + " 'record 0)");
    s.play(0.1);
    s.d.evaluate(s.p, "(send '" + recorder->name + " 'record)");  // another, straight away
    s.play(0.1);
    s.p.remove(recorder->id);  // removing the box finishes the file
    s.d.changed(s.p);

    std::vector<std::string> files;
    for (auto& f : std::filesystem::directory_iterator("build/test-recordings")) files.push_back(f.path().string());
    CHECK(files.size() == 2);
    std::sort(files.begin(), files.end(), [](auto& a, auto& b) { return std::filesystem::file_size(a) > std::filesystem::file_size(b); });
    if (files.empty()) return;
    std::ifstream in(files[0], std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    const std::string wav = all.str();
    auto number = [&](size_t at) { uint32_t v; std::memcpy(&v, &wav[at], 4); return v; };
    CHECK(wav.compare(0, 4, "RIFF") == 0 && wav.compare(8, 8, "WAVEfmt ") == 0 && wav.compare(50, 4, "data") == 0);
    CHECK(number(4) == wav.size() - 8 && number(54) == wav.size() - 58 && number(24) == 48000 && number(46) == (wav.size() - 58) / 8);
    // Half a second, give or take a screen refresh, with nothing missing or out of place.
    const size_t frames = (wav.size() - 58) / 8;
    CHECK(frames >= 23000 && frames <= 25000);
    auto length = s.d.evaluate(s.p, "(buffer-length (load-wav \"" + files[0] + "\"))");
    CHECK(length.error.empty() && length.result == std::to_string(frames));
    Box* buffer = s.add("buffer", {{"file", files[0]}});
    s.play(0.1);
    CHECK(buffer->last_out[1].number() && *buffer->last_out[1].number() == frames);
    s.left.resize(frames);
    bool same = true;
    for (size_t i = 0; i < frames; ++i) {
        float pair[2];
        std::memcpy(pair, &wav[58 + i * 8], 8);
        s.left[i] = pair[0];
        same = same && pair[0] == pair[1];
    }
    CHECK(same && s.strength(440) > 0.5 && s.jump() < 0.07);
}

// The same sound, whether it's written in a file or on a page.
static void test_sound_pages() {
    Studio s;
    Box* number = s.add("number", {{"value", 330.0}});
    auto* n = static_cast<NotebookBox*>(s.add("notebook"));
    Box* speaker = s.add("speaker", {{"volume", 0.5}});
    s.play(0.1);
    n->type("(in freq signal 220 \"pitch\") (out sound signal \"it\") (sound sound (*~ 0.5 (osc~ freq)))");
    s.play(0.1);
    CHECK(s.p.connect({number->id, 0, n->id, in_key(n, "freq")}));
    CHECK(s.p.connect({n->id, out_key(n, "sound"), speaker->id, 0}));
    s.d.changed(s.p);
    s.play(0.3);
    s.play(0.5);
    CHECK(s.strength(330) > 0.1 && n->num("freq") == 330);
    // Change the code as it plays: the pitch stays, and there's no gap or click.
    rewrite(n, "(in freq signal 220 \"pitch\") (out sound signal \"it\") (sound sound (*~ 0.4 (osc~ (*~ 2 freq))))");
    s.play(0.2);
    CHECK(s.jump() < 0.05 && s.peak() > 0.1);
    s.play(0.5);
    CHECK(s.strength(660) > 0.1 && s.strength(330) < 0.01);

    // Undo and redo, over and over, mustn't upset the sound engine.
    s.d.checkpoint();
    for (int i = 0; i < 4; ++i) {
        s.d.undo();
        s.play(0.1);
        s.d.undo();
        s.play(0.1);
        s.d.redo();
        s.play(0.1);
    }
    for (float x : s.left)
        if (!std::isfinite(x)) { CHECK(!"finite"); break; }
}

// With no arguments, everything. Or name one part, so that `make test` can do them all at
// once: see TEST_PARTS in the Makefile.
int main(int argc, char** argv) {
    const std::string part = argc > 1 ? argv[1] : "";
    std::filesystem::create_directories("build");
    if (part.empty() || part == "rest") {
        test_selection_edits();
        test_run_once();
        test_types_and_loops();
        test_groups_library_and_files();
        test_stepping();
        test_events();
        test_time();
        test_library_edits();
        test_forgiving_loading();
        test_undo();
        test_scheme_boxes();
        test_hot_reload();
        test_runaways();
        test_scheme_time_and_beep();
        test_supplied_boxes();
        test_names();
        test_everything_is_documented();
        test_syntax();
    test_emacs();
        test_pages_as_boxes();
        test_page_cells();
        test_box_page_undo();
        test_library_code();
        test_controls();
        test_any_value();
        test_data_boxes();
        test_automata();
        test_help();
        test_images();
        test_recovery();
        test_noise();
        test_outdated();
        test_panel();
        test_drawing();
        test_fonts_match();
        test_letters_line_up();
        test_interface();
    }
    if (part.empty() || part == "sound") {
        test_sound_engine();
        test_sound_boxes();
        test_effects();
        test_sound_readings();
        test_synth();
        test_scheme_sound();
        test_sound_pages();
        test_buffers();
        test_recorder();
    }
    // These wait for some deliberately slow Scheme, so they have a part each.
    if (part.empty() || part == "notebook") test_notebook();
    if (part.empty() || part == "cells") test_notebook_cells();
    if (part.empty() || part == "examples") test_examples();
    std::printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
