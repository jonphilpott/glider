// Modulation, listening to signals and sending the results back to the document.
#include "synth.hpp"

#include <array>
#include <cmath>

#include "pt/analysis/onset_detector.h"
#include "pt/dynamics/follower.h"
#include "pt/mod/slope.h"

namespace dsp {
namespace {

struct SlopeUnit : Unit {
    enum { Gate, Rate, Rise, Shape, Smooth, Mode };
    enum { Loop, Audio, AD, AR };
    pt::Slope slope;
    Edge edge;
    int mode = -1;
    bool held = false, strike = false, active = false;

    SlopeUnit(std::vector<Knob> k) : Unit(std::move(k), 3) { slope.init(sound_rate); }
    void reset() override { mode = -1; }
    void trigger(int, float value, bool bang) override {
        if (!bang) held = value > 0;
        if (bang || held) strike = true;
    }
    void process(const Sound& s) override {
        const int next = (int)limit(s.in[Mode][0], Loop, AR);
        if (mode != next) {
            mode = next;
            slope.init(sound_rate);
            slope.setMode(mode == AD ? pt::Slope::AD : mode == AR ? pt::Slope::AR : pt::Slope::LOOPING);
            slope.setRange(mode == Audio ? pt::Slope::AUDIO : pt::Slope::CONTROL);
            active = mode == Loop || mode == Audio;
        }
        for (int i = 0; i < s.count; ++i) {
            slope.setFrequency(limit(s.in[Rate][i], 0.01f, 12000));
            slope.setSlope(limit(s.in[Rise][i], 0, 1));
            slope.setShape(limit(s.in[Shape][i], 0, 1));
            slope.setSmoothness(limit(s.in[Smooth][i], 0, 1));
            edge.rises(s.in[Gate][i]);
            if (strike && active) slope.process(false);  // another hit while held
            const bool gate = strike || held || edge.high;
            strike = false;
            // Partials starts at phase zero. An envelope must wait for its first note.
            active = active || gate;
            s.out[0][i] = active ? slope.process(gate) : 0;
            s.out[1][i] = active && slope.endOfAttack();
            s.out[2][i] = active && slope.endOfRelease();
        }
    }
};

struct SlopeBox : SoundBox {
    SlopeBox() {
        about = "A repeating rise and fall, an oscillator or a single envelope. The two gates can start other slopes.";
        trigger_in("gate", "a bang restarts it. In ar mode send 1 to rise and hold, 0 to fall");
        dial("rate", 1, 0.01, 12000, "cycles per second, or 1 divided by the envelope length in seconds");
        dial("rise", 0.5, 0, 1, "balance between rise and fall");
        dial("shape", 0.5, 0, 1, "bends the curves");
        dial("smooth", 0.5, 0, 1, "below halfway rounds corners, above folds the wave");
        choice("mode", {"loop", "audio", "ad", "ar"}, "loop or audio repeats, ad rises and falls once, ar holds until release");
        signal_out("out", "the wave from -1 to 1, or the envelope from 0 to 1");
        signal_out("peak", "high when the rise has finished");
        signal_out("end", "high when the fall has finished");
        unit = std::make_shared<SlopeUnit>(knobs());
    }
};

struct SampleHoldUnit : Unit {
    Edge edge;
    bool take = false;
    float held = 0;
    SampleHoldUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void trigger(int, float value, bool bang) override { take = take || bang || value > 0; }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            if (edge.rises(s.in[1][i]) || take) held = s.in[0][i];
            take = false;
            s.out[0][i] = held;
        }
    }
};

struct SampleHoldBox : SoundBox {
    SampleHoldBox() {
        about = "Samples a signal at each trigger and holds that value as a signal until the next trigger.";
        signal_in("in", "the signal to sample");
        trigger_in("hit", "a bang, a positive number or a signal rising above 0.5 takes a sample");
        signal_out("out", "the last sample");
        unit = std::make_shared<SampleHoldUnit>(knobs());
    }
};

struct FollowUnit : Unit {
    pt::Follower follower;
    FollowUnit(std::vector<Knob> k) : Unit(std::move(k), 2) { follower.init(sound_rate); }
    void reset() override { follower = {}; follower.init(sound_rate); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            s.out[0][i] = follower.process(s.in[0][i]);
            s.out[1][i] = follower.centroid();
        }
    }
};

struct FollowBox : SoundBox {
    FollowBox() {
        about = "Follows how loud and bright a sound is. Try either output into snapshot and then view.";
        signal_in("in", "the sound to listen to");
        signal_out("level", "a smooth measure of loudness");
        signal_out("bright", "from 0 for low tones to 1 for high ones");
        unit = std::make_shared<FollowUnit>(knobs());
    }
};

