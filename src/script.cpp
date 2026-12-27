// script.cpp - runs Scheme boxes using GNU Guile.
//
// THE ONE RULE. A Scheme error "throws" by jumping straight out of whatever was
// running, and C++ destructors are not called on the way. So no Scheme error may
// ever pass through our code. Every glider-... procedure we call catches errors
// itself and returns them as data, and Scheme never calls back into C++.
#include "script.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "imgui.h"
#include "theme.hpp"

namespace fs = std::filesystem;

// --------------------------------------------------------------- watchdog ---
// Exploring means writing loops that never end. We can't check the time from
// inside such a loop, so a second thread does: when a box has been running too
// long, it asks Guile to run a small procedure on the main thread as soon as
// possible (Guile checks for such requests in every loop and call). That procedure
// throws an error, which ends the loop.

static long long milliseconds() {
    using namespace std::chrono;
    return duration_cast<std::chrono::milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// When the current run must end, or 0 when nothing is running. "atomic" makes it
// safe for two threads to use the same variable.
static std::atomic<long long> deadline{0};

static SCM stop_if_late() {
    // Check again: the box may have finished just as the watchdog lost patience.
    long long d = deadline;
    if (d && milliseconds() > d) {
        deadline = 0;
        scm_throw(scm_from_utf8_symbol("glider-stop"), SCM_EOL);
    }
    return SCM_UNSPECIFIED;
}

class Watchdog {
public:
    Watchdog(SCM main_thread, SCM stopper) : main_thread(main_thread), stopper(stopper), thread([this] { watch(); }) {}
    ~Watchdog() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
        }
        bell.notify_one();
        thread.join();
    }

private:
    SCM main_thread, stopper;
    std::mutex mutex;
    std::condition_variable bell;  // lets one thread wake another
    bool quit = false;
    std::thread thread;  // last, so everything above exists before it starts

    void watch() {
        std::unique_lock<std::mutex> lock(mutex);
        // Look every 50 ms. Precision doesn't matter, and it costs nothing.
        while (!bell.wait_for(lock, std::chrono::milliseconds(50), [this] { return quit; })) {
            long long d = deadline;
            // A thread must be introduced to Guile before calling it.
            if (d && milliseconds() > d) scm_with_guile(bark, this);
        }
    }
    static void* bark(void* self) {
        auto* w = static_cast<Watchdog*>(self);
        scm_system_async_mark_for_thread(w->stopper, w->main_thread);
        return nullptr;
    }
};

TimeLimit::TimeLimit(int ms) { deadline = milliseconds() + ms; }
TimeLimit::~TimeLimit() { deadline = 0; }

// ---------------------------------------------------------------- starting ---

// The files in scheme/ are compiled into build/scheme/ by the Makefile. Find them
// relative to the program, so it doesn't matter where we were started from.
static std::string compiled_half(const std::string& name) {
    std::error_code ec;
    fs::path here = fs::read_symlink("/proc/self/exe", ec).parent_path();  // Linux: "which program am I?"
    for (fs::path folder : {here / "build/scheme", here / "scheme", fs::path("build/scheme")})
        if (fs::exists(folder / name, ec)) return (folder / name).string();
    return "";
}

static SCM load_half(void* path) { return scm_call_1(scm_c_public_ref("guile", "load-compiled"), *static_cast<SCM*>(path)); }
static SCM load_failed(void* why, SCM key, SCM args) {
    *static_cast<SCM*>(why) = scm_cons(key, args);
    return SCM_BOOL_F;
}

void start_scheme() {
    static bool started = false;
    if (started) return;
    started = true;
    scm_init_guile();

    for (const char* name : {"glider.go", "listener.go"}) {  // listener needs glider
        std::string file = compiled_half(name);
        if (file.empty()) {
            std::fprintf(stderr, "cannot find build/scheme/%s; run make\n", name);
            std::exit(1);
        }
        SCM path = to_scheme_text(file), why = SCM_BOOL_F;
        scm_c_catch(SCM_BOOL_T, load_half, &path, load_failed, &why, nullptr, nullptr);
        if (scm_is_true(why)) {
            std::fprintf(stderr, "cannot load %s: ", file.c_str());
            scm_display(why, scm_current_error_port());
            std::fprintf(stderr, "\n");
            std::exit(1);
        }
    }

    SCM stopper = scm_gc_protect_object(scm_c_make_gsubr("glider-stop!", 0, 0, 0, (void*)stop_if_late));
    static Watchdog watchdog(scm_gc_protect_object(scm_current_thread()), stopper);
}

