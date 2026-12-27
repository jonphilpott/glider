// sound.cpp - connects the sound engine (audio.hpp) to the speakers.
#include "sound.hpp"

#include <SDL3/SDL.h>

#include <algorithm>

#include "audio.hpp"

static SDL_AudioStream* stream = nullptr;

// SDL calls this on the sound thread whenever the speakers want more.
static void SDLCALL fill(void*, SDL_AudioStream* out, int needed, int) {
    if (needed <= 0) return;
    audio().asked_for(needed / (int)(2 * sizeof(float)));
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
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");  // ask little and often: about 5 ms
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, sound_rate};
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, fill, nullptr);
    return stream && SDL_ResumeAudioStreamDevice(stream);
}

void stop_sound() {
    if (stream) SDL_DestroyAudioStream(stream);
    stream = nullptr;
}
