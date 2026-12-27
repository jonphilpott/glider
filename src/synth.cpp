// synth.cpp - see synth.hpp. Each box here comes in two halves:
//
//   - a Unit, which works on the sound thread and does the sums. Most of the clever parts
//     come from the partials library, in third_party/partials.
//   - a Box, which says what the ports and settings are.
//
// To add one, write both halves, and then add a line to the list at the end.
#include "synth.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "filters.hpp"
#include "imgui.h"
#include "pt/core/random.h"
#include "pt/drums/analog_kick.h"
#include "pt/drums/analog_snare.h"
#include "pt/drums/hihat.h"
#include "pt/filter/dc_blocker.h"
#include "pt/filter/svf.h"
#include "pt/fx/delay_line.h"
#include "pt/fx/reverb.h"
#include "pt/mod/envelope.h"
#include "pt/osc/basic.h"
#include "pt/physical/plucker.h"
#include "pt/physical/string.h"
#include "script.hpp"
#include "theme.hpp"

// ------------------------------------------------------------- the box half ---

void SoundBox::signal_in(const std::string& name, const std::string& about) {
    add_input(name, Type::Signal, about);
    Dial d;
    d.name = name;
    d.port = true;
    dials.push_back(d);
}
void SoundBox::trigger_in(const std::string& name, const std::string& about) {
    signal_in(name, about);
    dials.back().knob.trigger = true;
}
void SoundBox::hidden_dial(const std::string& name, double start, double low, double high, const std::string& about, float glide) {
    add_setting(name, start, about);
    Dial d;
    d.name = name;
    d.low = low;
    d.high = high;
    d.knob.start = (float)start;
    d.knob.glide = glide;
    d.setting = true;
    d.sent = start;
    dials.push_back(d);
}
void SoundBox::dial(const std::string& name, double start, double low, double high, const std::string& about, float glide) {
    add_input(name, Type::Signal, about);
    hidden_dial(name, start, low, high, about, glide);
    dials.back().port = true;
}
void SoundBox::choice(const std::string& name, const std::vector<std::string>& choices, const std::string& about) {
    add_setting(name, choices[0], about);
    Dial d;
    d.name = name;
    d.knob.glide = 0;
    d.setting = true;
    d.choices = choices;
    dials.push_back(d);
}
void SoundBox::signal_out(const std::string& name, const std::string& about) { add_output(name, Type::Signal, about); }

std::vector<Knob> SoundBox::knobs() const {
    std::vector<Knob> all;
    for (const Dial& d : dials) all.push_back(d.knob);
    return all;
}

double SoundBox::reading(const Dial& d) {
    if (d.choices.empty()) return std::clamp(num(d.name, d.knob.start), d.low, d.high);
    // A choice is sent as its position in the list. An unknown word means the first.
    auto at = std::find(d.choices.begin(), d.choices.end(), str(d.name));
    return at == d.choices.end() ? 0 : (double)(at - d.choices.begin());
}

// We've just been made or loaded, and the engine hasn't met our unit yet. So its knobs can
// go straight to our settings, instead of sliding there from the usual ones.
void SoundBox::plug_in() {
    if (plugged_in) return;
    plugged_in = true;
    for (size_t i = 0; i < dials.size(); ++i)
        if (dials[i].setting) unit->preset((int)i, (float)(dials[i].sent = reading(dials[i])));
}

void SoundBox::put(int dial, double value, When when) {
    Dial& d = dials[dial];
    if (!plugged_in) unit->preset(dial, (float)value);
    else if (value != d.sent) audio().turn(*unit, dial, value, when);
    d.sent = value;
}

// Somebody changed a setting, here or from the panel.
void SoundBox::wake(Context&) {
    for (size_t i = 0; i < dials.size(); ++i) {
        Dial& d = dials[i];
        if (!d.setting || reading(d) == d.sent) continue;
        put((int)i, reading(d), {0, true});
    }
}

// Something other than sound arrived at one of our ports.
void SoundBox::process(Context& ctx) {
    const When when{ctx.late(), ctx.by_hand()};
    for (int key : arrived) {
        const Value* v = input(key);
        if (!v || key < 0 || key >= (int)dials.size()) continue;
        Dial& d = dials[key];
        if (d.knob.trigger) {
            if (v->is_bang()) audio().trigger(*unit, key, 1, true, when);
            else if (auto* n = v->number()) audio().trigger(*unit, key, *n, false, when);
        } else if (auto* n = v->number()) {
            // It turns the knob, so the knob on the box should show it.
            if (!std::isfinite(*n)) continue;
            if (d.setting) *setting(d.name) = std::clamp(*n, d.low, d.high);
            const double value = d.setting ? reading(d) : *n;
            d.sent = NAN;  // send it even if it seems to be the same, as others may be on their way
            put(key, value, when);
        }
    }
}

bool SoundBox::draw_face(float zoom) {
    bool changed = false;
    for (Dial& d : dials) {
        if (!d.setting) continue;
        if (d.choices.empty()) {
            // Pitches need big steps when high and little ones when low, since we hear
            // ratios. Everything else covers its range in about 200 pixels.
            const double now = num(d.name);
            const double speed = d.high >= 1000 ? std::max(0.05, std::fabs(now) * 0.005) : (d.high - d.low) / 200;
            if (number_widget(*this, d.name.c_str(), zoom, (float)speed)) {
                *setting(d.name) = std::clamp(num(d.name), d.low, d.high);
                changed = true;
            }
        } else {
            ImGui::SetNextItemWidth(90 * zoom);
            if (ImGui::BeginCombo(d.name.c_str(), str(d.name).c_str(), ImGuiComboFlags_NoArrowButton)) {
                for (const std::string& c : d.choices)
                    if (ImGui::Selectable(c.c_str(), c == str(d.name)) && c != str(d.name)) {
                        *setting(d.name) = c;
                        changed = true;
                    }
                ImGui::EndCombo();
            }
            underline(90 * zoom);
        }
    }
    return changed;
}

