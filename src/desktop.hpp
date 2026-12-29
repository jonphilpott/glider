// desktop.hpp - connects images.hpp to the real clipboard and browser.
#pragma once

#include <string>

struct SDL_Surface;

void connect_desktop();  // call after SDL_Init
// Save an image of SDL's as a PNG. Returns what went wrong, or "".
std::string save_surface(SDL_Surface* picture, const std::string& file);
