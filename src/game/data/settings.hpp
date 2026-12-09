// settings.hpp - the options screen's settings and the first-time tutorial events.
//
// ShowOptionsMenuScreen (0x03da32) has four rows: music on/off, volume, tutorials on/off, and Done. Here the music row is a
// music volume (0 = off) and a separate sound effects volume row is added: not in the original, but sound is easier to live
// with when the music and the effects can be set apart. LoadSettingsFromSave
// (0x03bbc7) reads them from the save header: tutorials (1 bit), music (1 bit) and the volume (14 bits; a value outside
// 0..100 becomes 0x50 = 80). InitOneTimeEvents (0x00fac7) starts with tutorials on. They are the same for every save, so
// here they live in one small file next to the saves, not in a slot.
//
// The tutorials ("one-time events") are 16 messages, one bit each in g_oneTimeEventsShown. That mask IS per save slot
// (LoadOneTimeEventFlags reads it from the slot), so it belongs to the player. IsFirstTimeEvent(n) is true when tutorials
// are on and bit n is clear. The message for an event is a text id read from a RAM table the ROM fills at run time; the
// ROM image has it empty, so the ids here (377 + event: "Press Select to talk to other pets.", ...) are INFERRED from the
// order of the messages and from the two the houses use (event 2 = the food bowl, 3 = the bed), which agree with it.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "save.hpp"

namespace gp
{

    struct Settings
    {
        bool tutorials = true;
        int volume = 80;       // master
        int musicVolume = 100; // 0 = music off
        int sfxVolume = 100;
        bool interpolate = false;  // the smooth (sub-pixel, interpolated) camera and movement
        int scale = 2;             // window size: 320 x 240 times 1, 2, 4 or 8
        bool perfectScale = true;  // whole-number pixel scaling (a border if the window doesn't fit), else stretched
        int windowMode = 0;        // 0 windowed, 1 fullscreen, 2 borderless window
        int aspect = 0;            // 0 = 4:3, 1 = 16:9
        bool retroAudio = false;   // the sounds without blending between samples, like the sound chip (rom_audio.hpp)
        bool liveMusic = true;     // Music Playback: Live (songs made of notes are played as they go) or Baked (rendered first); audio.hpp setLive
        bool controller = true;    // a game controller plays the game (engine/input_bridge.hpp)
        // what each mouse button does while the mouse plays (MouseRole in engine/input/input_bridge.hpp: 0 nothing, 1 Select, 2 Cancel, 3 Menu, 4 Walk, 5 Cancel / Walk)
        int mouseLeft = 1, mouseMiddle = 3, mouseRight = 5;
        bool mouseWheel = true;    // the wheel is Up / Down in menus
        int modTickRate = 60;      // how often a mod's fine tick hooks run at most, a second: 30, 60, 120 or 240 (mods ask for a rate; this is the player's ceiling)
        bool mousePointing = true; // hover highlights and a click presses the menu entry under the cursor (the bar, the items, boxes, the title screens)
        bool mouse = false;        // the mouse plays the game: left button Select, middle Menu, right tap Cancel, right hold walks toward the cursor, wheel Up / Down
        std::array<int, 8> keys{}; // the SDL scancodes of Up, Down, Left, Right, Select, Cancel, Menu and Zap; 0 = the default key
    };

    // The rates a mod's fine tick hooks can run at (Options: Mod Tick Rate)
    constexpr int kTickRates[4] = {30, 60, 120, 240};
    constexpr int sanitizeTickRate(int v) { return v == 30 || v == 60 || v == 120 || v == 240 ? v : 60; }
    constexpr int stepTickRate(int v, bool up)
    {
        int i = 1;
        for (int k = 0; k < 4; ++k)
            if (kTickRates[k] == v)
                i = k;
        i = up ? (i + 1) % 4 : (i + 3) % 4;
        return kTickRates[i];
    }
    constexpr int kScaleChoices[4] = {1, 2, 4, 8};
    constexpr int kWindowModeCount = 3;
    // Left and right on the scale row: the next choice, stopping at the ends. A value that isn't a choice becomes 2.
    constexpr int stepScale(int scale, bool up)
    {
        int i = 1;
        for (int k = 0; k < 4; ++k)
            if (kScaleChoices[k] == scale)
                i = k;
        i = up ? (i < 3 ? i + 1 : 3) : (i > 0 ? i - 1 : 0);
        return kScaleChoices[i];
    }
    constexpr int sanitizeScale(int v) { return v == 1 || v == 2 || v == 4 || v == 8 ? v : 2; }
    // The window mode row cycles round the three modes either way.
    constexpr int stepWindowMode(int mode, bool up) { return up ? (mode + 1) % kWindowModeCount : (mode + kWindowModeCount - 1) % kWindowModeCount; }

