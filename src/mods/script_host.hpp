// script_host.hpp - runs mod Lua scripts. One state for the whole game, sandboxed:
// no io/os/package/debug, no load/dofile, no math.random (use rand.*), a memory cap, and an
// instruction limit on every call into a script.
// API: Npc.hooks (onTalkStart, onTalk), Area.hooks (onInteract, onEnter, onLeave, onTick), Item.hooks (onItemUse), Game.hooks (onQuestComplete, onEnterArea), world.drop, rand.int/pick, player.give/take/count/hasFlag/setFlag, log/print, say, ask, wait.
// Every hook runs as a coroutine, so a hook can wait: ask(textId) asks a yes/no question and gives the answer, wait(ticks) pauses
// for some game ticks (30 per second). A hook that waits has taken over (as if it had returned false) and carries on later.
#pragma once
extern "C"
{
#include "lua/lua.h"
#include "lua/lauxlib.h"
#include "lua/lualib.h"
}
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <variant>
#include <vector>
#include "../engine/audio/audio_registry.hpp" // a mod's sound and music ids
#include "../engine/input/mouse_state.hpp"    // input.mouse() / ctx.mouse
#include "../engine/ui_targets.hpp"           // ui.targets() / focus() / activate()
#include "../engine/registry.hpp"
#include "../engine/systems.hpp" // the engine's named systems a mod can wrap or replace

namespace gp
{
    // What scripts can do to the game. walk.cpp fills these in; an unset one does nothing.
    // What quest.info(id) gives a script about a side quest.
    struct SideQuestInfo
    {
        struct Objective
        {
            std::string kind, item, flag, counter, text; // kind: "item" | "flag" | "counter"; text is a text id (may be empty)
            int have = 0, need = 1;
            bool done = false;
        };
        bool found = false;
        std::string id, state, giver, receiver, turnIn, offerText, completeText;
        std::vector<Objective> objectives;
        int rewardMoney = 0;
        double timeLimit = 0, timeLeft = -1; // seconds; 0 / -1 = no limit
    };

    struct ScriptApi
    {
        std::function<bool(const std::string &item, int x, int y)> drop; // false = unknown item
        std::function<int(int lo, int hi)> rnd;                          // lo inclusive, hi EXCLUSIVE (RandFn)
        // The player. An unset callback does nothing (give/take/count return 0, hasFlag false).
        std::function<int(const std::string &item, int n)> give; // returns how many were added (0 = unknown item or full)
        std::function<int(const std::string &item, int n)> take; // returns how many were removed (at most what is held)
        std::function<int(const std::string &item)> count;
        std::function<bool(const std::string &flag)> hasFlag;
        std::function<void(const std::string &flag)> setFlag; // the host has already checked the mod prefix and characters
        std::function<bool()> tutorialsOn;                    // the options screen's "tutorials" switch (unset = on)
        // The pet's stats, by name (the host has already checked the name against careStatNames() /
        // personalityStatNames()). adjust* return the change that was actually made: stats are clamped, and the game
        // ignores a negative care change until 4 quests are done, so it can differ from `delta`.
        std::function<int(const std::string &stat)> getCare;
        std::function<int(const std::string &stat, int delta)> adjustCare;
        std::function<int(const std::string &stat)> getPersonality;
        std::function<int(const std::string &stat, int delta)> adjustPersonality;
        // Money (0..99999). adjustMoney returns the change actually made, like the stats.
        std::function<int()> getMoney;
        std::function<int(int delta)> adjustMoney;
        // The tricks the pet knows, as a mask: bit 0 = trick 1 (left on the panel) .. bit 2 = trick 3 (right). setTricks changes it (any order).
        std::function<int()> getTricks;
        std::function<void(int mask)> setTricks;
        // The pet's illness as the ROM's illness number (the index into illnessNames()), -1 = healthy.
        std::function<int()> getIllness;
        std::function<void(int illness)> setIllness; // -1 = healthy
        // say(textId, vars): queue a message box. Returns false for a text id the db doesn't know (nothing is shown).
        // `vars` are the {name} placeholders for fillTemplate: names are [A-Za-z0-9_], values are strings or numbers.
        using SayVars = std::vector<std::pair<std::string, std::string>>;
        std::function<bool(const std::string &textId, const SayVars &vars)> say;
        // text.get(textId, vars): the text as a string, with {names} filled and the pet's name in; false for an unknown text id
        std::function<bool(const std::string &textId, const SayVars &vars, std::string &out)> textGet;
        // db.item / npc / area / species (id) and db.list(kind): what the game's data says (the records, not the live state). dbGet fills the fields of one
        // record (false for an unknown id), dbList gives every id of a kind (empty for an unknown kind). Kinds: "item", "npc", "area", "species".
        using DbValue = std::variant<long long, bool, std::string>;
        using DbRow = std::vector<std::pair<std::string, DbValue>>;
        std::function<bool(const std::string &kind, const std::string &id, DbRow &out)> dbGet;
        std::function<std::vector<std::string>(const std::string &kind)> dbList;
        // ask(textId, vars): queue a yes/no question after any queued say() boxes. Returns false for a text id the db doesn't know
        // (nothing is shown). `answer(true)` for Yes, `answer(false)` for No is called when the player chooses; the host then
        // carries the waiting script on.
        std::function<bool(const std::string &textId, const SayVars &vars, std::function<void(bool)> answer)> ask;
        // The pet in the walking world (player.pos / setPos / lock / unlock / react, area.go / current, camera.shake). getPetPos fills x, y (world pixels,
        // the pet's feet; false when there is no pet in the world, like inside a house room). setPetPos puts it there at once (the host keeps it in the area).
        // lockPet(what): 1 = movement, 2 = the action buttons (Z and X: no talking, digging, menus), 3 = both; unlockPet frees it (it also frees itself when
        // the pet changes area). react plays one of the pet's reaction animations: false if it is busy or has none. travel sends the pet to an area (a base
        // or mod area id) landing at x, y with a fade, like a door: false for an unknown area. shake is the camera shake of a belly flop.
        std::function<bool(int &x, int &y)> getPetPos;
        std::function<bool(int x, int y)> setPetPos;
        std::function<bool(const std::string &kind, int arg)> startActivity; // player.startActivity: "feed", "wash", "potion", "bark", "question", "trick" (arg = level 1..3), "colour"; false if the pet is busy or the kind is unknown
        std::function<bool(const std::string &kind)> think; // a thought bubble over the pet: "hungry", "sick", "tired" or "mood"; false if one is up, or the kind is unknown
        std::function<void(int what)> lockPet;
        std::function<void()> unlockPet;
        std::function<bool(int kind)> petReact;
        std::function<bool(const std::string &area, int x, int y)> travel;
        std::function<std::string()> currentArea;
        // The pet's own animations (player.play / stopAnim / playing). petAnimNumber turns what a script gave (an anim id of a mod, "base:anim/34", or a role of the
        // pet's species: "sit", "eat", "dig"...) into the animation's number, or -1 if there is none. petPlay shows it once or looping at `rate` frames a second and
        // then the ones in `next`, in order; false if the pet is busy or not in the world. petStopAnim puts the pet back to its idle. petPlaying: is an animation on?
        std::function<int(const std::string &what)> petAnimNumber;
        std::function<bool(int anim, bool loop, int rate, const std::vector<int> &next)> petPlay;
        std::function<void()> petStopAnim;
        std::function<bool()> petPlaying;
        // area.walkable(x, y): could the pet stand there (the ground, objects and the area's edge)? area.size(): the area's width and height in pixels.
        std::function<bool(int x, int y)> walkable;
        std::function<bool(int &w, int &h)> areaSize;
        std::function<void()> cameraShake;
        // Shop stock (shop.stock / add / remove / restock). A shop is named by its shop id ("base:shop/10") or by its area's id ("base:area/10"). The
        // host has already checked the characters of the ids. shopStock fills `out` with the shop's entries (false = no such shop); shopAdd puts the item
        // in n times, as the game's own injections do (a full shop gives up its oldest entry) and returns how many went in (0 for an unknown shop or item);
        // shopRemove takes an item out altogether (false = it was not there); shopRestock adds one weighted pick to the shop, or to every shop for "".
        struct ShopLine
        {
            std::string item;
            int count = 0;
        };
        std::function<bool(const std::string &shop, std::vector<ShopLine> &out)> shopStock;
        std::function<int(const std::string &shop, const std::string &item, int n)> shopAdd;
        std::function<bool(const std::string &shop, const std::string &item)> shopRemove;
        std::function<bool(const std::string &shop)> shopRestock;
        // The HUD objectives (objective.set / clear / has). The host has already checked the id (the mod's prefix, allowed
        // characters) and the numbers. setObjective returns false for a text or item id the db doesn't know, or when too many
        // are up (nothing changes); `item` and `text` are empty when not given, `need` is 0 when there is no counter.
        std::function<bool(const std::string &id, const std::string &text, const std::string &item, int need)> setObjective;
        std::function<bool(const std::string &id)> clearObjective; // true if there was one
        std::function<bool(const std::string &id)> hasObjective;
        // Side quests (record side_quest) and counters. sideState gives "idle" / "active" / "done", "" for an id that is not a side quest. sideStart / sideAbandon act at
        // once and return whether anything changed; sideComplete only asks (the game ends the quest on its next tick, after the dialogue) and returns whether it is running.
        std::function<std::string(const std::string &id)> sideState;
        std::function<bool(const std::string &id)> sideStart, sideComplete, sideAbandon;
        std::function<std::vector<std::string>()> sideActive;
        std::function<SideQuestInfo(const std::string &id)> sideInfo;
        std::function<int(const std::string &name)> counterGet;
        std::function<void(const std::string &name, int value)> counterSet;
        // Objects and NPCs in the area the pet is in (object.* / npc.* in Lua). They last until the pet leaves the area.
        // spawnObject: `id` is made by the host and is new; false = unknown object type. reachX/reachY are 0 for a plain object, or the
        // reach box that makes it usable (Z near it, and Area.hooks onInteract fires). move/remove work on any object of the area, the
        // area's own too; false = no such object. The NPC calls take an NPC record id of the db: spawnNpc puts that NPC in this area at
        // x, y (false = unknown, already here, or too many NPCs); moveNpc / removeNpc work on any NPC that is here (false = not here).
        std::function<bool(const std::string &id, const std::string &objtype, int x, int y, int reachX, int reachY)> spawnObject;
        std::function<bool(const std::string &id, int x, int y)> moveObject;
        std::function<bool(const std::string &id)> removeObject;
        // NPC behaviour (npc.walkTo / face / play / stop / release / info): for an NPC that is in the area. A script that gives one of these takes the NPC over: its own
        // roll of activities stops and it does what the script says, until npc.release. walkTo walks it to x, y with its own pixel-exact walking (it does not look at
        // walls: area.walkable is the script's to ask); face turns it (0 left, 1 right, 2 up, 3 down) and holds it still; play shows one of the db's anims on it ("" stops
        // it); stop makes it stand where it is. The changes are made between ticks, so a call and the NPC's next step can be a tick apart. All return false for an
        // NPC that is not here. npcInfo fills where it is, which way it faces and whether it is walking and whether a script drives it.
        std::function<bool(const std::string &id, int x, int y)> npcWalkTo;
        std::function<bool(const std::string &id, int facing)> npcFace;
        std::function<bool(const std::string &id, const std::string &anim)> npcPlay;
        std::function<bool(const std::string &id)> npcStop, npcRelease;
        std::function<bool(const std::string &id, int &x, int &y, int &facing, bool &walking, bool &scripted)> npcInfo;
        std::function<bool(const std::string &id, const std::string &objtype)> setObjectType; // object.setType: the object is drawn as another type; false for an unknown object or type
        std::function<bool(const std::string &npc, int x, int y)> spawnNpc;
        std::function<bool(const std::string &npc, int x, int y)> moveNpc;
        std::function<bool(const std::string &npc)> removeNpc;
        // A read-only snapshot of the player for ctx.player. Unset = ctx.player is an empty table.
        struct PlayerInfo
        {
            std::string name;
            int money = 0;
            int questsCompleted = 0;
        };
        std::function<PlayerInfo()> playerInfo;
        // Called for every script error as it happens ("[mod] what: message"), so runtime errors in hooks are not
        // silent. Errors are also always collected in ScriptHost::errors().
        std::function<void(int id, int volume)> playSound; // sound.play: a sound effect of the game (the ROM's numbers, or a mod's sound by its id)
        std::function<void(int id, int vol, float semitones)> playSoundPitched; // sound.play with a pitch change (never called for 0)
        std::function<void(int which, float v)> musicTune; // sound.musicSpeed (0) / musicTempo (1) / musicPitch (2)
        std::function<void(float level)> musicFade; // sound.musicFade
        std::function<void(const std::vector<std::pair<int, int>> &swaps, const std::vector<int> &mute)> musicInstruments; // sound.musicInstruments
        std::function<void(int song)> playMusic;           // sound.music: a song (the ROM's number, or a mod's music by its id); -1 stops the music
        std::function<void(const std::string &message)> onError;
    };

    // One registered hook table, for validation: who registered it, where, and what functions it defines.
    struct HookInfo
    {
        struct Fn
        {
            std::string name;
            std::string where; // "file:line" where the function is defined
            bool known = false; // is `name` one of the hooks the game actually fires for this kind?
        };
        char kind = 'N';  // 'N' = Npc.hooks, 'A' = Area.hooks, 'I' = Item.hooks, 'G' = Game.hooks (id is empty)
        std::string id;   // the id passed to Npc.hooks / Area.hooks / Item.hooks
        std::string mod;  // the mod whose script registered it
        std::string where; // "file:line" of the Npc.hooks / Area.hooks call
        std::string valid; // the hook names valid for this kind, for messages ("onTalkStart, onTalk")
        std::vector<Fn> fns;
    };

    // What the game tells onQuestComplete. Ids are strings; an empty one becomes nil in the script.
    struct QuestCompleteInfo
    {
        std::string questId; // "base:quest/12" for a table quest; empty for a generated one
        int number = 0;      // its place in the chain (the completed-quests counter, starting at 1)
        bool generic = false;
        std::string type;    // quest type id ("base:questtype/1"); empty if unknown
        std::string giverId, receiverId; // NPC ids; empty if that NPC isn't in the db
    };

    // What a hook that can steer the game returned.
    struct HookResult
    {
        bool ran = false;      // a script function was found and finished without an error
        bool suppress = false; // it returned exactly `false`: skip the default behaviour
    };


    // What a scene's onTick is told about the keys this tick (pressed this tick, not held).
    struct SceneInput
    {
        bool z = false, x = false, left = false, right = false, up = false, down = false;
        bool heldZ = false, heldX = false, heldLeft = false, heldRight = false, heldUp = false, heldDown = false; // held down right now
    };

    // One drawing call a scene's onDraw made. The script only fills a list of these; the game draws them (a script never touches the renderer).
    struct DrawCmd
    {
        enum class Kind
        {
            Clear,
            Rect,
            Sprite,
            Text,
            Num,
            Line,        // x, y -> x2, y2, thick
            Circle,      // x, y, radius (w), fill
            Poly,        // pts = x, y pairs: a filled convex shape (a fan), or its outline
            Mesh,        // str = a canvas (or "@frame"); pts = 8 numbers a vertex: x, y, u, v, r, g, b, a (u, v 0..1); idx = triangles
            CanvasBegin, // str = name, w, h: what follows (to CanvasEnd) is drawn into that canvas, in its own pixels
            CanvasEnd,
            Blit,         // str = a canvas (or "@frame": the picture as it is so far); x, y, w, h = its place (0 = its own size)
            Shader,       // str = a shader id (the shader record's); uniforms; runs over the picture so far
            Keep         // str = a canvas name: the picture drawn so far is saved in it (logical screen size)
        };
        Kind kind = Kind::Clear;
        int x = 0, y = 0, w = 0, h = 0;
        // Rect, Circle (fw = the radius), Line and Sprite: the same numbers as given, with their fractions, when `precise` (what g.rect / circle / line / sprite make: a position
        // like 100.4 is drawn at 100.4, not at 100). x, y, w, h, x2, y2 keep the rounded values for anything that reads whole numbers.
        float fx = 0, fy = 0, fw = 0, fh = 0, fx2 = 0, fy2 = 0;
        bool precise = false;
        int r = 0, g = 0, b = 0, a = 255; // Clear, Rect
        bool fill = true;                 // Rect: false = an outline
        int blend = 0;                    // Rect: 0 normal (alpha), 1 add (lighten), 2 multiply (darken / tint)
        float sx = 1, sy = 1, angle = 0;  // Sprite, Blit: scale and rotation (degrees, around the anchor / the middle)
        float pivotX = 0, pivotY = 0;     // Sprite, Blit: the point it turns around, from the picture's top left; used when hasPivot
        bool hasPivot = false;
        int tr = 255, tg = 255, tb = 255, ta = 255; // Sprite, Blit: tint and alpha
        int x2 = 0, y2 = 0, thick = 1;    // Line
        std::vector<float> pts;           // Poly, Mesh
        std::vector<int> idx;             // Mesh
        std::vector<std::pair<std::string, std::vector<float>>> uniforms; // Shader
        std::vector<std::pair<std::string, std::string>> shaderTex;       // Shader: sampler name -> canvas name, up to 4
        std::string str;                  // Sprite: the picture's id; Text: the text id
        double num = 0;                   // Num: the number
        int frame = 0;                    // Sprite: frame number from 0
        bool flip = false;                // Sprite: mirrored left to right
        int align = 0;                    // Text, Num: 0 left, 1 centre, 2 right (inside `width` pixels when width > 0, else around x)
        int width = 0;
        int font = 0;                     // 0 = the dialogue font, 3 = the title font
        std::vector<std::pair<std::string, std::string>> vars; // Text: {name} fills
    };

    class ScriptHost
    {
    public:
        ScriptHost()
        {
            L_ = lua_newstate(alloc, &mem_);
            if (!L_)
                return;
            open("_G", luaopen_base);
            open(LUA_TABLIBNAME, luaopen_table);
            open(LUA_STRLIBNAME, luaopen_string);
            open(LUA_MATHLIBNAME, luaopen_math);
            open(LUA_UTF8LIBNAME, luaopen_utf8);
            // The sandbox drops these; a trusted mod's environment gets them back (see trustedEnvFor)
            lua_newtable(L_);
            for (const char *g : {"dofile", "loadfile", "load", "collectgarbage"})
            {
                lua_getglobal(L_, g);
                lua_setfield(L_, -2, g);
                lua_pushnil(L_);
                lua_setglobal(L_, g);
            }
            trustedShared_ = luaL_ref(L_, LUA_REGISTRYINDEX);
            dropField("string", "dump");
            dropField("math", "random");
            dropField("math", "randomseed");

            bindGlobal("print", l_log);
            bindGlobal("log", l_log);
            bindGlobal("say", l_say);
            bindGlobal("ask", l_ask);
            bindGlobal("wait", l_wait);
            bind("Npc", "hooks", l_npcHooks);
            bind("Area", "hooks", l_areaHooks);
            bind("Item", "hooks", l_itemHooks);
            bind("Game", "hooks", l_gameHooks);
            bind("System", "hooks", l_systemHooks);
            bind("System", "list", l_systemList);
            bind("world", "drop", l_drop);
            bind("world", "setRate", l_worldSetRate);
            bind("player", "posF", l_petPosF);
            bind("options", "add", l_optionsAdd);
            bind("world", "shade", l_worldShade);
            bind("world", "ground", l_worldGround);
            bind("input", "mouse", l_inputMouse);
            bind("input", "block", l_inputBlock);
            bind("ui", "targets", l_uiTargets);
            bind("ui", "focus", l_uiFocus);
            bind("ui", "activate", l_uiActivate);
            bind("rand", "int", l_randInt);
            bind("rand", "pick", l_randPick);
            bind("player", "give", l_pGive);
            bind("player", "take", l_pTake);
            bind("player", "count", l_pCount);
            bind("player", "hasFlag", l_pHasFlag);
            bind("player", "setFlag", l_pSetFlag);
            bind("tutorial", "once", l_tutorialOnce);
            bind("text", "get", l_textGet);
            bind("db", "item", l_dbItem);
            bind("db", "npc", l_dbNpc);
            bind("db", "area", l_dbArea);
            bind("db", "species", l_dbSpecies);
            bind("db", "list", l_dbList);
            bind("player", "care", l_pCare);
            bind("player", "adjustCare", l_pAdjustCare);
            bind("player", "personality", l_pPersonality);
            bind("player", "adjustPersonality", l_pAdjustPersonality);
            bind("player", "money", l_pMoney);
            bind("player", "adjustMoney", l_pAdjustMoney);
            bind("player", "tricks", l_pTricks);
            bind("player", "setTricks", l_pSetTricks);
            bind("player", "illness", l_pIllness);
            bind("player", "setIllness", l_pSetIllness);
            bind("player", "cure", l_pCure);
            bind("object", "spawn", l_oSpawn);
            bind("object", "move", l_oMove);
            bind("object", "remove", l_oRemove);
            bind("object", "setType", l_oSetType);
            bind("npc", "walkTo", l_nWalkTo);
            bind("npc", "face", l_nFace);
            bind("npc", "play", l_nPlay);
            bind("npc", "stop", l_nStop);
            bind("npc", "release", l_nRelease);
            bind("npc", "info", l_nInfo);
            bind("npc", "spawn", l_nSpawn);
            bind("npc", "move", l_nMove);
            bind("npc", "remove", l_nRemove);
            bind("engine", "get", l_eGet);
            bind("engine", "set", l_eSet);
            bind("engine", "has", l_eHas);
            bind("engine", "list", l_eList);
            bind("engine", "describe", l_eDescribe);
            bind("save", "get", l_kvGet<false>);
            bind("save", "set", l_kvSet<false>);
            bind("save", "keys", l_kvKeys<false>);
            bind("profile", "get", l_kvGet<true>);
            bind("profile", "set", l_kvSet<true>);
            bind("profile", "keys", l_kvKeys<true>);
            bind("Scene", "hooks", l_sceneHooks);
            bind("sound", "play", l_soundPlay);
            bind("sound", "music", l_soundMusic);
            bind("sound", "musicSpeed", l_soundMusicSpeed);
            bind("sound", "musicTempo", l_soundMusicTempo);
            bind("sound", "musicPitch", l_soundMusicPitch);
            bind("sound", "musicFade", l_soundMusicFade);
            bind("sound", "musicInstruments", l_soundMusicInstruments);
            bind("scene", "open", l_scOpen);
            bind("scene", "close", l_scClose);
            bind("scene", "isOpen", l_scIsOpen);
            bind("scene", "setRate", l_scSetRate);
            bind("objective", "set", l_objSet);
            bind("objective", "clear", l_objClear);
            bind("objective", "has", l_objHas);
            bind("quest", "state", l_qState);
            bind("quest", "exists", l_qExists);
            bind("quest", "start", l_qStart);
            bind("quest", "complete", l_qComplete);
            bind("quest", "abandon", l_qAbandon);
            bind("quest", "active", l_qActive);
            bind("quest", "info", l_qInfo);
            bind("counter", "get", l_ctGet);
            bind("counter", "set", l_ctSet);
            bind("counter", "add", l_ctAdd);
            bind("player", "pos", l_petPos);
            bind("player", "setPos", l_petSetPos);
            bind("player", "think", l_petThink);
            bind("player", "startActivity", l_petStartActivity);
            bind("player", "lock", l_petLock);
            bind("player", "unlock", l_petUnlock);
            bind("player", "react", l_petReact);
            bind("player", "play", l_petPlay);
            bind("player", "stopAnim", l_petStopAnim);
            bind("player", "playing", l_petPlaying);
            bind("area", "go", l_areaGo);
            bind("area", "current", l_areaCurrent);
            bind("area", "walkable", l_areaWalkable);
            bind("area", "size", l_areaSize);
            bind("camera", "shake", l_camShake);
            bind("camera", "focus", l_camFocus);
            bind("camera", "follow", l_camFollow);
            bind("camera", "zoom", l_camZoom);
            bind("camera", "release", l_camRelease);
            bind("camera", "state", l_camState);
            bind("shop", "stock", l_shopStock);
            bind("shop", "add", l_shopAdd);
            bind("shop", "remove", l_shopRemove);
            bind("shop", "restock", l_shopRestock);
        }
        ~ScriptHost()
        {
            if (L_)
                lua_close(L_);
        }
        ScriptHost(const ScriptHost &) = delete;
        ScriptHost &operator=(const ScriptHost &) = delete;

        ScriptApi &api() { return api_; }

        // The engine values scripts can reach through engine.get / engine.set / engine.list. The registry must outlive the host's use.
        void setRegistry(EngineRegistry *r) { registry_ = r; }
        // The game calls this once a step with what the mouse is doing (input.mouse(), and ctx.mouse of the tick hooks).
        void setMouse(const MouseState &m) { mouse_ = m; }
        void setUi(UiHooks h) { ui_ = std::move(h); }
        // g.alpha, g.screenW, g.screenH on the drawing handle at the top of the stack. alpha: how far between the last step and the next this frame is (0 to 1; with the
        // smooth camera off it is always 1): a mod that keeps where a thing was a step ago draws it at prev + (cur - prev) * g.alpha and it glides at the frame rate.
        // screenW / screenH: the whole screen (320 x 240, or 426 x 240 in 16:9). Only onPostDraw can draw outside the 320 x 240 picture, so elsewhere they just say which it is.
        void pushFrameFields(lua_State *L) const
        {
            lua_pushnumber(L, frameAlpha_);
            lua_setfield(L, -2, "alpha");
            lua_pushinteger(L, screenW_);
            lua_setfield(L, -2, "screenW");
            lua_pushinteger(L, 240);
            lua_setfield(L, -2, "screenH");
        }
        // The game calls this each frame before the scripts draw: g.alpha and g.screenW (see pushFrameFields)
        void setFrame(float alpha, int screenW)
        {
            frameAlpha_ = alpha;
            screenW_ = screenW;
        }
        // A script has called ui.focus / ui.activate / input.block: it points at the menus itself, so the game leaves its own pointing (Menu Pointing) alone.
        bool uiUsed() const { return uiUsed_; }

