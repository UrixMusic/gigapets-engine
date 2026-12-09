// native_hooks.hpp - the typed way to write a native mod: replace an engine function by its address, not by its mangled name.
//
//   #include "mods/native_hooks.hpp"
//   #include "game/walk/walk_draw.hpp"                       // the engine header that declares what you replace
//
//   static void myDrawEvent(WorldDraw *self, const gp::WorldItem &e, float camX, float camY)
//   {
//       GP_ORIGINAL(&WorldDraw::drawEvent)(self, e, camX + 100.f, camY);   // the old one, called through the right type
//   }
//   GP_NATIVE_MOD(api)                                      // = gp_mod_abi + gp_mod_init(const GpNativeApi *api)
//   {
//       GP_HOOK(&WorldDraw::drawEvent, myDrawEvent);        // the compiler checks myDrawEvent's signature against the engine's
//       api->log("hooked");
//   }
//
// Two ways to name the function. GP_HOOK_FN with a generated tag (further down) is the one to use: it works with the engine's headers included and cannot pick up the
// mod's own copy of an inline function. GP_HOOK(&Class::fn, ...), described here, takes an address and so needs a bare declaration of the function instead.
//
// What GP_HOOK needs:
//  * the game built with NATIVE=1 (every function has padding in front and the exe exports its symbols), and the import library that build writes
//    (build/libgigaengine*.a, see the Makefile): link the dll against it, so that `&WorldDraw::drawEvent` is the game's function and not an undefined name.
//    (g++ -shared mod.cpp ../build/libgigaengine-release-native.a -o mod.dll)
//  * a member function is replaced by a free function that takes `this` first (the Windows x64 / MinGW convention the game is built with).
//  * an overloaded function needs a cast to say which one:  static_cast<void (WorldDraw::*)(int, float)>(&WorldDraw::drawShadow)
//  * DECLARE what you hook, do not include its header: a function the engine defines inline in a header (in-class member functions are) gets a second copy inside any mod
//    that includes that header, and `&f` would be the mod's copy. GP_HOOK checks for this and refuses with a message. Write the declaration yourself:
//        struct WorldDraw { void drawEvent(const gp::WorldItem &e, float camX, float camY); };       // no body
//    (types such as gp::WorldItem can come from the engine's headers: only functions are the problem). A generated header of declarations would do this for every function.
//  * a function the compiler inlined everywhere has no address to take. The release build is made with -fno-inline for exactly this.
//  * an alternative that needs neither the headers nor the import library is still there: api->detour("_ZN...", replacement, &original), by mangled name.
#pragma once
#include <cstring>
#include "native_mod.hpp"

namespace gp
{
    namespace hooks
    {
        inline const GpNativeApi *&apiSlot()
        {
            static const GpNativeApi *a = nullptr;
            return a;
        }

        // The address a pointer to member function stands for (the Itanium ABI MinGW uses: a non-virtual member's pointer starts with its address).
        template <class MF> inline void *addressOf(MF mf)
        {
            static_assert(sizeof(MF) == 2 * sizeof(void *), "not a pointer to a plain member function");
            void *p;
            std::memcpy(&p, &mf, sizeof p);
            return p;
        }
        template <class F> inline void *addressOfFree(F *f) { return reinterpret_cast<void *>(f); }

        // Linking against the game's import library gives the dll a small jump stub for each function it names. The address taken in the dll is that stub:
        // follow it to the function itself.
        inline void *realEntry(void *p)
        {
            unsigned char *c = static_cast<unsigned char *>(p);
            if (c[0] == 0xFF && c[1] == 0x25) // jmp [rip+rel32] through the import table
            {
                int rel;
                std::memcpy(&rel, c + 2, 4);
                return *reinterpret_cast<void **>(c + 6 + rel);
            }
            if (c[0] == 0xE9) // jmp rel32
            {
                int rel;
                std::memcpy(&rel, c + 1, 4);
                return c + 5 + rel;
            }
            return c;
        }

