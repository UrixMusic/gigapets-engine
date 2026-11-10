-- A bullet-hell boss fight in the walking world: the pet is the ship, in an arena of its own, with the camera zoomed out.
--   Middle click in the world to go to the arena. Arrow keys move the pet (its ordinary walking), the mouse aims, the left button or Z shoots.
--   The boss has three phases (spirals, rings, aimed bursts); you have 3 lives, and a hit clears the bullets around you.
-- What it uses, beside the scene version (../bullet_boss): an `area` record for the arena (data/arena.json: a plain tile map, walls only at the edge),
-- area.go to get there and back, Area.hooks (onEnter / onTick / onHud / onLeave), player.lock("actions") so Z, X and the menu do nothing during the fight
-- (digging, talking, barking, the pet menu), System.hooks("camera.view") to zoom out and to learn where the camera is, Game.hooks().onPostWorld to draw the boss
-- and the bullets at world positions over the zoomed world, and g.alpha to draw them between the 30 Hz steps.
-- The world steps 30 times a second, but the fight runs in Area.hooks():onFineTick at the rate asked for with world.setRate (120 here, or what the player's Mod Tick Rate
-- setting allows): every speed and timer is scaled by ctx.dt, player.posF() gives the pet between the steps, and the drawing is smoothed with g.alpha.

local MOD = "bullet_boss_world"
local ARENA = MOD .. ":area/arena"
local TOWN, TOWN_X, TOWN_Y = "base:area/0", 1950, 975 -- where to go back to if we do not know where we came from

local ZOOM = 0.3                -- below 1 shows more of the arena around the pet
local STRESS, GODMODE = 0.5, false -- a test raises STRESS (more bullets) and GODMODE makes the pet unhittable
local BOSS_HP, BOSS_R = 350, 26
local PET_R = 5                  -- the part of the pet that can be hit (around the middle of its body)
local MAX_BULLETS = 2000
-- the arena is 24 x 18 tiles of 32 pixels; its walls are the outer tile all round
local AX0, AY0, AX1, AY1 = 32, 32, 736, 544

local G = Game.hooks()
local A = Area.hooks(ARENA)

world.setRate(120)
local N = 1                      -- fine ticks per world step this tick (ctx.n): timers written in 30 Hz steps are multiplied by it
local f                          -- the fight, or nil
local cam = { x = 0, y = 0, mx = 0, my = 0 } -- the camera: its top left corner in the arena, and the middle of its view (camera.view tells us both)
local origin                     -- where the pet was before it came here: { area, x, y }

local function every(n) return f.tick % (n * N) == 0 end -- once in n world steps