// ------------------------------------------------------------ the unit half ---

namespace {

// Written so that "not a number" becomes `low`, which std::clamp doesn't promise.
float limit(float x, float low, float high) { return x > low ? (x < high ? x : high) : low; }

// Has this changed since last time? Many parts do a fair bit of work when a setting is
// changed, so there's no sense in doing it for every sample if nothing has.
struct Watch {
    float was = NAN;  // which isn't equal to anything, even itself
    bool changed(float x) {
        if (x == was) return false;
        was = x;
        return true;
    }
};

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

struct OscUnit : Unit {
    enum { Freq, Pulse, Shape };
    pt::BasicOscillator osc;
    pt::Random random;
    double phase = 0;
    // Pink noise: like white noise, but as strong in every octave, so it's softer and more
    // like the sea. It's a sum of random numbers, each changing half as often as the one
    // before. At each sample we change just one, found by counting in binary: the number
    // of 0s at the end goes 0 1 0 2 0 1 0 3... (The "Voss-McCartney" method.)
    float rows[12] = {}, sum = 0;
    uint32_t counter = 0;
    float pink() {
        int row = 0;
        for (uint32_t n = ++counter; !(n & 1) && row < 11; n >>= 1) ++row;
        sum -= rows[row];
        sum += rows[row] = random.bipolar();
        return limit((sum + random.bipolar()) / 6, -1, 1);  // one more, that always changes
    }
    OscUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { OscUnit::reset(); }
    void reset() override {
        osc.init(sound_rate);
        phase = 0;
        sum = 0;
        std::fill(std::begin(rows), std::end(rows), 0.0f);
    }
    void process(const Sound& s) override {
        const int shape = (int)s.in[Shape][0];
        if (shape == 1) osc.setShape(pt::BasicOscillator::TRIANGLE);
        if (shape == 2) osc.setShape(pt::BasicOscillator::SAW);
        if (shape == 3) osc.setShape(pt::BasicOscillator::SQUARE);
        if (shape == 4) osc.setShape(pt::BasicOscillator::SQUARE_DARK);
        if (shape == 5) osc.setShape(pt::BasicOscillator::SLOPE);
        for (int i = 0; i < s.count; ++i) {
            const float hz = limit(s.in[Freq][i], 0, 20000);
            if (shape == 0) {
                s.out[0][i] = (float)std::sin(phase * 2 * M_PI);
                phase += hz / sound_rate;
                phase -= std::floor(phase);
            } else if (shape >= 6) {
                s.out[0][i] = shape == 6 ? random.bipolar() : pink();
            } else {
                s.out[0][i] = osc.process(hz / sound_rate, limit(s.in[Pulse][i], 0.02f, 0.98f));
            }
        }
    }
};
struct OscBox : SoundBox {
    OscBox() {
        about = "An oscillator: a steady tone. Below about 20 Hz it's too slow to hear, but good for moving other things.";
        dial("freq", 220, 0, 20000, "how many times a second it repeats, in Hz. mtof turns note numbers into this", 0.002f);
        dial("pulse", 0.5, 0.02, 0.98, "for square and slope: how lopsided it is. 0.5 is even");
        choice("shape", {"sine", "triangle", "saw", "square", "dark", "slope", "noise", "pink"},
               "sine is the purest, saw and square are bright, and dark is a softer square. noise and pink have no pitch");
        signal_out("out", "the tone, from -1 to 1");
        unit = std::make_shared<OscUnit>(knobs());
    }
};

struct FilterUnit : Unit {
    enum { In, Cutoff, Resonance, Kind };
    pt::Svf svf;
    MoogFilter moog;
    Ms20Filter ms20;
    int was = 0;
    Watch cutoff, resonance;
    FilterUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { FilterUnit::reset(); }
    void reset() override {
        svf.init(sound_rate);
        moog = {};
        ms20 = {};
        cutoff = resonance = {};
    }
    void process(const Sound& s) override {
        const int kind = (int)s.in[Kind][0];
        if (kind != was) cutoff = {};  // the new one hasn't heard where the cutoff is
        was = kind;
        for (int i = 0; i < s.count; ++i) {
            const float hz = limit(s.in[Cutoff][i], 10, 20000), r = limit(s.in[Resonance][i], 0, 1);
            // | and not ||, so that both are always noted.
            const bool changed = cutoff.changed(hz) | resonance.changed(r);
            const float in = s.in[In][i];
            if (kind == 3) {
                if (changed) moog.set(hz, r);
                s.out[0][i] = moog.process(in);
                continue;
            }
            if (kind == 4) {
                if (changed) ms20.set(hz, r);
                s.out[0][i] = ms20.process(in);
                continue;
            }
            if (changed) svf.setFrequency(hz, 0.6f * std::exp2(r * 6));  // from no peak at all to a whistle
            const pt::SvfOut o = svf.process(in);
            // Band-pass is levelled, so that its peak is no louder than what came in.
            s.out[0][i] = kind == 0 ? o.lp : kind == 1 ? o.hp : o.bp * svf.r();
        }
    }
};
struct FilterBox : SoundBox {
    FilterBox() {
        about = "Takes away part of a sound: what's above the cutoff, below it, or all but what's near it.";
        signal_in("in", "the sound");
        dial("cutoff", 1000, 10, 20000, "where it starts to take effect, in Hz. A signal here is added on");
        dial("resonance", 0.2, 0, 1, "0 to 1: how much to emphasise what's near the cutoff");
        choice("kind", {"low", "high", "band", "moog", "ms-20"},
               "low, high or band says which part to keep. moog and ms-20 are low too, modelled on those two synthesizers");
        signal_out("out", "what's left");
        unit = std::make_shared<FilterUnit>(knobs());
    }
};

struct EnvelopeUnit : Unit {
    enum { Gate, Attack, Decay, Sustain, Release };
    pt::Envelope envelope;
    Edge edge;
    bool held = false, again = false;
    int left = 0;  // samples for which a bang still holds the gate open
    float attack_and_decay = 0;
    EnvelopeUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { EnvelopeUnit::reset(); }
    void reset() override { envelope.init(sound_rate); }
    void trigger(int, float value, bool bang) override {
        if (bang) left = -1;  // process() works out how long
        else held = value > 0;
        again = again || bang || held;
    }
    void process(const Sound& s) override {
        const float a = s.in[Attack][0], d = s.in[Decay][0];
        envelope.setAdsr(a, d, s.in[Sustain][0], s.in[Release][0]);
        if (left < 0) left = (int)((a + d) * sound_rate) + 2;
        for (int i = 0; i < s.count; ++i) {
            // It starts when the gate goes from closed to open. So to start again while it's
            // still open, close it for just an instant.
            if (edge.rises(s.in[Gate][i])) again = true;
            if (again) envelope.process(false);
            again = false;
            s.out[0][i] = envelope.process(held || left > 0 || edge.high);
            if (left > 0) --left;
        }
    }
};
struct EnvelopeBox : SoundBox {
    EnvelopeBox() {
        about = "Rises and falls once for each note, from 0 to 1. Plug it into a gain to shape the loudness, or through a gain into a filter's cutoff.";
        trigger_in("gate", "above 0 starts a note, and 0 lets go. A bang is a quick tap. A signal works too: above 0.5 is on");
        hidden_dial("attack", 0.005, 0, 20, "seconds to rise", 0);
        hidden_dial("decay", 0.2, 0, 20, "seconds to fall back to the sustain level", 0);
        hidden_dial("sustain", 0.5, 0, 1, "0 to 1: the level to stay at while the note is held", 0);
        hidden_dial("release", 0.3, 0, 20, "seconds to die away after letting go", 0);
        signal_out("out", "the level, from 0 to 1");
        unit = std::make_shared<EnvelopeUnit>(knobs());
    }
};

struct GainUnit : Unit {
    GainUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) s.out[0][i] = s.in[0][i] * s.in[1][i];
    }
};
struct GainBox : SoundBox {
    GainBox() {
        about = "Makes a signal bigger or smaller. A signal plugged into gain does it moment by moment, as an envelope does.";
        signal_in("in", "the signal");
        dial("gain", 1, -20000, 20000, "what to multiply by. A signal here is multiplied in as well");
        dials.back().knob.times = true;
        signal_out("out", "in times gain");
        unit = std::make_shared<GainUnit>(knobs());
    }
};

