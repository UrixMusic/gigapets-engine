// minipet.hpp - the mini-pet: its data tables, its file, and the follower that trails the pet (docs/minipet.md).
//
// The mini-pet is a handheld that came with the original console. Nothing from the handheld was ever dumped, so this is the
// console's half, ported from the ROM, plus a file (.minipet) that stands in for the docked handheld.
//   - the tables (species, animations, palettes, sounds) are the ROM's: 0xf798 palettes, 0xf778 sounds, 0x0466a1 / 0x0465cc animations
//   - Follower is TickMiniPetZapAndFollowState (0x04623f) with InitMiniPetZapAnimation (0x045ed0) and MiniPet_ZapInOrOut (0x046172)
//   - MiniPetFile is ours: JSON with the fields the ROM knows (species, the four personality stats) and a few the real device has
// Nothing here draws or plays a sound by itself: the walk session does that from what the Follower reports.
#pragma once
#include <algorithm>
#include <array>
#include <map>
#include <cstdio>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp> // put third_party/ on the include path
#include <sstream>
#include <string>
#include <vector>

namespace gp
{
    namespace minipet
    {
        constexpr int kSpecies = 8;
        constexpr int kCareStart = 50;       // a new mini-pet's care stats begin here: well clear of the dirty cloud's 26
        constexpr int kDirtyBelow = 0x1a;    // the reaction indicator: the stink cloud shows over it while its value is under this (0x0469ac)
        constexpr int kStinkyValue = 0x14; // SetMiniPetReactionIndicatorActive(1)
        constexpr int kWashedValue = 0x50;   // what washing the pet leaves it at (SetMiniPetReactionIndicatorActive(0))
        constexpr int kCareHygiene = 2;      // index of "hygiene" in care[]
        constexpr int kItemMax = 99; // the most of one item it holds (the ROM's per-slot counters)
        constexpr int kNameMax = 10;   // the link packet's name field is 10 entries
        constexpr int kStatMax = 9999; // AdjustPersonalityStat clamps the mini-pet's stat to 0..0x270f
        constexpr int kTrail = 60;     // the circular position buffer: indices 0..0x3b
        constexpr int kZapSoundLoop = 0x5f; // the "searching" sound while the link is being made
        constexpr int kZapSound = 0x5e;     // the chime when it is made, or ends
        constexpr int kZapEffectAnim = 0x7b;
        constexpr int kZapEffectPalette = 0x28d; // the ROM passes 0xffff ("none"): the sprite viewer's auto palette for these frames is 0x28d, the teal burst
        constexpr int kAnimRate = 14;           // PlaySpriteAnimation's rate argument 0xe, frames per second

