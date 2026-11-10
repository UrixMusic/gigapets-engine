# Example: a bullet-hell boss

`modding/examples/bullet_boss/` is a whole boss fight in one scene, written only in Lua, with no art: the boss, the bullets and the ship are circles. Copy the folder into `mods/`, start a game, and **middle click** in the world. The arrow keys move the ship, the mouse aims, the left button (or Z) shoots, X gives up. The boss has three phases (spirals, rings, aimed bursts) that get harder as its health falls. You have three lives, and a hit clears the bullets around you.

(The middle button is also the game's Menu button, so the mod blocks Menu from it with `input.block("menu")` and uses it to start the fight. Change the trigger in `onTickStart` if you would rather not give that up.)

## How it is put together

- **A scene.** `Scene.hooks("bullet_boss:scene/fight")` gives the mod its own `onOpen`, `onTick` (30 a second) and `onDraw`. `scene.open(...)` starts it and `scene.close(result)` ends it; the world waits, frozen, until then.
- **State is plain tables.** The fight is one table `f`: the ship's position, the boss, a list of bullets (`x, y, vx, vy, r, kind`) and a list of the ship's shots.
- **Patterns are math.** A spiral is one bullet a few ticks apart at an angle that keeps growing; a ring is `n` bullets at `2 pi / n` apart; an aimed burst is a fan around `math.atan(shipY - bossY, shipX - bossX)`. `rand.int` gives the random offsets (`math.random` does not exist in scripts).
- **Aiming with the mouse.** The scene's `ctx.mouse` has the cursor in the picture's pixels, so the shot's direction is the angle from the ship to `ctx.mouse.x, ctx.mouse.y`.
- **Hits are distance checks.** Two circles touch when the squared distance between them is less than the squared sum of their radii; no square roots. A hit takes a life, makes the ship blink for 90 ticks, and removes the bullets within 60 pixels.
- **Cleaning up.** Bullets that leave the screen are dropped by compacting the list in place (`keep`), which is cheaper than removing from the middle of a list.
- **Drawing takes fractions.** `g.circle(x, y, r, color)`, `g.rect(...)`, `g.line(...)` and `g.sprite(...)` take positions and sizes with fractions and draw them where they are (at the window's resolution, not snapped to the 320 x 240 picture's pixels), so a bullet at 100.4 sits a little to the right of one at 100. (`g.text` and `g.num` still take whole numbers.)
- **Sound and saves.** `sound.play` for shots, hits and the win; `save.get` / `save.set` keep the best result.

## How many bullets it handles

I ran the fight's Lua in the script host with the boss firing 1, 10, 30 and 60 times as much (`STRESS` at the top of the script), counting only the time spent in the script (the game also has to draw what the script lists):

| Boss fires | Bullets on screen | `onTick` (average / worst) | `onDraw` (average / worst) | Draw calls |
|---|---|---|---|---|
| 1x (as shipped) | about 40 | 0.03 / 0.17 ms | 0.06 / 0.38 ms | about 130 |
| 10x | about 600 | 0.16 / 0.68 ms | 0.24 / 1.06 ms | about 700 |
| 30x | about 1,200 | 0.49 / 2.30 ms | 0.64 / 2.53 ms | about 2,000 |
| 60x | about 1,900 (the script's own cap of 2,000) | 0.68 / 5.46 ms | 0.89 / 4.16 ms | about 2,060 |

A step is 33 ms, so the script is a small part of it even at nearly 2,000 bullets. (Those numbers are for the scene at 30 steps a second.) The limits that matter are the **draw calls a frame** (4,000 across all mods: a circle is one call, so a few thousand bullets is the ceiling) and the 1,000,000 instructions one call into a script may use (nowhere near it here). I also ran the 1,200 and 1,900 bullet cases in the real game: they started, drew, and closed with no errors. I did not measure the game's frame rate while drawing them, only the script's side; try it and see how the window feels.

## Running it faster: `scene.setRate`

The fight runs at **120 steps a second** (`RATE` at the top of the script): `scene.setRate(RATE)` in `onOpen` makes the scene's `onTick` run four times for each game step. The world is frozen during a scene, so nothing else changes. The script scales distances by `K = 30 / RATE` and timers by `SUB = RATE // 30` so the fight plays the same at any rate: the bullets and the ship move in smaller steps and hits are checked four times as often. Script time per game step with the boss firing 1x / 30x / 60x as much (about 40 / 1,200 / 1,900 bullets), averaged:

| `RATE` | 1x | 30x | 60x |
|---|---|---|---|
| 30 | 0.02 ms | 0.5 ms | 0.7 ms |
| 120 | 0.08 ms | 1.7 ms | 2.0 ms |
| 240 | 0.15 ms | 2.9 ms | 3.7 ms |

Even 240 steps a second with nearly 2,000 bullets is about 4 ms of the 33 ms a game step has. (I did not measure drawing, only the script.) The scene ran at 120 Hz in the real game with no errors.

## Ideas to take it further

- Draw the boss and bullets from `anim` pictures (`g.sprite`) instead of circles, and tint with `g.rect` modes `"add"` for glow.
- Many bullets of the same kind can be drawn once into an offscreen canvas (`g.canvas`) and copied each frame if the draw-call cap gets in the way.
- A fragment shader (`g.shader`) can add bloom or a screen shake.
- A fight in the walking world instead of a scene (so the pet, its walls and `camera.shake` come with it) uses scripted objects for the boss: the Gloop Pit mod (`modsbackup/arena`, if you have it) is built that way.
