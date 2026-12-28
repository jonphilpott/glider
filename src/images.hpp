// images.hpp - pictures on the page, and what we ask of the desktop to get them.
//
// This is deliberately not a browser. Images are PNG files on this computer: nothing is ever
// fetched from the web, so opening a document can't tell anyone that you did. Links are
// handed over to your real browser.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "imgui.h"

// An image as numbers: four bytes for each dot (red, green, blue, and how solid it is).
struct Pixels {
    int width = 0, height = 0;
    std::vector<unsigned char> bytes;
};

// Things only the desktop can do. desktop.cpp fills these in using SDL. The tests have no
// desktop, and put in their own.
struct Desktop {
    std::function<bool(const std::string& png, Pixels& out)> read_png;
    std::function<std::string()> copied_png;  // the image on the clipboard, or ""
    std::function<void(const std::string& address)> browse;
};
extern Desktop desktop;

// Things only the document can do, as it knows which folder it's in. app.cpp fills these in.
struct Files {
    std::function<std::string(const std::string& name)> find;  // where it really is, or ""
    std::function<std::string(const std::string& png)> keep;   // save it. Returns its name, or ""
};
extern Files files;

struct Image {
    // Copies in the graphics card's memory: the whole thing, then half the size, a quarter and
    // so on. Empty while it's still being unpacked.
    std::vector<ImTextureData*> textures;
    float width = 0, height = 0;       // the size it asks to be, which may be more than the textures'
    std::string problem;               // why there isn't one
};
// Load a file, or remember it from last time. Notices if the file changes.
const Image& image(const std::string& file);
// The best of its copies for showing it this wide, in dots on the screen, or nullptr.
ImTextureData* copy_for(const Image& picture, float width);
// Wait for images to load, for as long as this is true. For taking a picture of the canvas.
extern bool wait_for_images;
void begin_images();   // at the start of each frame
void forget_images();  // free their memory, when another document is opened

// The size of a PNG, from its first few bytes. False if it isn't one, or it's absurdly big.
bool png_size(const std::string& png, int& width, int& height);
// If you've just pressed Ctrl+V with an image on the clipboard, save it and return the line of
// Markdown that shows it. Otherwise "".
std::string pasted_image();
