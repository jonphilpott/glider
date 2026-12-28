// synth.hpp - the boxes that make and change sound: osc, filter, speaker and so on.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "audio.hpp"
#include "box.hpp"

// The main-thread half of a sound box. It draws the settings, and passes them on to the
// unit, which does the real work on the sound thread. synth.cpp shows how to make one.
class SoundBox : public Box {
public:
    void process(Context& ctx) override;
    void wake(Context& ctx) override;
    void plug_in() override;
    bool draw_face(float zoom) override;

    // Each of these is one input of the unit, numbered in the order they're declared.
    // All those with a port must come first.
    struct Dial {
        std::string name;
        double low = 0, high = 0;
        Knob knob;
        bool port = false, setting = false;
        std::vector<std::string> choices;  // for a setting that's a word
        double sent = 0;                   // what we last told the unit
    };
    std::vector<Dial> dials;

    void signal_in(const std::string& name, const std::string& about);   // a port only
    void trigger_in(const std::string& name, const std::string& about);  // the same, for bangs
    // A setting that's also a port, and then a setting that isn't.
    void dial(const std::string& name, double start, double low, double high, const std::string& about, float glide = 0.005f);
    void hidden_dial(const std::string& name, double start, double low, double high, const std::string& about, float glide = 0.005f);
    void choice(const std::string& name, const std::vector<std::string>& choices, const std::string& about);
    void signal_out(const std::string& name, const std::string& about);
    std::vector<Knob> knobs() const;

    double reading(const Dial& d);  // the setting as a sensible number
    // Move a knob, whether or not it has a setting. Straight there if we're new.
    void put(int dial, double value, When when);
    bool plugged_in = false;
};

const std::vector<BoxKind>& sound_boxes();
// One of them by name, for use inside a description (player.hpp), or nullptr.
std::unique_ptr<SoundBox> make_part(const std::string& kind);

// Shared by synth.cpp and resonance.cpp.
namespace dsp {
// Written so that "not a number" becomes `low`, which std::clamp doesn't promise.
inline float limit(float x, float low, float high) { return x > low ? (x < high ? x : high) : low; }

// Spots a signal going from low to high, so that sound can be used as a trigger. It has to
// drop well below before it counts again, or a wobble at the edge would count many times.
struct Edge {
    bool high = false;
    bool rises(float x) {
        const bool was = high;
        high = high ? x > 0.3f : x > 0.5f;
        return high && !was;
    }
};

std::vector<BoxKind> resonance_boxes();
std::vector<BoxKind> analysis_boxes();
std::vector<BoxKind> effect_boxes();
}  // namespace dsp
