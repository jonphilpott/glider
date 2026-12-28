// audio.cpp - see audio.hpp for the idea.
#include "audio.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <set>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "pt/filter/dc_blocker.h"
#include "pt/fx/limiter.h"

static constexpr size_t most_waiting = 8192, most_voices = 64;

Unit::Unit(std::vector<Knob> k, int o) : knobs(std::move(k)), outs(o) {
    for (size_t i = 0; i < knobs.size(); ++i) preset((int)i, knobs[i].start);
}

bool Unit::preview(int output, float* dest) {
    if (output < 0 || output >= outs || capture.load(std::memory_order_acquire) >= 0) return false;
    bool ready = captured == output;
    if (ready) std::copy_n(samples, preview_size, dest);
    capture.store(output, std::memory_order_release);
    return ready;
}

struct Audio::Master {
    pt::DcBlocker steady[2];  // a cone pushed to one side and held there does no good at all
    pt::Limiter limiter;      // turns things down smoothly when they get too loud
};

static double steady_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Audio::Audio() : clock(steady_seconds), master(new Master) {
    // All the memory the sound thread will ever need, asked for now.
    queue.resize(queue_size);
    waiting.reserve(most_waiting);
    voices.reserve(most_voices);
    for (auto& s : master->steady) s.init(sound_rate, 10);
    master->limiter.init(sound_rate);
}
Audio::~Audio() = default;

Audio& audio() {
    static Audio the_one;
    return the_one;
}

// ------------------------------------------------------------ main thread ---

void Audio::connect(const std::vector<UnitPtr>& now, const std::vector<Connection>& wires) {
    // 1. Meet any new units, and hold on to them in case messages are on their way when
    //    their boxes are deleted.
    units = now;
    std::set<const Unit*> met;
    for (const UnitPtr& u : units)
        if (!u->known) {
            u->known = true;
            met.insert(u.get());
            kept.push_back({u, -1});
        }

    // 2. Match the wires with the cables we have. A cable that's still wanted is kept, with
    //    its place in its fade. A new one starts silent and fades in.
    std::map<std::tuple<Unit*, int, Unit*, int>, CablePtr> old = std::move(cables);
    old.insert(leaving.begin(), leaving.end());
    cables.clear();
    leaving.clear();
    for (const Connection& w : wires) {
        if (w.out >= w.from->outs || w.in >= (int)w.to->knobs.size()) continue;
        auto key = std::make_tuple(w.from.get(), w.out, w.to.get(), w.in);
        auto had = old.find(key);
        if (had != old.end()) {
            cables[key] = had->second;
            old.erase(had);
        } else if (!cables.count(key)) {
            auto c = std::make_shared<Cable>();
            c->from = w.from;
            c->to = w.to;
            c->out = w.out;
            c->in = w.in;
            // One exception. An envelope going into a gain keeps it quiet, so while its cable
            // faded in, the gain would be wide open: a puff of sound. If the gain is brand
            // new, nobody has heard it yet, so there's nothing to fade from.
            if (w.to->knobs[w.in].times && met.count(w.to.get())) c->gain = 1;
            cables[key] = c;
        }
    }
    // 3. The others have been unplugged. Those still making a sound must fade first.
    for (auto& entry : old)
        if (entry.second->gain.load() > 0) leaving.insert(entry);
    make_plan();
}

// The same goes for a gain that's being taken away: until its own sound has faded, whatever
// was holding it down must carry on.
bool Audio::held(const Cable& c) const {
    return c.to->knobs[c.in].times && std::find(units.begin(), units.end(), c.to) == units.end();
}

