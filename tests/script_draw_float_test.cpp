// script_draw_float_test.cpp - g.rect / g.circle / g.line / g.sprite take positions and sizes with fractions and keep them (DrawCmd::fx ... precise), and still make the
// rounded whole numbers; a number that is not a number (nan, inf) is an error.
#include "../src/mods/script_host.hpp"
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
static bool near(float a, float b) { return a > b - 0.0001f && a < b + 0.0001f; }

int main()
{
    gp::ScriptHost h;
    CHECK(h.runString("m",
                      "local S = Scene.hooks('m:scene/s')\n"
                      "function S:onDraw(g)\n"
                      "  g.rect(10.5, 20.25, 30.75, 40, { 1, 2, 3 })\n"
                      "  g.circle(100.4, 50.6, 3.5, { 1, 2, 3 })\n"
                      "  g.line(1.25, 2.5, 3.75, 4, { 1, 2, 3 }, 2)\n"
                      "  g.sprite('m:anim/none', 7.5, 8.25)\n"
                      "  g.rect(5, 6, 7, 8, { 1, 2, 3 })\n"
                      "end\n"));
    CHECK(h.runString("m", "scene.open('m:scene/s')"));
    std::string id;
    CHECK(h.takeSceneOpen(id));
    h.beginScene(id);
    const std::vector<gp::DrawCmd> cmds = h.drawScene();
    CHECK(cmds.size() == 5);
    if (cmds.size() == 5)
    {
        const gp::DrawCmd &r = cmds[0];
        CHECK(r.precise && near(r.fx, 10.5f) && near(r.fy, 20.25f) && near(r.fw, 30.75f) && near(r.fh, 40.f));
        CHECK(r.x == 11 && r.y == 20 && r.w == 31 && r.h == 40); // the rounded numbers for anything that reads whole ones
        const gp::DrawCmd &c = cmds[1];
        CHECK(c.precise && near(c.fx, 100.4f) && near(c.fy, 50.6f) && near(c.fw, 3.5f) && c.x == 100 && c.y == 51 && c.w == 4);
        const gp::DrawCmd &l = cmds[2];
        CHECK(l.precise && near(l.fx, 1.25f) && near(l.fy2, 4.f) && near(l.fx2, 3.75f) && l.thick == 2);
        const gp::DrawCmd &s = cmds[3];
        CHECK(s.precise && near(s.fx, 7.5f) && near(s.fy, 8.25f) && s.x == 8 && s.y == 8);
        const gp::DrawCmd &w = cmds[4]; // whole numbers: the same as before
        CHECK(w.x == 5 && w.y == 6 && w.w == 7 && w.h == 8 && near(w.fx, 5.f) && near(w.fw, 7.f));
    }
    // not numbers
    CHECK(h.runString("m", "local S = Scene.hooks('m:scene/t'); function S:onDraw(g) g.rect(0/0, 0, 1, 1, { 1, 2, 3 }) end; scene.close()"));
    h.endScene();
    CHECK(h.runString("m", "scene.open('m:scene/t')"));
    CHECK(h.takeSceneOpen(id));
    h.beginScene(id);
    h.drawScene();
    CHECK(!h.errors().empty()); // the nan was refused
    std::printf(fails ? "script_draw_float_test: %d failure(s)\n" : "script_draw_float_test: ok\n", fails);
    return fails ? 1 : 0;
}
