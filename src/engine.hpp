// engine.hpp - decides which boxes run, in what order, and at what time.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "audio.hpp"
#include "group.hpp"

class Engine {
public:
    // Call after ANY change to boxes or wires (including inside groups).
    void rebuild(Group& root);
    // Bring everything up to date with the real time `now`, in seconds.
    void step(double now);
    enum class Advance { None, Wave, Event, Time };
    bool paused = false;
    void request(Advance how, double seconds = 0) {
        paused = true;
        advance = how;
        interval = std::clamp(seconds, 0.001, 1.0);
    }
    double now() const { return time; }
    unsigned long long waves() const { return sequence; }
    // Send a value to one input, as though down a wire. It arrives at the next step.
    void send(Group& p, int box, int in_key, const Value& v);

private:
    // One connection between two ordinary boxes. Group, in and out boxes have
    // already been "seen through", so the engine never deals with them.
    struct Edge {
        int out_key;
        Box* to;
        int in_key;
        bool delayed = false;  // part of a loop: delivered in the NEXT wave
    };
    struct Incoming {
        Value value;
        std::string source;
    };
    struct Node {
        std::vector<Edge> edges;
        int rank = 0;   // lower ranks run first
        int visit = 0;  // used while sorting: 0 new, 1 in progress, 2 done
        // What has arrived in this wave but not been processed yet:
        std::set<int> values;                     // inputs with a new value
        std::map<int, std::string> origins;
        std::map<int, std::vector<Incoming>> events; // queued events, per input
    };
    struct Delivery {
        Box* to;
        int in_key;
        Value value;
        bool event;
        std::string source;
    };
    class Run;  // the Context handed to boxes

    std::map<Box*, Node> nodes;
    std::vector<Box*> order;                 // the boxes in canvas order
    std::set<std::pair<int, Box*>> pending;  // (rank, box) - a sorted to-do list
    std::vector<Delivery> later;
    std::map<Box*, double> wakes;            // who asked to be woken, and when
    // Connections that existed at the last rebuild, so we can spot new ones.
    std::set<std::pair<std::pair<Box*, int>, std::pair<Box*, int>>> known;

    // Sound has an engine of its own (audio.hpp). These are the wires between boxes.
    std::vector<Connection> sounds;
    void connect_sounds();

    Advance advance = Advance::None;
    double interval = 0;
    unsigned long long sequence = 0;
    bool started = false;
    double last_real = 0;  // real time at the previous step
    double time = 0;       // document time: how far we have got

    void collect(Group& p);
    void resolve(Group& p, const Wire& w, std::vector<Edge>& out, int out_key, std::set<std::pair<Box*, int>>& seen);
    void visit(Box* b, std::vector<Box*>& finished);
    void deliver(Box* to, int in_key, const Value& v, bool event, const std::string& source);
    using Readings = std::vector<std::pair<Box*, Value>>;
    void wave(double at, double end, const std::vector<Box*>& woken, bool by_hand, const Readings& readings = {});
    void run_box(Box* b, Run& run);
};
