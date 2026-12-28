// audio.hpp - THE SOUND ENGINE. It knows nothing about windows, speakers or Scheme, so it
// can be tested by asking it for a few seconds of sound and looking at the numbers.
//
// Sound is a stream of numbers called "samples", 48000 a second, each saying where the
// speaker's cone should be, from -1 to 1. On a signal wire there is one stream.
//
// TWO THREADS. The speakers ask for more sound every few milliseconds, on a thread of
// their own (the "sound thread"). Being late means a gap, and an ugly click. So that
// thread must never wait: no locks, no asking for memory, no files, and no Scheme. All
// the rest happens on the "main thread". They speak to each other in only three ways:
//
//   1. PLANS. The main thread writes a list of what to work out, in what order, and
//      hands over the whole list by swapping one pointer. A plan never changes after that.
//   2. MESSAGES. "At sample 48213, turn this knob to 800." They go through a queue.
//   3. "ATOMIC" numbers, which are safe to read while another thread writes them.
//
// And nothing the sound thread might still be using is ever deleted under its feet: the
// main thread holds on to it until the sound thread has moved on.
#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

constexpr int sound_rate = 48000;  // samples per second
constexpr int sound_block = 64;    // we work in blocks of up to this many
constexpr int most_knobs = 8;      // for one unit
constexpr int most_outs = 16;

// What a unit is given for each block.
struct Sound {
    long long first = 0;  // absolute sample number of this block
    int count = 0;                            // how many samples to make: 1 to sound_block
    const float* in[most_knobs] = {};         // each knob, with any signal wired to it
    float wired[most_knobs] = {};             // is there a signal? 0 no, 1 yes, between while fading
    float* out[most_outs] = {};               // where to put the results
    float* speakers[2] = {};                  // add to these to be heard
};

// An input of a unit. It is always both a knob and a socket: numbers turn the knob, and a
// signal is ADDED to it. So a slow wave plugged into an oscillator's pitch wobbles it
// around wherever the knob is, just as on a modular synthesizer.
struct Knob {
    float start = 0;
    float glide = 0.005f;  // seconds, roughly, to move to a new setting. A sudden jump clicks.
    bool times = false;    // a signal MULTIPLIES this one, instead of being added
    bool trigger = false;  // not really a knob: things that arrive are for trigger()
};

// A unit makes or changes sound. Every box with signal wires has one. The box lives on
// the main thread and its unit on the sound thread; synth.cpp has both halves of each.
class Unit {
public:
    Unit(std::vector<Knob> knobs, int outs);
    virtual ~Unit() = default;
    Unit(const Unit&) = delete;

    // These three are only ever called on the sound thread.
    virtual void process(const Sound& s) = 0;
    // Something arrived at a trigger input: a number, or a bang (when value is 1).
    virtual void trigger(int /*input*/, float /*value*/, bool /*bang*/) {}
    // Forget everything. Called if the sound has turned into nonsense (see Audio::run).
    virtual void reset() {}

    const std::vector<Knob> knobs;
    const int outs;

    // The UI requests one short capture. A negative request hands the array
    // back to the UI. The audio thread never waits or allocates.
    static constexpr int preview_size = 256;
    bool preview(int output, float* dest);

    // Put a knob straight to a value. Only for before the unit is first plugged in.
    void preset(int knob, float value) { now[knob] = target[knob] = value; }

private:
    friend class Audio;
    std::atomic<int> capture{-1};
    int captured = -1, filled = 0;
    float samples[preview_size]{};
    float now[most_knobs] = {}, target[most_knobs] = {};
    float made[most_outs][sound_block] = {};  // our output for this block
    bool known = false;                       // main thread: has the engine met us?
};
using UnitPtr = std::shared_ptr<Unit>;

// A signal wire between two units.
struct Connection {
    UnitPtr from;
    int out;
    UnitPtr to;
    int in;
};

struct Note {
    double pitch;    // MIDI note number: 60 is middle C, 69 is 440 Hz
    double seconds, volume;
    double late;     // how long ago it was due
    bool now = false;  // see When
};

// When should something take effect? Boxes run once per screen refresh, about every 16 ms.
// If clocked notes began as soon as we heard about them, rhythms would wobble by that much.
// So those play a fixed `delay` after they were DUE, and the rhythm is exact. But when
// it's you pressing a button there's nothing to be in time with, so `now` means at once.
struct When {
    double late = 0;  // how long ago it was due, in seconds
    bool now = false;
};

