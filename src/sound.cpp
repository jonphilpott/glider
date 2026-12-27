// sound.cpp - plays sine-wave notes at the right moment.
//
// Sound is made in small blocks. Every few milliseconds SDL calls fill() on a
// thread of its own and asks for the next block of "samples": the position of the
// speaker cone, 48000 times a second. If fill() is ever late, you hear a click, so
// it must never wait for Scheme or for the screen.
//
// TIMING. Boxes run once per screen refresh, about every 16 ms. If each note began
// as soon as we heard about it, rhythms would wobble by that much, and ears are very
// good at noticing. Instead every note plays a fixed 60 ms after it was DUE. The
// delay is constant, so the rhythm is exact.
#include "sound.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <vector>

static const int rate = 48000;       // samples per second
static const double delay = 0.06;    // must be longer than a frame plus a block
static const size_t most_voices = 64;

struct Voice {
    long long start;   // the sample number at which it begins
    double step;       // how far round the sine wave to move per sample
    double phase = 0;  // where we are in the wave now
    double fade;       // multiply the loudness by this each sample
    double level;
    long long age = 0;
};

static SDL_AudioStream* stream = nullptr;
static std::vector<Voice> voices;    // shared with fill(); lock the stream to use it
static long long written = 0;        // samples made so far
static double clock_offset = 0;      // sample number = seconds * rate + clock_offset
static bool clock_known = false;

static double seconds_now() { return SDL_GetTicksNS() / 1e9; }

static void SDLCALL fill(void*, SDL_AudioStream* out, int needed, int) {
    // 1. Work out how sample numbers relate to real time. The calls arrive a little
    //    unevenly, so follow the average instead of believing each one.
    double measured = written - seconds_now() * rate;
    if (!clock_known || std::fabs(measured - clock_offset) > 0.1 * rate) clock_offset = measured;
    else clock_offset += (measured - clock_offset) * 0.02;
    clock_known = true;

    float block[512];
    for (int left = needed / (int)sizeof(float); left > 0;) {
        int count = std::min(left, 512);
        std::fill(block, block + count, 0.0f);
        // 2. Add every voice into the block. Mixing sound really is just adding.
        for (Voice& v : voices)
            for (int i = 0; i < count; ++i) {
                if (written + i < v.start) continue;  // not its turn yet
                // Rise over 3 ms, as jumping straight to full volume clicks.
                double attack = std::min(1.0, v.age / (0.003 * rate));
                block[i] += (float)(std::sin(v.phase) * v.level * attack);
                v.phase = std::fmod(v.phase + v.step, 2 * M_PI);
                v.level *= v.fade;
                v.age++;
            }
        // 3. tanh squashes anything too loud smoothly, instead of chopping the top
        //    off the wave, which sounds horrible.
        for (int i = 0; i < count; ++i) block[i] = std::tanh(block[i]);
        SDL_PutAudioStreamData(out, block, count * (int)sizeof(float));
        written += count;
        left -= count;
    }
    // 4. Forget voices that have faded away.
    voices.erase(std::remove_if(voices.begin(), voices.end(), [](const Voice& v) { return v.level < 0.0002; }),
                 voices.end());
}

bool start_sound() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    voices.reserve(most_voices);  // so fill() never has to wait for more memory
    SDL_AudioSpec spec{SDL_AUDIO_F32, 1, rate};
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, fill, nullptr);
    return stream && SDL_ResumeAudioStreamDevice(stream);
}

void stop_sound() {
    if (stream) SDL_DestroyAudioStream(stream);
    stream = nullptr;
}

void sound_note(const Note& note) {
    if (!stream || !std::isfinite(note.pitch) || note.pitch < 0 || note.pitch > 127) return;
    double volume = std::clamp(note.volume, 0.0, 1.0);
    double length = std::clamp(note.seconds, 0.01, 10.0);
    if (volume < 0.001) return;

    Voice v;
    // Each octave (12 notes) doubles the frequency.
    v.step = 2 * M_PI * 440 * std::pow(2.0, (note.pitch - 69) / 12) / rate;
    v.level = volume;
    v.fade = std::pow(0.001, 1 / (length * rate));  // down to a thousandth after `length`

    // SDL holds this same lock while it runs fill(), so the two can't collide.
    SDL_LockAudioStream(stream);
    double due = seconds_now() - note.late + delay;
    v.start = clock_known ? (long long)(due * rate + clock_offset) : written;
    if (voices.size() < most_voices) voices.push_back(v);
    SDL_UnlockAudioStream(stream);
}
