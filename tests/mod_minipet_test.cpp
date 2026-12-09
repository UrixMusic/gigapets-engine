// mod_minipet_test.cpp - the `minipet` record: a mod's own mini-pet species, a copy of another, a patch of a ROM one, and the .minipet file naming them.
#include "../src/mods/mod_loader.hpp"
#include "../src/loaders/png.hpp"
#include <iostream>

using namespace gp;
using namespace gp::minipet;

static int g_fail = 0;
#define CHECK(c)                                                   \
    do                                                             \
    {                                                              \
        if (!(c))                                                  \
        {                                                          \
            std::cerr << "FAIL line " << __LINE__ << ": " #c "\n"; \
            ++g_fail;                                              \
        }                                                          \
    } while (0)

static void writeFile(const fs::path &p, const std::string &s)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p) << s;
}
static void solidPng(const fs::path &p)
{
    fs::create_directories(p.parent_path());
    std::vector<uint8_t> px(4 * 4 * 4, 200);
    writePng(p.string(), 4, 4, px);
}
static bool mentions(const std::vector<std::string> &v, const std::string &s)
{
    for (const auto &e : v)
        if (e.find(s) != std::string::npos)
            return true;
    return false;
}

static ContentDB baseDb()
{
    ContentDB db;
    db.put(TextDef{"base:text/1", "Hello"});
    ItemDef it;
    it.id = "base:item/71";
    db.put(std::move(it));
    return db;
}