        // Everything below is indexed by the *internal* species 0..7 (g_miniPetSpeciesId).
        constexpr const char *kSpeciesId[kSpecies] = {"hamster", "dragon_lizard", "tomcat", "pixie", "puffball", "bunny", "scorpion", "pup"};
        constexpr const char *kSpeciesName[kSpecies] = {"Hamster", "Dragon Lizard", "Tomcat", "Pixie", "Puffball", "Bunny", "Scorpion", "Pup"};
        // What the handheld reports (GetMiniPetState) for each: MiniPet_ZapInOrOut remaps it (1->6, 2->3, 3->4, 4->2, 6->1, 5 and 7 stay, else 0).
        constexpr int kRawOf[kSpecies] = {0, 6, 4, 2, 3, 5, 1, 7};
        constexpr int kPalette[kSpecies] = {0x208, 0x5e4, 0x24b, 0x347, 0x37a, 0x3db, 0x440, 0x3b3}; // 0xf798
        constexpr int kPuffballPaletteBase = 0x37a, kPuffballPaletteCount = 37;                         // 0xf7a0: its colour cycles
        // PlayMiniPetSound(n): four sounds per species (0xf778).
        constexpr int kSound[kSpecies][4] = {{0x18, 0x19, 0x17, 0x16}, {0x21, 0x22, 0x20, 0x1f}, {0x1d, 0x1e, 0x1c, 0x1b}, {0x44, 0x45, 0x43, 0x42},
                                             {0x48, 0x49, 0x47, 0x46}, {0x51, 0x52, 0x50, 0x4f}, {0x57, 0x58, 0x56, 0x55}, {0x4c, 0x4d, 0x4b, 0x4a}};
        // Animations: [set][species]. Pose 0 (left) and 1 (right, mirrored) use set 0, pose 2 (up) set 1, pose 3 (down, and at rest) set 2.
        constexpr int kIdleAnim[3][kSpecies] = {{0x58, 0x77, 0x68, 0x126, 0x131, 0x14c, 0x159, 0x140},
                                                {0x56, 0x6d, 0x5e, 0x11e, 0x129, 0x144, 0x151, 0x136},
                                                {0x57, 0x71, 0x62, 0x121, 0x12b, 0x148, 0x155, 0x13a}};
        constexpr int kWalkAnim[3][kSpecies] = {{0x59, 0x7a, 0x6b, 0x126, 0x134, 0x14f, 0x15c, 0x143},
                                                {0x50, 0x6e, 0x5f, 0x11e, 0x12a, 0x145, 0x152, 0x137},
                                                {0x51, 0x74, 0x65, 0x121, 0x12e, 0x14b, 0x158, 0x13d}};
        // In a room it stands still, at a fixed spot, with the "alt" art (PlayMiniPetZapAnimAlt 0x046667); you can talk to it from the
        // player's own home when the pet's x is above kRoomTalkMin and not above kRoomTalkMax (EnterActivityAndRunLoop 0x04ab19).
        constexpr int kRoomX = 0x2ee, kRoomY = 0xaf, kRoomTalkMin = 0x2d0, kRoomTalkMax = 0x30b;
        constexpr int kAltAnim[kSpecies] = {0x57, 0x71, 0x6c, 0x121, 0x135, 0x150, 0x155, 0x13a};
        // The dig reactions (0x0467ba, 0x04673c, 0x0468b3, 0x04683c): per species, a table for facing left or right and one for up or down.
        // Intro and outro are the same clip, the outro played backwards.
        constexpr int kFoundIntro[2][kSpecies] = {{0x52, 0x75, 0x66, 0x124, 0x12f, 0x146, 0x153, 0x13e}, {0x52, 0x6f, 0x60, 0x11f, 0x12f, 0x146, 0x153, 0x138}};
        constexpr int kFoundMain[2][kSpecies] = {{0x53, 0x76, 0x67, 0x125, 0x130, 0x147, 0x154, 0x13f}, {0x53, 0x70, 0x61, 0x120, 0x130, 0x147, 0x154, 0x139}};
        constexpr int kNoItemIntro[2][kSpecies] = {{0x5a, 0x78, 0x69, 0x127, 0x132, 0x14d, 0x15a, 0x141}, {0x54, 0x72, 0x63, 0x122, 0x12c, 0x149, 0x156, 0x13b}};
        constexpr int kNoItemMain[2][kSpecies] = {{0x5b, 0x79, 0x6a, 0x128, 0x133, 0x14e, 0x15b, 0x142}, {0x55, 0x73, 0x64, 0x123, 0x12d, 0x14a, 0x157, 0x13c}};
        constexpr int kReactHoldTicks = 15; // the main clip plays for 0.5 s (tick counter / 59.94 against 0x3f000000) before the outro
        // The pixie hovers: its y follows this table (0xf7c5), 24 steps.
        constexpr int kHover[24] = {0, 1, 1, 2, 2, 3, 3, 3, 2, 2, 1, 1, 0, -1, -1, -2, -2, -3, -3, -3, -2, -2, -1, -1};

