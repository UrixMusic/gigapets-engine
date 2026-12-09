// minipet_slot.hpp - the slot a mini-pet file is plugged into (docs/minipet.md, section 3.1).
//
// A folder stands in for the console's cart interface and a .minipet file for the docked handheld:
//   minipet_slot/   the files here are "plugged in"; the Zap key connects the one that is there
//   minipets/       where spare files live (nothing reads it; it is for the player to keep them in)
// Two or more files in the slot is fine until Zap is pressed: then nothing connects and the game says so.
// Taking the live mini-pet's file out of the slot zaps it out, like the ROM's disconnect (the link layer clears its feature flag).
#pragma once
#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include "minipet.hpp"

namespace gp
{
    namespace minipet
    {
        constexpr const char *kSlotFolder = "minipet_slot";
        constexpr const char *kHolderFolder = "minipets";
        constexpr const char *kExtension = ".minipet";
        constexpr int kConnectTicks = 45; // how long "searching" lasts before the link is made (1.5 s at 30 ticks/s); ours, the ROM waits for the handheld
        constexpr int kScanTicks = 30;    // how often the slot is looked at for a file that has been taken out

        enum class ZapResult
        {
            Ignored,   // already connecting, or the zap effect is still playing
            Searching, // a file is there: the link is being made
            ZappingOut,
            Empty,     // nothing plugged in
            TooMany,   // more than one file plugged in: "You cannot have more than 1 minipet plugged in!"
            BadFile,   // the file couldn't be read (message in error())
        };

        constexpr const char *kTooManyText = "You cannot have more than 1 minipet plugged in!";

        class Slot
        {
        public:
            Follower follower;
            std::function<void(int)> sfx;         // PlaySoundEffect(id)
            std::function<void(int)> stopSfx;     // StopSoundChannelsByTag(id)
            std::function<bool(int)> sfxActive;
            std::string root; // where the folders are (the game's folder); empty = the working directory

            const std::optional<MiniPetFile> &live() const { return live_; }
            std::optional<MiniPetFile> &live() { return live_; }
            bool searching() const { return searchLeft_ > 0; }
            const std::string &error() const { return error_; }
            bool connected() const { return live_.has_value(); }

            std::string slotPath() const { return join(kSlotFolder); }
            std::string holderPath() const { return join(kHolderFolder); }

            // Makes both folders, so the player has somewhere to drop files. Harmless if they exist or can't be made.
            void ensureFolders() const
            {
                std::error_code ec;
                std::filesystem::create_directories(slotPath(), ec);
                std::filesystem::create_directories(holderPath(), ec);
            }

            // The .minipet files in the slot, sorted.
            std::vector<std::string> files() const
            {
                std::vector<std::string> out;
                std::error_code ec;
                for (std::filesystem::directory_iterator it(slotPath(), ec), end; !ec && it != end; it.increment(ec))
                {
                    std::error_code e2;
                    if (!it->is_regular_file(e2))
                        continue;
                    std::string ext = it->path().extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                    if (ext == kExtension)
                        out.push_back(it->path().string());
                }
                std::sort(out.begin(), out.end());
                return out;
            }

            // The Zap key. petX, petY is where the pet stands (a mini-pet appears next to it).
            ZapResult zap(int petX, int petY)
            {
                error_.clear();
                if (searchLeft_ > 0)
                    return ZapResult::Ignored;
                if (follower.state() == State::ZapIn || follower.state() == State::ZapOut)
                    return ZapResult::Ignored;
                if (live_)
                {
                    stopLink();
                    if (sfx) sfx(kZapSound);
                    follower.zapOut();
                    flush();
                    return ZapResult::ZappingOut;
                }
                const std::vector<std::string> f = files();
                if (f.empty())
                    return ZapResult::Empty;
                if (f.size() > 1)
                    return ZapResult::TooMany;
                MiniPetFile file;
                if (!file.load(f[0], &error_))
                    return ZapResult::BadFile;
                pending_ = std::move(file);
                pendingX_ = petX;
                pendingY_ = petY;
                searchLeft_ = kConnectTicks;
                if (sfx) sfx(kZapSoundLoop);
                return ZapResult::Searching;
            }

