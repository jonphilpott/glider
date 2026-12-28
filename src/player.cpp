// player.cpp - see player.hpp.
#include "player.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "script.hpp"
#include "sampling.hpp"

namespace {

// Where sound and numbers come in. Each input has two outputs: first everything added
// together, and then (`count` further on) only what came down signal wires. Drums and
// envelopes use the second, as they are told about numbers separately. If they saw the
// number in the signal as well, one tap would be heard as two.
struct EntranceUnit : Unit {
    const int count, pair;
    std::vector<float> value, target, share;  // numbers, sliding towards where they should be
    std::vector<int> gap, tap;                // for bangs: samples still to go

    EntranceUnit(const std::vector<Player::Input>& in, int pair)
        : Unit(std::vector<Knob>(in.size()), (int)in.size() * 2), count((int)in.size()), pair(pair), gap(in.size()), tap(in.size()) {
        for (auto& i : in) {
            value.push_back((float)i.start);
            share.push_back(i.glide > 0 ? 1 - std::exp(-1 / ((float)i.glide * sound_rate)) : 1);
        }
        target = value;
    }
    void trigger(int k, float v, bool bang) override {
        if (bang) tap[k] = sound_rate / 100;  // a bang is on for 10 ms
        else target[k] = v;
        // If it was on already, it goes off for an instant, so that it can be seen to come on.
        if (bang ? target[k] <= 1 : share[k] == 1 && v > 0) gap[k] = 1;
    }
    void process(const Sound& s) override {
        for (int k = 0; k < count; ++k)
            for (int i = 0; i < s.count; ++i) {
                float wire = s.in[k][i];
                if (k == pair) wire += (1 - s.wired[k]) * s.in[k + 1][i];
                if (k == pair + 1 && pair >= 0) wire += (1 - s.wired[k]) * s.in[k - 1][i];
                value[k] += share[k] * (target[k] - value[k]);
                float now = tap[k] > 0 ? std::max(1.0f, value[k]) : value[k];
                if (gap[k] > 0) now = 0;
                tap[k] = std::max(0, tap[k] - 1);
                gap[k] = std::max(0, gap[k] - 1);
                s.out[k][i] = wire + now;
                s.out[count + k][i] = wire;
            }
    }
};

// Where it goes out. Having this means that the wires outside needn't change when
// everything inside does.
struct ExitUnit : Unit {
    explicit ExitUnit(size_t n) : Unit(std::vector<Knob>(n), (int)n) {}
    void process(const Sound& s) override {
        for (int k = 0; k < outs; ++k) std::copy(s.in[k], s.in[k] + s.count, s.out[k]);
    }
};

}  // namespace

Player::Player(std::vector<Input> i, std::vector<std::string> o, int pair)
    : inputs(std::move(i)), outputs(std::move(o)), in(std::make_shared<EntranceUnit>(inputs, pair)),
      out(std::make_shared<ExitUnit>(outputs.size())) {
    for (auto& input : inputs) latest.push_back(input.start);
}

void Player::gather(std::vector<UnitPtr>& units, std::vector<Connection>& all) const {
    units.push_back(in);
    for (auto& p : parts) units.push_back(p.second->unit);
    all.insert(all.end(), wires.begin(), wires.end());
}

void Player::arrive(int input, const Value& v, When when) {
    if (!v.is_bang() && !v.number()) return;
    const double number = v.is_bang() ? 1 : *v.number();
    if (!std::isfinite(number)) return;
    if (!v.is_bang()) latest[input] = number;
    audio().trigger(*in, input, number, v.is_bang(), when);
    for (const Listener& l : listeners)
        if (l.input == input) audio().trigger(*l.box->unit, l.dial, number, v.is_bang(), when);
}