    constexpr int kDefaultVolume = 80, kMaxVolume = 100;
    inline std::string settingsPath() { return dataDir() + "settings.txt"; }
    inline std::string nativeAllowPath() { return dataDir() + "native_allowed.txt"; }  // the native mods the player allowed (mods/native_mod.hpp)
    inline std::string nativeRunningPath() { return dataDir() + "native_running.txt"; } // there while native mods run; still there at the next start = it did not end normally
    inline std::string modStatePath() { return dataDir() + "mods.txt"; } // the Mods screen: which mods are off, their order (mods/mod_state.hpp)

    inline int sanitizeVolume(int v) { return v < 0 || v > kMaxVolume ? kDefaultVolume : v; }
    inline int sanitizePercent(int v, int fallback) { return v < 0 || v > kMaxVolume ? fallback : v; }

    inline Settings loadSettings(const std::string &path = settingsPath())
    {
        Settings s;
        SaveData d;
        if (!loadFromFile(path, d))
            return s;
        if (d.has("tutorials"))
            s.tutorials = d.getInt("tutorials") != 0;
        if (d.has("music") && d.getInt("music") == 0) // a file from before the music slider: off was off
            s.musicVolume = 0;
        if (d.has("musicVolume"))
            s.musicVolume = sanitizePercent(d.getInt("musicVolume", 100), 100);
        if (d.has("sfxVolume"))
            s.sfxVolume = sanitizePercent(d.getInt("sfxVolume", 100), 100);
        if (d.has("volume"))
            s.volume = sanitizeVolume(d.getInt("volume", kDefaultVolume));
        if (d.has("interpolate"))
            s.interpolate = d.getInt("interpolate") != 0;
        if (d.has("scale"))
            s.scale = sanitizeScale(d.getInt("scale", 2));
        if (d.has("perfectScale"))
            s.perfectScale = d.getInt("perfectScale") != 0;
        if (d.has("aspect"))
            s.aspect = std::clamp(d.getInt("aspect", 0), 0, 1);
        if (d.has("retroAudio"))
            s.retroAudio = d.getInt("retroAudio") != 0;
        if (d.has("liveMusic"))
            s.liveMusic = d.getInt("liveMusic") != 0;
        if (d.has("controller"))
            s.controller = d.getInt("controller") != 0;
        if (d.has("mouse"))
            s.mouse = d.getInt("mouse") != 0;
        if (d.has("mouseLeft"))
            s.mouseLeft = std::clamp(d.getInt("mouseLeft", 1), 0, 5);
        if (d.has("mouseMiddle"))
            s.mouseMiddle = std::clamp(d.getInt("mouseMiddle", 3), 0, 5);
        if (d.has("mouseRight"))
            s.mouseRight = std::clamp(d.getInt("mouseRight", 5), 0, 5);
        if (d.has("mouseWheel"))
            s.mouseWheel = d.getInt("mouseWheel") != 0;
        if (d.has("mousePointing"))
            s.mousePointing = d.getInt("mousePointing") != 0;
        if (d.has("modTickRate"))
            s.modTickRate = sanitizeTickRate(d.getInt("modTickRate", 60));
        if (d.has("windowMode"))
            s.windowMode = std::clamp(d.getInt("windowMode", 0), 0, kWindowModeCount - 1);
        static const char *const kKeyNames[8] = {"key_up", "key_down", "key_left", "key_right", "key_select", "key_cancel", "key_menu", "key_zap"};
        for (int a = 0; a < 8; ++a)
            if (d.has(kKeyNames[a]))
                s.keys[size_t(a)] = d.getInt(kKeyNames[a], 0);
        return s;
    }

