// main.cpp - open a window and run the frame loop.
//
//   ./glider [--dark] [--scale 1.5] [patch.glider]
//   ./glider --screenshot picture.png [patch.glider]   (draw, save, exit)
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "app.hpp"
#include "audio.hpp"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "sound.hpp"
#include "theme.hpp"

int main(int argc, char** argv) {
    std::string open, screenshot;
    bool force_dark = false;
    float scale = 0;  // 0 means "whatever was used last time"
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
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
    // Wait for the screen's refresh before showing a frame ("vsync"), so we
    // don't spin the CPU drawing frames nobody can see.
    SDL_SetRenderVSync(renderer, 1);

    // No speakers is no reason not to start; it will just be quiet.
    if (start_sound()) play_note = [](const Note& note) { audio().beep(note); };
    else std::fprintf(stderr, "no sound: %s\n", SDL_GetError());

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

        // 3. The frame loop: gather events, build the interface, draw it.
        int frames = 0;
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

            if (!screenshot.empty() && ++frames == 30) {
                SDL_Surface* picture = SDL_RenderReadPixels(renderer, nullptr);
                if (!picture || !SDL_SavePNG(picture, screenshot.c_str()))
                    std::fprintf(stderr, "screenshot: %s\n", SDL_GetError());
                SDL_DestroySurface(picture);
                app.quit = true;
            }
            SDL_RenderPresent(renderer);
        }
    }

    // 4. Tidy up, in reverse order.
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
