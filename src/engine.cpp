// engine.cpp
//
// Everything happens in "waves". A wave is one instant of document time: some boxes
// wake up, and whatever they send ripples downstream until nothing is left to do.
//
// RUN ONCE. If one change reaches a box by two routes, the box runs once, after
// both have arrived. The trick is to number ("rank") every box so that a box
// always has a higher number than everything feeding it, then always run the
// lowest-numbered waiting box first. This is called a "topological sort".
//
// EVENTS. A chord is three events at the same instant, so they share one wave.
// They queue up at each input, and the box runs once per event.
//
// TIME. The screen refreshes about every 16 ms, which is far too coarse for
// music. So each step() catches up on everything due since the last one, one wave
// per due time, and each wave is told the exact time it was due. This is known as
// "discrete event simulation".
#include "engine.hpp"

#include <algorithm>

class Engine::Run : public Context {
public:
    Engine& engine;
    Box* current = nullptr;
    bool by_event = false;  // is the current box running because of an event?
    double time, end;  // when this is meant to be happening, and when it really is
    bool hand;
    Run(Engine& e, double t, double end, bool hand) : engine(e), time(t), end(end), hand(hand) {}
    bool by_hand() const override { return hand; }
    double now() const override { return time; }
    double late() const override { return std::max(0.0, end - time); }

    void wake_at(double when) override {
        // Always at least a little in the future. Otherwise a box that asked for
        // "now" every time would keep us in this instant for ever.
        engine.wakes[current] = std::max(when, time + 0.0005);
    }

    void emit(int output_key, Value v) override {
        Flow flow = Flow::Auto;
        for (const Port& p : current->outputs)
            if (p.key == output_key) flow = p.flow;
        bool event = flow == Flow::Event || (flow == Flow::Auto && by_event);

        auto& trace = current->traces[output_key];
        if (trace.recent.size() == 64) trace.recent.pop_front();
        trace.recent.push_back({time, engine.sequence, event, v.number() ? std::optional<double>(*v.number()) : std::nullopt});
        auto& node = engine.nodes[current];
        trace.inputs.clear();
        for (int key : current->arrived) {
            auto& origin = trace.inputs[key];
            origin = node.origins[key];
            const Value* input = current->input(key);
            if (input && (input->number() || input->is_bang())) origin += "  (" + brief(*input) + ")";
        }
        const auto source = output_path(*current, output_key);
        current->last_out[output_key] = v;
        for (const Edge& e : node.edges) {
            if (e.out_key != output_key) continue;
            if (e.delayed)
                engine.later.push_back({e.to, e.in_key, v, event, source});
            else
                engine.deliver(e.to, e.in_key, v, event, source);
        }
    }
};

void Engine::deliver(Box* to, int in_key, const Value& v, bool event, const std::string& source) {
    Node& node = nodes[to];
    if (event) {
        node.events[in_key].push_back({v, source});  // join the queue
    } else {
        to->held[in_key] = v;  // replace whatever was there
        node.origins[in_key] = source;
        node.values.insert(in_key);
    }
    for (const Port& p : to->inputs)
        if (p.key == in_key && p.triggers) pending.insert({node.rank, to});
}

// Gather every ordinary box, including those buried inside groups.
void Engine::collect(Group& p) {
    for (auto& b : p.boxes) {
        if (Group* in = b->inner())
            collect(*in);
        else if (b->type_name != "in" && b->type_name != "out") {
            nodes[b.get()] = {};
            order.push_back(b.get());
        }
    }
}

// Follow one wire until it reaches real boxes, stepping into and out of groups.
void Engine::resolve(Group& p, const Wire& w, std::vector<Edge>& out, int out_key,
                     std::set<std::pair<Box*, int>>& seen) {
    Box* to = p.find(w.to_box);
    if (!to) return;
    // Guard against a loop made only of pass-through ports, which would recurse
    // for ever.
    if (!seen.insert({to, w.to_key}).second) return;

    if (Group* inside = to->inner()) {
        // Entering a group: the port key is the id of the "in" box inside.
        for (const Wire& next : inside->wires)
            if (next.from_box == w.to_key) resolve(*inside, next, out, out_key, seen);
    } else if (to->type_name == "out") {
        // Leaving a group: carry on from the matching port on the outside.
        GroupBox* owner = p.owner;
        if (!owner || !owner->parent) return;  // an "out" in the document itself goes nowhere
        for (const Wire& next : owner->parent->wires)
            if (next.from_box == owner->id && next.from_key == to->id)
                resolve(*owner->parent, next, out, out_key, seen);
    } else {
        out.push_back({out_key, to, w.to_key});
    }
}

// "Depth-first search": walk downstream as far as possible before backing up.
// If we meet a box that is still in progress, we have gone round in a circle,
// so that edge is marked "delayed" to break the loop.
void Engine::visit(Box* b, std::vector<Box*>& finished) {
    Node& n = nodes[b];
    n.visit = 1;
    for (Edge& e : n.edges) {
        int state = nodes[e.to].visit;
        if (state == 1) e.delayed = true;
        if (state == 0) visit(e.to, finished);
    }
    n.visit = 2;
    finished.push_back(b);
}