struct MixUnit : Unit {
    MixUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) sum += s.in[k][i] * s.in[k + 4][i];
            s.out[0][i] = sum;
        }
    }
};
struct MixBox : SoundBox {
    MixBox() {
        about = "Adds up to four signals, each at its own level. (Several wires into any one port are added as well.)";
        for (const char* n : {"1", "2", "3", "4"}) signal_in(n, std::string("sound number ") + n);
        for (const char* n : {"1", "2", "3", "4"})
            hidden_dial(std::string("level-") + n, 0.5, 0, 2, std::string("how loud sound ") + n + " is: 1 leaves it as it was");
        signal_out("out", "all of them together");
        unit = std::make_shared<MixUnit>(knobs());
    }
};

struct DelayUnit : Unit {
    enum { In, Time, Feedback, Amount, Dry, Tone };
    float dulled = 0;
    static constexpr float longest = 4;  // seconds
    pt::DelayLine line;
    DelayUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { line.init((size_t)(longest * sound_rate) + 8); }
    void reset() override {
        line.reset();
        dulled = 0;
    }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            const float back = limit(s.in[Time][i] * sound_rate, 2, longest * sound_rate);
            const float echo = line.readHermite(back);
            // Rounding off the peaks stops the echoes building up for ever.
            // And each time round, a gentle filter makes them a little duller.
            dulled += limit(s.in[Tone][i], 0.01f, 1) * (echo - dulled);
            line.write(pt::softClip(s.in[In][i] + dulled * limit(s.in[Feedback][i], 0, 1)));
            s.out[0][i] = s.in[In][i] * limit(s.in[Dry][i], 0, 2) + echo * limit(s.in[Amount][i], 0, 2);
        }
    }
};
struct DelayBox : SoundBox {
    DelayBox() {
        about = "Echoes.";
        signal_in("in", "the sound");
        dial("time", 0.375, 0.0001, 4, "seconds between echoes. Changing it bends their pitch, like a tape speeding up", 0.1f);
        dial("feedback", 0.4, 0, 1, "0 to 1: how much of each echo goes round again");
        hidden_dial("amount", 0.5, 0, 2, "how loud the echoes are");
        hidden_dial("dry", 1, 0, 2, "how loud the sound itself is. 0 leaves only the echoes");
        hidden_dial("tone", 1, 0, 1, "0 to 1: lower makes each echo duller than the last");
        signal_out("out", "the sound with its echoes");
        unit = std::make_shared<DelayUnit>(knobs());
    }
};