        // What a mod keeps in the save (save.get / save.set). The game hands over the loaded slot's key/values (keys starting with
        // "mod.") when it starts, fires fireGameSave, then writes modSaveKv() into the slot.
        void loadModSave(const std::map<std::string, std::string> &kv)
        {
            modSave_.clear();
            for (const auto &[k, v] : kv)
                if (k.rfind("mod.", 0) == 0 && k.size() > 4)
                    modSave_[k.substr(4)] = v;
        }
        std::map<std::string, std::string> modSaveKv() const
        {
            std::map<std::string, std::string> out;
            for (const auto &[k, v] : modSave_)
                out["mod." + k] = v;
            return out;
        }
        // What the mods keep for the whole game (profile.get / profile.set), "mod.<mod>.<key>" like the save's keys; the game loads data/profile.txt
        // into it when it starts and writes it back when profileDirty() says a script changed it.
        void loadProfile(const std::map<std::string, std::string> &kv)
        {
            profile_.clear();
            for (const auto &[k, v] : kv)
                if (k.rfind("mod.", 0) == 0 && k.size() > 4)
                    profile_[k.substr(4)] = v;
            profileDirty_ = false;
        }
        std::map<std::string, std::string> profileKv() const
        {
            std::map<std::string, std::string> out;
            for (const auto &[k, v] : profile_)
                out["mod." + k] = v;
            return out;
        }
        bool profileDirty() const { return profileDirty_; }
        void profileSaved() { profileDirty_ = false; }
        const std::vector<std::string> &errors() const { return errors_; }

        // Once per game tick (30 Hz): scripts that called wait(n) count down and carry on.
        void tick()
        {
            std::vector<int> due;
            for (Routine &r : routines_)
                if (r.wait == Wait::Ticks && --r.ticks <= 0)
                    due.push_back(r.id);
            for (int id : due)
                if (Routine *r = routineById(id))
                {
                    r->wait = Wait::None;
                    resume(id, 0, nullptr);
                }
        }
        // The player answered a question a script asked (see ScriptApi::ask). Unknown or stale ids do nothing.
        void answerRoutine(int id, bool yes)
        {
            Routine *r = routineById(id);
            if (!r || r->wait != Wait::Asking)
                return;
            r->wait = Wait::None;
            lua_pushboolean(r->co, yes ? 1 : 0);
            resume(id, 1, nullptr);
        }
        // How many scripts are waiting for an answer or a timer (for tests and for the game to know it is not idle).
        size_t waiting() const { return routines_.size(); }

        // Runs mods/<id>/scripts/*.lua in name order. Top-level code only registers hooks. A `trusted` mod (manifest "trusted": true) runs in an environment that also has io, os,
        // debug, coroutine, load / loadfile / dofile / collectgarbage and a `require` for its own scripts folder: nothing is sandboxed, so it can do whatever the player's account can.
        void loadMod(const std::string &modId, const std::filesystem::path &dir, bool trusted = false)
        {
            namespace fs = std::filesystem;
            const fs::path sd = dir / "scripts";
            if (!L_ || !fs::exists(sd))
                return;
            std::vector<fs::path> files;
            for (const auto &f : fs::directory_iterator(sd))
                if (f.is_regular_file() && f.path().extension() == ".lua")
                    files.push_back(f.path());
            std::sort(files.begin(), files.end());
            curMod_ = modId;
            loadingScripts_ = true;
            const int env = trusted ? trustedEnvFor(dir) : LUA_NOREF;
            for (const fs::path &f : files)
            {
                if (luaL_loadfilex(L_, f.string().c_str(), "t") != LUA_OK) // "t" = text only, no bytecode
                {
                    fail(f.string());
                    continue;
                }
                if (env != LUA_NOREF) // the chunk's globals are the trusted environment
                {
                    lua_rawgeti(L_, LUA_REGISTRYINDEX, env);
                    lua_setupvalue(L_, -2, 1);
                }
                call(0, f.string());
            }
            loadingScripts_ = false;
            curMod_.clear();
        }

        // The environment of a trusted mod: its own table (so what it defines stays its own) over a shared one holding the unsandboxed libraries, over the sandbox's globals.
        int trustedEnvFor(const std::filesystem::path &dir)
        {
            if (trustedLibs_ == LUA_NOREF)
            {
                lua_rawgeti(L_, LUA_REGISTRYINDEX, trustedShared_); // load, loadfile, dofile, collectgarbage
                const std::pair<const char *, lua_CFunction> libs[] = {{LUA_IOLIBNAME, luaopen_io}, {LUA_OSLIBNAME, luaopen_os}, {LUA_DBLIBNAME, luaopen_debug}, {LUA_COLIBNAME, luaopen_coroutine}};
                for (const auto &[name, f] : libs)
                {
                    luaL_requiref(L_, name, f, 0); // (not made a global: the sandboxed mods do not see it)
                    lua_setfield(L_, -2, name);
                }
                lua_newtable(L_); // the sandbox's globals behind it
                lua_pushglobaltable(L_);
                lua_setfield(L_, -2, "__index");
                lua_setmetatable(L_, -2);
                trustedLibs_ = luaL_ref(L_, LUA_REGISTRYINDEX);
            }
            lua_newtable(L_); // this mod's
            lua_newtable(L_);
            lua_rawgeti(L_, LUA_REGISTRYINDEX, trustedLibs_);
            lua_setfield(L_, -2, "__index");
            lua_setmetatable(L_, -2);
            // require("name"): runs mods/<id>/scripts/name.lua (dots are folders) once, in the same environment, and returns what it returned
            lua_newtable(L_); // the loaded modules
            lua_pushvalue(L_, -2);                                   // env
            lua_pushstring(L_, (dir / "scripts").string().c_str());  // folder
            lua_pushcclosure(L_, l_trustedRequire, 3);               // upvalues: loaded, env, folder
            lua_setfield(L_, -2, "require");
            return luaL_ref(L_, LUA_REGISTRYINDEX); // (the loaded table is held by the closure)
        }
        static int l_trustedRequire(lua_State *L)
        {
            const std::string name = luaL_checkstring(L, 1);
            for (char c : name)
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-'))
                    return luaL_error(L, "require: a module name is letters, digits, _, - and dots");
            lua_pushvalue(L, 1);
            lua_gettable(L, lua_upvalueindex(1)); // loaded[name]
            if (!lua_isnil(L, -1))
                return 1;
            lua_pop(L, 1);
            std::string rel = name;
            for (char &c : rel)
                if (c == '.')
                    c = '/';
            if (rel.find("//") != std::string::npos || rel.front() == '/' || rel.back() == '/')
                return luaL_error(L, "require: bad module name '%s'", name.c_str());
            const std::filesystem::path file = std::filesystem::path(lua_tostring(L, lua_upvalueindex(3))) / (rel + ".lua");
            if (!std::filesystem::exists(file))
                return luaL_error(L, "require: no module '%s' (looked for %s)", name.c_str(), file.string().c_str());
            if (luaL_loadfilex(L, file.string().c_str(), "t") != LUA_OK)
                return lua_error(L);
            lua_pushvalue(L, lua_upvalueindex(2));
            lua_setupvalue(L, -2, 1);
            lua_pushvalue(L, 1);
            lua_call(L, 1, 1);
            if (lua_isnil(L, -1))
            {
                lua_pop(L, 1);
                lua_pushboolean(L, 1);
            }
            lua_pushvalue(L, 1);
            lua_pushvalue(L, -2);
            lua_settable(L, lua_upvalueindex(1)); // loaded[name] = result
            return 1;
        }

        // Every registered hook table and the functions it defines, for validating after all scripts have loaded.
        // (Not const: it walks the Lua tables.)
        std::vector<HookInfo> hooks()
        {
            std::vector<HookInfo> out;
            if (!L_)
                return out;
            const std::pair<char, std::map<std::string, Hook> *> tables[] = {{'N', &npcHooks_}, {'A', &areaHooks_}, {'I', &itemHooks_}, {'G', &gameHooks_}, {'S', &sceneHooks_}, {'Y', &systemHooks_}};
            for (const auto &[kind, table] : tables)
                for (const auto &[id, hook] : *table)
                {
                    HookInfo info;
                    info.kind = kind;
                    info.id = id.substr(0, id.find('')); // (a second mod's table for an id is kept under "<id><mod>")
                    info.mod = hook.mod;
                    info.where = hook.where;
                    const std::vector<std::string> names = hookNames(kind);
                    for (size_t i = 0; i < names.size(); ++i)
                        info.valid += (i ? ", " : "") + names[i];
                    lua_rawgeti(L_, LUA_REGISTRYINDEX, hook.ref);
                    lua_pushnil(L_);
                    while (lua_next(L_, -2)) // stack: table, key, value
                    {
                        if (lua_type(L_, -2) == LUA_TSTRING && lua_isfunction(L_, -1))
                        {
                            HookInfo::Fn fn;
                            fn.name = lua_tostring(L_, -2);
                            fn.known = std::find(names.begin(), names.end(), fn.name) != names.end();
                            lua_Debug ar;
                            lua_pushvalue(L_, -1);
                            lua_getinfo(L_, ">S", &ar); // works without the debug library; pops the copy
                            fn.where = std::string(ar.short_src) + ":" + std::to_string(ar.linedefined);
                            info.fns.push_back(std::move(fn));
                        }
                        lua_pop(L_, 1); // the value; the key stays for lua_next
                    }
                    lua_pop(L_, 1); // the hook table
                    std::sort(info.fns.begin(), info.fns.end(), [](const HookInfo::Fn &a, const HookInfo::Fn &b)
                              { return a.name < b.name; });
                    out.push_back(std::move(info));
                }
            return out;
        }

        // The stat names scripts may use (public API: renaming one is a game_api major bump).
        static const std::vector<std::string> &careStatNames()
        {
            static const std::vector<std::string> n{"hunger", "health", "happiness", "tiredness", "cleanliness"};
            return n;
        }
        static const std::vector<std::string> &personalityStatNames()
        {
            static const std::vector<std::string> n{"halos", "pitchforks", "stars", "lightbulbs"};
            return n;
        }

        // The illness ids scripts use. The position in the list IS the ROM's illness number (0..9), which is what the
        // ScriptApi callbacks carry; the names are public API (appending is a minor bump, renaming a major one).
        static const std::vector<std::string> &illnessNames()
        {
            static const std::vector<std::string> n{"dog_breath", "gone_bananas", "panda_pox", "cold",    "molting",
                                                    "brain_freeze", "cold_feet",  "brain_ache", "oogies", "cooties"};
            return n;
        }

        // The hook function names the game fires, per kind ('N' = Npc.hooks, 'A' = Area.hooks, 'I' = Item.hooks,
        // 'G' = Game.hooks).
        static std::vector<std::string> hookNames(char kind)
        {
            switch (kind)
            {
            case 'N':
                return {"onTalkStart", "onTalk", "onTick"};
            case 'I':
                return {"onItemUse"};
            case 'S':
                return {"onOpen", "onTick", "onDraw"};
            case 'Y':
                return {"before", "replace", "after"};
            case 'G':
                return {"onQuestComplete", "onEnterArea", "onLoad", "onSave", "onBeforeDig", "onAfterDig", "onBeforePickup", "onAfterPickup",
                        "onBeforeBuy", "onAfterBuy", "onBeforeExit", "onStatChange", "onBefriend", "onQuestAccept", "onQuestDecline", "onQuestFail", "onBeforeItemUse", "onSceneClose", "onMigrate", "onHud", "onTickStart", "onTickEnd", "onFineTick", "onPostWorld", "onPostDraw"};
            default:
                return {"onInteract", "onEnter", "onLeave", "onTick", "onFineTick", "onHud"};
            }
        }

        // For tests: run a snippet as if it were a mod script.
        bool runString(const std::string &modId, const std::string &code)
        {
            curMod_ = modId;
            bool ok = luaL_loadbufferx(L_, code.data(), code.size(), "=string", "t") == LUA_OK;
            if (!ok)
                fail("string");
            else
                ok = call(0, "string");
            curMod_.clear();
            return ok;
        }

        // Fires Npc.hooks(id).onTalk (the player pressed OK on the NPC's line). Returns true if a script ran.
        // The return value of the script function is ignored. A script that errors is switched off for the rest of
        // the session and the error is logged.
        bool fireNpcTalk(const std::string &npcId, int x, int y)
        {
            return runNpcHook(npcId, "onTalk", x, y, nullptr);
        }

        // Fires Npc.hooks(id).onTalkStart: the player pressed Z on the NPC, before anything else happens.
        // `return false` from the script sets suppress: the game then skips its default handling of this talk
        // (quest, hand-in, dialogue, befriending). Any other result, no hook, or a script error: the game carries on.
        HookResult fireNpcTalkStart(const std::string &npcId, int x, int y)
        {
            HookResult r;
            r.ran = runNpcHook(npcId, "onTalkStart", x, y, &r.suppress);
            return r;
        }

        // Fires Area.hooks(areaId).onInteract: the player pressed Z near an object in that area, before the game's
        // own handling (the object's interaction, its sign text). `return false` takes over: the default is skipped.
        // ctx.area = { id }, ctx.object = { id }, ctx.player. Any other result, no hook or an error: the game carries on.
        HookResult fireAreaInteract(const std::string &areaId, const std::string &objectId)
        {
            HookResult r;
            r.ran = runHook(areaHooks_, 'A', areaId, "onInteract", [&]
                            {
                                lua_newtable(L_); // ctx.area
                                lua_pushstring(L_, areaId.c_str());
                                lua_setfield(L_, -2, "id");
                                lua_setfield(L_, -2, "area");
                                lua_newtable(L_); // ctx.object
                                lua_pushstring(L_, objectId.c_str());
                                lua_setfield(L_, -2, "id");
                                lua_setfield(L_, -2, "object"); },
                            &r.suppress);
            return r;
        }

        // Fires Area.hooks(areaId).onEnter: the pet has arrived in the area (also when the game starts there). ctx.area = { id },
        // ctx.from = { id } (the area it came from; ctx.from.id is nil when the game just started). The result is ignored.
        // Also fires Game.hooks().onEnterArea for every area, with the same ctx. Returns true if any script ran.
        bool fireAreaEnter(const std::string &areaId, const std::string &fromId)
        {
            auto fill = [&]
            {
                pushIdRef("area", areaId);
                pushIdRef("from", fromId);
            };
            const bool a = runHook(areaHooks_, 'A', areaId, "onEnter", fill, nullptr);
            const bool g = runHook(gameHooks_, 'G', "", "onEnterArea", fill, nullptr);
            return a || g;
        }

        // ---- seams: Game.hooks() functions around things the engine does. "Before" ones run first and `return false` (or waiting) cancels the
        // action; "after" ones run once it has happened and tell the script how it went. Both get ctx.player and ctx.area = { id }. ----
        // onBeforeDig(ctx): the pet is about to dig (Z on bare ground). ctx.x, ctx.y = where. Cancelled: nothing is dug.
        HookResult fireBeforeDig(const std::string &areaId, int x, int y)
        {
            HookResult r;
            r.ran = runHook(gameHooks_, 'G', "", "onBeforeDig", [&] { seamArea(areaId); seamPos(x, y); }, &r.suppress);
            return r;
        }
        // onAfterDig(ctx): the dig is over. ctx.x, ctx.y; ctx.result = "item" (something turned up), "dud" (a spot with nothing) or "miss";
        // ctx.item = { id } for "item" (the item that is now lying there to pick up).
        bool fireAfterDig(const std::string &areaId, int x, int y, const char *result, const std::string &itemId)
        {
            return runHook(gameHooks_, 'G', "", "onAfterDig", [&]
                           {
                               seamArea(areaId);
                               seamPos(x, y);
                               lua_pushstring(L_, result);
                               lua_setfield(L_, -2, "result");
                               if (!itemId.empty())
                                   pushIdRef("item", itemId); },
                           nullptr);
        }
        // onBeforePickup(ctx): the pet pressed Z on something lying on the ground. ctx.item = { id }, ctx.x, ctx.y. Cancelled: it stays.
        HookResult fireBeforePickup(const std::string &areaId, const std::string &itemId, int x, int y)
        {
            HookResult r;
            r.ran = runHook(gameHooks_, 'G', "", "onBeforePickup", [&] { seamArea(areaId); seamPos(x, y); pushIdRef("item", itemId); }, &r.suppress);
            return r;
        }
        // onAfterPickup(ctx): the item went into the bag. ctx.item = { id }, ctx.x, ctx.y.
        bool fireAfterPickup(const std::string &areaId, const std::string &itemId, int x, int y)
        {
            return runHook(gameHooks_, 'G', "", "onAfterPickup", [&] { seamArea(areaId); seamPos(x, y); pushIdRef("item", itemId); }, nullptr);
        }
        // onBeforeBuy(ctx): the pet pressed Z on a shop item it could buy. ctx.item = { id }, ctx.price (each). Cancelled: nothing happens.
        HookResult fireBeforeBuy(const std::string &areaId, const std::string &itemId, int price)
        {
            HookResult r;
            r.ran = runHook(gameHooks_, 'G', "", "onBeforeBuy", [&] { seamArea(areaId); pushIdRef("item", itemId); lua_pushinteger(L_, price); lua_setfield(L_, -2, "price"); }, &r.suppress);
            return r;
        }
        // onAfterBuy(ctx): the purchase went through. ctx.item = { id }, ctx.price (each), ctx.quantity.
        bool fireAfterBuy(const std::string &areaId, const std::string &itemId, int price, int quantity)
        {
            return runHook(gameHooks_, 'G', "", "onAfterBuy", [&]
                           {
                               seamArea(areaId);
                               pushIdRef("item", itemId);
                               lua_pushinteger(L_, price);
                               lua_setfield(L_, -2, "price");
                               lua_pushinteger(L_, quantity);
                               lua_setfield(L_, -2, "quantity"); },
                           nullptr);
        }
        // onStatChange(ctx): money, a personality stat or a care stat is about to change. ctx.kind = "money" | "personality" | "care", ctx.stat =
        // the stat's name as in player.care / player.personality (nil for money and for a stat that has no name), ctx.delta = the change, ctx.value = what it is now. Return a number to change by that instead,
        // `false` to cancel the change; anything else leaves it. It cannot wait. Changes the hook makes itself (player.adjust...) are
        // not passed through it again. Returns the delta to apply.
        int fireStatChange(int kind, const std::string &name, int delta, int value)
        {
            if (inStat_ || !L_)
                return delta;
            haveNumber_ = false;
            bool cancel = false;
            inStat_ = true;
            const bool ran = runHook(gameHooks_, 'G', "", "onStatChange", [&]
                                     {
                                         lua_pushstring(L_, kind == 0 ? "care" : kind == 1 ? "personality" : "money");
                                         lua_setfield(L_, -2, "kind");
                                         if (!name.empty())
                                         {
                                             lua_pushstring(L_, name.c_str());
                                             lua_setfield(L_, -2, "stat");
                                         }
                                         lua_pushinteger(L_, delta);
                                         lua_setfield(L_, -2, "delta");
                                         lua_pushinteger(L_, value);
                                         lua_setfield(L_, -2, "value"); },
                                     &cancel);
            inStat_ = false;
            if (!ran)
                return delta;
            if (cancel)
                return 0;
            if (haveNumber_ && number_ == number_)
                return int(std::max(-1000000.0, std::min(1000000.0, std::floor(number_ + 0.5))));
            return delta;
        }
        // onBefriend(ctx): an NPC has just become the pet's friend (or greeted it again: ctx.again). ctx.npc = { id }. Result ignored.
        bool fireBefriend(const std::string &npcId, bool again)
        {
            return runHook(gameHooks_, 'G', "", "onBefriend", [&]
                           {
                               pushNpcRef("npc", npcId);
                               lua_pushboolean(L_, again);
                               lua_setfield(L_, -2, "again"); },
                           nullptr);
        }
        // onQuestAccept(ctx) / onQuestDecline(ctx): the player said yes / no to a quest. ctx.quest / giver / receiver as in onQuestComplete.
        bool fireQuestAnswer(bool accepted, const QuestCompleteInfo &q)
        {
            return runHook(gameHooks_, 'G', "", accepted ? "onQuestAccept" : "onQuestDecline", [&] { fillQuestCtx(q); }, nullptr);
        }

        // onQuestFail(ctx): a side quest ran out of its time_limit (it is idle again; nothing was paid). ctx.quest / giver / receiver as in onQuestComplete.
        void fireQuestFail(const QuestCompleteInfo &q)
        {
            runHook(gameHooks_, 'G', "", "onQuestFail", [&] { fillQuestCtx(q); }, nullptr);
        }

        // Whether any mod hooks the system (a call site that is costly to describe can skip it when nobody does).
        bool hasSystem(const std::string &name) const
        {
            if (!L_)
                return false;
            const std::string prefix = name + '\x1e';
            const auto it = systemHooks_.lower_bound(prefix);
            return systemHooks_.count(name) || (it != systemHooks_.end() && it->first.compare(0, prefix.size(), prefix) == 0);
        }

        // The portrait (an npc id) the say() / ask() that is being handled asked for, or "". The host's say / ask callback takes it (and clears it).
        std::string takeSayPortrait()
        {
            std::string s = std::move(sayPortrait_);
            sayPortrait_.clear();
            return s;
        }
        // The speaker (an npc id whose name starts the box) the say() / ask() being handled asked for, or "".
        std::string takeSaySpeaker()
        {
            std::string s = std::move(saySpeaker_);
            saySpeaker_.clear();
            return s;
        }
        // Runs an engine system (see systems.hpp). `ctx` carries the values in and out; `defaultFn` is the engine's own version, called here when no mod replaces it. Returns
        // true if the default ran. With no mod hooking `name` it just runs the default.
        template <class Default>
        bool system(const std::string &name, SystemCtx &ctx, Default &&defaultFn)
        {
            if (!hasSystem(name))
            {
                defaultFn();
                return true;
            }
            lua_newtable(L_);
            for (const SystemCtx::Value &v : ctx.values)
            {
                if (v.isString)
                    lua_pushstring(L_, v.str.c_str());
                else if (v.num == std::floor(v.num) && std::fabs(v.num) < 1e15)
                    lua_pushinteger(L_, lua_Integer(v.num)); // a whole number is an integer in Lua ("7", not "7.0")
                else
                    lua_pushnumber(L_, v.num);
                lua_setfield(L_, -2, v.name.c_str());
            }
            const int ref = luaL_ref(L_, LUA_REGISTRYINDEX);
            const auto stage = [&](const char *which, bool *cancel, bool firstOnly)
            {
                sharedCtx_ = ref;
                const bool ran = runHook(systemHooks_, 'Y', name, which, [] {}, cancel, false, firstOnly);
                sharedCtx_ = LUA_NOREF;
                lua_rawgeti(L_, LUA_REGISTRYINDEX, ref); // the engine reads back what the hooks left in ctx
                for (SystemCtx::Value &v : ctx.values)
                {
                    lua_getfield(L_, -1, v.name.c_str());
                    if (v.isString && lua_type(L_, -1) == LUA_TSTRING)
                        v.str = lua_tostring(L_, -1);
                    else if (!v.isString && lua_isnumber(L_, -1))
                        v.num = lua_tonumber(L_, -1);
                    lua_pop(L_, 1);
                }
                lua_pop(L_, 1);
                return ran;
            };
            bool cancelled = false, ranDefault = false;
            stage("before", &cancelled, false);
            if (!cancelled)
            {
                if (!stage("replace", nullptr, true))
                {
                    defaultFn();
                    ranDefault = true;
                    lua_rawgeti(L_, LUA_REGISTRYINDEX, ref); // what the default left in ctx is what `after` sees
                    for (const SystemCtx::Value &v : ctx.values)
                    {
                        if (v.isString)
                            lua_pushstring(L_, v.str.c_str());
                        else if (v.num == std::floor(v.num) && std::fabs(v.num) < 1e15)
                            lua_pushinteger(L_, lua_Integer(v.num));
                        else
                            lua_pushnumber(L_, v.num);
                        lua_setfield(L_, -2, v.name.c_str());
                    }
                    lua_pop(L_, 1);
                }
                stage("after", nullptr, false);
            }
            luaL_unref(L_, LUA_REGISTRYINDEX, ref);
            return ranDefault;
        }

        // onBeforeItemUse(ctx): the player chose "use" on ANY item, before the item's own Item.hooks(id).onItemUse and the game's handling.
        // ctx.item = { id }. `return false` takes the use over (nothing is eaten or consumed unless the script does it); the item's own hook then
        // does not run.
        HookResult fireBeforeItemUse(const std::string &itemId)
        {
            HookResult r;
            r.ran = runHook(gameHooks_, 'G', "", "onBeforeItemUse", [&] { pushIdRef("item", itemId); }, &r.suppress);
            return r;
        }
        // onBeforeExit(ctx): the pet is about to go through a door. ctx.area = { id } (where it is), ctx.to = { id }, ctx.exit = { id }.
        // Cancelled: the door stays shut (a door the pet walks into asks again only after it has stepped away). Say something with say().
        HookResult fireBeforeExit(const std::string &fromId, const std::string &toId, const std::string &exitId)
        {
            HookResult r;
            r.ran = runHook(gameHooks_, 'G', "", "onBeforeExit", [&] { seamArea(fromId); pushIdRef("to", toId); pushIdRef("exit", exitId); }, &r.suppress);
            return r;
        }