class Audio {
public:
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;

    // ---- for the main thread ----
    // Everything there is, and how it's wired. Call it whenever that changes: sounds that
    // aren't affected carry on without a hiccup.
    void connect(const std::vector<UnitPtr>& units, const std::vector<Connection>& wires);
    void turn(Unit& unit, int knob, double value, When when);
    void trigger(Unit& unit, int input, double value, bool bang, When when);
    void beep(const Note& note);
    // The device can have requested samples ahead of the document clock.
    double sample_now() const { return clock_known.load() ? clock() * sound_rate + clock_offset.load() : 0; }
    long long rendered() const { return written.load(); }
    void tidy();  // call now and then, to let go of things no longer in use

    // ---- for the sound thread ----
    // Make this many "frames": a sample for the left speaker, then one for the right.
    // Sound thread: the speakers have just asked for this many. render() then makes them.
    void asked_for(int frames);
    void render(float* out, int frames);

    // Where the time comes from, in seconds. Tests replace it with a pretend one.
    double (*clock)();
    // How long clocked notes wait. We hear about one up to a screen refresh late (17 ms), and
    // the speakers may already have taken all the sound before that, a lump at a time. So:
    // a refresh, a lump, and a little to spare. Usually about 27 ms.
    double delay() const { return 0.022 + lump.load() / sound_rate; }

private:
    // A wire that remembers how far it has faded in or out, so that plugging one in, or
    // pulling it out, doesn't click.
    struct Cable {
        UnitPtr from, to;
        int out = 0, in = 0;
        std::atomic<float> gain{0};
        // Only for loops: the last block that went through. See run().
        float past[sound_block] = {};
        int at = 0;
    };
    using CablePtr = std::shared_ptr<Cable>;
    bool held(const Cable& c) const;
    struct Feed {
        CablePtr cable;
        bool leaving;  // it's been unplugged, and is fading away
        bool loops;    // it leads back to something earlier in the plan
    };
    struct Step {
        UnitPtr unit;
        std::vector<Feed> feeds;
    };
    struct Plan {
        long long serial = 0;
        std::vector<Step> steps;    // in order, so that sources come first
        std::vector<CablePtr> loops;
    };
    struct Message {
        enum Kind { Turn, Trigger, Bang, Beep } kind;
        Unit* unit;
        int input;
        float a, b, c;
        long long due;  // the sample at which it takes effect
    };
    struct Voice {      // a beep
        long long start = 0, age = 0;
        double step = 0, phase = 0, fade = 0, level = 0;
    };

    // The queue of messages. One thread only ever adds and the other only ever removes,
    // so two positions that chase each other round a circle are all it needs. This is a
    // "single producer, single consumer ring buffer".
    static constexpr size_t queue_size = 8192;
    std::vector<Message> queue;
    std::atomic<size_t> added{0}, removed{0};
    void send(Message m, When when);

    // Shared between the threads.
    std::atomic<Plan*> next{nullptr};        // waiting to be picked up
    std::atomic<long long> playing{-1};      // the serial number of the plan in use
    std::atomic<long long> written{0};       // samples made so far
    std::atomic<double> clock_offset{0};     // sample number = seconds * rate + clock_offset
    std::atomic<bool> clock_known{false};
    std::atomic<double> lump{256};           // how many samples the speakers take at a time

    // Main thread only.
    std::vector<std::unique_ptr<Plan>> plans;
    long long serial = 0;
    std::map<std::tuple<Unit*, int, Unit*, int>, CablePtr> cables, leaving;
    std::vector<UnitPtr> units;              // the ones in use
    struct Kept { UnitPtr unit; long long unused_since; };
    std::vector<Kept> kept;                  // every unit that messages might mention
    void make_plan();

    // Sound thread only.
    Plan* plan = nullptr;
    std::vector<Message> waiting;            // sorted, soonest last
    std::vector<Voice> voices;
    struct Master;                           // the last things done before the speakers
    std::unique_ptr<Master> master;
    void take_messages();
    void deliver(const Message& m);
    void run(long long first, int count, float* left, float* right);
};

// The one that plays through the speakers.
Audio& audio();