        inline int internalSpecies(int raw) // the remap in MiniPet_ZapInOrOut
        {
            switch (raw)
            {
            case 7: return 7;
            case 1: return 6;
            case 2: return 3;
            case 3: return 4;
            case 4: return 2;
            case 5: return 5;
            case 6: return 1;
            default: return 0;
            }
        }
        // Each animal's own two foods (Item_IsRoomRestricted 0x02d446): hamster Romaine Brulee / Fiber Sticks, dragon lizard Roasted Scarab / Mulch
        // Meal, tomcat Sushi a la Mode / Tuna Smoothie, pixie Sunshine Bisque / Pixie Twigs, puffball Cotton Candy / Shiny Gold, bunny Parsley Pate /
        // Cabbage Bar, scorpion Escargot / Hagfish Hummus, pup Steak Tar Tar / Soy Chop.
        constexpr int kOwnFood[kSpecies][2] = {{0x47, 0x40}, {0x46, 0x43}, {0x49, 0x4a}, {0x48, 0x45}, {0x3e, 0x41}, {0x44, 0x3d}, {0x3f, 0x42}, {0x27, 0x25}};

        // ---------------------------------------------------------------------------------------------------------------
        // The species table: the ROM's eight, then a mod's (the `minipet` record, mod_loader.hpp). A species' number is its place in the
        // table: it is not saved (a .minipet file names its species).
        // ---------------------------------------------------------------------------------------------------------------
        struct SpeciesData
        {
            std::string id;       // what a .minipet file says: "hamster" for the ROM's, as it always did; the record id for a mod's
            std::string recordId; // "base:minipet/hamster", "mymod:minipet/fox"
            std::string name;
            int raw = -1;       // what the real handheld reports for it (-1: a mod's, which only comes from a file)
            int palette = 0;
            int sound[4] = {-1, -1, -1, -1}; // PlayMiniPetSound(n): 0 and 1 idle chatter, 2 glad (a find), 3 let down (nothing), 0xf778
            int idle[3] = {-1, -1, -1};      // standing: facing left or right (mirrored), up, down (and at rest)
            int walk[3] = {-1, -1, -1};      // the same, walking
            int alt = -1;                    // standing in a room (PlayMiniPetZapAnimAlt)
            int foundIntro[2] = {-1, -1}, foundMain[2] = {-1, -1};   // the dig reactions: facing left or right, facing up or down. -1 = none
            int noItemIntro[2] = {-1, -1}, noItemMain[2] = {-1, -1};
            int foundMainRate = kAnimRate;   // the speed of the found-item main clip
            bool flipLeft = false;           // drawn mirrored facing left (the hamster); otherwise facing right
            bool hover = false;              // y follows kHover (the pixie)
            int arrowExtra = 0;              // higher the selector arrow sits over it (the pixie: 0x23)
            int cycleBase = 0, cycleCount = 0; // a palette that steps through cycleCount palettes from cycleBase (the puffball); 0 = none
            std::vector<int> foods;          // its own foods: item numbers of base items
        };
        inline std::vector<SpeciesData> baseSpecies()
        {
            std::vector<SpeciesData> v;
            for (int i = 0; i < kSpecies; ++i)
            {
                SpeciesData d;
                d.id = kSpeciesId[i];
                d.recordId = std::string("base:minipet/") + kSpeciesId[i];
                d.name = kSpeciesName[i];
                d.raw = kRawOf[i];
                d.palette = kPalette[i];
                for (int n = 0; n < 4; ++n)
                    d.sound[n] = kSound[i][n];
                for (int s = 0; s < 3; ++s)
                    d.idle[s] = kIdleAnim[s][i], d.walk[s] = kWalkAnim[s][i];
                d.alt = kAltAnim[i];
                for (int s = 0; s < 2; ++s)
                    d.foundIntro[s] = kFoundIntro[s][i], d.foundMain[s] = kFoundMain[s][i], d.noItemIntro[s] = kNoItemIntro[s][i], d.noItemMain[s] = kNoItemMain[s][i];
                d.foundMainRate = i == 1 ? 10 : kAnimRate;
                d.flipLeft = i == 0;
                d.hover = i == 3;
                d.arrowExtra = i == 3 ? 0x23 : 0;
                if (i == 4)
                    d.cycleBase = kPuffballPaletteBase, d.cycleCount = kPuffballPaletteCount;
                d.foods = {kOwnFood[i][0], kOwnFood[i][1]};
                v.push_back(std::move(d));
            }
            return v;
        }
        inline std::vector<SpeciesData> &speciesTable()
        {
            static std::vector<SpeciesData> v = baseSpecies();
            return v;
        }
        inline void forgetModMiniPets() { speciesTable() = baseSpecies(); } // before the mods are loaded (again): each load adds them anew
        inline int speciesCount() { return int(speciesTable().size()); }
        inline const SpeciesData &spec(int i)
        {
            const auto &v = speciesTable();
            return v[size_t(std::clamp(i, 0, int(v.size()) - 1))];
        }
        // A .minipet file's "species": the short id of a ROM species ("hamster") or any record id ("base:minipet/hamster", "mymod:minipet/fox").
        inline int speciesFromId(const std::string &s) // -1 if unknown
        {
            const auto &v = speciesTable();
            for (size_t i = 0; i < v.size(); ++i)
                if (s == v[i].id || s == v[i].recordId)
                    return int(i);
            return -1;
        }

