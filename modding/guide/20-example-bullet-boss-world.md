# Example: a bullet-hell boss in the walking world

`modding/examples/bullet_boss_world/` is the same kind of fight as the scene version, but in the walking world: **the pet is the ship**, in an arena of its own, with the camera zoomed out. Copy the folder into `mods/`, get the pet outdoors (a pet in a house room cannot start it) and **middle click**. The arrow keys move the pet with its ordinary walking, the mouse aims, the left button (or Z) shoots. Digging, talking, barking and the pet menu are off during the fight. When it ends the pet goes back to where it was.

## The pieces

- **The arena is an `area` record** (`data/arena.json`): a tileset PNG with two 32 x 32 tiles (`art/tiles.png`: floor and wall), a collision set that blocks the wall tile only (`"blocked_tiles": [1]`), and a 24 x 18 map of tile numbers with the wall tile all round the edge. It is plain on purpose: no scenery, nothing in the way. Without the wall the pet could walk off the map.
- **Getting there and back:** `area.go(ARENA, x, y)` from a tick hook, and `area.go` back to the place the pet came from (kept in `origin`). `Area.hooks(ARENA)` gives `onEnter` (start the fight), `onFineTick` (`world.setRate(120)`: four times a world step, or as many as the Mod Tick Rate setting allows), `onHud` and `onLeave`.
- **No digging, talking or menu:** `player.lock("actions")` in `onEnter` makes Z and X do nothing in the world (Z would dig, talk or open the pet menu; X makes the pet bark). Walking still works, and the script reads the keys itself from `ctx.held` and `ctx.input`. Changing area frees the lock again, so it needs no cleanup.
- **Zoom:** `System.hooks("camera.view")`: `before` sets `ctx.zoom = 0.6` while the fight is on (more of the arena shows), and `after` reads `ctx.camX, ctx.camY`, the view's top left corner in the arena. Both are needed for the next two points.
- **World to screen:** the zoom scales around the middle of the camera's **view**. The view is 320 x 240 in 4:3 but **426 x 240 in 16:9**, so take its size from the hook (`ctx.viewW`, `ctx.viewH`) and never assume 320: the middle is `mx = camX + viewW / 2`, `my = camY + viewH / 2`. A world point (wx, wy) is then at `(wx - mx) * zoom` right and `(wy - my) * zoom` down of the screen's middle (160, 120 in the 320 x 240 picture, and `g.w / 2` across in `onPostWorld`, where the picture sits `(g.w - 320) // 2` in from the left). Aiming is that turned round: the cursor (`ctx.mouse.x, y`, which is not clamped, so the 16:9 side bands work too) is at world `mx + (cursorX - 160) / zoom`, `my + (cursorY - 120) / zoom`. (The first version used 160 for the view's half width, which put everything 32 pixels too far right in 16:9.)
- **Drawing the boss and bullets:** `Game.hooks().onPostWorld(g)` draws right after the world (over the zoomed world, under the HUD and dialogue) and can draw across the whole screen: `g.w` is 320 or 426, so the script offsets by `(g.w - 320) // 2` to put the picture in the middle. The HUD (boss health, lives, text) is `Area.hooks().onHud`.
- **Smooth bullets:** the fight runs in `onFineTick`, with every speed and timer scaled by `ctx.n` (`every(n)` is "once in n world steps") and the pet taken from `player.posF()`. Each bullet keeps where it was at the start of the step (`px, py`, set when `ctx.sub == 1`) and is drawn at `prev + (cur - prev) * g.alpha`. With the smooth camera on this glides at the monitor's rate, in step with the pet.
- **Hits** are distance checks against `player.pos()` (the pet's feet; the body's middle is about 12 pixels above). `camera.shake()`, `player.react("sad")` and `sound.play` give the feedback.

## Compared with the scene version

| | Scene (`bullet_boss`) | World (`bullet_boss_world`) |
|---|---|---|
| Ship | a circle the script moves | the pet, with its own walking |
| Step rate | 30 to 240 a second (`scene.setRate`) | 30 a second (the world's) |
| Camera | fixed | zoomed out, follows the pet |
| Area | none | an `area` record; walls and edges |
| Other actions | the world is frozen | `player.lock("actions")` turns them off |
| Drawing | `onDraw` | `onPostWorld` (and `onHud`), at world positions |

The scene version is the better choice for tight dodging, since a scene can step as fast as 240 times a second and the ship moves exactly as the script says. The world version has the pet, its animations and sounds, and a real place to fight in.

## Things to know

- Near the arena's edge the zoomed-out view shows past the map as black. A bigger arena, or a border of decoration tiles, hides it.
- `camX`, `camY`, `viewW` and `viewH` arrive once the first frame has been drawn; until then bullets would be drawn from (0, 0). The fight needs a moment of ticks before anything is on screen, so this does not show.
- The pet cannot be hurt while a ring is drawn around it (90 steps after a hit). The ring is the script's drawing, not an animation.
- To make the pet slower or faster during the fight, `engine.set("pet.speedMul", 2)` doubles its walking speed (a whole number, 1 or more).
