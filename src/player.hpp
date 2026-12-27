// player.hpp - plays sounds that are described in Scheme.
//
// A description such as (filter~ (osc~ 110) 800) is a list of parts, which are the very
// same boxes as in synth.cpp, but kept in here instead of on the canvas.
//
// The trick is what happens when a slightly different description arrives, because you
// moved a slider. We compare it with the last one, part by part. Those still there are kept
// playing, and only the knobs that differ are turned. So you can write a sound as if it
// were made afresh each time, and yet it never stops for breath. (Web programmers may know
// this as "reconciliation", from React.)
//
// The `play` box has one of these, and so does each Scheme box with signal ports.
#pragma once

#include <libguile.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "audio.hpp"
#include "synth.hpp"

class Player {
public:
    // Descriptions refer to inputs by name. `glide` is how long numbers take to settle.
    struct Input {
        std::string name;
        double start = 0, glide = 0.005;
    };
    // If `pair` is given, that input and the next are left and right: when only one of them
    // is plugged in, it's used for both.
    Player(std::vector<Input> inputs, std::vector<std::string> outputs, int pair = -1);

    // Take on new descriptions: a list with one for each output, or #f for silence. Or just
    // one, if it's in stereo and there are two outputs. If there's a mistake, `error` says
    // what, and the old sound carries on.
    void play(SCM sounds, When when);
    // A number or a bang has arrived at an input.
    void arrive(int input, const Value& v, When when);
    double last(int input) const { return latest[input]; }

    // What's inside, for Box::inner_sounds.
    void gather(std::vector<UnitPtr>& units, std::vector<Connection>& all) const;
    size_t size() const { return parts.size(); }

    const std::vector<Input> inputs;
    const std::vector<std::string> outputs;
    const UnitPtr in, out;   // where wires from the outside go
    std::string error;
    bool changed = false;    // the engine should call gather() again

private:
    std::map<std::string, std::unique_ptr<SoundBox>> parts;  // by their place in the description
    std::vector<Connection> wires;
    std::vector<double> latest;  // the last number at each input
    // Envelopes, drums and strings want to know the moment something arrives.
    struct Listener {
        SoundBox* box;
        int dial, input;
    };
    std::vector<Listener> listeners;
};