void Engine::rebuild(Group& root) {
    // 1. Forget the old graph. Values waiting on a loop, and wake-up requests, are
    //    kept only if their box still exists.
    std::vector<Delivery> old_later = std::move(later);
    later.clear();
    nodes.clear();
    order.clear();
    pending.clear();

    // 2. Find all the real boxes.
    collect(root);

    // 3. Work out where each box's wires really end up. We need each box's
    //    enclosing group, so walk the groups again.
    std::vector<Group*> groups{&root};
    for (size_t i = 0; i < groups.size(); ++i) {
        Group& p = *groups[i];
        for (auto& b : p.boxes)
            if (b->inner()) groups.push_back(b->inner());
        for (const Wire& w : p.wires) {
            Box* from = p.find(w.from_box);
            if (!from || !nodes.count(from)) continue;  // pass-throughs are handled by resolve
            std::set<std::pair<Box*, int>> seen;
            resolve(p, w, nodes[from].edges, w.from_key, seen);
        }
    }

    //    Sound has an engine of its own, so hand its wires over to that. They mustn't stay
    //    here: a loop of sound is no reason to hold up any numbers.
    sounds.clear();
    for (Box* from : order) {
        if (!from->unit) continue;
        from->plug_in();
        auto is_signal = [](const std::vector<Port>& ports, int key) {
            for (const Port& p : ports)
                if (p.key == key) return p.type == Type::Signal;
            return false;
        };
        std::vector<Edge> others;  // a Scheme box can send ordinary things too
        for (const Edge& e : nodes[from].edges) {
            if (!is_signal(from->outputs, e.out_key)) {
                others.push_back(e);
            } else if (e.to->unit && is_signal(e.to->inputs, e.in_key)) {
                const auto a = from->sound_port(true, e.out_key), b = e.to->sound_port(false, e.in_key);
                if (a.unit && b.unit) sounds.push_back({a.unit, a.number, b.unit, b.number});
            }
        }
        nodes[from].edges = std::move(others);
    }
    connect_sounds();

    // 4. Topological sort. Boxes finish in "furthest downstream first" order,
    //    so numbering them backwards gives sources the lowest ranks.
    std::vector<Box*> finished;
    for (Box* b : order)
        if (nodes[b].visit == 0) visit(b, finished);
    int rank = 0;
    for (auto it = finished.rbegin(); it != finished.rend(); ++it) nodes[*it].rank = rank++;

    // 5. A freshly plugged wire gets the source's latest value straight away,
    //    which makes exploring much nicer. Bangs are events, so they aren't
    //    replayed, and nor is any output that declares itself an event.
    decltype(known) current;
    for (Box* from : order) {
        for (const Edge& e : nodes[from].edges) {
            auto link = std::make_pair(std::make_pair(from, e.out_key), std::make_pair(e.to, e.in_key));
            current.insert(link);
            auto last = from->last_out.find(e.out_key);
            bool event = false;
            for (const Port& p : from->outputs)
                if (p.key == e.out_key) event = p.flow == Flow::Event;
            if (!known.count(link) && !event && last != from->last_out.end() && !last->second.is_bang())
                later.push_back({e.to, e.in_key, last->second, false, output_path(*from, e.out_key)});
        }
    }
    known = std::move(current);
    for (auto& d : old_later)
        if (nodes.count(d.to)) later.push_back(d);
    for (auto it = wakes.begin(); it != wakes.end();)
        it = nodes.count(it->first) ? std::next(it) : wakes.erase(it);
}

void Engine::connect_sounds() {
    std::vector<UnitPtr> units;
    std::vector<Connection> wires = sounds;
    for (Box* b : order) {
        if (b->unit) units.push_back(b->unit);
        b->inner_sounds(units, wires);
    }
    audio().connect(units, wires);
}

void Engine::send(Group& p, int box, int in_key, const Value& v) {
    // Follow an imaginary wire, so that sending to a group box reaches what's inside.
    std::vector<Edge> edges;
    std::set<std::pair<Box*, int>> seen;
    resolve(p, Wire{0, 0, box, in_key}, edges, 0, seen);
    for (const Edge& e : edges) later.push_back({e.to, e.in_key, v, v.is_bang(), "listener"});
}