        // ---- scenes: screens a mod draws itself (Scene.hooks(id): onOpen, onTick, onDraw; scene.open / close from any script) ----
        // The game asks for a request every tick the world runs: takeSceneOpen hands over the id of a scene a script asked to open (once),
        // beginScene opens it (while the screen is black), tickScene / drawScene run it, sceneCloseRequested says a script closed it (or it
        // failed) and endScene closes it. All of it is a no-op while no scene is open.
        bool takeSceneOpen(std::string &id)
        {
            if (sceneOpen_ || pendingOpen_.empty())
                return false;
            id = pendingOpen_;
            pendingOpen_.clear();
            return true;
        }
        // The game's own way to ask for a scene (an object whose action is "scene"): false if no script defined it, or one is open / requested.
        bool openScene(const std::string &id)
        {
            if (!sceneHooks_.count(id) || sceneOpen_ || !pendingOpen_.empty())
                return false;
            pendingOpen_ = id;
            argKind_ = 0;
            return true;
        }
        bool sceneKnown(const std::string &id) const { return sceneHooks_.count(id) != 0; }
        bool sceneOpen() const { return sceneOpen_; }
        bool sceneCloseRequested() const { return sceneOpen_ && closeRequested_; }
        void beginScene(const std::string &id)
        {
            sceneOpen_ = true;
            sceneId_ = id;
            sceneTicks_ = 0;
            sceneRate_ = 30;
            closeRequested_ = false;
            sceneCmds_.clear();
            runHook(sceneHooks_, 'S', id, "onOpen", [&] { pushSceneArg(); }, nullptr);
            checkSceneFailed("onOpen");
        }
        // One step of the open scene: its onTick runs sceneRate_ / 30 times (scene.setRate), each with ctx.dt = 1 / rate. The keys and mouse buttons that went down this step
        // are seen by the first of them only; what is held (and the cursor) by all.
        bool tickScene(const SceneInput &in)
        {
            const int n = std::clamp(sceneRate_ / 30, 1, 8);
            if (n == 1)
                return tickSceneOnce(in, 1.0 / 30.0);
            const MouseState mouseNow = mouse_;
            bool ran = false;
            for (int k = 0; k < n && sceneOpen_ && !closeRequested_; ++k)
            {
                SceneInput s = in;
                if (k > 0)
                {
                    s.z = s.x = s.left = s.right = s.up = s.down = false;
                    mouse_.pressedLeft = mouse_.pressedRight = mouse_.pressedMiddle = false;
                    mouse_.wheel = 0;
                }
                ran = tickSceneOnce(s, 1.0 / (30.0 * n));
            }
            mouse_ = mouseNow;
            return ran;
        }
        bool tickSceneOnce(const SceneInput &in, double dt)
        {
            if (!sceneOpen_ || closeRequested_)
                return false;
            ++sceneTicks_;
            if (routineActive(hookKey('S', sceneId_, "onTick"))) // the last onTick is still waiting: no pile-up
                return false;
            const bool ran = runHook(sceneHooks_, 'S', sceneId_, "onTick", [&]
                                     {
                                         lua_newtable(L_); // ctx.input
                                         const std::pair<const char *, bool> keys[] = {{"z", in.z}, {"x", in.x}, {"left", in.left}, {"right", in.right}, {"up", in.up}, {"down", in.down}};
                                         for (const auto &[k, v] : keys)
                                         {
                                             lua_pushboolean(L_, v);
                                             lua_setfield(L_, -2, k);
                                         }
                                         lua_setfield(L_, -2, "input");
                                         lua_newtable(L_); // ctx.held: the same keys, true while they are held down (for steering)
                                         const std::pair<const char *, bool> held[] = {{"z", in.heldZ}, {"x", in.heldX}, {"left", in.heldLeft}, {"right", in.heldRight}, {"up", in.heldUp}, {"down", in.heldDown}};
                                         for (const auto &[k, v] : held)
                                         {
                                             lua_pushboolean(L_, v);
                                             lua_setfield(L_, -2, k);
                                         }
                                         lua_setfield(L_, -2, "held");
                                         pushMouseTable(L_);
                                         lua_setfield(L_, -2, "mouse");
                                         lua_pushinteger(L_, sceneTicks_);
                                         lua_setfield(L_, -2, "tick");
                                         lua_pushnumber(L_, dt);
                                         lua_setfield(L_, -2, "dt"); },
                                     nullptr);
            checkSceneFailed("onTick");
            return ran;
        }
        // Runs onDraw and returns what it drew (empty if there is no onDraw, or it failed: a failed scene closes itself).
        const std::vector<DrawCmd> &drawScene()
        {
            sceneCmds_.clear();
            if (!sceneOpen_ || closeRequested_)
                return sceneCmds_;
            drawing_ = true;
            runHook(sceneHooks_, 'S', sceneId_, "onDraw", [&]
                    {
                        const std::pair<const char *, lua_CFunction> fns[] = {{"clear", l_gClear}, {"rect", l_gRect}, {"sprite", l_gSprite}, {"text", l_gText}, {"num", l_gNum}, {"line", l_gLine}, {"circle", l_gCircle}, {"poly", l_gPoly}, {"mesh", l_gMesh}, {"canvas", l_gCanvas}, {"blit", l_gBlit}, {"shader", l_gShader}, {"keep", l_gKeep}};
                        for (const auto &[name, f] : fns)
                        {
                            lua_pushlightuserdata(L_, this);
                            lua_pushcclosure(L_, f, 1);
                            lua_setfield(L_, -2, name);
                        }
                        pushFrameFields(L_); },
                    nullptr);
            drawing_ = false;
            checkSceneFailed("onDraw");
            return sceneCmds_;
        }
        // The HUD a mod draws over the walking world: Game.hooks().onHud(g) and Area.hooks(areaId).onHud(g), every frame, with the same drawing calls as a scene
        // (g.rect / sprite / text / num; not g.clear). The list is what they drew, in order (the area's after the game's).
        const std::vector<DrawCmd> &drawHud(const std::string &areaId)
        {
            sceneCmds_.clear();
            if (!L_ || (gameHooks_.find("") == gameHooks_.end() && areaHooks_.find(areaId) == areaHooks_.end()))
                return sceneCmds_;
            auto fns = [&]
            {
                const std::pair<const char *, lua_CFunction> list[] = {{"clear", l_gClear}, {"rect", l_gRect}, {"sprite", l_gSprite}, {"text", l_gText}, {"num", l_gNum}, {"line", l_gLine}, {"circle", l_gCircle}, {"poly", l_gPoly}, {"mesh", l_gMesh}, {"canvas", l_gCanvas}, {"blit", l_gBlit}, {"shader", l_gShader}, {"keep", l_gKeep}};
                for (const auto &[name, f] : list)
                {
                    lua_pushlightuserdata(L_, this);
                    lua_pushcclosure(L_, f, 1);
                    lua_setfield(L_, -2, name);
                }
                pushFrameFields(L_);
            };
            drawing_ = hud_ = true;
            runHook(gameHooks_, 'G', "", "onHud", fns, nullptr);
            runHook(areaHooks_, 'A', areaId, "onHud", fns, nullptr);
            drawing_ = hud_ = false;
            return sceneCmds_;
        }
        // The last thing drawn each frame: Game.hooks().onPostDraw(g), over everything (world, menus, dialogue, scenes). Same drawing calls as onHud, and g.rect's blend modes make
        // tints, darkening, vignettes and scanlines. g.w / g.h are the whole screen's size: 320 x 240, or 426 x 240 in 16:9 (the filter covers the side bands too).
        // Game.hooks().onPostWorld(g): right after the world is drawn (zoomed / turned too) and before the screens, dialogue and HUD: what g.shader does here affects the world only, and a
        // g.keep("world") here saves the picture for later (a shader in onPostDraw can then tell the screens from the world).
        const std::vector<DrawCmd> &drawPostWorld(int screenW = 320) { return drawPost(screenW, "onPostWorld"); }
        const std::vector<DrawCmd> &drawPost(int screenW = 320, const char *hook = "onPostDraw")
        {
            sceneCmds_.clear();
            if (!L_ || gameHooks_.empty())
                return sceneCmds_;
            auto fns = [&]
            {
                const std::pair<const char *, lua_CFunction> list[] = {{"rect", l_gRect}, {"sprite", l_gSprite}, {"text", l_gText}, {"num", l_gNum}, {"line", l_gLine}, {"circle", l_gCircle}, {"poly", l_gPoly}, {"mesh", l_gMesh}, {"canvas", l_gCanvas}, {"blit", l_gBlit}, {"shader", l_gShader}, {"keep", l_gKeep}};
                for (const auto &[name, f] : list)
                {
                    lua_pushlightuserdata(L_, this);
                    lua_pushcclosure(L_, f, 1);
                    lua_setfield(L_, -2, name);
                }
                lua_pushinteger(L_, screenW);
                lua_setfield(L_, -2, "w");
                lua_pushinteger(L_, 240);
                lua_setfield(L_, -2, "h");
                pushFrameFields(L_);
            };
            drawing_ = hud_ = true;
            runHook(gameHooks_, 'G', "", hook, fns, nullptr);
            drawing_ = hud_ = false;
            return sceneCmds_;
        }
        // Closes the scene and fires Game.hooks().onSceneClose (ctx.scene = { id }, ctx.result = what scene.close was given).
        void endScene()
        {
            if (!sceneOpen_)
                return;
            const std::string id = sceneId_;
            runHook(gameHooks_, 'G', "", "onSceneClose", [&]
                    {
                        pushIdRef("scene", id);
                        switch (resultKind_)
                        {
                        case 1:
                            pushNumber(resultNum_);
                            lua_setfield(L_, -2, "result");
                            break;
                        case 2:
                            lua_pushlstring(L_, resultStr_.data(), resultStr_.size());
                            lua_setfield(L_, -2, "result");
                            break;
                        case 3:
                            lua_pushboolean(L_, resultNum_ != 0);
                            lua_setfield(L_, -2, "result");
                            break;
                        default:
                            break;
                        } },
                    nullptr);
            sceneOpen_ = false;
            sceneId_.clear();
            closeRequested_ = false;
            sceneCmds_.clear();
            resultKind_ = 0;
        }

        // Fires Game.hooks().onLoad: a game has just started from a slot (a new one or a loaded one) and the mod's save values are
        // back (save.get works). This is where a mod puts its engine.set calls back. The result is ignored.
        bool fireGameLoad()
        {
            return runHook(gameHooks_, 'G', "", "onLoad", [] {}, nullptr);
        }

        // Brings what each mod keeps in the save up to date: `versions` is the data_version of each loaded mod. A save made with an older one (or one with values and no version: 1) runs that mod's
        // Game.hooks():onMigrate(ctx) once (ctx.from, ctx.to; save.get / save.set work), then the save is stamped with the new version. A save from a newer one is left alone and reported.
        void migrateModData(const std::map<std::string, int> &versions)
        {
            for (const auto &[id, to] : versions)
            {
                const std::string prefix = id + ".", key = id + ".__data_version";
                const auto first = modSave_.lower_bound(prefix);
                const bool has = first != modSave_.end() && first->first.compare(0, prefix.size(), prefix) == 0;
                if (to == 1 && !modSave_.count(key))
                    continue; // a mod that never raised its data_version keeps no stamp
                int from = has ? 1 : to;
                if (auto it = modSave_.find(key); it != modSave_.end() && it->second.size() > 1 && it->second[0] == 'i')
                    from = std::atoi(it->second.c_str() + 1);
                if (from > to)
                {
                    errors_.push_back("[" + id + "] its saved data is version " + std::to_string(from) + ", newer than this mod's data_version " + std::to_string(to));
                    continue;
                }
                if (from < to)
                    for (const auto &[mapKey, hk] : std::map<std::string, Hook>(gameHooks_))
                        if (hk.mod == id)
                            runHookOne(gameHooks_, mapKey, 'G', "", "onMigrate", [&]
                                       {
                                           lua_pushinteger(L_, from);
                                           lua_setfield(L_, -2, "from");
                                           lua_pushinteger(L_, to);
                                           lua_setfield(L_, -2, "to"); },
                                       nullptr, false);
                modSave_[key] = "i" + std::to_string(to);
            }
        }

        // Fires Game.hooks().onSave: the slot is about to be written. save.set calls made here are written with it. Result ignored.
        bool fireGameSave()
        {
            return runHook(gameHooks_, 'G', "", "onSave", [] {}, nullptr);
        }

        // Fires Area.hooks(areaId).onLeave: the pet is going to another area. ctx.area = { id } (the one it leaves), ctx.to = { id }.
        // The result is ignored; the area has not changed yet when this runs.
        bool fireAreaLeave(const std::string &areaId, const std::string &toId)
        {
            return runHook(areaHooks_, 'A', areaId, "onLeave", [&]
                           {
                               pushIdRef("area", areaId);
                               pushIdRef("to", toId); },
                           nullptr);
        }

