// png.hpp - reading and writing PNG files.
//
// SDL can do this too, but only from version 3.4, and Debian 13 has 3.2. So we use two files
// by Sean Barrett instead, which are copied into third_party/stb. There's nothing to install,
// and since this part doesn't need SDL, the tests can check it.
#pragma once

#include <string>

struct Pixels;  // images.hpp

// Unpack a whole PNG file that's already in memory. False if it's damaged.
bool unpack_png(const std::string& png, Pixels& out);
// Pack an image up, and save it. False if it couldn't be written.
bool save_png(const std::string& file, const Pixels& picture);