    inline bool saveSettings(const Settings &s, const std::string &path = settingsPath())
    {
        SaveData d;
        d.setInt("tutorials", s.tutorials ? 1 : 0);
        d.setInt("musicVolume", s.musicVolume);
        d.setInt("sfxVolume", s.sfxVolume);
        d.setInt("volume", s.volume);
        d.setInt("interpolate", s.interpolate ? 1 : 0);
        d.setInt("scale", s.scale);
        d.setInt("perfectScale", s.perfectScale ? 1 : 0);
        d.setInt("windowMode", s.windowMode);
        d.setInt("aspect", s.aspect);
        d.setInt("retroAudio", s.retroAudio ? 1 : 0);
        d.setInt("liveMusic", s.liveMusic ? 1 : 0);
        d.setInt("controller", s.controller ? 1 : 0);
        d.setInt("mouse", s.mouse ? 1 : 0);
        d.setInt("mouseLeft", s.mouseLeft);
        d.setInt("mouseMiddle", s.mouseMiddle);
        d.setInt("mouseRight", s.mouseRight);
        d.setInt("mouseWheel", s.mouseWheel ? 1 : 0);
        d.setInt("mousePointing", s.mousePointing ? 1 : 0);
        d.setInt("modTickRate", s.modTickRate);
        static const char *const kKeyNames[8] = {"key_up", "key_down", "key_left", "key_right", "key_select", "key_cancel", "key_menu", "key_zap"};
        for (int a = 0; a < 8; ++a)
            d.setInt(kKeyNames[a], s.keys[size_t(a)]);
        return saveToFile(path, d);
    }

    // ---- the options screen's rules ----
    // The list: music volume, sound effects volume, master volume, tutorials, interpolation, scale, scale mode, window mode,
    // aspect ratio, retro audio, music playback, controller, mouse, the three mouse buttons, the wheel and menu pointing, the eight key bindings, Done. Only kOptVisible rows fit under the logo; the list scrolls to keep the selected row in view.
    constexpr int kOptMusic = 0, kOptSfx = 1, kOptVolume = 2, kOptTutorials = 3, kOptInterpolate = 4, kOptScale = 5, kOptScaleMode = 6,
                  kOptWindowMode = 7, kOptAspect = 8, kOptRetro = 9, kOptLive = 10, kOptController = 11, kOptMouse = 12, kOptMouseLeft = 13, kOptMouseRight = 14, kOptMouseMiddle = 15, kOptMouseWheel = 16, kOptMousePointing = 17, kOptModTick = 18,
                  kOptKeyFirst = 19, kOptKeyLast = 26, kOptDone = 27, kOptRows = 28;
    // One more row after Done, only with debug mode on (game/debug_mode.hpp): the ROM's test mode (game/test_mode.hpp).
    constexpr int kOptTestMode = 28, kOptRowsDebug = 29;
    constexpr int kOptVisible = 5;
    // Rows a mod added (options.add) sit between the last key row and Done, so Done and the debug row move down by their number `n`.
    constexpr int optDone(int n) { return kOptDone + n; }
    constexpr int optTestMode(int n) { return kOptTestMode + n; }
    constexpr int optRowCount(int n, bool debug) { return (debug ? kOptRowsDebug : kOptRows) + n; }
    constexpr bool isModRow(int row, int n) { return row >= kOptDone && row < kOptDone + n; }
    constexpr int modRowIndex(int row) { return row - kOptDone; }
    // The row of the game's own table (kOpt...) a screen row stands for, or -1 for one of a mod's
    constexpr int baseRow(int row, int n) { return row < kOptDone ? row : row < kOptDone + n ? -1 : row - n; }
    constexpr bool isKeyRow(int row) { return row >= kOptKeyFirst && row <= kOptKeyLast; }
    constexpr int keyRowAction(int row) { return row - kOptKeyFirst; }
    constexpr bool isSliderRow(int row) { return row == kOptMusic || row == kOptVolume || row == kOptSfx; }
    constexpr bool isToggleRow(int row) { return row == kOptTutorials || row == kOptInterpolate || row == kOptScaleMode || row == kOptRetro || row == kOptLive || row == kOptController || row == kOptMouse || row == kOptMouseWheel || row == kOptMousePointing; }
    constexpr bool isChoiceRow(int row) { return row == kOptScale || row == kOptWindowMode || row == kOptAspect || row == kOptModTick || (row >= kOptMouseLeft && row <= kOptMouseMiddle); }
    // The first visible row that keeps `sel` on screen, moving the list as little as it can.
    constexpr int optionsScrollN(int sel, int scroll, int rows, int visible)
    {
        const int top = sel < scroll ? sel : sel >= scroll + visible ? sel - visible + 1 : scroll;
        return top < 0 ? 0 : top > rows - visible ? (rows - visible < 0 ? 0 : rows - visible) : top;
    }
    constexpr int optionsScroll(int sel, int scroll, int rows = kOptRows) { return optionsScrollN(sel, scroll, rows, kOptVisible); }

