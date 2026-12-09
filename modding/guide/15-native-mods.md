# Native mods (C++)

A native mod is a `.dll` that the game loads into itself. It can replace **any function of the game**, read and write the game's own data, and do whatever a program can. It is the way to change something no record, hook or system reaches.

It is also not sandboxed at all. That is why it never loads without the player saying yes (see "What the player sees").

**Reach for it last.** Records say what exists, Lua says what happens, and both are checked and sandboxed. Use a native mod only for what neither can reach, and look at the Lua API first: a spawn-point flower, a thing's draw order or what counts as visible may already have a way in.

There are two ways to name the function to replace:

- **Typed (`GP_HOOK_FN` with a generated tag, recommended).** You write `gp::GpFn_clearFrame` and the compiler checks your replacement's signature against it. No mangled names to find. See "A typed mod".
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

`modding/examples/native_typed/` does the border colour again, with a **generated tag** for the function:

```cpp
#include <SDL.h>
#include "mods/native_hooks.hpp"                // GP_HOOK_FN, GP_ORIGINAL_FN, GP_NATIVE_MOD
#include "mods/native_decls.hpp"                // generated: a tag for each engine function (gp::GpFn_clearFrame ...)

static void myClear(SDL_Renderer *ren)
{
    // ... draw the border your way, or call the game's:  GP_ORIGINAL_FN(gp::GpFn_clearFrame)(ren);
}

GP_NATIVE_MOD(api)                              // = the version marker and gp_mod_init, with the api in hand
{
    api->log(GP_HOOK_FN(gp::GpFn_clearFrame, myClear) ? "hooked" : "could not hook");
}
```

`src/mods/native_decls.hpp` is made by `python tools/gen_native_decls.py` (or `make decls`) from the headers under `src/` and the symbols the exe really exports. For each function it holds a **tag**: the mangled name, checked against the exe, and the exact signature as a function pointer type. So:

- **No mangled names to find or type.** The generator found them, and only functions the game really has get a tag.
- **The signature is checked.** `GP_HOOK_FN(tag, replacement)` is a compile error if `replacement` does not have the tag's type. `GP_ORIGINAL_FN(tag)` is the game's own version, with the right type. Two mods that replace the same function chain, as with `detour`.
- **Use it with the engine's own headers.** The tags define no class and no function, so you include the engine headers whose types you need (the fields of `gp::WorldItem`, say) first, then `native_decls.hpp`, and the two never clash.
- **A tag is named `GpFn_<Class>_<function>` and sits in the function's own namespace**: `gp::GpFn_clearFrame`, `GpFn_WorldDraw_drawEvent` (a global class). A member function takes the object first: `static void myDrawEvent(WorldDraw *self, const gp::WorldItem &e, float x, float y)`; a `const` member takes `const WorldDraw *`. An overload gets a numeric suffix (`..._2`); read the generated file to see which is which.
- **No import library is needed.** The tag carries the name; the mod looks the function up when the game loads it, so it also works with a differently named exe.

Run the generator again after the engine changes: the tags follow the source, and a function that is gone just has no tag, so the mod stops compiling instead of crashing.

### What the generator leaves out

Templates, virtual functions, operators, constructors, functions that return `auto` with a value (the type cannot be told without compiling the engine), anything that names a type nested in a class, and anything whose parameter types it cannot spell. The list, by reason, is printed when it runs. For those, use `api->detour` by name, or `GP_HOOK` below.

### Without the generated file: `GP_HOOK`

`GP_HOOK(&target, replacement)` takes the function's **address**, so the mod needs a bare declaration of it, and the game's import library:

```cpp
namespace gp { void clearFrame(SDL_Renderer *ren); }    // declared here, NOT #included
GP_HOOK(&gp::clearFrame, myClear);
```

Declare it yourself and **do not include the header that defines it**. Much of the game is written inline in headers (a member function defined inside its class is one), and a mod that includes such a header gets its own copy of the function: `&gp::clearFrame` would be that copy, and hooking it would change nothing the game runs. `GP_HOOK` notices (the address is inside your dll, not the game's), refuses, and says so in the log. Link the dll against the import library the `NATIVE=1` build writes (see "Building against the game"). A member function is replaced by a free function that takes the object first, and an overloaded one needs a cast: `static_cast<void (WorldDraw::*)(int, float)>(&WorldDraw::drawShadow)`. This is the way when you have no generated file; the tags are easier and do not mind the headers.

### What a typed hook cannot do

- Replace a function the compiler inlined everywhere; it has no address and no symbol. The release build is made with `-fno-inline` for this, with the exceptions listed under "Building against the game".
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
| `detour_at(entry, replacement, &original)` | The same, for a function whose address you have. `GP_HOOK` calls this; you rarely do. (`GP_HOOK_FN` uses `detour` with the name from the tag.) (Added after `log`: a dll built before it still loads.) |
| `symbol(name)` | The address of any function or variable the game exports, or null. |
| `log(text)` | Writes to the game's log, tagged with the mod. |

Find a function's mangled name with `nm build/gigaengine-native.exe | grep sickBubbleStep` (or `nm -C` to read them back). Two mods that replace the same function chain: the second one's `original` leads to the first one's replacement.

## Building against the game

- Use **the same g++** as the game was built with, and the game's `src` folder as the include path. A dll built with another compiler version can disagree about the layout of standard types.
- For `GP_HOOK` (not for the generated tags), link the dll against the **import library** the `NATIVE=1` build writes next to the exe (`build/libgigaengine-release-native.a` for the release; `build/libgigaengine-native.a` for the development build): `g++ -shared mod.cpp build/libgigaengine-release-native.a -o mod.dll`. It names the exe (`GigaEngine.exe`), so a dll linked against one build's library belongs to that build's exe name. `native_typed/native/build.bat` does this.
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
