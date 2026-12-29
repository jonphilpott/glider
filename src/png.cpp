// png.cpp - the only file that includes stb_image.
#include "png.hpp"

#include <fstream>

#include "images.hpp"

// These two are "header-only libraries": the declarations and all the code are in one file.
// Normally including it gives you just the declarations. The word IMPLEMENTATION asks for the
// code as well, which exactly one .cpp file must do, or there'd be two copies and the linker
// would complain. ONLY_PNG leaves out the other formats: code that isn't there can't go wrong
// when somebody hands it a strange file.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

bool unpack_png(const std::string& png, Pixels& out) {
    // PNGs store colours in several ways: grey, a numbered palette, with or without
    // transparency. The 4 asks for all of them as red, green, blue and solidity. (`kinds` says
    // how many the file really had, which doesn't matter to us.)
    int width = 0, height = 0, kinds = 0;
    unsigned char* bytes = stbi_load_from_memory((const unsigned char*)png.data(), (int)png.size(), &width, &height, &kinds, 4);
    if (!bytes) return false;
    out.width = width;
    out.height = height;
    out.bytes.assign(bytes, bytes + (size_t)width * height * 4);
    stbi_image_free(bytes);  // it came from C, so nothing will free it for us
    return true;
}

bool save_png(const std::string& file, const Pixels& picture) {
    // stb can write the file itself, but wouldn't notice if the disk was full. So have it hand
    // the bytes to us instead. It's a C library, which can't take a C++ lambda that captures
    // anything. The usual way round is a void*: we pass in the address of our string, and get
    // it back in each call.
    std::string packed;
    auto collect = [](void* to, void* data, int size) { static_cast<std::string*>(to)->append((const char*)data, size); };
    const int row = picture.width * 4;  // the distance in bytes from one row to the next
    if (!stbi_write_png_to_func(collect, &packed, picture.width, picture.height, 4, picture.bytes.data(), row)) return false;
    std::ofstream out(file, std::ios::binary);
    out.write(packed.data(), (std::streamsize)packed.size());
    out.close();  // the last of it is only written now, so look for trouble afterwards
    return !out.fail();
}
