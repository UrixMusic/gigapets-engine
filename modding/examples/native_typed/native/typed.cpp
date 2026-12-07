// A native mod in the typed style: replace an engine function by its address, with the compiler checking the signature.
//   build:  build.bat   (links against the import library the NATIVE=1 build of the game writes: build/libgigapets-release-native.a)
//
// Compare with ../../native_demo/native/demo.cpp, which names the function as a mangled string ("_ZN2gp10clearFrameEP12SDL_Renderer").
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <cmath>
#include "mods/native_hooks.hpp" // GP_HOOK, GP_ORIGINAL, GP_NATIVE_MOD

// DECLARE the function; do not #include its header. The engine defines clearFrame inline in engine/render/display.hpp, and a mod that includes that
// would get its own copy of it (GP_HOOK notices this and refuses, with a message). A declaration without a body makes `&gp::clearFrame` the game's.
namespace gp
{
    void clearFrame(SDL_Renderer *ren);
}

// the replacement: same signature as the original. The border (the bars either side of the picture on a wide window) slowly changes colour.
static void myClear(SDL_Renderer *ren)
{
    const double t = SDL_GetTicks() / 1000.0;
    SDL_SetRenderDrawColor(ren, Uint8(128 + 127 * std::sin(t)), Uint8(128 + 127 * std::sin(t + 2.1)), Uint8(128 + 127 * std::sin(t + 4.2)), 255);
    SDL_RenderClear(ren);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderFillRect(ren, nullptr);
    // GP_ORIGINAL(&gp::clearFrame)(ren);   // the way to the game's own version, with the same type, if you want to add to it rather than replace it
}

GP_NATIVE_MOD(api) // says which version of the game this was built against, then runs this body
{
    api->log(GP_HOOK(&gp::clearFrame, myClear) ? "loaded: border colour replaced (typed hook)" : "could not hook gp::clearFrame");
}