SCM scheme_procedure(const char* name) { return scm_c_public_ref("glider", name); }
SCM listener_procedure(const char* name) { return scm_c_public_ref("glider listener", name); }

// ------------------------------------------------------- translating values ---

SCM to_scheme_text(const std::string& s) {
    // Turn any broken characters into "?", rather than raising an error.
    return scm_from_stringn(s.data(), s.size(), "UTF-8", SCM_FAILED_CONVERSION_QUESTION_MARK);
}

std::string from_scheme_text(SCM s) {
    if (!scm_is_string(s)) return "";
    size_t length = 0;
    char* c = scm_to_utf8_stringn(s, &length);  // Guile hands us memory we must free
    std::string out(c, length);
    std::free(c);
    return out;
}

static SCM bang_symbol() {
    static SCM bang = scm_gc_protect_object(scm_from_utf8_symbol("bang"));
    return bang;
}

SCM to_scheme(const Value& v) {
    if (auto* n = v.number()) return scm_from_double(*n);
    if (auto* t = v.text()) return to_scheme_text(*t);
    if (auto* l = v.list()) {
        // Build the list from the back: adding to the front is all a linked list
        // is good at.
        SCM out = SCM_EOL;
        for (size_t i = (*l)->size(); i-- > 0;) out = scm_cons(to_scheme((**l)[i]), out);
        return out;
    }
    if (auto* g = v.grid()) {
        // A private copy, so the box may scribble on it.
        const Grid& grid = **g;
        SCM cells = scm_c_make_bytevector(grid.cells.size());
        if (!grid.cells.empty()) std::copy(grid.cells.begin(), grid.cells.end(), (uint8_t*)SCM_BYTEVECTOR_CONTENTS(cells));
        return scm_vector(scm_list_3(scm_from_int(grid.width), scm_from_int(grid.height), cells));
    }
    if (auto* t = v.thing()) return (*t)->it.get();
    return bang_symbol();
}

Value from_scheme(SCM s) {
    if (scm_is_real(s)) return scm_to_double(s);
    if (scm_is_string(s)) return from_scheme_text(s);
    if (scm_is_pair(s) || scm_is_null(s)) {
        auto list = std::make_shared<List>();
        for (; scm_is_pair(s); s = scm_cdr(s)) list->push_back(from_scheme(scm_car(s)));
        return ListPtr(std::move(list));
    }
    if (scm_is_vector(s)) {
        auto grid = std::make_shared<Grid>();
        grid->width = scm_to_int(scm_c_vector_ref(s, 0));
        grid->height = scm_to_int(scm_c_vector_ref(s, 1));
        SCM cells = scm_c_vector_ref(s, 2);
        const uint8_t* bytes = (const uint8_t*)SCM_BYTEVECTOR_CONTENTS(cells);
        grid->cells.assign(bytes, bytes + SCM_BYTEVECTOR_LENGTH(cells));
        return GridPtr(std::move(grid));
    }
    if (scm_is_symbol(s)) return Bang{};  // the only symbol value->plain lets through
    return ThingPtr(std::make_shared<Thing>(s));
}

std::string thing_text(const Thing& t) {
    if (t.text.empty()) {
        static SCM show = listener_procedure("glider-show");
        TimeLimit limit(run_limit);
        t.text = from_scheme_text(scm_call_1(show, t.it.get()));
    }
    return t.text;
}

bool same_value(const Value& a, const Value& b) {
    if (a.list() && b.list()) return *a.list() == *b.list();
    if (a.grid() && b.grid()) return *a.grid() == *b.grid();
    if (a.thing() && b.thing()) return *a.thing() == *b.thing();
    return same_setting(a, b) || (a.is_bang() && b.is_bang());
}

