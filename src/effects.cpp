// Signal processors shared by the canvas and Scheme sound descriptions.
#include "synth.hpp"

#include "pt/core/units.h"
#include "pt/dynamics/compressor.h"
#include "pt/fx/decimator.h"
#include "pt/fx/pitch_shifter.h"

namespace dsp {
namespace {

struct CompressorUnit : Unit {
    enum { In, Side, Threshold, Ratio, Attack, Release, Makeup, Knee };
    pt::Compressor compressor;
    float attack = -1, release = -1;
    CompressorUnit(std::vector<Knob> k) : Unit(std::move(k), 2) { compressor.init(sound_rate); }
    void reset() override { compressor.init(sound_rate); }

    void process(const Sound& s) override {
        compressor.setSoftKnee(s.in[Knee][0] > 0.5f);
        for (int i = 0; i < s.count; ++i) {
            // These two setters recompute the detector coefficients.
            const float a = limit(s.in[Attack][i], 0.0001f, 1);
            const float r = limit(s.in[Release][i], 0.001f, 5);
            if (attack != a) compressor.setAttack(attack = a);
            if (release != r) compressor.setRelease(release = r);
            compressor.setThreshold(limit(s.in[Threshold][i], -80, 0));
            compressor.setRatio(limit(s.in[Ratio][i], 1, 50));
            compressor.setMakeup(limit(s.in[Makeup][i], -24, 24));

            // A silent sidechain still disconnects the internal detector feed.
            // Otherwise the initial cable fade would duck the sound for a whole release.
            const float x = s.in[In][i];
            const float key = s.wired[Side] > 0 ? s.in[Side][i] : x;
            s.out[0][i] = compressor.process(x, key);
            s.out[1][i] = compressor.gainReduction();
        }
    }
};

struct CompressorBox : SoundBox {
    CompressorBox() {
        about = "Turns loud sounds down. Wire a kick to sidechain to make another sound dip on each beat.";
        signal_in("in", "the sound to turn down");
        signal_in("sidechain", "optional signal to listen to instead of the main sound");
        dial("threshold", -12, -80, 0, "level in dB above which compression starts");
        dial("ratio", 4, 1, 50, "at 4, each 4 dB above threshold becomes 1 dB. At 1 there is no compression");
        dial("attack", 0.002, 0.0001, 1, "seconds to respond to a louder sound");
        dial("release", 0.15, 0.001, 5, "seconds to recover when it gets quieter");
        dial("makeup", 0, -24, 24, "gain in dB after compression");
        choice("knee", {"hard", "soft"}, "soft brings the compression in more gradually");
        signal_out("out", "the compressed sound");
        signal_out("reduction", "how many dB are being taken off, before makeup. Try snapshot into view");
        unit = std::make_shared<CompressorUnit>(knobs());
    }
};

struct ShiftUnit : Unit {
    pt::PitchShifter shift;
    float interval = 0;
    ShiftUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { shift.init(sound_rate); }
    void reset() override { shift.clear(); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            const float next = limit(s.in[1][i], -36, 36);
            if (next != interval) shift.setRatio(pt::semitonesToRatio(interval = next));
            shift.setSize(limit(s.in[2][i], 0, 1));
            s.out[0][i] = shift.process(s.in[0][i]);
        }
    }
};

struct ShiftBox : SoundBox {
    ShiftBox() {
        about = "Changes pitch while the sound keeps its tempo. Mix the result with the original for a harmony.";
        signal_in("in", "the sound to transpose");
        dial("semitones", 12, -36, 36, "12 raises an octave, -12 lowers one. Fractions work too");
        dial("size", 0.8, 0, 1, "window length from 4 to 64 ms. Short follows attacks, long smooths sustained tones");
        signal_out("out", "the shifted sound, with a short delay");
        unit = std::make_shared<ShiftUnit>(knobs());
    }
};

struct DecimateUnit : Unit {
    pt::Decimator decimator;
    DecimateUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { decimator.init(sound_rate); }
    void reset() override { decimator.init(sound_rate); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            decimator.setRate(limit(s.in[1][i], 1, sound_rate));
            s.out[0][i] = decimator.process(s.in[0][i]);
        }
    }
};

struct DecimateBox : SoundBox {
    DecimateBox() {
        about = "Reduces the sample rate of a sound, or turns a smooth control signal into steps.";
        signal_in("in", "sound or modulation to sample");
        dial("rate", 8000, 1, sound_rate, "samples per second. At 48000 the input passes through unchanged");
        signal_out("out", "the signal held between samples");
        unit = std::make_shared<DecimateUnit>(knobs());
    }
};

template<class T>
std::unique_ptr<Box> create() { return std::make_unique<T>(); }

}  // namespace

std::vector<BoxKind> effect_boxes() {
    return {
        {"compressor", create<CompressorBox>, "sound: effects"},
        {"shift", create<ShiftBox>, "sound: effects"},
        {"decimate", create<DecimateBox>, "sound: effects"},
    };
}
}  // namespace dsp