        // Fires Npc.hooks(npcId).onTick once per game tick while the NPC is in the area the pet is in and the world is running. ctx.npc = { id, x, y, facing,
        // walking, scripted }, ctx.tick as for an area. The script drives the NPC with npc.walkTo / face / play / stop / release (and reads the pet with player.pos).
        // If the last onTick is still waiting (wait / ask) no new one starts. True if a script ran.
        bool fireNpcTick(const std::string &npcId, int x, int y, int facing, bool walking, bool scripted, long tick)
        {
            if (npcHooks_.find(npcId) == npcHooks_.end())
                return false;
            return runHook(npcHooks_, 'N', npcId, "onTick", [&]
                           {
                               lua_newtable(L_);
                               lua_pushstring(L_, npcId.c_str());
                               lua_setfield(L_, -2, "id");
                               lua_pushinteger(L_, x);
                               lua_setfield(L_, -2, "x");
                               lua_pushinteger(L_, y);
                               lua_setfield(L_, -2, "y");
                               static const char *const names[] = {"left", "right", "up", "down"};
                               lua_pushstring(L_, names[facing >= 0 && facing < 4 ? facing : 3]);
                               lua_setfield(L_, -2, "facing");
                               lua_pushboolean(L_, walking);
                               lua_setfield(L_, -2, "walking");
                               lua_pushboolean(L_, scripted);
                               lua_setfield(L_, -2, "scripted");
                               lua_setfield(L_, -2, "npc");
                               lua_pushnumber(L_, 1.0 / 30.0);
                               lua_setfield(L_, -2, "dt");
                               lua_pushinteger(L_, tick);
                               lua_setfield(L_, -2, "tick"); },
                           nullptr, true);
        }
        // Fires Area.hooks(areaId).onTick once per game tick (30 a second) while the pet is in that area and the world is running.
        // ctx.area = { id }, ctx.dt = seconds per tick (1/30), ctx.tick = ticks since the game started (30 a second, counting
        // the ones skipped while a menu or dialogue was open). If the previous onTick is still
        // waiting (it called wait or ask) no new one starts, so a slow script cannot pile up. Returns true if a script ran.
        bool fireAreaTick(const std::string &areaId, long tick, const SceneInput &in = SceneInput())
        {
            if (areaHooks_.find(areaId) == areaHooks_.end())
                return false;
            return runHook(areaHooks_, 'A', areaId, "onTick", [&]
                           {
                               pushIdRef("area", areaId);
                               lua_pushnumber(L_, 1.0 / 30.0);
                               lua_setfield(L_, -2, "dt");
                               lua_pushinteger(L_, tick);
                               lua_setfield(L_, -2, "tick");
                               pushKeys(in); },
                           nullptr, true);
        }
        // The game-wide tick (Game.hooks): onTickStart runs first in every simulation step (30 a second), whatever is open; onTickEnd runs last (also when the step stopped early,
        // for a menu or a screen change). In between: the pet's input and movement, the NPCs, the world, and Area.hooks(id).onTick. Then the frame is drawn (scene onDraw, onHud).
        // ctx = { tick (counts every step since the game started), dt = 1/30, area = { id }, pet = { x, y }, state = { dialogue, menu, room, encounter, scene } (what is open: true
        // means the world is not running), input / held (the keys; at the start they are the previous step's) }.
        struct TickInfo
        {
            long tick = 0;
            std::string area;
            int petX = 0, petY = 0;
            bool dialogue = false, menu = false, room = false, encounter = false, scene = false;
            SceneInput keys;
        };
        void fireGameTick(bool end, const TickInfo &t)
        {
            if (gameHooks_.empty() && !L_)
                return;
            runHook(gameHooks_, 'G', "", end ? "onTickEnd" : "onTickStart", [&]
                    {
                        lua_pushnumber(L_, 1.0 / 30.0);
                        lua_setfield(L_, -2, "dt");
                        lua_pushinteger(L_, t.tick);
                        lua_setfield(L_, -2, "tick");
                        pushIdRef("area", t.area);
                        lua_newtable(L_);
                        lua_pushinteger(L_, t.petX);
                        lua_setfield(L_, -2, "x");
                        lua_pushinteger(L_, t.petY);
                        lua_setfield(L_, -2, "y");
                        lua_setfield(L_, -2, "pet");
                        lua_newtable(L_);
                        const std::pair<const char *, bool> st[] = {{"dialogue", t.dialogue}, {"menu", t.menu}, {"room", t.room}, {"encounter", t.encounter}, {"scene", t.scene}};
                        for (const auto &[k, v] : st)
                        {
                            lua_pushboolean(L_, v);
                            lua_setfield(L_, -2, k);
                        }
                        lua_setfield(L_, -2, "state");
                        pushKeys(t.keys); },
                    nullptr, true);
        }
        // The mod tick rate: the player's cap (Settings, 30..240) and what the mods asked for with world.setRate. Each step runs Game.hooks onFineTick and Area.hooks(id).onFineTick
        // n = rate / 30 times, ctx.dt = 1 / rate, ctx.sub = 1..n, ctx.n; what went down this step (input, mouse.pressed) is seen by sub 1 only. player.posF() inside them is the pet
        // moved smoothly from where it was to where it is. Called at the end of a step that ran the world.
        // ---- the scripted camera (camera.focus / follow / zoom / release) ----
        // A shot is a centre (x, y) and a zoom; it moves toward its target over a number of steps. cameraStep runs once per game step; cameraView gives the picture at a
        // frame between the last two steps (alpha 0..1), so a pan glides. Off (cameraActive false) the camera is the game's own.
        struct CamView
        {
            double x = 0, y = 0, zoom = 1;
        };
        bool cameraActive() const { return cam_.active; }
        CamView cameraView(double alpha) const
        {
            return {cam_.px + (cam_.x - cam_.px) * alpha, cam_.py + (cam_.y - cam_.py) * alpha, cam_.pz + (cam_.z - cam_.pz) * alpha};
        }
        void cameraReset() { cam_ = Cam{}; }
        void cameraStep()
        {
            if (!cam_.active)
                return;
            cam_.px = cam_.x;
            cam_.py = cam_.y;
            cam_.pz = cam_.z;
            int fx = 0, fy = 0, ff = 0;
            bool fw = false, fs = false;
            if (cam_.releasing && api_.getPetPos)
            {
                int px = 0, py = 0;
                if (api_.getPetPos(px, py))
                {
                    cam_.tx = px;
                    cam_.ty = py - 40; // about where the game's own camera holds the pet
                }
            }
            else if (!cam_.follow.empty() && api_.npcInfo && api_.npcInfo(cam_.follow, fx, fy, ff, fw, fs))
            {
                cam_.tx = fx;
                cam_.ty = fy - 30;
            }
            if (cam_.left > 0)
            {
                const double k = 1.0 / cam_.left;
                cam_.x += (cam_.tx - cam_.x) * k;
                cam_.y += (cam_.ty - cam_.y) * k;
                cam_.z += (cam_.tz - cam_.z) * k;
                --cam_.left;
            }
            else
            {
                cam_.x = cam_.tx;
                cam_.y = cam_.ty;
                cam_.z = cam_.tz;
            }
            if (cam_.releasing && cam_.left == 0)
                cam_.active = false;
        }
        void setFineCap(int hz) { fineCap_ = std::clamp(int(std::lround(hz / 30.0)), 1, 8) * 30; }
        int fineRate() const
        {
            int want = 30;
            for (const auto &[m, r] : fineAsk_)
                want = std::max(want, r);
            return std::min(want, fineCap_);
        }
        void fireFineTicks(const TickInfo &t, double prevX, double prevY)
        {
            if (!L_)
                return;
            const int rate = fineRate(), n = rate / 30;
            const MouseState mouseNow = mouse_;
            for (int k = 1; k <= n; ++k)
            {
                petF_[0] = prevX + (double(t.petX) - prevX) * k / n;
                petF_[1] = prevY + (double(t.petY) - prevY) * k / n;
                havePetF_ = true;
                SceneInput s = t.keys;
                if (k > 1)
                {
                    s.z = s.x = s.left = s.right = s.up = s.down = false;
                    mouse_.pressedLeft = mouse_.pressedRight = mouse_.pressedMiddle = false;
                    mouse_.wheel = 0;
                }
                auto fill = [&]
                {
                    lua_pushnumber(L_, 1.0 / rate);
                    lua_setfield(L_, -2, "dt");
                    lua_pushinteger(L_, t.tick * n + k);
                    lua_setfield(L_, -2, "tick");
                    lua_pushinteger(L_, k);
                    lua_setfield(L_, -2, "sub");
                    lua_pushinteger(L_, n);
                    lua_setfield(L_, -2, "n");
                    lua_pushinteger(L_, rate);
                    lua_setfield(L_, -2, "rate");
                    pushIdRef("area", t.area);
                    lua_newtable(L_);
                    lua_pushnumber(L_, petF_[0]);
                    lua_setfield(L_, -2, "x");
                    lua_pushnumber(L_, petF_[1]);
                    lua_setfield(L_, -2, "y");
                    lua_setfield(L_, -2, "pet");
                    lua_newtable(L_);
                    const std::pair<const char *, bool> st[] = {{"dialogue", t.dialogue}, {"menu", t.menu}, {"room", t.room}, {"encounter", t.encounter}, {"scene", t.scene}};
                    for (const auto &[kk, v] : st)
                    {
                        lua_pushboolean(L_, v);
                        lua_setfield(L_, -2, kk);
                    }
                    lua_setfield(L_, -2, "state");
                    pushKeys(s);
                    pushMouseTable(L_);
                    lua_setfield(L_, -2, "mouse");
                };
                runHook(gameHooks_, 'G', "", "onFineTick", fill, nullptr, true);
                if (areaHooks_.find(t.area) != areaHooks_.end())
                    runHook(areaHooks_, 'A', t.area, "onFineTick", fill, nullptr, true);
            }
            havePetF_ = false;
            mouse_ = mouseNow;
        }
        // ctx.input (pressed this tick) and ctx.held (down now), the same keys a scene gets
        void pushKeys(const SceneInput &in)
        {
            lua_newtable(L_);
            const std::pair<const char *, bool> keys[] = {{"z", in.z}, {"x", in.x}, {"left", in.left}, {"right", in.right}, {"up", in.up}, {"down", in.down}};
            for (const auto &[k, v] : keys)
            {
                lua_pushboolean(L_, v);
                lua_setfield(L_, -2, k);
            }
            lua_setfield(L_, -2, "input");
            lua_newtable(L_);
            const std::pair<const char *, bool> held[] = {{"z", in.heldZ}, {"x", in.heldX}, {"left", in.heldLeft}, {"right", in.heldRight}, {"up", in.heldUp}, {"down", in.heldDown}};
            for (const auto &[k, v] : held)
            {
                lua_pushboolean(L_, v);
                lua_setfield(L_, -2, k);
            }
            lua_setfield(L_, -2, "held");
            pushMouseTable(L_);
            lua_setfield(L_, -2, "mouse");
        }
        MouseState mouse_;
        UiHooks ui_;
        bool uiUsed_ = false;
        // the table input.mouse() returns and the tick hooks get as ctx.mouse
        void pushMouseTable(lua_State *L) const
        {
            lua_newtable(L);
            lua_pushboolean(L, mouse_.inside);
            lua_setfield(L, -2, "inside");
            lua_pushnumber(L, mouse_.x);
            lua_setfield(L, -2, "x");
            lua_pushnumber(L, mouse_.y);
            lua_setfield(L, -2, "y");
            lua_pushboolean(L, mouse_.left);
            lua_setfield(L, -2, "left");
            lua_pushboolean(L, mouse_.right);
            lua_setfield(L, -2, "right");
            lua_pushboolean(L, mouse_.middle);
            lua_setfield(L, -2, "middle");
            lua_newtable(L);
            lua_pushboolean(L, mouse_.pressedLeft);
            lua_setfield(L, -2, "left");
            lua_pushboolean(L, mouse_.pressedRight);
            lua_setfield(L, -2, "right");
            lua_pushboolean(L, mouse_.pressedMiddle);
            lua_setfield(L, -2, "middle");
            lua_setfield(L, -2, "pressed");
            lua_pushinteger(L, mouse_.wheel);
            lua_setfield(L, -2, "wheel");
        }
        // ui.targets() -> nil, or { kind, selected, items }: what the game is showing that can be pointed at, as of now. kind is "bar" (the menu bar's buttons), "items" (the cells of the
        // item screen that hold an item), "tabs" (its category tabs, while the list is open) or "dialogue" (the Yes / No buttons, the OK button of a box, or the whole screen for a box
        // that has no button). items is a list of { x, y, w, h } in the picture's pixels (the same as input.mouse()), selected is the 1-based number of the highlighted one (0 for none).
        static int l_uiTargets(lua_State *L)
        {
            ScriptHost &h = self(L);
            const UiScreen s = h.ui_.screen ? h.ui_.screen() : UiScreen();
            if (!s.any())
            {
                lua_pushnil(L);
                return 1;
            }
            lua_newtable(L);
            lua_pushstring(L, s.kind.c_str());
            lua_setfield(L, -2, "kind");
            lua_pushinteger(L, s.selected + 1);
            lua_setfield(L, -2, "selected");
            lua_newtable(L);
            for (size_t i = 0; i < s.items.size(); ++i)
            {
                lua_newtable(L);
                const std::pair<const char *, int> f[] = {{"x", s.items[i].x}, {"y", s.items[i].y}, {"w", s.items[i].w}, {"h", s.items[i].h}};
                for (const auto &[k, v] : f)
                {
                    lua_pushinteger(L, v);
                    lua_setfield(L, -2, k);
                }
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            lua_setfield(L, -2, "items");
            return 1;
        }
        // ui.focus(i) -> true if it moved the highlight to item i (1-based) of ui.targets(); false if there is no such item or nothing to point at. It makes no sound.
        static int l_uiFocus(lua_State *L)
        {
            ScriptHost &h = self(L);
            h.uiUsed_ = true;
            const int i = int(luaL_checkinteger(L, 1)) - 1;
            lua_pushboolean(L, h.ui_.focus && i >= 0 && h.ui_.focus(i));
            return 1;
        }
        // ui.activate(): presses Select on the highlighted item, as if the player had (the next step sees the press, the one after the release). Only the game's own screens react: a
        // script's own scene has to read the mouse itself.
        static int l_uiActivate(lua_State *L)
        {
            ScriptHost &h = self(L);
            h.uiUsed_ = true;
            if (h.ui_.activate)
                h.ui_.activate();
            return 0;
        }
        // input.block(action): for this one step the mouse does not give the action "select", "cancel" or "menu" (the keyboard and controller still do). A mod that handles a click
        // itself (ui.activate()) calls it in a tick hook so the game's own click-is-Select does not press as well. Returns false for any other name.
        static int l_inputBlock(lua_State *L)
        {
            ScriptHost &h = self(L);
            h.uiUsed_ = true;
            lua_pushboolean(L, h.ui_.block && h.ui_.block(luaL_checkstring(L, 1)));
            return 1;
        }
        // input.mouse() -> { x, y, inside, left, right, middle, pressed = { left, right, middle }, wheel }: the mouse as of the latest step. x and y are in the picture's pixels (0..320
        // across, 0..240 down); inside says the cursor is over the picture (outside it, x and y go past those ends). left / right / middle are true while the button is held; pressed.*
        // is true in the one step the button went down; wheel is the notches since the last step (up is positive). It works whatever the Mouse option says: that option is
        // only whether the mouse also plays the game (walks the pet, picks menu entries).
        static int l_inputMouse(lua_State *L)
        {
            self(L).pushMouseTable(L);
            return 1;
        }

        // Fires Item.hooks(itemId).onItemUse: the player chose "use" on the item in the menu, before the game's own
        // handling (eating, medicine, consuming it). `return false` takes over: the default is skipped entirely, so the
        // script decides whether the item is used up (player.take). ctx.item = { id }, ctx.player. Any other result, no
        // hook or an error: the game carries on.
        HookResult fireItemUse(const std::string &itemId)
        {
            HookResult r;
            r.ran = runHook(itemHooks_, 'I', itemId, "onItemUse", [&]
                            {
                                lua_newtable(L_); // ctx.item
                                lua_pushstring(L_, itemId.c_str());
                                lua_setfield(L_, -2, "id");
                                lua_setfield(L_, -2, "item"); },
                            &r.suppress);
            return r;
        }

        // Fires Game.hooks().onQuestComplete: the receiver took a quest's hand-in (the objectives are already removed),
        // before the completion dialogue. Global: it fires for table quests and generated ones alike (ctx.quest.id is
        // nil for a generated one). `return false` skips the quest's built-in bonus rewards (the thank-you text and the
        // next quest still follow). ctx.quest = { id, number, generic, type }, ctx.giver = { id }, ctx.receiver = { id },
        // ctx.player.
        void fillQuestCtx(const QuestCompleteInfo &q)
        {
            lua_newtable(L_); // ctx.quest
            if (!q.questId.empty())
            {
                lua_pushstring(L_, q.questId.c_str());
                lua_setfield(L_, -2, "id");
            }
            lua_pushinteger(L_, q.number);
            lua_setfield(L_, -2, "number");
            lua_pushboolean(L_, q.generic);
            lua_setfield(L_, -2, "generic");
            if (!q.type.empty())
            {
                lua_pushstring(L_, q.type.c_str());
                lua_setfield(L_, -2, "type");
            }
            lua_setfield(L_, -2, "quest");
            pushNpcRef("giver", q.giverId);
            pushNpcRef("receiver", q.receiverId);
        }
        HookResult fireQuestComplete(const QuestCompleteInfo &q)
        {
            HookResult r;
            r.ran = runHook(gameHooks_, 'G', "", "onQuestComplete", [&] { fillQuestCtx(q); }, &r.suppress);
            return r;
        }

    private:
        struct Mem
        {
            size_t used = 0, limit = 64u << 20;
        };
        struct Hook
        {
            int ref;
            std::string mod;
            std::string where; // "file:line" of the registering call, for validation messages
            int seq = 0;       // the order the tables were made in = the order the mods loaded in
        };
        int hookSeq_ = 0;

        // Runs one named hook function from a hook table (npcHooks_ / areaHooks_ / itemHooks_). Hooks are switched off one by one:
        // an error in onTalk does not stop onTalkStart. `fillCtx` adds the hook's own fields to the ctx table on top of
        // the stack. If suppress is given, the function's result is read into it (true = it returned exactly `false`).
        // Every mod that hooks an id has a table of its own (Npc.hooks(id) gives each mod its own), and they all run, in the order the mods loaded in. A hook that returns
        // `false` takes over: the mods after it are not asked. Each mod's hook is switched off on its own when it errors. `skipIfBusy`: a mod whose last run of this hook is
        // still waiting (wait / ask) is not started again.
        template <class FillCtx>
        bool runHook(std::map<std::string, Hook> &hooks, char kind, const std::string &id, const char *hook,
                     FillCtx fillCtx, bool *suppress, bool skipIfBusy = false, bool firstOnly = false)
        {
            if (!L_)
                return false;
            std::vector<std::pair<int, std::string>> owners; // (seq, key in the map)
            if (auto it = hooks.find(id); it != hooks.end())
                owners.push_back({it->second.seq, id});
            const std::string prefix = id + '\x1e';
            for (auto it = hooks.lower_bound(prefix); it != hooks.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
                owners.push_back({it->second.seq, it->first});
            std::sort(owners.begin(), owners.end());
            bool ran = false;
            for (const auto &o : owners)
            {
                bool took = false;
                ran = runHookOne(hooks, o.second, kind, id, hook, fillCtx, suppress ? &took : nullptr, skipIfBusy) || ran;
                if (took)
                {
                    *suppress = true;
                    break;
                }
                if (firstOnly && ran)
                    break;
            }
            return ran;
        }
        template <class FillCtx>
        bool runHookOne(std::map<std::string, Hook> &hooks, const std::string &mapKey, char kind, const std::string &id, const char *hook,
                        FillCtx fillCtx, bool *suppress, bool skipIfBusy)
        {
            auto it = hooks.find(mapKey);
            // \x1f is forbidden in ids, so keys cannot collide; `kind` keeps NPC, area and item ids apart; the map key says which mod's table it is
            const std::string key = hookKey(kind, mapKey, hook);
            if (!L_ || it == hooks.end() || disabled_.count(key) || (skipIfBusy && routineActive(key)))
                return false;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, it->second.ref);
            lua_getfield(L_, -1, hook);
            if (!lua_isfunction(L_, -1))
            {
                lua_pop(L_, 2);
                return false;
            }
            lua_pushvalue(L_, -2); // self = the hook table, so `function T:onTalk(ctx)` works
            if (sharedCtx_ != LUA_NOREF)
                lua_rawgeti(L_, LUA_REGISTRYINDEX, sharedCtx_); // a system's ctx: shared by its hooks and read back by the engine
            else
                lua_newtable(L_); // ctx
            fillCtx();
            pushPlayerCtx(); // ctx.player
            lua_setfield(L_, -2, "player");
            // The hook runs as a coroutine (stack here: hook table, function, self, ctx), so it can wait for an answer or a timer.
            if (routines_.size() >= kMaxRoutines)
            {
                lua_pop(L_, 4);
                errors_.push_back("[" + it->second.mod + "] " + id + " " + hook + ": too many scripts are waiting");
                if (api_.onError)
                    api_.onError(errors_.back());
                return false;
            }
            lua_State *co = lua_newthread(L_);
            const int tref = luaL_ref(L_, LUA_REGISTRYINDEX); // keeps the thread alive
            lua_xmove(L_, co, 3);                             // the function, self and ctx
            lua_pop(L_, 1);                                   // the hook table
            Routine r;
            r.id = nextRoutine_++;
            r.co = co;
            r.ref = tref;
            r.mod = it->second.mod;
            r.label = id + " " + hook;
            r.key = key;
            routines_.push_back(std::move(r));
            return resume(routines_.back().id, 2, suppress) != Step::Failed;
        }

        enum class Wait
        {
            None,
            Asking,
            Ticks
        };
        enum class Step
        {
            Yielded,
            Finished,
            Failed
        };
        // A hook that is running or waiting. The thread is kept alive by a registry reference until it ends.
        struct Routine
        {
            int id = 0;
            lua_State *co = nullptr;
            int ref = LUA_NOREF;
            std::string mod, label, key;
            Wait wait = Wait::None;
            int ticks = 0;
        };
        static constexpr size_t kMaxRoutines = 8;
        std::vector<Routine> routines_;
        int nextRoutine_ = 1;
        int nextSpawn_ = 1; // for the ids of objects scripts spawn
        bool haveNumber_ = false; // the last hook that was asked for its result returned a number
        double number_ = 0;
        // scene state
        bool sceneOpen_ = false, closeRequested_ = false, drawing_ = false, hud_ = false, canvasOpen_ = false;
        std::string sceneId_, pendingOpen_;
        long sceneTicks_ = 0;
        int fineCap_ = 60;
        std::map<std::string, int> fineAsk_; // per mod: the rate it asked for
        double petF_[2] = {0, 0};
        bool havePetF_ = false;
        int sceneRate_ = 30; // steps a second of the open scene's onTick (scene.setRate)
        float frameAlpha_ = 1.f; // g.alpha: how far between the last step and the next the frame is (the game sets it each frame)
        int screenW_ = 320;      // g.screenW: the whole screen's width (320, or 426 in 16:9)
        std::vector<DrawCmd> sceneCmds_;
        int argKind_ = 0, resultKind_ = 0; // 0 none, 1 number, 2 string, 3 boolean
        double argNum_ = 0, resultNum_ = 0;
        std::string argStr_, resultStr_;
        bool inStat_ = false;     // an onStatChange is running: changes its own script makes are not filtered again

        Routine *routineById(int id)
        {
            for (Routine &r : routines_)
                if (r.id == id)
                    return &r;
            return nullptr;
        }
        Routine *routineFor(lua_State *co)
        {
            for (Routine &r : routines_)
                if (r.co == co)
                    return &r;
            return nullptr;
        }

        // Runs a routine until it yields, ends or fails. `suppress` (first run of a hook only) is set when the script
        // returned exactly `false`, or when it started waiting (a script that waits has taken over). An error switches
        // that hook off for the session and is logged; a routine that has ended is released.
        Step resume(int rid, int nargs, bool *suppress)
        {
            Routine *r = routineById(rid);
            if (!r)
                return Step::Failed;
            lua_State *co = r->co;
            const std::string saveMod = curMod_;
            curMod_ = r->mod;
            lua_sethook(co, budgetHook, LUA_MASKCOUNT, 1000000);
            int nres = 0;
            const int st = lua_resume(co, L_, nargs, &nres);
            lua_sethook(co, nullptr, 0, 0);
            curMod_ = saveMod;
            r = routineById(rid);
            if (st == LUA_YIELD)
            {
                if (suppress)
                    *suppress = true;
                return Step::Yielded;
            }
            const bool ok = st == LUA_OK;
            std::string key, label, mod;
            if (r)
            {
                key = r->key;
                label = r->label;
                mod = r->mod;
            }
            if (ok)
            {
                if (suppress)
                {
                    const int first = lua_gettop(co) - nres + 1;
                    *suppress = nres > 0 && lua_isboolean(co, first) && !lua_toboolean(co, first);
                    if (nres > 0 && lua_type(co, first) == LUA_TNUMBER) // a hook that returns a number (onStatChange)
                    {
                        haveNumber_ = true;
                        number_ = lua_tonumber(co, first);
                    }
                }
            }
            else
            {
                const char *msg = lua_tostring(co, -1);
                errors_.push_back("[" + mod + "] " + label + ": " + (msg ? msg : "error"));
                if (api_.onError)
                    api_.onError(errors_.back());
                disabled_.insert(key);
            }
            if (r)
            {
                luaL_unref(L_, LUA_REGISTRYINDEX, r->ref);
                routines_.erase(routines_.begin() + (r - routines_.data()));
            }
            return ok ? Step::Finished : Step::Failed;
        }

        // ctx.npc = { id, x, y }
        bool runNpcHook(const std::string &npcId, const char *hook, int x, int y, bool *suppress)
        {
            return runHook(npcHooks_, 'N', npcId, hook, [&]
                           {
                               lua_newtable(L_); // ctx.npc
                               lua_pushstring(L_, npcId.c_str());
                               lua_setfield(L_, -2, "id");
                               lua_pushinteger(L_, x);
                               lua_setfield(L_, -2, "x");
                               lua_pushinteger(L_, y);
                               lua_setfield(L_, -2, "y");
                               lua_setfield(L_, -2, "npc"); },
                           suppress);
        }

        // The key a hook is switched off by, and by which a running copy of it is recognised.
        static std::string hookKey(char kind, const std::string &id, const char *hook)
        {
            return std::string(1, kind) + '\x1f' + id + '\x1f' + hook;
        }
        bool routineActive(const std::string &key) const
        {
            for (const Routine &r : routines_)
                if (r.key == key)
                    return true;
            return false;
        }
        // ctx.<field> = { id = id }, with id left out (nil) when it is empty. Sets the field on the ctx table on top of the stack.
        void seamArea(const std::string &areaId) { pushIdRef("area", areaId); }
        void seamPos(int x, int y)
        {
            lua_pushinteger(L_, x);
            lua_setfield(L_, -2, "x");
            lua_pushinteger(L_, y);
            lua_setfield(L_, -2, "y");
        }
        void pushIdRef(const char *field, const std::string &id)
        {
            lua_newtable(L_);
            if (!id.empty())
            {
                lua_pushstring(L_, id.c_str());
                lua_setfield(L_, -2, "id");
            }
            lua_setfield(L_, -2, field);
        }

        // ctx.<field> = { id = npcId }, with id left out (nil) when the NPC isn't known. Sets the field on the ctx table
        // on top of the stack.
        void pushNpcRef(const char *field, const std::string &npcId)
        {
            lua_newtable(L_);
            if (!npcId.empty())
            {
                lua_pushstring(L_, npcId.c_str());
                lua_setfield(L_, -2, "id");
            }
            lua_setfield(L_, -2, field);
        }

        // Pushes the ctx.player table: a snapshot, so changing it in a script changes nothing in the game.
        void pushPlayerCtx()
        {
            lua_newtable(L_);
            if (!api_.playerInfo)
                return;
            const ScriptApi::PlayerInfo p = api_.playerInfo();
            lua_pushstring(L_, p.name.c_str());
            lua_setfield(L_, -2, "name");
            lua_pushinteger(L_, p.money);
            lua_setfield(L_, -2, "money");
            lua_pushinteger(L_, p.questsCompleted);
            lua_setfield(L_, -2, "questsCompleted");
        }

        static void *alloc(void *ud, void *ptr, size_t osize, size_t nsize)
        {
            Mem *m = static_cast<Mem *>(ud);
            const size_t old = ptr ? osize : 0; // osize is a type tag when ptr is null
            if (nsize == 0)
            {
                m->used -= old;
                std::free(ptr);
                return nullptr;
            }
            if (m->used - old + nsize > m->limit)
                return nullptr;
            void *p = std::realloc(ptr, nsize);
            if (p)
                m->used = m->used - old + nsize;
            return p;
        }

        static void budgetHook(lua_State *L, lua_Debug *) { luaL_error(L, "script ran too long (instruction limit)"); }

        // Calls the function on the stack with nargs arguments. Pops everything it used; on success the nresults
        // results (0 or 1 here) are left on the stack for the caller, on failure the error is popped and logged.
        bool call(int nargs, const std::string &what, int nresults = 0)
        {
            lua_sethook(L_, budgetHook, LUA_MASKCOUNT, 1000000);
            const int rc = lua_pcall(L_, nargs, nresults, 0);
            lua_sethook(L_, nullptr, 0, 0);
            if (rc != LUA_OK)
            {
                fail(what);
                return false;
            }
            return true;
        }
        void fail(const std::string &what)
        {
            const char *msg = lua_tostring(L_, -1);
            errors_.push_back("[" + curMod_ + "] " + what + ": " + (msg ? msg : "error"));
            lua_pop(L_, 1);
            if (api_.onError)
                api_.onError(errors_.back());
        }

        void open(const char *name, lua_CFunction f)
        {
            luaL_requiref(L_, name, f, 1);
            lua_pop(L_, 1);
        }
        void dropField(const char *table, const char *field)
        {
            lua_getglobal(L_, table);
            lua_pushnil(L_);
            lua_setfield(L_, -2, field);
            lua_pop(L_, 1);
        }
        void bindGlobal(const char *name, lua_CFunction f)
        {
            lua_pushlightuserdata(L_, this);
            lua_pushcclosure(L_, f, 1);
            lua_setglobal(L_, name);
        }
        void bind(const char *table, const char *name, lua_CFunction f)
        {
            lua_getglobal(L_, table);
            if (lua_isnil(L_, -1))
            {
                lua_pop(L_, 1);
                lua_newtable(L_);
                lua_pushvalue(L_, -1);
                lua_setglobal(L_, table);
            }
            lua_pushlightuserdata(L_, this);
            lua_pushcclosure(L_, f, 1);
            lua_setfield(L_, -2, name);
            lua_pop(L_, 1);
        }

        static ScriptHost &self(lua_State *L)
        {
            return *static_cast<ScriptHost *>(lua_touserdata(L, lua_upvalueindex(1)));
        }

        // ---- the script-facing API ----
        static int l_log(lua_State *L)
        {
            ScriptHost &h = self(L);
            std::string s;
            for (int i = 1, n = lua_gettop(L); i <= n; ++i)
            {
                size_t len;
                const char *p = luaL_tolstring(L, i, &len);
                if (i > 1)
                    s += '\t';
                s.append(p, len);
                lua_pop(L, 1);
            }
            std::fprintf(stderr, "[%s] %s\n", h.curMod_.c_str(), s.c_str());
            return 0;
        }
        // Returns (creating it on first use) the hook table for an id: Npc.hooks("testmod:npc/tester"),
        // Area.hooks("base:area/3"), Item.hooks("mymod:item/pie"). Scripts define functions on it: onTalkStart, onTalk,
        // onInteract, onItemUse.
        static int hooksFor(lua_State *L, std::map<std::string, Hook> &hooks, bool perMod = true)
        {
            return hooksTable(L, hooks, luaL_checkstring(L, 1), perMod); // plain C value: Lua may unwind (longjmp) below
        }
        // The hook table of the calling mod for an id. The first mod to ask is kept under the plain id, every other mod under "<id>\x1e<mod>", so mods never overwrite each other's
        // functions (a scene's id belongs to one mod: those share the one table).
        static int hooksTable(lua_State *L, std::map<std::string, Hook> &hooks, const char *id0, bool perMod = true)
        {
            ScriptHost &h = self(L);
            std::string id = id0;
            auto it = hooks.find(id);
            if (perMod && it != hooks.end() && !h.curMod_.empty() && it->second.mod != h.curMod_)
            {
                id += '\x1e' + h.curMod_;
                it = hooks.find(id);
            }
            if (it == hooks.end())
            {
                lua_newtable(L);
                lua_pushvalue(L, -1);
                const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
                luaL_where(L, 1); // "file:line: " of the calling script, or "" if unknown
                std::string where = lua_tostring(L, -1);
                lua_pop(L, 1);
                while (!where.empty() && (where.back() == ' ' || where.back() == ':'))
                    where.pop_back();
                hooks.emplace(id, Hook{ref, h.curMod_, std::move(where), ++h.hookSeq_});
            }
            else
                lua_rawgeti(L, LUA_REGISTRYINDEX, it->second.ref);
            return 1;
        }
        static int l_npcHooks(lua_State *L) { return hooksFor(L, self(L).npcHooks_); }
        static int l_areaHooks(lua_State *L) { return hooksFor(L, self(L).areaHooks_); }
        static int l_sceneHooks(lua_State *L) { return hooksFor(L, self(L).sceneHooks_, false); }
        static int l_itemHooks(lua_State *L) { return hooksFor(L, self(L).itemHooks_); }
        // Game.hooks() -> the one global hook table (no id): function G:onQuestComplete(ctx)
        // System.hooks("care.decay") -> the calling mod's table for an engine system: function S:before(ctx) / S:replace(ctx) / S:after(ctx). An unknown name is an error.
        static int l_systemHooks(lua_State *L)
        {
            const char *name = luaL_checkstring(L, 1);
            if (!systemKnown(name))
                return luaL_argerror(L, 1, lua_pushfstring(L, "no such system '%s' (System.list() shows the ones there are)", name));
            return hooksFor(L, self(L).systemHooks_);
        }
        // System.list() -> { { name, what, fields }, ... }
        static int l_systemList(lua_State *L)
        {
            const auto &defs = systemDefs();
            lua_createtable(L, int(defs.size()), 0);
            for (size_t i = 0; i < defs.size(); ++i)
            {
                lua_newtable(L);
                lua_pushstring(L, defs[i].name);
                lua_setfield(L, -2, "name");
                lua_pushstring(L, defs[i].what);
                lua_setfield(L, -2, "what");
                lua_pushstring(L, defs[i].fields);
                lua_setfield(L, -2, "fields");
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            return 1;
        }
        static int l_gameHooks(lua_State *L) { return hooksTable(L, self(L).gameHooks_, "", true); }
        // world.drop(itemId, x, y) -> true if the item exists
        static int l_drop(lua_State *L)
        {
            ScriptHost &h = self(L);
            const std::string item = luaL_checkstring(L, 1);
            const int x = int(luaL_checkinteger(L, 2)), y = int(luaL_checkinteger(L, 3));
            lua_pushboolean(L, h.api_.drop && h.api_.drop(item, x, y));
            return 1;
        }
        // rand.int(lo, hi): both ends included
        static int l_randInt(lua_State *L)
        {
            ScriptHost &h = self(L);
            const int lo = int(luaL_checkinteger(L, 1)), hi = int(luaL_checkinteger(L, 2));
            luaL_argcheck(L, lo <= hi, 2, "empty range");
            lua_pushinteger(L, h.api_.rnd ? h.api_.rnd(lo, hi + 1) : lo);
            return 1;
        }
        // rand.pick(list) -> a random element, nil for an empty list
        static int l_randPick(lua_State *L)
        {
            ScriptHost &h = self(L);
            luaL_checktype(L, 1, LUA_TTABLE);
            const lua_Integer n = luaL_len(L, 1);
            if (n == 0 || !h.api_.rnd)
            {
                lua_pushnil(L);
                return 1;
            }
            lua_geti(L, 1, h.api_.rnd(1, int(n) + 1));
            return 1;
        }

        // ---- player.* ----
        // Lua errors unwind with longjmp, so these functions hold only plain C values (const char *, ints) at any
        // point where Lua can raise an error; std::strings are only built inside the callbacks.
        //
        // Flag and item ids are written into saves as comma-separated lists, so they must not contain , = | or
        // whitespace/control characters. (Same rule as the loader's validIdChars.)
        static bool idCharsOk(const char *s)
        {
            const size_t n = std::strlen(s);
            if (n == 0 || n > 200)
                return false;
            for (const char *p = s; *p; ++p)
            {
                const unsigned char c = static_cast<unsigned char>(*p);
                if (c <= ' ' || c == 127 || c == ',' || c == '=' || c == '|')
                    return false;
            }
            return true;
        }
        // optional count argument: an integer 1..9999 (default 1)
        static int countArg(lua_State *L, int idx)
        {
            const lua_Integer n = luaL_optinteger(L, idx, 1);
            luaL_argcheck(L, n >= 1 && n <= 9999, idx, "count must be between 1 and 9999");
            return int(n);
        }
        // player.give(itemId [, n]) -> how many were added (0 for an unknown item or a full stack)
        static int l_pGive(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *item = luaL_checkstring(L, 1);
            const int n = countArg(L, 2);
            lua_pushinteger(L, h.api_.give && idCharsOk(item) ? h.api_.give(item, n) : 0);
            return 1;
        }
        // player.take(itemId [, n]) -> how many were removed (never more than the player holds)
        static int l_pTake(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *item = luaL_checkstring(L, 1);
            const int n = countArg(L, 2);
            lua_pushinteger(L, h.api_.take && idCharsOk(item) ? h.api_.take(item, n) : 0);
            return 1;
        }
        // player.count(itemId) -> how many the player holds
        static int l_pCount(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *item = luaL_checkstring(L, 1);
            lua_pushinteger(L, h.api_.count && idCharsOk(item) ? h.api_.count(item) : 0);
            return 1;
        }
        // player.hasFlag(flagId) -> boolean. Any flag can be read (including another mod's, or a base flag).
        static int l_pHasFlag(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *flag = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.hasFlag && idCharsOk(flag) && h.api_.hasFlag(flag));
            return 1;
        }
        // player.setFlag(flagId). A script may only set flags under its own mod prefix ("mymod:...").
        // A wrong prefix or bad characters is a script error (loud on purpose: it is always a mistake).
        static int l_pSetFlag(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *flag = luaL_checkstring(L, 1);
            const std::string &mod = h.curMod_;
            const bool prefixOk = !mod.empty() && std::strlen(flag) > mod.size() + 1 &&
                                  std::strncmp(flag, mod.c_str(), mod.size()) == 0 && flag[mod.size()] == ':';
            if (!prefixOk)
                return luaL_argerror(L, 1, lua_pushfstring(L, "flag ids must start with \"%s:\" (the mod's own prefix)", mod.c_str()));
            if (!idCharsOk(flag))
                return luaL_argerror(L, 1, "flag id has a forbidden character (, = | or whitespace)");
            if (h.api_.setFlag)
                h.api_.setFlag(flag);
            return 0;
        }

        // tutorial.once(name, textId [, vars]) -> true if the message was shown. A first-time message of the mod: shown the first time only (it is remembered in the save, under the
        // mod's own prefix) and only while the player has "tutorials" on in the options, like the game's own. `name` is letters, digits, _ and -.
        static int l_tutorialOnce(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            const char *text = luaL_checkstring(L, 2);
            const int nvars = checkVars(L, 3, "tutorial.once");
            const ScriptApi::SayVars vars = readVars(L, 3, nvars);
            for (const char *c = name; *c; ++c)
                if (!(std::isalnum(static_cast<unsigned char>(*c)) || *c == '_' || *c == '-'))
                    return luaL_argerror(L, 1, "a tutorial name is letters, digits, _ and - only");
            if (!*name || std::strlen(name) > 60)
                return luaL_argerror(L, 1, "a tutorial name is 1 to 60 characters");
            const std::string flag = h.curMod_ + ":tutorial_" + name;
            bool shown = false;
            if ((!h.api_.tutorialsOn || h.api_.tutorialsOn()) && h.api_.hasFlag && !h.api_.hasFlag(flag) && h.api_.say && h.api_.say(text, vars))
            {
                if (h.api_.setFlag)
                    h.api_.setFlag(flag);
                shown = true;
            }
            lua_pushboolean(L, shown);
            return 1;
        }

        // ---- engine values (the registry) ----
        // Lua errors unwind with longjmp, so each of these keeps its std::string / optional objects in an inner scope and raises
        // the error only after it closed.
        static void pushEngineValue(lua_State *L, const EngineValue &v)
        {
            switch (v.kind)
            {
            case EngineValue::Kind::Int:
                lua_pushinteger(L, static_cast<lua_Integer>(v.i));
                break;
            case EngineValue::Kind::Real:
                lua_pushnumber(L, v.r);
                break;
            case EngineValue::Kind::Bool:
                lua_pushboolean(L, v.b);
                break;
            case EngineValue::Kind::Str:
                lua_pushlstring(L, v.s.data(), v.s.size());
                break;
            }
        }
        // engine.get(name) -> the value (number, boolean or string). A name the game does not have is a script error.
        static int l_eGet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            char msg[160] = "";
            {
                if (!h.registry_)
                    std::snprintf(msg, sizeof msg, "engine values are not available");
                else if (const std::optional<EngineValue> v = h.registry_->get(name))
                    pushEngineValue(L, *v);
                else
                    std::snprintf(msg, sizeof msg, "no engine value '%.60s' (engine.list() shows the names)", name);
            }
            if (msg[0])
                return luaL_error(L, "engine.get: %s", msg);
            return 1;
        }
        // engine.set(name, value). Anything the game exposes can be set. A wrong kind of value, or a number the variable cannot hold,
        // is a script error (the value stays as it was). A mod that wants it kept puts it in the save itself (save.set, Game onLoad).
        static int l_eSet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            const int t = lua_type(L, 2);
            bool isInt = false, bv = false;
            lua_Integer iv = 0;
            lua_Number rv = 0;
            const char *sv = nullptr;
            size_t slen = 0;
            if (t == LUA_TNUMBER)
            {
                isInt = lua_isinteger(L, 2) != 0;
                if (isInt)
                    iv = lua_tointeger(L, 2);
                else
                    rv = lua_tonumber(L, 2);
            }
            else if (t == LUA_TBOOLEAN)
                bv = lua_toboolean(L, 2) != 0;
            else if (t == LUA_TSTRING)
                sv = lua_tolstring(L, 2, &slen);
            else
                return luaL_argerror(L, 2, "expects a number, a boolean or a string");
            char msg[320] = "";
            {
                if (!h.registry_)
                    std::snprintf(msg, sizeof msg, "engine values are not available");
                else
                {
                    EngineValue v = t == LUA_TNUMBER ? (isInt ? EngineValue::ofInt(iv) : EngineValue::ofReal(rv))
                                    : t == LUA_TBOOLEAN ? EngineValue::ofBool(bv)
                                                        : EngineValue::ofStr(std::string(sv, slen));
                    const std::string why = h.registry_->set(name, v);
                    std::snprintf(msg, sizeof msg, "%.300s", why.c_str());
                }
            }
            if (msg[0])
                return luaL_error(L, "engine.set: %s", msg);
            return 0;
        }
        // engine.has(name) -> boolean
        static int l_eHas(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            bool has = false;
            {
                has = h.registry_ && h.registry_->has(name);
            }
            lua_pushboolean(L, has);
            return 1;
        }
        // engine.list([prefix]) -> sorted array of names, e.g. engine.list("pet.")
        static int l_eList(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *prefix = luaL_optstring(L, 1, "");
            lua_newtable(L);
            if (!h.registry_)
                return 1;
            const std::vector<std::string> names = h.registry_->names(prefix);
            for (size_t i = 0; i < names.size(); ++i)
            {
                lua_pushlstring(L, names[i].data(), names[i].size());
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            return 1;
        }
        // engine.describe(name) -> kind ("int", "number", "bool" or "string"), note; nil for an unknown name.
        static int l_eDescribe(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            if (!h.registry_ || !h.registry_->has(name))
            {
                lua_pushnil(L);
                return 1;
            }
            const std::string kind = h.registry_->kindOf(name), note = h.registry_->noteOf(name);
            lua_pushlstring(L, kind.data(), kind.size());
            lua_pushlstring(L, note.data(), note.size());
            return 2;
        }

        // ---- what a mod keeps in the save ----
        // save.get(key [, default]) -> the stored number, boolean or string, or `default` (nil) if there is none.
        // save.set(key, value) stores a number, boolean or string (nil removes the key). The values live in the slot that is
        // played, are written whenever the game saves, and come back before Game onLoad. Each mod has its own keys.
        static bool saveKeyOk(const char *k)
        {
            const size_t n = std::strlen(k);
            return n >= 1 && n <= 64 && std::strspn(k, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") == n;
        }
        // profile.get / profile.set / profile.keys: the same as save.*, but kept for the whole game, not one slot (the game keeps them in
        // data/profile.txt). What a mod uses to unlock something for every new game, a species in the starter room for one.
        template <bool P> static int l_kvGet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *key = luaL_checkstring(L, 1);
            lua_settop(L, 2); // an absent default is nil
            if (h.curMod_.empty())
                return luaL_error(L, "%s: only a mod's scripts can use it", P ? "profile.get" : "save.get");
            luaL_argcheck(L, saveKeyOk(key), 1, "a save key is 1 to 64 letters, digits, _ . or -");
            bool found = false;
            {
                const auto it = (P ? h.profile_ : h.modSave_).find(h.curMod_ + "." + key);
                if (it != (P ? h.profile_ : h.modSave_).end() && !it->second.empty())
                {
                    const std::string &v = it->second;
                    found = true;
                    switch (v[0])
                    {
                    case 'i':
                        lua_pushinteger(L, static_cast<lua_Integer>(std::strtoll(v.c_str() + 1, nullptr, 10)));
                        break;
                    case 'n':
                        lua_pushnumber(L, std::strtod(v.c_str() + 1, nullptr));
                        break;
                    case 'b':
                        lua_pushboolean(L, v.size() > 1 && v[1] == '1');
                        break;
                    case 's':
                        lua_pushlstring(L, v.data() + 1, v.size() - 1);
                        break;
                    default:
                        found = false;
                    }
                }
            }
            if (!found)
                lua_pushvalue(L, 2); // the default, or nil when there is none
            return 1;
        }
        template <bool P> static int l_kvSet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *key = luaL_checkstring(L, 1);
            if (h.curMod_.empty())
                return luaL_error(L, "%s: only a mod's scripts can use it", P ? "profile.set" : "save.set");
            luaL_argcheck(L, saveKeyOk(key), 1, "a save key is 1 to 64 letters, digits, _ . or -");
            const int t = lua_type(L, 2);
            char text[1100] = "";
            if (t == LUA_TNIL || t == LUA_TNONE)
                text[0] = 0;
            else if (t == LUA_TBOOLEAN)
                std::snprintf(text, sizeof text, "b%d", lua_toboolean(L, 2) ? 1 : 0);
            else if (t == LUA_TNUMBER)
            {
                if (lua_isinteger(L, 2))
                    std::snprintf(text, sizeof text, "i%lld", static_cast<long long>(lua_tointeger(L, 2)));
                else
                {
                    const lua_Number d = lua_tonumber(L, 2);
                    luaL_argcheck(L, d == d && d - d == 0, 2, "a saved number must be finite");
                    std::snprintf(text, sizeof text, "n%.17g", d);
                }
            }
            else if (t == LUA_TSTRING)
            {
                size_t len = 0;
                const char *s = lua_tolstring(L, 2, &len);
                luaL_argcheck(L, len <= 1000, 2, "a saved string is at most 1000 characters");
                luaL_argcheck(L, std::strpbrk(s, "\r\n") == nullptr && std::strlen(s) == len, 2, "a saved string cannot hold a line break or a zero byte");
                std::snprintf(text, sizeof text, "s%s", s);
            }
            else
                return luaL_argerror(L, 2, "expects a number, a boolean or a string (or nil to remove the key)");
            bool tooMany = false;
            {
                const std::string full = h.curMod_ + "." + key;
                if (!text[0])
                    (P ? h.profile_ : h.modSave_).erase(full);
                else
                {
                    if (!(P ? h.profile_ : h.modSave_).count(full))
                    {
                        int mine = 0;
                        const std::string pre = h.curMod_ + ".";
                        for (const auto &kv : (P ? h.profile_ : h.modSave_))
                            mine += kv.first.compare(0, pre.size(), pre) == 0;
                        tooMany = mine >= 500;
                    }
                    if (!tooMany)
                        (P ? h.profile_ : h.modSave_)[full] = text;
                }
            }
            if (P)
                h.profileDirty_ = true;
            if (tooMany)
                return luaL_error(L, "%s: a mod can keep at most 500 keys", P ? "profile.set" : "save.set");
            return 0;
        }
        // save.keys() -> sorted array of this mod's keys
        template <bool P> static int l_kvKeys(lua_State *L)
        {
            ScriptHost &h = self(L);
            lua_newtable(L);
            const std::string pre = h.curMod_ + ".";
            lua_Integer n = 0;
            for (const auto &kv : (P ? h.profile_ : h.modSave_))
                if (!h.curMod_.empty() && kv.first.compare(0, pre.size(), pre) == 0)
                {
                    lua_pushlstring(L, kv.first.data() + pre.size(), kv.first.size() - pre.size());
                    lua_rawseti(L, -2, ++n);
                }
            return 1;
        }