struct ReverbUnit : Unit {
    enum { Left, Right, Amount, Decay, Bright, Size };
    pt::Reverb rooms[2];  // large and small. Only one is in use at a time
    ReverbUnit(std::vector<Knob> k) : Unit(std::move(k), 2) {
        rooms[0].init(sound_rate, pt::Reverb::ELEMENTS);
        rooms[1].init(sound_rate, pt::Reverb::CLOUDS);
    }
    void reset() override {
        for (auto& r : rooms) r.clear();
    }
    void process(const Sound& s) override {
        pt::Reverb& reverb = rooms[s.in[Size][0] > 0.5f];
        reverb.setAmount(limit(s.in[Amount][0], 0, 1));
        reverb.setTime(limit(s.in[Decay][0], 0, 1) * 0.98f);  // at 1 it would never stop
        reverb.setLp(0.2f + 0.8f * limit(s.in[Bright][0], 0, 1));
        for (int i = 0; i < s.count; ++i) {
            // With only one side plugged in, use it for both.
            float left = s.in[Left][i] + (1 - s.wired[Left]) * s.in[Right][i];
            float right = s.in[Right][i] + (1 - s.wired[Right]) * s.in[Left][i];
            reverb.process(left, right);
            s.out[0][i] = left;
            s.out[1][i] = right;
        }
    }
};
struct ReverbBox : SoundBox {
    ReverbBox() {
        about = "The sound of a room, from a cupboard to a cathedral. Stereo comes out even if only one side goes in.";
        signal_in("left", "the sound, or its left side");
        signal_in("right", "its right side, if there is one");
        hidden_dial("amount", 0.3, 0, 1, "0 is only the sound, 1 is only the room");
        hidden_dial("decay", 0.7, 0, 1, "0 to 1: how long it takes to die away");
        hidden_dial("bright", 0.6, 0, 1, "0 to 1: from soft furnishings to bare tiles");
        choice("size", {"large", "small"}, "large or small");
        signal_out("left", "the left side");
        signal_out("right", "the right side");
        unit = std::make_shared<ReverbUnit>(knobs());
    }
};

// Eight strings, so that chords and overlapping notes can ring on.
struct PluckUnit : Unit {
    enum { Pluck, Decay, Bright };
    struct Voice {
        pt::String string;
        pt::Plucker plucker;
        pt::DcBlocker steady;  // see trigger()
        float hz = 220;
        float level = 0;  // roughly how loud it is now
    };
    Voice voices[8];
    Edge edge;
    float hz = 220;
    PluckUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { PluckUnit::reset(); }
    void reset() override {
        uint32_t seed = 1;
        for (Voice& v : voices) {
            v.string.init(sound_rate);  // the memory it needs is the same each time, so none is asked for
            v.string.setDispersion(0.5f);
            v.plucker.init(sound_rate);
            v.plucker.seed(seed++);     // or a chord would be plucked with identical fingers
            v.level = 0;
        }
    }
    void tune(Voice& v, const Sound& s) {
        v.string.setDamping(limit(s.in[Decay][0], 0, 1) * 0.94f);  // above that it never stops
        // High notes lose their brightness at every trip round a very short string, and would
        // be gone in an instant. So the higher they are, the brighter we make them.
        const float bright = limit(s.in[Bright][0], 0, 1), high = limit(std::log2(v.hz / 220) / 4, 0, 1);
        v.string.setBrightness(bright + (1 - bright) * high);
    }
    void trigger(int, float value, bool bang) override {
        if (!bang) {
            if (!(value > 0)) return;
            hz = limit(value, 20, 8000);
        }
        // The quietest string is the one least missed.
        Voice* v = std::min_element(std::begin(voices), std::end(voices), [](const Voice& a, const Voice& b) { return a.level < b.level; });
        v->hz = hz;
        // By measurement, this kind of string is a little sharp around 900 Hz. (A "cent" is
        // a hundredth of a semitone.)
        const float octaves = std::log2(hz / 950), cents = 9 * std::exp(-octaves * octaves);
        v->string.setFrequency(hz * std::exp2(-cents / 1200));
        // A silent string needs a moment to take up its new tuning, or the pluck is lost.
        // It's over a millisecond's worth, but nobody hears it, as it's done all at once.
        if (v->level < 1e-4f)
            for (int i = 0; i < 64; ++i) v->string.process(0);
        // The pluck is a burst of noise. It rarely averages 0, and what's left over would go
        // round the string as a slow drift: silent, but taking up room.
        v->steady.init(sound_rate, hz * 3);
        v->plucker.setFrequency(hz);
        v->plucker.setPosition(0.3f);
        v->plucker.setCutoff(limit(hz * 12, 1000, 12000));
        v->plucker.trigger();
        v->level = 1;
    }
    void process(const Sound& s) override {
        std::fill(s.out[0], s.out[0] + s.count, 0.0f);
        for (int i = 0; i < s.count; ++i)
            if (edge.rises(s.in[Pluck][i])) trigger(0, 0, true);
        for (Voice& v : voices) {
            if (v.level < 1e-4f) continue;  // silent: save the effort
            tune(v, s);
            for (int i = 0; i < s.count; ++i) {
                const float x = 1.6f * v.string.process(v.steady.process(v.plucker.process()));
                s.out[0][i] += x;
                // Follows peaks up at once, and down over about 50 ms.
                v.level = std::max(std::fabs(x), v.level * 0.9996f);
            }
        }
    }
};
struct PluckBox : SoundBox {
    PluckBox() {
        about = "Plucked strings. Up to eight can ring at once, so it can play chords.";
        trigger_in("freq", "a number plucks a string at that pitch, in Hz. A bang plucks the last one again");
        dial("decay", 0.7, 0, 1, "0 to 1: how long it rings");
        dial("bright", 0.5, 0, 1, "0 to 1: from nylon to wire");
        signal_out("out", "the sound");
        unit = std::make_shared<PluckUnit>(knobs());
    }
};

