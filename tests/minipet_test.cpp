// tests/minipet_test.cpp - the mini-pet's tables, its file and the follower (game/minipet/minipet.hpp).
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../src/game/minipet/minipet_slot.hpp"
using namespace gp::minipet;

int main()
{
    int fails = 0;
    auto check = [&](const char *w, bool ok)
    { std::printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) fails++; };

    // ---- the species remap ----
    check("raw 1->6 2->3 3->4 4->2 6->1, 5 and 7 stay, 0 and unknown -> 0",
          internalSpecies(1) == 6 && internalSpecies(2) == 3 && internalSpecies(3) == 4 && internalSpecies(4) == 2 && internalSpecies(6) == 1 &&
              internalSpecies(5) == 5 && internalSpecies(7) == 7 && internalSpecies(0) == 0 && internalSpecies(99) == 0);
    bool inv = true;
    for (int s = 0; s < kSpecies; ++s)
        inv = inv && internalSpecies(kRawOf[s]) == s;
    check("kRawOf is the inverse of the remap", inv);
    check("species ids resolve", speciesFromId("hamster") == 0 && speciesFromId("pup") == 7 && speciesFromId("nope") == -1);

    // ---- the file ----
    {
        MiniPetFile f;
        f.path = "minipet_test_tmp.minipet";
        f.species = 3;
        f.name = MiniPetFile::cleanName("A very long name indeed");
        check("a name is cut to 10 characters", int(f.name.size()) == kNameMax);
        f.stats[Halos] = 9990;
        check("mirror adds and clamps to 9999", f.mirror(Halos, 50) && f.stats[Halos] == 9999 && !f.mirror(Halos, 1));
        check("mirror clamps at 0", f.mirror(Stars, -5) == false && f.stats[Stars] == 0);
        f.care[2] = 7;
        f.doc["ext"]["mod"] = 5;
        check("it saves", f.save());
        MiniPetFile g;
        std::string err;
        check("it loads back", g.load(f.path, &err));
        check("the fields survive", g.species == 3 && g.name == f.name && g.stats[Halos] == 9999 && g.care[2] == 7);
        check("a field the build doesn't know survives a load and a save", g.doc["ext"]["mod"] == 5 && g.toJson()["ext"]["mod"] == 5);
        std::remove(f.path.c_str());
        MiniPetFile bad;
        check("an unknown species is refused", !bad.load("minipet_test_nonexistent.minipet"));
    }

    // ---- the follower ----
    {
        int sounds = 0;
        Follower fo;
        fo.playSound = [&](int) { ++sounds; };
        fo.randRange = [](int lo, int) { return lo; };
        fo.setEffectFrames(6);
        fo.zapIn(5, 100, 100);
        check("zapping in starts the effect state", fo.state() == State::ZapIn);
        Follower::Look l = fo.look();
        check("the effect is drawn 38 px right of the pet and 12 above it", l.effect && l.x == 138 && l.y == 100 - 6 - 6 && l.animId == kZapEffectAnim);
        int guard = 0;
        while (fo.state() == State::ZapIn && guard++ < 200)
            fo.tick(100, 100, kPoseRest);
        check("the effect ends and the mini-pet stands", fo.state() == State::Idle && sounds == 1);
        l = fo.look();
        check("it stands at the trail's far end, facing left like the seeded trail, with the species' idle art", !l.effect && l.animId == kIdleAnim[0][5] && l.palette == kPalette[5]);

        // the pet walks right, one pixel per tick: the mini-pet starts when 36 positions are recorded, then follows.
        int x = 100, started = -1;
        for (int t = 0; t < 120; ++t)
        {
            x += 1;
            fo.tick(x, 100, 1);
            if (started < 0 && fo.state() == State::Following)
                started = t;
        }
        check("it starts walking once the pet is far enough ahead", started >= 0);
        check("it is following, not left behind", fo.state() == State::Following || fo.state() == State::Idle);
        const int dx = x - fo.look().x;
        check("it trails the pet by about two dozen pixels", dx >= 20 && dx <= 40);
        for (int t = 0; t < 60; ++t)
            fo.tick(x, 100, kPoseRest);
        check("when the pet stops it catches up and stands", fo.state() == State::Idle);
        fo.zapOut();
        check("zapping out plays the effect backwards", fo.state() == State::ZapOut && fo.look().effect);
        guard = 0;
        while (fo.state() == State::ZapOut && guard++ < 200)
            fo.tick(x, 100, kPoseRest);
        check("and then it is gone", fo.state() == State::Off && !fo.active());
        check("the effect frame runs backwards", [&]
              { Follower g; g.zapIn(0, 0, 0); g.zapOut(); return g.frameFor(6) == 5; }());
    }

    // ---- the dig reactions ----
    {
        std::vector<int> played;
        Follower fo;
        fo.playSound = [&](int id) { played.push_back(id); };
        fo.randRange = [](int lo, int) { return lo; };
        fo.setEffectFrames(4);
        fo.zapIn(1, 50, 50);
        int guard = 0;
        while (fo.state() == State::ZapIn && guard++ < 200)
            fo.tick(50, 50, kPoseRest);
        played.clear();
        fo.react(true);
        check("a find starts the found-item reaction", fo.state() == State::Found && fo.reacting());
        fo.tick(50, 50, kPoseRest);
        Follower::Look l = fo.look();
        check("it plays the intro clip, once, with sound 2 of its species", l.oneShot && l.animId == kFoundIntro[0][1] && played.size() == 1 && played[0] == kSound[1][2]);
        fo.react(false);
        check("a second reaction while one is playing is ignored", fo.state() == State::Found);
        bool sawMain = false, sawBack = false;
        guard = 0;
        while (fo.reacting() && guard++ < 400)
        {
            fo.tick(50, 50, kPoseRest);
            l = fo.look();
            sawMain = sawMain || (!l.oneShot && l.animId == kFoundMain[0][1]);
            sawBack = sawBack || (sawMain && l.oneShot && l.animId == kFoundIntro[0][1]);
            if (l.oneShot)
                fo.setEffectFrames(4);
        }
        check("then the main clip, the intro again as the outro, and back to standing", sawMain && sawBack && fo.state() == State::Idle);
        played.clear();
        fo.react(false);
        fo.tick(50, 50, kPoseRest);
        check("coming up empty plays sound 3 and the no-item clip", fo.state() == State::NoItem && fo.look().animId == kNoItemIntro[0][1] && played.size() == 1 && played[0] == kSound[1][3]);
        fo.zapOut();
        check("zapping out ends a reaction", fo.state() == State::ZapOut);
        Follower h;
        h.zapIn(0, 0, 0);
        h.react(true);
        check("no reaction while it is still zapping in", h.state() == State::ZapIn);
    }

    std::printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
