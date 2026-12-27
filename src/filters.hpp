// filters.hpp - two famous filters, from Jon's buddhabox-framework (commit 310c7ac), which
// explains them at length. The only change is to the sample rate. MIT licence,
// Copyright (c) 2026 Jon Philpott.
//
// Both let through what's below the cutoff, and both bend the sound as it gets louder,
// which is where their character comes from. That's also what stops the resonance from
// running away: it goes back round through something that can only get so loud.
#pragma once

#include <algorithm>
#include <cmath>

#include "audio.hpp"
#include "pt/core/math.h"

// Four simple filters in a row (a "ladder"), as Robert Moog built in 1965. Each takes off
// 6 dB per octave, so together they are steep. The output is fed back, upside down, to
// make the resonance. That also thins out the bass, as it does in the original.
class MoogFilter {
public:
    void set(float hz, float resonance) {
        g = 1 - std::exp(-2 * (float)M_PI * std::min(hz, sound_rate * 0.45f) / sound_rate);
        k = resonance * 3.99f;  // at 4 it would whistle for ever
    }
    float process(float in) {
        float x = in - k * s[3];
        x = x / (1 + std::fabs(x));  // a very gentle kind of clipping
        for (float& stage : s) x = stage += g * (x - stage);
        return s[3];
    }

private:
    float g = 0, k = 0, s[4] = {};
};

// The one in Korg's MS-20 (1978): two stages, with the feedback passing through a third
// that takes out the bass. Turned up, it screams.
class Ms20Filter {
public:
    void set(float hz, float resonance) {
        g = std::tan((float)M_PI * std::min(hz, sound_rate * 0.45f) / sound_rate);
        k = 2.1f * resonance;
        a = g / (1 + g);
        low = (k - k * a) / (1 + g);
        high = -1 / (1 + g);
        first = 1 / (1 - k * a + k * a * a);
    }
    float process(float in) {
        // Each stage gives its answer for this very sample, not the last one, which takes
        // some algebra beforehand (that's what `first` is for), but keeps it in tune.
        float v = (in * room - z1) * a;
        const float one = v + z1;
        z1 = one + v;
        const float u = pt::softClip(first * (one + low * z2 + high * z3));
        v = (u - z2) * a;
        const float out = v + z2;
        z2 = out + v;
        v = (k * out - z3) * a;
        z3 = v + z3 + v;
        return out / room;
    }

private:
    static constexpr float room = 0.25f;  // keep it quiet inside, so it doesn't clip too soon
    float g = 0, a = 0, k = 0, low = 0, high = 0, first = 1, z1 = 0, z2 = 0, z3 = 0;
};
