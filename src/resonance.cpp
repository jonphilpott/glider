// Sources of movement and impulses, and things to set ringing with them.
#include "synth.hpp"

#include <type_traits>
#include "pt/dynamics/lpg.h"
#include "pt/fx/chorus.h"
#include "pt/fx/wavefolder.h"
#include "pt/noise/clocked_noise.h"
#include "pt/noise/dust.h"
#include "pt/noise/particle.h"
#include "pt/noise/smooth_random.h"
#include "pt/physical/modal_resonator.h"

namespace dsp {
namespace {

// Units are made on the main thread. Two copies should not play in unison.
uint32_t next_seed() {
    static uint32_t seed = 0;
    return seed += 0x9e3779b9u;  // space them apart instead of advancing the same generator
}

template<class Source>
struct RandomUnit : Unit {
    Source source;
    RandomUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {
        source.init(sound_rate);
        source.seed(next_seed());
    }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            float rate = limit(s.in[0][i], 0, sound_rate);
            if constexpr (std::is_same_v<Source, pt::Dust>) source.setDensity(rate);
            else source.setFrequency(rate);
            s.out[0][i] = source.process();
        }
    }
};

struct DustBox : SoundBox {
    DustBox() {
        about = "Random clicks, from a few drops of rain to a hiss. Try feeding a resonator.";
        dial("density", 8, 0, sound_rate, "average clicks per second");
        signal_out("out", "brief impulses of random height, 0 to 1");
        unit = std::make_shared<RandomUnit<pt::Dust>>(knobs());
    }
};

struct WanderBox : SoundBox {
    WanderBox() {
        about = "Glides smoothly between random values. Try moving a filter or a pan.";
        dial("rate", 1, 0, sound_rate, "new destinations per second");
        signal_out("out", "a smooth signal between -1 and 1");
        unit = std::make_shared<RandomUnit<pt::SmoothRandom>>(knobs());
    }
};

struct HoldBox : SoundBox {
    HoldBox() {
        about = "Chooses a random value at regular intervals and holds it until the next one.";
        dial("rate", 4, 0, sound_rate, "new values per second. Turn it up for clocked noise");
        signal_out("out", "random steps between -1 and 1");
        unit = std::make_shared<RandomUnit<pt::ClockedNoise>>(knobs());
    }
};

struct ParticleUnit : Unit {
    pt::Particle particle;
    ParticleUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {
        particle.init(sound_rate);
        particle.seed(next_seed());
    }
    void reset() override { particle.init(sound_rate); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            particle.setFrequency(limit(s.in[0][i], 10, 12000));
            // Particle divides by density even if the random draw is exactly zero.
            // Below one step of its 32-bit generator only zero can pass, with zero gain.
            particle.setDensity(limit(s.in[1][i], 1e-9f, sound_rate));
            particle.setSpread(limit(s.in[2][i], 0, 48));
            particle.setQ(limit(s.in[3][i], 1, 500));
            s.out[0][i] = particle.process();
        }
    }
};

struct ParticleBox : SoundBox {
    ParticleBox() {
        about = "Random pings scattered around a pitch, from single drops to a shimmering cloud.";
        dial("freq", 880, 10, 12000, "centre pitch in Hz");
        dial("density", 12, 0, sound_rate, "average pings per second");
        dial("spread", 12, 0, 48, "semitones either side of the centre pitch");
        dial("q", 100, 1, 500, "how long each ping rings. 1 gives short clicks");
        signal_out("out", "the pings");
        unit = std::make_shared<ParticleUnit>(knobs());
    }
};

struct ResonatorUnit : Unit {
    pt::ModalResonator body;
    ResonatorUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { body.init(sound_rate); }
    void reset() override { body.init(sound_rate); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            body.setFrequency(limit(s.in[1][i], 10, 12000));
            body.setStructure(limit(s.in[2][i], 0, 1));
            body.setBrightness(limit(s.in[3][i], 0, 1));
            body.setDamping(limit(s.in[4][i], 0, 1));
            body.setPosition(limit(s.in[5][i], 0, 1));
            s.out[0][i] = body.process(s.in[0][i]);
        }
    }
};