        // Item_IsRoomRestricted (0x02d446): the items a mini-pet takes. Two foods belong to each animal, food of kind 7
        // (the mini-pet's own), and a fixed list of remedies and treats. Anything else is not offered in the give list.
        inline bool acceptsItem(int species, int item, int type, int w9)
        {
            // Remedies 0x4b-0x5c: Sea Bath, Aspirin, Happy Juice, Chicken Soup, Chili Pill, Cooty B Gone Spray, Fur Oil, Four Leaf Clover, Heat Pack,
            // Ickicide, Oogy Tonic, Puppermints, Molt Cream, Hair Aid, Tummy OK. Dolls 0x60-0x6a (Dog, Giraffe, Hamster, Kitten, Lizard, Monkey, Panda,
            // Pixie, Puffball, Rabbit, Scorpion). Balls 0x77-0x81: Ball of Yarn, Baseball, Basketball, Beach Ball, Fuzzy Ball, Hackey Sack, Magic Orb, Tennis Ball.
            static constexpr int kList[] = {0x78, 0x7a, 0x7f, 0x7d, 0x77, 0x79, 0x7e, 0x81, 0x62, 0x6a, 0x67, 0x68, 0x63, 0x69, 0x64, 0x61, 0x60,
                                            0x65, 0x66, 0x4e, 0x59, 0x52, 0x4f, 0x54, 0x4b, 0x5b, 0x53, 0x4c, 0x4d, 0x55, 0x5c, 0x56, 0x50, 0x57};
            if (species >= 0 && species < speciesCount())
                for (int f : spec(species).foods)
                    if (item == f)
                        return true;
            if (type == 9 && w9 == 7)
                return true;
            for (int i : kList)
                if (i == item)
                    return true;
            return false;
        }

        // ---------------------------------------------------------------------------------------------------------------
        // The file
        // ---------------------------------------------------------------------------------------------------------------
        enum Stat { Halos, Pitchforks, Stars, Lightbulbs, kStatCount };
        constexpr const char *kStatKey[kStatCount] = {"halos", "pitchforks", "stars", "lightbulbs"};
        constexpr const char *kCareKey[4] = {"health", "mood", "hygiene", "hunger"};

        struct MiniPetFile
        {
            std::string path;
            std::string name;
            int species = 0; // the table's index (internal 0..7 for the ROM's)
            std::array<int, kStatCount> stats{};
            int money = 0;
            std::array<int, 4> care{kCareStart, kCareStart, kCareStart, kCareStart};
            int reaction = 0;
            std::map<std::string, int> items; // what is stored in it (item id -> count, at most kItemMax each): given from the pet's bag, taken back
            nlohmann::json doc = nlohmann::json::object(); // the whole file: fields this build doesn't know (items, ext, a mod's) survive a save

            // Trims the name to what the handheld holds: 10 characters, no control characters.
            static std::string cleanName(const std::string &in)
            {
                std::string out;
                for (unsigned char c : in)
                    if (c >= 0x20 && c != 0x7f && int(out.size()) < kNameMax)
                        out += char(c);
                return out;
            }