        // is this address in the game's exe (and not in the mod's dll)?
        inline bool inTheGame(void *p)
        {
#ifdef _WIN32
            HMODULE m = nullptr;
            if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char *>(p), &m))
                return false;
            return m == GetModuleHandleA(nullptr);
#else
            return false;
#endif
        }

        template <auto F, class Sig> struct HookImpl;
        // free function:  R f(A...)
        template <auto F, class R, class... A> struct HookImpl<F, R (*)(A...)>
        {
            using Fn = R (*)(A...);
            static inline Fn orig = nullptr;
            static void *target() { return addressOfFree(F); }
        };
        // member function:  R C::f(A...)  is replaced by  R f(C*, A...)
        template <auto F, class C, class R, class... A> struct HookImpl<F, R (C::*)(A...)>
        {
            using Fn = R (*)(C *, A...);
            static inline Fn orig = nullptr;
            static void *target() { return addressOf(F); }
        };
        template <auto F, class C, class R, class... A> struct HookImpl<F, R (C::*)(A...) const>
        {
            using Fn = R (*)(const C *, A...);
            static inline Fn orig = nullptr;
            static void *target() { return addressOf(F); }
        };
    } // namespace hooks

    template <auto F> struct Hook : hooks::HookImpl<F, decltype(F)>
    {
        using Base = hooks::HookImpl<F, decltype(F)>;
        // replace the function; false (and a line in the log) if the game could not patch it
        static bool install(typename Base::Fn replacement)
        {
            const GpNativeApi *api = hooks::apiSlot();
            if (!api || !api->detour_at)
                return false;
            void *entry = hooks::realEntry(Base::target());
            if (!hooks::inTheGame(entry))
            {
                if (api->log)
                    api->log("GP_HOOK: that address is inside the mod itself: the function is defined inline in a header the mod includes, so the mod has its own copy. "
                             "Declare the function without a body (same signature) instead of including its header, and link the game's import library.");
                return false;
            }
            void *o = nullptr;
            if (!api->detour_at(entry, reinterpret_cast<void *>(replacement), &o))
            {
                if (api->log)
                    api->log("GP_HOOK: this function cannot be patched (is the game built with NATIVE=1?)");
                return false;
            }
            Base::orig = reinterpret_cast<typename Base::Fn>(o);
            return true;
        }
    };
} // namespace gp

// ---- hooking by a generated tag (mods/native_decls.hpp, made by tools/gen_native_decls.py) -------------------------------------------------------------------
// A tag holds a function's verified mangled name and its exact signature, and nothing else: no class, no function, no address. So it can be used with the engine's own
// headers included (for the fields of the types), and a function the engine defines inline in a header cannot hand you the mod's own copy.
//     #include "game/npc/pending_event.hpp"                 // types first
//     #include "mods/native_decls.hpp"                       // then the tags
//     static void myDrawEvent(WorldDraw *self, const gp::WorldItem &e, float x, float y) { GP_ORIGINAL_FN(GpFn_WorldDraw_drawEvent)(self, e, x, y); }
//     GP_NATIVE_MOD(api) { GP_HOOK_FN(GpFn_WorldDraw_drawEvent, myDrawEvent); }
// A replacement whose signature differs from the tag's is a compile error. This is the same as api->detour with the name looked up for you.
namespace gp
{
    template <class Tag> inline bool hookFn(typename Tag::Fn replacement)
    {
        const GpNativeApi *api = hooks::apiSlot();
        if (!api)
            return false;
        void *o = nullptr;
        if (!api->detour(Tag::sym, reinterpret_cast<void *>(replacement), &o))
            return false;
        Tag::orig = reinterpret_cast<typename Tag::Fn>(o);
        return true;
    }
} // namespace gp
#define GP_HOOK_FN(tag, replacement) ::gp::hookFn<tag>(replacement)
#define GP_ORIGINAL_FN(tag) (tag::orig)

#define GP_HOOK(target, replacement) ::gp::Hook<target>::install(replacement)
#define GP_ORIGINAL(target) (::gp::Hook<target>::orig)

// The entry point of a native mod: says which version of the game it was built against, keeps the api for GP_HOOK, and then runs the body.
#define GP_NATIVE_MOD(apiName)                                                                       \
    static void gpModMain(const GpNativeApi *apiName);                                               \
    GP_NATIVE_MOD_ABI                                                                                \
    extern "C" __declspec(dllexport) void gp_mod_init(const GpNativeApi *a)                          \
    {                                                                                                \
        ::gp::hooks::apiSlot() = a;                                                                  \
        gpModMain(a);                                                                                \
    }                                                                                                \
    static void gpModMain(const GpNativeApi *apiName)