struct ResonatorBox : SoundBox {
    ResonatorBox() {
        about = "A body that rings when struck. Feed it dust, a drum or any sound.";
        signal_in("in", "what sets it ringing");
        dial("freq", 220, 10, 12000, "lowest pitch in Hz");
        dial("structure", 0.3, 0, 1, "from bells through strings (near 0.27) to stiff metal plates");
        dial("bright", 0.6, 0, 1, "how long the higher tones last");
        dial("decay", 0.5, 0, 1, "from a thud to a long ring");
        dial("position", 0.2, 0, 1, "where to listen along the body");
        signal_out("out", "the ringing sound");
        unit = std::make_shared<ResonatorUnit>(knobs());
    }
};

struct FoldUnit : Unit {
    pt::Wavefolder folder;
    FoldUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { folder.init(); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            folder.setAmount(limit(s.in[1][i], 0, 1));
            float smooth = folder.process(s.in[0][i]);
            s.out[0][i] = s.in[2][i] > 0.5f ? folder.analog() : smooth;
        }
    }
};

struct FoldBox : SoundBox {
    FoldBox() {
        about = "Folds the peaks of a wave back on themselves, adding harmonics. Try a sine.";
        signal_in("in", "the wave to fold");
        dial("amount", 0.4, 0, 1, "how far to push it into the folds");
        choice("curve", {"smooth", "analog"}, "smooth for a bell-like sound, analog for a rougher one");
        signal_out("out", "the folded wave");
        unit = std::make_shared<FoldUnit>(knobs());
    }
};

struct LpgUnit : Unit {
    pt::LowPassGate gate;
    Edge edge;
    LpgUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { gate.init(sound_rate); }
    void reset() override { gate.init(sound_rate); edge = {}; }
    void trigger(int, float value, bool) override {
        if (value > 0) gate.trigger();
    }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            if (edge.rises(s.in[1][i])) gate.trigger();
            gate.setDecay(limit(s.in[2][i], 0, 1));
            gate.setColour(limit(s.in[3][i], 0, 1));
            s.out[0][i] = gate.process(s.in[0][i]);
        }
    }
};

struct LpgBox : SoundBox {
    LpgBox() {
        about = "A low-pass gate. Each hit lets sound through, then it gets quieter and duller together.";
        signal_in("in", "the sound to let through");
        trigger_in("hit", "a bang, a positive number or a signal rising above 0.5 opens the gate");
        dial("decay", 0.5, 0, 1, "how slowly it closes");
        dial("colour", 0.5, 0, 1, "0 changes mostly volume, 1 changes tone too");
        signal_out("out", "the gated sound");
        unit = std::make_shared<LpgUnit>(knobs());
    }
};

struct ChorusUnit : Unit {
    pt::Chorus chorus;
    ChorusUnit(std::vector<Knob> k) : Unit(std::move(k), 2) { chorus.init(sound_rate); }
    void reset() override { chorus.clear(); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            float left = s.in[0][i] + (1 - s.wired[0]) * s.in[1][i];
            float right = s.in[1][i] + (1 - s.wired[1]) * s.in[0][i];
            chorus.setAmount(limit(s.in[2][i], 0, 1));
            chorus.setDepth(limit(s.in[3][i], 0, 1));
            chorus.process(left, right);
            s.out[0][i] = left;
            s.out[1][i] = right;
        }
    }
};

struct ChorusBox : SoundBox {
    ChorusBox() {
        about = "Adds slightly detuned copies of a sound, spreading them across both speakers.";
        signal_in("left", "the sound, or its left side");
        signal_in("right", "its right side, if there is one");
        dial("amount", 0.5, 0, 1, "how much chorus to add");
        dial("depth", 0.5, 0, 1, "how far the copies drift in pitch");
        signal_out("left", "the left side");
        signal_out("right", "the right side");
        unit = std::make_shared<ChorusUnit>(knobs());
    }
};

template<class T>
std::unique_ptr<Box> create() { return std::make_unique<T>(); }

}  // namespace

std::vector<BoxKind> resonance_boxes() {
    const char *sources = "sound: sources", *effects = "sound: effects";
    return {
        {"dust", create<DustBox>, sources}, {"particle", create<ParticleBox>, sources},
        {"wander", create<WanderBox>, sources}, {"hold", create<HoldBox>, sources},
        {"resonator", create<ResonatorBox>, effects}, {"fold", create<FoldBox>, effects},
        {"lpg", create<LpgBox>, effects}, {"chorus", create<ChorusBox>, effects},
    };
}
}  // namespace dsp
