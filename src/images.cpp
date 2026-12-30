// images.cpp - see images.hpp.
#include "images.hpp"
#include "emacs.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <sstream>

#include "imgui_internal.h"  // for RegisterUserTexture

namespace fs = std::filesystem;

Desktop desktop;
Files files;
bool wait_for_images = false;

namespace {

struct Loaded {
    Image image;
    fs::file_time_type changed;
    double looked = 0;
    std::future<std::vector<Pixels>> unpacking;  // what another thread is working on
};
std::map<std::string, Loaded> loaded;  // by file name
// Textures we've finished with. The graphics card may still be drawing the last frame with
// one, so it's asked to let go, and we wait until it has.
std::vector<ImTextureData*> leaving;

void let_go(Image& image) {
    for (ImTextureData* texture : image.textures) {
        texture->WantDestroyNextFrame = true;  // or ImGui would think it was lost, and make it again
        if (texture->TexID != ImTextureID_Invalid) texture->SetStatus(ImTextureStatus_WantDestroy);
        else texture->SetStatus(ImTextureStatus_Destroyed);
        leaving.push_back(texture);
    }
    image = Image{};
}

// Half the size: each dot is the average of four. (The last row or column of an odd number is
// left out.)
Pixels halve(const Pixels& from) {
    Pixels to;
    to.width = from.width / 2;
    to.height = from.height / 2;
    to.bytes.resize((size_t)to.width * to.height * 4);
    const size_t row = (size_t)from.width * 4;
    for (int y = 0; y < to.height; ++y)
        for (int x = 0; x < to.width; ++x) {
            const unsigned char* p = &from.bytes[2 * y * row + 8 * (size_t)x];
            unsigned char* out = &to.bytes[((size_t)y * to.width + x) * 4];
            // See-through dots have a colour too, usually black, which mustn't leak into the
            // edges of what's solid. So the more solid a dot is, the more its colour counts.
            const int solid[4] = {p[3], p[7], p[row + 3], p[row + 7]};
            const int all = solid[0] + solid[1] + solid[2] + solid[3];
            for (int c = 0; c < 3; ++c)
                out[c] = all ? (p[c] * solid[0] + p[4 + c] * solid[1] + p[row + c] * solid[2] + p[row + 4 + c] * solid[3]) / all : 0;
            out[3] = all / 4;
        }
    return to;
}

// Unpacking a big screenshot can take a tenth of a second. The clocks that play notes are in
// the same loop as the drawing, so they'd be late. std::async does it in another thread, and
// gives us a "future": something that will have the answer in it later.
//
// THREADS are easy to get wrong. This is safe because the other one has its own copy of
// everything it needs, and touches nothing of ours until it has finished.
void load(Loaded& it, const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    std::string png = all.str();
    int width, height;
    if (!in || !png_size(png, width, height) || !desktop.read_png) {
        it.image.problem = "not a PNG image";
        return;
    }
    // The size is known straight away, so the page can leave the right amount of room.
    it.image.width = (float)width;
    it.image.height = (float)height;
    it.unpacking = std::async(std::launch::async, [png = std::move(png), read = desktop.read_png] {
        std::vector<Pixels> copies(1);
        if (!read(png, copies[0])) return std::vector<Pixels>{};
        // A graphics card shrinking an image only looks at a few dots for each one that it
        // draws, and skips the rest, which ruins small writing. So give it smaller copies.
        while (copies.back().width >= 64 && copies.back().height >= 64) copies.push_back(halve(copies.back()));
        return copies;
    });
}

// Has the other thread finished? Then ImGui can hand it over to the graphics card, which it
// does by itself at the end of the frame.
void collect(Loaded& it) {
    if (!it.unpacking.valid()) return;
    if (!wait_for_images && it.unpacking.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const std::vector<Pixels> copies = it.unpacking.get();
    if (copies.empty()) it.image.problem = "a damaged PNG image";
    for (const Pixels& pixels : copies) {
        ImTextureData* texture = IM_NEW(ImTextureData)();
        texture->Create(ImTextureFormat_RGBA32, pixels.width, pixels.height);
        std::memcpy(texture->GetPixels(), pixels.bytes.data(), pixels.bytes.size());
        texture->UseColors = true;
        texture->SetStatus(ImTextureStatus_WantCreate);
        ImGui::RegisterUserTexture(texture);
        it.image.textures.push_back(texture);
    }
}

}  // namespace

const Image& image(const std::string& file) {
    Loaded& it = loaded[file];
    collect(it);
    // Has it been changed since? Asking the disk once a second is plenty.
    const double now = ImGui::GetTime();
    const bool first = it.looked == 0;
    if (!first && (now - it.looked < 1 || it.unpacking.valid())) return it.image;
    it.looked = now;
    std::error_code ec;
    const auto changed = fs::last_write_time(file, ec);
    if (!first && changed == it.changed) return it.image;
    it.changed = changed;
    let_go(it.image);
    load(it, file);
    collect(it);
    return it.image;
}

ImTextureData* copy_for(const Image& picture, float width) {
    // The smallest that has enough dots.
    ImTextureData* best = nullptr;
    for (ImTextureData* t : picture.textures)
        if (!best || t->Width >= width) best = t;
    return best;
}

void begin_images() {
    for (size_t i = leaving.size(); i-- > 0;) {
        if (leaving[i]->Status != ImTextureStatus_Destroyed) continue;
        ImGui::UnregisterUserTexture(leaving[i]);
        IM_DELETE(leaving[i]);
        leaving.erase(leaving.begin() + i);
    }
}

void forget_images() {
    for (auto& entry : loaded) let_go(entry.second.image);
    loaded.clear();
}

bool png_size(const std::string& png, int& width, int& height) {
    // Every PNG begins with the same 16 bytes, and then its width and height, four bytes each
    // with the biggest part first.
    static const char start[] = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR";
    if (png.size() < 24 || std::memcmp(png.data(), start, 16) != 0) return false;
    auto number = [&](int at) {
        unsigned long n = 0;
        for (int i = 0; i < 4; ++i) n = n * 256 + (unsigned char)png[at + i];
        return n;
    };
    // A tiny file can claim to be a vast picture, and unpacking it would use up all the memory.
    const unsigned long w = number(16), h = number(20);
    if (w < 1 || h < 1 || w > 30000 || h > 30000 || w * h > 100000000ul) return false;
    width = (int)w;
    height = (int)h;
    return true;
}

std::string pasted_image() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyShift || io.KeyAlt) return "";
    // Ctrl+V (Cmd+V on a Mac), or Ctrl+Y as in Emacs.
    if (!(io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) &&
        !((io.KeyMods & emacs_ctrl()) && ImGui::IsKeyPressed(ImGuiKey_Y, false))) return "";
    // Some programs copy words and a picture of them. The words are what you'd want.
    const char* words = ImGui::GetClipboardText();
    if ((words && *words) || !desktop.copied_png || !files.keep) return "";
    const std::string png = desktop.copied_png();
    if (png.empty()) return "";
    const std::string name = files.keep(png);
    return name.empty() ? "" : "![](" + name + ")";
}