static SCM item(SCM vector, int n) { return scm_c_vector_ref(vector, n); }
static SCM nth(SCM list, int n) {
    while (n-- > 0) list = scm_cdr(list);
    return scm_car(list);
}
static std::string symbol_name(SCM s) { return from_scheme_text(scm_symbol_to_string(s)); }

// ----------------------------------------------------------------- scripts ---

static Type type_called(const std::string& name) {
    if (name == "bang") return Type::Bang;
    if (name == "number") return Type::Number;
    if (name == "text") return Type::Text;
    if (name == "list") return Type::List;
    if (name == "grid") return Type::Grid;
    return Type::Any;
}

// Read and compile the file. If it's faulty, everything stays as it was except
// for `error`.
static void load(Script& script) {
    std::ifstream in(script.file, std::ios::binary);
    std::ostringstream source;
    source << in.rdbuf();

    static SCM loader = scheme_procedure("glider-load");
    SCM result;
    {
        TimeLimit limit(load_limit);
        result = scm_call_2(loader, to_scheme_text(script.name + ".scm"), to_scheme_text(source.str()));
    }
    if (scm_is_true(scm_car(result))) {
        script.error = from_scheme_text(scm_car(result));
        return;
    }
    SCM d = scm_cdr(result);
    script.error.clear();
    script.definition = Kept(item(d, 0));
    script.version++;

    // Ports are identified by a number made from their name, so that adding or
    // reordering them in the file doesn't rewire anybody's patch.
    script.inputs.clear();
    for (SCM l = item(d, 1); scm_is_pair(l); l = scm_cdr(l)) {
        std::string name = from_scheme_text(nth(scm_car(l), 0));
        script.inputs.push_back({port_key(name), name, type_called(symbol_name(nth(scm_car(l), 1))),
                                 (bool)scm_is_true(nth(scm_car(l), 2)), Flow::Auto,
                                 from_scheme_text(nth(scm_car(l), 3))});
    }
    script.outputs.clear();
    for (SCM l = item(d, 2); scm_is_pair(l); l = scm_cdr(l)) {
        std::string name = from_scheme_text(nth(scm_car(l), 0));
        Type type = type_called(symbol_name(nth(scm_car(l), 1)));
        std::string flow = symbol_name(nth(scm_car(l), 2));
        Flow f = flow == "event" || (flow == "auto" && type == Type::Bang) ? Flow::Event
                 : flow == "value"                                         ? Flow::Value
                                                                           : Flow::Auto;
        script.outputs.push_back({port_key(name), name, type, true, f, from_scheme_text(nth(scm_car(l), 3))});
    }
    script.knobs.clear();
    for (SCM l = item(d, 3); scm_is_pair(l); l = scm_cdr(l)) {
        SCM s = scm_car(l);
        Value start = from_scheme(nth(s, 1));
        if (!start.number() && !start.text()) start = 0.0;
        script.knobs.push_back({{from_scheme_text(nth(s, 0)), start, from_scheme_text(nth(s, 3))}, (bool)scm_is_true(nth(s, 2))});
    }
    script.has_face = scm_is_true(item(d, 4));
    script.has_mouse = scm_is_true(item(d, 5));
    script.about = from_scheme_text(item(d, 6));
}

// Has the file been written since we last read it? Notes the new stamp if so.
static bool touched(Script& script) {
    std::error_code ec;
    auto time = fs::last_write_time(script.file, ec);
    if (ec) return false;  // deleted, or being replaced: carry on with what we have
    long long stamp = time.time_since_epoch().count();
    long long size = (long long)fs::file_size(script.file, ec);
    if (ec || (stamp == script.stamp && size == script.size)) return false;
    script.stamp = stamp;
    script.size = size;
    return true;
}

std::unique_ptr<Box> Scripts::make(const std::string& name) {
    auto it = loaded.find(name);
    if (it == loaded.end()) {
        // A patch file must not be able to run code from outside the library.
        std::error_code ec;
        std::string file = folder + "/" + name + ".scm";
        if (!valid_library_name(name) || !fs::is_regular_file(file, ec)) return nullptr;
        start_scheme();
        auto script = std::make_shared<Script>();
        script->name = name;
        script->file = file;
        touched(*script);
        load(*script);
        it = loaded.emplace(name, script).first;
    }
    auto box = std::make_unique<ScriptBox>(it->second);
    box->type_name = name;
    return box;
}