// The three drums are alike apart from their settings, so they share this. A "template"
// is a pattern from which the compiler writes the real code: here, one for each Drum.
template <class Drum>
struct DrumUnit : Unit {
    enum { Hit, Freq, Tone, Decay, Extra };
    Drum drum;
    Edge edge;
    Watch freq, tone, decay, extra;
    void (*set_extra)(Drum&, float);
    const float loud;  // to make the drums match each other
    DrumUnit(std::vector<Knob> k, float l, void (*e)(Drum&, float)) : Unit(std::move(k), 1), set_extra(e), loud(l) { DrumUnit::reset(); }
    void reset() override {
        drum.init(sound_rate);
        freq = tone = decay = extra = {};
    }
    void trigger(int, float value, bool bang) override {
        if (!(value > 0)) return;
        drum.setAccent(bang ? 0.8f : limit(value, 0, 1));
        drum.trigger();
    }
    void process(const Sound& s) override {
        if (freq.changed(s.in[Freq][0])) drum.setFrequency(limit(freq.was, 10, 10000));
        if (tone.changed(s.in[Tone][0])) drum.setTone(limit(tone.was, 0, 1));
        if (decay.changed(s.in[Decay][0])) drum.setDecay(limit(decay.was, 0, 1));
        if (extra.changed(s.in[Extra][0])) set_extra(drum, limit(extra.was, 0, 1));
        for (int i = 0; i < s.count; ++i) {
            if (edge.rises(s.in[Hit][i])) trigger(0, 1, true);
            s.out[0][i] = loud * drum.process();
        }
    }
};
struct DrumBox : SoundBox {
    void drum(double freq, double tone, double decay, const std::string& pitch) {
        trigger_in("hit", "a bang hits it. A number from 0 to 1 says how hard");
        dial("freq", freq, 10, 10000, pitch);
        hidden_dial("tone", tone, 0, 1, "0 to 1: from dull to bright");
        hidden_dial("decay", decay, 0, 1, "0 to 1: how long it rings");
        signal_out("out", "the sound");
    }
};
struct KickBox : DrumBox {
    KickBox() {
        about = "A bass drum, like that of the Roland TR-808.";
        drum(50, 0.5, 0.5, "its pitch in Hz, usually 40 to 60");
        hidden_dial("punch", 0.5, 0, 1, "0 to 1: how much the pitch jumps when it's hit");
        unit = std::make_shared<DrumUnit<pt::AnalogKick>>(knobs(), 1.8f, [](pt::AnalogKick& d, float x) {
            d.setAttackFm(x);
            d.setSelfFm(x);
        });
    }
};
struct SnareBox : DrumBox {
    SnareBox() {
        about = "A snare drum, like that of the Roland TR-808.";
        drum(180, 0.5, 0.5, "its pitch in Hz, usually 150 to 250");
        hidden_dial("snappy", 0.6, 0, 1, "0 to 1: from all drum to all rattle");
        unit = std::make_shared<DrumUnit<pt::AnalogSnare>>(knobs(), 1.0f, [](pt::AnalogSnare& d, float x) { d.setSnappy(x); });
    }
};
struct HihatBox : DrumBox {
    HihatBox() {
        about = "A hi-hat, like that of the Roland TR-808.";
        drum(400, 0.6, 0.3, "its pitch in Hz: 400 or so");
        hidden_dial("noisy", 0.2, 0, 1, "0 to 1: from metal to hiss");
        unit = std::make_shared<DrumUnit<pt::HiHat>>(knobs(), 1.0f, [](pt::HiHat& d, float x) { d.setNoisiness(x); });
    }
};

struct ClipUnit : Unit {
    ClipUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) s.out[0][i] = pt::softClip(s.in[0][i] * s.in[1][i]);
    }
};
struct ClipBox : SoundBox {
    ClipBox() {
        about = "Rounds off anything louder than 1, gently. Turned up, it's a warm distortion.";
        signal_in("in", "the sound");
        dial("drive", 1, 0, 100, "how much to turn it up first");
        signal_out("out", "the result, never beyond -1 to 1");
        unit = std::make_shared<ClipUnit>(knobs());
    }
};

// Three linked equations by Edward Lorenz, a weather forecaster, whose solution wanders for
// ever without repeating: the "butterfly". partials has one too, but in single precision
// and tied to the sample rate. Ours can be as slow as you like.
struct ChaosUnit : Unit {
    double x, y, z;
    ChaosUnit(std::vector<Knob> k) : Unit(std::move(k), 3) { ChaosUnit::reset(); }
    void step(double by) {
        const double dx = 10 * (y - x), dy = x * (28 - z) - y, dz = x * y - 8.0 / 3 * z;
        x += by * dx;
        y += by * dy;
        z += by * dz;
    }
    void reset() override {
        x = 0.1;
        y = z = 0;
        for (int i = 0; i < 4000; ++i) step(0.005);  // get well away from the dull beginning
    }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            // It goes round a wing in about 0.75 units of its own time.
            step(limit(s.in[0][i], 0, 50) * 0.75 / sound_rate);
            s.out[0][i] = (float)(x / 20);
            s.out[1][i] = (float)(y / 27);
            s.out[2][i] = (float)((z - 25) / 25);
        }
    }
};
struct ChaosBox : SoundBox {
    ChaosBox() {
        about = "Three signals that wander for ever and never repeat, from about -1 to 1. Use them to move other things.";
        dial("rate", 0.1, 0, 50, "very roughly, how many times a second it goes round. Try 0.01 for a slow drift");
        signal_out("x", "swings from side to side, unpredictably");
        signal_out("y", "much like x, but livelier");
        signal_out("z", "rises and falls each time round");
        unit = std::make_shared<ChaosUnit>(knobs());
    }
};

