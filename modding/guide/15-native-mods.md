# Native mods (C++)

A native mod is a `.dll` that the game loads into itself. It can replace **any function of the game**, read and write the game's own data, and do whatever a program can. It is the way to change something no record, hook or system reaches.

It is also not sandboxed at all. That is why it never loads without the player saying yes (see "What the player sees").

**Reach for it last.** Records say what exists, Lua says what happens, and both are checked and sandboxed. Use a native mod only for what neither can reach, and look at the Lua API first: a spawn-point flower, a thing's draw order or what counts as visible may already have a way in.

There are two ways to name the function to replace:

- **Typed (`GP_HOOK`, recommended).** You write `&gp::clearFrame` and the compiler checks your replacement's signature against it. No mangled names. See "A typed mod".
- **By mangled name (`api->detour`).** A string such as `"_ZN2gp10clearFrameEP12SDL_Renderer"`. It needs no import library and no declarations, and it never checks the signature. It is what the first example below uses.

## A first native mod

`modding/examples/native_demo/` replaces two functions: the window border colour, and how often the sick thought bubble comes. Its manifest names the dll:

```json
{ "id": "native_demo", "name": "Native Demo", "version": "1.0", "game_api": "1", "native": "native/demo.dll" }
```

and `native/demo.cpp` is the whole mod:

```cpp
#include "mods/native_mod.hpp"      // GpNativeApi, GP_NATIVE_MOD_ABI
#include "game/pet/thought_bubble.hpp"  // gp::ThoughtTimer

static bool (*origSick)(gp::ThoughtTimer &, bool, bool, bool);
static bool mySick(gp::ThoughtTimer &t, bool sick, bool walking, bool bubbleUp)
{
    t.accum += 29;                                   // 30 steps for each one
    return origSick(t, sick, walking, bubbleUp);     // then the game's own rule
}

GP_NATIVE_MOD_ABI                                    // which version of the game this was built for
extern "C" __declspec(dllexport) void gp_mod_init(const GpNativeApi *api)
{
    api->detour("_ZN2gp14sickBubbleStepERNS_12ThoughtTimerEbbb", (void *)mySick, (void **)&origSick);
}
```

`native/build.bat` builds it with g++ against the game's `src` folder.

## A typed mod

`modding/examples/native_typed/` does the border colour again, with `GP_HOOK`:

```cpp
#include <SDL.h>
#include "mods/native_hooks.hpp"                // GP_HOOK, GP_ORIGINAL, GP_NATIVE_MOD

namespace gp { void clearFrame(SDL_Renderer *ren); }    // declared here, NOT #included (see below)

static void myClear(SDL_Renderer *ren)
{
    // ... draw the border your way, or call the game's:  GP_ORIGINAL(&gp::clearFrame)(ren);
}

GP_NATIVE_MOD(api)                              // = the version marker and gp_mod_init, with the api in hand
{
    api->log(GP_HOOK(&gp::clearFrame, myClear) ? "hooked" : "could not hook");
}
```

- `GP_HOOK(&target, replacement)` replaces the function. The replacement must have the **same signature**; a mismatch is a compile error, not a crash.
- `GP_ORIGINAL(&target)` is the game's own version, with the right type. Two mods that replace the same function chain, as with `detour`.
- A **member function** is replaced by a free function that takes the object first: `static void myDrawEvent(WorldDraw *self, const gp::WorldItem &e, float x, float y)` replaces `WorldDraw::drawEvent(const gp::WorldItem &, float, float)`. A `const` member takes `const WorldDraw *`.
- An **overloaded** function needs a cast to say which one: `static_cast<void (WorldDraw::*)(int, float)>(&WorldDraw::drawShadow)`.
- Build it against the import library (see "Building against the game"), so that `&gp::clearFrame` is the game's function.

### Declare what you hook; do not include its header