local function fire(x, y, angle, speed, r, kind)
  if #f.bullets >= MAX_BULLETS then return end
  local vx, vy = math.cos(angle) * speed / N, math.sin(angle) * speed / N -- (per fine tick)
  f.bullets[#f.bullets + 1] = { x = x, y = y, px = x, py = y, vx = vx, vy = vy, r = r or 4, kind = kind or 1 }
end

local function ring(x, y, n, speed, offset, r, kind)
  for i = 0, n - 1 do fire(x, y, offset + i * 2 * math.pi / n, speed, r, kind) end
end

local function phase()
  local p = f.boss.hp / BOSS_HP
  return p > 0.66 and 1 or p > 0.33 and 2 or 3
end

-- what the boss throws this step (aim: the pet's middle)
local function bossAttack(tx, ty)
  local b, t = f.boss, f.tick
  local ph = phase()
  for _ = 1, STRESS do
    if ph == 1 then
      if every(4) then f.spin = f.spin + 0.33; fire(b.x, b.y, f.spin, 1.9, 4, 1) end
      if every(90) then ring(b.x, b.y, 18, 1.3, rand.int(0, 628) / 100, 5, 2) end
    elseif ph == 2 then
      if every(3) then
        f.spin = f.spin + 0.27
        fire(b.x, b.y, f.spin, 2.1, 4, 1)
        fire(b.x, b.y, -f.spin + math.pi, 2.1, 4, 1)
      end
      if every(60) then
        local a = math.atan(ty - b.y, tx - b.x)
        for k = -2, 2 do fire(b.x, b.y, a + k * 0.16, 3.2, 4, 3) end
      end
    else
      if every(2) then
        f.spin = f.spin + 0.21
        for arm = 0, 2 do fire(b.x, b.y, f.spin + arm * 2.094, 2.4, 4, 1) end
      end
      if every(70) then ring(b.x, b.y, 30, 1.7, rand.int(0, 628) / 100, 5, 2) end
      if every(45) then
        local a = math.atan(ty - b.y, tx - b.x)
        for k = -3, 3 do fire(b.x, b.y, a + k * 0.12, 3.6, 4, 3) end
      end
    end
  end
end

local function startFight()
  f = { lives = 3, inv = 0, cool = 0, tick = 0, spin = 0, over = nil, overT = 0, hits = 0,
        boss = { x = 384, y = 150, px = 384, py = 150, hp = BOSS_HP }, bullets = {}, shots = {} }
  player.lock("actions") -- no digging, talking, barking or pet menu while it lasts: Z and X do nothing (walking still works)
end

local function leave()
  local dest = origin or { TOWN, TOWN_X, TOWN_Y }
  area.go(dest[1], dest[2], dest[3])
end

-- ---- the camera: zoomed out, and we learn where it is ----
local C = System.hooks("camera.view")
function C:before(ctx) if f then ctx.zoom = ZOOM end end
function C:after(ctx)
  cam.x, cam.y = ctx.camX, ctx.camY
  -- the zoom scales around the middle of the VIEW, which is 320 x 240 in 4:3 but 426 x 240 in 16:9: take its size from the hook, not from 320
  cam.mx, cam.my = ctx.camX + ctx.viewW / 2, ctx.camY + ctx.viewH / 2
end

-- start it with a middle click in the world
function G:onTickStart(ctx)
  local m = input.mouse()
  if m.middle then input.block("menu") end -- the middle button is the game's Menu button: this mod uses it to start instead
  if m.pressed.middle and not f and area.current() ~= ARENA then
    local px, py = player.pos()
    if px then -- (there is no pet in the world inside a house)
      origin = { area.current(), px, py }
      area.go(ARENA, 384, 470)
    end
  end
end

function A:onEnter(ctx) startFight() end
function A:onLeave(ctx) f = nil end

function A:onFineTick(ctx)
  if not f then return end
  N = ctx.n
  local px, py = player.posF()
  if not px then return end
  local cx, cy = px, py - 12 -- the middle of the pet
  f.tick = f.tick + 1
  local m, held = ctx.mouse, ctx.held

  if ctx.sub == 1 then -- (what is drawn glides from here to the end of the step)
    for i = 1, #f.bullets do local b = f.bullets[i]; b.px, b.py = b.x, b.y end
    for i = 1, #f.shots do local s = f.shots[i]; s.px, s.py = s.x, s.y end
    f.boss.px, f.boss.py = f.boss.x, f.boss.y
  end

  if f.over then
    f.overT = f.overT + 1
    if f.overT > 150 * N then f.over = "done"; leave() end
  else
    if f.inv > 0 then f.inv = f.inv - 1 end

    -- shooting: toward the cursor, in world coordinates (the picture's middle is the camera's middle; the zoom scales the rest)
    f.cool = f.cool - 1
    if (m.left or held.z) and f.cool <= 0 then
      f.cool = 4 * N
      local wx = cam.mx + (m.x - 160) / ZOOM -- (m.x is in the 320 picture, whose middle is the screen's middle)
      local wy = cam.my + (m.y - 120) / ZOOM
      local a = math.atan(wy - cy, wx - cx)
      f.shots[#f.shots + 1] = { x = cx, y = cy, px = cx, py = cy, vx = math.cos(a) * 13 / N, vy = math.sin(a) * 13 / N }
      sound.play("base:sound/boom", 60)
    end

    -- the boss swings about the arena
    local b = f.boss
    b.x = 384 + 230 * math.sin(f.tick / (100 * N))
    b.y = 150 + 45 * math.sin(f.tick / (60 * N))
    bossAttack(cx, cy)
  end

  -- shots: move, hit the boss
  local keep = 0
  for i = 1, #f.shots do
    local s = f.shots[i]
    s.x, s.y = s.x + s.vx, s.y + s.vy
    local dx, dy = s.x - f.boss.x, s.y - f.boss.y
    if not f.over and dx * dx + dy * dy < (BOSS_R + 3) ^ 2 then
      f.boss.hp = f.boss.hp - 1
      if f.boss.hp <= 0 then
        f.boss.hp = 0
        f.over = "win"
        f.overT = 0
        sound.play("base:sound/boom")
        player.react("happy")
        local best = save.get("best") or 0
        if f.lives > best then save.set("best", f.lives) end
      end
    elseif s.x > AX0 - 10 and s.x < AX1 + 10 and s.y > AY0 - 10 and s.y < AY1 + 10 then
      keep = keep + 1
      f.shots[keep] = s
    end
  end
  for i = #f.shots, keep + 1, -1 do f.shots[i] = nil end

  -- bullets: move, hit the pet, leave the arena
  keep = 0
  local hit = false
  for i = 1, #f.bullets do
    local b = f.bullets[i]
    b.x, b.y = b.x + b.vx, b.y + b.vy
    local alive = b.x > AX0 - 20 and b.x < AX1 + 20 and b.y > AY0 - 20 and b.y < AY1 + 20
    if alive and not f.over and f.inv == 0 and not GODMODE then
      local dx, dy = b.x - cx, b.y - cy
      if dx * dx + dy * dy < (PET_R + b.r) ^ 2 then hit = true end
    end
    if alive then keep = keep + 1; f.bullets[keep] = b end
  end
  for i = #f.bullets, keep + 1, -1 do f.bullets[i] = nil end

  if hit then
    f.lives = f.lives - 1
    f.inv = 90 * N
    sound.play("base:sound/boing")
    camera.shake()
    player.react("sad")
    local nb = 0 -- a hit clears the bullets close to the pet
    for i = 1, #f.bullets do
      local b = f.bullets[i]
      local dx, dy = b.x - cx, b.y - cy
      if dx * dx + dy * dy > 90 * 90 then nb = nb + 1; f.bullets[nb] = b end
    end
    for i = #f.bullets, nb + 1, -1 do f.bullets[i] = nil end
    if f.lives <= 0 then f.over = "lose"; f.overT = 0 end
  end
end

local COLORS = { { 255, 90, 90 }, { 120, 200, 255 }, { 255, 220, 80 } }

-- the boss, the bullets and the shots, at their positions in the arena, over the zoomed world and under the HUD
function G:onPostWorld(g)
  if not f or area.current() ~= ARENA then return end
  local ox = (g.w - 320) // 2                  -- (426 wide in 16:9: the picture sits in the middle)
  local z, a = ZOOM, g.alpha
  local cx, cy = cam.mx, cam.my                -- the middle of the view, which the zoom scales around
  -- (the drawing calls take positions with fractions and draw them where they are, so the bullets glide with the smooth camera instead of snapping to whole pixels)
  local function sx(wx) return ox + 160 + (wx - cx) * z end
  local function sy(wy) return 120 + (wy - cy) * z end
  local function lerp(p, c) return p + (c - p) * a end

  local b = f.boss
  local ph = phase()
  local bc = ph == 1 and { 90, 200, 110 } or ph == 2 and { 220, 170, 60 } or { 230, 70, 70 }
  local bx, by = sx(lerp(b.px, b.x)), sy(lerp(b.py, b.y))
  g.circle(bx, by, BOSS_R * z, bc)
  g.circle(bx, by, (BOSS_R - 8) * z, { 30, 30, 40 })
  g.circle(bx - 4, by - 2, 2, { 255, 255, 255 })
  g.circle(bx + 4, by - 2, 2, { 255, 255, 255 })

  for i = 1, #f.bullets do
    local bl = f.bullets[i]
    g.circle(sx(lerp(bl.px, bl.x)), sy(lerp(bl.py, bl.y)), math.max(2, bl.r * z + 1), COLORS[bl.kind])
  end
  for i = 1, #f.shots do
    local s = f.shots[i]
    local x, y = sx(lerp(s.px, s.x)), sy(lerp(s.py, s.y))
    g.rect(x - 1, y - 1, 3, 3, { 255, 255, 255 })
  end

  -- a ring around the pet while it cannot be hurt, and a dot where it can be
  local px, py = player.posF()
  if px then
    if f.inv > 0 and f.tick % (6 * N) < 3 * N then g.circle(sx(px), sy(py - 12), 12, { 255, 255, 255 }, false) end
    g.circle(sx(px), sy(py - 12), 2, { 255, 255, 255 })
  end
  -- the cursor
  local m = input.mouse()
  g.circle(ox + m.x, m.y, 5, { 255, 255, 255 }, false)
end

function A:onHud(g)
  if not f then return end
  g.text(MOD .. ":str/boss", 8, 4)
  g.rect(8, 18, 304, 6, { 60, 60, 80 }, false)
  local ph = phase()
  local bc = ph == 1 and { 90, 200, 110 } or ph == 2 and { 220, 170, 60 } or { 230, 70, 70 }
  g.rect(9, 19, math.floor(302 * f.boss.hp / BOSS_HP), 4, bc)
  g.text(MOD .. ":str/lives", 8, 224)
  for i = 1, f.lives do g.circle(60 + i * 12, 228, 4, { 255, 90, 120 }) end
  g.text(MOD .. ":str/bullets", 312, 224, { align = "right", vars = { n = #f.bullets } })
  if f.over == "win" then g.text(MOD .. ":str/win", 160, 100, { align = "center" })
  elseif f.over == "lose" then g.text(MOD .. ":str/lose", 160, 100, { align = "center" }) end
  if f.tick < 150 * N then g.text(MOD .. ":str/help", 160, 60, { align = "center" }) end
end