void Audio::make_plan() {
    auto fresh = std::make_unique<Plan>();
    fresh->serial = ++serial;

    // 1. Everything in use, plus whatever is at either end of a fading cable.
    std::vector<UnitPtr> all = units;
    auto include = [&](const UnitPtr& u) {
        if (std::find(all.begin(), all.end(), u) == all.end()) all.push_back(u);
    };
    std::vector<std::pair<CablePtr, bool>> every;
    for (auto& c : cables) every.push_back({c.second, false});
    for (auto& c : leaving) {
        every.push_back({c.second, !held(*c.second)});
        include(c.second->from);
        include(c.second->to);
    }

    // 2. Put sources before whatever they feed, in the same way as engine.cpp. A cable that
    //    leads back to something still in progress is a loop.
    struct Node {
        std::vector<size_t> to;  // cables going out, as positions in `every`
        int visit = 0;           // 0 new, 1 in progress, 2 done
    };
    std::map<Unit*, Node> nodes;
    for (size_t i = 0; i < every.size(); ++i) nodes[every[i].first->from.get()].to.push_back(i);
    std::vector<bool> loops(every.size(), false);
    std::vector<UnitPtr> finished;
    std::function<void(const UnitPtr&)> visit = [&](const UnitPtr& u) {
        Node& n = nodes[u.get()];
        n.visit = 1;
        for (size_t i : n.to) {
            int state = nodes[every[i].first->to.get()].visit;
            if (state == 1) loops[i] = true;
            if (state == 0) visit(every[i].first->to);
        }
        n.visit = 2;
        finished.push_back(u);
    };
    for (const UnitPtr& u : all)
        if (nodes[u.get()].visit == 0) visit(u);

    // 3. Write it down.
    for (auto it = finished.rbegin(); it != finished.rend(); ++it) {
        Step step{*it, {}};
        for (size_t i = 0; i < every.size(); ++i)
            if (every[i].first->to == *it) step.feeds.push_back({every[i].first, every[i].second, loops[i]});
        fresh->steps.push_back(std::move(step));
    }
    for (size_t i = 0; i < every.size(); ++i)
        if (loops[i]) fresh->loops.push_back(every[i].first);

    // 4. Leave it where the sound thread will find it. If the last one is still there, it
    //    was never used and never will be.
    Plan* passed_over = next.exchange(fresh.get());
    plans.push_back(std::move(fresh));
    plans.erase(std::remove_if(plans.begin(), plans.end(), [&](const std::unique_ptr<Plan>& p) { return p.get() == passed_over; }),
                plans.end());
    tidy();
}

void Audio::tidy() {
    // 1. Plans older than the one that's playing are finished with.
    const long long current = playing.load();
    plans.erase(std::remove_if(plans.begin(), plans.end(), [&](const std::unique_ptr<Plan>& p) { return p->serial < current; }),
                plans.end());

    // 2. Cables that have faded right out can go. Those being held go after all the others.
    size_t before = leaving.size();
    bool fading = false;
    for (auto& c : leaving) fading = fading || (c.second->gain.load() > 0 && !held(*c.second));
    for (auto it = leaving.begin(); it != leaving.end();)
        it = it->second->gain.load() <= 0 || (!fading && held(*it->second)) ? leaving.erase(it) : std::next(it);
    if (leaving.size() != before) return make_plan();  // which will tidy again

    // 3. A unit nobody else holds can go once no message could still mention it. None is
    //    ever due more than half a second ahead (see send), so a second is plenty.
    const long long now = written.load();
    for (Kept& k : kept) {
        if (k.unit.use_count() > 1) k.unused_since = -1;
        else if (k.unused_since < 0) k.unused_since = now;
    }
    kept.erase(std::remove_if(kept.begin(), kept.end(),
                              [&](const Kept& k) { return k.unused_since >= 0 && now - k.unused_since > sound_rate; }),
               kept.end());
}

void Audio::send(Message m, When when) {
    // 1. On which sample should it happen? The sound thread keeps an eye on how sample
    //    numbers relate to the time.
    const long long made = written.load();
    m.due = made;
    if (!when.now && clock_known.load()) {
        double due = (clock() - when.late + delay()) * sound_rate + clock_offset.load();
        m.due = (long long)std::clamp(due, (double)made, made + sound_rate * 0.5);
    }
    // 2. Join the queue. If it's full, nobody is listening: there are no speakers.
    const size_t at = added.load(std::memory_order_relaxed);
    if (at - removed.load(std::memory_order_acquire) >= queue_size) return;
    queue[at % queue_size] = m;
    // "Release" promises that the message itself is seen before the new count is.
    added.store(at + 1, std::memory_order_release);
}

void Audio::turn(Unit& unit, int knob, double value, When when) {
    if (unit.known && std::isfinite(value)) send({Message::Turn, &unit, knob, (float)value, 0, 0, 0}, when);
}
void Audio::trigger(Unit& unit, int input, double value, bool bang, When when) {
    if (unit.known && std::isfinite(value))
        send({bang ? Message::Bang : Message::Trigger, &unit, input, (float)value, 0, 0, 0}, when);
}
void Audio::beep(const Note& n) {
    if (!std::isfinite(n.pitch) || n.pitch < 0 || n.pitch > 127 || !(n.volume >= 0.001)) return;
    send({Message::Beep, nullptr, 0, (float)n.pitch, (float)std::clamp(n.seconds, 0.01, 10.0),
          (float)std::min(n.volume, 1.0), 0}, {n.late, n.now});
}

