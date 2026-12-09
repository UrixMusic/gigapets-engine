// app_context.hpp - what the front end and the gameplay share: one ROM, one window, one renderer.
#pragma once
#include "../engine/app_title.hpp" // kGameTitle
#include <SDL2/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

#include "rom.hpp"

namespace gp
{
    // runWalk() results
    constexpr int kRunQuit = 0;   // window closed: leave the program
    constexpr int kRunToMenu = 1; // F10: back to the front-end menu
    constexpr int kRunError = 2;
    constexpr int kRunReload = 3; // F6 (debug) or a changed mod file with --watch: run again with the mods read afresh, same save slot
    // `--area-id <id>`: start in this area (a mod's too) instead of the usual place; `--watch`: reload when a file under mods/ changes (GigaEditr+ "Run in game")
    inline std::string &startAreaId() { static std::string s; return s; }
    inline std::pair<int, int> &startPos() { static std::pair<int, int> p{-1, -1}; return p; } // --start-x/--start-y: where to put the pet (editor's "play here")
    inline bool &watchMods() { static bool b = false; return b; }

    struct AppContext
    {
        SDL_Window *win = nullptr;
        SDL_Renderer *ren = nullptr;
        Rom *rom = nullptr;
    };

    // Is there a mod with shaders (mods/<id>/shaders/*.frag)? Then the renderer should be the OpenGL one.
    inline bool modsHaveShaders(const std::string &modsDir)
    {
        std::error_code ec;
        for (const auto &m : std::filesystem::directory_iterator(modsDir, ec))
        {
            const auto sd = m.path() / "shaders";
            if (m.is_directory(ec) && std::filesystem::is_directory(sd, ec))
                for (const auto &f : std::filesystem::directory_iterator(sd, ec))
                    if (f.path().extension() == ".frag")
                        return true;
        }
        return false;
    }

    // Owns the ROM, the SDL window and the renderer. Create one in main(); throws on failure.
    class AppHost
    {
    public:
        AppContext ctx;

        AppHost(const char *romPath, const char *title)
        {
            rom_ = std::make_unique<Rom>(romPath);
            if (SDL_Init(SDL_INIT_VIDEO) != 0)
                throw std::runtime_error(std::string("SDL_Init: ") + SDL_GetError());
            SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER); // optional: without it there is just no controller
            ctx.win = SDL_CreateWindow(title && *title ? title : kGameTitle, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 480, SDL_WINDOW_RESIZABLE);
            if (ctx.win)
            {
                // Shaders from mods need the "opengl" driver of SDL's renderer. It is chosen when a mod has a shaders folder with a .frag in it (or GP_RENDERER=opengl); GP_RENDERER=default
                // keeps SDL's own choice whatever the mods have. If opengl cannot be had the game carries on with the default (and shaders are skipped).
                const char *want = std::getenv("GP_RENDERER");
                const bool wantGl = want ? std::string(want) == "opengl" : modsHaveShaders("mods");
                if (wantGl)
                {
                    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
                    ctx.ren = SDL_CreateRenderer(ctx.win, -1, SDL_RENDERER_PRESENTVSYNC);
                    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "");
                    if (!ctx.ren)
                        std::fprintf(stderr, "renderer: opengl could not be started (%s): using the default; mod shaders are skipped\n", SDL_GetError());
                }
                if (!ctx.ren)
                    ctx.ren = SDL_CreateRenderer(ctx.win, -1, SDL_RENDERER_PRESENTVSYNC);
            }
            if (!ctx.win || !ctx.ren)
            {
                const std::string err = SDL_GetError();
                cleanup();
                throw std::runtime_error("SDL window/renderer: " + err);
            }
            SDL_RenderSetLogicalSize(ctx.ren, 320, 240);
            ctx.rom = rom_.get();
        }
        ~AppHost() { cleanup(); }
        AppHost(const AppHost &) = delete;
        AppHost &operator=(const AppHost &) = delete;

    private:
        void cleanup()
        {
            if (ctx.ren)
                SDL_DestroyRenderer(ctx.ren);
            if (ctx.win)
                SDL_DestroyWindow(ctx.win);
            ctx.ren = nullptr;
            ctx.win = nullptr;
            SDL_Quit();
        }
        std::unique_ptr<Rom> rom_;
    };
} // namespace gp

// defined in tools/walk.cpp and tools/frontend_demo.cpp
constexpr int kFrontReload = -2; // what runFrontEnd returns when the player changed the mods: start the front end again with them
int runWalk(gp::AppContext &ctx, int slot, int startArea, bool showCollision);
int runFrontEnd(gp::AppContext &ctx, bool launchGame, bool skipBoot, int maxFrames);