std::vector<std::string> Scripts::names() const {
    std::vector<std::string> names;
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(folder, ec)) {
        std::string name = entry.path().stem().string();
        if (entry.path().extension() == ".scm" && valid_library_name(name)) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string Scripts::about(const std::string& name) {
    // The menu asks every frame, so only look again if the file has changed.
    std::error_code ec;
    long long stamp = fs::last_write_time(folder + "/" + name + ".scm", ec).time_since_epoch().count();
    auto& known = abouts[name];
    if (known.first != stamp) {
        static SCM reader = listener_procedure("glider-about");
        TimeLimit limit(run_limit);
        known = {stamp, from_scheme_text(scm_call_1(reader, to_scheme_text(name)))};
    }
    return known.second;
}

bool Scripts::refresh() {
    bool any = false;
    for (auto& entry : loaded)
        if (touched(*entry.second)) {
            load(*entry.second);
            any = true;
        }
    return any;
}

// --------------------------------------------------------------- one box ---

ScriptBox::ScriptBox(std::shared_ptr<Script> s) : script(std::move(s)) {
    fire = true;  // so that on-start runs
    update();
}

void ScriptBox::update() {
    if (version == script->version) return;
    bool first = version == 0;
    version = script->version;

    // 1. New ports and settings. Settings keep their value if the name survives.
    about = script->about;
    inputs = script->inputs;
    outputs = script->outputs;
    std::vector<Setting> old = std::move(settings);
    settings.clear();
    for (auto& knob : script->knobs) {
        settings.push_back(knob.setting);
        for (auto& s : old)
            // Only if it's still the same sort of thing (number or text).
            if (s.name == knob.setting.name && s.value.data.index() == knob.setting.value.data.index())
                settings.back().value = s.value;
    }

    // 2. New Scheme variables, with the old state copied over.
    create(first ? SCM_BOOL_F : instance.get());
    if (first) starting = true;
    fire = true;
}

void ScriptBox::restart() {
    if (broken()) return;
    due = -1;
    starting = true;
    fire = true;
    create(SCM_BOOL_F);
}

void ScriptBox::create(SCM old_instance) {
    static SCM maker = scheme_procedure("glider-new"), carry = scheme_procedure("glider-carry");
    SCM file = to_scheme_text(script->name + ".scm");
    SCM values = SCM_EOL;
    for (size_t i = settings.size(); i-- > 0;) values = scm_cons(to_scheme(settings[i].value), values);

    error.clear();
    halted = false;
    redraw = true;
    given.clear();  // the new variables are empty, so send every input again
    known = settings;

    TimeLimit limit(run_limit);
    SCM result = scm_call_3(maker, file, script->definition.get(), values);
    if (scm_is_true(scm_car(result))) {
        error = from_scheme_text(scm_car(result));
        // Hold on to the old variables, so their state is there for the next try.
        halted = true;
        return;
    }
    SCM fresh = scm_cdr(result);
    if (scm_is_true(old_instance)) {
        SCM carried = scm_call_3(carry, file, old_instance, fresh);
        if (scm_is_true(scm_car(carried))) error = from_scheme_text(scm_car(carried));
    }
    instance = Kept(fresh);
}

// List the inputs and settings that Scheme hasn't heard about yet, including inputs
// that are only stored and so never ran us: ((index . value) ...).
SCM ScriptBox::news() {
    SCM list = SCM_EOL;
    for (size_t i = 0; i < inputs.size(); ++i) {
        const Value* v = input(inputs[i].key);
        if (!v) continue;
        auto seen = given.find(inputs[i].key);
        if (seen != given.end() && same_value(seen->second, *v)) continue;
        given[inputs[i].key] = *v;
        list = scm_cons(scm_cons(scm_from_size_t(i), to_scheme(*v)), list);
    }
    for (size_t i = 0; i < settings.size() && i < known.size(); ++i) {
        if (same_setting(settings[i].value, known[i].value)) continue;
        known[i] = settings[i];
        list = scm_cons(scm_cons(scm_from_size_t(inputs.size() + i), to_scheme(settings[i].value)), list);
    }
    return list;
}

// Operations: 0 inputs or settings arrived, 1 start, 2 wake, 3 press, 4 drag,
// 5 release. The same numbers appear in glider-run.
void ScriptBox::run(Context& ctx, int operation, SCM arrived, double x, double y) {
    if (halted || !instance) return;
    static SCM runner = scheme_procedure("glider-run");
    // 1. Run it.
    SCM result;
    {
        SCM args[] = {to_scheme_text(script->name + ".scm"), instance.get(), scm_from_int(operation),
                      news(), arrived, scm_from_double(ctx.now()), scm_from_double(x), scm_from_double(y)};
        TimeLimit limit(run_limit);
        result = scm_call_n(runner, args, 8);
    }
    redraw = true;

    // 2. Did it go wrong?
    error = from_scheme_text(item(result, 0));
    if (scm_is_true(item(result, 1))) halted = true;

    // 3. Do what it asked for, even if it failed part-way.
    for (SCM l = item(result, 2); scm_is_pair(l); l = scm_cdr(l)) {
        size_t which = scm_to_size_t(scm_caar(l));
        if (which < outputs.size()) ctx.emit(outputs[which].key, from_scheme(scm_cdar(l)));
    }
    if (scm_is_true(item(result, 3))) {
        due = scm_to_double(item(result, 3));
        ctx.wake_at(due);
    }

    // 4. The box may have changed its own settings with set!.
    size_t i = 0;
    for (SCM l = item(result, 4); scm_is_pair(l) && i < settings.size(); l = scm_cdr(l), ++i) {
        Value v = from_scheme(scm_car(l));
        if (same_setting(v, settings[i].value)) continue;
        settings[i].value = known[i].value = v;
        if (operation >= 3) changed_by_mouse = true;
    }
}

void ScriptBox::process(Context& ctx) {
    SCM triggered = SCM_EOL;
    for (size_t i = 0; i < inputs.size(); ++i)
        if (arrived.count(inputs[i].key)) triggered = scm_cons(scm_from_size_t(i), triggered);
    run(ctx, 0, triggered);
}

void ScriptBox::wake(Context& ctx) {
    if (halted || !instance) return;
    // 1. Settings edited by the user count as arrivals, so (on size ...) works.
    SCM changed = SCM_EOL;
    for (size_t i = 0; i < settings.size() && i < known.size(); ++i)
        if (!same_setting(settings[i].value, known[i].value))
            changed = scm_cons(scm_from_size_t(inputs.size() + i), changed);
    if (starting) {
        starting = false;
        run(ctx, 1, SCM_EOL);
    }
    if (scm_is_pair(changed)) run(ctx, 0, changed);

    // 2. The mouse.
    while (!mouse.empty()) {
        Mouse m = mouse.front();
        mouse.pop_front();
        run(ctx, 3 + m.kind, SCM_EOL, m.x, m.y);
    }

    // 3. A wake-up we asked for. (We may be here for one of the reasons above
    //    instead, with the alarm still to come.)
    if (due >= 0 && ctx.now() >= due - 1e-9) {
        due = -1;
        run(ctx, 2, SCM_EOL);
    }
}

// ------------------------------------------------------------------ faces ---

void ScriptBox::record_face() {
    redraw = false;
    static SCM drawer = scheme_procedure("glider-draw");
    SCM result;
    {
        TimeLimit limit(run_limit);
        result = scm_call_2(drawer, to_scheme_text(script->name + ".scm"), instance.get());
    }
    if (scm_is_true(item(result, 0))) error = from_scheme_text(item(result, 0));
    if (scm_is_true(item(result, 1))) halted = true;
    // A daft size would upset the canvas.
    face_width = (float)std::clamp(scm_to_double(item(result, 2)), 0.0, 4000.0);
    face_height = (float)std::clamp(scm_to_double(item(result, 3)), 0.0, 4000.0);
    shapes.clear();
    for (SCM l = item(result, 4); scm_is_pair(l); l = scm_cdr(l)) {
        SCM s = scm_car(l);
        auto f = [&](int n) { return (float)scm_to_double(item(s, n)); };
        shapes.push_back({scm_to_int(item(s, 0)), f(1), f(2), f(3), f(4), scm_to_int(item(s, 5)),
                          scm_to_int(item(s, 6)), from_scheme(item(s, 7))});
    }
}

static ImU32 colour(int n) { return n == 1 ? theme().ink : n == 2 ? theme().ink3 : theme().paper; }

void ScriptBox::paint_face(float zoom) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImVec2 size(std::max(1.0f, face_width * zoom), std::max(1.0f, face_height * zoom));
    auto place = [&](float x, float y) { return ImVec2(at.x + x * zoom, at.y + y * zoom); };

    // 1. Play back the recording, not letting it spill over the edges. (One extra
    //    pixel, so that an outline drawn right at the edge survives.)
    draw->PushClipRect(ImVec2(at.x - 1, at.y - 1), ImVec2(at.x + size.x + 1, at.y + size.y + 1), true);
    for (const Shape& s : shapes) {
        ImVec2 p = place(s.a, s.b);
        if (s.kind == 0 && s.stroke) draw->AddLine(p, place(s.c, s.d), colour(s.stroke));
        if (s.kind == 1) {
            ImVec2 q = place(s.a + s.c, s.b + s.d);
            if (s.fill) draw->AddRectFilled(p, q, colour(s.fill));
            if (s.stroke) draw->AddRect(p, q, colour(s.stroke));
        }
        if (s.kind == 2) {
            if (s.fill) draw->AddCircleFilled(p, s.c * zoom, colour(s.fill));
            if (s.stroke) draw->AddCircle(p, s.c * zoom, colour(s.stroke));
        }
        if (s.kind == 3 && s.extra.text()) draw->AddText(p, colour(s.fill ? s.fill : 1), s.extra.text()->c_str());
        if (s.kind == 4 && s.extra.grid()) draw_grid(**s.extra.grid(), p, s.c * zoom, s.d * zoom);
    }
    draw->PopClipRect();

    // 2. Without mouse handlers, leave the face as somewhere to drag the box by.
    if (!script->has_mouse) {
        ImGui::Dummy(size);
        return;
    }
    // 3. An invisible button does the hard part: once pressed, it keeps receiving
    //    the mouse even if it strays outside.
    ImGui::InvisibleButton("face", size);
    ImVec2 m = ImGui::GetIO().MousePos;
    double x = (m.x - at.x) / zoom, y = (m.y - at.y) / zoom;
    bool moved = x != mouse_x || y != mouse_y;
    if (ImGui::IsItemActivated()) mouse.push_back({0, x, y});
    else if (ImGui::IsItemActive() && moved) mouse.push_back({1, x, y});
    if (ImGui::IsItemDeactivated()) mouse.push_back({2, x, y});
    mouse_x = x;
    mouse_y = y;
    if (!mouse.empty()) fire = true;
}

bool ScriptBox::draw_face(float zoom) {
    bool changed = false;
    // 1. Settings, unless the script asked for them to be hidden.
    if (!broken())
        for (size_t i = 0; i < settings.size() && i < script->knobs.size(); ++i) {
            if (!script->knobs[i].shown) continue;
            const char* name = settings[i].name.c_str();
            changed |= settings[i].value.text() ? text_widget(*this, name, zoom) : number_widget(*this, name, zoom);
        }

    // 2. The script's own drawing.
    if (instance && script->has_face) {
        if (redraw && !halted) record_face();
        paint_face(zoom);
    }

    // 3. Anything wrong: with the file as it is now, or with the last run.
    const std::string& problem = script->error.empty() ? error : script->error;
    if (!problem.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 220 * zoom);
        ImGui::PushStyleColor(ImGuiCol_Text, theme().ink2);
        ImGui::TextUnformatted(problem.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }

    // A mouse handler may have altered a setting since the last frame.
    changed |= changed_by_mouse;
    changed_by_mouse = false;
    return changed;
}
