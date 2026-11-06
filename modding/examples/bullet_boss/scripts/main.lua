-- A bullet-hell boss fight, all in one scene (Scene.hooks), all in Lua: no art, the boss and the bullets are circles.
--   Arrow keys move the ship, the mouse aims (ctx.mouse), the left button or Z shoots, X gives up.
--   The boss has three phases (spirals, rings, aimed bursts) that get harder as its health falls; you have 3 lives, a hit clears the bullets around you.
-- What it shows: a scene's onTick / onDraw, ctx.held and ctx.mouse, plenty of math in Lua, rand.int, sound.play, drawing with g.circle / g.rect / g.text,
-- and save.get / save.set for a best result.
-- Start it with a middle click in the world. (That button is also the game's Menu button, so the mod blocks Menu from it: see onTickStart.)

local G = Game.hooks()
local S = Scene.hooks("bullet_boss:scene/fight")

local f -- the fight

-- knobs (a test raises STRESS to see how many bullets the game copes with; GODMODE makes the ship unhittable)
-- RATE: the scene runs its onTick this many times a second (scene.setRate, 30 to 240). The world is frozen while a scene is up, so a finer step costs nothing else:
-- bullets move in smaller steps and hits are checked more often. Everything below is written for 30 steps a second and scaled by K (distance per tick) and SUB
-- (ticks per 30 Hz step), so the fight plays the same at any RATE.
local STRESS, GODMODE = 1, false
local RATE = 120
local SUB = RATE // 30
local K = 30 / RATE
local function every(n) return f.tick % (n * SUB) == 0 end -- true every n 30 Hz steps

local BOSS_HP, BOSS_R = 400, 22
local SHIP_SPEED, SHIP_R = 2.4 * K, 3
local MAX_BULLETS = 2000


local function fire(x, y, angle, speed, r, kind)
  if #f.bullets >= MAX_BULLETS then return end
  f.bullets[#f.bullets + 1] = { x = x, y = y, vx = math.cos(angle) * speed * K, vy = math.sin(angle) * speed * K, r = r or 3, kind = kind or 1 }
end

local function ring(x, y, n, speed, offset, r, kind)
  for i = 0, n - 1 do fire(x, y, offset + i * 2 * math.pi / n, speed, r, kind) end
end

local function phase()
  local p = f.boss.hp / BOSS_HP
  return p > 0.66 and 1 or p > 0.33 and 2 or 3
end

-- what the boss throws this tick
local function bossAttack()
  local b, t = f.boss, f.tick
  local ph = phase()
  for _ = 1, STRESS do
    if ph == 1 then
      if every(4) then f.spin = f.spin + 0.33; fire(b.x, b.y, f.spin, 1.5, 3, 1) end
      if every(90) then ring(b.x, b.y, 16, 1.0, rand.int(0, 628) / 100, 4, 2) end
    elseif ph == 2 then
      if every(3) then
        f.spin = f.spin + 0.27
        fire(b.x, b.y, f.spin, 1.7, 3, 1)
        fire(b.x, b.y, -f.spin + math.pi, 1.7, 3, 1)
      end
      if every(60) then -- an aimed burst of five
        local a = math.atan(f.py - b.y, f.px - b.x)
        for k = -2, 2 do fire(b.x, b.y, a + k * 0.16, 2.6, 3, 3) end
      end
    else
      if every(2) then
        f.spin = f.spin + 0.21
        for arm = 0, 2 do fire(b.x, b.y, f.spin + arm * 2.094, 2.0, 3, 1) end
      end
      if every(70) then ring(b.x, b.y, 28, 1.4, rand.int(0, 628) / 100, 4, 2) end
      if every(45) then
        local a = math.atan(f.py - b.y, f.px - b.x)
        for k = -3, 3 do fire(b.x, b.y, a + k * 0.12, 3.0, 3, 3) end
      end
    end
  end
end

function S:onOpen(ctx)
  scene.setRate(RATE)
  f = { px = 160, py = 205, lives = 3, inv = 0, cool = 0, tick = 0, spin = 0, over = nil, overT = 0,
        boss = { x = 160, y = 55, hp = BOSS_HP }, bullets = {}, shots = {}, stars = {} }
  for i = 1, 40 do f.stars[i] = { x = rand.int(0, 319), y = rand.int(0, 239), s = rand.int(1, 3) } end
end

function S:onTick(ctx)
  f.tick = f.tick + 1
  local m, held = ctx.mouse, ctx.held
  if ctx.input.x then scene.close() return end

  if f.over then
    f.overT = f.overT + 1
    if f.overT > 150 * SUB then scene.close(f.over == "win" and f.lives or 0) end
    -- the bullets keep drifting for the show
  else
    -- the ship
    local dx = (held.right and 1 or 0) - (held.left and 1 or 0)
    local dy = (held.down and 1 or 0) - (held.up and 1 or 0)
    if dx ~= 0 and dy ~= 0 then dx, dy = dx * 0.707, dy * 0.707 end
    f.px = math.max(8, math.min(312, f.px + dx * SHIP_SPEED))
    f.py = math.max(110, math.min(228, f.py + dy * SHIP_SPEED))
    if f.inv > 0 then f.inv = f.inv - 1 end

    -- shooting: toward the cursor if it is over the picture, else straight up
    f.cool = f.cool - 1
    if (m.left or held.z) and f.cool <= 0 then
      f.cool = 5 * SUB
      local a = m.inside and math.atan(m.y - f.py, m.x - f.px) or -math.pi / 2
      f.shots[#f.shots + 1] = { x = f.px, y = f.py, vx = math.cos(a) * 7 * K, vy = math.sin(a) * 7 * K }
      sound.play("base:sound/chime1", 60)
    end

    -- the boss
    local b = f.boss
    b.x = 160 + 95 * math.sin(f.tick / (75 * SUB))
    b.y = 55 + 14 * math.sin(f.tick / (40 * SUB))
    bossAttack()
  end

  -- shots: move, hit the boss
  local keep = 0
  for i = 1, #f.shots do
    local s = f.shots[i]
    s.x, s.y = s.x + s.vx, s.y + s.vy
    local dxb, dyb = s.x - f.boss.x, s.y - f.boss.y
    if not f.over and dxb * dxb + dyb * dyb < (BOSS_R + 2) ^ 2 then
      f.boss.hp = f.boss.hp - 1
      if f.boss.hp <= 0 then
        f.boss.hp = 0
        f.over = "win"
        f.overT = 0
        sound.play("base:sound/chime4")
        local best = save.get("best") or 0
        if f.lives > best then save.set("best", f.lives) end
      end
    elseif s.x > -5 and s.x < 325 and s.y > -5 and s.y < 245 then
      keep = keep + 1
      f.shots[keep] = s
    end
  end
  for i = #f.shots, keep + 1, -1 do f.shots[i] = nil end

  -- bullets: move, hit the ship, leave the screen
  keep = 0
  local hit = false
  local hr = (SHIP_R + 3) ^ 2
  for i = 1, #f.bullets do
    local bl = f.bullets[i]
    bl.x, bl.y = bl.x + bl.vx, bl.y + bl.vy
    local alive = bl.x > -10 and bl.x < 330 and bl.y > -10 and bl.y < 250
    if alive and not f.over and f.inv == 0 and not GODMODE then
      local ddx, ddy = bl.x - f.px, bl.y - f.py
      if ddx * ddx + ddy * ddy < hr + bl.r * bl.r then hit = true end
    end
    if alive then
      keep = keep + 1
      f.bullets[keep] = bl
    end
  end
  for i = #f.bullets, keep + 1, -1 do f.bullets[i] = nil end

  if hit then
    f.lives = f.lives - 1
    f.inv = 90 * SUB
    sound.play("base:sound/click")
    -- a hit clears the bullets close to the ship
    local nb = 0
    for i = 1, #f.bullets do
      local bl = f.bullets[i]
      local ddx, ddy = bl.x - f.px, bl.y - f.py
      if ddx * ddx + ddy * ddy > 60 * 60 then nb = nb + 1; f.bullets[nb] = bl end
    end
    for i = #f.bullets, nb + 1, -1 do f.bullets[i] = nil end
    if f.lives <= 0 then f.over = "lose"; f.overT = 0 end
  end
end

local COLORS = { { 255, 90, 90 }, { 120, 200, 255 }, { 255, 220, 80 } }

function S:onDraw(g)
  g.clear({ 8, 10, 28 })
  for _, st in ipairs(f.stars) do g.rect(st.x, math.floor((st.y + f.tick * K * st.s * 0.3) % 240), 1, 1, { 120, 120, 160 }) end

  -- the boss
  local b = f.boss
  local ph = phase()
  local bc = ph == 1 and { 90, 200, 110 } or ph == 2 and { 220, 170, 60 } or { 230, 70, 70 }
  local bx, by = math.floor(b.x), math.floor(b.y)
  g.circle(bx, by, BOSS_R, bc)
  g.circle(bx, by, BOSS_R - 7, { 30, 30, 40 })
  g.circle(bx - 7, by - 3, 3, { 255, 255, 255 })
  g.circle(bx + 7, by - 3, 3, { 255, 255, 255 })

  -- the bullets and the ship's shots (the drawing calls take whole numbers)
  for i = 1, #f.bullets do
    local bl = f.bullets[i]
    g.circle(math.floor(bl.x), math.floor(bl.y), bl.r, COLORS[bl.kind])
  end
  for i = 1, #f.shots do
    local s = f.shots[i]
    g.rect(math.floor(s.x) - 1, math.floor(s.y) - 1, 3, 3, { 255, 255, 255 })
  end

  -- the ship: blinks while it cannot be hurt
  if f.over ~= "lose" and (f.inv == 0 or (f.tick // SUB) % 6 < 3) then
    g.circle(math.floor(f.px), math.floor(f.py), 7, { 80, 160, 255 })
    g.circle(math.floor(f.px), math.floor(f.py), SHIP_R, { 255, 255, 255 })
  end

  -- the HUD
  g.text("bullet_boss:str/boss", 8, 4)
  g.rect(8, 18, 304, 6, { 60, 60, 80 }, false)
  g.rect(9, 19, math.floor(302 * b.hp / BOSS_HP), 4, bc)
  g.text("bullet_boss:str/lives", 8, 224)
  for i = 1, f.lives do g.circle(60 + i * 12, 228, 4, { 255, 90, 120 }) end
  g.text("bullet_boss:str/bullets", 312, 224, { align = "right", vars = { n = #f.bullets } })
  if f.over == "win" then g.text("bullet_boss:str/win", 160, 110, { align = "center" })
  elseif f.over == "lose" then g.text("bullet_boss:str/lose", 160, 110, { align = "center" }) end
  if f.tick < 150 * SUB then g.text("bullet_boss:str/help", 160, 84, { align = "center" }) end
  local m = input.mouse()
  if m.inside then
    g.circle(math.floor(m.x), math.floor(m.y), 5, { 255, 255, 255 }, false)
    g.rect(math.floor(m.x) - 1, math.floor(m.y) - 1, 3, 3, { 255, 255, 255 })
  end
end

-- start it with a middle click in the world
function G:onTickStart(ctx)
  local m = input.mouse()
  if m.middle then input.block("menu") end -- the middle button is the game's Menu button: this mod uses it to start instead
  if m.pressed.middle and not scene.isOpen() then scene.open("bullet_boss:scene/fight") end
end