void Engine::step(double now) {
    if (!started) {
        started = true;
        last_real = time = now;
    }
    // If the program was asleep (laptop closed, window hidden), treat it as a
    // pause. Otherwise a fast clock would try to catch up on hours of ticks.
    const double longest_gap = 0.25;
    double end = time + std::clamp(now - last_real, 0.0, longest_gap);
    last_real = now;

    const Advance action = std::exchange(advance, Advance::None);
    if (paused) end = time + (action == Advance::Time ? interval : 0);

    // Use one sample boundary for all converters. A hit heard between frames
    // belongs in the same timeline as the clocks, even if several hits arrived.
    std::map<double, Readings> readings;
    const double position = audio().sample_now();
    const long long until = std::min(audio().rendered(), (long long)position);
    for (Box* b : order) {
        if (!b->unit) continue;
        long long sample;
        Value v;
        while (b->read_sound(until, sample, v)) {
            if (paused) continue;  // drain the live inbox without accumulating a backlog
            const double at = end - (position - sample) / sound_rate;
            if (end - at > longest_gap) continue;  // don't replay hits from before a pause
            readings[std::max(time, at)].emplace_back(b, v);
        }
    }

    if (paused && action == Advance::None) return;
    const bool one_event = paused && action == Advance::Event;
    if (one_event) {
        // Apply pending user input before jumping to a future clock tick.
        bool edited = std::any_of(order.begin(), order.end(), [](Box* b) { return b->fire; });
        if (!edited && !wakes.empty()) {
            auto first = std::min_element(wakes.begin(), wakes.end(),
                [](const auto& a, const auto& b) { return a.second < b.second; });
            end = std::max(time, first->second);
        }
    }
    const auto before = sequence;
    // 1. Everything that was due since last time, earliest first.
    while (true) {
        bool found = !readings.empty();
        double due = found ? readings.begin()->first : end;
        for (auto& w : wakes)
            if (w.second <= due) {
                due = w.second;
                found = true;
            }
        if (!found) break;
        // Boxes due at the same moment share a wave.
        std::vector<Box*> woken;
        for (Box* b : order) {
            auto it = wakes.find(b);
            if (it != wakes.end() && it->second <= due) {
                woken.push_back(b);
                wakes.erase(it);
            }
        }
        auto batch = readings.extract(due);
        if (batch.empty()) wave(std::max(due, time), end, woken, false);
        else wave(std::max(due, time), end, woken, false, batch.mapped());
        if (one_event) break;
    }

    // 2. Then anything the user just did, which is happening right now.
    std::vector<Box*> fired;
    if (!one_event || sequence == before) {
        for (Box* b : order)
            if (b->fire) {
                b->fire = false;
                fired.push_back(b);
            }
        if (!fired.empty() || !later.empty()) wave(end, end, fired, true);
    }
    time = end;

    // 3. If a synth has been given something new to play, tell the sound engine.
    bool rewired = false;
    for (Box* b : order) {
        rewired = rewired || b->rewired;
        b->rewired = false;
    }
    if (rewired) connect_sounds();
}

void Engine::wave(double at, double end, const std::vector<Box*>& woken, bool by_hand, const Readings& readings) {
    ++sequence;
    time = at;
    Run run(*this, at, end, by_hand);

    // 1. Deliver anything a loop held over from the last wave.
    std::vector<Delivery> arriving = std::move(later);
    later.clear();
    for (auto& d : arriving) deliver(d.to, d.in_key, d.value, d.event, d.source);

    // 2. Let the sources speak.
    for (const auto& reading : readings) {
        run.current = reading.first;
        run.by_event = false;
        run.emit(0, reading.second);
    }
    for (Box* b : woken) {
        run.current = b;
        run.by_event = false;
        b->wake(run);
    }

    // 3. Run waiting boxes, lowest rank first. Running one may add more, but only
    //    ever with a higher rank, so each box runs its whole queue in one go.
    while (!pending.empty()) {
        Box* b = pending.begin()->second;
        pending.erase(pending.begin());
        run_box(b, run);
    }

    // 4. Events left at "store only" inputs never ran anything: keep the last.
    for (auto& entry : nodes) {
        for (auto& queue : entry.second.events)
            if (!queue.second.empty()) entry.first->held[queue.first] = queue.second.back().value;
        entry.second.events.clear();
        entry.second.values.clear();
    }
}

// Run one box as many times as it has events waiting (or once, for plain values).
//
// The queues are read in step: run 1 gets the first event from EVERY input, run 2
// the second, and so on. So a chord sent to two inputs by two routes still pairs
// up note by note.
void Engine::run_box(Box* b, Run& run) {
    Node& node = nodes[b];
    std::set<int> values = std::move(node.values);
    auto events = std::move(node.events);
    node.values.clear();
    node.events.clear();

    size_t runs = 1;
    for (const Port& p : b->inputs)
        if (p.triggers && events.count(p.key)) runs = std::max(runs, events[p.key].size());

    for (size_t i = 0; i < runs; ++i) {
        b->arrived.clear();
        if (i == 0) b->arrived = values;
        run.by_event = false;
        for (auto& queue : events) {
            if (i >= queue.second.size()) continue;
            b->held[queue.first] = queue.second[i].value;
            node.origins[queue.first] = queue.second[i].source;
            b->arrived.insert(queue.first);
            run.by_event = true;
        }
        run.current = b;
        b->process(run);
    }
    b->arrived.clear();
    // A "store only" input may have had more events than we had runs.
    for (auto& queue : events)
        if (queue.second.size() > runs) b->held[queue.first] = queue.second.back().value;
}