struct SpeakerUnit : Unit {
    enum { Left, Right, Volume };
    std::atomic<float> level[2] = {};  // for the meters
    SpeakerUnit(std::vector<Knob> k) : Unit(std::move(k), 0) {}
    void process(const Sound& s) override {
        float loudest[2] = {level[0].load(std::memory_order_relaxed), level[1].load(std::memory_order_relaxed)};
        for (int i = 0; i < s.count; ++i) {
            const float left = s.in[Left][i] + (1 - s.wired[Left]) * s.in[Right][i];
            const float right = s.in[Right][i] + (1 - s.wired[Right]) * s.in[Left][i];
            const float side[2] = {left * s.in[Volume][i], right * s.in[Volume][i]};
            for (int k = 0; k < 2; ++k) {
                s.speakers[k][i] += side[k];
                loudest[k] = std::max(std::fabs(side[k]), loudest[k] * 0.9999f);
            }
        }
        for (int k = 0; k < 2; ++k) level[k].store(loudest[k], std::memory_order_relaxed);
    }
};
struct SpeakerBox : SoundBox {
    SpeakerBox() {
        about = "Lets you hear a sound. If only one side is plugged in, it's played on both.";
        signal_in("left", "the left speaker, or both");
        signal_in("right", "the right speaker");
        dial("volume", 0.3, 0, 1, "0 to 1", 0.02f);
        unit = std::make_shared<SpeakerUnit>(knobs());
    }
    bool draw_face(float zoom) override {
        const bool changed = SoundBox::draw_face(zoom);
        // Two meters. Halving a sound's size takes it down one step, which is nearer to
        // how we hear than a straight scale is.
        const ImVec2 at = ImGui::GetCursorScreenPos(), size(130 * zoom, 10 * zoom);
        ImGui::Dummy(size);
        for (int k = 0; k < 2; ++k) {
            const float level = static_cast<SpeakerUnit&>(*unit).level[k].load();
            const float full = limit(1 + std::log2(std::max(level, 1e-6f)) / 8, 0, 1), y = at.y + 6 * k * zoom;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + size.x, y + 4 * zoom), theme().line);
            draw->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + size.x * full, y + 4 * zoom), theme().ink);
        }
        return changed;
    }
};

struct ScopeUnit : Unit {
    static constexpr size_t length = 1 << 16;  // over a second
    // The sound thread writes here while the main thread reads. Each number is atomic, so
    // it can't be read half-written. A few being newer than the rest doesn't matter.
    std::vector<std::atomic<float>> heard = std::vector<std::atomic<float>>(length);
    std::atomic<size_t> count{0};
    ScopeUnit(std::vector<Knob> k) : Unit(std::move(k), 0) {}
    void process(const Sound& s) override {
        size_t at = count.load(std::memory_order_relaxed);
        for (int i = 0; i < s.count; ++i) heard[at++ % length].store(s.in[0][i], std::memory_order_relaxed);
        count.store(at, std::memory_order_release);
    }
};
struct ScopeBox : SoundBox {
    ScopeBox() {
        about = "Draws a signal, like an oscilloscope.";
        signal_in("in", "the signal");
        add_setting("seconds", 0.02, "how much to show, up to 0.6");
        add_setting("size", 1.0, "the largest value that fits");
        add_setting("width", 240.0, "how wide it is on the canvas");
        add_setting("height", 0.0, "how tall it is, or 0 for the usual");
        resizable = true;
        unit = std::make_shared<ScopeUnit>(knobs());
    }
    bool draw_face(float zoom) override {
        const float width = (float)std::clamp(num("width"), min_box_width, max_box_width) * zoom;
        const double wanted = num("height") > 0 ? std::clamp(num("height"), min_box_height, max_box_height) : 110;
        const ImVec2 at = ImGui::GetCursorScreenPos(), size(width, (float)wanted * zoom);
        ImGui::Dummy(size);
        const float middle = at.y + size.y / 2;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddLine(ImVec2(at.x, middle), ImVec2(at.x + width, middle), theme().line);

        auto& u = static_cast<ScopeUnit&>(*unit);
        const size_t end = u.count.load(std::memory_order_acquire);
        const size_t span = (size_t)(std::clamp(num("seconds"), 0.001, 0.6) * sound_rate);
        if (end < 2 * span + 1) return false;
        auto sample = [&](size_t i) { return u.heard[i % ScopeUnit::length].load(std::memory_order_relaxed); };
        // 1. A steady wave should stand still. So begin where it rises through the middle,
        //    looking back from the latest stretch we could show.
        size_t from = end - span;
        for (size_t i = from; i > end - 2 * span; --i)
            if (sample(i - 1) < 0 && sample(i) >= 0) {
                from = i;
                break;
            }
        // 2. For each column of pixels, a line from the lowest to the highest value in it,
        //    so that nothing is missed however much we're squeezing in.
        const float scale = size.y / 2 / (float)std::max(1e-6, num("size"));
        const int columns = std::max(1, (int)width);
        float last = sample(from);
        std::vector<ImVec2> points;
        for (int x = 0; x < columns; ++x) {
            const size_t a = from + span * x / columns, b = std::max(a + 1, from + span * (x + 1) / columns);
            float low = last, high = last;
            for (size_t i = a; i < b; ++i) {
                last = sample(i);
                low = std::min(low, last);
                high = std::max(high, last);
            }
            auto y = [&](float v) { return middle - limit(v * scale, -size.y / 2, size.y / 2); };
            if (b - a > 3) draw->AddLine(ImVec2(at.x + x, y(low) + 0.5f), ImVec2(at.x + x, y(high) - 0.5f), theme().ink, 1.2f);
            else points.push_back(ImVec2(at.x + x, y(last)));
        }
        if (points.size() > 1) draw->AddPolyline(points.data(), (int)points.size(), theme().ink, 1.4f, 0);
        return false;
    }
};

// ---------------------------------------------------------------- the synth ---
// Plays a sound described in Scheme, such as (filter~ (osc~ 110) 800). The description is
// a list of parts, which are the very same boxes as above, but kept in here instead of on
// the canvas.
//
// The trick is what happens when a slightly different description arrives, because you
// moved a slider. We compare it with the last one, part by part. Those still there are kept
// playing, and only the knobs that differ are turned. So you can write a sound as if it
// were made afresh each time, and yet it never stops for breath. (Web programmers may know
// this as "reconciliation", from React.)