            bool load(const std::string &p, std::string *err = nullptr)
            {
                std::ifstream f(p, std::ios::binary);
                if (!f)
                {
                    if (err) *err = "cannot open " + p;
                    return false;
                }
                std::stringstream ss;
                ss << f.rdbuf();
                nlohmann::json j = nlohmann::json::parse(ss.str(), nullptr, false);
                if (!j.is_object())
                {
                    if (err) *err = "not a JSON object";
                    return false;
                }
                const std::string sp = j.value("species", std::string());
                const int s = speciesFromId(sp);
                if (s < 0)
                {
                    if (err) *err = "unknown species \"" + sp + "\"";
                    return false;
                }
                path = p;
                species = s;
                name = cleanName(j.value("name", std::string()));
                money = std::clamp(j.value("money", 0), 0, kStatMax);
                reaction = j.value("reaction", 0);
                const nlohmann::json st = j.value("stats", nlohmann::json::object());
                for (int i = 0; i < kStatCount; ++i)
                    stats[size_t(i)] = std::clamp(st.is_object() ? st.value(kStatKey[i], 0) : 0, 0, kStatMax);
                const nlohmann::json ca = j.value("care", nlohmann::json::object());
                for (int i = 0; i < 4; ++i)
                    care[size_t(i)] = ca.is_object() ? ca.value(kCareKey[i], kCareStart) : kCareStart;
                items.clear();
                if (j.contains("items") && j["items"].is_object())
                    for (const auto &[k, v] : j["items"].items())
                        if (v.is_number_integer() && v.get<int>() > 0)
                            items[k] = std::min(v.get<int>(), kItemMax);
                doc = std::move(j);
                return true;
            }

            nlohmann::json toJson() const
            {
                nlohmann::json j = doc.is_object() ? doc : nlohmann::json::object();
                j["format"] = 1;
                j["species"] = speciesTable()[size_t(std::clamp(species, 0, speciesCount() - 1))].id;
                j["name"] = name;
                for (int i = 0; i < kStatCount; ++i)
                    j["stats"][kStatKey[i]] = stats[size_t(i)];
                j["money"] = money;
                for (int i = 0; i < 4; ++i)
                    j["care"][kCareKey[i]] = care[size_t(i)];
                j["reaction"] = reaction;
                j["items"] = nlohmann::json::object();
                for (const auto &[k, v] : items)
                    if (v > 0)
                        j["items"][k] = v;
                if (!j.contains("ext")) j["ext"] = nlohmann::json::object();
                return j;
            }

            bool save() const
            {
                if (path.empty())
                    return false;
                std::ofstream f(path, std::ios::binary | std::ios::trunc);
                if (!f)
                    return false;
                f << toJson().dump(2) << "\n";
                return bool(f);
            }

            // AdjustPersonalityStat's mirror: the same change, clamped to 0..9999. Returns true if the stat changed.
            bool mirror(int stat, int delta)
            {
                if (stat < 0 || stat >= kStatCount)
                    return false;
                const int before = stats[size_t(stat)];
                stats[size_t(stat)] = std::clamp(before + delta, 0, kStatMax);
                return stats[size_t(stat)] != before;
            }
        };

        // ---------------------------------------------------------------------------------------------------------------
        // The follower
        // ---------------------------------------------------------------------------------------------------------------
        enum class State : int
        {
            Off = 0,
            Following = 1, // walking back along the trail
            Idle = 2,      // connected and standing
            ZapIn = 3,     // the zap effect plays, then it appears
            ZapOut = 4,    // the effect plays backwards, then it is gone
            Found = 5,     // found-item reaction while the pet digs (PlayMiniPetFoundItemReaction 0x045f87)
            NoItem = 6,    // nothing found (PlayMiniPetNoItemReaction 0x04607c)
        };

        // The pet's pose as the follower reads it: 0 left, 1 right, 2 up, 3 down (and at rest).
        constexpr int kPoseRest = 3;