    // Up (event 2) and down (event 3) wrap round the rows.
    constexpr int optionsMove(int sel, bool down, int rows = kOptRows) { return down ? (sel + 1) % rows : (sel + rows - 1) % rows; }

    // ---- the options screen in pages ----
    // The screen opens on a list of pages (Sound, Display, Input, Keys, Game), then Done (and Test Mode with debug mode on). A page lists some of the rows above;
    // the cursor is the number of the page (on the list) or the row (on a page).
    constexpr int kPageSound = 0, kPageDisplay = 1, kPageInput = 2, kPageKeys = 3, kPageGame = 4, kPageCount = 5;
    constexpr int kCatDone = kPageCount, kCatTestMode = kPageCount + 1;
    // The list of pages is tighter than the rows of a page, so that all five pages and Done fit at once
    constexpr int kCatVisible = 6, kCatTop = 0x66, kCatPitch = 20;
    constexpr int optCategoryCount(bool debug) { return kPageCount + 1 + (debug ? 1 : 0); }
    // The screen rows of a page in order. Game holds Tutorials, then Mod Tick Rate when at least one mod is enabled (modsOn), then the rows the mods added (nMod).
    inline std::vector<int> optPageRows(int page, int nMod, bool modsOn)
    {
        std::vector<int> v;
        switch (page)
        {
        case kPageSound:
            v = {kOptMusic, kOptSfx, kOptVolume, kOptRetro, kOptLive};
            break;
        case kPageDisplay:
            v = {kOptInterpolate, kOptScale, kOptScaleMode, kOptWindowMode, kOptAspect};
            break;
        case kPageInput:
            v = {kOptController, kOptMouse, kOptMouseLeft, kOptMouseRight, kOptMouseMiddle, kOptMouseWheel, kOptMousePointing};
            break;
        case kPageKeys:
            for (int r = kOptKeyFirst; r <= kOptKeyLast; ++r)
                v.push_back(r);
            break;
        case kPageGame:
            v.push_back(kOptTutorials);
            if (modsOn)
                v.push_back(kOptModTick);
            for (int i = 0; i < nMod; ++i)
                v.push_back(kOptDone + i);
            break;
        default:
            break;
        }
        return v;
    }
    // The position of `row` in a page's list (0 if it is not there)
    inline int optPageIndex(const std::vector<int> &rows, int row)
    {
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i] == row)
                return int(i);
        return 0;
    }

    // Left and right on a volume row: to the next multiple of 10 below or above, 0..100.
    constexpr int volumeStep(int volume, bool up)
    {
        const int v = up ? (volume + 10) / 10 * 10 : (volume - 10) / 10 * 10;
        return v < 0 ? 0 : v > kMaxVolume ? kMaxVolume : v;
    }

    // ---- the tutorials ----
    constexpr int kTutorialEvents = 16;
    constexpr int kTutorialTalk = 0, kTutorialObject = 1, kTutorialBowl = 2, kTutorialBed = 3;
    constexpr int kTutorialTextBase = 377; // INFERRED: text id = 377 + event
    constexpr int tutorialText(int event) { return kTutorialTextBase + event; }
    // TickFirstNPCEncounterSequence: after the pet has settled the message waits 0.25 s (elapsed ticks / 59.94 >= 0.25).
    constexpr int kTutorialWaitTicks = 8; // 0.25 s in 30 Hz steps, rounded up

    // ---- which message the overworld wants (HandlePetStageEvents 0x01308a, TickPlayerActorIdleBehavior 0x0147df) ----
    constexpr int kTutorialItemFirst = 4, kTutorialHalo = 5, kTutorialPitchfork = 6, kTutorialBulb = 7, kTutorialStar = 8;
    constexpr int kTutorialSick = 9, kTutorialDirty = 10, kTutorialUnhappy = 11, kTutorialToken = 12, kTutorialStuff = 15;
    constexpr int kFriendshipTokenItem = 0xa3;
    constexpr int kUnhappyBelow = 0x1a, kDirtyAtMost = 0x19; // IsHappinessLow: Happiness < 0x1a; Cleanliness <= 0x19

    constexpr bool isFirstTime(bool tutorialsOn, unsigned shown, int event)
    {
        return tutorialsOn && event >= 0 && event < kTutorialEvents && ((shown >> event) & 1u) == 0;
    }
    constexpr unsigned markShown(unsigned shown, int event)
    {
        return event >= 0 && event < kTutorialEvents ? (shown | (1u << event)) & 0xffffu : shown;
    }

    // Standing by a ground item: the very first one gets "collect things" (4); after that each kind of item has its own
    // message, once: halo items 2..5, pitchfork items 6..9, star items 10..13, light bulb items 14..17, and the friendship token.
    constexpr int itemTutorial(bool on, unsigned shown, int item)
    {
        if (isFirstTime(on, shown, kTutorialItemFirst))
            return kTutorialItemFirst;
        if (isFirstTime(on, shown, kTutorialHalo) && item >= 2 && item <= 5)
            return kTutorialHalo;
        if (isFirstTime(on, shown, kTutorialPitchfork) && item >= 6 && item <= 9)
            return kTutorialPitchfork;
        if (isFirstTime(on, shown, kTutorialBulb) && item >= 0xe && item <= 0x11)
            return kTutorialBulb;
        if (isFirstTime(on, shown, kTutorialStar) && item >= 0xa && item <= 0xd)
            return kTutorialStar;
        if (isFirstTime(on, shown, kTutorialToken) && item == kFriendshipTokenItem)
            return kTutorialToken;
        return -1;
    }
    // Objects that don't count as "an object" for the message (and so let the NPC one through): none, 0x76, 0x32, 0x17, 6.
    constexpr bool objectIgnoredByTutorial(int slot) { return slot == -1 || slot == 0x76 || slot == 0x32 || slot == 0x17 || slot == 6; }
    // Standing by something: an item beats everything; otherwise an object (event 1) or, with no real object, a pet to talk
    // to (event 0). -1 = nothing to show.
    constexpr int worldTutorial(bool on, unsigned shown, bool itemNear, int item, int objectSlot, bool npcNear)
    {
        if (itemNear)
            return itemTutorial(on, shown, item);
        if (objectIgnoredByTutorial(objectSlot))
            return npcNear && isFirstTime(on, shown, kTutorialTalk) ? kTutorialTalk : -1;
        return isFirstTime(on, shown, kTutorialObject) ? kTutorialObject : -1;
    }
    // When the pet comes to rest: sick (9) wins, then unhappy (11), then dirty (10). A sick pet that has had its message
    // gets nothing, whatever else is wrong.
    constexpr int idleTutorial(bool on, unsigned shown, bool sick, bool unhappy, bool dirty)
    {
        if (sick)
            return isFirstTime(on, shown, kTutorialSick) ? kTutorialSick : -1;
        if (unhappy)
            return isFirstTime(on, shown, kTutorialUnhappy) ? kTutorialUnhappy : -1;
        return dirty && isFirstTime(on, shown, kTutorialDirty) ? kTutorialDirty : -1;
    }

} // namespace gp