// Parts that only descriptions use.
struct SumUnit : Unit {
    SumUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void process(const Sound& s) override { std::copy(s.in[0], s.in[0] + s.count, s.out[0]); }  // already added up
};
struct SumBox : SoundBox {  // also used for pitch~, with nothing plugged in
    SumBox() {
        signal_in("in", "what to add");
        signal_out("out", "the total");
        unit = std::make_shared<SumUnit>(knobs());
    }
};
struct LimitUnit : Unit {
    LimitUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) s.out[0][i] = limit(s.in[0][i], s.in[1][i], s.in[2][i]);
    }
};
struct LimitBox : SoundBox {
    LimitBox() {
        signal_in("in", "the signal");
        signal_in("low", "the least it can be");
        signal_in("high", "the most");
        signal_out("out", "the result");
        unit = std::make_shared<LimitUnit>(knobs());
    }
};
struct GateUnit : Unit {
    bool held = false;
    int gap = 0, left = 0;
    GateUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void trigger(int, float value, bool bang) override {
        if (!bang) held = value > 0;
        if (bang) left = sound_rate / 100;
        if (bang || held) gap = 1;  // close for an instant, so that it can be seen to open
    }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            s.out[0][i] = gap == 0 && (held || left > 0);
            if (left > 0) --left;
            if (gap > 0) --gap;
        }
    }
};
struct GateBox : SoundBox {
    GateBox() {
        trigger_in("in", "opens and closes it");
        signal_out("out", "1 when open, 0 when closed");
        unit = std::make_shared<GateUnit>(knobs());
    }
};

std::unique_ptr<SoundBox> make_part(const std::string& kind) {
    if (kind == "sum" || kind == "pitch") return std::make_unique<SumBox>();
    if (kind == "limit") return std::make_unique<LimitBox>();
    if (kind == "gate") return std::make_unique<GateBox>();
    for (auto& entry : sound_boxes())
        if (kind == entry.first) {
            std::unique_ptr<Box> made = entry.second();
            if (auto* s = dynamic_cast<SoundBox*>(made.get())) {
                made.release();
                return std::unique_ptr<SoundBox>(s);
            }
        }
    return nullptr;
}

struct ThroughUnit : Unit {
    ThroughUnit() : Unit({{}, {}}, 2) {}
    void process(const Sound& s) override {
        for (int k = 0; k < 2; ++k) std::copy(s.in[k], s.in[k] + s.count, s.out[k]);
    }
};

struct SynthBox : Box {
    std::map<std::string, std::unique_ptr<SoundBox>> parts;  // by their place in the description
    std::vector<Connection> wires;
    std::vector<std::pair<SoundBox*, int>> gates, strings;   // who to tell about notes
    std::string error;
    double hz = 220;

    SynthBox() {
        about = "Plays a sound described in Scheme, such as (filter~ (osc~ 110) 800). A notebook is a good place to write one.";
        add_input("sound", Type::Any, "what to play. If it's only a little different from the last, it changes smoothly");
        add_input("freq", Type::Number, "plays a note at this pitch, in Hz. The description can use it as pitch~");
        add_input("gate", Type::Any, "above 0 holds a note, 0 lets go, and a bang is a quick tap. The description can use it as gate~");
        add_output("left", Type::Signal, "the left side");
        add_output("right", Type::Signal, "the right side");
        unit = std::make_shared<ThroughUnit>();
    }

    void inner_sounds(std::vector<UnitPtr>& units, std::vector<Connection>& all) override {
        for (auto& p : parts) units.push_back(p.second->unit);
        all.insert(all.end(), wires.begin(), wires.end());
    }

    void process(Context& ctx) override {
        const When when{ctx.late(), ctx.by_hand()};
        if (arrived.count(0) && input(0)->thing()) build(*input(0), when);
        if (arrived.count(1) && input(1)->number()) {
            const double f = *input(1)->number();
            if (std::isfinite(f) && f > 0) {
                hz = f;
                auto pitch = parts.find("pitch");
                if (pitch != parts.end()) pitch->second->put(0, hz, when);
                for (auto& s : strings) audio().trigger(*s.first->unit, s.second, hz, false, when);
                for (auto& g : gates) audio().trigger(*g.first->unit, g.second, 1, true, when);
            }
        }
        if (arrived.count(2)) {
            const Value& v = *input(2);
            if (!v.is_bang() && !v.number()) return;
            const double value = v.is_bang() ? 1 : *v.number();
            for (auto& g : gates) audio().trigger(*g.first->unit, g.second, value, v.is_bang(), when);
            if (v.is_bang())
                for (auto& s : strings) audio().trigger(*s.first->unit, s.second, hz, false, when);
        }
    }