        class Follower
        {
        public:
            struct TrailSlot
            {
                int x = 0, y = 0, pose = 0;
            };
            // What the walk session does for the follower.
            std::function<void(int)> playSound;   // PlaySoundEffect(id, 0xff)
            std::function<int(int, int)> randRange; // RandRange(lo, hi), inclusive

            State state() const { return state_; }
            bool active() const { return state_ != State::Off; }
            int species() const { return species_; }

            // InitMiniPetZapAnimation: the trail starts as a line of 20 positions to the right of the pet, the mini-pet at the far end.
            void seed(int petX, int petY)
            {
                trail_[0] = {petX, petY - 6, 0};
                for (int i = 1; i < 20; ++i)
                    trail_[size_t(i)] = {trail_[size_t(i - 1)].x + 2, petY - 6, 0};
                read_ = 19;
                write_ = 0;
            }

            // MiniPet_ZapInOrOut, zapping in: set the species, seed the trail at the pet, play the effect forwards.
            void zapIn(int internalSpeciesId, int petX, int petY)
            {
                species_ = std::clamp(internalSpeciesId, 0, speciesCount() - 1);
                paletteStep_ = 0;
                hoverStep_ = 0;
                seed(petX, petY);
                state_ = State::ZapIn;
                playEffect(false);
            }
            // ... and zapping out: the effect plays backwards where it stands; then it is gone.
            void zapOut()
            {
                if (state_ == State::Off)
                    return;
                state_ = State::ZapOut;
                playEffect(true);
            }
            // Gone at once (a file pulled out while the effect or the animation was still running).
            void reset() { state_ = State::Off; }
            // The pet is somewhere new (an area): the mini-pet stands next to it again, facing front.
            void reseed(int petX, int petY)
            {
                seed(petX, petY);
                state_ = State::Idle;
                playForPose(kPoseRest);
            }
            // The pet goes into a room: the mini-pet stands at its spot there (InitMiniPetZapAnimation(0x2ee, 0xaf, 1)), and back out
            // again next to the pet at the door.
            bool inRoom() const { return inRoom_; }
            void enterRoom()
            {
                inRoom_ = true;
                if (state_ != State::Off)
                {
                    state_ = State::Idle;
                    playAlt();
                }
            }
            void leaveRoom(int petX, int petY)
            {
                inRoom_ = false;
                if (state_ != State::Off)
                    reseed(petX, petY);
            }
            // TickMiniPetSpriteAnim (0x0463de), the room's tick: no trail to follow, only the zap effect, then the standing art.
            void tickRoom()
            {
                if (state_ == State::ZapIn && animFinished())
                {
                    state_ = State::Idle;
                    playAlt();
                    switch (rand(1, 4))
                    {
                    case 1: sound(2); break;
                    case 2: sound(0); break;
                    case 3: sound(1); break;
                    }
                }
                else if (state_ == State::ZapOut && animFinished())
                    state_ = State::Off;
                else if (reacting())
                    tickReaction();
                if (state_ != State::Off)
                    advanceQuirks();
            }

            // The pet (or its stand-in) at petX, petY with this pose, one game tick. TickMiniPetZapAndFollowState.
            void tick(int petX, int petY, int pose)
            {
                if (trail_[size_t(write_)].x != petX || trail_[size_t(write_)].y != petY - 6)
                {
                    write_ = write_ == 0 ? kTrail - 1 : write_ - 1;
                    trail_[size_t(write_)] = {petX, petY - 6, pose};
                }
                if (state_ == State::Idle && lag() > 0x23)
                {
                    state_ = State::Following;
                    playForPose(trail_[size_t(read_)].pose & 0x7fff);
                    sound(rand(1, 3) == 1 ? 0 : 1);
                }
                else if (state_ == State::Following)
                {
                    const int oldPose = trail_[size_t(read_)].pose;
                    stepRead();
                    if (lag() > 0x24)
                        stepRead();
                    const int newPose = trail_[size_t(read_)].pose & 0x7fff;
                    if (newPose != (oldPose & 0x7fff))
                        playForPose(newPose);
                    if (lag() < 0x18)
                    {
                        state_ = State::Idle;
                        playForPose(trail_[size_t(read_)].pose & 0x7fff);
                    }
                }
                else if (state_ == State::ZapIn)
                {
                    if (animFinished())
                    {
                        state_ = State::Idle;
                        playForPose(trail_[size_t(read_)].pose & 0x7fff);
                        switch (rand(1, 4))
                        {
                        case 1: sound(2); break;
                        case 2: sound(0); break;
                        case 3: sound(1); break;
                        }
                    }
                }
                else if (state_ == State::ZapOut)
                {
                    if (animFinished())
                        state_ = State::Off;
                }
                else if (reacting())
                    tickReaction();
                if (state_ != State::Off)
                    advanceQuirks();
            }

