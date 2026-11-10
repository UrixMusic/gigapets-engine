# Screens, aspect ratios and smooth motion

## The picture and the screen

The game is drawn in a **320 x 240 picture**. In 4:3 the picture is the whole screen. In 16:9 the screen is **426 x 240**: the picture sits in the middle with 53 pixels of border band on each side, and the world is drawn wider behind and around it.

Everything a mod draws in `onHud`, an area's HUD, a scene's `onDraw`, and the game's menus and dialogue use the 320 x 240 picture, so a layout designed in 320 x 240 looks the same in both modes: a player in 4:3 does not get less UI space.

- **`g.screenW` and `g.screenH`** (on the drawing handle in every drawing hook) are the whole screen: 320 x 240 or 426 x 240. They say which mode it is. Outside `onPostDraw` and `onPostWorld` you can only draw inside the 320 x 240 picture.
- **`onPostDraw`** is the one hook that can draw across the whole screen, bands included, over everything. Its `g.w` and `g.h` are the same numbers. To anchor things to the real edges, offset by `ox = (g.w - 320) // 2`: the picture's left edge is at `ox`, so something at the screen's left edge is at x = 0, one at the picture's left edge is at `ox`, and the right edge is `g.w`. One script with offsets taken from `g.w` works in both modes.
- **`engine.get("display.width")`** (320 or 426), **`display.wide`** (1 in 16:9) and **`display.smooth`** (1 with the smooth camera on) say the same from anywhere, including a tick hook.

World positions (objects, NPCs, `player.setPos`) are the same in both modes. 16:9 only shows more of the world to the sides.

## Smooth motion: `g.alpha`

The game steps 30 times a second. With the **smooth camera** (Options: Interpolate) on, the world is drawn at your monitor's rate with the pet, NPCs and camera interpolated between steps. A mod's own drawing is redrawn every frame too, but the things it draws only move when its tick hooks run, 30 times a second, so they look steppy next to the smooth world.

`g.alpha` fixes that for your own motion: how far between the last step and the next this frame is, 0 to 1. With the smooth camera off it is always 1.

```lua
-- in onTick (30 a second): remember where it was
b.px, b.py = b.x, b.y
b.x, b.y = b.x + b.vx, b.y + b.vy

-- in onDraw (every frame): draw it between the two
local x = b.px + (b.x - b.px) * g.alpha
local y = b.py + (b.y - b.py) * g.alpha
g.circle(x, y, 3, color) -- positions may have fractions: see below
```

With `g.alpha` at 1 (smooth camera off) this draws exactly where the thing is, as before.

**Fractions are drawn.** `g.rect`, `g.circle`, `g.line` and `g.sprite` take positions and sizes with fractions and draw them at the window's resolution, not snapped to whole pixels of the 320 x 240 picture. This matters with the smooth camera: the world scrolls in fractions of a pixel, so a thing drawn at a whole pixel would shimmer against it. (`g.text` and `g.num` still take whole numbers.) A number that is not finite (nan, infinity) or beyond a million is an error.

## Faster ticks for a scene: `scene.setRate`

A scene freezes the world, so it can run its own `onTick` faster without changing anything else. `scene.setRate(hz)` (30 to 240, in steps of 30; call it in `onOpen`) makes `onTick` run `hz / 30` times for each game step, with `ctx.dt` = 1 / hz and `ctx.tick` counting the faster ticks. What went down this step (`ctx.input`, `ctx.mouse.pressed`, the wheel) is seen by the first of them only; `ctx.held` and the cursor are the same in all of them. Scale speeds by `ctx.dt` (or by `30 / hz`) and timers by `hz / 30` so the scene plays the same at any rate. The scene starts at 30 again every time it opens. The bullet boss example runs at 120.

A finer step means smaller moves and more checks per second: bullets cannot skip over a small target, and input is sampled more often. It costs script time: a scene at 240 Hz runs its `onTick` eight times as often.

## Faster ticks in the walking world: `onFineTick` and `world.setRate`

The world itself steps 30 times a second, but a mod can ask for a finer clock of its own. `world.setRate(hz)` (30 to 240, in steps of 30) says how often your `onFineTick` hooks should run; the function returns the rate you will actually get. The player's **Mod Tick Rate** setting (Options, Game page; 30 / 60 / 120 / 240, shown only when a mod is enabled) is a ceiling, so a mod that asks for 240 on a player's 60 gets 60. Read `ctx.dt` and `ctx.rate` instead of assuming.

`Game.hooks():onFineTick(ctx)` and `Area.hooks(id):onFineTick(ctx)` run `rate / 30` times at the end of each step that ran the world. `ctx` has `dt` (1 / rate), `sub` (1 to `n`), `n`, `rate`, `tick`, `area`, `pet` (`x`, `y`, with fractions), `state`, `input` / `held` and `mouse`. What went down this step (`ctx.input`, `ctx.mouse.pressed`, the wheel) is seen by `sub` 1 only; what is held, and the cursor, by all of them.

`player.posF()` returns the pet's position with fractions: inside `onFineTick` the pet is moved smoothly from where it was at the start of the step to where it is now, so a projectile checked against it does not see the pet jump. Anywhere else it is the same as `player.pos()`.

Use it for things that need a fine step (bullets, hit checks); keep everything else in `onTick`. Draw with the sub-pixel `g.*` calls and `g.alpha`.

## What is not offered: slowing the whole game when `tickHz` is raised

`tuning.tickHz` is a game-speed dial: raising it makes everything counted in steps (walking, NPC idle time, animations) run faster, and nothing slows it back evenly (`pet.speedMul` is a whole number and cannot go below 1; animation timing is worked out against a fixed 30). For smoother motion, use the smooth camera, `g.alpha` and `scene.setRate`. A **native mod** can go further, since it can replace the functions that do the per-step arithmetic and scale them, but that is work: there is no one place to do it.
