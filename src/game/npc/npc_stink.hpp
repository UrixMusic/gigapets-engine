// npc_stink.hpp - stink spreading between the pet and the NPC it is standing next to.
//
// TickCareStatWatchdog conditions 9 and 11 (read from the ROM and from a RAM dump, blocks at 0x1ed5 and 0x1ee3):
//   condition 9, a timer of 45 ROM ticks (0.75 s), once more than 3 quests are done. With the selected NPC (the one the pet can
//   talk to; RAM 0x1a9f):
//     pet stinky (Cleanliness <= 0x19): near an NPC that is not stinky, count; a different NPC than last time restarts the count at 1;
//     pet clean:                         near a stinky NPC, count.
//     Anything else counts nothing. The count (RAM 0x1e94) is NOT cleared by walking away, only when it pays off.
//   condition 11, when the count reaches 45 (about 34 s of such checks): the count goes back to 0, and
//     pet stinky: the NPC beside it becomes stinky (SetPetFlagBit8, flag 0x100: the stink cloud);
//     pet clean:  the pet's Cleanliness drops by 0x50 (AdjustCareStat(5, -0x50)).
// The minipet-link branch of condition 9 (RAM dump: condition 10 is a variable watch on RAM 0x1e93, threshold 10), more than 3 quests,
// with the mini-pet out (RAM 0x1980):
//     mini-pet dirty (its hygiene <= 0x19): adds to the same count as above (RAM 0x1e94), so condition 11 can dirty a clean pet;
//     mini-pet clean, pet stinky:           adds to its own count (RAM 0x1e93).
//   condition 10, when that count reaches 10 (about 7.5 s of such checks): back to 0, and the mini-pet becomes dirty
//     (SetMiniPetReactionIndicatorActive(1): its hygiene goes to 0x14, the stink cloud).
#pragma once
#include "../../engine/tuning.hpp"
#include "../pet/thought_bubble.hpp"

namespace gp
{

    constexpr int kStinkCheckRomTicks = 45, kStinkCountNeeded = 45, kStinkHygieneDrop = 0x50, kMiniStinkCountNeeded = 10;
    constexpr int kStinkCheckTicks = int(romToSim(kStinkCheckRomTicks)); // 23 steps of the 30 Hz sim

    struct StinkTransfer
    {
        double accum = 0; // reference steps (refStep)
        int count = 0;
        int lastNpc = -1;
        int miniCount = 0; // a stinky pet beside a clean mini-pet (RAM 0x1e93)
    };

    // The mini-pet as the stink check sees it.
    struct MiniLink
    {
        bool out = false;   // zapped in / following (RAM 0x1980)
        bool dirty = false; // its hygiene is at or below 0x19
    };

    enum class StinkEvent
    {
        None,
        NpcStinks, // the NPC beside a stinky pet is now stinky
        PetStinks  // a clean pet's Cleanliness drops (call adjustCare(Cleanliness, -kStinkHygieneDrop))
    };

    // One sim step. npcIndex = the selected NPC's pool index, -1 for none; npcStinky = whether it already stinks.
    // miniStinks (optional) is set when the pet's smell has passed to its mini-pet (condition 10).
    inline StinkEvent stinkTransferStep(StinkTransfer &s, int quests, int hygiene, int npcIndex, bool npcStinky, MiniLink mini = {},
                                        bool *miniStinks = nullptr)
    {
        if ((s.accum += refStep()) < tuning().stinkCheckTicks)
            return StinkEvent::None;
        s.accum = 0;
        if (quests <= 3)
            return StinkEvent::None;
        const bool petStinky = hygiene < kStinkBelow; // Cleanliness <= 0x19
        if (mini.out)
        {
            if (mini.dirty)
                ++s.count;
            else if (petStinky && ++s.miniCount >= kMiniStinkCountNeeded)
            {
                s.miniCount = 0;
                if (miniStinks)
                    *miniStinks = true;
            }
        }
        if (npcIndex >= 0)
        {
            if (petStinky && !npcStinky)
            {
                if (npcIndex == s.lastNpc)
                    ++s.count;
                else
                {
                    s.count = 1;
                    s.lastNpc = npcIndex;
                }
            }
            else if (!petStinky && npcStinky)
                ++s.count;
        }
        if (s.count < tuning().stinkCountNeeded)
            return StinkEvent::None;
        s.count = 0;
        if (petStinky)
            return npcIndex >= 0 && !npcStinky ? StinkEvent::NpcStinks : StinkEvent::None;
        return StinkEvent::PetStinks;
    }

} // namespace gp