int main()
{
    CHECK(speciesCount() == kSpecies && spec(0).recordId == "base:minipet/hamster" && spec(3).hover && spec(4).cycleCount == kPuffballPaletteCount);
    CHECK(speciesFromId("hamster") == 0 && speciesFromId("base:minipet/pup") == 7 && speciesFromId("nope") == -1);

    const fs::path root = fs::temp_directory_path() / "gp_minipettest";
    fs::remove_all(root);
    writeFile(root / "fx" / "manifest.json", R"({"id":"fx","version":"1.0","game_api":"1"})");
    solidPng(root / "fx" / "a.png");
    writeFile(root / "fx" / "data" / "a.json", R"([
 {"type":"anim","mode":"add","id":"fx:anim/idle","frames":[{"png":"a.png"}]},
 {"type":"anim","mode":"add","id":"fx:anim/walk","frames":[{"png":"a.png"}]}
])");
    writeFile(root / "fx" / "data" / "m.json", R"([
 {"type":"minipet","mode":"add","id":"fx:minipet/fox","name":"Fox","palette":99,"sounds":[1,2,3,4],
  "idle":["fx:anim/idle",200,201],"walk":["fx:anim/walk",210,211],
  "found":{"intro":[300,301],"main":[302,303],"main_rate":8},"hover":true,"arrow_extra":20,"foods":["base:item/71",72]},
 {"type":"minipet","mode":"add","id":"fx:minipet/bighamster","based_on":"base:minipet/hamster","name":"Big","flip_left":false},
 {"type":"minipet","mode":"patch","id":"base:minipet/pup","palette":4660}
])");
    ContentDB db = baseDb();
    ModReport rep = importMods(db, root);
    for (const auto &e : rep.errors)
        std::cerr << e << "\n";
    CHECK(rep.errors.empty());
    CHECK(speciesCount() == kSpecies + 2);

    const int fox = speciesFromId("fx:minipet/fox");
    CHECK(fox == kSpecies && spec(fox).name == "Fox" && spec(fox).palette == 99 && spec(fox).raw == -1);
    CHECK(spec(fox).sound[2] == 3 && spec(fox).idle[1] == 200 && spec(fox).walk[2] == 211 && spec(fox).foundMain[1] == 303 && spec(fox).foundMainRate == 8);
    CHECK(spec(fox).idle[0] >= 0 && spec(fox).idle[0] == spec(fox).idle[0] && spec(fox).alt == spec(fox).idle[2]);
    CHECK(spec(fox).hover && spec(fox).arrowExtra == 20 && spec(fox).foods.size() == 2 && spec(fox).foods[0] == 71 && spec(fox).foods[1] == 72);
    CHECK(spec(fox).noItemIntro[0] < 0); // no clip given: no reaction

    const int big = speciesFromId("fx:minipet/bighamster");
    CHECK(big == kSpecies + 1 && spec(big).palette == spec(0).palette && spec(big).idle[0] == spec(0).idle[0] && !spec(big).flipLeft && spec(big).raw == -1);
    CHECK(spec(0).flipLeft); // the copy did not change the original
    CHECK(spec(7).palette == 4660 && spec(7).walk[0] == kWalkAnim[0][7]); // the patch changed only what it named

    { // loading again gives the same table, not more
        ContentDB again = baseDb();
        ModReport r2 = importMods(again, root);
        CHECK(r2.errors.empty() && speciesCount() == kSpecies + 2 && speciesFromId("fx:minipet/fox") == kSpecies);
    }

    { // a .minipet file names one by its record id; a ROM one still saves by its short id
        MiniPetFile f;
        f.path = (root / "x.minipet").string();
        f.species = speciesFromId("fx:minipet/fox");
        f.name = "Rusty";
        CHECK(f.save());
        MiniPetFile g;
        std::string err;
        CHECK(g.load(f.path, &err) && g.species == f.species && g.toJson()["species"] == "fx:minipet/fox");
        f.species = 2;
        CHECK(f.save());
        CHECK(g.load(f.path, &err) && g.species == 2 && g.toJson()["species"] == "tomcat");
        writeFile(root / "y.minipet", R"({"species":"base:minipet/bunny","name":"B"})");
        CHECK(g.load((root / "y.minipet").string(), &err) && g.species == 5);
    }

    { // a fox's foods are in the give list; the others' are not
        CHECK(acceptsItem(fox, 71, 0, 0) && acceptsItem(fox, 72, 0, 0) && !acceptsItem(fox, 0x40, 0, 0) && acceptsItem(0, 0x47, 0, 0));
    }

    { // it follows the fox's tables
        Follower fo;
        std::vector<int> played;
        fo.playSound = [&](int id) { played.push_back(id); };
        fo.randRange = [](int lo, int) { return lo; };
        fo.setEffectFrames(2);
        fo.zapIn(fox, 50, 50);
        int guard = 0;
        while (fo.state() == State::ZapIn && guard++ < 200)
            fo.tick(50, 50, kPoseRest);
        CHECK(fo.state() == State::Idle && fo.look().animId == spec(fox).idle[0] && fo.look().palette == 99 && fo.arrowExtra() == 20);
        played.clear();
        fo.react(false); // the fox has no no-item clip: nothing happens
        CHECK(fo.state() == State::Idle && played.empty());
        fo.react(true);
        fo.tick(50, 50, kPoseRest);
        CHECK(fo.state() == State::Found && fo.look().animId == spec(fox).foundIntro[0] && played.size() == 1 && played[0] == 3);
    }

    auto bad = [&](const std::string &rec, const std::string &needle)
    {
        const fs::path r2 = fs::temp_directory_path() / "gp_minipettest2";
        fs::remove_all(r2);
        writeFile(r2 / "b" / "manifest.json", R"({"id":"b","version":"1.0","game_api":"1"})");
        writeFile(r2 / "b" / "data" / "m.json", "[" + rec + "]");
        ContentDB d = baseDb();
        ModReport r = importMods(d, r2);
        const bool ok = mentions(r.errors, needle);
        if (!ok)
            for (const auto &e : r.errors)
                std::cerr << "  got: " << e << "\n";
        fs::remove_all(r2);
        return ok;
    };
    const std::string head = R"({"type":"minipet","mode":"add","id":"b:minipet/x",)";
    CHECK(bad(head + R"("palette":1})", "needs 'palette', 'idle' and 'walk'"));
    CHECK(bad(head + R"("palette":1,"idle":[1,2,3],"walk":[1,2]})", "'walk' must be a list of 3"));
    CHECK(bad(head + R"("based_on":"base:minipet/nope"})", "based_on"));
    CHECK(bad(head + R"("based_on":"base:minipet/pup","sounds":[1,2,3]})", "'sounds' must be a list of 4"));
    CHECK(bad(head + R"("based_on":"base:minipet/pup","foods":["mymod:item/x"]})", "foods"));
    CHECK(bad(head + R"("based_on":"base:minipet/pup","found":{"intro":[1,2],"oops":1}})", "unknown field 'oops'"));
    CHECK(bad(head + R"("based_on":"base:minipet/pup","nope":1})", "unknown field 'nope'"));
    CHECK(bad(R"({"type":"minipet","mode":"add","id":"other:minipet/x","based_on":"base:minipet/pup"})", "own prefix"));
    CHECK(bad(R"({"type":"minipet","mode":"patch","id":"base:minipet/zzz","palette":1})", "no such mini-pet"));
    CHECK(speciesCount() == kSpecies); // the last load had no mini-pets: the table is back to the ROM's

    fs::remove_all(root);
    if (g_fail)
    {
        std::cerr << g_fail << " failed\n";
        return 1;
    }
    std::cout << "mod_minipet_test: all passed\n";
    return 0;
}
