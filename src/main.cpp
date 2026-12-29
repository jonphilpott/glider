// main.cpp - open a window and run the frame loop.
//
//   ./glider [--dark] [--scale 1.5] [document.glider]
//   ./glider --screenshot picture.png [document.glider]   (draw the window, save, exit)
//   ./glider --picture picture.png document.glider        (the same, for the whole canvas)
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "app.hpp"
#include "audio.hpp"
#include "desktop.hpp"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "sound.hpp"
#include "theme.hpp"

// Save a picture of the whole canvas, which may be a lot bigger than the window. We draw it
// into a "texture" (an image in the graphics card's memory) instead of onto the screen, and
// tell ImGui that the window is that size. Returns what went wrong, or "".
static std::string take_picture(SDL_Renderer* renderer, App& app) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    SDL_Texture* canvas = nullptr;
    SDL_Surface* pixels = nullptr;
    std::string problem;

    // Things may settle into new sizes when they first come into view, so draw it a few times
    // and only bother the graphics card with the last. (Clocks stand still until we're done.)
    const int passes = 4;
    for (int i = 0; i < passes && problem.empty(); ++i) {
        // 1. Twice the usual sharpness, unless that's more than the graphics card can do.
        const ImVec2 size = app.picture_size();
        const float most = (float)std::max<Sint64>(2048, SDL_GetNumberProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 8192));
        const float sharp = std::min(2.0f, most / std::max(size.x, size.y));
        if (sharp < 0.1f) {
            problem = "the canvas is too big for a picture";
            break;
        }

        // 2. The usual start of a frame, but with a pretend window, and the mouse nowhere.
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        io.DisplaySize = size;
        io.DisplayFramebufferScale = ImVec2(sharp, sharp);
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        ImGui::NewFrame();
        app.draw_picture();
        ImGui::Render();
        if (i + 1 < passes) continue;

        // 3. Draw it.
        const int width = std::max(1, (int)(size.x * sharp)), height = std::max(1, (int)(size.y * sharp));
        canvas = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, height);
        if (!canvas || !SDL_SetRenderTarget(renderer, canvas)) {
            problem = SDL_GetError();
            break;
        }
        SDL_SetRenderScale(renderer, sharp, sharp);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
    }

    // 4. Copy it back from the graphics card, and save.
    if (problem.empty()) {
        std::error_code ec;
        const std::filesystem::path folder = std::filesystem::path(app.picture_file).parent_path();
        if (!folder.empty()) std::filesystem::create_directories(folder, ec);
        pixels = SDL_RenderReadPixels(renderer, nullptr);
        problem = pixels ? save_surface(pixels, app.picture_file) : SDL_GetError();
        if (!problem.empty()) problem = "picture: " + problem;
    }
    SDL_DestroySurface(pixels);
    SDL_SetRenderTarget(renderer, nullptr);  // back to the window
    SDL_DestroyTexture(canvas);
    io.AddMousePosEvent(mouse.x, mouse.y);
    return problem;
}