Much of the game is written inline in headers (a member function defined inside its class is one). A mod that includes such a header gets **its own copy** of the function, and `&gp::clearFrame` would be that copy: hooking it would change nothing the game runs. `GP_HOOK` notices (the address is inside your dll, not the game's), refuses, and says so in the log. So write the function's declaration yourself, without a body, with the same signature, as above. Types (structs, enums) can still come from the engine's headers: only functions are the problem.

### What a typed hook cannot do

- Replace a function the compiler inlined everywhere; it has no address. The release build is made with `-fno-inline` for this, with the exceptions listed under "Building against the game".
- Reach a lambda or a local function (such as the one that draws a thing through its shader in `drawFrame`). Replace a function that calls it, or one it calls.
- Tell you a struct's layout changed. Types come from the headers you build against, so rebuild after the engine changes (the version number below refuses a dll built for another version).

## A second example: the mouse

`modding/examples/native_mouse/` adds mouse control with one replaced function. (The game now has mouse and controller support of its own, see Controllers, the mouse and input; this example is how it could be done from a mod, and how to add a device the game does not handle.) It was written when the game only read the keyboard. The game reads held keys through `gp::KeyBinds::held(state, action)`; the mod answers "yes" when the keyboard says so **or** the mouse asks for that action: left button = Z, middle button = X, and holding the right button walks toward the cursor.

```cpp
static bool (*origHeld)(const gp::KeyBinds *, const Uint8 *, gp::Action);
static bool myHeld(const gp::KeyBinds *self, const Uint8 *state, gp::Action a)
{ return origHeld(self, state, a) || mouseWants(a); }      // a member function takes the object as its first argument
...
api->detour("_ZNK2gp8KeyBinds4heldEPKhNS_6ActionE", (void *)myHeld, (void **)&origHeld);
```

Tested by holding the right button toward a door: the pet walked out of its home. A controller works the same way (`SDL_GameController` in place of `SDL_GetMouseState`), and the built-in one is the better place to start.

## The API (`GpNativeApi`)

| Call | What it does |
|---|---|
| `detour(symbol, replacement, &original)` | Replace the function with this **mangled name**. `original` becomes a pointer to the game's own version, so your function can call it, change its arguments, or ignore it. Returns false (and logs) if there is no such function. |
| `detour_at(entry, replacement, &original)` | The same, for a function whose address you have. `GP_HOOK` calls this; you rarely do. (Added after `log`: a dll built before it still loads.) |
| `symbol(name)` | The address of any function or variable the game exports, or null. |
| `log(text)` | Writes to the game's log, tagged with the mod. |

Find a function's mangled name with `nm build/gigapets-native.exe | grep sickBubbleStep` (or `nm -C` to read them back). Two mods that replace the same function chain: the second one's `original` leads to the first one's replacement.

## Building against the game

- Use **the same g++** as the game was built with, and the game's `src` folder as the include path. A dll built with another compiler version can disagree about the layout of standard types.
- For `GP_HOOK`, link the dll against the **import library** the `NATIVE=1` build writes next to the exe (`build/libgigapets-release-native.a` for the release; `build/libgigapets-native.a` for the development build): `g++ -shared mod.cpp build/libgigapets-release-native.a -o mod.dll`. It names the exe (`GigaPets.exe`), so a dll linked against one build's library belongs to that build's exe name. `native_typed/native/build.bat` does this.
- The game has to be built with `make NATIVE=1` (padding at the start of every function, and its symbols exported). The released game is built this way, and without inlining (`-fno-inline`), so nearly every function has an address of its own to replace.
- The exceptions are the audio and MIDI synthesis headers, which are always optimised and may fold small helpers into their callers. A function that was inlined cannot be replaced by name; replace its caller instead.
- Constants (`constexpr`) are baked into the code that uses them. To change one, replace the function that uses it.

## Versions

`GP_NATIVE_MOD_ABI` puts the game's native interface version (`GP_NATIVE_ABI`) in your dll. It goes up whenever a structure a mod can see changes. The game refuses a dll with another number and says so, instead of crashing. Rebuild the mod against the new source.

## What the player sees

- On the **Mods screen** a native mod is marked `*`, and its info box says whether its code is allowed.
- The first time the player switches it on, the game shows a red full-screen warning (it runs code nothing checks, it can do anything they can) with **No** selected. Only **Allow it** lets it load.
- The game remembers *which dll* was allowed (a hash of its bytes). A new version of the dll has to be allowed again.
- If a game ends any way but normally (a crash), the native mods stay off for the next start, and the Mods screen says so. `GP_SAFE=1` does the same by hand.
- Native mods apply to the game itself. The title screen and the Mods screen run without them.

## Limits

- Windows 64-bit only.
- A bug in a native mod can crash the game, damage a save, or worse. Test with a copy of your saves.
- A mod that replaces a function the audio thread runs can crash while loading: native mods load before the game starts, but keep replacements of audio code small and quick.