            // The pet dug: the mini-pet reacts, glad if something came up (sound 2) or let down if not (sound 3). Only while it is out
            // and not in the middle of zapping or already reacting.
            void react(bool found)
            {
                if (state_ != State::Idle && state_ != State::Following)
                    return;
                if ((found ? spec(species_).foundIntro[0] : spec(species_).noItemIntro[0]) < 0)
                    return; // a species with no clip for it just carries on
                before_ = state_;
                state_ = found ? State::Found : State::NoItem;
                sub_ = 1;
            }
            bool reacting() const { return state_ == State::Found || state_ == State::NoItem; }

            // ---- what to draw ----
            struct Look
            {
                int animId = -1;
                int palette = 0;
                bool mirrored = false;
                bool effect = false; // the zap effect: no shadow
                int hoverDY = 0;      // the pixie's hover, already in y: the cloud over it ignores it
                bool oneShot = false; // a clip that plays once (the reactions' intro and outro): the walk session tells it the frame count
                int frame = 0;       // for an animation of n frames: frame % n (looping), or the one-shot position, see frameFor()
                int x = 0, y = 0;    // world position of the sprite's anchor
            };
            Look look() const
            {
                Look l;
                const TrailSlot &t = trail_[size_t(read_)];
                l.x = inRoom_ ? kRoomX : t.x;
                l.y = inRoom_ ? kRoomY : t.y;
                if (state_ == State::ZapIn || state_ == State::ZapOut)
                {
                    l.animId = kZapEffectAnim;
                    l.palette = kZapEffectPalette;
                    l.effect = true;
                    if (!inRoom_)
                        l.y -= 6; // DrawMiniPetAtTrailPosition draws the effect 6 higher than the pet itself (the room's spot is exact)
                    return l;
                }
                l.animId = animId_;
                l.mirrored = mirrored_;
                l.oneShot = effect_;
                const SpeciesData &sp = spec(species_);
                l.palette = sp.cycleCount > 0 ? sp.cycleBase + paletteStep_ : sp.palette;
                if (sp.hover)
                {
                    l.hoverDY = kHover[hoverStep_];
                    l.y += l.hoverDY;
                }
                return l;
            }
            // GetMiniPetSpriteWidth (0x0469c3): the sprite's height for the arrow over it, 35 more for the pixie (which hovers).
            int arrowExtra() const { return spec(species_).arrowExtra; }
            // The frame to show of an n-frame animation: the walk and idle animations loop, the effect plays once.
            int frameFor(int n) const
            {
                if (n <= 0)
                    return 0;
                const int f = animTicks_ * rate_ / 30; // the loop runs at 30 Hz; frame = ticks * rate / 30
                if (effect_)
                    return std::clamp(reverse_ ? n - 1 - f : f, 0, n - 1);
                return f % n;
            }
            // The one-shot effect has played to its end for a clip of n frames (the walk session knows n).
            void setEffectFrames(int n) { effectFrames_ = n; }

        private:
            std::array<TrailSlot, kTrail> trail_{};
            int write_ = 0, read_ = 19;
            State state_ = State::Off;
            int species_ = 0;
            int animId_ = -1;
            bool mirrored_ = false, effect_ = false, reverse_ = false;
            int animTicks_ = 0;
            int effectFrames_ = 6;
            int rate_ = kAnimRate;
            int poseNow_ = 3;                 // the pose it was last given (DAT_00197f): 0 left, 1 right, 2 up, 3 down
            State before_ = State::Idle;      // what it goes back to after a reaction
            int sub_ = 0, holdTicks_ = 0;
            int paletteStep_ = 0, hoverStep_ = 0;
            bool inRoom_ = false;