int main(int argc, char** argv) {
    std::string open, screenshot, picture;
    bool force_dark = false;
    float scale = 0;  // 0 means "whatever was used last time"
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
        else if (std::string(argv[i]) == "--picture" && i + 1 < argc) picture = argv[++i];
        else if (std::string(argv[i]) == "--dark") force_dark = true;
        else if (std::string(argv[i]) == "--scale" && i + 1 < argc) scale = (float)std::atof(argv[++i]);
        else open = argv[i];
    }

    // 1. Start SDL and make a window.
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("Glider", 1280, 800, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                     &window, &renderer)) {
        std::fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    // Don't wait for the screen's refresh ("vsync") before showing a frame. It's the usual way
    // to set the pace of a program like this, but it hands our timing over to the desktop, and
    // the clocks in a document run in the same loop as the drawing. Put the window on another
    // desktop, or minimise it, and the desktop stops asking for frames: each wait then takes
    // 50 ms or more, and every note is late. (Audio::delay allows for about 20.) So we wait
    // by ourselves instead, at the end of the loop. The desktop puts whole frames together
    // before showing them, so this doesn't tear.
    SDL_SetRenderVSync(renderer, 0);

    // No speakers is no reason not to start; it will just be quiet.
    if (start_sound()) play_note = [](const Note& note) { audio().beep(note); };
    else std::fprintf(stderr, "no sound: %s\n", SDL_GetError());

    connect_desktop();  // for pasting images, and following links

    // 2. Start Dear ImGui and connect it to SDL.
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;  // don't scatter imgui.ini files about
    load_fonts();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    {
        // The library folder lives next to the program.
        const char* base = SDL_GetBasePath();
        std::string home = base ? base : "./";
        App app(home + "library");

        // Dark mode is remembered by the presence of an (empty) file.
        std::string marker = home + ".glider-dark";
        bool saved_dark = std::filesystem::exists(marker);
        set_dark(saved_dark || force_dark);
        bool was_dark = is_dark();

        // The interface size is remembered as a number in a file. The first time, go
        // by the desktop's own setting. (Pixel density is the part of it that SDL
        // has already allowed for.)
        std::string size_file = home + ".glider-scale";
        if (scale <= 0) std::ifstream(size_file) >> scale;
        if (scale <= 0) scale = SDL_GetWindowDisplayScale(window) / std::max(1.0f, SDL_GetWindowPixelDensity(window));
        set_ui_scale(scale > 0 ? scale : 1);
        float was_scale = ui_scale();
        if (!open.empty()) app.doc.open(open);
        // Not if we're only here to take a picture, with nobody to answer questions.
        if (screenshot.empty() && picture.empty()) app.use_recovery(home + ".glider-recovery");

        // 3. The frame loop: gather events, build the interface, draw it.
        int frames = 0;
        Uint64 next = SDL_GetTicksNS();  // when the next frame should begin
        while (!app.quit) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                ImGui_ImplSDL3_ProcessEvent(&event);
                if (event.type == SDL_EVENT_QUIT) app.request_quit();
            }

            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            app.frame(SDL_GetTicksNS() / 1e9);
            ImGui::Render();
            if (is_dark() != was_dark) {  // the user just toggled it
                was_dark = is_dark();
                if (was_dark) std::ofstream{marker};
                else std::filesystem::remove(marker);
            }

            if (ui_scale() != was_scale) {
                was_scale = ui_scale();
                std::ofstream(size_file) << was_scale << "\n";
            }

            ImGuiIO& io = ImGui::GetIO();
            SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
            SDL_RenderClear(renderer);
            ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);

            ++frames;
            if (!picture.empty() && frames == 30) {
                app.picture_file = picture;
                app.quit = true;
            }
            if (!app.picture_file.empty()) {
                const std::string problem = take_picture(renderer, app);
                if (!problem.empty() && !picture.empty()) std::fprintf(stderr, "%s\n", problem.c_str());
                app.picture_taken(problem);
                continue;  // that used up ImGui's frame, so begin another
            }

            if (!screenshot.empty() && frames == 30) {
                SDL_Surface* picture = SDL_RenderReadPixels(renderer, nullptr);
                const std::string problem = picture ? save_surface(picture, screenshot) : SDL_GetError();
                if (!problem.empty()) std::fprintf(stderr, "screenshot: %s\n", problem.c_str());
                SDL_DestroySurface(picture);
                app.quit = true;
            }
            SDL_RenderPresent(renderer);

            // 4. Sleep until the next frame, as often as this screen shows them. Counting from
            //    when this one SHOULD have begun, and not from now, stops small delays from
            //    adding up. But after a long one, start afresh and don't rush to catch up.
            const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
            const double rate = mode && mode->refresh_rate > 0 ? std::clamp((double)mode->refresh_rate, 30.0, 240.0) : 60;
            next += (Uint64)(1e9 / rate);
            const Uint64 now = SDL_GetTicksNS();
            if (next > now) SDL_DelayNS(next - now);
            else next = now;
        }
    }

    // 5. Tidy up, in reverse order.
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    play_note = nullptr;
    stop_sound();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
