// walk_script_bindings.hpp - connects the Lua host (ScriptHost) to the running game.
//
// This is the one place the script API meets the engine: every callback ScriptApi has is filled in here.
// New script API functions (and ctx.player) go here as more callbacks on ScriptApi.
// Include after walk_services.hpp.
#pragma once
#include "walk_services.hpp"
#include "../quests/side_quest.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>

namespace walk
{

// say / ask with { speaker = ... }: the speaker's name leads the text, on a line of its own.
inline std::string withSpeaker(WalkServices &svc, std::string text)
{
    const std::string sp = svc.scripts.takeSaySpeaker();
    if (sp.empty())
        return text;
    const gp::NpcDef *n = svc.db.npc(sp);
    if (!n || n->nameText.empty() || !svc.db.hasText(n->nameText))
        return text;
    return svc.db.textOr(n->nameText) + '\n' + text;
}

// Text queued by scripts' say(): shows the next one as a message box. The main loop calls this every tick, so a queued
// text appears as soon as nothing else is being said (never lost, never overwriting the game's own box). A box closing
// shows the one after it at once (Dialogue::choose closes first, so the callback may open the next box).
inline void showNextSay(WalkServices &svc)
{
    auto &q = svc.S.script.sayQueue;
    if (q.empty() || svc.dialogue.open())
        return;
    auto item = std::move(q.front());
    q.pop_front();
    gp::DialogueBox b = gp::messageBox(std::move(item.text));
    if (!item.portrait.empty())
        if (const gp::NpcDef *pn = svc.db.npc(item.portrait))
            b.portrait = gp::uiSpriteId(pn->portraitSprite, pn->portraitPalette);
    if (item.answer) // ask(): Yes / No, then the script goes on (it may queue more), then whatever is next is shown
    {
        b.kind = gp::BoxKind::Confirm;
        b.onYes = [&svc, answer = item.answer]
        {
            answer(true);
            showNextSay(svc);
        };
        b.onNo = [&svc, answer = item.answer]
        {
            answer(false);
            showNextSay(svc);
        };
    }
    else
        b.onYes = [&svc]
        { showNextSay(svc); };
    svc.dialogue.show(std::move(b));
}

inline void bindScripts(WalkServices &svc)
{
    gp::ScriptApi &api = svc.scripts.api();

    // Errors inside a hook happen while the game runs, long after the startup checks: print them when they happen
    // (the host also keeps them in errors()). Set here, after loading, so startup errors aren't printed twice.
    api.onError = [](const std::string &message)
    { std::fprintf(stderr, "script error: %s\n", message.c_str()); };

    // ---- world ----
    // world.drop(itemId, x, y): false for an item the db doesn't know. Lands in the session-only ground items.
    api.drop = [&svc](const std::string &id, int x, int y)
    {
        const gp::ItemDef *it = svc.db.item(id);
        if (!it)
            return false;
        svc.events.placeAt(svc.currentArea(), it->index, x, y, false);
        return true;
    };

    // ---- say(textId, vars) ----
    // The text is looked up by id; "%s" becomes the pet's name (as in NPC lines), then {name} placeholders are filled
    // from `vars` (fillTemplate; substituted values are not scanned again, so mod text can't inject a format).
    // A hook can queue at most 16 boxes, so a runaway loop can't bury the player in dialogue.
    api.say = [&svc](const std::string &id, const gp::ScriptApi::SayVars &vars)
    {
        static std::set<std::string> warned;
        if (!svc.db.hasText(id))
        {
            if (warned.insert(id).second)
                std::fprintf(stderr, "script warning: say(\"%s\"): no such text\n", id.c_str());
            return false;
        }
        auto &q = svc.S.script.sayQueue;
        if (q.size() >= 16)
            return false;
        // Only queued here: the main loop shows it on the next tick, after any dialogue the game opens right after
        // the hook (a hook that does not take over), so a script's text never gets overwritten.
        q.push_back({withSpeaker(svc, gp::fillTemplateVars(gp::fmtAll(svc.db.textOr(id), svc.player.name), vars)), nullptr, svc.scripts.takeSayPortrait()});
        return true;
    };
    // db.item / npc / area / species and db.list: the records as the game has them (after every mod)
    api.dbGet = [&svc](const std::string &kind, const std::string &id, gp::ScriptApi::DbRow &row)
    {
        using gp::ScriptApi;
        auto put = [&row](const char *k, ScriptApi::DbValue v) { row.emplace_back(k, std::move(v)); };
        auto text = [&svc](const std::string &t) { return t.empty() || !svc.db.hasText(t) ? std::string() : svc.db.textOr(t); };
        const std::string mod = id.substr(0, id.find(':'));
        if (kind == "item")
        {
            const gp::ItemDef *it = svc.db.item(id);
            if (!it)
                return false;
            put("id", it->id);
            put("mod", mod);
            put("name", text(it->name));
            put("plural", text(it->plural));
            put("type", (long long)it->type);
            put("price", (long long)it->price);
            put("maxQty", (long long)it->maxQty);
            return true;
        }
        if (kind == "npc")
        {
            const gp::NpcDef *n = svc.db.npc(id);
            if (!n)
                return false;
            const gp::AreaDef *a = svc.db.areaByLegacy(n->area);
            put("id", n->id);
            put("mod", mod);
            put("name", text(n->nameText));
            put("area", a ? a->id : std::string());
            put("x", (long long)n->x);
            put("y", (long long)n->y);
            put("stationary", n->stationary);
            put("species", n->speciesId);
            put("halos", (long long)n->halos);
            put("pitchforks", (long long)n->pitchforks);
            put("stars", (long long)n->stars);
            put("lightbulbs", (long long)n->lightbulbs);
            put("befriendOdds", (long long)n->befriendOdds);
            put("questMin", (long long)n->questMin);
            put("questMax", (long long)n->questMax);
            return true;
        }
        if (kind == "area")
        {
            const gp::AreaDef *a = svc.db.area(id);
            if (!a)
                return false;
            put("id", a->id);
            put("mod", mod);
            put("name", text(a->name));
            put("width", (long long)a->widthPx());
            put("height", (long long)a->heightPx());
            put("diggable", a->diggable);
            put("music", (long long)a->music);
            put("objects", (long long)a->objects.size());
            return true;
        }
        const gp::SpeciesDef *s = svc.db.species(id);
        if (!s)
            return false;
        put("id", s->id);
        put("mod", mod);
        put("defaultPalette", (long long)s->defaultPalette);
        put("ownIllness", (long long)s->ownIllness);
        put("health", (long long)s->startHealth);
        put("hunger", (long long)s->startHunger);
        put("happiness", (long long)s->startHappiness);
        put("cleanliness", (long long)s->startCleanliness);
        put("tiredness", (long long)s->startTiredness);
        put("moneyMin", (long long)s->startMoneyMin);
        put("moneyMax", (long long)s->startMoneyMax);
        put("starterRoom", s->starterRoom);
        return true;
    };
    api.dbList = [&svc](const std::string &kind)
    {
        std::vector<std::string> out;
        if (kind == "item")
            for (const gp::ItemDef &i : svc.db.items())
                out.push_back(i.id);
        else if (kind == "npc")
            for (const gp::NpcDef *n : svc.db.allNpcs())
                out.push_back(n->id);
        else if (kind == "area")
            for (const auto &kv : svc.db.allAreas())
                out.push_back(kv.first);
        else if (kind == "species")
            for (const gp::SpeciesDef *s : svc.db.allSpecies())
                out.push_back(s->id);
        return out;
    };
    api.textGet = [&svc](const std::string &id, const gp::ScriptApi::SayVars &vars, std::string &out)
    {
        if (!svc.db.hasText(id))
            return false;
        out = gp::fillTemplateVars(gp::fmtAll(svc.db.textOr(id), svc.player.name), vars);
        return true;
    };
    // ask(textId, vars): the same, as a yes/no question; the script waits for the reply (see ScriptHost::answerRoutine).
    api.ask = [&svc](const std::string &id, const gp::ScriptApi::SayVars &vars, std::function<void(bool)> answer)
    {
        static std::set<std::string> warned;
        if (!svc.db.hasText(id))
        {
            if (warned.insert(id).second)
                std::fprintf(stderr, "script warning: ask(\"%s\"): no such text\n", id.c_str());
            return false;
        }
        auto &q = svc.S.script.sayQueue;
        if (q.size() >= 16)
            return false;
        q.push_back({withSpeaker(svc, gp::fillTemplateVars(gp::fmtAll(svc.db.textOr(id), svc.player.name), vars)), std::move(answer), svc.scripts.takeSayPortrait()});
        return true;
    };

    // ---- objective.* ----
    // The HUD lines (drawn by walk.cpp's drawQuestHud) live on the Player, so they are saved with it.
    api.setObjective = [&svc](const std::string &id, const std::string &text, const std::string &item, int need)
    {
        static std::set<std::string> warned;
        if ((!text.empty() && !svc.db.hasText(text)) || (!item.empty() && !svc.db.item(item)))
        {
            if (warned.insert(id).second)
                std::fprintf(stderr, "script warning: objective.set(\"%s\"): unknown %s\n", id.c_str(), !text.empty() && !svc.db.hasText(text) ? "text" : "item");
            return false;
        }
        gp::ScriptObjective o;
        o.id = id;
        o.text = text;
        o.item = item;
        o.need = need;
        return svc.player.setObjective(std::move(o));
    };
    api.clearObjective = [&svc](const std::string &id)
    { return svc.player.clearObjective(id); };
    api.hasObjective = [&svc](const std::string &id)
    { return svc.player.objective(id) != nullptr; };

    // ---- quest.* and counter.* ----
    api.sideState = [&svc](const std::string &id) -> std::string
    {
        const gp::SideQuestDef *q = svc.db.sideQuest(id);
        return q ? gp::sideStateName(gp::sideState(svc.player, *q)) : "";
    };
    api.sideStart = [&svc](const std::string &id)
    {
        const gp::SideQuestDef *q = svc.db.sideQuest(id);
        if (!q || gp::sideState(svc.player, *q) == gp::SideState::Active)
            return false;
        gp::sideStart(svc.player, *q);
        return true;
    };
    api.sideComplete = [&svc](const std::string &id)
    {
        const gp::SideQuestDef *q = svc.db.sideQuest(id);
        if (!q || gp::sideState(svc.player, *q) != gp::SideState::Active)
            return false;
        auto &f = svc.S.script.sideComplete;
        if (std::find(f.begin(), f.end(), id) == f.end())
            f.push_back(id);
        return true;
    };
    api.sideAbandon = [&svc](const std::string &id)
    {
        const gp::SideQuestDef *q = svc.db.sideQuest(id);
        if (!q || gp::sideState(svc.player, *q) != gp::SideState::Active)
            return false;
        gp::sideAbandon(svc.player, *q);
        return true;
    };
    api.sideActive = [&svc]
    {
        std::vector<std::string> ids;
        for (const gp::SideQuestDef &q : svc.db.sideQuests())
            if (gp::sideState(svc.player, q) == gp::SideState::Active)
                ids.push_back(q.id);
        return ids;
    };
    api.sideInfo = [&svc](const std::string &id)
    {
        gp::SideQuestInfo r;
        const gp::SideQuestDef *q = svc.db.sideQuest(id);
        if (!q)
            return r;
        const gp::Player &p = svc.player;
        r.found = true;
        r.id = q->id;
        r.state = gp::sideStateName(gp::sideState(p, *q));
        r.giver = q->giver;
        r.receiver = q->receiver;
        r.turnIn = q->turnIn;
        r.offerText = q->offerText;
        r.completeText = q->completeText;
        r.rewardMoney = q->rewardMoney;
        r.timeLimit = q->timeLimit;
        r.timeLeft = gp::sideTimeLeft(p, *q, gp::tuning().tickHz);
        for (const gp::SideObjective &o : q->objectives)
        {
            gp::SideQuestInfo::Objective x;
            x.kind = o.kind == gp::SideObjective::Item ? "item" : o.kind == gp::SideObjective::Flag ? "flag" : "counter";
            x.item = o.item;
            x.flag = o.flag;
            x.counter = o.counter;
            x.text = o.text;
            const auto pr = gp::sideProgress(p, o);
            x.have = pr.first;
            x.need = pr.second;
            x.done = pr.first >= pr.second;
            r.objectives.push_back(std::move(x));
        }
        return r;
    };
    api.counterGet = [&svc](const std::string &name)
    { return gp::counterOf(svc.player, name); };
    api.counterSet = [&svc](const std::string &name, int v)
    {
        if (v <= 0)
            svc.player.counters.erase(name);
        else
            svc.player.counters[name] = v;
    };

    // ---- rand.* ----
    // Scripts have their own stream, never the base game's. GP_SCRIPT_SEED=<number> makes it repeatable for tests;
    // otherwise it is seeded randomly each run.
    if (const char *seed = std::getenv("GP_SCRIPT_SEED"))
        svc.S.script.gen.seed(unsigned(std::strtoul(seed, nullptr, 10)));
    else
        svc.S.script.gen.seed(std::random_device{}());
    api.rnd = [&svc](int lo, int hi) // lo inclusive, hi EXCLUSIVE (same shape as RandFn)
    {
        if (hi <= lo)
            return lo;
        return std::uniform_int_distribution<int>(lo, hi - 1)(svc.S.script.gen);
    };

    // ---- ctx.player (a read-only snapshot handed to hooks) ----
    api.playerInfo = [&svc]
    {
        gp::ScriptApi::PlayerInfo p;
        p.name = svc.player.name;
        p.money = svc.player.money;
        p.questsCompleted = svc.quests.counter; // the live counter; player.questsCompleted is only copied at save time
        return p;
    };

    // ---- player.* ----
    // give: only items the db knows, capped at the item's max stack (like the starter items). Returns how many went in.
    api.give = [&svc](const std::string &id, int n)
    {
        const gp::ItemDef *d = svc.db.item(id);
        if (!d)
            return 0;
        const int room = std::max(1, int(d->maxQty)) - svc.player.itemCount(d->id);
        const int add = std::min(n, std::max(room, 0));
        if (add > 0)
            svc.player.addItem(d->id, add);
        return add;
    };
    // take / count work on ids directly, so an item from an uninstalled mod can still be counted and removed.
    api.take = [&svc](const std::string &id, int n)
    {
        const int take = std::min(n, svc.player.itemCount(id));
        if (take > 0)
            svc.player.removeItem(id, take);
        return std::max(take, 0);
    };
    api.count = [&svc](const std::string &id)
    { return svc.player.itemCount(id); };
    // Flags are the same string flags the save already stores, so script state persists with no new save code.
    // The host has already checked that a flag being SET carries the calling mod's prefix.
    api.hasFlag = [&svc](const std::string &flag)
    { return svc.player.hasFlag(flag); };
    api.setFlag = [&svc](const std::string &flag)
    { svc.player.setFlag(flag); };

    // The pet's stats. The host has checked the names against careStatNames() / personalityStatNames(); the mapping
    // below must cover every one of them. Changes go through Player::adjustCare / adjustPersonality, so the game's own
    // rules apply (clamping, negative care ignored until 4 quests, halos / lightbulbs clearing "encountered") and the
    // callbacks report the change that was actually made. (AddToStatCounter is not called: the counters are not stored yet.)
    auto careStat = [](const std::string &name, gp::CareStat &out)
    {
        static const std::pair<const char *, gp::CareStat> t[] = {{"hunger", gp::Hunger},         {"health", gp::Health},
                                                                  {"happiness", gp::Happiness},   {"tiredness", gp::Tiredness},
                                                                  {"cleanliness", gp::Cleanliness}};
        for (const auto &[n, s] : t)
            if (name == n)
            {
                out = s;
                return true;
            }
        return false;
    };
    auto personalityStat = [](const std::string &name, gp::PersonalityStat &out)
    {
        static const std::pair<const char *, gp::PersonalityStat> t[] = {{"halos", gp::Halos},   {"pitchforks", gp::Pitchforks},
                                                                         {"stars", gp::Stars}, {"lightbulbs", gp::Lightbulbs}};
        for (const auto &[n, s] : t)
            if (name == n)
            {
                out = s;
                return true;
            }
        return false;
    };
    api.getCare = [&svc, careStat](const std::string &name)
    {
        gp::CareStat s;
        return careStat(name, s) ? svc.player.care[s] : 0;
    };
    api.adjustCare = [&svc, careStat](const std::string &name, int delta)
    {
        gp::CareStat s;
        if (!careStat(name, s))
            return 0;
        const int before = svc.player.care[s];
        svc.player.adjustCare(s, delta);
        return svc.player.care[s] - before;
    };
    api.getPersonality = [&svc, personalityStat](const std::string &name)
    {
        gp::PersonalityStat s;
        return personalityStat(name, s) ? svc.player.personality[s] : 0;
    };
    api.adjustPersonality = [&svc, personalityStat](const std::string &name, int delta)
    {
        gp::PersonalityStat s;
        if (!personalityStat(name, s))
            return 0;
        const int before = svc.player.personality[s];
        svc.player.adjustPersonality(s, delta);
        return svc.player.personality[s] - before;
    };

    // Money: Player::adjustMoney clamps to 0..99999 and returns the change made. (AddToLifetimeEarnings is not ported.)
    api.getMoney = [&svc]
    { return svc.player.money; };
    api.adjustMoney = [&svc](int delta)
    { return svc.player.adjustMoney(delta); };
    api.getTricks = [&svc]
    { return svc.player.trickMask; };
    api.setTricks = [&svc](int mask)
    { svc.player.setTrickMask(mask); };
    // Illness: the host's illnessNames() order is the ROM illness number 0..9, and Player::illnessId uses the same
    // numbers (kHealthy = 10 for none), so no name table is needed here. The pet's sick / medicine animations are not
    // started from here; they belong to the use / eat flows in walk.cpp.
    api.getIllness = [&svc]
    { return svc.player.isHealthy() ? -1 : svc.player.illnessId; };
    api.setIllness = [&svc](int illness)
    {
        svc.player.illnessId = illness < 0 ? gp::kHealthy : illness;
        if (svc.petFellIll)
            svc.petFellIll();
    };
}

} // namespace walk