// ----------------------------------------------------------- sound thread ---

void Audio::take_messages() {
    size_t from = removed.load(std::memory_order_relaxed);
    const size_t to = added.load(std::memory_order_acquire);
    for (; from != to; ++from) {
        const Message& m = queue[from % queue_size];
        if (waiting.size() == most_waiting) {  // absurdly busy: don't ask for more memory
            deliver(m);
            continue;
        }
        // Keep the list sorted, with the soonest at the end, where it's quick to remove.
        // Those due together must stay in the order they were sent.
        auto place = std::lower_bound(waiting.begin(), waiting.end(), m.due,
                                      [](const Message& w, long long due) { return w.due > due; });
        waiting.insert(place, m);
    }
    removed.store(from, std::memory_order_release);
}

void Audio::deliver(const Message& m) {
    switch (m.kind) {
        case Message::Turn: m.unit->target[m.input] = m.a; break;
        case Message::Trigger: m.unit->trigger(m.input, m.a, false); break;
        case Message::Bang: m.unit->trigger(m.input, 1, true); break;
        case Message::Beep:
            if (voices.size() < most_voices) {
                Voice v;
                v.start = m.due;
                // Each octave (12 notes) doubles the frequency.
                v.step = 2 * M_PI * 440 * std::pow(2.0, (m.a - 69) / 12) / sound_rate;
                v.fade = std::pow(0.001, 1 / ((double)m.b * sound_rate));  // to a thousandth
                v.level = m.c;
                voices.push_back(v);
            }
            break;
    }
}

void Audio::asked_for(int frames) {
    // Believe a larger lump at once, but come down from one gradually. A sudden change
    // would be heard as a stumble in the rhythm.
    const double now = lump.load(), wanted = std::clamp(frames, 64, 4096);
    lump.store(wanted > now ? wanted : now + (wanted - now) * 0.002);
}

void Audio::render(float* out, int frames) {
#if defined(__SSE__)
    // Sounds that die away reach numbers so tiny that processors handle them very slowly
    // ("denormals"). Ask for those to be treated as 0. Put it back afterwards.
    const unsigned int manners = _mm_getcsr();
    _mm_setcsr(manners | 0x8040);
#endif
    // 1. Work out how sample numbers relate to real time. The calls arrive a little
    //    unevenly, so follow the average instead of believing each one.
    long long at = written.load();
    const double measured = at - clock() * sound_rate, offset = clock_offset.load();
    if (!clock_known.load() || std::fabs(measured - offset) > 0.1 * sound_rate) clock_offset.store(measured);
    else clock_offset.store(offset + (measured - offset) * 0.02);
    clock_known.store(true);

    // 2. Is there a new plan?
    if (Plan* p = next.exchange(nullptr)) {
        plan = p;
        playing.store(p->serial);
    }
    take_messages();

    // 3. Make the sound, a block at a time. A block ends early if a message is due, so
    //    that every message takes effect on exactly the right sample.
    float left[sound_block], right[sound_block];
    while (frames > 0) {
        while (!waiting.empty() && waiting.back().due <= at) {
            deliver(waiting.back());
            waiting.pop_back();
        }
        int count = std::min(frames, sound_block);
        if (!waiting.empty()) count = (int)std::min<long long>(count, waiting.back().due - at);
        run(at, count, left, right);
        for (int i = 0; i < count; ++i) {
            *out++ = left[i];
            *out++ = right[i];
        }
        at += count;
        frames -= count;
        written.store(at);
    }
#if defined(__SSE__)
    _mm_setcsr(manners);
#endif
}