struct OnsetUnit : Unit {
    pt::OnsetDetector detector;
    OnsetUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { detector.init(sound_rate); }
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) s.out[0][i] = detector.process(s.in[0][i]);
    }
};

struct OnsetBox : SoundBox {
    OnsetBox() {
        about = "Detects the start of a note or hit. Plug it into edge for a bang or straight into a drum.";
        signal_in("in", "the sound to listen to");
        signal_out("hit", "one sample at 1 for each attack, at least 50 ms apart");
        unit = std::make_shared<OnsetUnit>(knobs());
    }
};

// One writer (sound), one reader (document). Publish a slot only after filling
// it and reuse it only after the reader has copied it. Never wait for the UI.
template<class T, size_t Size>
struct Inbox {
    std::array<T, Size> slots;
    std::atomic<size_t> head{0}, tail{0};
    void send(T item) {
        const size_t here = head.load(std::memory_order_relaxed);
        const size_t next = (here + 1) % Size;
        if (next == tail.load(std::memory_order_acquire)) return;
        slots[here] = item;
        head.store(next, std::memory_order_release);
    }
    bool receive(long long until, T& item) {
        const size_t here = tail.load(std::memory_order_relaxed);
        if (here == head.load(std::memory_order_acquire) || slots[here].sample >= until) return false;
        item = slots[here];
        tail.store((here + 1) % Size, std::memory_order_release);
        return true;
    }
};

struct SnapshotUnit : Unit {
    struct Reading { long long sample; float value; };
    Inbox<Reading, 64> inbox;
    double phase = 0;
    SnapshotUnit(std::vector<Knob> k) : Unit(std::move(k), 0) {}
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            phase += limit(s.in[1][i], 0, 120);
            if (phase >= sound_rate) {
                phase -= sound_rate;
                inbox.send({s.first + i, s.in[0][i]});
            }
        }
    }
};

struct SnapshotBox : SoundBox {
    SnapshotBox() {
        about = "Reads a signal at regular intervals and sends ordinary numbers. Only the latest reading matters.";
        signal_in("in", "the signal to read");
        dial("rate", 30, 0, 120, "readings per second, 0 pauses");
        add_output("value", Type::Number, "the latest sample", Flow::Value);
        unit = std::make_shared<SnapshotUnit>(knobs());
    }
    bool read_sound(long long until, long long& sample, Value& v) override {
        auto& inbox = static_cast<SnapshotUnit&>(*unit).inbox;
        SnapshotUnit::Reading r;
        if (!inbox.receive(until, r)) return false;
        while (inbox.receive(until, r)) {}
        sample = r.sample;
        v = double(r.value);
        return true;
    }
};

struct EdgeUnit : Unit {
    struct Hit { long long sample; };
    // Even alternating high and low samples fit for the engine's 250 ms catch-up window.
    Inbox<Hit, 8192> inbox;
    bool high = false;
    EdgeUnit(std::vector<Knob> k) : Unit(std::move(k), 0) {}
    void process(const Sound& s) override {
        for (int i = 0; i < s.count; ++i) {
            const float x = s.in[0][i] - s.in[1][i];
            if (!high && x > 0) {
                high = true;
                inbox.send({s.first + i});
            } else if (high && x <= -limit(s.in[2][i], 0, 20000)) {
                high = false;
            }
        }
    }
};

struct EdgeBox : SoundBox {
    EdgeBox() {
        about = "Sends a bang each time a signal rises above the threshold. Try onset into edge into counter.";
        signal_in("in", "the signal to watch");
        dial("threshold", 0.5, -20000, 20000, "cross above this level to fire");
        dial("gap", 0.2, 0, 20000, "how far below the threshold it must fall before firing again");
        add_output("bang", Type::Bang, "one bang per rising edge", Flow::Event);
        unit = std::make_shared<EdgeUnit>(knobs());
    }
    bool read_sound(long long until, long long& sample, Value& v) override {
        EdgeUnit::Hit hit;
        if (!static_cast<EdgeUnit&>(*unit).inbox.receive(until, hit)) return false;
        sample = hit.sample;
        v = Bang{};
        return true;
    }
};

template<class T>
std::unique_ptr<Box> create() { return std::make_unique<T>(); }

}  // namespace

std::vector<BoxKind> analysis_boxes() {
    return {
        {"slope", create<SlopeBox>, "sound: sources"},
        {"samplehold", create<SampleHoldBox>, "sound: effects"},
        {"follow", create<FollowBox>, "sound: listening"},
        {"onset", create<OnsetBox>, "sound: listening"},
        {"snapshot", create<SnapshotBox>, "sound: listening"},
        {"edge", create<EdgeBox>, "sound: listening"},
    };
}
}  // namespace dsp