        // sound.play(id [, volume = 255 [, semitones = 0]]): a sound effect of the game by its number (0 to 511; 0x59 is the menu click, 0x15 a match chime, 0x53 a pickup).
        static int l_soundPlay(lua_State *L)
        {
            ScriptHost &h = self(L);
            int id = 0;
            if (lua_type(L, 1) == LUA_TSTRING) // a mod's sound by its id ("mymod:sound/meow")
            {
                id = soundNumberOf(lua_tostring(L, 1));
                luaL_argcheck(L, id >= 0, 1, "no sound with that id (the game's are like \"base:sound/kaboing\" or \"base:sound/91\"; add your own with a sound record)");
            }
            else
            {
                id = int(luaL_checkinteger(L, 1));
                luaL_argcheck(L, id >= 0 && id <= 511, 1, "a sound number from 0 to 511, or an id like \"base:sound/kaboing\" or a mod's sound");
            }
            const int vol = int(luaL_optinteger(L, 2, 255));
            luaL_argcheck(L, vol >= 0 && vol <= 255, 2, "a volume from 0 to 255");
            const double semis = luaL_optnumber(L, 3, 0.0);
            luaL_argcheck(L, semis >= -48 && semis <= 48, 3, "a pitch change in semitones from -48 to 48");
            if (semis != 0 && h.api_.playSoundPitched)
                h.api_.playSoundPitched(id, vol, float(semis));
            else if (h.api_.playSound)
                h.api_.playSound(id, vol);
            return 0;
        }
        // sound.musicSpeed(x): the music, when it is a clip (a file, or a ROM song not played as it goes), at x times its speed; speed and pitch go
        // together like a tape (0.85 = 15% slower and about 2.8 semitones lower). 1 = as recorded. Stays set until changed; ease it from a script.
        static int l_soundMusicSpeed(lua_State *L)
        {
            const double x = luaL_checknumber(L, 1);
            luaL_argcheck(L, x >= 0.25 && x <= 4, 1, "a speed from 0.25 to 4");
            if (self(L).api_.musicTune)
                self(L).api_.musicTune(0, float(x));
            return 0;
        }
        // sound.musicTempo(x): a song played as it goes (the MIDI-made music) at x times its written speed. Only the timing changes: the
        // instruments keep their pitch and sound. 1 = as written.
        static int l_soundMusicTempo(lua_State *L)
        {
            const double x = luaL_checknumber(L, 1);
            luaL_argcheck(L, x >= 0.25 && x <= 4, 1, "a tempo from 0.25 to 4");
            if (self(L).api_.musicTune)
                self(L).api_.musicTune(1, float(x));
            return 0;
        }
        // sound.musicFade(x): the music's level, 0..1 (1 = normal), for fading it from a script. Stays set until changed.
        static int l_soundMusicFade(lua_State *L)
        {
            const double x = luaL_checknumber(L, 1);
            if (self(L).api_.musicFade)
                self(L).api_.musicFade(float(std::clamp(x, 0.0, 1.0)));
            return 0;
        }
        // sound.musicInstruments([swaps [, muted]]): for songs played as they go. swaps = { [0] = 5, [2] = 7 } plays the ROM's instrument 0 as 5, 2 as 7
        // (the numbers of base:instrument/N); muted = { 1 } leaves instrument 1 out. Applies to notes from then on; no arguments puts it back.
        static int l_soundMusicInstruments(lua_State *L)
        {
            std::vector<std::pair<int, int>> sw;
            std::vector<int> mu;
            if (lua_istable(L, 1))
            {
                lua_pushnil(L);
                while (lua_next(L, 1))
                {
                    if (lua_isnumber(L, -2) && lua_isnumber(L, -1))
                        sw.push_back({int(lua_tointeger(L, -2)), int(lua_tointeger(L, -1))});
                    lua_pop(L, 1);
                }
            }
            if (lua_istable(L, 2))
            {
                lua_pushnil(L);
                while (lua_next(L, 2))
                {
                    if (lua_isnumber(L, -1))
                        mu.push_back(int(lua_tointeger(L, -1)));
                    lua_pop(L, 1);
                }
            }
            if (self(L).api_.musicInstruments)
                self(L).api_.musicInstruments(sw, mu);
            return 0;
        }
        // sound.musicPitch(semitones): the same songs transposed by this many semitones (-24 to 24, fractions allowed; drums stay). The notes keep
        // their length. 0 = as written. Notes already sounding finish at their old pitch.
        static int l_soundMusicPitch(lua_State *L)
        {
            const double x = luaL_checknumber(L, 1);
            luaL_argcheck(L, x >= -24 && x <= 24, 1, "semitones from -24 to 24");
            if (self(L).api_.musicTune)
                self(L).api_.musicTune(2, float(x));
            return 0;
        }
        // sound.music(song): starts a song, looped: the ROM's number (0..63) or a mod's music by its id; nil or false stops the music.
        static int l_soundMusic(lua_State *L)
        {
            ScriptHost &h = self(L);
            int song = -1;
            if (lua_type(L, 1) == LUA_TSTRING)
            {
                song = songNumberOf(lua_tostring(L, 1));
                luaL_argcheck(L, song >= 0, 1, "no music with that id (the game's are like \"base:music/ufo\" or \"base:music/8\"; add your own with a music record)");
            }
            else if (lua_isnumber(L, 1))
            {
                song = int(luaL_checkinteger(L, 1));
                luaL_argcheck(L, song >= 0 && song < kRomSongs, 1, "a song number from 0 to 63, or the id of a mod's music");
            }
            if (h.api_.playMusic)
                h.api_.playMusic(song);
            return 0;
        }
        // ---- scenes: the Lua side ----
        // scene.open(id [, arg]) -> true if the scene will open (it does so when the world next lets it: not in a dialogue or a menu). `arg` (a
        // number, string or boolean) reaches onOpen as ctx.arg. An id nobody defined with Scene.hooks(id) is a script error; opening while
        // one is open or already requested is refused (false).
        static int l_scOpen(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int t = lua_type(L, 2);
            if (!(t == LUA_TNONE || t == LUA_TNIL || t == LUA_TNUMBER || t == LUA_TSTRING || t == LUA_TBOOLEAN))
                return luaL_argerror(L, 2, "the argument is a number, a string or a boolean");
            double num = 0;
            size_t slen = 0;
            const char *str = nullptr;
            if (t == LUA_TNUMBER)
                num = lua_tonumber(L, 2);
            else if (t == LUA_TBOOLEAN)
                num = lua_toboolean(L, 2);
            else if (t == LUA_TSTRING)
                str = lua_tolstring(L, 2, &slen);
            bool known = false, accepted = false;
            {
                known = h.sceneHooks_.count(id) != 0;
                if (known && !h.sceneOpen_ && h.pendingOpen_.empty())
                {
                    h.pendingOpen_ = id;
                    h.argKind_ = t == LUA_TNUMBER ? 1 : t == LUA_TSTRING ? 2 : t == LUA_TBOOLEAN ? 3 : 0;
                    h.argNum_ = num;
                    h.argStr_ = str ? std::string(str, slen) : std::string();
                    accepted = true;
                }
            }
            if (!known)
                return luaL_error(L, "scene.open: no scene '%s' (define it with Scene.hooks(\"%s\"))", id, id);
            lua_pushboolean(L, accepted);
            return 1;
        }
        // scene.setRate(hz) -> the rate it set: how many times a second the open scene's onTick runs, 30 (the default, set again each time a scene opens) to 240 in steps of 30
        // (another number is rounded to one). The world is frozen while a scene is up, so nothing else changes; ctx.dt is 1 / hz, ctx.tick counts the faster steps, and what went down
        // this step (ctx.input, ctx.mouse.pressed, ctx.mouse.wheel) is seen by the first of them only, while ctx.held and the cursor are seen by all. Scale speeds and timers by ctx.dt.
        static int l_scSetRate(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Number hz = luaL_checknumber(L, 1);
            luaL_argcheck(L, hz >= 1 && hz <= 100000, 1, "a rate in steps a second (30 to 240)");
            h.sceneRate_ = std::clamp(int(std::lround(hz / 30.0)), 1, 8) * 30;
            lua_pushinteger(L, h.sceneRate_);
            return 1;
        }
        // scene.close([result]) -> true if a scene was open. The scene closes at the end of this tick (the screen fades); `result` (a number,
        // string or boolean) reaches Game.hooks():onSceneClose as ctx.result.
        static int l_scClose(lua_State *L)
        {
            ScriptHost &h = self(L);
            const int t = lua_type(L, 1);
            if (!(t == LUA_TNONE || t == LUA_TNIL || t == LUA_TNUMBER || t == LUA_TSTRING || t == LUA_TBOOLEAN))
                return luaL_argerror(L, 1, "the result is a number, a string or a boolean");
            if (!h.sceneOpen_ || h.closeRequested_)
            {
                lua_pushboolean(L, 0);
                return 1;
            }
            h.resultKind_ = t == LUA_TNUMBER ? 1 : t == LUA_TSTRING ? 2 : t == LUA_TBOOLEAN ? 3 : 0;
            if (t == LUA_TNUMBER)
                h.resultNum_ = lua_tonumber(L, 1);
            else if (t == LUA_TBOOLEAN)
                h.resultNum_ = lua_toboolean(L, 1);
            else if (t == LUA_TSTRING)
            {
                size_t n = 0;
                const char *p = lua_tolstring(L, 1, &n);
                h.resultStr_.assign(p, n);
            }
            h.closeRequested_ = true;
            lua_pushboolean(L, 1);
            return 1;
        }
        static int l_scIsOpen(lua_State *L)
        {
            lua_pushboolean(L, self(L).sceneOpen_);
            return 1;
        }
        // a whole number reaches Lua as an integer (so tostring(2) is "2", not "2.0")
        void pushNumber(double v)
        {
            if (v == std::floor(v) && std::fabs(v) < 9e15)
                lua_pushinteger(L_, static_cast<lua_Integer>(v));
            else
                lua_pushnumber(L_, v);
        }
        void pushSceneArg()
        {
            switch (argKind_)
            {
            case 1:
                pushNumber(argNum_);
                lua_setfield(L_, -2, "arg");
                break;
            case 2:
                lua_pushlstring(L_, argStr_.data(), argStr_.size());
                lua_setfield(L_, -2, "arg");
                break;
            case 3:
                lua_pushboolean(L_, argNum_ != 0);
                lua_setfield(L_, -2, "arg");
                break;
            default:
                break;
            }
        }
        // A scene whose hook has failed (an error switches it off for the session) closes itself instead of showing a frozen screen.
        void checkSceneFailed(const char *hook)
        {
            if (sceneOpen_ && disabled_.count(hookKey('S', sceneId_, hook)))
                closeRequested_ = true;
        }

