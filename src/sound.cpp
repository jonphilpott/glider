// sound.cpp - connects the sound engine (audio.hpp) to the speakers.
//
// TIMING. Boxes run once per screen refresh, about every 16 ms. If each note began as soon
// as we heard about it, rhythms would wobble by that much, and ears are very good at
// noticing. Instead everything plays a fixed 60 ms after it was DUE (Audio::delay). The
// delay is constant, so the rhythm is exact.
#include "sound.hpp"

#include <SDL3/SDL.h>

#include <algorithm>

#include "audio.hpp"

static SDL_AudioStream* stream = nullptr;

// SDL calls this on the sound thread whenever the speakers want more.
static void SDLCALL fill(void*, SDL_AudioStream* out, int needed, int) {
    float block[512];  // 256 frames, each with a left and a right
    for (int left = needed / (int)(2 * sizeof(float)); left > 0;) {
        const int frames = std::min(left, 256);
        audio().render(block, frames);
        SDL_PutAudioStreamData(out, block, frames * 2 * (int)sizeof(float));
        left -= frames;
    }
}

bool start_sound() {
    audio();  // make sure it exists before the sound thread does
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");  // ask little and often: about 10 ms
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, sound_rate};
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, fill, nullptr);
    return stream && SDL_ResumeAudioStreamDevice(stream);
}

void stop_sound() {
    if (stream) SDL_DestroyAudioStream(stream);
    stream = nullptr;
}