            // One step of the reaction's four phases: intro clip (and the sound), the main clip for half a second, the intro backwards, then
            // back to what it was doing.
            void tickReaction()
            {
                const bool found = state_ == State::Found;
                const int set = poseNow_ >= 2 ? 1 : 0;
                // the ROM draws it flipped for the hamster facing left and for the others facing right
                const SpeciesData &sp = spec(species_);
                const bool flip = sp.flipLeft ? poseNow_ == 0 : poseNow_ == 1;
                auto play = [&](int anim, bool loop, bool backwards, int rate)
                {
                    animId_ = anim;
                    mirrored_ = flip;
                    effect_ = !loop;
                    reverse_ = backwards;
                    animTicks_ = 0;
                    rate_ = rate;
                };
                if (sub_ == 1)
                {
                    play((found ? sp.foundIntro : sp.noItemIntro)[set], false, false, kAnimRate);
                    sound(found ? 2 : 3);
                    sub_ = 2;
                }
                else if (sub_ == 2)
                {
                    if (animFinished())
                    {
                        play((found ? sp.foundMain : sp.noItemMain)[set], true, false, found ? sp.foundMainRate : kAnimRate);
                        holdTicks_ = 0;
                        sub_ = 3;
                    }
                }
                else if (sub_ == 3)
                {
                    if (++holdTicks_ >= kReactHoldTicks)
                    {
                        play((found ? sp.foundIntro : sp.noItemIntro)[set], false, true, kAnimRate);
                        sub_ = 4;
                    }
                }
                else if (sub_ == 4 && animFinished())
                {
                    state_ = before_;
                    sub_ = 0;
                    playForPose(poseNow_);
                }
            }

            void advanceQuirks()
            {
                ++animTicks_;
                const SpeciesData &sp = spec(species_);
                if (sp.cycleCount > 0 && state_ != State::ZapIn && state_ != State::ZapOut)
                    paletteStep_ = paletteStep_ + 1 > sp.cycleCount - 1 ? 0 : paletteStep_ + 1;
                if (sp.hover && state_ != State::ZapIn && state_ != State::ZapOut)
                    hoverStep_ = hoverStep_ + 1 > 0x17 ? 0 : hoverStep_ + 1;
            }
            void playAlt()
            {
                animId_ = spec(species_).alt;
                mirrored_ = false;
                effect_ = false;
                animTicks_ = 0;
                rate_ = kAnimRate;
                poseNow_ = 3;
            }

            int rand(int lo, int hi) const { return randRange ? randRange(lo, hi) : lo; }
            void sound(int n) const
            {
                if (playSound && state_ != State::Off && spec(species_).sound[n] >= 0)
                    playSound(spec(species_).sound[n]);
            }
            void stepRead() { read_ = read_ == 0 ? kTrail - 1 : read_ - 1; }
            // GetMiniPetTrailFreeSpace: the positions between the write and the read cursor, counting both.
            int lag() const { return read_ > write_ ? read_ - write_ + 1 : 0x3d - (write_ - read_); }
            void playEffect(bool backwards)
            {
                effect_ = true;
                reverse_ = backwards;
                animTicks_ = 0;
                rate_ = kAnimRate;
            }
            bool animFinished() const { return animTicks_ * rate_ / 30 >= effectFrames_; }
            // PlayMiniPetAnimForRoom: the walk table while following, the idle table otherwise.
            void playForPose(int pose)
            {
                const int set = pose == 2 ? 1 : pose == 3 ? 2 : 0;
                animId_ = (state_ == State::Following ? spec(species_).walk : spec(species_).idle)[set];
                mirrored_ = pose == 1;
                effect_ = false;
                animTicks_ = 0;
                rate_ = kAnimRate;
                poseNow_ = pose;
            }
        };

    } // namespace minipet
} // namespace gp
