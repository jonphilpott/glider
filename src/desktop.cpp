// desktop.cpp - the clipboard, images and your browser, by way of SDL.
// Like sound.cpp, it's kept apart so that the tests can do without SDL.
#include "desktop.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>

#include "images.hpp"
#include "png.hpp"

// SDL calls an image a "surface". It may keep its colours in several ways, so turn it into ours.
static bool to_pixels(SDL_Surface* picture, Pixels& out) {
    SDL_Surface* plain = picture ? SDL_ConvertSurface(picture, SDL_PIXELFORMAT_RGBA32) : nullptr;
    if (!plain) return false;
    out.width = plain->w;
    out.height = plain->h;
    // Copy it a row at a time, as SDL may leave a gap at the end of each ("pitch" is the
    // distance from one row to the next).
    const size_t row = (size_t)plain->w * 4;
    out.bytes.resize(row * plain->h);
    for (int y = 0; y < plain->h; ++y)
        std::memcpy(&out.bytes[row * y], (const char*)plain->pixels + (size_t)plain->pitch * y, row);
    SDL_DestroySurface(plain);
    return true;
}

static bool read_png(const std::string& png, Pixels& out) {
    if (!unpack_png(png, out)) return false;
    // No page is wider than this, and graphics cards have a limit, so shrink a huge one.
    const int most = 2048, longest = std::max(out.width, out.height);
    if (longest <= most) return true;
    const float s = (float)most / longest;
    // This surface borrows our bytes instead of copying them, so `out` has to stay as it is
    // until SDL has finished with it.
    SDL_Surface* large = SDL_CreateSurfaceFrom(out.width, out.height, SDL_PIXELFORMAT_RGBA32, out.bytes.data(), out.width * 4);
    SDL_Surface* small = !large ? nullptr : SDL_ScaleSurface(large, std::max(1, (int)(out.width * s)), std::max(1, (int)(out.height * s)), SDL_SCALEMODE_LINEAR);
    SDL_DestroySurface(large);
    const bool ok = to_pixels(small, out);
    SDL_DestroySurface(small);
    return ok;
}

std::string save_surface(SDL_Surface* picture, const std::string& file) {
    Pixels pixels;
    if (!to_pixels(picture, pixels)) return SDL_GetError();
    return save_png(file, pixels) ? "" : "couldn't write " + file;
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