void Audio::run(long long first, int count, float* left, float* right) {
    std::fill(left, left + count, 0.0f);
    std::fill(right, right + count, 0.0f);
    static const float fade = 1 / (0.01f * sound_rate);  // cables take 10 ms to fade
    float input[most_knobs][sound_block], signal[sound_block], rest[sound_block];

    // 1. Each unit in turn.
    if (plan) for (Step& step : plan->steps) {
        Unit& u = *step.unit;
        Sound s;
        s.first = first;
        s.count = count;
        s.speakers[0] = left;
        s.speakers[1] = right;
        for (int k = 0; k < (int)u.knobs.size(); ++k) {
            // Add up the signals arriving here. `rest` is how much of "nothing plugged in"
            // remains while they fade in.
            std::fill(signal, signal + count, 0.0f);
            std::fill(rest, rest + count, 1.0f);
            for (Feed& f : step.feeds) {
                Cable& c = *f.cable;
                if (c.in != k) continue;
                float gain = c.gain.load(std::memory_order_relaxed);
                if (f.leaving && gain <= 0) continue;
                const float* from = c.from->made[c.out];
                for (int i = 0; i < count; ++i) {
                    gain = f.leaving ? std::max(0.0f, gain - fade) : std::min(1.0f, gain + fade);
                    // Round a loop, the sound can't have been made yet. So take it from
                    // exactly one block ago, however long this block is.
                    signal[i] += gain * (f.loops ? c.past[(c.at + i) % sound_block] : from[i]);
                    rest[i] -= gain;
                }
                c.gain.store(gain, std::memory_order_relaxed);
            }
            s.wired[k] = std::clamp(1 - rest[count - 1], 0.0f, 1.0f);

            // The knob, sliding towards where it was last put: a fixed share of what's left
            // at each sample, so it slows as it arrives.
            const Knob& knob = u.knobs[k];
            float now = u.now[k];
            const float to = u.target[k];
            const float share = knob.glide > 0 ? 1 - std::exp(-1 / (knob.glide * sound_rate)) : 1;
            for (int i = 0; i < count; ++i) {
                if (now != to) {
                    now += (to - now) * share;
                    if (std::fabs(to - now) <= 1e-6f + 1e-5f * std::fabs(to)) now = to;
                }
                input[k][i] = knob.times ? now * (signal[i] + std::max(0.0f, rest[i])) : now + signal[i];
            }
            u.now[k] = now;
            s.in[k] = input[k];
        }
        for (int o = 0; o < u.outs; ++o) s.out[o] = u.made[o];
        u.process(s);

        // If something has gone wrong and it's making infinities, they'd stick in the memory
        // of every filter and echo from here on. Silence it, and let it start again.
        bool sane = true;
        for (int o = 0; o < u.outs; ++o)
            for (int i = 0; i < count; ++i)
                if (!(std::fabs(u.made[o][i]) < 1e6f)) sane = false;
        if (!sane) {
            for (auto& made : u.made) std::fill(made, made + sound_block, 0.0f);
            u.reset();
        }
        int port = u.capture.load(std::memory_order_acquire);
        if (port >= 0) {
            int n = std::min(count, Unit::preview_size - u.filled);
            std::copy_n(u.made[port], n, u.samples + u.filled);
            u.filled += n;
            if (u.filled == Unit::preview_size) {
                u.filled = 0;
                u.captured = port;
                u.capture.store(-1, std::memory_order_release);
            }
        }
    }

    // 2. Remember what went into each loop, for next time.
    if (plan) for (CablePtr& c : plan->loops) {
        const float* from = c->from->made[c->out];
        for (int i = 0; i < count; ++i) c->past[(c->at + i) % sound_block] = from[i];
        c->at = (c->at + count) % sound_block;
    }

    // 3. The beeps. Mixing sound really is just adding.
    for (Voice& v : voices)
        for (int i = 0; i < count; ++i) {
            // Rise over 3 ms, as jumping straight to full volume clicks.
            double attack = std::min(1.0, v.age++ / (0.003 * sound_rate));
            float x = (float)(std::sin(v.phase) * v.level * attack);
            left[i] += x;
            right[i] += x;
            v.phase = std::fmod(v.phase + v.step, 2 * M_PI);
            v.level *= v.fade;
        }
    voices.erase(std::remove_if(voices.begin(), voices.end(), [](const Voice& v) { return v.level < 0.0002; }), voices.end());

    // 4. Protect the speakers, and your ears.
    for (int i = 0; i < count; ++i) {
        for (float* x : {&left[i], &right[i]})
            *x = std::isfinite(*x) ? std::clamp(*x, -8.0f, 8.0f) : 0;
        left[i] = master->steady[0].process(left[i]);
        right[i] = master->steady[1].process(right[i]);
        master->limiter.process(left[i], right[i]);
        // It takes the limiter a moment to notice a sudden bang.
        left[i] = std::clamp(left[i], -1.0f, 1.0f);
        right[i] = std::clamp(right[i], -1.0f, 1.0f);
    }
}