    // Take on a new description. Scheme turns it into a list of parts, each one
    //     (place kind (input . what) ...)
    // where `what` is a number, a word, gate, notes, or (part . output) for one that came
    // earlier in the list. See glider-sound-plan.
    void build(const Value& sound, When when) {
        static SCM planner = scheme_procedure("glider-sound-plan");
        SCM plan;
        {
            TimeLimit limit(run_limit);
            plan = scm_call_1(planner, to_scheme(sound));
        }
        error = from_scheme_text(scm_car(plan));
        if (!error.empty() || scm_is_false(scm_cdr(plan))) return;
        const SCM left = scm_c_vector_ref(scm_cdr(plan), 0), right = scm_c_vector_ref(scm_cdr(plan), 1);

        // 1. Find each part among those we have, or make it. Nothing is altered yet, in case
        //    there's a mistake further on.
        struct Setting { SoundBox* box; int dial; double value; };
        std::vector<Setting> knobs;
        std::map<std::string, std::unique_ptr<SoundBox>> fresh;
        std::vector<SoundBox*> list;
        std::vector<Connection> joins;
        std::vector<std::pair<SoundBox*, int>> new_gates, new_strings;
        for (SCM l = scm_c_vector_ref(scm_cdr(plan), 2); scm_is_pair(l); l = scm_cdr(l)) {
            const std::string place = from_scheme_text(scm_caar(l)), kind = from_scheme_text(scm_cadr(scm_car(l)));
            auto had = parts.find(place);
            SoundBox* b = had == parts.end() ? nullptr : had->second.get();
            if (!b) {
                auto made = make_part(kind);
                if (!made) {
                    error = "there is no kind of sound called " + kind;
                    return;
                }
                b = made.get();
                fresh[place] = std::move(made);
            }
            list.push_back(b);

            // 2. Where should each of its knobs be? At the usual place, unless we're told.
            std::vector<double> value;
            std::vector<bool> told(b->dials.size(), false), wired(b->dials.size(), false);
            for (auto& d : b->dials) value.push_back(d.setting ? b->reading(d) : 0);
            for (SCM a = scm_cddr(scm_car(l)); scm_is_pair(a); a = scm_cdr(a)) {
                const std::string name = from_scheme_text(scm_caar(a));
                SCM what = scm_cdar(a);
                size_t k = 0;
                while (k < b->dials.size() && b->dials[k].name != name) ++k;
                if (k == b->dials.size()) {
                    error = kind + " has no " + name;
                    return;
                }
                auto& d = b->dials[k];
                if (scm_is_pair(what)) {
                    const int from = scm_to_int(scm_car(what)), out = scm_to_int(scm_cdr(what));
                    joins.push_back({list[from]->unit, out, b->unit, (int)k});
                    wired[k] = true;
                } else if (scm_is_string(what)) {
                    const std::string word = from_scheme_text(what);
                    auto at = std::find(d.choices.begin(), d.choices.end(), word);
                    if (at == d.choices.end()) {
                        error = kind + "~: " + name + " can't be " + word;
                        for (size_t i = 0; i < d.choices.size(); ++i) error += (i ? ", " : ". Try ") + d.choices[i];
                        return;
                    }
                    value[k] = (double)(at - d.choices.begin());
                } else if (scm_is_real(what)) {
                    value[k] = scm_to_double(what);
                    if (d.setting) value[k] = std::clamp(value[k], d.low, d.high);
                    told[k] = true;
                } else if (scm_is_eq(what, scm_from_utf8_symbol("gate"))) {
                    new_gates.push_back({b, (int)k});
                } else {
                    new_strings.push_back({b, (int)k});
                }
            }
            // A signal is added to its knob, so if there's nothing but a signal the knob
            // must be at 0. (Or at 1, where they're multiplied.)
            for (size_t k = 0; k < value.size(); ++k) {
                if (wired[k] && !told[k]) value[k] = b->dials[k].knob.times ? 1 : 0;
                knobs.push_back({b, (int)k, value[k]});
            }
            if (kind == "pitch") knobs.back().value = hz;
            if (kind == "gate") new_gates.push_back({b, 0});
        }
        for (int side = 0; side < 2; ++side) {
            const SCM from = side ? right : left;
            joins.push_back({list[scm_to_int(scm_car(from))]->unit, scm_to_int(scm_cdr(from)), unit, side});
        }

        // 3. All is well. Keep the parts that are still wanted, and let the others go.
        const std::set<SoundBox*> wanted(list.begin(), list.end());
        bool changed = !fresh.empty();
        for (auto it = parts.begin(); it != parts.end();) {
            if (wanted.count(it->second.get())) {
                ++it;
            } else {
                it = parts.erase(it);
                changed = true;
            }
        }
        for (auto& f : fresh) parts[f.first] = std::move(f.second);
        for (const Setting& s : knobs) s.box->put(s.dial, s.value, when);
        for (SoundBox* b : list) b->plugged_in = true;
        auto same = [](const Connection& a, const Connection& b) {
            return a.from == b.from && a.out == b.out && a.to == b.to && a.in == b.in;
        };
        changed = changed || !std::equal(joins.begin(), joins.end(), wires.begin(), wires.end(), same);
        wires = std::move(joins);
        gates = std::move(new_gates);
        strings = std::move(new_strings);
        if (changed) rewired = true;
    }

    bool draw_face(float zoom) override {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 220 * zoom);
        if (!error.empty()) ImGui::TextUnformatted(("Problem: " + error).c_str());
        else if (parts.empty()) ImGui::TextDisabled("waiting for a sound, such as (osc~ 220)");
        else ImGui::TextDisabled("%d parts", (int)parts.size());
        ImGui::PopTextWrapPos();
        return false;
    }
};

template <class T>
std::unique_ptr<Box> create() {
    return std::make_unique<T>();
}

}  // namespace

const std::vector<std::pair<const char*, std::unique_ptr<Box> (*)()>>& sound_boxes() {
    static const std::vector<std::pair<const char*, std::unique_ptr<Box> (*)()>> all = {
        {"osc", create<OscBox>},       {"pluck", create<PluckBox>},       {"kick", create<KickBox>},
        {"snare", create<SnareBox>},   {"hihat", create<HihatBox>},       {"filter", create<FilterBox>},
        {"envelope", create<EnvelopeBox>}, {"gain", create<GainBox>},     {"mix", create<MixBox>},
        {"delay", create<DelayBox>},   {"reverb", create<ReverbBox>},     {"speaker", create<SpeakerBox>},
        {"scope", create<ScopeBox>},   {"clip", create<ClipBox>},         {"chaos", create<ChaosBox>},
        {"synth", create<SynthBox>},
    };
    return all;
}
