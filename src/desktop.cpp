// desktop.cpp - the clipboard, PNG files and your browser, by way of SDL.
// Like sound.cpp, it's kept apart so that the tests can do without SDL.
#include "desktop.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>

#include "images.hpp"

static bool read_png(const std::string& png, Pixels& out) {
    SDL_Surface* picture = SDL_LoadPNG_IO(SDL_IOFromConstMem(png.data(), png.size()), true);
    if (!picture) return false;
    // 1. No page is wider than this, and graphics cards have a limit, so shrink a huge one.
    const int most = 2048, longest = std::max(picture->w, picture->h);
    if (longest > most) {
        const float s = (float)most / longest;
        SDL_Surface* small = SDL_ScaleSurface(picture, std::max(1, (int)(picture->w * s)), std::max(1, (int)(picture->h * s)), SDL_SCALEMODE_LINEAR);
        SDL_DestroySurface(picture);
        picture = small;
    }
    // 2. PNGs store colours in several ways. Turn them all into the same one.
    SDL_Surface* plain = picture ? SDL_ConvertSurface(picture, SDL_PIXELFORMAT_RGBA32) : nullptr;
    SDL_DestroySurface(picture);
    if (!plain) return false;
    // 3. Copy it a row at a time, as SDL may leave a gap at the end of each ("pitch" is the
    //    distance from one row to the next).
    out.width = plain->w;
    out.height = plain->h;
    const size_t row = (size_t)plain->w * 4;
    out.bytes.resize(row * plain->h);
    for (int y = 0; y < plain->h; ++y)
        std::memcpy(&out.bytes[row * y], (const char*)plain->pixels + (size_t)plain->pitch * y, row);
    SDL_DestroySurface(plain);
    return true;
}

static std::string copied_png() {
    size_t size = 0;
    void* data = SDL_GetClipboardData("image/png", &size);
    std::string png(data ? (const char*)data : "", data ? size : 0);
    SDL_free(data);
    return png;
}

void connect_desktop() {
    desktop.read_png = read_png;
    desktop.copied_png = copied_png;
    desktop.browse = [](const std::string& address) { SDL_OpenURL(address.c_str()); };
}
