-- name: DKC Golden Banana
-- description: Hold the golden banana the longest before the clock runs out. Pick a level, time and lives on the map.
-- author: Claude
-- version: 3.3
-- incompatible: levelflow
-- online: game mode
-- server: 206.189.184.207

local fmt = string.format
local WHITE, BLACK, GOLD, RED, GREEN, BLUE = 0xffffff, 0x000000, 0xffd040, 0xff5050, 0x60e070, 0x50a0ff

----------------------------------------------------------------------
-- The levels. sx,sy = where a round starts; wall = the left end, he cannot go further;
-- ex = the right end; face = where a shortened level ends (the screen stops there too). spots = places on the floor a player can
-- walk to (measured in the real game by dropping a Kong along each level); the golden banana lands on one.
----------------------------------------------------------------------
local LV = {
  { id = 0x16, name = "Jungle Hijinx", sx = 125, sy = 279, wall = 114, ex = 2672, face = 2692,
    doors = { [3]=true, [43]=true, [50]=true, [63]=true },          -- banana hoard, 2 bonus walls, exit (0 is also the Kong's own number: never use it)
    spots = { {246,175},{336,175},{426,175},{516,175},{606,160},{696,174},{786,171},{876,163},{966,175},{1056,159},
              {1146,174},{1236,175},{1326,159},{1416,167},{1506,159},{1596,175},{1686,189},{1776,196},{1866,218},
              {1956,222},{2046,207},{2160,143},{2250,133},{2340,111},{2430,96},{2520,81},{2610,84}} },
  { id = 0xEA, name = "Reptile Rumble", sx = 337, sy = 303, wall = 296, ex = 3258, face = 3278,
    doors = { [9]=true, [10]=true, [18]=true, [20]=true },                    -- bonus wall and its exit, 2 bonus cannons
    spots = { {330,303},{390,306},{510,271},{570,271},{690,304},{750,308},{810,303},{870,271},{1200,143},{1260,127},
              {1320,143},{1440,221},{1590,177},{1650,179},{1710,175},{1770,165},{1830,150},{1890,158},{2010,143},
              {2190,240},{2250,237},{2310,223},{2370,224},{2430,239},{2790,78},{2850,63},{2910,48},{2970,77},
              {3030,79},{3210,178} } },
  { id = 0xD9, name = "Winky's Walkway", off = true, sx = 52409, sy = 79, wall = 52372, ex = 57368,
    doors = { [23]=true, [41]=true },                                         -- bonus cannon, exit
    spots = { {52400,79},{52490,83},{52580,124},{52670,160},{52760,147},{52904,83},{52994,79},{53084,60},{53174,47},
              {53264,43},{53532,129},{53622,171},{53712,176},{53802,190},{53892,207},{53982,211},{54304,220},{54472,171},
              {54562,180},{54652,195},{54832,211},{55236,189},{55326,179},{55416,171},{55776,139},
              {56478,47},{56568,51},{56658,78},{56736,132},{56826,143},{56916,153},{57167,271},{57257,299},{57347,308} } },
  -- far: the round does not start where the level does, so he is taken to sx. left: the screen stops there on the left.
  -- rows: more bananas, three in a row from x on, y = their height (1: in a small arc); bunches: worth 10 each.
  -- gone: objects that are taken out. tires: put on ledges that are too high to go back over.
  { id = 0x42, name = "Millstone Mayhem", sx = 3033, sy = 175, wall = 2990, ex = 5690, face = 5710, far = true, left = 2950,
    doors = {}, gone = { BarrelCannon = true },
    base = 2950, first = { 920, 224 }, rows = { {3240,212}, {3380,274,1}, {4300,180}, {4860,186}, {5500,202} }, bunches = { {3868,240}, {5392,215} },
    spots = { {3052,175},{3148,175},{3244,175},{3340,175},{3460,207},{3556,207},{3652,207},{3772,175},{3868,175},{3988,207},
              {4084,207},{4204,143},{4300,143},{4396,143},{4540,79},{4660,143},{4756,143},{4828,143},{4948,111},{5116,47},
              {5260,111},{5356,127},{5428,143},{5512,159},{5596,175},{5668,175} } },
  { id = 0x0D, name = "Orang-utan Gang", sx = 17500, sy = 47, wall = 17412, ex = 20812, face = 20832, far = true, left = 17380,
    doors = {}, gone = { BarrelCannon = true },
    spots = { {17440,47},{17510,47},{17580,111},{17676,175},{17760,160},{17832,149},{17976,158},{18056,170},{18150,175},
              {18312,255},{18384,255},{18456,255},{18552,287},{18696,351},{18792,313},{18888,271},{18984,255},{19080,255},
              {19224,319},{19368,383},{19464,345},{19560,303},{19632,287},{19800,287},{19944,324},{20040,368},{20112,383},
              {20310,303},{20440,201},{20488,271},{20616,349},{20690,335},{20784,319} } },
  { id = 0x40, name = "Oil Drum Alley", sx = 593, sy = 287, wall = 556, ex = 3872, face = 3892,
    doors = {}, gone = { BarrelCannon = true, VerticalRope = true, OilFire = true, OilDrum = true }, tires = { {2752,293} },
    base = 512, first = { 296, 64 }, rows = { {700,324}, {1350,312}, {1820,164}, {2270,260}, {2830,326} }, bunches = { {1560,325}, {2648,440} },
    spots = { {600,287},{690,287},{770,287},{960,287},{1060,287},{1200,287},{1270,287},{1352,269},{1450,255},{1550,255},
              {1630,255},{1690,191},{1770,127},{1860,127},{1950,127},{2072,159},{2144,159},{2250,223},{2350,223},{2445,287},
              {2530,351},{2650,415},{2850,287},{2936,351},{3070,383},{3200,415},{3272,351},{3380,373},{3480,383},
              {3560,319},{3620,255},{3680,191},{3740,127},{3800,63},{3850,63} } },
}
for i = #LV, 1, -1 do if LV[i].off then table.remove(LV, i) end end     -- off = true: left out for now

-- enemies are removed from the levels; matched by part of the actor's name
local ENEMY = { "gnawty", "klump", "kritter", "necky", "zinger", "army", "krusha", "klaptrap", "slippa", "klobber",
                "kloak", "kannon", "clack", "mincer", "flotsam", "manky", "kopter", "kaboing", "bat", "snake", "rat",
                "mouse", "flying", "rock", "shuri", "bee", "krook", "scorp", "very", "dumb", "master" }
local KEEP = { "kong", "banana", "hud", "barrel", "cache", "balloon", "letter", "sign", "door", "checkpoint", "box", "token",
               "cannon", "tire", "platform", "controller", "sparkle", "butterfly", "wall", "counter", "unknown" }
-- (anything that matches KEEP is never removed; the barrel rule below removes the DK barrels by id)

-- true: the level keeps the enemies it was made with (they were being deleted over and over, which made them flash)
local ORIGINAL_ENEMIES = true

local cfg = { level = 1, minutes = 5, lives = 5, row = 1 }   -- lives 0 = unlimited
local ROWS = 5                                               -- level, time, lives, Kong, START
local KONG_NAME = { "Donkey Kong", "Diddy Kong" }
local my_kong = mod_storage_load("kong") == "2" and 2 or 1    -- everybody picks his own; fixed while a round runs
local S = { frame = 0, phase = "title", prev_p1 = 0, log = {}, feed = {}, lives = 5, out = false, prev_in = false,
            coins = 0, shop = false, shop_row = 1, shopped = {}, eliminated = {}, hold = {}, crates = {}, riders = {}, names = {}, part = {}, grid = { ready = false } }
local EVQ, DQ = {}, {}      -- messages waiting to be sent (events first, then data); one goes out every 20 frames
local GB = { x = nil, y = nil, holder = nil, level = nil }  -- the golden banana; holder = player id or nil
local USERNAME = mod_storage_load("username")
local index = nil

local function lg(m) S.log[#S.log + 1] = fmt("%6d %s", S.frame, m); if #S.log > 50 then table.remove(S.log, 1) end end

local function clock() return S.frame / 60 end   -- counted in game frames, so a paused game does not run the clock

local function is_online() return net ~= nil and net.status() ~= "off" end
local function my_id() return is_online() and net.id() or 1 end
local function my_name() return (is_online() and net.name()) or USERNAME or "You" end

local function players()
  if not is_online() then
    local l = { { id = 1, name = my_name(), me = true } }
    if S.fake then l[2] = { id = 2, name = "Ghost", in_level = true, level = dkc.level(), x = S.fake.x, y = S.fake.y, kong = 1 } end
    return l
  end
  return net.players() or {}
end
local function host_id()
  local best
  for _, p in ipairs(players()) do if not best or p.id < best then best = p.id end end
  return best or 1
end
local function is_host() return not is_online() or host_id() == my_id() end
local function pname(id)
  for _, p in ipairs(players()) do
    if p.id == id then
      if not p.me and p.name then S.names[id] = p.name end
      return p.me and my_name() or p.name or ("Player " .. id)
    end
  end
  if S.names[id] then return S.names[id] end             -- somebody who has just left
  return "Player " .. tostring(id)
end
local function send_data(text, front)
  if not is_online() then return end
  local q = front and EVQ or DQ
  q[#q + 1] = text:sub(1, 95)
end

-- Online the game shows every message between players as a pop-up at the top, also the mod's own data ("#g..").
-- It has four places for pop-ups. During an online round the mod keeps all four filled with the time, the holder, the
-- lives and the bananas, and writes them again just before the picture is drawn, so the data is never seen.
local function panel_on()                                -- (also for somebody who waits while the others play)
  return is_online() and (S.phase ~= "title" or S.frame - (S.data_f or -999) < 600)
end
local function toast(text) if not panel_on() then notify(text) end end

local function feed(text, color)
  S.feed[#S.feed + 1] = { t = text, c = color or WHITE, born = S.frame }
  while #S.feed > 4 do table.remove(S.feed, 1) end
  lg(text)
end

----------------------------------------------------------------------
-- Map / level state (same tests as the Survival mod)
----------------------------------------------------------------------
local function build()
  index = {}
  for _, e in ipairs(dkc.levels()) do index[e.id] = true end
end
local function on_map()
  if dkc.in_level() then return false end
  if not index then build() end
  if dkc.game_mode() == 3 or memory.read_u16(0x0030) == 0x25 or index[memory.read_u16(0x003e)] then return true end
  -- $3E keeps the entrance of the level that was left. Reptile Rumble goes on through a second one (1) that is not in
  -- the list of levels, so after a round there the map was not recognised and the menu never came back.
  return S.phase ~= "title" and dkc.entrance_info(memory.read_u16(0x003e)) ~= nil
end
local function map_ready() return (memory.read_u8(0x051a) & 0x8f) == 0x0f end

----------------------------------------------------------------------
-- Random spot for the golden banana
----------------------------------------------------------------------
local function cur() return LV[cfg.level] end
-- where a place of the level is on the screen; $4A is the height of the level (512, but 28672 in Slipslide Ride)
-- how far a widescreen picture is slid sideways near the ends of a level (0 on a 4:3 screen)
local function slide()
  if dkc.view_shift then return dkc.view_shift() end
  local extra = (hud.width() - 256) // 2
  local lo, hi, cam = memory.read_u16(0x1b23), memory.read_u16(0x1b25), memory.read_u16(0x088b)
  if extra <= 0 or hi < lo or hi - lo < extra * 2 then return 0 end
  return math.min(math.max(cam, lo + extra), hi - extra) - cam      -- the view stops at the walls
end

local function to_screen(x, y)
  local sx, sy = dkc.world_to_screen(x, y)
  if not sx then return nil end
  sx = sx - slide()
  local cam = memory.read_u16(0x0895)
  if cam >= 0x8000 then cam = cam - 0x10000 end
  local h = memory.read_u16(0x004a)
  if h ~= 0 then sy = h - 2 - y - cam end
  return sx, sy
end
local function lv_of(id) for _, l in ipairs(LV) do if l.id == id then return l end end end

local function pick_spot(avoid_x, avoid_y)
  local sp = cur().spots
  for _ = 1, 20 do
    local s = sp[math.random(#sp)]
    if not avoid_x or math.abs(s[1] - avoid_x) + (cur().tall and math.abs(s[2] - avoid_y) or 0) > 250 then return s[1], s[2] end
  end
  local s = sp[math.random(#sp)]
  return s[1], s[2]
end

-- the measured floor spot closest to x
local function floor_near(l, x)
  local best, bd = nil, 1e9
  for _, s in ipairs(l.spots) do
    local d = math.abs(s[1] - x)
    if d < bd then best, bd = s, d end
  end
  return best[1], best[2]
end

----------------------------------------------------------------------
-- Taking an object out of the level. The game gives every object one of 11 graphics slots and a palette; clearing
-- only its id leaves both taken for the rest of the level, and once they run out the level's own platforms, ropes
-- and enemies cannot appear any more. These are the same steps as the game's own routine ($BC:BC37 and $BD:F476).
----------------------------------------------------------------------
local function free_actor(slot)
  if memory.read_u16(0x0d45 + slot) == 0 then return end
  local src = memory.read_u16(0x15fd + slot)
  if src < 0x8000 then                                  -- placed by the level: mark it as used up, so it stays away
    local a = 0x1a2b + (src >> 3)
    memory.write_u8(a, memory.read_u8(a) | (0x80 >> (src & 7)))
  end
  local attr = memory.read_u16(0x0c69 + slot)
  local pal = (attr >> 8) & 0x0e
  local users = memory.read_u16(0x1ae3 + pal)
  if users > 0 and users < 0x8000 then
    memory.write_u16(0x1ae3 + pal, users - 1)
    if users == 1 then memory.write_u16(0x1ad3 + pal, 0) end
  end
  for y = 8, 0x1c, 2 do
    if memory.read_u16(0x1a6f + y) == slot then memory.write_u16(0x1a6f + y, 0) end
  end
  memory.write_u16(0x0d45 + slot, 0)
  memory.write_u16(0x15fd + slot, 0)
end
local function gfx_free()
  local n = 0
  for y = 8, 0x1c, 2 do if memory.read_u16(0x1a6f + y) == 0 then n = n + 1 end end
  return n
end

----------------------------------------------------------------------
-- The golden banana, shared between players. The host (lowest player number) places it and repeats where it is
-- every 8 seconds ("#gB" x y holder); everybody else just follows that message.
----------------------------------------------------------------------
local function hex4(v) return fmt("%04x", v & 0xffff) end
local function send_banana_state()
  if is_online() and GB.x then 
    for i = #EVQ, 1, -1 do if EVQ[i]:sub(1, 3) == "#gB" then table.remove(EVQ, i) end end      -- only the newest one counts
    send_data(fmt("#gB%s%s%02x%s", hex4(GB.x), hex4(GB.y), GB.holder or 0, hex4(math.floor(math.max(0, S.t_end - clock())))), true)
  end
end
-- a place near x,y, but not right there
local function pick_near(x, y)
  local l, near = cur(), {}
  for _, r in ipairs({ 450, 700, 1100 }) do
    for _, s in ipairs(l.spots) do
      local d = math.abs(s[1] - x) + (l.tall and 2 * math.abs(s[2] - y) or 0)
      if d >= 110 and d <= r then near[#near + 1] = s end
    end
    if #near >= 2 then break end
  end
  if #near == 0 then                                     -- none that close: the three nearest
    local all = {}
    for _, s in ipairs(l.spots) do
      local d = math.abs(s[1] - x) + (l.tall and 2 * math.abs(s[2] - y) or 0)
      if d >= 110 then all[#all + 1] = { d, s } end
    end
    table.sort(all, function(a, b) return a[1] < b[1] end)
    for i = 1, math.min(3, #all) do near[i] = all[i][2] end
    if #near == 0 then return pick_spot(x, y) end
  end
  local s = near[math.random(#near)]
  return s[1], s[2]
end

local function respawn_banana(why, x, y)
  local p = dkc.player()
  GB.holder = nil
  if not is_host() then
    GB.x, GB.y = nil, nil               -- the host places the next one when he hears that it was lost ("#gD")
    return
  end
  if x then GB.x, GB.y = pick_near(x, y)
  else GB.x, GB.y = pick_spot(p and p.x, p and p.y) end
  lg(fmt("golden banana at %d,%d (%s)", GB.x, GB.y, why))
  send_banana_state()
end

-- how long everybody has held it, in frames. The host counts and sends the seconds of all ("#gN": per player one digit
-- for the number, three for the seconds); the others count along in between.
local function hold_tick()
  if GB.holder then S.hold[GB.holder] = (S.hold[GB.holder] or 0) + 1 end
end
local function send_holds()
  local t = {}
  for id, n in pairs(S.hold) do if n > 0 and id <= 16 then t[#t + 1] = fmt("%x%03x", id - 1, math.min(4095, n // 60)) end end
  if #t > 0 then
    for i = #DQ, 1, -1 do if DQ[i]:sub(1, 3) == "#gN" then table.remove(DQ, i) end end
    send_data("#gN" .. table.concat(t))
  end
end
-- longest first; who is out or has left is not in it
local function ranking()
  local t = {}
  for id, n in pairs(S.hold) do
    if n > 0 and not S.eliminated[id] and not (id == my_id() and S.out) then t[#t + 1] = { id = id, n = n } end
  end
  table.sort(t, function(a, b) if a.n ~= b.n then return a.n > b.n end return a.id < b.id end)
  return t
end

----------------------------------------------------------------------
-- Round flow
----------------------------------------------------------------------
local ITEMS
local function start_round(from_net)
  local l = cur()
  S.phase, S.forced = "play", true
  S.start_f = S.frame
  S.nxt = l.id
  S.t_end = clock() + cfg.minutes * 60
  if S.test_seconds then S.t_end = clock() + S.test_seconds end
  S.lives = cfg.lives
  S.out, S.over_at, S.winner, S.rescued, S.cp = false, nil, nil, nil, nil
  S.coins_on, S.coins_shown, S.kong = nil, nil, my_kong
  S.coins, S.shop, S.eliminated, S.shopped, S.spawnq, S.zdie, S.rb, S.tsent = 0, false, {}, {}, {}, {}, {}, {}
  S.hold, S.final = {}, nil
  S.ride, S.crates, S.riders, S.rkind, S.rambi_next = nil, {}, {}, {}, 0
  S.left, S.slain = {}, nil
  for _, l in ipairs(LV) do for _, b in ipairs(l.bunches or {}) do b.back = nil end end
  for i, it in ipairs(ITEMS) do if it.animal then S.left[i] = 2 end end
  S.placed = false
  S.part, S.gone_f, S.pending, S.drop_n, S.grab_f, S.respawned, S.tele, S.room, S.settle, S.bstate = {}, nil, nil, nil, nil, nil, nil, nil, nil, S.frame
  for _, o in ipairs(players()) do S.part[o.id] = true; pname(o.id) end      -- who takes part in this round
  for _, lv in ipairs(LV) do lv.bspots = nil end
  GB.x, GB.y, GB.holder, GB.level = nil, nil, nil, l.id
  if not from_net then send_data(fmt("#gS%d%02x%02x", cfg.level, cfg.minutes, cfg.lives), true) end
  feed(fmt("%s - %d min, %s", l.name, cfg.minutes, cfg.lives == 0 and "unlimited lives" or (cfg.lives .. " lives")), GOLD)
  feed("Longest with the golden banana wins!", WHITE)
  feed("R / O: shop", WHITE)
end

local function end_round(winner_name)
  S.phase = "over"
  S.final = ranking()
  S.shop = false
  S.winner = winner_name
  S.over_at = S.frame
  S.forced = nil
  lg("round over, winner " .. tostring(winner_name))
end

local function drop_active()
  local p = dkc.player()
  if p then
    dkc.set_actor(p.slot, "y", 0)
    dkc.set_actor(p.slot, "vy", -2048)
    dkc.set_actor(p.slot, "state", 40)
    dkc.set_actor(p.slot, "anim", 23)
  end
end

local function time_left() return math.max(0, (S.t_end or 0) - clock()) end

-- somebody jumped on "victim": if he has the golden banana he drops it, it lands near him
local function banana_knocked(victim, by, x, y)
  if GB.holder ~= victim then return end
  GB.holder, GB.x, GB.y = nil, nil, nil
  if victim == my_id() then S.lost_f = S.frame end
  local who = pname(victim)
  if who == "You" then feed(pname(by) .. " made you drop it!", RED)
  else feed(pname(by) .. " made " .. who .. " drop the banana!", GOLD) end
  if is_host() then
    if not x then for _, o in ipairs(players()) do if o.id == victim then x, y = o.x, o.y end end end
    respawn_banana("knocked out", x, y)
  end
end

local function alive_others()
  local n = 0
  for _, p in ipairs(players()) do if not p.me and S.part[p.id] and not S.eliminated[p.id] then n = n + 1 end end
  return n
end

----------------------------------------------------------------------
-- Pickup, death
----------------------------------------------------------------------
local function banana_tick(p)
  if S.out or S.frame - (S.lost_f or -999) < 45 then return end
  if GB.holder == nil and GB.x then
    if math.abs(p.x - GB.x) <= 18 and p.y >= GB.y - 24 and p.y <= GB.y + 34 then
      GB.holder = my_id()
      S.grab_f = S.frame
      feed(my_name() .. " grabbed the golden banana!", GOLD)
      toast(my_name() .. " grabbed the golden banana!")
      send_data("#gG", true)
    end
  end
end

local function check_last_standing()
  if S.phase ~= "play" or not is_online() then return end
  local total, alive, last = 0, 0, nil
  for id in pairs(S.part) do
    total = total + 1
    if not S.eliminated[id] then alive = alive + 1; last = id end
  end
  if total >= 2 and alive == 1 then
    feed(pname(last) .. (pname(last) == "You" and " have" or " has") .. " won the game!", GOLD)
    end_round(pname(last))
  end
end

local function lose_life()
  if S.phase ~= "play" or S.out then return end
  if GB.holder == my_id() then
    feed(my_name() .. " lost the golden banana!", RED)
    send_data("#gD", true)               -- before the new spot, so the others see it in this order
    S.lost_f = S.frame
    respawn_banana("holder died")
  end
  if cfg.lives > 0 then
    S.lives = S.lives - 1
    lg("lives left " .. S.lives)
    if S.lives <= 0 then
      S.out = true
      feed("You are out of lives!", RED)
      send_data("#gO", true)
      S.eliminated[my_id()] = true
      if is_online() and alive_others() >= 1 then
        toast("You are out. The round goes on until the clock runs out.")
        check_last_standing()
      else
        end_round(nil)
      end
    end
  end
end

local function on_death(level)
  if S.phase ~= "play" or S.rescued then return end
  if S.free_exit and S.frame - S.free_exit < 600 then S.free_exit = nil; return end      -- thrown out of a bonus room
  lose_life()
end

----------------------------------------------------------------------
-- Shop: bananas are money. The enemy comes to the Kong who holds the golden banana (or to the banana if nobody does).
----------------------------------------------------------------------
-- init = which of the game's own versions of the enemy. Everybody needs the same list: the number goes over the net.
ITEMS = {
  { name = "Kremling",  sprite = "Kritter",    cost = 3 },
  { name = "Zinger",    sprite = "Zinger",     cost = 8 },
  { name = "Krusha",    sprite = "BlueKrusha", cost = 10 },
  { name = "Mini-Necky", sprite = "MiniNecky", cost = 20, up = 0, room = 4 } ,             -- he spits nuts, they need a place too
  { name = "Armadillo", sprite = "Army",       cost = 20 },
  { name = "Klaptrap",  sprite = "Klaptrap",   cost = 50, init = 0x97d1 },                  -- the jumping one of Loopy Lights
  { name = "Winky",     animal = "Winky",      cost = 75, init = 0x91c1, not_in = 0x16, time = 1500, net = "3" },
  { name = "Rambi",     animal = "Rambi",      cost = 100, init = 0x91b3, time = 900, net = "1" },
  { name = "Espresso",  animal = "Expresso",   cost = 100, init = 0x91cf, not_in = 0x16, time = 900, net = "2" },
}

local function drop_enemy(idx, buyer)
  local it = ITEMS[idx]; if not it or not dkc.in_level() then return true end
  local p = dkc.player(); if not p then return true end
  local tx, ty
  if GB.holder == my_id() or GB.holder == nil then tx, ty = p.x, p.y   -- nobody holds it: it lands near each player
  else return true end
  local lv = lv_of(dkc.level())
  local side = 1                                   -- ahead of him; behind him only at the far end of a level
  if lv and lv.tall then side = tx > 1000 and -1 or 1
  elseif lv and lv.ex and tx > lv.ex - 300 then side = -1 end
  if lv and not lv.tall and tx < (lv.sx or 0) + 350 then side = 1 end
  local x = tx + side * (80 + math.random(40))
  local y = ty + (it.up or 24)
  if lv and it.sprite ~= "Zinger" then                    -- the ground may be higher there than under him
    local fx, fy = floor_near(lv, x)
    if math.abs(fx - x) < 60 and fy > ty and fy < ty + 120 then y = fy + (it.up or 24) end
  end
  if gfx_free() < (it.room or 3) then return false end   -- the level itself needs the last slots
  local slot, why = dkc.spawn(it.sprite, x, y, it.init)
  if slot then
    S.shopped[slot] = it.sprite
    if it.sprite == "Zinger" then S.zdie = S.zdie or {}; S.zdie[slot] = S.frame + 300 + math.random(0, 300) end   -- 5-10 seconds
    lg(fmt("%s sent a %s (slot %d)", pname(buyer), it.name, slot))
    if GB.holder == my_id() then feed(pname(buyer) .. " sent a " .. it.name .. "!", RED) end
  else
    lg("could not spawn " .. it.name .. ": " .. tostring(why))
    return false
  end
  return true
end

local function drop_enemy_later(idx, buyer) S.spawnq = S.spawnq or {}; S.spawnq[#S.spawnq + 1] = { idx, buyer, 0 } end

local function spawnq_tick()
  local q = S.spawnq
  if not q or #q == 0 or not dkc.in_level() then return end
  local keep = {}
  for _, e in ipairs(q) do
    local ok = drop_enemy(e[1], e[2])
    e[3] = e[3] + 1
    if ok == false then
      if e[3] < 30 then keep[#keep + 1] = e                  -- no free slot yet: try again for half a second
      elseif e[2] == my_id() then
        S.coins = S.coins + ITEMS[e[1]].cost; feed("No room for a " .. ITEMS[e[1]].name .. " - bananas back", RED)
      end
    end
  end
  S.spawnq = keep
end

local function buy(idx)
  local it = ITEMS[idx]
  if it and it.animal then
    if it.not_in == cur().id then feed(it.name .. " is not available in " .. cur().name, RED); return true end
    if S.left[idx] <= 0 then feed(it.name .. " can only come twice in a game", RED); return true end
    if S.ride or #S.crates > 0 then feed((S.ride and S.ride.item.name or it.name) .. " is already here", RED); return true end
    if S.frame < S.rambi_next then feed(fmt("%s needs %d more seconds", it.name, (S.rambi_next - S.frame) // 60 + 1), RED); return true end
    if S.coins < it.cost then return false end
    S.coins = S.coins - it.cost; S.left[idx] = S.left[idx] - 1
    S.crates[1] = { f = S.frame, item = it, idx = idx }
    S.shop = false
    return true
  end
  if not it or S.coins < it.cost then return false end
  S.coins = S.coins - it.cost
  send_data("#gE" .. idx, true)
  drop_enemy_later(idx, my_id())
  if GB.holder and GB.holder ~= my_id() then feed("You sent a " .. it.name .. " to " .. pname(GB.holder), WHITE)
  else feed("You sent a " .. it.name, WHITE) end
  return true
end

----------------------------------------------------------------------
-- Bananas come back after 30 seconds. The game keeps its banana formations as bit grids ($7E:C000 records,
-- $7E:D000 grids); a banana that is picked up is a bit that goes from 1 to 0. Put the bit back later.
----------------------------------------------------------------------
local G = S.grid
local function grid_scan()
  local raw = memory.read_bytes(0xC000, 16 * 256)
  local n, total, h = 0, 0, 0
  for i = 0, 255 do
    local o = i * 16 + 1
    local x = raw:byte(o) | (raw:byte(o + 1) << 8)
    if x == 0xFFFF then break end
    local y = raw:byte(o + 2) | (raw:byte(o + 3) << 8)
    local sz = raw:byte(o + 4) | (raw:byte(o + 5) << 8)
    local ptr = raw:byte(o + 10) | (raw:byte(o + 11) << 8)
    n = n + 1
    if ptr >= 0xD000 and ptr + sz - 0xD000 > total then total = ptr + sz - 0xD000 end
    h = (h * 31 + x * 3 + y * 7 + sz * 13) & 0xFFFFFF
  end
  return n, total, h
end

-- More bananas in the levels that ask for them (rows). They go into the game's own list, so the game draws them and lets
-- them be picked up, and the code below brings them back. A record: x, y (from the top), bytes of its grid, width, 1,
-- place of the grid, and two links the game searches with. A grid: one word for every 8 pixels, bit 15 = the top row.
local function link_records(r)                            -- the same steps as the game's own routine ($B8:B631 to $B8:B7AB)
  local n = #r                                            -- r[1..n], and r[n + 1] is the end mark
  local e = { x = 0xffff, y = 0, sz = 0, w = 0, k = 0, ptr = 0, c = 0, e = 0 }
  r[n + 1] = e
  local at = function(o) return r[o // 16 + 1] end
  local last, start = 0, 0
  for i = 1, n do
    if r[i].y - last - 1 < 0 then r[i].c = start; at(start).e = (i - 1) * 16; start = (i - 1) * 16 end
    last = r[i].y
  end
  e.c = start; at(start).e = n * 16
  local x = n * 16
  while true do
    local here, prev = x - 16, at(x).c
    if prev == 0 then for o = here, 0, -16 do at(o).c = 0xffff end break end
    x = prev
    if prev ~= here then
      local a, stop = prev - 16, at(prev).c
      local o, limit = here, at(a).y
      while true do
        if at(o).y >= limit then
          at(o).c = a; o = o - 16
          if o == prev then break end
        elseif a == stop then
          while true do at(o).c = a; if o == prev then break end; o = o - 16 end
          break
        else a = a - 16; limit = at(a).y end
      end
    end
  end
  x = 0
  while true do
    local here, nxt = x + 16, at(x).e
    if nxt == 0 then break end
    x = nxt
    if nxt ~= here then
      local a, stop = nxt, at(nxt).e
      local o, limit = here, at(nxt).y + 0x167
      while true do
        if at(o - 16).y < limit then
          at(o).e = a; o = o + 16
          if o >= nxt then break end
        elseif a + 16 >= stop then
          repeat at(o).e = a; o = o + 16 until o >= nxt
          break
        else a = a + 16; limit = at(a).y + 0x167 end
      end
    end
  end
end

local FIELDS = { "x", "y", "sz", "w", "k", "ptr", "c", "e" }
local function read_records()
  local r, free = {}, 0xD000
  for i = 0, 255 do
    if memory.read_u16(0xC000 + i * 16) == 0xffff then return r, free end
    local t = {}
    for k, f in ipairs(FIELDS) do t[f] = memory.read_u16(0xC000 + i * 16 + (k - 1) * 2) end
    if t.ptr < 0xD000 or t.ptr + t.sz > 0xE000 then return nil end
    r[#r + 1] = t
    free = math.max(free, t.ptr + t.sz)
  end
end
local function add_bananas(l)
  local r, free = read_records()
  if not r or #r == 0 then return end
  local mine = {}
  for _, q in ipairs(l.rows) do
    mine[#mine + 1] = { x = (q[1] - 11 - l.base + 4) // 8 * 8, y = (503 - q[2] + 4) // 8 * 8, arc = q[3], sz = 18, w = 72, k = 1, c = 0, e = 0 }
  end
  for _, a in ipairs(r) do if a.x == mine[1].x and a.y == mine[1].y and a.sz == 18 then return end end    -- they are in it already
  for _, m in ipairs(mine) do
    m.ptr = free; free = free + m.sz
    for i = 0, 8 do memory.write_u16(m.ptr + i * 2, i % 4 ~= 0 and 0 or (m.arc and i ~= 4) and 0x2000 or 0x8000) end
    local i = 1
    while r[i] and r[i].x <= m.x do i = i + 1 end
    table.insert(r, i, m)
  end
  link_records(r)
  for i, t in ipairs(r) do for k, f in ipairs(FIELDS) do memory.write_u16(0xC000 + (i - 1) * 16 + (k - 1) * 2, t[f]) end end
  memory.write_u16(0x00c2, 0)                             -- where the game starts to look
  lg(#mine .. " more banana rows")
end

local function grid_tick()
  local lf = dkc.level_frames() or 0
  local l = lv_of(dkc.level())
  -- (for a moment the list of the level before is still there: wait for the one that begins like this level's)
  if l and l.rows and lf >= 3 and (lf < 200 or S.frame % 120 == 0) and S.rows_lf ~= S.lvl_frame0
     and memory.read_u16(0xC000) == l.first[1] and memory.read_u16(0xC002) == l.first[2] then
    add_bananas(l); S.rows_lf = S.lvl_frame0
  end
  if lf < 3 then G.prev, G.ready, G.last = nil, false, -999; G.gone = {} end
  G.gone = G.gone or {}
  if not G.ready or S.frame - (G.last or -999) >= 60 then
    G.last = S.frame
    local n, total, h = grid_scan()
    if n > 0 and total > 0 and total <= 0x3000 then
      if not G.ready or total ~= G.size or h ~= G.sig then G.prev = nil end
      G.size, G.sig, G.ready = total, h, true
    else
      G.ready, G.prev = false, nil
    end
  end
  if not G.ready then return end
  -- put back what is due
  local keep = {}
  for _, e in ipairs(G.gone) do
    if S.frame - e.f >= (S.respawn_frames or 1800) then
      local a = 0xD000 + e.off
      memory.write_u8(a, memory.read_u8(a) | e.mask)
      G.back = (G.back or 0) + 1
    else keep[#keep + 1] = e end
  end
  G.gone = keep
  local cur_ = memory.read_bytes(0xD000, G.size)
  local prev = G.prev
  G.prev = cur_
  if prev and #prev == #cur_ and prev ~= cur_ and lf >= 5 then
    for i = 1, #cur_ do
      local pb, cb = prev:byte(i), cur_:byte(i)
      local gone = pb & ~cb & 0xff
      if gone ~= 0 then G.gone[#G.gone + 1] = { off = i - 1, mask = gone, f = S.frame }; G.taken = (G.taken or 0) + 1 end
    end
  end
end

-- The game keeps two numbers: the bananas you have ($057B) and the one on the screen ($0529, its digits at $052B). It
-- counts the second one up to the first and gives a life at 100. Before, only the first went back to 0, so the big
-- counter stopped at 90. Now the mod takes every banana at once and writes its own total into the digits.
local function show_coins()
  local n = math.min(S.coins, 999)
  if n == S.coins_shown then return end
  S.coins_shown = n
  memory.write_u8(0x052b, n % 10); memory.write_u8(0x052c, n // 10 % 10); memory.write_u8(0x052d, n // 100)
  memory.write_u16(0x052f, 60)                          -- on the screen for a second
end
local function coin_tick()
  local now = dkc.bananas()
  if now > 0 and S.coins_on and not S.out then S.coins = S.coins + now end
  S.coins_on = true                                     -- (bananas from before the round do not count)
  dkc.set_bananas(0); memory.write_u16(0x0529, 0)
  show_coins()
end

----------------------------------------------------------------------
-- Ghosts: jump on one and you bounce off; if he has the golden banana he drops it, but he loses no life. A thrown barrel that hits one kills him; his own game
-- decides that and takes the life.
----------------------------------------------------------------------
local BKINDS = { "Barrel", "SteelKeg", "TNTBarrel" }
local BTHROW = { Barrel = { 0xde, 0x0200, 0xcb66 }, SteelKeg = { 0xdd, 0x0200, 0xcb1c }, TNTBarrel = { 0xe2, 0x0b00, 0xd560 } }
local function bkind(name) for i, k in ipairs(BKINDS) do if k == name then return i end end end
local function flying(a) return a.state == 2 and math.abs(a.vx or 0) > 300 end

local function ghosts_tick(p, l)
  S.tsent = S.tsent or {}
  for _, a in ipairs(dkc.actors()) do
    if bkind(a.name) then
      -- a barrel that I throw is announced, so the others can see it fly: "#gT" x y vx vy kind
      if flying(a) and not (S.rb and S.rb[a.slot]) then
        if not S.tsent[a.slot] then
          S.tsent[a.slot] = S.frame
          send_data(fmt("#gT%s%s%s%s%d", hex4(a.x), hex4(a.y), hex4(a.vx), hex4(a.vy), bkind(a.name)), true)
        end
      elseif S.tsent[a.slot] and S.frame - S.tsent[a.slot] > 20 then
        S.tsent[a.slot] = nil
      end
    end
  end
  -- really falling: a Kong that stands or walks down a slope always has the speed -768, one in the air never keeps it
  local vy = p.vy or 0
  local falling = vy < -64 and vy ~= -768 and S.last_y ~= nil and p.y < S.last_y
  S.last_y = p.y
  if S.out or (S.frame - (S.respawned or -999)) < 90 then return end
  local mylv = dkc.level()
  for _, o in ipairs(players()) do
    if not o.me and o.in_level and o.level == mylv and not S.eliminated[o.id] then
      local dx, dy = (p.x - o.x), (p.y - o.y)
      local key = "k" .. o.id
      if S.frame - (S[key] or -999) > 90 then
        if math.abs(dx) < 24 and dy > 8 and dy < 44 and falling then
          S[key] = S.frame
          dkc.set_actor(p.slot, "vy", 1500)         -- bounce off him
          if GB.holder == o.id then
            send_data(fmt("#gJ%02x%s%s", o.id, hex4(o.x), hex4(o.y)), true)
            banana_knocked(o.id, my_id(), o.x, o.y)
          end
          lg("bounced on " .. o.id)
        else
          -- Online the player who is hit decides (he sees the barrel fly in his own game). Here only the pretend ghost.
          for _, a in ipairs(is_online() and {} or dkc.actors()) do
            if bkind(a.name) and flying(a) and math.abs(a.x - o.x) < 24 and math.abs(a.y - o.y) < 40 then
              S[key] = S.frame
              feed("Your barrel hit " .. pname(o.id), GREEN)
              break
            end
          end
        end
      end
    end
  end
end

local i_was_hit
local function remote_barrels_tick(p)
  for slot, r in pairs(S.rb) do
    local a = dkc.actor(slot)
    if not a or a.name ~= r.kind or a.id == 0 then S.rb[slot] = nil
    else
      if S.frame - r.born > 4 and flying(a) and math.abs(a.x - p.x) < 20 and a.y > p.y - 14 and a.y < p.y + 38 then
        free_actor(slot); S.rb[slot] = nil
        if i_was_hit(r.owner) then send_data(fmt("#gH%02x", r.owner), true) end
      elseif S.frame - r.born > 300 or (S.frame - r.born > 70 and math.abs(a.vx or 0) < 40) then
        free_actor(slot); S.rb[slot] = nil      -- it has landed: gone
      end
    end
  end
end

local function remote_barrel(player, x, y, vx, vy, kind)
  if S.phase ~= "play" or S.out or not dkc.in_level() then return end
  local sender
  for _, o in ipairs(players()) do if o.id == player then sender = o end end
  if sender and sender.in_level and sender.level ~= dkc.level() then return end
  local n = 0; for _ in pairs(S.rb) do n = n + 1 end
  if n >= 3 or gfx_free() < 1 then return end
  local slot = dkc.spawn(BKINDS[kind] or "Barrel", x, y)
  if not slot then return end
  -- the same values the game gives a barrel that leaves a Kong's hands (read from real throws of all three kinds):
  -- without the cruise speed ($0F25) it stops dead, without the script ($116D) it does not turn
  local k = BTHROW[BKINDS[kind] or "Barrel"]
  dkc.set_actor(slot, "vx", vx); dkc.set_actor(slot, "vy", vy); dkc.set_actor(slot, "anim", k[1])
  for _, w in ipairs({ { 0x0f25, vx < 0 and 0xfc80 or 0x0380 }, { 0x1105, k[2] }, { 0x1139, 0x0100 }, { 0x116d, k[3] },
                       { 0x11a1, 0x0020 }, { 0x12a5, 0 }, { 0x1375, 0x0002 }, { 0x145d, 0x0036 }, { 0x1491, 0xffff },
                       { 0x14c5, 0x0010 }, { 0x0b8d, 0x00e0 } }) do
    memory.write_u16(w[1] + slot, w[2])
  end
  dkc.set_actor(slot, "state", 2)
  S.rb[slot] = { owner = player, born = S.frame, kind = BKINDS[kind] or "Barrel" }
end

local function level_visit() return S.lvl_frame0 or 0 end
i_was_hit = function(by)
  if S.phase ~= "play" or S.out or not dkc.in_level() then return end
  if S.frame - (S.respawned or -999) < 90 or S.frame - (S.hit_f or -999) < 90 then return end
  S.hit_f = S.frame
  feed(pname(by) .. " got you!", RED)
  if S.ride_end and S.ride then S.ride_end("hit") end
  S.slain = level_visit()                                 -- in_level_tick takes him to the start (throwing him out of the
                                                          -- bottom did not work everywhere: the ground caught him and shot him up)
  lg("killed by " .. tostring(by))
  return true
end

----------------------------------------------------------------------
-- Barrels to throw (never DK barrels): a few stand along the level. A barrel that is used up comes back
-- 60 seconds later at the same place. They are put there while you are close, because the game drops
-- anything that is far off screen.
----------------------------------------------------------------------
local BARREL_TYPES = { "Barrel", "SteelKeg", "Barrel", "TNTBarrel" }
local function barrel_spots(l)
  if l.bspots and l.bspots_n == #l.spots then return l.bspots end
  local list, last = {}, -1e9
  local sp = {}
  for _, s in ipairs(l.spots) do sp[#sp + 1] = s end
  table.sort(sp, function(a, b) return a[1] < b[1] end)
  last = l.sx - 250
  for _, s in ipairs(sp) do
    local free = s[1] - last >= 330
    if l.tall then                                       -- rows above each other: look at all the others
      free = math.abs(s[1] - l.sx) + math.abs(s[2] - l.sy) > 80
      for _, b in ipairs(list) do if math.abs(b.x - s[1]) + math.abs(b.y - s[2]) < 330 then free = false end end
      for _, b in ipairs(l.nobarrel) do if math.abs(b[1] - s[1]) + math.abs(b[2] - s[2]) < 130 then free = false end end
    end
    if free then
      list[#list + 1] = { x = s[1], y = s[2] + 6, kind = BARREL_TYPES[(#list % #BARREL_TYPES) + 1], slot = nil, cool = 0 }
      last = s[1]
    end
  end
  l.bspots, l.bspots_n = list, #l.spots
  return list
end

local function barrel_tick(p, l)
  if not l then return end
  l.bspots = (l.bspots_lv == dkc.level()) and l.bspots or nil
  local list = barrel_spots(l); l.bspots_lv = dkc.level()
  local byslot, alive = {}, 0
  for _, a in ipairs(dkc.actors()) do byslot[a.slot] = a end
  for _, b in ipairs(list) do if b.slot then alive = alive + 1 end end
  for _, b in ipairs(list) do
    if b.slot then
      local a = byslot[b.slot]
      local here = a and a.name == b.kind and a.id ~= 0
      if here then b.lastx = a.x end
      local moved = math.abs(b.lastx - b.x) > 40             -- somebody carried or threw it
      if here and (math.abs(a.x - p.x) > 300 or (l.tall and math.abs(a.y - p.y) > 260)) and not flying(a) then
        free_actor(b.slot); here = false                     -- far away: give its slot back to the level
      end
      if not here then
        if moved or (S.frame - b.born > 60 and math.abs(p.x - b.lastx) < 160) then
          b.cool = S.frame + 3600; lg(fmt("%s used up at %d, back in 60 s", b.kind, b.x))
        end
        b.slot = nil
      end
    elseif S.frame >= b.cool and alive < 2 and gfx_free() >= 5 and (not l.tall or math.abs(p.y - b.y) < 160) and math.abs(p.x - b.x) < 200 and math.abs(p.x - b.x) > 60 then
      local slot = dkc.spawn(b.kind, b.x, b.y)
      if slot then b.slot, b.lastx, b.born = slot, b.x, S.frame; alive = alive + 1 end
    end
  end
end

----------------------------------------------------------------------
-- Moving the Kong a long way. The ground only exists around the camera, and the camera scrolls 8 pixels a frame, so a
-- Kong that is simply put somewhere else falls through a floor that is not there yet. The camera goes with him: it is
-- set a bit more than a screen away and scrolls in, which loads the terrain, behind a black fade.
----------------------------------------------------------------------
local TELE = 92
local FADE = 16           -- the last frames of TELE: fading in

-- Slipslide Ride scrolls in both directions, the camera cannot be moved there without breaking the picture. Instead the
-- game loads one of its own entrances, the way a bonus door does it: the entrance goes to $40 and the main loop is told
-- to run the room loader ($80:827B) next.
local function go_room(entrance)
  S.room = { f = S.frame, left = false }
  S.shopped, S.zdie, S.rb, S.tsent, S.spawnq, S.crates = {}, {}, {}, {}, {}, {}
  for _, lv in ipairs(LV) do for _, b in ipairs(lv.bspots or {}) do b.slot = nil end end
  memory.write_u16(0x0040, entrance)
  memory.write_u16(0x0565, 0)
  memory.write_u16(0x0527, 0)
  memory.write_u16(0x050a, 0x81e5)
  memory.write_u16(0x050c, 0)
  memory.write_u16(0x0508, 0x827b)
  S.respawned = S.frame + 60
end
local function room_tick(il)                             -- true while the room is being loaded
  local r = S.room
  if not r then return false end
  if not il then r.left = true; return true end
  if not r.left and S.frame - r.f < 120 then return true end
  local p = dkc.player()
  if not p and S.frame - r.f < 300 then return true end  -- loaded, but the Kong is not there yet
  r.up = r.up or S.frame
  -- let the entrance place him first
  if S.frame - r.up < 24 then return true end
  S.room = nil
  S.settle = S.frame + 50
  S.respawned = S.frame
  if p then
    memory.write_u16(0x11a1 + p.slot, 0x00c0)
    memory.write_u16(0x16d5 + p.slot - 2, 90)
  end
  return false
end

-- undoes a knock-out: standing animation, no death flag, and he blinks and cannot be hit until a bit after he arrives
local function revive(p)
  local n = p.slot - 2                                   -- 0 or 2: the game's own index for the two Kongs
  local diddy = p.id == 2
  dkc.set_actor(p.slot, "state", 0)
  dkc.set_actor(p.slot, "anim", diddy and 0x69 or 1)
  memory.write_u16(0x16ad + n, 1)
  memory.write_u16(0x1105 + p.slot, 0)
  memory.write_u16(0x1139 + p.slot, 0x0100)
  memory.write_u16(0x116d + p.slot, diddy and 0xaefe or 0xa10e)
  memory.write_u16(0x0f25 + p.slot, 0)
  memory.write_u16(0x1929, 0)
  memory.write_u16(0x11a1 + p.slot, 0x00c0)
  memory.write_u16(0x16d5 + n, TELE + 90)
  memory.write_u16(0x16d1 + n, TELE + 90)
end
local function jump_to(p, l, x, y)
  dkc.set_actor(p.slot, "state", 0)
  if math.abs(x - 128 - memory.read_u16(0x1a62)) > 200 then
    local want = x - 100
    local from = (x < l.sx + 450) and want + 330 or want - 330
    memory.write_u16(0x1a62, from & 0xffff); memory.write_u16(0x088b, from & 0xffff)
    S.tele = { x = x, y = y, f = S.frame, level = dkc.level(), want = want, from = from }
    local n = p.slot - 2                                 -- enemies cannot hit him during the fade
    memory.write_u16(0x11a1 + p.slot, 0x00c0)
    memory.write_u16(0x16d5 + n, math.max(memory.read_u16(0x16d5 + n), TELE + 30))
  end
  dkc.set_actor(p.slot, "x", x); dkc.set_actor(p.slot, "y", y + 4)
  dkc.set_actor(p.slot, "vx", 0); dkc.set_actor(p.slot, "vy", 0)
  S.respawned = S.frame + (S.tele and TELE or 0)        -- nobody can hit him while he arrives
end

----------------------------------------------------------------------
-- Rambi, Espresso and Winky. The game only knows them inside an animal crate ($B5:91B3, 91CF, 91C1), so a crate is put down and opened at once ($1595).
-- They stay 15 seconds (Winky 25) after they are mounted, or as long if nobody mounts them. The rider tells the others ("#gR"
-- and the animal's number; only Rambi runs somebody over); they
-- see him as Rambi by themselves. The player who is run over decides it in his own game, like with the barrels.
----------------------------------------------------------------------
local RAMBI_WAIT = 1800

local function off_animal(p)                             -- the Kong stands on his own feet again
  local n = p.slot - 2
  local animal = memory.read_u16(0x0512 + n)
  if not dkc.riding() and animal == 0 then return end
  memory.write_u16(0x0512 + n, 0); memory.write_u16(0x0516, 0)
  if S.kong_attr then                                    -- a rider and his animal use each other's palette: change it back
    local a = 0x0c69 + p.slot
    local w = memory.read_u16(a)
    if animal > 4 and animal < 0x40 and (w ~ S.kong_attr) & 0x0e00 ~= 0 then
      local b = 0x0c69 + animal
      memory.write_u16(b, (memory.read_u16(b) & 0xf1ff) | (w & 0x0e00))
    end
    memory.write_u16(a, (w & 0xc1ff) | (S.kong_attr & 0x3e00))
  end
  revive(p)
  memory.write_u16(0x16d5 + n, 60); memory.write_u16(0x16d1 + n, 60)
end

local function end_ride(why)
  local r = S.ride; if not r then return end
  local p = dkc.player()
  if p and dkc.riding() then off_animal(p); dkc.set_actor(p.slot, "vy", 1000) end
  local a = r.slot and dkc.actor(r.slot)
  if a and a.name == r.item.animal then free_actor(r.slot) end
  S.ride = nil
  S.rambi_next = S.frame + RAMBI_WAIT
  if r.told then send_data("#gR0", true) end
  if S.phase == "play" then feed(r.item.name .. " is gone", WHITE) end
  lg("ride over: " .. why)
end

local function no_room(c)
  S.coins = S.coins + c.item.cost; S.left[c.idx] = S.left[c.idx] + 1
  feed("No room for " .. c.item.name .. " - bananas back", RED)
end

-- one crate at a time: place it, open it, wait for the Rambi that comes out
local function crates_tick(p)
  local c = S.crates[1]; if not c then return end
  if not c.box then
    if gfx_free() < 2 then
      if S.frame - c.f > 60 then
        table.remove(S.crates, 1); no_room(c)
      end
      return
    end
    local left = memory.read_u16(0x0c69 + p.slot) & 0x4000 ~= 0
    local x, y = p.x + (left and -46 or 46), p.y + 4
    local l = lv_of(dkc.level())
    if l and l.ex and ((not l.tall and x > l.ex - 20) or x < l.wall + 20) then x = p.x - (x - p.x) end
    local b = dkc.spawn("AnimalBuddyBox", x, y, c.item.init)
    if not b then
      table.remove(S.crates, 1); no_room(c)
      return
    end
    c.box, c.f, c.had = b, S.frame, {}
    for _, a in ipairs(dkc.actors()) do if a.name == c.item.animal then c.had[a.slot] = true end end
    memory.write_u16(0x1595 + b, 1)
    return
  end
  if not c.slot then
    for _, a in ipairs(dkc.actors()) do if a.name == c.item.animal and not c.had[a.slot] then c.slot = a.slot end end
    if c.slot then
      S.ride = { slot = c.slot, f = S.frame, item = c.item }; feed(c.item.name .. " is here - jump on him!", GREEN)
    end
  end
  if (c.slot and S.frame - c.f > 50) or S.frame - c.f > 150 then      -- the crate has fallen apart: its slot is free again
    local a = dkc.actor(c.box)
    if a and a.name == "AnimalBuddyBox" then free_actor(c.box) end
    if not c.slot then no_room(c) end
    table.remove(S.crates, 1)
  end
end

local function our_animal(slot)                          -- crates and Rambis of the shop stay, all other animals go
  if S.ride and S.ride.slot == slot then return true end
  local c = S.crates[1]
  if c and c.box and (c.box == slot or c.slot == slot or (not c.slot and not c.had[slot])) then return true end
  return false
end

S.ride_end = end_ride
local function rambi_tick(p)
  if not dkc.riding() and p.state == 0 then S.kong_attr = memory.read_u16(0x0c69 + p.slot) end
  crates_tick(p)
  local r = S.ride
  if r then
    local a = dkc.actor(r.slot)
    local on = dkc.riding() ~= nil
    if not a or a.name ~= r.item.animal then end_ride("he left")
    else
      if on and not r.mounted then r.mounted = S.frame end
      if not on and (a.y > 60000 or a.y < p.y - 130) and p.vy == -768 then      -- he fell off a ledge: back to the buyer
        dkc.set_actor(r.slot, "x", p.x); dkc.set_actor(r.slot, "y", p.y + 50)
        dkc.set_actor(r.slot, "vx", 0); dkc.set_actor(r.slot, "vy", 0)
      end
      if S.frame - (r.mounted or r.f) >= r.item.time then end_ride("time is up")
      elseif is_online() then
        if on and (not r.told or S.frame - r.told > 300) then r.told = S.frame; send_data("#gR" .. r.item.net, true)
        elseif not on and r.told then r.told = nil; send_data("#gR0", true) end
      end
    end
  elseif dkc.riding() then off_animal(p) end             -- on an animal that is not from the shop
  -- the others
  for _, o in ipairs(players()) do
    if not o.me then
      local here = S.riders[o.id] and S.riders[o.id] > S.frame and o.in_level and o.level == dkc.level() and not S.eliminated[o.id]
      if here and S.rkind[o.id] == "1" then
        local dx, dy = math.abs(p.x - o.x), math.abs(p.y - o.y)
        if dx < 40 and dy < 46 and not dkc.riding() and not S.tele then
          if i_was_hit(o.id) then send_data(fmt("#gI%02x", o.id), true) end
        end
      end
    end
  end
end

----------------------------------------------------------------------
-- In level
----------------------------------------------------------------------
local function is_enemy(name)
  local n = (name or ""):lower()
  for _, k in ipairs(KEEP) do if n:find(k, 1, true) then return false end end
  for _, k in ipairs(ENEMY) do if n:find(k, 1, true) then return true end end
  return false
end

local function level_init(level, start)
  S.lvl_frame0 = S.frame
  S.placed = false
  for _, l in ipairs(LV) do for _, t in ipairs(l.tires or {}) do t.slot = nil end for _, b in ipairs(l.bunches or {}) do b.slot = nil end end
  if S.phase ~= "play" then return end
  S.forced = nil
  S.shopped = {}
  if GB.level ~= level then GB.x, GB.y, GB.holder = nil, nil, nil; GB.level = level end
  if GB.x == nil and (not is_online() or host_id() == my_id()) then respawn_banana("new level") end
  lg(fmt("level %02X start %s", level, tostring(start)))
end

-- animal buddies, their crates and their tokens (also a token that comes out of something hidden) do not exist here
local ANIMAL = { AnimalBuddyBox = true, AnimalBuddyToken = true, LargeAnimalBuddyToken = true,
                 Rambi = true, Expresso = true, Winky = true, Enguarde = true, Squawks = true }
-- the game also keeps an animal from the level before and hands it over in the next one; and it counts the tokens
local function forget_animals()
  for _, a in ipairs({ 0x0512, 0x0514, 0x0516, 0x055d, 0x055f, 0x0561, 0x0571, 0x0573 }) do
    if memory.read_u16(a) ~= 0 then memory.write_u16(a, 0) end
  end
end

-- a tire on a ledge that is too high to go back over: land on it and hold jump
local function tires_tick(p, l)
  for _, t in ipairs(l and l.tires or {}) do
    local a = t.slot and dkc.actor(t.slot)
    if a and a.name ~= "HalfTire" then a = nil end
    local d = math.abs(p.x - t[1])
    if a and d > 420 then free_actor(t.slot); a = nil end
    if not a then
      t.slot = nil
      if d < 340 and gfx_free() >= 2 then t.slot = dkc.spawn("HalfTire", t[1], t[2]) end
    end
  end
end

-- banana bunches: they come back 60 seconds after they were taken
local function bunches_tick(p, l)
  for _, b in ipairs(l and l.bunches or {}) do
    local a = b.slot and dkc.actor(b.slot)
    if a and a.name ~= "BananaBunch" then a = nil end
    local d = math.abs(p.x - b[1])
    if a and d > 420 then free_actor(b.slot); b.slot = nil
    elseif not a then
      if b.slot then b.slot = nil; if d < 100 then b.back = S.frame + 3600 end end
      if d < 340 and S.frame >= (b.back or 0) and gfx_free() >= 4 then b.slot = dkc.spawn("BananaBunch", b[1], b[2]) end
    end
  end
end

----------------------------------------------------------------------
-- Defeated enemies of the level come back after 45 seconds. The game keeps a byte for every object it places in a level
-- ($192B + its number): the slot it is in, or 0 = it may appear. Scrolling one away clears the byte; a defeated one leaves
-- its slot but the byte stays. Clear it (and the bit in $1A2B the game keeps for a reload) and the game places it again.
----------------------------------------------------------------------
local ENEMY_BACK = 45 * 60                                -- frames
local LEVEL_ENEMY = {}                                    -- Kritter, Klump, Necky, Zinger, Klaptrap, Slippa, rock, Army,
for _, id in ipairs({ 0x05, 0x06, 0x0e, 0x19, 0x1a, 0x29, 0x2e, 0x2f, 0x46, 0x4b, 0x4d, 0x4f, 0x50, 0x78 }) do
  LEVEL_ENEMY[id] = true                                  -- blue Krusha, Mini-Necky, Gnawty, flying Necky, Manky, grey Krusha
end
local function record_of(slot)                            -- the object's number in the level, nil if the level did not place it
  local r = memory.read_u16(0x15fd + slot)
  if r >= 0xff00 then r = 0x10000 - r end                 -- part of a group (Manky Kong with his barrels)
  return r > 0 and r < 256 and r or nil
end
local function enemies_tick(p)
  local F = S.foes
  if not F or F.visit ~= S.lvl_frame0 then F = { visit = S.lvl_frame0, live = {}, home = {}, due = {} }; S.foes = F end
  local alive = {}
  for _, a in ipairs(dkc.actors()) do
    local r = record_of(a.slot)
    if r then
      alive[r] = true
      if LEVEL_ENEMY[a.id] then
        F.live[r] = true
        F.home[r] = F.home[r] or { a.x, a.y, a.name }
        F.due[r] = nil
      end
    end
  end
  for r in pairs(F.live) do                               -- (some turn into a puff of smoke first and are gone after that)
    if not alive[r] then
      F.live[r] = nil
      if memory.read_u8(0x192b + r) ~= 0 then
        F.due[r] = S.frame + (S.enemy_frames or ENEMY_BACK)
        lg(fmt("%s %d defeated", F.home[r][3], r))
      end
    end
  end
  for r, t in pairs(F.due) do
    local h = F.home[r]
    -- not on top of somebody: wait until he has gone a few steps
    if S.frame >= t and (math.abs(p.x - h[1]) > 100 or math.abs(p.y - h[2]) > 130) then
      local a = 0x1a2b + (r >> 3)
      memory.write_u8(a, memory.read_u8(a) & ~(0x80 >> (r & 7)) & 0xff)
      memory.write_u8(0x192b + r, 0)
      F.due[r] = nil
      lg(fmt("%s %d is back", h[3], r))
    end
  end
end

-- true in a bonus room, DK's house and so on: its coordinates have nothing to do with the level
local function side_room()
  local a = dkc.area()
  if a ~= S.area then
    S.area = a
    local ok, e = pcall(dkc.entrance_info, a)
    S.side = ok and type(e) == "table" and e.kind ~= "main" and e.kind ~= "checkpoint" and e.kind ~= "bonus_exit"
    S.side_n = 0
  end
  return S.side
end

local function in_level_tick()
  local p = dkc.player()
  if not p then return end
  local l = lv_of(dkc.level())
  if S.phase == "play" and side_room() then
    -- the doors are gone, so nobody should get here; if somebody does, he leaves at once and it costs no life
    S.side_n = S.side_n + 1; S.tele = nil
    if S.side_n == 60 then feed("No bonus rooms in this mode", WHITE); lg("left side room") end
    if S.side_n > 60 and S.side_n < 150 then S.free_exit = S.frame; if dkc.lives() < 3 then dkc.set_lives(5) end drop_active() end
    return
  end
  -- no DK barrels; enemies stay as in the original level unless ORIGINAL_ENEMIES is false
  for _, a in ipairs(dkc.actors()) do
    if a.id == 0x26 or a.id == 0x2b or a.name == "BreakableWall" or a.name == "CheckpointBarrel" or (ANIMAL[a.name] and not our_animal(a.slot)) or (l and l.gone and l.gone[a.name]) or (l and a.id ~= 1 and a.id ~= 2 and l.doors[memory.read_u16(0x15fd + a.slot)]) then free_actor(a.slot)
    elseif a.id ~= 1 and a.id ~= 2 and not S.keepall and not ORIGINAL_ENEMIES and is_enemy(a.name) then
      local bought = S.shopped[a.slot]
      if bought and a.name == bought then -- keep
      else
        S.shopped[a.slot] = nil
        free_actor(a.slot)
      end
    end
  end
  if S.zdie then
    for slot, t in pairs(S.zdie) do
      local a = dkc.actor(slot)
      if not a or a.name ~= "Zinger" then S.zdie[slot] = nil           -- it is dead or gone already
      elseif S.frame >= t then
        do free_actor(slot) end
        S.zdie[slot] = nil
      end
    end
  end
  if dkc.lives() <= 1 then dkc.set_lives(5) end
  if S.phase ~= "play" then
    if S.ride then end_ride("the round is over") end
    return
  end
  spawnq_tick()
  grid_tick()
  coin_tick()
  if l and l.far and not S.placed then                    -- the round starts further on in the level
    if (dkc.level_frames() or 0) < 40 then return end
    S.placed = true
    jump_to(p, l, l.sx, l.sy)
    return
  end
  -- a Kong that falls into a pit is put back at the start of the level instead of being sent to the map
  S.cp = (S.cp and S.cp.level == dkc.level()) and S.cp or { level = dkc.level(), x = l and l.sx or p.x, y = l and l.sy or p.y }
  if (dkc.level_frames() or 0) >= 10 then enemies_tick(p) end
  if S.tele then
    local t = S.tele
    if t.from and t.level == dkc.level() and S.frame - t.f <= 3 then
      -- hold the camera without its momentum for a moment, or it can shoot far past him; after that it scrolls to him by
      -- itself (it has to: the game loads the ground only while it scrolls)
      memory.write_u16(0x1a62, t.from & 0xffff); memory.write_u16(0x088b, t.from & 0xffff)
      memory.write_u16(0x1a64, 0); memory.write_u16(0x1a66, 0); memory.write_u16(0x1a68, 0)
    end
    if S.frame - t.f >= TELE or t.level ~= dkc.level() then S.tele = nil
    else
      dkc.set_actor(p.slot, "x", t.x); dkc.set_actor(p.slot, "y", t.y + 4)
      dkc.set_actor(p.slot, "vx", 0); dkc.set_actor(p.slot, "vy", 0)
      return
    end
  end
  -- An enemy knocked him out (state 17, then 11). The knocked-out animation starts the death music in its 8th frame and
  -- ends with "go to the map"; so he is taken to the start in the 6th.
  local st = p.state
  S.ko = (st == 11 or st == 17) and (S.ko or 0) + 1 or 0
  local slain = S.slain ~= nil and S.slain == level_visit()
  if not slain then S.slain = nil end                     -- from a visit to the level that is over
  if (slain or S.ko > 5 or p.y > 60000 or p.y < (l and l.pit or -10)) and (dkc.level_frames() or 0) > 60 and S.frame > (S.settle or 0) then
    if S.ride then end_ride("he fell"); p = dkc.player() or p end
    if S.ko > 5 or slain then revive(p) end
    S.ko, S.slain = 0, nil
    if l and l.tall then go_room(S.cp.touched and l.room_check or l.room_start)
    else
      local rx, ry = S.cp.x, S.cp.y
      if l then rx, ry = floor_near(l, S.cp.x) end      -- onto solid floor
      jump_to(p, l or { sx = 0 }, rx, ry)
    end
    S.rescued = S.frame
    lg("back to the start")
    lose_life()
    return
  end
  if S.rescued and S.frame - S.rescued > 90 then S.rescued = nil end
  if (dkc.level_frames() or 0) < 150 then return end
  tires_tick(p, l)
  bunches_tick(p, l)
  if l and l.ex then
    -- both ends of the level are walls (also for the animal under him)
    local x
    if p.x > l.ex and (not l.tall or p.y > l.ex_y) then x = l.ex
    elseif p.x < l.wall and p.y > 0 and (not l.tall or p.y < l.wall_y) then x = l.wall end
    if x then
      local right = x == l.ex
      for _, slot in ipairs({ p.slot, dkc.riding() and S.ride and S.ride.slot or p.slot }) do
        dkc.set_actor(slot, "x", x)
        local a = dkc.actor(slot)
        if a and ((right and a.vx > 0) or (not right and a.vx < 0)) then dkc.set_actor(slot, "vx", 0) end
      end
    end
  end
  barrel_tick(p, l)
  remote_barrels_tick(p)
  rambi_tick(p)
  banana_tick(p)
  ghosts_tick(p, l)
end

----------------------------------------------------------------------
-- Network messages ("#g..", hidden from the chat)
----------------------------------------------------------------------
local function net_chat(player, name, text)
  S.notes = (S.notes or 0) + 1                            -- the game has just made a pop-up of it
  if text and text:sub(1, 1) ~= "#" and panel_on() then feed((name or "?") .. ": " .. text, WHITE) end
  if not text or text:sub(1, 2) ~= "#g" then return end
  S.data_f = S.frame
  if text:find("^#g[BGDTHEOWJNRI]") then S.busy_f = S.frame end
  local kind, rest = text:sub(3, 3), text:sub(4)
  local me = my_id()
  if kind == "S" then
    local lv, mn, lf = rest:match("^(%d)(%x%x)(%x%x)$")
    if lv and S.phase ~= "play" and LV[tonumber(lv)] and player ~= me and player == host_id() then
      cfg.level, cfg.minutes, cfg.lives = tonumber(lv), tonumber(mn, 16), tonumber(lf, 16)
      if S.phase == "over" then S.pending = true        -- still on the winner screen: join as soon as the menu is back
      else feed(pname(player) .. " started a round", GOLD); start_round(true) end
    end
  elseif kind == "C" then
    local lv, mn, lf = rest:match("^(%d)(%x%x)(%x%x)$")
    if lv and player ~= me and player == host_id() and S.phase ~= "play" and LV[tonumber(lv)] then
      cfg.level, cfg.minutes, cfg.lives = tonumber(lv), tonumber(mn, 16), tonumber(lf, 16)
    end
  elseif S.phase ~= "play" then
    return
  elseif kind == "B" then
    local x, y, h, left = rest:match("^(%x%x%x%x)(%x%x%x%x)(%x%x)(%x%x%x%x)$")
    if x and player ~= me and player == host_id() then
      local hid, secs = tonumber(h, 16), tonumber(left, 16)
      if math.abs(time_left() - secs) > 2 then S.t_end = clock() + secs end        -- the host's clock counts for everybody
      -- a message that crossed with my own grab or loss on the way is out of date
      if hid == 0 and GB.holder == me and S.frame - (S.grab_f or -999) < 120 then return end
      if hid == me and GB.holder ~= me and S.frame - (S.lost_f or -999) < 120 then return end
      GB.x, GB.y = tonumber(x, 16), tonumber(y, 16)
      if GB.holder == me and hid ~= me then feed(hid == 0 and "You lost the golden banana!" or pname(hid) .. " was faster!", RED) end
      GB.holder = (hid ~= 0) and hid or nil
    end
  elseif kind == "G" then
    if player == me then return end
    if is_host() then
      -- the first grab that reaches the host counts
      if GB.holder and GB.holder ~= player then send_banana_state(); return end
      GB.holder = player
      send_banana_state()
    elseif GB.holder ~= me then GB.holder = player
    else return end
    feed(pname(player) .. " grabbed the golden banana!", GOLD)
    toast(pname(player) .. " grabbed the golden banana!")
  elseif kind == "D" then
    if player ~= me and GB.holder == player then
      GB.holder, GB.x, GB.y = nil, nil, nil
      feed(pname(player) .. " lost the golden banana!", RED)
      if is_host() then respawn_banana("holder died") end
    end
  elseif kind == "W" then
    if player ~= me and player == host_id() then
      local w = tonumber(rest:sub(1, 2), 16) or 0
      for id, sec in rest:sub(3):gmatch("(%x)(%x%x%x)") do S.hold[tonumber(id, 16) + 1] = tonumber(sec, 16) * 60 end
      local n = w ~= 0 and pname(w) or nil
      feed(n and (n .. " has won the game!") or "Time is up - nobody has held the golden banana", n and GOLD or WHITE)
      end_round(n)
    end
  elseif kind == "J" then
    local v, x, y = rest:match("^(%x%x)(%x%x%x%x)(%x%x%x%x)$")
    if v and player ~= me then banana_knocked(tonumber(v, 16), player, tonumber(x, 16), tonumber(y, 16)) end
  elseif kind == "N" then
    if player ~= me and player == host_id() then
      for hid, hn in rest:gmatch("(%x)(%x%x%x)") do
        local id, n = tonumber(hid, 16) + 1, tonumber(hn, 16)
        if math.abs((S.hold[id] or 0) // 60 - n) > 1 then S.hold[id] = n * 60 end
      end
    end
  elseif kind == "R" then
    if player ~= me then
      local kind_ = rest:sub(1, 1)
      local on = kind_ ~= "0"
      if on and not S.riders[player] then feed(pname(player) .. (kind_ == "3" and " rides Winky!" or kind_ == "2" and " rides Espresso!" or " rides Rambi - watch out!"), kind_ == "1" and RED or WHITE) end
      S.rkind[player] = kind_
      S.riders[player] = on and S.frame + 600 or nil      -- repeated every 5 seconds while he rides
    end
  elseif kind == "I" then
    if tonumber(rest:sub(1, 2), 16) == me then feed("Rambi got " .. pname(player), GREEN) end
  elseif kind == "H" then
    if tonumber(rest:sub(1, 2), 16) == me then feed("Your barrel hit " .. pname(player), GREEN) end
  elseif kind == "O" then
    S.eliminated[player] = true
    feed(pname(player) .. " is out of lives!", RED)
    check_last_standing()
  elseif kind == "T" then
    local x, y, vx, vy, k = rest:match("^(%x%x%x%x)(%x%x%x%x)(%x%x%x%x)(%x%x%x%x)(%d)$")
    if x and player ~= me then
      local function sg(h) local v = tonumber(h, 16); if v >= 0x8000 then v = v - 0x10000 end; return v end
      remote_barrel(player, tonumber(x, 16), tonumber(y, 16), sg(vx), sg(vy), tonumber(k))
    end
  elseif kind == "E" then
    local idx = tonumber(rest:sub(1, 1))
    if idx and not S.out then drop_enemy_later(idx, player) end
  end
end

local function net_tick()
  if not is_online() then
    EVQ, DQ = {}, {}
    if S.net_id then                                  -- the connection ended: play on alone
      if S.phase == "play" and GB.holder then GB.holder = (GB.holder == S.net_id) and 1 or nil end
      S.net_id = nil
    end
  else S.net_id = my_id() end
  if S.phase == "play" and is_host() and dkc.in_level() then
    -- nobody has the banana and it lies nowhere, or its holder has left: put it back
    local here = GB.holder == nil
    for _, o in ipairs(players()) do if o.id == GB.holder then here = true end end
    if not here then GB.holder, GB.x = nil, nil end
    if GB.holder == nil and GB.x == nil then
      S.gone_f = S.gone_f or S.frame
      if S.frame - S.gone_f > 60 then S.gone_f = nil; respawn_banana("it was gone") end
    else S.gone_f = nil end
  end
  if not is_online() then return end
  if S.frame - (S.sent or -999) >= 20 and (S.notes or 0) == 0 then       -- not in the same picture as a message that came in
    local m = table.remove(EVQ, 1) or table.remove(DQ, 1)
    if m then net.say(m); S.sent = S.frame; S.notes = (S.notes or 0) + 1; S.data_f = S.frame end
  end
  if (S.phase == "menu" or S.phase == "title") and host_id() == my_id() and #players() > 1
     and S.cfg_sent ~= fmt("%d,%d,%d,%d", cfg.level, cfg.minutes, cfg.lives, #players()) then
    S.cfg_sent = fmt("%d,%d,%d,%d", cfg.level, cfg.minutes, cfg.lives, #players())   -- again when settings or the player count change
    send_data(fmt("#gC%d%02x%02x", cfg.level, cfg.minutes, cfg.lives), true)
  end
  if S.phase == "play" and host_id() == my_id() and S.frame - (S.bstate or 0) > 480 then
    S.bstate = S.frame; send_banana_state(); send_holds()
  end
end

----------------------------------------------------------------------
-- Update
----------------------------------------------------------------------
local function update()
  S.frame = S.frame + 1
  if shared_set then shared_set("shop_open", S.shop or nil) end      -- the skin pack stays shut meanwhile
  if not index then build() end
  local il = dkc.in_level()
  S.prev_in = il
  net_tick()
  if S.fake and il then
    local p = dkc.player()
    if p then S.fake.x = S.fake.x0 + math.floor(math.sin(S.frame / 40) * 60) end
  end

  if S.phase == "title" or S.phase == "menu" then
    -- A level that was entered by the game itself (the first press on the map) is no part of a round:
    -- the Kong leaves it again and the menu shows on the map.
    if il then
      S.stray = (S.stray or 0) + 1
      in_level_tick()
      if S.stray > 30 then
        if dkc.lives() < 2 then dkc.set_lives(3) end
        if S.stray < 120 then drop_active() end
      end
    else
      S.stray = nil
    end
    if S.phase == "title" and not il and map_ready() and on_map() then S.phase = "menu"; lg("menu") end
    return
  end

  if S.phase == "play" then
    hold_tick()
    if room_tick(il) then -- the game is loading a room of the same level
    elseif il then in_level_tick() else
      -- on the map after a death: go back into the same level
      if S.forced == nil then S.forced = true end
      if on_map() then
        forget_animals()
        -- the Kong he picked, alone: without a partner there is nobody to change to, by button or by a hit
        memory.write_u16(0x056f, S.kong)
        memory.write_u16(0x0579, memory.read_u16(0x0579) & 0xfffe)
      end
      if S.forced and map_ready() and on_map() then dkc.warp_next(S.nxt) end
    end
    if clock() >= (S.t_end or 1e18) + (is_host() and 0 or 4) then     -- online the host announces the end ("#gW")
      local best = ranking()[1]
      if is_online() and is_host() then
        local n = {}
        for i, r in ipairs(ranking()) do if i <= 16 then n[i] = fmt("%x%03x", r.id - 1, math.min(4095, r.n // 60)) end end
        send_data(fmt("#gW%02x", best and best.id or 0) .. table.concat(n), true)
      end
      local winner = best and pname(best.id) or nil
      if winner then feed(winner .. (winner == "You" and " have" or " has") .. " won the game!", GOLD) else feed("Time is up - nobody has held the golden banana", WHITE) end
      end_round(winner)
    end
    return
  end

  if S.phase == "over" then
    if room_tick(il) then return end
    if il then in_level_tick() end
    if S.frame - (S.over_at or S.frame) > 300 then
      -- 5 seconds of the winner screen, then back to the map and the menu
      if il then
        if dkc.lives() < 2 then dkc.set_lives(3) end
        S.drop_n = (S.drop_n or 0) + 1
        if S.drop_n < 90 then drop_active() end     -- fall out of the level, then let the game do its death
        if S.drop_n > 600 then S.drop_n = 0 end     -- still here: once more
      else
        S.drop_n = nil
        S.phase = "menu"; S.forced = nil
        lg("back at the menu")
        if S.pending then start_round(true) end
      end
    end
  end
end

----------------------------------------------------------------------
-- Input
----------------------------------------------------------------------
-- The camera of a shortened level stops at the wall: the game gets a nearer right limit ($1B25) while it moves the
-- camera, and its own one back for drawing. A widescreen picture slides sideways near that limit, and the other players
-- are drawn without the slide, so they would stand in the wrong place.
local function camera_stop(on)
  local l = dkc.in_level() and lv_of(dkc.level())
  if not l or S.room or (l.far and not S.placed and S.phase == "play") then S.lim, S.lim_l = nil, nil; return end
  if l.face then
    local v = memory.read_u16(0x1b25)
    if on then
      if v > l.face - 208 then S.lim = v; memory.write_u16(0x1b25, l.face - 208) end
    elseif S.lim and v == l.face - 208 then memory.write_u16(0x1b25, S.lim) end
  end
  if l.left then                                          -- the same on the left
    local v = memory.read_u16(0x1b23)
    if on then
      if v < l.left then S.lim_l = v; memory.write_u16(0x1b23, l.left) end
    elseif S.lim_l and v == l.left then memory.write_u16(0x1b23, S.lim_l) end
  end
end

local function before_update(p1, p2)
  local pressed = p1 & ~S.prev_p1
  S.prev_p1 = p1
  if S.phase == "title" and on_map() then
    return 0, p2          -- nothing reaches the map before the menu is up (a held A would walk into Jungle Hijinx)
  end
  local function pick_kong() my_kong = 3 - my_kong; mod_storage_save("kong", tostring(my_kong)) end
  local skins = shared_get and shared_get("skin_menu")   -- the skin pack's menu is open: its buttons are not for us
  if S.phase == "menu" and on_map() and map_ready() and not is_host() then
    -- only the host picks the settings and starts the round; the others pick their Kong
    if not skins and pressed & (BUTTON_LEFT | BUTTON_RIGHT) ~= 0 then pick_kong() end
    return 0, p2
  end
  if S.phase == "menu" and on_map() and map_ready() then
    if skins then return 0, p2 end
    if pressed & BUTTON_UP ~= 0 then cfg.row = (cfg.row - 2) % ROWS + 1 end
    if pressed & BUTTON_DOWN ~= 0 then cfg.row = cfg.row % ROWS + 1 end
    local d = 0
    if pressed & BUTTON_LEFT ~= 0 then d = -1 end
    if pressed & BUTTON_RIGHT ~= 0 then d = 1 end
    if d ~= 0 then
      if cfg.row == 1 then cfg.level = (cfg.level - 1 + d) % #LV + 1
      elseif cfg.row == 2 then cfg.minutes = math.max(3, math.min(10, cfg.minutes + d))
      elseif cfg.row == 3 then
        -- 3..10, then unlimited (0)
        local v = cfg.lives == 0 and 11 or cfg.lives
        v = math.max(3, math.min(11, v + d))
        cfg.lives = v == 11 and 0 or v
      elseif cfg.row == 4 then pick_kong()
      end
    end
    if pressed & (BUTTON_A | BUTTON_START) ~= 0 and cfg.row == ROWS then start_round() end
    return 0, p2
  end
  if S.room then S.swallow = 0xffff; return 0, p2 end
  if S.phase == "play" and not dkc.in_level() and on_map() and S.forced then
    -- On the map the mod alone decides: first the chosen level is set, then one press on the node enters it.
    -- Anything the player holds (the A that started the round) would enter the node under the cursor instead.
    -- For 2.5 seconds after a level was left the game still counts as being in it (dkc.level()). Entering the next one
    -- before that would keep the old level's number, and with it the wrong walls and banana places.
    if map_ready() and dkc.level() == nil and S.frame - (S.start_f or -999) > 8 and S.frame % 30 < 3 then return BUTTON_A, p2 end
    return 0, p2
  end
  if S.phase == "play" and dkc.in_level() and S.tele then S.swallow = 0xffff; return 0, p2 end
  if S.phase == "play" and dkc.in_level() then
    -- the shop (L button): up/down choose, A buys, L or B closes; the game stands still for this Kong
    -- R on the controller or O on the keyboard (L belongs to the skin pack)
    local okey = false
    if input and input.key_pressed then okey = input.key_pressed("o") and true or false end
    if (pressed & BUTTON_R ~= 0 or (okey and not S.okey_prev)) and not S.out and not skins then S.shop = not S.shop end
    S.okey_prev = okey
    if S.shop then
      if pressed & BUTTON_UP ~= 0 then S.shop_row = (S.shop_row - 2) % #ITEMS + 1 end
      if pressed & BUTTON_DOWN ~= 0 then S.shop_row = S.shop_row % #ITEMS + 1 end
      if pressed & BUTTON_A ~= 0 then
        if not buy(S.shop_row) then feed("Not enough bananas", RED) end
      end
      if pressed & BUTTON_B ~= 0 or pressed & BUTTON_START ~= 0 then S.shop = false end
      S.swallow = 0xffff
      return 0, p2
    end
    S.swallow = (S.swallow or 0) & p1
    p1 = p1 & ~S.swallow
  end
  if dkc.in_level() and S.phase ~= "title" then
    p1 = p1 & ~(BUTTON_SELECT)
  end
  return p1, p2
end

----------------------------------------------------------------------
-- Drawing
----------------------------------------------------------------------
local function text_c(t, cx, y, color, scale)
  local w = hud.measure(t, scale or 1)
  hud.text(t, cx - w // 2, y, color, scale or 1, BLACK)
end

-- the golden banana: the N64 model, pre-rendered (placeholder blue one kept only as a fallback)
local BANANA = nil
local function build_banana()
  local rows, W, H = {}, 26, 18
  local function inA(x, y) local dx, dy = x - 13, y - 5; return dx * dx + dy * dy <= 12.5 * 12.5 end
  local function inB(x, y) local dx, dy = x - 17.5, y + 3; return dx * dx + dy * dy <= 12.5 * 12.5 end
  local function solid(x, y) return x >= 0 and y >= 0 and x < W and y < H and inA(x, y) and not inB(x, y) end
  for y = 0, H - 1 do
    local run = nil
    for x = 0, W do
      local c = nil
      if solid(x, y) then
        local edge = not (solid(x - 1, y) and solid(x + 1, y) and solid(x, y - 1) and solid(x, y + 1))
        if edge then c = 0x0a2a70 elseif solid(x, y + 2) == false then c = 0x2f6fe0 elseif y > 11 then c = 0x2f6fe0 else c = 0x6fb0ff end
      end
      if c and run and run.c == c then run.n = run.n + 1
      else
        if run then rows[#rows + 1] = run end
        run = c and { x = x, y = y, n = 1, c = c } or nil
      end
    end
    if run then rows[#rows + 1] = run end
  end
  -- the stem
  rows[#rows + 1] = { x = 3, y = 6, n = 3, c = 0x3a2a10 }
  rows[#rows + 1] = { x = 22, y = 1, n = 3, c = 0x3a2a10 }
  return rows
end

local SPIN = nil              -- the golden banana sheet: 16 turning frames, 8 per row (built in: the game's giant banana in gold)
local SPIN_N = 36             -- one frame's size, read from the sheet
local function draw_banana(x, y, t)
  if SPIN == nil then
    local ok, id = pcall(hud.load_image, "golden_banana.png")
    SPIN = ok and id or false
    if SPIN then SPIN_N = (hud.image_size(SPIN)) // 8 end
  end
  local ok, sx, sy = pcall(to_screen, x, y + 8)
  if not ok or not sx then return end
  local bob = math.floor(math.sin(t / 14) * 3)
  if SPIN then
    local f = (t // 5) % 16
    local n = SPIN_N
    local ox, oy = sx - n // 2, sy - (n * 3) // 4 - bob
    local a = 45 + math.floor(25 * math.sin(t / 10))
    local g = n // 12                                                    -- glow inset
    hud.rect(ox + g, oy + g // 2, n - 2 * g, n - g // 2, hud.rgba(255, 220, 60, a // 2))   -- a golden glow
    hud.rect(ox + 2 * g + g // 2, oy + g + g // 2, n - 5 * g, n - 3 * g, hud.rgba(255, 230, 90, a // 2))
    for k = 0, 2 do                                                      -- twinkling sparkles
      local ph = (t // 4 + k * 5) % 15
      if ph < 4 then
        local px, py = ox + 4 + (k * 13) % (n - 8), oy + 4 + (k * 17) % (n - 10)
        local c = hud.rgba(255, 255, 210, 255)
        hud.rect(px - 1, py, 3, 1, c); hud.rect(px, py - 1, 1, 3, c)
      end
    end
    hud.image_part(SPIN, (f % 8) * n, (f // 8) * n, n, n, ox, oy, 1, false, 255)
    return
  end
  BANANA = BANANA or build_banana()                                     -- the old blue placeholder as a fallback
  local ox, oy = sx - 13, sy - 18 - bob
  hud.rect(ox - 2, oy - 2, 30, 22, hud.rgba(80, 160, 255, 40))
  for _, r in ipairs(BANANA) do
    hud.rect(ox + r.x, oy + r.y, r.n, 1, hud.rgba((r.c >> 16) & 255, (r.c >> 8) & 255, r.c & 255, 255))
  end
end

-- the yellow outline of the Kong that holds the banana: every sprite pixel of the Kong is read back from
-- video memory and the pixels around it are drawn.
local OBJ = { [0] = {8,16}, [1] = {8,32}, [2] = {8,64}, [3] = {16,32}, [4] = {16,64}, [5] = {32,64} }
local function kong_mask()
  local p = dkc.player(); if not p then return nil end
  local ok, sx, sy = pcall(to_screen, p.x, p.y); if not ok or not sx then return nil end
  local r
  if ppu.regs then local okr, v = pcall(ppu.regs); if okr and type(v) == "table" then r = v end end
  r = r or { obsel = 0 }            -- a game without the ppu.regs patch: every level uses this setting
  local sz = OBJ[(r.obsel >> 5) & 7] or OBJ[0]
  local nbase = (r.obsel & 7) << 13
  local noff = (((r.obsel >> 3) & 3) + 1) << 12
  local extra = (hud.width() - 256) // 2
  local sl = slide()
  local nx = sx - extra + sl
  local ents = {}
  -- the sprite list in memory is already the one of the next picture: use the list (and place) of the frame before
  local now = { sl = sl, oam = memory.read_bytes(0x200, 0x220), sx = sx, sy = sy, f = S.frame }
  local old = S.oam_prev
  if not old or old.f ~= now.f then S.oam_prev, S.oam_use = now, old end
  local use = S.oam_use
  if not use or now.f - use.f > 2 then return nil end
  local oam = use.oam
  sx, sy = use.sx, use.sy; nx = sx - extra + (use.sl or sl)
  for i = 0, 127 do
    local x, y = oam:byte(i * 4 + 1), oam:byte(i * 4 + 2)
    local tile, attr = oam:byte(i * 4 + 3), oam:byte(i * 4 + 4)
    local hi = oam:byte(0x201 + (i >> 2)); local bits = (hi >> ((i & 3) * 2)) & 3
    local px = x + ((bits & 1) == 1 and -256 or 0); local dim = ((bits >> 1) & 1) == 1 and sz[2] or sz[1]
    if y < 224 then
      local e = { px = px, py = y + 1, dim = dim, tile = tile, attr = attr }
      ents[#ents + 1] = e
    end
  end
  if #ents == 0 then return nil end
  local pal = (memory.read_u16(0x0c69 + p.slot) >> 9) & 7       -- the Kong's own palette, so a barrel next to him is left out
  local mask = {}
  for _, e in ipairs(ents) do
    if ((e.attr >> 1) & 7) == pal and math.abs(e.px + e.dim / 2 - nx) < 64 and math.abs(e.py + e.dim / 2 - (sy - 16)) < 64 then
      local n = e.dim // 8
      local hf, vf = (e.attr >> 6) & 1, (e.attr >> 7) & 1
      for ty = 0, n - 1 do
        for tx = 0, n - 1 do
          local t = ((e.tile & 0xf0) + ty * 16) + ((e.tile & 0x0f) + tx)
          local w = nbase + (t & 0xff) * 16
          if (e.attr & 1) == 1 then w = w + noff end
          w = w & 0x7fff
          local rowsw = {}
          for k = 0, 15 do rowsw[k] = ppu.read_vram((w + k) & 0x7fff) end
          local ox = e.px + (hf == 1 and (n - 1 - tx) or tx) * 8
          local oy = e.py + (vf == 1 and (n - 1 - ty) or ty) * 8
          for yy = 0, 7 do
            local a0, a1 = rowsw[yy], rowsw[yy + 8]
            local any = (a0 | a1) & 0xffff
            if any ~= 0 then
              for xx = 0, 7 do
                local b = 7 - xx
                local v = (((a0 & 255) >> b) & 1) | ((((a0 >> 8) & 255) >> b) & 1) | (((a1 & 255) >> b) & 1) | ((((a1 >> 8) & 255) >> b) & 1)
                if v ~= 0 then
                  local X = ox + (hf == 1 and (7 - xx) or xx)
                  local Y = oy + (vf == 1 and (7 - yy) or yy)
                  mask[Y * 512 + X + 128] = true
                end
              end
            end
          end
        end
      end
    end
  end
  return mask, extra - sl
end

local function draw_outline()
  local ok, mask, extra = pcall(kong_mask)
  if not ok or not mask then return end
  local pulse = (S.frame // 6) % 2 == 0
  local col = pulse and hud.rgba(255, 230, 40, 255) or hud.rgba(255, 190, 0, 255)
  local done = {}
  for k in pairs(mask) do
    local Y, X = k // 512, k % 512 - 128
    for _, d in ipairs({ { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } }) do
      local nx, ny = X + d[1], Y + d[2]
      local kk = ny * 512 + nx + 128
      if not mask[kk] and not done[kk] then
        done[kk] = true
        hud.rect(nx + extra, ny, 1, 1, col)
      end
    end
  end
end

-- The game draws the other players itself, but it works out their height for a normal level: in Slipslide Ride they
-- would be far off the screen. There the mod draws a simple Kong shape in the player's colour, with the name.
local PCOL = { 0xff6060, 0x60a0ff, 0x60e070, 0xffd040, 0xff80e0, 0x60e0e0, 0xff9040, 0xc080ff }
local BODY = { { -5, 38, 11, 9 }, { -8, 26, 17, 13 }, { -12, 14, 6, 20 }, { 7, 14, 6, 20 }, { -8, 12, 17, 15 }, { -8, 0, 7, 13 }, { 2, 0, 7, 13 } }
local function draw_players()
  for _, o in ipairs(players()) do
    if not o.me and o.in_level and o.level == dkc.level() and o.x and o.y then
      local ok, sx, sy = pcall(to_screen, o.x, o.y)
      if ok and sx and sx > -20 and sx < hud.width() + 20 and sy > 0 and sy < 270 then
        local c = PCOL[(o.id - 1) % #PCOL + 1]
        for _, b in ipairs(BODY) do
          hud.rect(sx + b[1] - 1, sy - b[2] - b[4] - 1, b[3] + 2, b[4] + 2, hud.rgba(0, 0, 0, 110))
        end
        for _, b in ipairs(BODY) do
          hud.rect(sx + b[1], sy - b[2] - b[4], b[3], b[4], hud.rgba((c >> 16) & 255, (c >> 8) & 255, c & 255, 190))
        end
        text_c(o.name or ("Player " .. o.id), sx, sy - 60, c, 1)
      end
    end
  end
end

-- another player holds it: a yellow frame around his ghost and an arrow over his head, or an arrow at the edge
-- of the screen that shows which way he is
local function draw_holder_mark()
  for _, o in ipairs(players()) do
    if o.id == GB.holder and o.in_level and o.level == dkc.level() and o.x and o.y then
      local ok, sx, sy = pcall(to_screen, o.x, o.y)
      if not ok or not sx then return end
      local W = hud.width()
      local c = (S.frame // 6) % 2 == 0 and hud.rgba(255, 230, 40, 255) or hud.rgba(255, 190, 0, 255)
      if sx > -10 and sx < W + 10 then
        hud.rect_outline(sx - 21, sy - 45, 42, 47, c)
        for i = 0, 5 do hud.rect(sx - 5 + i, sy - 58 + i, 11 - 2 * i, 1, c) end
      else
        local right = sx >= W
        for i = 0, 7 do hud.rect(right and (W - 6 - i) or (5 + i), 110 - i, 1, 2 * i + 1, c) end
      end
      return
    end
  end
end

local function fmt_time(s) s = math.floor(s); return fmt("%d:%02d", s // 60, s % 60) end

local function render_menu()
  local W = hud.width()
  local cx = W // 2
  local oy = panel_on() and 40 or 0                       -- below the pop-ups when online
  hud.rect(cx - 118, 30 + oy, 236, 150, hud.rgba(0, 0, 0, 215))
  hud.rect_outline(cx - 118, 30 + oy, 236, 150, hud.rgba(255, 208, 64, 200))
  text_c("GOLDEN BANANA", cx, 38 + oy, GOLD, 2)
  local rows = {
    { "Level", cur().name },
    { "Time limit", cfg.minutes .. " minutes" },
    { "Lives", cfg.lives == 0 and "Unlimited" or tostring(cfg.lives) },
    { "Your Kong", KONG_NAME[my_kong] },
    { "", "START" },
  }
  for i, r in ipairs(rows) do
    local y = 64 + oy + (i - 1) * 18
    local sel = is_host() and cfg.row == i or not is_host() and i == 4
    local c = sel and GOLD or WHITE
    if i < ROWS then
      hud.text((sel and "> " or "  ") .. r[1], cx - 108, y, c, 1, BLACK)
      local t = (sel and "< " or "") .. r[2] .. (sel and " >" or "")
      hud.text(t, cx + 108 - hud.measure(t, 1), y, c, 1, BLACK)
    else
      text_c((sel and "> " or "") .. "START" .. (sel and " <" or ""), cx, y + 4, c, 1)
    end
  end
  if is_host() then
    text_c(is_online() and "Host: Up/Down  Left/Right  A: start" or "Up/Down  Left/Right  A: start", cx, 160 + oy, WHITE, 1)
  else
    text_c("Left/Right: your Kong.  " .. pname(host_id()) .. " starts", cx, 160 + oy, GOLD, 1)
  end
end

local function hold_line()                               -- my time and the best one
  local best = ranking()[1]
  local me = "you " .. fmt_time((S.hold[my_id()] or 0) // 60)
  if S.out then me = "You are out" end
  if not best then return me .. "   nobody leads" end
  return me .. "   " .. (best.id == my_id() and "YOU LEAD" or "1st: " .. pname(best.id) .. " " .. fmt_time(best.n // 60))
end

local function skins_open() return shared_get and shared_get("skin_menu") end   -- the skin pack's menu is on the screen

local function draw_panel()
  local who = "The golden banana is free"
  if GB.holder == my_id() then who = "YOU HOLD THE GOLDEN BANANA"
  elseif GB.holder then who = pname(GB.holder) .. " holds the golden banana" end
  local lives = cfg.lives == 0 and "unlimited" or tostring(S.lives)
  local rows = { fmt_time(time_left()), who, "lives: " .. lives .. "   bananas: " .. S.coins, hold_line() }
  if S.phase ~= "play" and S.phase ~= "over" then
    local n = #players()
    rows = { "Online: " .. n .. (n == 1 and " player" or " players"), "Host: " .. pname(host_id()),
             is_host() and "You choose and start the round" or "The host chooses and starts",
             S.busy_f and S.frame - S.busy_f < 600 and "A round is being played, please wait" or "Ready" }
  end
  if skins_open() or S.shop then rows = { "", "", "", "" } end   -- keep the lines off the skin menu and the shop
  local key = table.concat(rows, "|")
  local n = S.notes or 0
  S.notes = 0
  if n == 0 and not S.panel_redo and key == S.panel_key and S.frame - (S.panel_f or -999) < 120 then return end
  -- the game replaces its oldest pop-up, the first one when they are equally old. After n new ones that is number n + 1
  for i = 0, 3 do notify(rows[(i + n) % 4 + 1]) end
  S.panel_redo = n > 0 or S.panel_key == nil             -- once more in the next picture, then the order is certain
  S.panel_key, S.panel_f = key, S.frame
end

local function render_play()
  local W = hud.width()
  local panel = panel_on()
  if S.tele and dkc.in_level() then
    local left = TELE - (S.frame - S.tele.f)
    hud.rect(0, 0, W, 224, hud.rgba(0, 0, 0, math.max(0, math.min(255, left * 255 // FADE))))
  elseif S.room or (dkc.in_level() and cur().far and not S.placed) then hud.rect(0, 0, W, 224, hud.rgba(0, 0, 0, 255))
  end
  local cx = W // 2
  local t = time_left()
  local col = t <= 30 and RED or WHITE
  if not panel then
  hud.rect(cx - 46, 2, 92, 16, hud.rgba(0, 0, 0, 150))
  text_c(fmt_time(t), cx, 5, col, 1)
  local l = (cfg.lives == 0) and "lives: unlimited" or ("lives: " .. S.lives)
  hud.text(l, 8, 28, WHITE, 1, BLACK)
  if not S.out then hud.text("bananas: " .. S.coins .. "   (R / O: shop)", 8, 38, WHITE, 1, BLACK)
  else hud.text("You are out - waiting for the clock", 8, 38, RED, 1, BLACK) end
  hud.text(hold_line(), 8, 48, WHITE, 1, BLACK)
  if GB.holder == my_id() then hud.text("YOU HOLD THE GOLDEN BANANA", cx - hud.measure("YOU HOLD THE GOLDEN BANANA", 1) // 2, 20, GOLD, 1, BLACK)
  elseif GB.holder then
    local t2 = pname(GB.holder) .. " holds the golden banana"
    hud.text(t2, cx - hud.measure(t2, 1) // 2, 20, GOLD, 1, BLACK)
  end
  end
  if dkc.in_level() and GB.holder == nil and GB.x and not S.tele and not S.room and lv_of(dkc.level()) then draw_banana(GB.x, GB.y, S.frame) end
  if dkc.in_level() and GB.holder == my_id() and not S.tele and not S.room then draw_outline() end
  local here = lv_of(dkc.level() or -1)
  if dkc.in_level() and here and here.tall and not S.tele and not S.room then draw_players() end
  if dkc.in_level() and GB.holder and GB.holder ~= my_id() and not S.room then draw_holder_mark() end
  if S.ride and S.phase == "play" then
    local left = math.max(0, S.ride.item.time - (S.frame - (S.ride.mounted or S.ride.f)))
    text_c(S.ride.item.name:upper() .. " " .. fmt_time((left + 59) // 60), cx, 72, left < 300 and RED or GOLD, 1)
  end
  -- the feed
  local y = 160
  for i = #S.feed, 1, -1 do
    local e = S.feed[i]
    if S.frame - e.born < 420 then
      hud.rect(6, y - 2, hud.measure(e.t, 1) + 6, 11, hud.rgba(0, 0, 0, 150))
      hud.text(e.t, 9, y, e.c, 1, BLACK)
      y = y - 12
    end
  end
end

local function render_shop()
  local W = hud.width(); local cx = W // 2
  hud.rect(cx - 100, 38, 200, 142, hud.rgba(0, 0, 0, 220))
  hud.rect_outline(cx - 100, 38, 200, 142, hud.rgba(255, 208, 64, 220))
  text_c("SHOP   (bananas: " .. S.coins .. ")", cx, 43, GOLD, 1)
  for i, it in ipairs(ITEMS) do
    local y = 58 + (i - 1) * 12
    local sel = S.shop_row == i
    local ok, name = S.coins >= it.cost, it.name
    if it.animal then
      local wait, here = S.rambi_next - S.frame, S.ride and S.ride.item == it
      local banned = it.not_in == cur().id
      name = name .. (banned and "  (not here)" or here and "  (here)" or S.left[i] <= 0 and "  (none left)" or wait > 0 and fmt("  (wait %d s)", wait // 60 + 1) or fmt("  (%d left)", S.left[i]))
      ok = ok and not banned and S.left[i] > 0 and wait <= 0 and not S.ride
    end
    local c = sel and GOLD or (ok and WHITE or 0x888888)
    hud.text((sel and "> " or "  ") .. name, cx - 90, y, c, 1, BLACK)
    local t = tostring(it.cost)
    hud.text(t, cx + 90 - hud.measure(t, 1), y, c, 1, BLACK)
  end
  text_c("Up/Down  A: buy  R/O: close", cx, 168, WHITE, 1)
end

-- 0 = the start of the level, 1 = its end. In the cave that goes up: how far along the way through it
local function progress(l, x, y)
  if not l.route then return math.max(0, math.min(1, (x - l.wall) / (l.ex - l.wall))) end
  local best, at, len = 1e18, 0, 0
  for i = 1, #l.route - 1 do
    local a, b = l.route[i], l.route[i + 1]
    local dx, dy = b[1] - a[1], b[2] - a[2]
    local n = math.sqrt(dx * dx + dy * dy)
    local t = math.max(0, math.min(1, ((x - a[1]) * dx + (y - a[2]) * dy) / (n * n)))
    local ex, ey = a[1] + dx * t - x, a[2] + dy * t - y
    local d = ex * ex + 4 * ey * ey                       -- the height tells the rows apart
    if d < best then best, at = d, len + n * t end
    len = len + n
  end
  return at / len
end

-- the map: the level as a line under the picture, the golden banana on it, me above it and the others below
local STRIP = 34
local function render_map()
  local below = hud.footer and hud.footer(STRIP)          -- rows of its own under the picture
  local top = below and 224 or 224 - STRIP                -- an older game has none: over the lowest part of the picture
  local W = hud.width()
  hud.rect(0, top, W, STRIP, hud.rgba(16, 16, 24, below and 255 or 170))
  hud.rect(0, top, W, 1, hud.rgba(90, 90, 110, 255))
  local l = S.phase == "play" and cur(); if not l then return end
  local w, cy = math.min(W - 60, 420), top + 16
  local x0 = W // 2 - w // 2
  local blue = hud.rgba(110, 130, 255, 255)
  hud.rect(x0, cy, w, 2, blue)
  for i = 0, w, 4 do hud.rect(x0 + i, cy - 1, 1, 4, blue) end
  hud.rect(x0 - 1, cy - 5, 2, 12, blue); hud.rect(x0 + w - 1, cy - 5, 2, 12, blue)
  local gx, gy = GB.x, GB.y
  local shown = {}
  for _, o in ipairs(players()) do
    local x, y, here = o.x, o.y, o.in_level and o.level == l.id
    if o.me then
      local p = dkc.player()
      x, y, here = p and p.x, p and p.y, p ~= nil
    end
    if here and x and y and y < 60000 and not S.eliminated[o.id] then
      if GB.holder == o.id then gx, gy = x, y end
      shown[#shown + 1] = { me = o.me, id = o.id, px = x0 + math.floor(progress(l, x, y) * w) }
    end
  end
  local lane = {}
  table.sort(shown, function(a, b) return a.px < b.px end)
  for _, o in ipairs(shown) do
    local c = o.me and 0xffe020 or PCOL[(o.id - 1) % #PCOL + 1]
    local col, dark = hud.rgba((c >> 16) & 255, (c >> 8) & 255, c & 255, 255), hud.rgba(20, 20, 20, 255)
    local rides = (o.me and dkc.riding() ~= nil) or (S.riders[o.id] or 0) > S.frame
    for i = 0, 6 do
      local y = o.me and cy - 7 + i or cy + 9 - i
      hud.rect(o.px - 7 + i, y, 15 - 2 * i, 1, dark)
      if i < 6 then hud.rect(o.px - 6 + i, y, 13 - 2 * i, 1, col) end
    end
    local name = o.me and "YOU" or pname(o.id):sub(1, 6)
    if rides then name = name .. "!" end
    local half = hud.measure(name, 1) // 2
    if o.me then text_c(name, math.max(x0 + half - 10, math.min(x0 + w - half + 10, o.px)), cy - 15, WHITE, 1)
    elseif o.px - half > (lane[1] or -99) then            -- names that would lie on each other are left out
      text_c(name, math.max(x0 + half - 10, math.min(x0 + w - half + 10, o.px)), cy + 10, WHITE, 1)
      lane[1] = o.px + half + 2
    end
  end
  if gx and gy then
    -- a small golden banana of its own
    local bx = x0 + math.floor(progress(l, gx, gy) * w)
    local dark, gold = hud.rgba(70, 45, 0, 255), (S.frame // 10) % 2 == 0 and hud.rgba(255, 215, 40, 255) or hud.rgba(255, 240, 140, 255)
    for i, r in ipairs({ { 4, 2 }, { 4, 2 }, { 3, 3 }, { 2, 4 }, { 1, 4 }, { -1, 6 }, { -5, 8 }, { -5, 6 } }) do
      hud.rect(bx + r[1] - 1, cy - 4 + i - 1, r[2] + 2, 2, dark)
    end
    for i, r in ipairs({ { 4, 2 }, { 4, 2 }, { 3, 3 }, { 2, 4 }, { 1, 4 }, { -1, 6 }, { -5, 8 }, { -5, 6 } }) do
      hud.rect(bx + r[1], cy - 4 + i - 1, r[2], 1, gold)
    end
  end
end

local function render()
  if panel_on() then draw_panel() else S.panel_key = nil end
  if S.phase == "play" or S.phase == "over" then render_map() end
  if skins_open() then return end
  if S.phase == "menu" and on_map() then render_menu(); return end
  if S.phase == "play" then render_play()
    if S.shop then render_shop() end
    return
  end
  if S.phase == "over" then
    render_play()
    local W = hud.width()
    local cx = W // 2
    local fin = S.final or {}
    hud.rect(0, 70, W, 70 + math.min(4, #fin) * 12, hud.rgba(0, 0, 0, 200))
    for i = 1, math.min(4, #fin) do
      text_c(fmt("%d. %s  %s", i, pname(fin[i].id), fmt_time(fin[i].n // 60)), cx, 118 + i * 12, i == 1 and GOLD or WHITE, 1)
    end
    if S.winner then
      text_c(S.winner, cx, 82, GOLD, 2)
      text_c(S.winner == "You" and "have won the game!" or "has won the game!", cx, 106, WHITE, 2)
    elseif S.out then
      text_c("You are out of lives", cx, 90, RED, 2)
    else
      text_c("Time is up", cx, 82, WHITE, 2)
      text_c("Nobody has held the golden banana", cx, 106, WHITE, 1)
    end
  end
end

local function guard(name, fn)
  return function(a, b, c)
    local ok, r1, r2 = pcall(fn, a, b, c)
    if not ok then
      S.err = name .. ": " .. tostring(r1)
      print("error: " .. S.err)
      return a, b
    end
    if r1 ~= nil or r2 ~= nil then return r1, r2 end
    return a, b
  end
end

if HOOK_ON_NET_LEAVE then hook_event(HOOK_ON_NET_LEAVE, guard("leave", function(player)
  S.eliminated[player] = true
  if S.phase == "play" then feed(pname(player) .. " left", WHITE); check_last_standing() end
end)) end
hook_event(HOOK_UPDATE, guard("update", function() camera_stop(false); return update() end))
hook_event(HOOK_BEFORE_UPDATE, guard("input", function(p1, p2)
  camera_stop(true)
  local r1, r2 = before_update(p1, p2)
  -- buttons kept from the game are still told to the skin pack, or its menu would not hear them on the level screen
  if shared_set then shared_set("raw_pad", p1 ~= 0 and r1 ~= p1 and p1 or nil) end
  return r1, r2
end))
hook_event(HOOK_ON_HUD_RENDER, guard("hud", render))
hook_event(HOOK_ON_LEVEL_INIT, guard("level_init", level_init))
if HOOK_ON_NET_CHAT then hook_event(HOOK_ON_NET_CHAT, guard("chat", net_chat)) end
hook_event(HOOK_ON_LEVEL_EXIT, guard("exit", function(level, reason)
  if reason == (LEVEL_EXIT_DEATH or 2) then on_death(level) end   -- the Kong died (an enemy, not the pit: that one is handled where it happens)
end))

hook_chat_command("gb", "status | join [address] | host | leave | name <name> | start [level 1-5] [minutes] [lives] | end | log", function(args)
  local cmd, rest = tostring(args or ""):match("^(%S*)%s*(.-)%s*$")
  if cmd == "" or cmd == "status" then
    print(fmt("v3.3 phase %s  level %s  banana %s,%s holder %s  time left %s  lives %s", S.phase, cur().name, tostring(GB.x),
      tostring(GB.y), tostring(GB.holder), fmt_time(time_left()), tostring(S.lives)))
  elseif cmd == "start" then
    if not is_host() then print("Only the host can start a round"); return false end
    local a, b, c = rest:match("^(%d*)%s*(%d*)%s*(%d*)$")
    if a and a ~= "" then cfg.level = math.max(1, math.min(#LV, tonumber(a))) end
    if b and b ~= "" then cfg.minutes = math.max(3, math.min(10, tonumber(b))) end
    if c and c ~= "" then cfg.lives = tonumber(c) end
    start_round(); print("Round started")
  elseif cmd == "host" or cmd == "join" or cmd == "leave" then
    if not net then print("This build of the game has no online play"); return false end
    if USERNAME and USERNAME ~= "" then pcall(net.set_name, USERNAME) end
    if cmd == "host" then
      local ok, why = net.host(tonumber(rest))
      print(ok and "Hosting. Friends join with /gb join <your address>." or ("Cannot host: " .. tostring(why)))
    elseif cmd == "join" then
      local nick = (rest == "" and "dreamcast" or rest):lower()
      local addr = (nick == "dreamcast") and "206.189.184.207" or rest
      net.join(addr); print("Joining " .. (rest == "" and "Dreamcast" or rest) .. " ...")
    else
      net.leave(); print("Left the online game")
    end
  elseif cmd == "fake" then
    local p = dkc.player()
    if p then S.fake = { x0 = p.x + 80, x = p.x + 80, y = p.y }; print("A fake second player stands near you") end
  elseif cmd == "coins" then
    S.coins = S.coins + (tonumber(rest) or 10)
  elseif cmd == "seconds" then
    S.test_seconds = tonumber(rest); print("Next round lasts " .. tostring(S.test_seconds) .. " seconds (testing)")
  elseif cmd == "end" then
    S.t_end = clock()
  elseif cmd == "log" then
    for _, l in ipairs(S.log) do print(l) end
  elseif cmd == "name" then
    USERNAME = rest; mod_storage_save("username", rest); if net then net.set_name(rest) end
  else
    print("Use /gb status | start [level] [minutes] [lives] | end | log")
  end
end)