            // Once per game tick, after the world's step. The pet's position and pose are for the follower.
            void tick(int petX, int petY, int pose, bool inRoom = false)
            {
                if (++scanClock_ >= kScanTicks)
                {
                    scanClock_ = 0;
                    checkPlugged();
                }
                if (searchLeft_ > 0)
                {
                    if (sfx && sfxActive && !sfxActive(kZapSoundLoop))
                        sfx(kZapSoundLoop); // keep the searching sound going
                    if (--searchLeft_ == 0 && pending_)
                    {
                        stopLink();
                        if (sfx) sfx(kZapSound);
                        live_ = std::move(pending_);
                        pending_.reset();
                        follower.zapIn(live_->species, pendingX_, pendingY_);
                    }
                }
                if (inRoom)
                    follower.tickRoom();
                else
                    follower.tick(petX, petY, pose);
                if (live_ && !follower.active()) // it has finished zapping out
                {
                    flush();
                    live_.reset();
                }
            }

            // AdjustPersonalityStat's mirror: while the mini-pet is out, its stat takes the same change.
            void mirror(int stat, int delta)
            {
                if (live_ && follower.active() && live_->mirror(stat, delta))
                    dirty_ = true;
            }

            // The items kept in it (empty when none is out): how many of an item, and a move of +n (given) or -n (taken).
            int stored(const std::string &id) const
            {
                if (!live_ || !follower.active())
                    return 0;
                const auto it = live_->items.find(id);
                return it == live_->items.end() ? 0 : it->second;
            }
            void addStored(const std::string &id, int n)
            {
                if (!live_ || !follower.active())
                    return;
                int &c = live_->items[id];
                c = std::clamp(c + n, 0, kItemMax);
                if (c == 0)
                    live_->items.erase(id);
                dirty_ = true;
                flush();
            }

            // A care stat is set (a mod's, or the pet being washed): kept in the file.
            void setCare(int which, int value)
            {
                if (live_ && which >= 0 && which < 4 && live_->care[size_t(which)] != value)
                {
                    live_->care[size_t(which)] = value;
                    dirty_ = true;
                    flush();
                }
            }

            // Writes the live file if anything changed.
            void flush()
            {
                if (live_ && dirty_)
                {
                    live_->save();
                    dirty_ = false;
                }
            }

            // The area or room changed: the mini-pet is put next to the pet again, standing (InitMiniPetZapAnimation).
            void reseed(int petX, int petY)
            {
                if (follower.state() == State::Idle || follower.state() == State::Following)
                    follower.reseed(petX, petY);
            }

        private:
            std::optional<MiniPetFile> live_, pending_;
            int searchLeft_ = 0, pendingX_ = 0, pendingY_ = 0, scanClock_ = 0;
            bool dirty_ = false;
            std::string error_;

            std::string join(const char *folder) const
            {
                return root.empty() ? std::string(folder) : (std::filesystem::path(root) / folder).string();
            }
            void stopLink()
            {
                if (stopSfx)
                    stopSfx(kZapSoundLoop);
            }
            // A file taken out of the slot: a link being made is dropped; a live mini-pet zaps out.
            void checkPlugged()
            {
                if (searchLeft_ <= 0 && !live_)
                    return;
                const std::string &p = searchLeft_ > 0 && pending_ ? pending_->path : live_ ? live_->path : std::string();
                std::error_code ec;
                if (!p.empty() && std::filesystem::exists(p, ec))
                    return;
                if (searchLeft_ > 0)
                {
                    searchLeft_ = 0;
                    pending_.reset();
                    stopLink();
                }
                else if (live_)
                {
                    live_->path.clear(); // the file is gone: a save would only bring it back
                    dirty_ = false;
                    if (follower.state() != State::ZapOut)
                    {
                        if (sfx) sfx(kZapSound);
                        follower.zapOut();
                    }
                }
            }
        };

    } // namespace minipet
} // namespace gp
