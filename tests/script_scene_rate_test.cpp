// script_scene_rate_test.cpp - scene.setRate: a scene's onTick runs several times a step, with ctx.dt to match, and what went down this step is seen once;
// g.alpha / g.screenW / g.screenH on the drawing handle.
#include "../src/mods/script_host.hpp"
#include <cmath>
#include <cstdio>

static int fails = 0;
#define CHECK(c)                                             \
    do                                                       \
    {                                                        \
        if (!(c))                                            \
        {                                                    \
            std::printf("FAIL line %d: %s\n", __LINE__, #c); \
            ++fails;                                         \
        }                                                    \
    } while (0)

int main()
{
    gp::ScriptHost h;
    CHECK(h.runString("m",
                      "local calls, zCount, clicks, dtSum, lastTick, held = 0, 0, 0, 0, 0, 0\n"
                      "local S = Scene.hooks('m:scene/s')\n"
                      "function S:onTick(ctx)\n"
                      "  calls = calls + 1\n"
                      "  if ctx.input.z then zCount = zCount + 1 end\n"
                      "  if ctx.mouse.pressed.left then clicks = clicks + 1 end\n"
                      "  if ctx.held.left then held = held + 1 end\n"
                      "  dtSum = dtSum + ctx.dt\n"
                      "  lastTick = ctx.tick\n"
                      "end\n"
                      "function S:onDraw(g)\n"
                      "  g.rect(0, 0, g.screenW, math.floor(g.alpha * 100), { 1, 2, 3 })\n"
                      "  g.rect(0, 0, g.screenH, 1, { 1, 2, 3 })\n"
                      "end\n"
                      "local L = System.hooks('room.leave')\n"
                      "function L:before(ctx)\n"
                      "  ctx.calls = calls; ctx.z = zCount; ctx.clicks = clicks; ctx.held = held; ctx.dtMs = math.floor(dtSum * 1000 + 0.5); ctx.last = lastTick\n"
                      "end\n"));
    auto read = [&]
    {
        gp::SystemCtx c;
        c.set("location", 0).set("calls", -1).set("z", -1).set("clicks", -1).set("held", -1).set("dtMs", -1).set("last", -1);
        h.system("room.leave", c, [] {});
        return c;
    };
    CHECK(h.runString("m", "scene.open('m:scene/s')"));
    std::string id;
    CHECK(h.takeSceneOpen(id));
    h.beginScene(id);
    gp::SceneInput in;
    in.z = true;
    in.heldLeft = true;
    gp::MouseState m;
    m.pressedLeft = true;
    h.setMouse(m);
    CHECK(h.tickScene(in)); // the default: 30 a second, one onTick a step
    {
        gp::SystemCtx c = read();
        CHECK(c.num("calls") == 1 && c.num("z") == 1 && c.num("clicks") == 1 && c.num("dtMs") == 33 && c.num("last") == 1);
    }
    CHECK(h.runString("m", "assert(scene.setRate(120) == 120)"));
    CHECK(h.tickScene(in)); // 4 onTicks: the press is seen by the first only, what is held by all four
    {
        gp::SystemCtx c = read();
        CHECK(c.num("calls") == 5 && c.num("z") == 2 && c.num("clicks") == 2 && c.num("last") == 5);
        CHECK(c.num("dtMs") == 67); // 1/30 + 4 x 1/120
    }
    CHECK(h.runString("m", "assert(scene.setRate(100) == 90 and scene.setRate(1000) == 240 and scene.setRate(31) == 30)")); // rounded to a multiple of 30, at most 240
    CHECK(!h.runString("m", "scene.setRate(0)"));
    h.runString("m", "scene.setRate(240)");
    CHECK(h.tickScene(in));
    {
        gp::SystemCtx c = read();
        CHECK(c.num("calls") == 13 && c.num("held") == 13); // + 8 more; held was true in every one of them
    }
    // the frame fields
    h.setFrame(0.5f, 426);
    const std::vector<gp::DrawCmd> cmds = h.drawScene();
    CHECK(cmds.size() == 2);
    if (cmds.size() == 2)
        CHECK(cmds[0].w == 426 && cmds[0].h == 50 && cmds[1].w == 240);
    // a scene that opens again starts at 30
    h.endScene();
    CHECK(h.runString("m", "scene.open('m:scene/s')"));
    CHECK(h.takeSceneOpen(id));
    h.beginScene(id);
    CHECK(h.tickScene(in));
    {
        gp::SystemCtx c = read();
        CHECK(c.num("calls") == 14);
    }
    CHECK(h.errors().size() == 1); // only the setRate(0) the test made on purpose
    std::printf(fails ? "script_scene_rate_test: %d failure(s)\n" : "script_scene_rate_test: ok\n", fails);
    return fails ? 1 : 0;
}