// Scheme turns the descriptions into #(outputs parts). Each output is #f or a source, and
// each part is
//     (place kind (input . what) ...)
// where `what` is a number, a word or a source. A source is (part . output) for one that
// came earlier in the list, or (name . 0) for one of our own inputs. See glider-sound-plan.
void Player::play(SCM sounds, When when) {
    static SCM planner = scheme_procedure("glider-sound-plan");
    SCM plan, names = SCM_EOL;
    for (size_t i = outputs.size(); i-- > 0;) names = scm_cons(to_scheme_text(outputs[i]), names);
    {
        TimeLimit limit(run_limit);
        plan = scm_call_2(planner, names, sounds);
    }
    error = from_scheme_text(scm_car(plan));
    if (!error.empty() || scm_is_false(scm_cdr(plan))) return;

    struct Setting {
        SoundBox* box;
        int dial;
        double value;
    };
    std::vector<Setting> knobs;
    std::vector<std::function<void()>> tables;
    std::map<std::string, std::unique_ptr<SoundBox>> fresh;
    std::vector<SoundBox*> list;
    std::vector<Connection> joins;
    std::vector<Listener> ears;

    // Join a source to an input of some unit. False if there's no such source.
    auto join = [&](SCM source, const UnitPtr& to, int dial, bool only_wires) {
        const int number = scm_to_int(scm_cdr(source));
        if (!scm_is_string(scm_car(source))) {
            joins.push_back({list[scm_to_int(scm_car(source))]->unit, number, to, dial});
            return -1;
        }
        const std::string name = from_scheme_text(scm_car(source));
        for (int k = 0; k < (int)inputs.size(); ++k)
            if (inputs[k].name == name) {
                joins.push_back({in, only_wires ? k + (int)inputs.size() : k, to, dial});
                return k;
            }
        error = "there is no signal input called " + name + " here";
        if (name == "freq") error += ", which is what pitch~ means";
        if (name == "gate") error += ", which is what gate~ means";
        return -1;
    };

    // 1. Find each part among those we have, or make it. Nothing is altered yet, in case
    //    there's a mistake further on.
    for (SCM l = scm_c_vector_ref(scm_cdr(plan), 1); scm_is_pair(l); l = scm_cdr(l)) {
        const std::string place = from_scheme_text(scm_caar(l)), kind = from_scheme_text(scm_cadr(scm_car(l)));
        auto had = parts.find(place);
        SoundBox* b = had == parts.end() ? nullptr : had->second.get();
        const bool is_new = !b;
        if (is_new) {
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
            if (name == "data") {
                auto commit = dsp::prepare_data(*b, from_scheme(what), error);
                if (!error.empty()) return;
                if (commit) tables.push_back(std::move(commit));
                continue;
            }
            size_t k = 0;
            while (k < b->dials.size() && b->dials[k].name != name) ++k;
            if (k == b->dials.size()) {
                error = kind + " has no " + name;
                return;
            }
            auto& d = b->dials[k];
            if (scm_is_pair(what)) {
                const int input = join(what, b->unit, (int)k, d.knob.trigger);
                if (!error.empty()) return;
                wired[k] = true;
                if (input >= 0 && d.knob.trigger) {
                    ears.push_back({b, (int)k, input});
                    // If a note is being held, a new envelope should join in. The engine
                    // hasn't met it yet, so we can still tell it directly.
                    if (is_new && kind == "envelope" && latest[input] > 0 && inputs[input].name == "gate")
                        b->unit->trigger((int)k, (float)latest[input], false);
                }
            } else if (scm_is_string(what)) {
                const std::string word = from_scheme_text(what);
                auto at = std::find(d.choices.begin(), d.choices.end(), word);
                if (at == d.choices.end()) {
                    error = kind + "~: " + name + " can't be " + word;
                    for (size_t i = 0; i < d.choices.size(); ++i) error += (i ? ", " : ". Try ") + d.choices[i];
                    return;
                }
                value[k] = (double)(at - d.choices.begin());
            } else {
                value[k] = scm_to_double(what);
                if (d.setting) value[k] = std::clamp(value[k], d.low, d.high);
                told[k] = true;
            }
        }
        // A signal is added to its knob, so if there's nothing but a signal the knob
        // must be at 0. (Or at 1, where they're multiplied.)
        for (size_t k = 0; k < value.size(); ++k) {
            if (wired[k] && !told[k]) value[k] = b->dials[k].knob.times ? 1 : 0;
            knobs.push_back({b, (int)k, value[k]});
        }
    }
    int side = 0;
    for (SCM l = scm_c_vector_ref(scm_cdr(plan), 0); scm_is_pair(l); l = scm_cdr(l), ++side)
        if (scm_is_pair(scm_car(l))) join(scm_car(l), out, side, false);
    if (!error.empty()) return;

    // 3. All is well. Keep the parts that are still wanted, and let the others go.
    const std::set<SoundBox*> wanted(list.begin(), list.end());
    bool different = !fresh.empty();
    for (auto it = parts.begin(); it != parts.end();) {
        if (wanted.count(it->second.get())) {
            ++it;
        } else {
            it = parts.erase(it);
            different = true;
        }
    }
    for (auto& f : fresh) parts[f.first] = std::move(f.second);
    for (auto& commit : tables) commit();
    for (const Setting& s : knobs) s.box->put(s.dial, s.value, when);
    for (SoundBox* b : list) b->plugged_in = true;
    auto same = [](const Connection& a, const Connection& b) {
        return a.from == b.from && a.out == b.out && a.to == b.to && a.in == b.in;
    };
    different = different || !std::equal(joins.begin(), joins.end(), wires.begin(), wires.end(), same);
    wires = std::move(joins);
    listeners = std::move(ears);
    changed = changed || different;
}