        // ---- the draw handle (the ctx table of onDraw) ----
        static constexpr size_t kMaxDrawCmds = 4000;
        // A colour is { r, g, b [, a] }, each 0 to 255.
        static bool colourArg(lua_State *L, int idx, int out[4])
        {
            luaL_checktype(L, idx, LUA_TTABLE);
            out[3] = 255;
            for (int i = 0; i < 4; ++i)
            {
                lua_rawgeti(L, idx, i + 1);
                if (lua_isnil(L, -1))
                {
                    lua_pop(L, 1);
                    if (i < 3)
                        luaL_argerror(L, idx, "a colour is { r, g, b } or { r, g, b, a }");
                    break;
                }
                if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 0 || lua_tointeger(L, -1) > 255)
                    luaL_argerror(L, idx, "colour values are whole numbers from 0 to 255");
                out[i] = int(lua_tointeger(L, -1));
                lua_pop(L, 1);
            }
            return true;
        }
        static void drawGuard(lua_State *L)
        {
            ScriptHost &h = self(L);
            if (!h.drawing_)
                luaL_error(L, "draw calls only work inside onDraw, while it runs");
            if (h.sceneCmds_.size() >= kMaxDrawCmds)
                luaL_error(L, "too many draw calls in one frame (at most %d)", int(kMaxDrawCmds));
        }
        // g.clear(color): fills the whole screen
        static int l_gClear(lua_State *L)
        {
            drawGuard(L);
            if (self(L).hud_)
                return luaL_error(L, "g.clear is for scenes: a HUD draws over the game, it cannot wipe it");
            int c[4];
            colourArg(L, 1, c);
            DrawCmd d;
            d.kind = DrawCmd::Kind::Clear;
            d.r = c[0];
            d.g = c[1];
            d.b = c[2];
            d.a = c[3];
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // A position or size for the drawing calls: any number (whole or with a fraction), nothing wild. The fraction is drawn: a thing at 100.4 is 0.4 further than one at 100.
        static double drawCoord(lua_State *L, int idx)
        {
            const double v = luaL_checknumber(L, idx);
            luaL_argcheck(L, std::isfinite(v) && std::fabs(v) <= 1000000.0, idx, "a number that is not huge");
            return v;
        }
        static int roundCoord(double v) { return int(std::lround(v)); }
        // g.rect(x, y, w, h, color [, fill = true [, mode = "blend"]]): mode "add" lightens what is under it, "mul" multiplies it (darken / tint), "blend" is the usual alpha
        // g.rect(x, y, w, h, color [, fill = true]): x, y, w and h may have fractions (g.circle, g.line and g.sprite too): they are drawn where they are, at the window's resolution,
        // not snapped to the 320 x 240 picture's pixels, so a thing at 100.4 sits a little right of one at 100 and glides with the smooth camera. Not nan, infinity or beyond a million.
        static int l_gRect(lua_State *L)
        {
            drawGuard(L);
            const double fx = drawCoord(L, 1), fy = drawCoord(L, 2), fw = drawCoord(L, 3), fh = drawCoord(L, 4);
            const int x = roundCoord(fx), y = roundCoord(fy), w = roundCoord(fw), hh = roundCoord(fh);
            int c[4];
            colourArg(L, 5, c);
            const bool fill = lua_isnoneornil(L, 6) || lua_toboolean(L, 6);
            int blend = 0;
            if (!lua_isnoneornil(L, 7))
            {
                const std::string m = luaL_checkstring(L, 7);
                if (m == "add") blend = 1;
                else if (m == "mul") blend = 2;
                else if (m != "blend") return luaL_error(L, "g.rect mode must be 'blend', 'add' or 'mul'");
            }
            DrawCmd d;
            d.blend = blend;
            d.kind = DrawCmd::Kind::Rect;
            d.x = x;
            d.y = y;
            d.w = w;
            d.h = hh;
            d.fx = float(fx);
            d.fy = float(fy);
            d.fw = float(fw);
            d.fh = float(fh);
            d.precise = true;
            d.r = c[0];
            d.g = c[1];
            d.b = c[2];
            d.a = c[3];
            d.fill = fill;
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // ---- richer drawing: the options a sprite / blit takes, shapes, canvases and meshes ----
        static float optNum(lua_State *L, int idx, const char *key, float def)
        {
            lua_getfield(L, idx, key);
            float v = def;
            if (!lua_isnil(L, -1))
            {
                if (!lua_isnumber(L, -1))
                    luaL_error(L, "'%s' must be a number", key);
                v = float(lua_tonumber(L, -1));
                if (!(v > -100000.f && v < 100000.f))
                    luaL_error(L, "'%s' is out of range", key);
            }
            lua_pop(L, 1);
            return v;
        }
        static int blendOf(lua_State *L, int idx)
        {
            lua_getfield(L, idx, "mode");
            int b = 0;
            if (lua_type(L, -1) == LUA_TSTRING)
            {
                const std::string m = lua_tostring(L, -1);
                if (m == "add")
                    b = 1;
                else if (m == "mul")
                    b = 2;
                else if (m != "blend")
                    luaL_error(L, "mode must be 'blend', 'add' or 'mul'");
            }
            lua_pop(L, 1);
            return b;
        }
        // { scale = 2 | scaleX, scaleY, angle = degrees, pivot = { x, y } (from the picture's top left), tint = { r, g, b }, alpha = 0..1, mode = "blend" | "add" | "mul" }
        static void transformOpts(lua_State *L, int idx, DrawCmd &d)
        {
            const float sc = optNum(L, idx, "scale", 1.f);
            d.sx = optNum(L, idx, "scaleX", sc);
            d.sy = optNum(L, idx, "scaleY", sc);
            d.angle = optNum(L, idx, "angle", 0.f);
            d.blend = blendOf(L, idx);
            lua_getfield(L, idx, "pivot");
            if (!lua_isnil(L, -1))
            {
                luaL_checktype(L, -1, LUA_TTABLE);
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                if (!lua_isnumber(L, -2) || !lua_isnumber(L, -1))
                    luaL_error(L, "pivot is { x, y }");
                d.pivotX = float(lua_tonumber(L, -2));
                d.pivotY = float(lua_tonumber(L, -1));
                d.hasPivot = true;
                lua_pop(L, 2);
            }
            lua_pop(L, 1);
            lua_getfield(L, idx, "tint");
            if (!lua_isnil(L, -1))
            {
                int c[4];
                colourArg(L, lua_gettop(L), c);
                d.tr = c[0];
                d.tg = c[1];
                d.tb = c[2];
            }
            lua_pop(L, 1);
            const float al = optNum(L, idx, "alpha", 1.f);
            d.ta = int(al < 0.f ? 0.f : al > 1.f ? 255.f : al * 255.f + 0.5f);
        }
        // g.line(x1, y1, x2, y2, color [, width = 1]): positions may have fractions (see g.rect)
        static int l_gLine(lua_State *L)
        {
            drawGuard(L);
            DrawCmd d;
            d.kind = DrawCmd::Kind::Line;
            d.fx = float(drawCoord(L, 1));
            d.fy = float(drawCoord(L, 2));
            d.fx2 = float(drawCoord(L, 3));
            d.fy2 = float(drawCoord(L, 4));
            d.precise = true;
            d.x = roundCoord(d.fx);
            d.y = roundCoord(d.fy);
            d.x2 = roundCoord(d.fx2);
            d.y2 = roundCoord(d.fy2);
            int c[4];
            colourArg(L, 5, c);
            d.r = c[0]; d.g = c[1]; d.b = c[2]; d.a = c[3];
            d.thick = int(luaL_optinteger(L, 6, 1));
            luaL_argcheck(L, d.thick >= 1 && d.thick <= 64, 6, "a width of 1 to 64");
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // g.circle(x, y, radius, color [, fill = true [, mode]]): x, y and radius may have fractions (see g.rect)
        static int l_gCircle(lua_State *L)
        {
            drawGuard(L);
            DrawCmd d;
            d.kind = DrawCmd::Kind::Circle;
            d.fx = float(drawCoord(L, 1));
            d.fy = float(drawCoord(L, 2));
            d.fw = float(drawCoord(L, 3));
            d.precise = true;
            d.x = roundCoord(d.fx);
            d.y = roundCoord(d.fy);
            d.w = roundCoord(d.fw);
            luaL_argcheck(L, d.fw >= 0 && d.fw <= 4096, 3, "a radius of 0 to 4096");
            int c[4];
            colourArg(L, 4, c);
            d.r = c[0]; d.g = c[1]; d.b = c[2]; d.a = c[3];
            d.fill = lua_isnoneornil(L, 5) || lua_toboolean(L, 5);
            if (!lua_isnoneornil(L, 6))
            {
                const std::string m = luaL_checkstring(L, 6);
                d.blend = m == "add" ? 1 : m == "mul" ? 2 : 0;
                if (m != "add" && m != "mul" && m != "blend")
                    return luaL_error(L, "g.circle mode must be 'blend', 'add' or 'mul'");
            }
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // g.poly({ x1, y1, x2, y2, ... }, color [, fill = true [, mode]]): a convex shape with 3 to 64 corners (filled as a fan from the first corner)
        static int l_gPoly(lua_State *L)
        {
            drawGuard(L);
            luaL_checktype(L, 1, LUA_TTABLE);
            DrawCmd d;
            d.kind = DrawCmd::Kind::Poly;
            const lua_Integer n = lua_rawlen(L, 1);
            luaL_argcheck(L, n >= 6 && n <= 128 && n % 2 == 0, 1, "{ x1, y1, x2, y2, ... } with 3 to 64 corners");
            for (lua_Integer i = 1; i <= n; ++i)
            {
                lua_rawgeti(L, 1, i);
                if (!lua_isnumber(L, -1))
                    luaL_argerror(L, 1, "corners are numbers");
                d.pts.push_back(float(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            int c[4];
            colourArg(L, 2, c);
            d.r = c[0]; d.g = c[1]; d.b = c[2]; d.a = c[3];
            d.fill = lua_isnoneornil(L, 3) || lua_toboolean(L, 3);
            if (!lua_isnoneornil(L, 4))
            {
                const std::string m = luaL_checkstring(L, 4);
                d.blend = m == "add" ? 1 : m == "mul" ? 2 : 0;
                if (m != "add" && m != "mul" && m != "blend")
                    return luaL_error(L, "g.poly mode must be 'blend', 'add' or 'mul'");
            }
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        static bool canvasNameOk(const char *n)
        {
            if (!*n || std::strlen(n) > 40)
                return false;
            if (n[0] == '@')
                return !std::strcmp(n, "@frame");
            for (const char *c = n; *c; ++c)
                if (!(std::isalnum(static_cast<unsigned char>(*c)) || *c == '_' || *c == '-' || *c == ':' || *c == '/'))
                    return false;
            return true;
        }
        // g.canvas(name, width, height, function() ... end): the drawing calls inside (use the same g) go to an offscreen picture of that size, in its own pixels, starting empty.
        // Draw it later with g.blit(name, x, y, opts) or g.mesh. 1..2048 a side; at most 8 canvases are kept.
        static int l_gCanvas(lua_State *L)
        {
            drawGuard(L);
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            const lua_Integer w = luaL_checkinteger(L, 2), hh = luaL_checkinteger(L, 3);
            luaL_checktype(L, 4, LUA_TFUNCTION);
            luaL_argcheck(L, canvasNameOk(name) && name[0] != '@', 1, "a canvas name: letters, digits, _ - : / (no @)");
            luaL_argcheck(L, w >= 1 && w <= 2048 && hh >= 1 && hh <= 2048, 2, "a size of 1 to 2048");
            if (h.canvasOpen_)
                return luaL_error(L, "canvases do not nest");
            DrawCmd b;
            b.kind = DrawCmd::Kind::CanvasBegin;
            b.str = name;
            b.w = int(w);
            b.h = int(hh);
            h.sceneCmds_.push_back(std::move(b));
            h.canvasOpen_ = true;
            lua_pushvalue(L, 4);
            const int rc = lua_pcall(L, 0, 0, 0);
            h.canvasOpen_ = false;
            DrawCmd e;
            e.kind = DrawCmd::Kind::CanvasEnd;
            h.sceneCmds_.push_back(std::move(e));
            if (rc != LUA_OK)
                return lua_error(L);
            return 0;
        }
        // g.blit(name, x, y [, { w, h, scale, scaleX, scaleY, angle, pivot, tint, alpha, mode, flip }]): a canvas of this frame drawn at x, y (its top left), or "@frame": the picture
        // drawn so far, whole (only in Game.hooks().onPostDraw it is the finished frame). w, h = a size to fit it to.
        static int l_gBlit(lua_State *L)
        {
            drawGuard(L);
            const char *name = luaL_checkstring(L, 1);
            luaL_argcheck(L, canvasNameOk(name), 1, "a canvas name, or \"@frame\"");
            DrawCmd d;
            d.kind = DrawCmd::Kind::Blit;
            d.str = name;
            d.x = int(luaL_checkinteger(L, 2));
            d.y = int(luaL_checkinteger(L, 3));
            if (!lua_isnoneornil(L, 4))
            {
                luaL_checktype(L, 4, LUA_TTABLE);
                d.w = int(optNum(L, 4, "w", 0.f));
                d.h = int(optNum(L, 4, "h", 0.f));
                lua_getfield(L, 4, "flip");
                d.flip = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
                transformOpts(L, 4, d);
            }
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // g.mesh(name, vertices [, triangles [, opts]]): a canvas (or "@frame") drawn on triangles, for waves, curls and warps. vertices = { { x, y, u, v [, tint] }, ... } with u, v from 0 to 1
        // across the picture; triangles = { i1, i2, i3, i4, i5, i6, ... } (1-based vertex numbers; default: the vertices are taken three at a time). At most 4096 vertices.
        static int l_gMesh(lua_State *L)
        {
            drawGuard(L);
            const char *name = luaL_checkstring(L, 1);
            luaL_argcheck(L, canvasNameOk(name), 1, "a canvas name, or \"@frame\"");
            luaL_checktype(L, 2, LUA_TTABLE);
            DrawCmd d;
            d.kind = DrawCmd::Kind::Mesh;
            d.str = name;
            const lua_Integer nv = lua_rawlen(L, 2);
            luaL_argcheck(L, nv >= 3 && nv <= 4096, 2, "3 to 4096 vertices");
            for (lua_Integer i = 1; i <= nv; ++i)
            {
                lua_rawgeti(L, 2, i);
                luaL_argcheck(L, lua_istable(L, -1), 2, "a vertex is { x, y, u, v [, { r, g, b, a }] }");
                float f[4];
                for (int k = 0; k < 4; ++k)
                {
                    lua_rawgeti(L, -1, k + 1);
                    if (!lua_isnumber(L, -1))
                        luaL_argerror(L, 2, "a vertex is { x, y, u, v [, { r, g, b, a }] }");
                    f[k] = float(lua_tonumber(L, -1));
                    lua_pop(L, 1);
                }
                int c[4] = {255, 255, 255, 255};
                lua_rawgeti(L, -1, 5);
                if (!lua_isnil(L, -1))
                    colourArg(L, lua_gettop(L), c);
                lua_pop(L, 2);
                for (float v : f)
                    d.pts.push_back(v);
                for (int v : c)
                    d.pts.push_back(float(v));
            }
            if (!lua_isnoneornil(L, 3))
            {
                luaL_checktype(L, 3, LUA_TTABLE);
                const lua_Integer ni = lua_rawlen(L, 3);
                luaL_argcheck(L, ni >= 3 && ni % 3 == 0 && ni <= 12288, 3, "triangles: a multiple of 3 numbers");
                for (lua_Integer i = 1; i <= ni; ++i)
                {
                    lua_rawgeti(L, 3, i);
                    const lua_Integer v = lua_isinteger(L, -1) ? lua_tointeger(L, -1) : 0;
                    lua_pop(L, 1);
                    luaL_argcheck(L, v >= 1 && v <= nv, 3, "a vertex number from 1 to the number of vertices");
                    d.idx.push_back(int(v - 1));
                }
            }
            else
            {
                luaL_argcheck(L, nv % 3 == 0, 2, "without a triangle list, a multiple of 3 vertices");
                for (int i = 0; i < int(nv); ++i)
                    d.idx.push_back(i);
            }
            if (!lua_isnoneornil(L, 4))
            {
                luaL_checktype(L, 4, LUA_TTABLE);
                d.blend = blendOf(L, 4);
            }
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // ---- rows of the options screen (the title's Options): options.add(id, { label, kind, ... }) while the scripts load ----
    public:
        struct OptionRow
        {
            std::string id, mod, label;        // label: a text id
            std::string kind;                  // "toggle" (value 0 / 1), "choice" (0-based index of `choices`), "slider" (a number from min to max)
            std::vector<std::string> choices;  // text ids (choice)
            double min = 0, max = 100, step = 10;
            int getRef = LUA_NOREF, setRef = LUA_NOREF;
            bool broken = false;
        };
        size_t optionRowCount() const
        {
            size_t n = 0;
            for (const OptionRow &r : optionRows_)
                n += r.broken ? 0 : 1;
            return n;
        }
        // the i-th row that works (0 based), or null
        const OptionRow *optionRow(size_t i) const
        {
            for (const OptionRow &r : optionRows_)
                if (!r.broken && i-- == 0)
                    return &r;
            return nullptr;
        }
        // The row's value now (calls its get function); toggle 0 / 1, choice an index, slider a number. A script that fails is logged and the row drops out.
        double optionGet(size_t i)
        {
            OptionRow *r = optionRowMut(i);
            if (!r || !L_)
                return 0;
            const std::string saveMod = curMod_;
            curMod_ = r->mod;
            double v = 0;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, r->getRef);
            if (call(0, "options get " + r->id, 1))
            {
                v = lua_isnumber(L_, -1) ? lua_tonumber(L_, -1) : (lua_isboolean(L_, -1) ? (lua_toboolean(L_, -1) ? 1.0 : 0.0) : 0.0);
                lua_pop(L_, 1);
            }
            else
                r->broken = true;
            curMod_ = saveMod;
            return v;
        }
        // The player changed the row (Left / Right / Z): the new value is worked out here (a switch flips, a choice cycles, a slider steps) and given to the row's set function.
        void optionStep(size_t i, bool forward)
        {
            OptionRow *r = optionRowMut(i);
            if (!r || !L_)
                return;
            const double now = optionGet(i);
            if (r->broken)
                return;
            double next = now;
            if (r->kind == "toggle")
                next = now != 0 ? 0 : 1;
            else if (r->kind == "choice")
            {
                const int n = int(r->choices.size());
                next = n > 0 ? double((int(now) + (forward ? 1 : n - 1)) % n) : 0;
            }
            else
                next = std::clamp(now + (forward ? r->step : -r->step), r->min, r->max);
            const std::string saveMod = curMod_;
            curMod_ = r->mod;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, r->setRef);
            lua_pushnumber(L_, next);
            if (!call(1, "options set " + r->id))
                r->broken = true;
            curMod_ = saveMod;
        }

    private:
        std::vector<OptionRow> optionRows_;
        bool loadingScripts_ = false;
        OptionRow *optionRowMut(size_t i)
        {
            for (OptionRow &r : optionRows_)
                if (!r.broken && i-- == 0)
                    return &r;
            return nullptr;
        }
        // options.add(id, { label = textId, kind = "toggle" | "choice" | "slider", choices = { textId, ... }, min, max, step, get = function() return value end, set = function(value) end })
        // Adds a row to the title's Options screen, above Done. Only while the mod's scripts load (the top level of a script). get returns the value now (a switch: true / false or 1 / 0,
        // a choice: the index from 0, a slider: the number); set is called with the new one when the player changes the row. Keep the value with profile.get / profile.set so it lasts.
        // At most 8 rows in all. The id must start with the mod's prefix.
        static int l_optionsAdd(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            luaL_checktype(L, 2, LUA_TTABLE);
            if (!h.loadingScripts_ || h.curMod_.empty())
                return luaL_error(L, "options.add only works while the scripts load (at the top level of a script)");
            const std::string prefix = h.curMod_ + ":";
            luaL_argcheck(L, std::strncmp(id, prefix.c_str(), prefix.size()) == 0 && idCharsOk(id) && std::strlen(id) <= 100, 1, "an id with the mod's own prefix (mymod:option/glow)");
            if (h.optionRows_.size() >= 8)
                return luaL_error(L, "options.add: at most 8 rows in all");
            for (const OptionRow &r : h.optionRows_)
                if (r.id == id)
                    return luaL_error(L, "options.add: '%s' is already a row", id);
            OptionRow row;
            row.id = id;
            row.mod = h.curMod_;
            lua_getfield(L, 2, "label");
            if (lua_type(L, -1) != LUA_TSTRING || !idCharsOk(lua_tostring(L, -1)))
                return luaL_error(L, "options.add: 'label' is the id of a text");
            row.label = lua_tostring(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, 2, "kind");
            row.kind = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
            lua_pop(L, 1);
            if (row.kind != "toggle" && row.kind != "choice" && row.kind != "slider")
                return luaL_error(L, "options.add: 'kind' is \"toggle\", \"choice\" or \"slider\"");
            if (row.kind == "choice")
            {
                lua_getfield(L, 2, "choices");
                if (!lua_istable(L, -1))
                    return luaL_error(L, "options.add: a choice needs 'choices', a list of 2 to 8 text ids");
                const lua_Integer n = lua_rawlen(L, -1);
                if (n < 2 || n > 8)
                    return luaL_error(L, "options.add: a choice needs 2 to 8 'choices'");
                for (lua_Integer i = 1; i <= n; ++i)
                {
                    lua_rawgeti(L, -1, i);
                    if (lua_type(L, -1) != LUA_TSTRING || !idCharsOk(lua_tostring(L, -1)))
                        return luaL_error(L, "options.add: every choice is the id of a text");
                    row.choices.push_back(lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
                lua_pop(L, 1);
            }
            if (row.kind == "slider")
            {
                row.min = optNum(L, 2, "min", 0.f);
                row.max = optNum(L, 2, "max", 100.f);
                row.step = optNum(L, 2, "step", 10.f);
                if (!(row.max > row.min) || !(row.step > 0))
                    return luaL_error(L, "options.add: a slider needs max above min and a step above 0");
            }
            lua_getfield(L, 2, "get");
            if (!lua_isfunction(L, -1))
                return luaL_error(L, "options.add: 'get' is a function returning the value now");
            row.getRef = luaL_ref(L, LUA_REGISTRYINDEX);
            lua_getfield(L, 2, "set");
            if (!lua_isfunction(L, -1))
                return luaL_error(L, "options.add: 'set' is a function taking the new value");
            row.setRef = luaL_ref(L, LUA_REGISTRYINDEX);
            h.optionRows_.push_back(std::move(row));
            return 0;
        }

        // world.shade(target, shaderId | nil [, uniforms]): a fragment shader on one thing of the world, whenever it is drawn: target "player" (the pet), an npc id, or an object type id.
        // nil clears it. The shader gets the thing's own picture (`frame(uv)`, with its alpha) and draws it again over the same place, so it can recolour, outline, glow or distort that
        // thing only. Needs the opengl renderer (see g.shader); not applied while the camera is zoomed or turned. Lasts until cleared (it is not saved).
    public:
        struct EntityShade
        {
            std::string shader;
            std::vector<std::pair<std::string, std::vector<float>>> uniforms;
            std::vector<std::pair<std::string, std::string>> textures; // optional: sampler name -> id of a picture (an anim record) the shader reads with canvas(sampler, uv)
        };
        std::map<std::string, EntityShade> entityShades_;
        const EntityShade *entityShade(const std::string &id) const
        {
            const auto it = entityShades_.find(id);
            return it == entityShades_.end() ? nullptr : &it->second;
        }
        bool anyEntityShade() const { return !entityShades_.empty(); }
        // world.ground(true): the walking world also keeps two side pictures each frame for shaders to read as canvases (see l_worldGround)
        bool groundWanted() const { return groundWanted_; }
        bool groundWanted_ = false;

    private:
        // world.ground(on): while on, every frame of the walking world also makes two pictures that a shader can read in g.shader's textures:
        // "world:ground" is the area's tiles alone (no objects, characters or shadows, before any mod drawing), and "world:mask" holds the silhouettes of the things drawn
        // through world.shade (their alpha: 1 inside the picture of the thing, 0 elsewhere). With them a shader can tell ground from things standing on it, and read
        // the ground's own shape. Off by default; the world itself is drawn exactly as before. They are the size of the view, in the same place as frame().
        static int l_worldGround(lua_State *L)
        {
            self(L).groundWanted_ = lua_toboolean(L, 1) != 0;
            return 0;
        }
        static int l_worldShade(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *target = luaL_checkstring(L, 1);
            luaL_argcheck(L, idCharsOk(target) && std::strlen(target) <= 100 && *target, 1, "\"player\", an npc id or an object type id");
            if (lua_isnoneornil(L, 2))
            {
                h.entityShades_.erase(target);
                return 0;
            }
            luaL_checktype(L, 2, LUA_TSTRING);
            const char *shaderId = lua_tostring(L, 2);
            luaL_argcheck(L, idCharsOk(shaderId) && std::strlen(shaderId) <= 100, 2, "a shader id");
            if (h.entityShades_.size() >= 64 && !h.entityShades_.count(target))
                return luaL_error(L, "world.shade: at most 64 things at once");
            EntityShade e;
            e.shader = shaderId;
            if (!lua_isnoneornil(L, 3))
            {
                luaL_checktype(L, 3, LUA_TTABLE);
                lua_pushnil(L);
                while (lua_next(L, 3))
                {
                    if (lua_type(L, -2) != LUA_TSTRING)
                        luaL_error(L, "world.shade: uniform names are strings");
                    const std::string name = lua_tostring(L, -2);
                    bool nameOk = !name.empty() && name.size() <= 40 && !std::isdigit(static_cast<unsigned char>(name[0]));
                    for (char c : name)
                        nameOk = nameOk && (std::isalnum(static_cast<unsigned char>(c)) || c == '_');
                    if (!nameOk)
                        luaL_error(L, "world.shade: '%s' is not a uniform name (letters, digits, _)", name.c_str());
                    if (e.uniforms.size() >= 32)
                        luaL_error(L, "world.shade: at most 32 uniforms");
                    std::vector<float> v;
                    if (lua_isnumber(L, -1))
                        v.push_back(float(lua_tonumber(L, -1)));
                    else if (lua_istable(L, -1))
                    {
                        const lua_Integer n = lua_rawlen(L, -1);
                        if (n < 1 || n > 4)
                            luaL_error(L, "world.shade: '%s' must be a number or a list of 2 to 4 numbers", name.c_str());
                        for (lua_Integer i = 1; i <= n; ++i)
                        {
                            lua_rawgeti(L, -1, i);
                            if (!lua_isnumber(L, -1))
                                luaL_error(L, "world.shade: '%s' holds numbers", name.c_str());
                            v.push_back(float(lua_tonumber(L, -1)));
                            lua_pop(L, 1);
                        }
                    }
                    else
                        luaL_error(L, "world.shade: '%s' must be a number or a list of numbers", name.c_str());
                    e.uniforms.emplace_back(name, std::move(v));
                    lua_pop(L, 1);
                }
            }
            // optional 4th argument { textures = { sampler = "anim id" } }: pictures (an anim record's first frame) the shader can read besides the thing's own, up to 3
            if (!lua_isnoneornil(L, 4))
            {
                luaL_checktype(L, 4, LUA_TTABLE);
                lua_getfield(L, 4, "textures");
                if (!lua_isnil(L, -1))
                {
                    luaL_checktype(L, -1, LUA_TTABLE);
                    lua_pushnil(L);
                    while (lua_next(L, -2))
                    {
                        if (lua_type(L, -2) != LUA_TSTRING || lua_type(L, -1) != LUA_TSTRING)
                            luaL_error(L, "world.shade: textures = { samplerName = \"anim id\" }");
                        const std::string sampler = lua_tostring(L, -2), animId = lua_tostring(L, -1);
                        bool nameOk = !sampler.empty() && sampler.size() <= 40 && !std::isdigit(static_cast<unsigned char>(sampler[0]));
                        for (char c : sampler)
                            nameOk = nameOk && (std::isalnum(static_cast<unsigned char>(c)) || c == '_');
                        if (!nameOk || !idCharsOk(animId.c_str()) || animId.size() > 100)
                            luaL_error(L, "world.shade: a sampler is a name (letters, digits, _) and a picture an anim id");
                        if (e.textures.size() >= 3)
                            luaL_error(L, "world.shade: at most 3 extra textures");
                        e.textures.emplace_back(sampler, animId);
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
            h.entityShades_[target] = std::move(e);
            return 0;
        }
        // g.shader(id [, uniforms [, { textures = { sampler = "canvas" } }]]): run a fragment shader (a `shader` record of a mod) over the picture drawn so far: the screen, in onPostDraw. uniforms = { name = number | { 2..4 numbers }, ... }
        // (up to 16; the names are the shader's `uniform float / vec2 / vec3 / vec4`). It needs the "opengl" render driver (the game picks it when a mod has a shaders folder); without it,
        // or if the shader does not compile, the call does nothing (the log says why). Meant for onPostDraw: that is where the finished frame is.
        static int l_gShader(lua_State *L)
        {
            drawGuard(L);
            const char *id = luaL_checkstring(L, 1);
            luaL_argcheck(L, idCharsOk(id) && std::strlen(id) <= 100, 1, "a shader id");
            DrawCmd d;
            d.kind = DrawCmd::Kind::Shader;
            d.str = id;
            if (!lua_isnoneornil(L, 2))
            {
                luaL_checktype(L, 2, LUA_TTABLE);
                lua_pushnil(L);
                while (lua_next(L, 2))
                {
                    if (lua_type(L, -2) != LUA_TSTRING)
                        luaL_error(L, "g.shader: uniform names are strings");
                    const std::string name = lua_tostring(L, -2);
                    bool nameOk = !name.empty() && name.size() <= 40 && !std::isdigit(static_cast<unsigned char>(name[0]));
                    for (char c : name)
                        nameOk = nameOk && (std::isalnum(static_cast<unsigned char>(c)) || c == '_');
                    if (!nameOk)
                        luaL_error(L, "g.shader: '%s' is not a uniform name (letters, digits, _)", name.c_str());
                    if (d.uniforms.size() >= 16)
                        luaL_error(L, "g.shader: at most 16 uniforms");
                    std::vector<float> v;
                    if (lua_isnumber(L, -1))
                        v.push_back(float(lua_tonumber(L, -1)));
                    else if (lua_istable(L, -1))
                    {
                        const lua_Integer n = lua_rawlen(L, -1);
                        if (n < 1 || n > 4)
                            luaL_error(L, "g.shader: '%s' must be a number or a list of 2 to 4 numbers", name.c_str());
                        for (lua_Integer i = 1; i <= n; ++i)
                        {
                            lua_rawgeti(L, -1, i);
                            if (!lua_isnumber(L, -1))
                                luaL_error(L, "g.shader: '%s' holds numbers", name.c_str());
                            v.push_back(float(lua_tonumber(L, -1)));
                            lua_pop(L, 1);
                        }
                    }
                    else
                        luaL_error(L, "g.shader: '%s' must be a number or a list of numbers", name.c_str());
                    d.uniforms.emplace_back(name, std::move(v));
                    lua_pop(L, 1);
                }
            }
            if (!lua_isnoneornil(L, 3))
            {
                luaL_checktype(L, 3, LUA_TTABLE);
                lua_getfield(L, 3, "textures");
                if (!lua_isnil(L, -1))
                {
                    luaL_checktype(L, -1, LUA_TTABLE);
                    lua_pushnil(L);
                    while (lua_next(L, -2))
                    {
                        if (lua_type(L, -2) != LUA_TSTRING || lua_type(L, -1) != LUA_TSTRING)
                            luaL_error(L, "g.shader: textures = { samplerName = \"canvas name\" }");
                        const std::string sampler = lua_tostring(L, -2), canvas = lua_tostring(L, -1);
                        bool nameOk = !sampler.empty() && sampler.size() <= 40 && !std::isdigit(static_cast<unsigned char>(sampler[0]));
                        for (char c : sampler)
                            nameOk = nameOk && (std::isalnum(static_cast<unsigned char>(c)) || c == '_');
                        if (!nameOk || !canvasNameOk(canvas.c_str()) || canvas == "@frame")
                            luaL_error(L, "g.shader: a sampler is a name (letters, digits, _) and a canvas a canvas name (the frame itself is `tex` / frame())");
                        if (d.shaderTex.size() >= 4)
                            luaL_error(L, "g.shader: at most 4 extra textures");
                        d.shaderTex.emplace_back(sampler, canvas);
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // g.keep(name): the picture drawn so far is saved in a canvas of that name (the logical screen's size), to blit, mesh or give a shader as a texture later in the frame. In onPostWorld
        // g.keep("world") saves the world without the screens, dialogue and HUD.
        static int l_gKeep(lua_State *L)
        {
            drawGuard(L);
            const char *name = luaL_checkstring(L, 1);
            luaL_argcheck(L, canvasNameOk(name) && name[0] != '@', 1, "a canvas name (letters, digits, _ - : /)");
            DrawCmd d;
            d.kind = DrawCmd::Kind::Keep;
            d.str = name;
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // g.sprite(id, x, y [, { frame = 0, flip = false }]): a picture of a mod (an anim record's id) or of the game, with its anchor at x, y
        static int l_gSprite(lua_State *L)
        {
            drawGuard(L);
            const char *id = luaL_checkstring(L, 1);
            const double fx = drawCoord(L, 2), fy = drawCoord(L, 3);
            const int x = roundCoord(fx), y = roundCoord(fy);
            int frame = 0;
            bool flip = false;
            DrawCmd d;
            if (!lua_isnoneornil(L, 4))
            {
                luaL_checktype(L, 4, LUA_TTABLE);
                lua_getfield(L, 4, "frame");
                if (!lua_isnil(L, -1))
                    frame = int(luaL_checkinteger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, 4, "flip");
                flip = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
                transformOpts(L, 4, d);
            }
            luaL_argcheck(L, idCharsOk(id) && frame >= 0 && frame < 10000, 1, "a picture id (and a frame from 0)");
            d.kind = DrawCmd::Kind::Sprite;
            d.str = id;
            d.x = x;
            d.y = y;
            d.fx = float(fx);
            d.fy = float(fy);
            d.precise = true;
            d.frame = frame;
            d.flip = flip;
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }
        // The options of g.text / g.num: { align = "left" | "center" | "right", width = n, font = 0 | 3 } and, for g.text, vars = {...}.
        // Reads them into plain values; `varsIdx` is the stack index of the vars table (0 = none), left on the stack for readVars.
        static void textOpts(lua_State *L, int idx, bool withVars, int &align, int &width, int &font, int &varsIdx, int &nvars)
        {
            align = width = font = varsIdx = nvars = 0;
            if (lua_isnoneornil(L, idx))
                return;
            luaL_checktype(L, idx, LUA_TTABLE);
            lua_getfield(L, idx, "align");
            if (lua_isstring(L, -1))
            {
                const char *a = lua_tostring(L, -1);
                if (!std::strcmp(a, "center") || !std::strcmp(a, "centre"))
                    align = 1;
                else if (!std::strcmp(a, "right"))
                    align = 2;
                else if (std::strcmp(a, "left"))
                    luaL_argerror(L, idx, "align is \"left\", \"center\" or \"right\"");
            }
            lua_pop(L, 1);
            lua_getfield(L, idx, "width");
            if (!lua_isnil(L, -1))
                width = int(luaL_checkinteger(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, idx, "font");
            if (!lua_isnil(L, -1))
                font = int(luaL_checkinteger(L, -1));
            lua_pop(L, 1);
            luaL_argcheck(L, (font == 0 || font == 3) && width >= 0 && width <= 1000, idx, "font is 0 (text) or 3 (title); width 0 to 1000");
            if (withVars)
            {
                lua_getfield(L, idx, "vars");
                if (lua_isnil(L, -1))
                    lua_pop(L, 1);
                else
                {
                    varsIdx = lua_gettop(L);
                    nvars = checkVars(L, varsIdx, "g.text");
                }
            }
        }
        // g.text(textId, x, y [, opts]): a text of the mod (or the game) by its id, with {name} filled from opts.vars and "%s" the pet's name
        static int l_gText(lua_State *L)
        {
            drawGuard(L);
            const char *id = luaL_checkstring(L, 1);
            const int x = int(luaL_checkinteger(L, 2)), y = int(luaL_checkinteger(L, 3));
            int align, width, font, varsIdx, nvars;
            textOpts(L, 4, true, align, width, font, varsIdx, nvars);
            luaL_argcheck(L, idCharsOk(id), 1, "a text id");
            {
                DrawCmd d;
                d.kind = DrawCmd::Kind::Text;
                d.str = id;
                d.x = x;
                d.y = y;
                d.align = align;
                d.width = width;
                d.font = font;
                if (nvars > 0)
                    d.vars = readVars(L, varsIdx, nvars);
                self(L).sceneCmds_.push_back(std::move(d));
            }
            return 0;
        }
        // g.num(n, x, y [, opts]): a number (a score, a timer) in the dialogue font
        static int l_gNum(lua_State *L)
        {
            drawGuard(L);
            const lua_Number n = luaL_checknumber(L, 1);
            const int x = int(luaL_checkinteger(L, 2)), y = int(luaL_checkinteger(L, 3));
            int align, width, font, varsIdx, nvars;
            textOpts(L, 4, false, align, width, font, varsIdx, nvars);
            DrawCmd d;
            d.kind = DrawCmd::Kind::Num;
            d.num = n;
            d.x = x;
            d.y = y;
            d.align = align;
            d.width = width;
            d.font = font;
            self(L).sceneCmds_.push_back(std::move(d));
            return 0;
        }

        // ---- objects and NPCs in the current area ----
        static int coordArg(lua_State *L, int idx)
        {
            const lua_Integer v = luaL_checkinteger(L, idx);
            luaL_argcheck(L, v >= -100000 && v <= 100000, idx, "a position must be between -100000 and 100000");
            return int(v);
        }
        // object.spawn(objtypeId, x, y [, { reach = {rx, ry} }]) -> the new object's id, or nil for an unknown object type.
        // x, y are the object's feet. With a reach the pet can use it (Z within the box); Area.hooks(...).onInteract then
        // fires for it. The id is "<mod>:obj/s<n>" and is only valid until the pet leaves the area.
        static int l_oSpawn(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *type = luaL_checkstring(L, 1);
            const int x = coordArg(L, 2), y = coordArg(L, 3);
            int rx = 0, ry = 0;
            if (!lua_isnoneornil(L, 4))
            {
                luaL_checktype(L, 4, LUA_TTABLE);
                lua_getfield(L, 4, "reach");
                if (!lua_isnil(L, -1))
                {
                    luaL_checktype(L, -1, LUA_TTABLE);
                    lua_geti(L, -1, 1);
                    lua_geti(L, -2, 2);
                    rx = int(luaL_checkinteger(L, -2));
                    ry = int(luaL_checkinteger(L, -1));
                    luaL_argcheck(L, rx >= 1 && rx <= 1000 && ry >= 1 && ry <= 1000, 4, "reach must be {rx, ry} with both 1 to 1000");
                }
            }
            if (!h.api_.spawnObject || !idCharsOk(type) || h.curMod_.empty())
            {
                lua_pushnil(L);
                return 1;
            }
            const std::string id = h.curMod_ + ":obj/s" + std::to_string(h.nextSpawn_++);
            if (!h.api_.spawnObject(id, type, x, y, rx, ry))
            {
                lua_pushnil(L);
                return 1;
            }
            lua_pushstring(L, id.c_str());
            return 1;
        }
        // object.move(id, x, y) -> true if the object is in this area. Works on the area's own objects too.
        static int l_oMove(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int x = coordArg(L, 2), y = coordArg(L, 3);
            lua_pushboolean(L, h.api_.moveObject && idCharsOk(id) && h.api_.moveObject(id, x, y));
            return 1;
        }
        // object.setType(id, objtypeId) -> true if it was done: the object is drawn as another object type from now on (a flash, a pose, a door that opens), keeping its
        // place, reach and id. Works on the area's own objects too; the change lasts until the pet leaves the area. False for an object that is not here or a type nobody
        // made.
        static int l_oSetType(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const char *type = luaL_checkstring(L, 2);
            lua_pushboolean(L, h.api_.setObjectType && idCharsOk(id) && idCharsOk(type) && h.api_.setObjectType(id, type));
            return 1;
        }
        // object.remove(id) -> true if it was there. Gone until the pet leaves the area (the area's own objects come back then).
        static int l_oRemove(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.removeObject && idCharsOk(id) && h.api_.removeObject(id));
            return 1;
        }
        // npc.walkTo(npcId, x, y) -> true if the NPC is here and the walk began. The script now drives that NPC (until npc.release): it walks there with its own walking
        // animation (a stationary NPC walks too, with whatever art it has), and when it arrives it stands still. A new walkTo changes where it is going.
        static int l_nWalkTo(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int x = coordArg(L, 2), y = coordArg(L, 3);
            lua_pushboolean(L, h.api_.npcWalkTo && idCharsOk(id) && h.api_.npcWalkTo(id, x, y));
            return 1;
        }
        static int facingArg(lua_State *L, int i)
        {
            static const char *const names[] = {"left", "right", "up", "down"};
            const char *s = luaL_checkstring(L, i);
            for (int k = 0; k < 4; ++k)
                if (std::strcmp(s, names[k]) == 0)
                    return k;
            return luaL_argerror(L, i, "a facing: \"left\", \"right\", \"up\" or \"down\"");
        }
        // npc.face(npcId, "left" | "right" | "up" | "down") -> true if done: the NPC turns that way and stands still (the script drives it until npc.release).
        static int l_nFace(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int f = facingArg(L, 2);
            lua_pushboolean(L, h.api_.npcFace && idCharsOk(id) && h.api_.npcFace(id, f));
            return 1;
        }
        // npc.play(npcId, animId) -> true if done: shows that anim (an anim record of a mod, or one of the game's) on the NPC instead of its own, looping; nil or "" stops it.
        static int l_nPlay(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const char *anim = lua_isnoneornil(L, 2) ? "" : luaL_checkstring(L, 2);
            lua_pushboolean(L, h.api_.npcPlay && idCharsOk(id) && (!*anim || idCharsOk(anim)) && h.api_.npcPlay(id, anim));
            return 1;
        }
        // npc.stop(npcId) -> true if done: the NPC stands where it is (the script still drives it).
        static int l_nStop(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.npcStop && idCharsOk(id) && h.api_.npcStop(id));
            return 1;
        }
        // npc.release(npcId) -> true if done: the NPC goes back to its own behaviour (wandering, idling, tricks).
        static int l_nRelease(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.npcRelease && idCharsOk(id) && h.api_.npcRelease(id));
            return 1;
        }
        // npc.info(npcId) -> { x, y, facing ("left" ...), walking, scripted } or nil if the NPC is not here. What it is doing now (a change asked for a moment ago may not be
        // made yet).
        static int l_nInfo(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            int x = 0, y = 0, f = 3;
            bool walking = false, scripted = false;
            if (!h.api_.npcInfo || !idCharsOk(id) || !h.api_.npcInfo(id, x, y, f, walking, scripted))
            {
                lua_pushnil(L);
                return 1;
            }
            pushNpcInfo(L, x, y, f, walking, scripted); // (onto the state the script runs in: a hook with wait() is a coroutine)
            return 1;
        }
        static void pushNpcInfo(lua_State *L_, int x, int y, int f, bool walking, bool scripted)
        {
            static const char *const names[] = {"left", "right", "up", "down"};
            lua_createtable(L_, 0, 5);
            lua_pushinteger(L_, x);
            lua_setfield(L_, -2, "x");
            lua_pushinteger(L_, y);
            lua_setfield(L_, -2, "y");
            lua_pushstring(L_, names[f >= 0 && f < 4 ? f : 3]);
            lua_setfield(L_, -2, "facing");
            lua_pushboolean(L_, walking);
            lua_setfield(L_, -2, "walking");
            lua_pushboolean(L_, scripted);
            lua_setfield(L_, -2, "scripted");
        }
        // npc.spawn(npcId, x, y) -> true if that NPC (a record of the db) is now in this area at x, y. False for an unknown NPC, one that
        // is already here, or when the area is full. Its look and lines come from its record.
        static int l_nSpawn(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int x = coordArg(L, 2), y = coordArg(L, 3);
            lua_pushboolean(L, h.api_.spawnNpc && idCharsOk(id) && h.api_.spawnNpc(id, x, y));
            return 1;
        }
        // npc.move(npcId, x, y) -> true if the NPC is in this area. It starts over from the new spot (a wanderer's route follows it).
        static int l_nMove(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int x = coordArg(L, 2), y = coordArg(L, 3);
            lua_pushboolean(L, h.api_.moveNpc && idCharsOk(id) && h.api_.moveNpc(id, x, y));
            return 1;
        }
        // npc.remove(npcId) -> true if the NPC was in this area. Gone until the pet leaves the area.
        static int l_nRemove(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.removeNpc && idCharsOk(id) && h.api_.removeNpc(id));
            return 1;
        }

        // ---- HUD objectives ----
        // objective.set(id, { text = textId, item = itemId, need = n }): a line on the HUD, kept in the save until cleared. `text`
        // is a text id; `item` + `need` add a "have/need" counter of that item the player holds. At least one of text / item.
        // Setting an id again replaces it. The id must carry the mod's prefix, like flags. Returns false (and warns) for an
        // unknown text or item, or if too many objectives are up.
        static int l_objSet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const std::string &mod = h.curMod_;
            const bool prefixOk = !mod.empty() && std::strlen(id) > mod.size() + 1 && std::strncmp(id, mod.c_str(), mod.size()) == 0 && id[mod.size()] == ':';
            if (!prefixOk)
                return luaL_argerror(L, 1, lua_pushfstring(L, "objective ids must start with \"%s:\" (the mod's own prefix)", mod.c_str()));
            if (!idCharsOk(id))
                return luaL_argerror(L, 1, "objective id has a forbidden character (, = | or whitespace)");
            luaL_checktype(L, 2, LUA_TTABLE);
            lua_getfield(L, 2, "text");
            lua_getfield(L, 2, "item");
            lua_getfield(L, 2, "need");
            const char *text = lua_isnil(L, -3) ? "" : luaL_checkstring(L, -3);
            const char *item = lua_isnil(L, -2) ? "" : luaL_checkstring(L, -2);
            const lua_Integer need = lua_isnil(L, -1) ? (*item ? 1 : 0) : luaL_checkinteger(L, -1);
            if (!*text && !*item)
                return luaL_error(L, "objective.set: give a text, an item, or both");
            if ((*text && !idCharsOk(text)) || (*item && !idCharsOk(item)))
                return luaL_error(L, "objective.set: text and item ids cannot contain , = | or whitespace");
            if (*item && (need < 1 || need > 99))
                return luaL_error(L, "objective.set: need must be 1 to 99");
            if (!*item && need != 0)
                return luaL_error(L, "objective.set: need only goes with an item");
            lua_pushboolean(L, h.api_.setObjective && h.api_.setObjective(id, text, item, int(need)));
            return 1;
        }
        // objective.clear(id) -> true if it was up.
        static int l_objClear(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.clearObjective && idCharsOk(id) && h.api_.clearObjective(id));
            return 1;
        }
        // objective.has(id) -> boolean
        static int l_objHas(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.hasObjective && idCharsOk(id) && h.api_.hasObjective(id));
            return 1;
        }

        // ---- side quests and counters ----
        // quest.state(id) -> "idle" | "active" | "done" (nil if no side quest has that id); quest.exists(id); quest.start(id) -> true if it was idle and now runs (the offer rules
        // are skipped: a script decides); quest.complete(id) -> true if it is running (it ends on the game's next tick, once no dialogue is open: the items go, the
        // reward is paid, onQuestComplete fires); quest.abandon(id) -> true if it was running (back to idle, nothing paid); quest.active() -> a list of the running ids.
        static int l_qState(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const std::string st = h.api_.sideState && idCharsOk(id) ? h.api_.sideState(id) : std::string();
            if (st.empty())
                lua_pushnil(L);
            else
                lua_pushstring(L, st.c_str());
            return 1;
        }
        static int l_qExists(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.sideState && idCharsOk(id) && !h.api_.sideState(id).empty());
            return 1;
        }
        static int l_qStart(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.sideStart && idCharsOk(id) && h.api_.sideStart(id));
            return 1;
        }
        static int l_qComplete(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.sideComplete && idCharsOk(id) && h.api_.sideComplete(id));
            return 1;
        }
        static int l_qAbandon(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.sideAbandon && idCharsOk(id) && h.api_.sideAbandon(id));
            return 1;
        }
        // quest.info(id) -> nil for an unknown id, else { id, state, giver, receiver (npc ids), turn_in, offer_text, complete_text (text ids), reward_money, time_limit, time_left
        // (seconds, nil without a limit), objectives = { { kind = "item" | "flag" | "counter", item / flag / counter, text (a text id, may be nil), have, need, done }, ... } }:
        // what a mod's own quest log draws (a scene's onDraw, or an onHud).
        static int l_qInfo(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            SideQuestInfo q;
            if (h.api_.sideInfo && idCharsOk(id))
                q = h.api_.sideInfo(id);
            if (!q.found)
            {
                lua_pushnil(L);
                return 1;
            }
            auto str = [&](const char *k, const std::string &v)
            {
                if (v.empty())
                    return;
                lua_pushstring(L, v.c_str());
                lua_setfield(L, -2, k);
            };
            lua_newtable(L);
            str("id", q.id);
            str("state", q.state);
            str("giver", q.giver);
            str("receiver", q.receiver);
            str("turn_in", q.turnIn);
            str("offer_text", q.offerText);
            str("complete_text", q.completeText);
            lua_pushinteger(L, q.rewardMoney);
            lua_setfield(L, -2, "reward_money");
            if (q.timeLimit > 0)
            {
                lua_pushnumber(L, q.timeLimit);
                lua_setfield(L, -2, "time_limit");
                lua_pushnumber(L, q.timeLeft);
                lua_setfield(L, -2, "time_left");
            }
            lua_createtable(L, int(q.objectives.size()), 0);
            for (size_t i = 0; i < q.objectives.size(); ++i)
            {
                const SideQuestInfo::Objective &o = q.objectives[i];
                lua_newtable(L);
                str("kind", o.kind);
                str("item", o.item);
                str("flag", o.flag);
                str("counter", o.counter);
                str("text", o.text);
                lua_pushinteger(L, o.have);
                lua_setfield(L, -2, "have");
                lua_pushinteger(L, o.need);
                lua_setfield(L, -2, "need");
                lua_pushboolean(L, o.done);
                lua_setfield(L, -2, "done");
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            lua_setfield(L, -2, "objectives");
            return 1;
        }
        static int l_qActive(lua_State *L)
        {
            ScriptHost &h = self(L);
            const std::vector<std::string> ids = h.api_.sideActive ? h.api_.sideActive() : std::vector<std::string>();
            lua_createtable(L, int(ids.size()), 0);
            for (size_t i = 0; i < ids.size(); ++i)
            {
                lua_pushstring(L, ids[i].c_str());
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            return 1;
        }
        // counter.get(name) -> number (0 if never set; any counter can be read). counter.set(name, n) / counter.add(name, n) -> the new value; a script may only write counters under
        // its own mod prefix ("mymod:slimes"), like flags. Counters are saved with the pet. A side quest's `counter` objective watches one.
        static void counterName(lua_State *L, ScriptHost &h, const char *name, bool write)
        {
            if (write)
            {
                const std::string &mod = h.curMod_;
                const bool prefixOk = !mod.empty() && std::strlen(name) > mod.size() + 1 && std::strncmp(name, mod.c_str(), mod.size()) == 0 && name[mod.size()] == ':';
                if (!prefixOk)
                    luaL_argerror(L, 1, lua_pushfstring(L, "counter names must start with \"%s:\" (the mod's own prefix)", mod.c_str()));
            }
            if (!idCharsOk(name))
                luaL_argerror(L, 1, "counter name has a forbidden character (, = | or whitespace)");
        }
        static int l_ctGet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            counterName(L, h, name, false);
            lua_pushinteger(L, h.api_.counterGet ? h.api_.counterGet(name) : 0);
            return 1;
        }
        static int l_ctSet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            const lua_Integer n = luaL_checkinteger(L, 2);
            counterName(L, h, name, true);
            const int v = int(std::clamp<lua_Integer>(n, 0, 99999));
            if (h.api_.counterSet)
                h.api_.counterSet(name, v);
            lua_pushinteger(L, v);
            return 1;
        }
        static int l_ctAdd(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            const lua_Integer n = luaL_optinteger(L, 2, 1);
            counterName(L, h, name, true);
            const int cur = h.api_.counterGet ? h.api_.counterGet(name) : 0;
            const int v = int(std::clamp<lua_Integer>(cur + n, 0, 99999));
            if (h.api_.counterSet)
                h.api_.counterSet(name, v);
            lua_pushinteger(L, v);
            return 1;
        }

        // ---- the pet in the walking world ----
        // player.startActivity(kind [, level]) -> true if it started. kind: "feed" (the pet eats), "wash", "potion" (the colour potion's startled reaction), "bark" (its call), "question"
        // (the "?" bubble), "trick" (level 1..3: the pet performs it), "colour" (the colour machine). false while the pet is busy with something else, or in a room. System "pet.activity" then
        // sees each step of it.
        static int l_petStartActivity(lua_State *L)
        {
            ScriptHost &h = self(L);
            const std::string kind = luaL_checkstring(L, 1);
            const lua_Integer level = luaL_optinteger(L, 2, 1);
            lua_pushboolean(L, h.api_.startActivity && h.api_.startActivity(kind, int(level)));
            return 1;
        }
        // player.think(kind) -> true if the bubble went up ("hungry", "sick", "tired" or "mood"); false if one is already up, or in a room, or the kind is unknown
        static int l_petThink(lua_State *L)
        {
            ScriptHost &h = self(L);
            const std::string kind = luaL_checkstring(L, 1);
            lua_pushboolean(L, h.api_.think && h.api_.think(kind));
            return 1;
        }
        // player.pos() -> x, y (the pet's feet in the area, pixels), or nil when there is no pet in the world (a house room, a scene).
        static int l_petPos(lua_State *L)
        {
            ScriptHost &h = self(L);
            int x = 0, y = 0;
            if (!h.api_.getPetPos || !h.api_.getPetPos(x, y))
            {
                lua_pushnil(L);
                return 1;
            }
            lua_pushinteger(L, x);
            lua_pushinteger(L, y);
            return 2;
        }
        // player.posF() -> x, y as numbers with fractions: inside an onFineTick the pet moved smoothly through the step; elsewhere the same as player.pos().
        static int l_petPosF(lua_State *L)
        {
            ScriptHost &h = self(L);
            if (h.havePetF_)
            {
                lua_pushnumber(L, h.petF_[0]);
                lua_pushnumber(L, h.petF_[1]);
                return 2;
            }
            return l_petPos(L);
        }
        // world.setRate(hz) -> the rate you will get: how many times a second the onFineTick hooks run, 30 (the default) to 240 in steps of 30. It is what this mod asks for; the
        // player's Mod Tick Rate setting (Options, Game page) caps it, so 60 is the usual ceiling. Read ctx.dt and ctx.rate rather than assuming.
        static int l_worldSetRate(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Number hz = luaL_checknumber(L, 1);
            luaL_argcheck(L, hz >= 1 && hz <= 100000, 1, "a rate in steps a second (30 to 240)");
            h.fineAsk_[h.curMod_] = std::clamp(int(std::lround(hz / 30.0)), 1, 8) * 30;
            lua_pushinteger(L, h.fineRate());
            return 1;
        }
        // player.setPos(x, y) -> true if it was done. The pet is put there at once (no walk, no fade); the game keeps it inside the area.
        static int l_petSetPos(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Integer x = luaL_checkinteger(L, 1), y = luaL_checkinteger(L, 2);
            if (x < -100000 || x > 100000 || y < -100000 || y > 100000)
                return luaL_error(L, "player.setPos: the position is out of range");
            lua_pushboolean(L, h.api_.setPetPos && h.api_.setPetPos(int(x), int(y)));
            return 1;
        }
        // player.lock([what]): "move" (the pet stands still), "actions" (Z and X do nothing in the world: it cannot talk, dig or open the menu; a
        // script reads the keys from onTick's ctx.input), or "all" (the default). player.unlock() frees it. Changing area frees it too.
        static int l_petLock(lua_State *L)
        {
            ScriptHost &h = self(L);
            const std::string w = luaL_optstring(L, 1, "all");
            if (w != "move" && w != "actions" && w != "all")
                return luaL_argerror(L, 1, "lock what? \"move\", \"actions\" or \"all\"");
            if (h.api_.lockPet)
                h.api_.lockPet(w == "move" ? 1 : w == "actions" ? 2 : 3);
            return 0;
        }
        static int l_petUnlock(lua_State *L)
        {
            ScriptHost &h = self(L);
            if (h.api_.unlockPet)
                h.api_.unlockPet();
            return 0;
        }
        // player.react(kind) -> true if the animation started. kind: "happy", "excited", "shocked", "sad" (the pet's own reaction animations; it must not
        // be busy with another one).
        static int l_petReact(lua_State *L)
        {
            ScriptHost &h = self(L);
            static const std::vector<std::string> names = {"happy", "excited", "shocked", "sad"};
            const std::string k = luaL_checkstring(L, 1);
            int kind = -1;
            for (size_t i = 0; i < names.size(); ++i)
                if (names[i] == k)
                    kind = int(i);
            if (kind < 0)
                return luaL_argerror(L, 1, "react how? \"happy\", \"excited\", \"shocked\" or \"sad\"");
            lua_pushboolean(L, h.api_.petReact && h.api_.petReact(kind));
            return 1;
        }
        // player.play(anim [, { loop = false, rate = 14, next = { anim, ... } }]) -> true if the animation started. `anim` is an anim record of a mod ("mymod:anim/swing": PNG
        // frames, drawn as they are, not recoloured), one of the game's by number or id (34, "base:anim/34": drawn in the pet's colours), or a role of the pet's species
        // (a word with no colon: "sit", "eat", "dig", "bark", "sleep", "idle", "walk_up" ... see the doc): original art, so it looks like the game. Once it plays through and
        // the `next` ones, the pet is idle again; with loop = true it plays until player.stopAnim(), the pet walks off, or another animation starts. False while the pet is busy.
        static int l_petPlay(lua_State *L)
        {
            ScriptHost &h = self(L);
            auto number = [&](int i) -> int
            {
                if (lua_type(L, i) == LUA_TNUMBER)
                {
                    const lua_Integer n = luaL_checkinteger(L, i);
                    luaL_argcheck(L, n >= 0 && n <= 0x2ff, i, "a game animation number (0 to 767), a mod anim id or a role like \"sit\"");
                    return int(n);
                }
                const char *w = luaL_checkstring(L, i);
                const int n = h.api_.petAnimNumber && idCharsOk(w) ? h.api_.petAnimNumber(w) : -1;
                luaL_argcheck(L, n >= 0, i, "no such animation (a mod's anim id, \"base:anim/34\", or a role of the pet like \"sit\")");
                return n;
            };
            const int first = number(1);
            bool loop = false;
            int rate = 14;
            std::vector<int> next;
            if (!lua_isnoneornil(L, 2))
            {
                luaL_checktype(L, 2, LUA_TTABLE);
                lua_getfield(L, 2, "loop");
                loop = lua_toboolean(L, -1);
                lua_getfield(L, 2, "rate");
                if (!lua_isnil(L, -1))
                {
                    const lua_Integer r = luaL_checkinteger(L, -1);
                    luaL_argcheck(L, r >= 1 && r <= 60, 2, "rate is frames a second, 1 to 60");
                    rate = int(r);
                }
                lua_getfield(L, 2, "next");
                if (!lua_isnil(L, -1))
                {
                    luaL_checktype(L, -1, LUA_TTABLE);
                    const int n = int(lua_rawlen(L, -1));
                    luaL_argcheck(L, n <= 16, 2, "next: at most 16 animations");
                    for (int i = 1; i <= n; ++i)
                    {
                        lua_rawgeti(L, -1, i);
                        next.push_back(number(lua_gettop(L)));
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 3);
            }
            lua_pushboolean(L, h.api_.petPlay && h.api_.petPlay(first, loop, rate, next));
            return 1;
        }
        // player.stopAnim(): the pet goes back to its idle.
        static int l_petStopAnim(lua_State *L)
        {
            ScriptHost &h = self(L);
            if (h.api_.petStopAnim)
                h.api_.petStopAnim();
            return 0;
        }
        // player.playing() -> true while one of the pet's animations (not its idle or its walk) is on: use it to wait for a play to finish.
        static int l_petPlaying(lua_State *L)
        {
            ScriptHost &h = self(L);
            lua_pushboolean(L, h.api_.petPlaying && h.api_.petPlaying());
            return 1;
        }
        // area.go(areaId, x, y) -> true if the trip started: the screen fades out, the pet lands at x, y of that area (any area of the game or a
        // mod's), and Area.hooks onLeave / onEnter fire as for a door. False for an unknown area or while another trip is on.
        static int l_areaGo(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const lua_Integer x = luaL_checkinteger(L, 2), y = luaL_checkinteger(L, 3);
            if (x < 0 || x > 100000 || y < 0 || y > 100000)
                return luaL_error(L, "area.go: the position is out of range");
            lua_pushboolean(L, idCharsOk(id) && h.api_.travel && h.api_.travel(id, int(x), int(y)));
            return 1;
        }
        // area.current() -> the id of the area the pet is in.
        static int l_areaCurrent(lua_State *L)
        {
            ScriptHost &h = self(L);
            lua_pushstring(L, h.api_.currentArea ? h.api_.currentArea().c_str() : "");
            return 1;
        }
        // area.walkable(x, y) -> true if the pet could stand at that spot (pixels, the feet): ground the game lets it walk on, no object in the way, inside the
        // area. For a script that moves things itself (a boss, a bullet) and wants them to respect the walls.
        static int l_areaWalkable(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Integer x = luaL_checkinteger(L, 1), y = luaL_checkinteger(L, 2);
            lua_pushboolean(L, x >= -100000 && x <= 100000 && y >= -100000 && y <= 100000 && h.api_.walkable && h.api_.walkable(int(x), int(y)));
            return 1;
        }
        // area.size() -> width, height of the area the pet is in, in pixels (nil when there is none).
        static int l_areaSize(lua_State *L)
        {
            ScriptHost &h = self(L);
            int w = 0, ht = 0;
            if (!h.api_.areaSize || !h.api_.areaSize(w, ht))
            {
                lua_pushnil(L);
                return 1;
            }
            lua_pushinteger(L, w);
            lua_pushinteger(L, ht);
            return 2;
        }
        // ---- the camera ----
        static void camStart(ScriptHost &h)
        {
            Cam &c = h.cam_;
            if (c.active)
                return;
            int px = 0, py = 0;
            if (h.api_.getPetPos)
                h.api_.getPetPos(px, py);
            c = Cam{};
            c.active = true;
            c.x = c.px = c.tx = px;
            c.y = c.py = c.ty = py - 40;
        }
        // camera.focus(x, y [, steps = 0]): put the camera's middle on that spot of the area (pixels), over `steps` game steps (30 a second; 0 = at once). It stays there until
        // camera.release(); the pet can walk off screen. The view keeps inside the area. Changing area ends it.
        static int l_camFocus(lua_State *L)
        {
            ScriptHost &h = self(L);
            const double x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2);
            const lua_Integer n = luaL_optinteger(L, 3, 0);
            if (!(std::fabs(x) <= 100000) || !(std::fabs(y) <= 100000) || n < 0 || n > 1800)
                return luaL_error(L, "camera.focus(x, y [, steps]): x and y within 100000 and steps 0 to 1800");
            camStart(h);
            h.cam_.follow.clear();
            h.cam_.releasing = false;
            h.cam_.tx = x;
            h.cam_.ty = y;
            h.cam_.left = int(n);
            return 0;
        }
        // camera.follow(npcId [, steps = 0]) -> true if that NPC is in this area: the camera follows it until camera.release(); `steps` is the time to swing over to it.
        static int l_camFollow(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const lua_Integer n = luaL_optinteger(L, 2, 0);
            if (!idCharsOk(id) || n < 0 || n > 1800)
                return luaL_error(L, "camera.follow(npcId [, steps]): an npc id and steps 0 to 1800");
            int x = 0, y = 0, f = 0;
            bool w = false, s = false;
            if (!h.api_.npcInfo || !h.api_.npcInfo(id, x, y, f, w, s))
            {
                lua_pushboolean(L, false);
                return 1;
            }
            camStart(h);
            h.cam_.follow = id;
            h.cam_.releasing = false;
            h.cam_.tx = x;
            h.cam_.ty = y - 30;
            h.cam_.left = int(n);
            lua_pushboolean(L, true);
            return 1;
        }
        // camera.zoom(z [, steps = 0]): zoom the view (1 = as normal, 2 = twice as big, 0.5 = twice as far; 0.25 to 4) over `steps` steps. It holds until camera.release(); it
        // works with focus and follow, or alone (the camera then stays where it was).
        static int l_camZoom(lua_State *L)
        {
            ScriptHost &h = self(L);
            const double z = luaL_checknumber(L, 1);
            const lua_Integer n = luaL_optinteger(L, 2, 0);
            if (!(z >= 0.25 && z <= 4) || n < 0 || n > 1800)
                return luaL_error(L, "camera.zoom(z [, steps]): z 0.25 to 4 and steps 0 to 1800");
            camStart(h);
            h.cam_.tz = z;
            h.cam_.left = int(n);
            return 0;
        }
        // camera.release([steps = 0]): the camera goes back to the pet (and zoom 1) over `steps` steps, then the game's own camera is back.
        static int l_camRelease(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Integer n = luaL_optinteger(L, 1, 0);
            if (n < 0 || n > 1800)
                return luaL_error(L, "camera.release([steps]): steps 0 to 1800");
            if (!h.cam_.active)
                return 0;
            h.cam_.follow.clear();
            h.cam_.releasing = true;
            h.cam_.tz = 1;
            h.cam_.left = int(n);
            if (n == 0)
                h.cam_.active = false;
            return 0;
        }
        // camera.state() -> { x, y, zoom, following } while a script holds the camera, else nil.
        static int l_camState(lua_State *L)
        {
            ScriptHost &h = self(L);
            if (!h.cam_.active)
            {
                lua_pushnil(L);
                return 1;
            }
            lua_createtable(L, 0, 4);
            lua_pushnumber(L, h.cam_.x);
            lua_setfield(L, -2, "x");
            lua_pushnumber(L, h.cam_.y);
            lua_setfield(L, -2, "y");
            lua_pushnumber(L, h.cam_.z);
            lua_setfield(L, -2, "zoom");
            if (h.cam_.follow.empty())
                lua_pushnil(L);
            else
                lua_pushstring(L, h.cam_.follow.c_str());
            lua_setfield(L, -2, "following");
            return 1;
        }
        // camera.shake(): the camera shake of a belly flop.
        static int l_camShake(lua_State *L)
        {
            ScriptHost &h = self(L);
            if (h.api_.cameraShake)
                h.api_.cameraShake();
            return 0;
        }

        // ---- shops ----
        // shop.stock(shop) -> { {item = id, count = n}, ... } in the order the shop lists them, or nil for no such shop.
        static int l_shopStock(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *shop = luaL_checkstring(L, 1);
            std::vector<ScriptApi::ShopLine> lines;
            if (!h.api_.shopStock || !idCharsOk(shop) || !h.api_.shopStock(shop, lines))
            {
                lua_pushnil(L);
                return 1;
            }
            lua_createtable(L, int(lines.size()), 0);
            for (size_t i = 0; i < lines.size(); ++i)
            {
                lua_createtable(L, 0, 2);
                lua_pushstring(L, lines[i].item.c_str());
                lua_setfield(L, -2, "item");
                lua_pushinteger(L, lines[i].count);
                lua_setfield(L, -2, "count");
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            return 1;
        }
        // shop.add(shop, item [, n = 1]) -> how many were put in (0: no such shop or item). A shop holds nine different items; one that is full gives up its
        // oldest.
        static int l_shopAdd(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *shop = luaL_checkstring(L, 1);
            const char *item = luaL_checkstring(L, 2);
            const lua_Integer n = luaL_optinteger(L, 3, 1);
            if (n < 1 || n > 99)
                return luaL_argerror(L, 3, "the number must be 1 to 99");
            lua_pushinteger(L, h.api_.shopAdd && idCharsOk(shop) && idCharsOk(item) ? h.api_.shopAdd(shop, item, int(n)) : 0);
            return 1;
        }
        // shop.remove(shop, item) -> true if it was in the shop's stock.
        static int l_shopRemove(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *shop = luaL_checkstring(L, 1);
            const char *item = luaL_checkstring(L, 2);
            lua_pushboolean(L, h.api_.shopRemove && idCharsOk(shop) && idCharsOk(item) && h.api_.shopRemove(shop, item));
            return 1;
        }
        // shop.restock([shop]) -> true if it did something: one more weighted pick of the shop's table, for one shop or all.
        static int l_shopRestock(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *shop = luaL_optstring(L, 1, "");
            lua_pushboolean(L, h.api_.shopRestock && (!*shop || idCharsOk(shop)) && h.api_.shopRestock(shop));
            return 1;
        }

        // ---- pet stats ----
        // The stat name argument is checked against `names` first; an unknown name is a script error that lists the
        // valid ones (a typo like "hungr" would otherwise silently do nothing). Plain C values only until the check.
        static const char *statArg(lua_State *L, int idx, const std::vector<std::string> &names)
        {
            const char *s = luaL_checkstring(L, idx);
            for (const std::string &n : names)
                if (n == s)
                    return s;
            luaL_Buffer b; // Lua-owned memory: no std::string may be alive when luaL_argerror unwinds
            luaL_buffinit(L, &b);
            for (size_t i = 0; i < names.size(); ++i)
            {
                if (i)
                    luaL_addstring(&b, ", ");
                luaL_addstring(&b, names[i].c_str());
            }
            luaL_pushresult(&b);
            luaL_argerror(L, idx, lua_pushfstring(L, "unknown stat \"%s\" (valid: %s)", s, lua_tostring(L, -1)));
            return s; // not reached
        }
        // optional delta argument: an integer -9999..9999
        static int deltaArg(lua_State *L, int idx)
        {
            const lua_Integer n = luaL_checkinteger(L, idx);
            luaL_argcheck(L, n >= -9999 && n <= 9999, idx, "amount must be between -9999 and 9999");
            return int(n);
        }
        // player.care(stat) -> current value 0..100. Stats: hunger, health, happiness, tiredness, cleanliness
        // (all "higher is better").
        static int l_pCare(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *stat = statArg(L, 1, careStatNames());
            lua_pushinteger(L, h.api_.getCare ? h.api_.getCare(stat) : 0);
            return 1;
        }
        // player.adjustCare(stat, amount) -> the change actually made (clamped to 0..100; the game ignores a negative
        // change until 4 quests are done)
        static int l_pAdjustCare(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *stat = statArg(L, 1, careStatNames());
            const int delta = deltaArg(L, 2);
            lua_pushinteger(L, h.api_.adjustCare ? h.api_.adjustCare(stat, delta) : 0);
            return 1;
        }
        // player.personality(stat) -> current value 0..9999. Stats: halos, pitchforks, stars, lightbulbs
        static int l_pPersonality(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *stat = statArg(L, 1, personalityStatNames());
            lua_pushinteger(L, h.api_.getPersonality ? h.api_.getPersonality(stat) : 0);
            return 1;
        }
        // player.adjustPersonality(stat, amount) -> the change actually made (clamped to 0..9999)
        static int l_pAdjustPersonality(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *stat = statArg(L, 1, personalityStatNames());
            const int delta = deltaArg(L, 2);
            lua_pushinteger(L, h.api_.adjustPersonality ? h.api_.adjustPersonality(stat, delta) : 0);
            return 1;
        }

        // ---- say ----
        // say(textId [, vars]) -> true if the text exists and was queued, false if the id is unknown.
        // The text is a TextDef id (never a raw string), so all of a mod's text stays in its text records. In the text,
        // "%s" is the pet's name (as in NPC lines) and {name} is filled from `vars`, e.g. say("m:str/found", {item = "pie"}).
        // The box is shown after the hook returns, one box per call, in order. It is meant for hooks that take over
        // (return false); if the game's own dialogue opens right after the hook, the text is shown once that one closes.
        // Pass 1 of reading the `vars` table argument of say / ask: check it using plain C values only (a Lua error unwinds
        // with longjmp, so no std::string may exist yet). Returns the number of variables.
        static int checkVars(lua_State *L, int idx, const char *who)
        {
            int nvars = 0;
            if (!lua_isnoneornil(L, idx))
            {
                luaL_checktype(L, idx, LUA_TTABLE);
                lua_pushnil(L);
                while (lua_next(L, idx))
                {
                    if (lua_type(L, -2) != LUA_TSTRING)
                        luaL_error(L, "%s: variable names must be strings", who);
                    const char *key = lua_tostring(L, -2);
                    const size_t klen = std::strlen(key);
                    if (klen == 0 || klen > 32 || std::strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != klen)
                        luaL_error(L, "%s: variable name '%s' must be 1-32 letters, digits or _", who, key);
                    const int t = lua_type(L, -1);
                    if (t != LUA_TSTRING && t != LUA_TNUMBER)
                        luaL_error(L, "%s: the value of '%s' must be a string or a number", who, key);
                    if (t == LUA_TSTRING && lua_rawlen(L, -1) > 200)
                        luaL_error(L, "%s: the value of '%s' is longer than 200 characters", who, key);
                    if (++nvars > 16)
                        luaL_error(L, "%s: at most 16 variables", who);
                    lua_pop(L, 1);
                }
            }
            return nvars;
        }
        // Pass 2: nothing here can raise a Lua error.
        static ScriptApi::SayVars readVars(lua_State *L, int idx, int nvars)
        {
            ScriptApi::SayVars vars;
            if (nvars > 0)
            {
                lua_pushnil(L);
                while (lua_next(L, idx))
                {
                    lua_pushvalue(L, -1); // convert a copy: converting the table's own value would change it
                    size_t len = 0;
                    const char *v = lua_tolstring(L, -1, &len);
                    vars.emplace_back(lua_tostring(L, -3), std::string(v, len));
                    lua_pop(L, 2); // the copy and the value; the key stays for lua_next
                }
            }
            return vars;
        }

        // The third argument of say / ask: { portrait = "mymod:npc/baker" } shows that npc's portrait in the box. (Checked before anything with a destructor is alive.)
        static void checkSayOpts(lua_State *L, int idx, const char *who)
        {
            if (lua_isnoneornil(L, idx))
                return;
            luaL_checktype(L, idx, LUA_TTABLE);
            lua_getfield(L, idx, "portrait");
            const bool ok = lua_isnil(L, -1) || (lua_type(L, -1) == LUA_TSTRING && idCharsOk(lua_tostring(L, -1)));
            lua_pop(L, 1);
            if (!ok)
                luaL_error(L, "%s: 'portrait' must be an npc id", who);
            lua_getfield(L, idx, "speaker");
            const bool sp = lua_isnil(L, -1) || lua_isboolean(L, -1) || (lua_type(L, -1) == LUA_TSTRING && idCharsOk(lua_tostring(L, -1)));
            lua_pop(L, 1);
            if (!sp)
                luaL_error(L, "%s: 'speaker' must be true (the portrait's npc) or an npc id", who);
        }
        // speaker = true: the portrait's npc; speaker = "npcId": that npc; the name leads the text.
        static std::string sayOptSpeaker(lua_State *L, int idx, const std::string &portrait)
        {
            std::string p;
            if (!lua_isnoneornil(L, idx))
            {
                lua_getfield(L, idx, "speaker");
                if (lua_type(L, -1) == LUA_TSTRING)
                    p = lua_tostring(L, -1);
                else if (lua_toboolean(L, -1))
                    p = portrait;
                lua_pop(L, 1);
            }
            return p;
        }
        static std::string sayOptPortrait(lua_State *L, int idx)
        {
            std::string p;
            if (!lua_isnoneornil(L, idx))
            {
                lua_getfield(L, idx, "portrait");
                if (lua_type(L, -1) == LUA_TSTRING)
                    p = lua_tostring(L, -1);
                lua_pop(L, 1);
            }
            return p;
        }
        static int l_say(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int nvars = checkVars(L, 2, "say");
            checkSayOpts(L, 3, "say");
            bool shown = false;
            {
                const ScriptApi::SayVars vars = readVars(L, 2, nvars);
                h.sayPortrait_ = sayOptPortrait(L, 3);
                h.saySpeaker_ = sayOptSpeaker(L, 3, h.sayPortrait_);
                shown = h.api_.say && h.api_.say(id, vars);
                h.sayPortrait_.clear();
                h.saySpeaker_.clear();
            }
            lua_pushboolean(L, shown);
            return 1;
        }
        static int dbGetImpl(lua_State *L, const char *kind)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            ScriptApi::DbRow row;
            if (!h.api_.dbGet || !idCharsOk(id) || !h.api_.dbGet(kind, id, row))
            {
                lua_pushnil(L);
                return 1;
            }
            lua_createtable(L, 0, int(row.size()));
            for (const auto &kv : row)
            {
                if (const long long *n = std::get_if<long long>(&kv.second))
                    lua_pushinteger(L, lua_Integer(*n));
                else if (const bool *b = std::get_if<bool>(&kv.second))
                    lua_pushboolean(L, *b);
                else
                    lua_pushstring(L, std::get<std::string>(kv.second).c_str());
                lua_setfield(L, -2, kv.first.c_str());
            }
            return 1;
        }
        // db.item(itemId) -> { id, mod, name, plural, type, price, maxQty } (name and plural are the texts, not text ids), or nil for an unknown item. The data as it is after every mod.
        static int l_dbItem(lua_State *L) { return dbGetImpl(L, "item"); }
        // db.npc(npcId) -> { id, mod, name, area (an area id), x, y, stationary, species, halos, pitchforks, stars, lightbulbs, befriendOdds, questMin, questMax }, or nil. Where it starts, not where it is now (npc.info has that).
        static int l_dbNpc(lua_State *L) { return dbGetImpl(L, "npc"); }
        // db.area(areaId) -> { id, mod, name, width, height (pixels), diggable, music, objects }, or nil for an unknown area.
        static int l_dbArea(lua_State *L) { return dbGetImpl(L, "area"); }
        // db.species(speciesId) -> { id, mod, defaultPalette, ownIllness, health, hunger, happiness, cleanliness, tiredness (what a new pet starts with), moneyMin, moneyMax, starterRoom }, or nil.
        static int l_dbSpecies(lua_State *L) { return dbGetImpl(L, "species"); }
        // db.list(kind) -> { id, ... } every id of that kind: "item", "npc", "area" or "species" (the game's and every mod's). Any other kind is an error.
        static int l_dbList(lua_State *L)
        {
            ScriptHost &h = self(L);
            const std::string kind = luaL_checkstring(L, 1);
            if (kind != "item" && kind != "npc" && kind != "area" && kind != "species")
                return luaL_argerror(L, 1, "the kind must be \"item\", \"npc\", \"area\" or \"species\"");
            const std::vector<std::string> ids = h.api_.dbList ? h.api_.dbList(kind) : std::vector<std::string>{};
            lua_createtable(L, int(ids.size()), 0);
            for (size_t i = 0; i < ids.size(); ++i)
            {
                lua_pushstring(L, ids[i].c_str());
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            return 1;
        }
        // text.get(textId [, vars]) -> the text as a string ({names} filled, the pet's name in), or nil for an unknown id
        static int l_textGet(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *id = luaL_checkstring(L, 1);
            const int nvars = checkVars(L, 2, "text.get");
            std::string out;
            bool ok = false;
            {
                const ScriptApi::SayVars vars = readVars(L, 2, nvars);
                ok = h.api_.textGet && h.api_.textGet(id, vars, out);
            }
            if (!ok)
            {
                lua_pushnil(L);
                return 1;
            }
            lua_pushlstring(L, out.data(), out.size());
            return 1;
        }

        // ask(textId [, vars]) -> true for Yes, false for No. Only inside a hook (it waits for the answer; the hook has taken
        // over). An unknown text id warns and returns false at once. The box comes after any say() boxes queued before it.
        // The work is in askQueue so that nothing with a destructor is alive when lua_yield unwinds the C stack.
        static bool askQueue(lua_State *L, ScriptHost &h)
        {
            const char *id = lua_tostring(L, 1);
            const int nvars = checkVars(L, 2, "ask");
            checkSayOpts(L, 3, "ask");
            const ScriptApi::SayVars vars = readVars(L, 2, nvars);
            h.sayPortrait_ = sayOptPortrait(L, 3);
            h.saySpeaker_ = sayOptSpeaker(L, 3, h.sayPortrait_);
            Routine *r = h.routineFor(L);
            if (!r || !h.api_.ask)
            {
                h.sayPortrait_.clear();
                h.saySpeaker_.clear();
                return false;
            }
            const int rid = r->id;
            ScriptHost *hp = &h;
            const bool queued = h.api_.ask(id, vars, [hp, rid](bool yes)
                                           { hp->answerRoutine(rid, yes); });
            h.sayPortrait_.clear();
            h.saySpeaker_.clear();
            if (!queued)
                return false;
            r->wait = Wait::Asking; // (the answer cannot come before this function returns: the box is only queued)
            return true;
        }
        static int l_ask(lua_State *L)
        {
            if (!lua_isyieldable(L))
                return luaL_error(L, "ask can only be used inside a hook");
            luaL_checkstring(L, 1);
            if (!askQueue(L, self(L)))
            {
                lua_pushboolean(L, 0);
                return 1;
            }
            return lua_yield(L, 0); // resumed with the answer as ask's result
        }

        // wait(ticks): pause the hook for 1..1800 game ticks (30 per second), then carry on. The game goes on meanwhile.
        static int l_wait(lua_State *L)
        {
            if (!lua_isyieldable(L))
                return luaL_error(L, "wait can only be used inside a hook");
            const lua_Integer n = luaL_checkinteger(L, 1);
            if (n < 1 || n > 1800)
                return luaL_error(L, "wait: ticks must be 1 to 1800 (30 ticks are one second)");
            if (Routine *r = self(L).routineFor(L))
            {
                r->wait = Wait::Ticks;
                r->ticks = int(n);
            }
            return lua_yield(L, 0);
        }

        // ---- money and illness ----
        // player.money() -> the player's money (0..99999)
        static int l_pMoney(lua_State *L)
        {
            ScriptHost &h = self(L);
            lua_pushinteger(L, h.api_.getMoney ? h.api_.getMoney() : 0);
            return 1;
        }
        // player.adjustMoney(amount) -> the change actually made (money stays within 0..99999)
        static int l_pAdjustMoney(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Integer n = luaL_checkinteger(L, 1);
            luaL_argcheck(L, n >= -99999 && n <= 99999, 1, "amount must be between -99999 and 99999");
            lua_pushinteger(L, h.api_.adjustMoney ? h.api_.adjustMoney(int(n)) : 0);
            return 1;
        }
        // player.tricks() -> the mask of tricks the pet knows (bit 0 = trick 1 .. bit 2 = trick 3)
        static int l_pTricks(lua_State *L)
        {
            ScriptHost &h = self(L);
            lua_pushinteger(L, h.api_.getTricks ? h.api_.getTricks() : 0);
            return 1;
        }
        // player.setTricks(mask): which tricks the pet knows, in any order (0..7)
        static int l_pSetTricks(lua_State *L)
        {
            ScriptHost &h = self(L);
            const lua_Integer m = luaL_checkinteger(L, 1);
            luaL_argcheck(L, m >= 0 && m <= 7, 1, "mask must be 0..7 (bit 0 = trick 1, bit 1 = trick 2, bit 2 = trick 3)");
            if (h.api_.setTricks)
                h.api_.setTricks(int(m));
            return 0;
        }
        // player.illness() -> the pet's illness id ("panda_pox", ...), or nil when healthy
        static int l_pIllness(lua_State *L)
        {
            ScriptHost &h = self(L);
            const int ill = h.api_.getIllness ? h.api_.getIllness() : -1;
            const std::vector<std::string> &names = illnessNames();
            if (ill < 0 || ill >= int(names.size()))
                lua_pushnil(L);
            else
                lua_pushstring(L, names[size_t(ill)].c_str());
            return 1;
        }
        // player.setIllness(id): make the pet ill with that illness. An unknown id is a script error that lists them.
        static int l_pSetIllness(lua_State *L)
        {
            ScriptHost &h = self(L);
            const char *name = luaL_checkstring(L, 1);
            const std::vector<std::string> &names = illnessNames();
            for (size_t i = 0; i < names.size(); ++i)
                if (names[i] == name)
                {
                    if (h.api_.setIllness)
                        h.api_.setIllness(int(i));
                    return 0;
                }
            luaL_Buffer b; // Lua-owned memory: no std::string may be alive when luaL_argerror unwinds
            luaL_buffinit(L, &b);
            for (size_t i = 0; i < names.size(); ++i)
            {
                if (i)
                    luaL_addstring(&b, ", ");
                luaL_addstring(&b, names[i].c_str());
            }
            luaL_pushresult(&b);
            return luaL_argerror(L, 1, lua_pushfstring(L, "unknown illness \"%s\" (valid: %s)", name, lua_tostring(L, -1)));
        }
        // player.cure() -> true if the pet was ill (and is healthy now), false if it was already healthy
        static int l_pCure(lua_State *L)
        {
            ScriptHost &h = self(L);
            const bool ill = h.api_.getIllness && h.api_.getIllness() >= 0;
            if (ill && h.api_.setIllness)
                h.api_.setIllness(-1);
            lua_pushboolean(L, ill);
            return 1;
        }

        Mem mem_;
        lua_State *L_ = nullptr;
        ScriptApi api_;
        EngineRegistry *registry_ = nullptr;
        std::map<std::string, std::string> modSave_; // "<mod>.<key>" -> typed text ("i12", "n1.5", "btrue", "sabc")
        std::map<std::string, std::string> profile_; // the same for profile.* (kept for the whole game)
        bool profileDirty_ = false;
        std::map<std::string, Hook> npcHooks_;
        std::map<std::string, Hook> areaHooks_;
        std::map<std::string, Hook> sceneHooks_;
        std::map<std::string, Hook> itemHooks_;
        std::map<std::string, Hook> gameHooks_; // one table, under the id ""
        struct Cam
        {
            bool active = false, releasing = false;
            double x = 0, y = 0, z = 1, px = 0, py = 0, pz = 1, tx = 0, ty = 0, tz = 1; // now, a step ago, the target (the middle of the view, the zoom)
            int left = 0;                                                                // steps until the target is reached
            std::string follow;
        } cam_;
        std::string saySpeaker_;  // the npc id a say() / ask() asked to be named as the speaker, until the host has taken it (takeSaySpeaker)
        std::string sayPortrait_; // the npc id a say() / ask() asked a portrait of, until the host has taken it (takeSayPortrait)
        std::map<std::string, Hook> systemHooks_; // System.hooks(name): before / replace / after of an engine system
        int trustedShared_ = LUA_NOREF, trustedLibs_ = LUA_NOREF; // the unsandboxed functions and libraries a trusted mod's environment is built over
        int sharedCtx_ = LUA_NOREF; // while a system's stage runs: the one ctx table all its hooks share (so changes carry from hook to hook and back to the engine)
        std::set<std::string> disabled_;
        std::string curMod_;
        std::vector<std::string> errors_;
    };
} // namespace gp