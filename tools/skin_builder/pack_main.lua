-- name: Skin pack
-- description: Play as other characters in place of Donkey Kong and Diddy. Press L (keyboard) or L1 (controller).
-- author: build_pack.py
-- version: 1.0
--
-- The character is drawn by the game itself: its pixels go into Donkey Kong's sprite memory, its colours into
-- his palette and its pieces into the sprite table. So scenery covers it, and dark levels darken it.
-- Each skin_<name>.lua file holds one character's pictures.

local SKIN_IDS = { --[[SKINS]] }          -- take Donkey Kong's place
local DIDDY_IDS = { --[[DIDDY_SKINS]] }   -- take Diddy's
local NORMAL = { 0x0043, 0x0088, 0x00cc, 0x0111, 0x0155, 0x0198, 0x01da, 0x001f, 0x0010, 0x00d3, 0x3a1f, 0x4a9f, 0x5f1f, 0x6f9f, 0x7fff }   -- Donkey Kong's own colours 1..15 in daylight

local GROUND = 3          -- the Kong's soles are this many pixels below his position
local RIDE_X, RIDE_Y = -1, -5   -- nudge from the middle/bottom of the game's own rider to our feet
local CART = 81                   -- mine cart actor id
local CART_X, CART_Y = 2, -11    -- where the bottom of our cut-off figure sits, from the Kong's position
-- the Kong's cart picture (pose) -> our picture: 0 level, 1 climbing, 2 steep climb, 3 falling, 4 steep fall
local CART_TILT = { [1740] = 2, [1744] = 1, [1748] = 1, [1752] = 1,
                    [1768] = 3, [1772] = 3, [1776] = 3, [1780] = 4 }
local ANIMALS = { Rambi = true, Expresso = true, Winky = true, Enguarde = true }
local PALETTE_POINTERS = 6867    -- WRAM: which palette is loaded in each of the 8 sprite slots
local UPLOADS = 0x170F           -- WRAM: graphics waiting to be copied to sprite memory, 8 bytes each
-- game animation id -> our animation
local MAP = {}
local function map(name, ...) for _, id in ipairs({...}) do MAP[id] = name end end
map("idle",   0x01, 0x04, 0x06, 0x0B, 0x2A, 0x2B, 0x2C, 0x61, 0x62)
map("walk",   0x03)
map("run",    0x02, 0x0E, 0x14)
map("jump",   0x05, 0x07, 0x08, 0x15, 0x17, 0x22, 0x23, 0x24, 0x25, 0x2E, 0x2F, 0x30, 0x31,
              0x36, 0x37, 0x38, 0x39, 0x4D, 0x52, 0x53, 0x66, 0x68)
map("land",   0x16, 0x19, 0x1A)
map("roll",   0x18)
map("die",    0x0C, 0x0D, 0x10)          -- hit, or a life lost
map("victory", 0x09, 0x51)
map("idle",   0x63, 0x64)
map("slap",   0x11, 0x12, 0x13, 0x67)
map("swim",   0x0F, 0x2D, 0x60, 0x65)
map("ride",   0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x26, 0x27, 0x28, 0x29, 0x32, 0x33,
              0x34, 0x35, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x4E, 0x5B)
map("throw",  0x3A, 0x3B, 0x3C, 0x3D, 0x4A)
map("pickup", 0x47, 0x4B)
map("hold",   0x48)
map("carry",  0x49)
map("rope",   0x5C, 0x5D, 0x5E, 0x5F)
map("duck",   0x0A, 0x54, 0x55, 0x56, 0x57, 0x59, 0x5A)

-- Routines where ours copies the Kong frame for frame: his pose number (they are 4 apart) picks our picture,
-- whatever the game calls the animation.
local FOLLOW = {}
local function follow(name, from, to, per)
  local n = (FOLLOW[name] or 0)
  for pose = from, to, 4 do
    FOLLOW[pose] = { name, n // (per or 1) }
    n = n + 1
  end
  FOLLOW[name] = n
end
follow("die", 1132, 1132)          -- startled
follow("die", 1080, 1128)          -- thrown onto his back, sits up
follow("die", 636, 648)            -- scratches his head
follow("sad", 1956, 1992)          -- bonus lost: wails and hangs his head
follow("fret", 2008, 2132, 2)      -- hands to mouth, ears, eyes and head

-- frames of game time per picture; walking and running advance with distance instead
-- DK's own animation frames: {first pose number, how many} (poses are 4 apart). While the game shows one of
-- these, our picture is chosen from his frame, so the two stay in step.
local SYNC = { walk = {224, 20}, run = {816, 20}, jump = {304, 20}, roll = {1208, 11}, slap = {392, 30} }
local TICKS = { idle = 8, roll = 3, hurt = 4, victory = 5, slap = 3, swim = 5, ride = 6, rope = 6, throw = 4,
                front = 8, cartwheel = 3, cheer = 6, dance = 7, sit = 12, sad = 5 }
local STRIDE = { walk = 5, run = 8, carry = 5 }

-- Diddy is followed by his picture number alone (they are 4 apart): {first pose, last pose, our animation, how}
-- how: nil = plays on the clock or with distance, "sync" = in step with his frames, "once" = one picture per pose.
local DIDDY_POSES = {
  { 2388, 2396, "idle" }, { 2400, 2424, "front" }, { 2428, 2472, "idle" },
  { 2476, 2536, "walk", "sync" }, { 2540, 2588, "run", "sync" }, { 2592, 2668, "jump", "sync" },
  { 2672, 2740, "cartwheel", "sync" }, { 2744, 2748, "land" }, { 2752, 2816, "die", "once" },
  { 2820, 2840, "land" }, { 2844, 2888, "run" }, { 2892, 2960, "roll" }, { 2964, 3012, "victory" },
  { 3016, 3124, "sad", "once" }, { 3128, 3184, "swim" }, { 3188, 3240, "carry" }, { 3244, 3320, "throw", "sync" },
  { 3324, 3380, "idle" }, { 3384, 3516, "duck" }, { 3520, 3588, "rope" }, { 3592, 3636, "carry" },
  { 3640, 3696, "idle" }, { 3700, 3760, "sit" }, { 3764, 3840, "cart" }, { 3844, 3944, "cheer" },
  { 3948, 4036, "idle" }, { 4040, 4048, "cheer" }, { 4056, 4108, "dance" }, { 4112, 4176, "sit" },
  { 4312, 4496, "victory" },
}
local DIDDY_CART = { [3764] = 2, [3768] = 2, [3772] = 2, [3776] = 1, [3780] = 1, [3784] = 1, [3788] = 1,
                     [3804] = 3, [3808] = 3, [3812] = 3, [3816] = 4, [3820] = 4, [3824] = 4, [3828] = 4 }

-- The two Kongs: which actor each is, his palettes, how much sprite memory he has and what he is doing now.
local KONGS = {
  { actor = 1, name = "Donkey Kong", title = "DONKEY KONG", save = "skin", ids = SKIN_IDS,
    normal = NORMAL, palettes = { [0x849A] = true, [0x84B8] = true }, room = 0x40, cart = CART_TILT },
  { actor = 2, name = "Diddy Kong", title = "DIDDY KONG", save = "skin2", ids = DIDDY_IDS,
    normal = { 0x0466, 0x088a, 0x0ccd, 0x0d12, 0x1156, 0x1d52, 0x2dd9, 0x3a7f, 0x46df, 0x4f5f, 0x0455, 0x087a, 0x10df, 0x3def, 0x7fff },
    palettes = { [0x8422] = true, [0x8440] = true }, room = 0x20, cart = DIDDY_CART },
}

-- ---------------------------------------------------------------- the skins
for _, k in ipairs(KONGS) do
  k.skins = {}                      -- menu order; 0 means the original Kong
  for i, id in ipairs(k.ids) do
    k.skins[i] = require("skin_" .. id)
    k.skins[i].id, k.skins[i].decoded = id, {}
  end
  k.current = #k.skins > 0 and 1 or 0
  local saved = mod_storage_load(k.save)
  if saved == "original" then k.current = 0 end
  for i, s in ipairs(k.skins) do
    if s.id == saved then k.current = i end
  end
end

local function picture(skin, n)
  local d = skin.decoded[n]
  if d then return d end
  local p = skin.pictures[n + 1]
  d = { parts = p.parts, tiles = {} }
  for i = 1, #p.tiles, 66 do
    local words = {}
    for w = 0, 15 do words[w] = tonumber(p.tiles:sub(i + 2 + w * 4, i + 5 + w * 4), 16) end
    d.tiles[tonumber(p.tiles:sub(i, i + 1), 16)] = words
  end
  skin.decoded[n] = d
  return d
end

-- ---------------------------------------------------------------- lighting
-- The game gives Donkey Kong a different palette in dark, rainy or tinted levels. Measure how it differs
-- from his daylight palette and apply the same change to our colours.
-- game_pal: the game's own colours. ours: the skin's colours under the same light. written: what we last
-- put on screen, to tell our own colours from fresh ones.
-- How much dimmer, channel by channel, the palette on screen is than the daylight one. Only brightness and a
-- mild tint carry over: the Kongs' palettes are all browns and skin tones, repainted by hand for dark levels,
-- and a full colour mix worked out from them turns yellows purple and greens blue.
local function channels(c) return { c & 31, (c >> 5) & 31, (c >> 10) & 31 } end
local WEIGHT = { 0.3, 0.59, 0.11 }                       -- how bright each channel looks
local TINT = 0.25                                        -- how far a channel may stray from the overall dimming

local function light(ref, now)
  local was, is = { 0, 0, 0 }, { 0, 0, 0 }
  for n = 1, 15 do
    local x, y = channels(ref[n]), channels(now[n])
    for i = 1, 3 do was[i], is[i] = was[i] + x[i], is[i] + y[i] end
  end
  local all_was, all_is = 0, 0
  for i = 1, 3 do all_was, all_is = all_was + WEIGHT[i] * was[i], all_is + WEIGHT[i] * is[i] end
  local overall, gain = all_is / math.max(1, all_was), {}
  for i = 1, 3 do
    local own = is[i] / math.max(1, was[i])
    gain[i] = math.max(overall * (1 - TINT), math.min(overall * (1 + TINT), own))
  end
  return gain
end

local function put(pal, colours)
  for i = 1, 15 do
    local c = colours[i]
    ppu.set_color(128 + pal * 16 + i, c & 31, (c >> 5) & 31, (c >> 10) & 31)
  end
end

local function recolour(k, skin, pal)
  local now, fresh = {}, k.slot ~= pal or k.game_pal == nil
  for i = 1, 15 do
    local r, g, b = ppu.get_color(128 + pal * 16 + i)
    now[i] = r | g << 5 | b << 10
    if k.written and now[i] ~= k.written[i] then fresh = true end
  end
  if fresh then k.game_pal, k.slot, k.ours = now, pal, nil end      -- the game has written its palette again
  if not k.ours then
    local gain = light(k.normal, k.game_pal)
    local ours = {}
    for i = 1, 15 do
      local c, v = channels(skin.colours[i]), {}
      for k = 1, 3 do v[k] = math.max(0, math.min(31, math.floor(gain[k] * c[k] + 0.5))) end
      ours[i] = v[1] | v[2] << 5 | v[3] << 10
    end
    k.ours = ours
  end
  put(pal, k.ours)
  k.written = k.ours
end

-- ---------------------------------------------------------------- sprites
-- The sprite table we write reaches the screen a frame later, so the pixels wait a frame too.
-- Writing them straight away would show the new pose's pixels in the old pose's layout.
local menu_select                  -- Select closed the menu: the game does not get that press
hook_event(HOOK_BEFORE_UPDATE, function(p1, p2)
  for _, k in ipairs(KONGS) do
    if k.pending then
      for t, words in pairs(k.pending[2]) do
        local at = (k.pending[1] + t) * 16
        for w = 0, 15 do ppu.write_vram(at + w, words[w]) end
      end
      k.pending = nil
    end
  end
  if menu_select then
    if menu_select == true and p1 & BUTTON_SELECT == 0 then menu_select = nil end
    return p1 & ~BUTTON_SELECT, p2
  end
end)

local function forget(k)
  k.anim, k.clock, k.travel, k.rising = nil, 0, 0, false
  k.last_x, k.last_y = nil, nil
  k.seat, k.wrote = nil, nil        -- where the game's rider sits; our first table entry of the last frame
  k.middle = nil                    -- where the middle of a swimming Kong is
  k.pending = nil                   -- pixels to copy into sprite memory
  k.game_pal, k.ours, k.written = nil, nil, nil
end
local function reset() for _, k in ipairs(KONGS) do forget(k) end end
reset()
hook_event(HOOK_ON_LEVEL_INIT, reset)
hook_event(HOOK_ON_LEVEL_EXIT, reset)
hook_event(HOOK_ON_AREA_CHANGE, reset)
-- A quick save holds our colours, so keep the game's own ones with it.
hook_event(HOOK_ON_STATE_SAVE, function()
  local out = {}
  for n, k in ipairs(KONGS) do
    if k.game_pal and k.written then
      out[#out + 1] = n .. " " .. k.slot .. " " .. table.concat(k.game_pal, " ") .. " " .. table.concat(k.written, " ")
    end
  end
  if #out > 0 then return table.concat(out, " ") end
  return nil
end)
hook_event(HOOK_ON_STATE_LOAD, function(data)
  reset()
  local v = {}
  for x in (data or ""):gmatch("%d+") do v[#v + 1] = tonumber(x) end
  for at = 1, #v - 31, 32 do
    local k = KONGS[v[at]]
    if k then
      k.slot = v[at + 1]
      k.game_pal, k.written = {table.unpack(v, at + 2, at + 16)}, {table.unpack(v, at + 17, at + 31)}
      if k.current == 0 then put(k.slot, k.game_pal); forget(k) end
    end
  end
end)

-- ---------------------------------------------------------------- the menu
-- It opens on the Kong you are playing; up or down turns to the other one.
local open, page = false, 1        -- is the menu on screen; whose skins it lists
local press = {}                   -- L and R: how long held, and whether that hold has been used up
local TRIGGERS = input.trigger ~= nil
local last_held = 0
local ROWS = 10                    -- skins on screen at once; the list scrolls

local function choose(k, n)
  k.current = n % (#k.skins + 1)
  mod_storage_save(k.save, k.current == 0 and "original" or k.skins[k.current].id)
  k.ours, k.pending = nil, nil
  if k.current == 0 then net.skin(k.actor) end     -- other players see the original Kong again
  if k.current == 0 and k.game_pal then       -- hand the Kong his colours back
    put(k.slot, k.game_pal)
    k.game_pal, k.written = nil, nil
  end
end

-- Other mods can read this and keep their own menus shut (Golden Banana's shop also uses R).
local function show(on)
  open = on
  shared_set("skin_menu", on or nil)
  menu_select = on and "open" or true
end
local function close() show(false) end

-- L steps forward and R back. A tap counts when the button is let go; held down, it keeps stepping.
-- Select closes the menu; L2 and R2 together also close the menu (L and R together in a game too old to tell mods about L2 and R2).
local function step(name, down)
  local p = press[name]
  if not down then
    press[name] = nil
    return p and not p.used
  end
  if not p then return end
  p.frames = p.frames + 1
  if p.frames > 24 and p.frames % 7 == 0 then p.used = true; return true end
end

hook_event(HOOK_UPDATE, function()
  local held = input.held() | (shared_get("raw_pad") or 0)   -- raw_pad: buttons another mod keeps from the game
  local new = held & ~last_held
  last_held = held
  local lnew = (new & BUTTON_L) ~= 0 or input.key_pressed("l")
  if not open then
    if lnew and not shared_get("shop_open") then
      show(true)
      page = dkc.kong() == 2 and 2 or 1
      press = { l = { frames = 0, used = true } }        -- the press that opens does nothing else
    end
    return
  end
  if input.key_pressed("backspace") or (new & BUTTON_SELECT) ~= 0 then return close() end
  if lnew then press.l = press.l or { frames = 0 } end
  if (new & BUTTON_R) ~= 0 then press.r = press.r or { frames = 0 } end
  local l = (held & BUTTON_L) ~= 0 or input.key_down("l")
  local r = (held & BUTTON_R) ~= 0
  if TRIGGERS then
    if input.trigger("left") and input.trigger("right") then return close() end
  elseif l and r then return close() end
  if (new & (BUTTON_UP | BUTTON_DOWN)) ~= 0 then page = 3 - page end
  local k = KONGS[page]
  if step("l", l) then choose(k, k.current + 1) end
  if step("r", r) then choose(k, k.current - 1) end
end)

hook_event(HOOK_ON_HUD_RENDER, function()
  if not open then return end
  local k = KONGS[page]
  local total = #k.skins + 1                          -- the original goes last in the list
  local chosen = k.current == 0 and total or k.current
  local rows = math.min(ROWS, total)
  local top = math.max(0, math.min(chosen - 1 - rows // 2, total - rows))
  local w, row = 162, 11
  local h = rows * row + 70
  local x, y = (hud.width() - w) // 2, (224 - h) // 2
  hud.rect(x, y, w, h, 0x000000)
  hud.rect_outline(x, y, w, h, 0xffcc33)
  hud.text(k.title, x + 8, y + 5, 0xffcc33)
  hud.text(chosen .. "/" .. total, x + w - 44, y + 5, 0xffcc33)
  if top > 0 then hud.text("  ^ more", x + 8, y + 16, 0x8c8c8c) end
  for i = 1, rows do
    local n = top + i
    local label = n == total and k.name or k.skins[n].name
    hud.text((n == chosen and "> " or "  ") .. label, x + 8, y + 16 + i * row,
             n == chosen and 0xffffff or 0x8c8c8c)
  end
  if top + rows < total then hud.text("  v more", x + 8, y + 16 + (rows + 1) * row, 0x8c8c8c) end
  hud.text("L: next   R: back", x + 8, y + h - 30, 0x8c8c8c)
  hud.text("Up/Down: other Kong", x + 8, y + h - 20, 0x8c8c8c)
  hud.text("Close: Select/Backspace", x + 8, y + h - 10, 0x8c8c8c)
end)

-- The object that is drawing a Kong. While he rides an animal buddy the game swaps their graphics:
-- his own object draws the animal, and the animal's object draws him. The swap starts before the game says
-- he is riding, so follow his palette instead.
-- KONGS[n].palettes: leading, and the darker one he wears while following. Others (rain, night...) are
-- learned while no animal buddy is around.
local function loaded(a)
  return memory.read_u16(PALETTE_POINTERS + ((a.flags >> 9) & 7) * 2)
end

local function drawer(k)
  local own, animals = nil, {}
  for _, a in ipairs(dkc.actors()) do
    if a.id == k.actor then own = a elseif ANIMALS[a.name] then animals[#animals + 1] = a end
  end
  if not own then return end
  local other = KONGS[3 - (k.actor)]
  if #animals == 0 then
    local p = loaded(own)
    if p ~= 0 and not other.palettes[p] then k.palettes[p] = true end
    return own, false, own
  end
  for _, a in ipairs(animals) do
    if k.palettes[loaded(a)] then return a, true, own end   -- the Kong's own object now draws the animal
  end
  -- An animal is around but nobody rides it as this Kong. On the frame the graphics change hands the Kong's
  -- own object already holds the animal's palette, so only take it while it holds one of his.
  if k.palettes[loaded(own)] then return own, false, own end
end

local function entry(i)
  local at = dkc.wram.Global_OAMBuffer + i * 4
  return at, memory.read_u8(at + 1)
end

local function set_high(i, x_high, big)
  local at = dkc.wram.Global_OAMBuffer + 512 + i // 4
  local shift = (i % 4) * 2
  local v = memory.read_u8(at) & ~(3 << shift)
  memory.write_u8(at, v | ((x_high | big << 1) << shift))
end

-- Which of our animations and pictures a Kong shows now.
local function animation(k, skin, a, own, riding, incart, moved)
  local name, copy, range
  -- while he rides, his own object is busy drawing the animal
  local pose = a.pose
  if k.actor == 1 then
    local IN_CART = 23
    name = MAP[a.anim] or (moved > 0 and "run" or "idle")
    if riding then name = "ride" end
    if a.anim == IN_CART then name = incart and "cart" or "roll" end      -- roll: tumbling in from the barrel
    copy = not riding and FOLLOW[pose]
    if copy then name = copy[1] end
    if (a.anim == 0x63 or a.anim == 0x64) and pose >= 1208 and pose <= 1260 then name = "roll" end
  else
    if riding then
      name = "ride"
    else
      for _, r in ipairs(DIDDY_POSES) do
        if pose >= r[1] and pose <= r[2] then name, range = r[3], r; break end
      end
      name = name or (moved > 0 and "run" or "idle")
      if name == "cart" and not incart then name = "roll" end
      if name == "carry" and moved == 0 then name = "hold" end
    end
  end
  if name ~= "jump" then k.rising = true end
  if name == "idle" and moved > 1 then name = "walk" end
  if name ~= k.anim then k.anim, k.clock, k.travel = name, 0, 0 end
  k.clock, k.travel = k.clock + 1, k.travel + moved

  local first, count = skin.anims[name][1], skin.anims[name][2]
  local step = STRIDE[name] and math.floor(k.travel / STRIDE[name]) or k.clock // (TICKS[name] or 6)
  if name == "throw" then step = math.min(step, count - 1) end
  if name == "jump" then step = k.rising and 2 or 4 end
  if k.actor == 1 then
    local sync = SYNC[name]
    if sync then
      local f = (pose - sync[1]) // 4
      if f >= 0 and f < sync[2] then step = f * count // sync[2] end
    end
  elseif range and range[3] == name then
    local f, frames = (pose - range[1]) // 4, (range[2] - range[1]) // 4 + 1
    if range[4] == "sync" then step = f * count // frames end
    if range[4] == "once" then
      if name == "sad" then
        f = (pose - 3032) // 4       -- clutches his head, flings his arms down, then stamps
        step = f < 2 and 0 or f < 4 and 1 or 2 + ((f - 4) // 2) % 10
      else
        step = math.min(f, count - 1)
      end
    end
  end
  if name == "cart" then step = k.cart[pose] or 0 end
  if copy then step = copy[2] end
  return name, step, first, count
end

local function dress(k)
  local skin = k.skins[k.current]
  if not skin or not dkc.in_level() then return end
  local a, riding, own = drawer(k)
  if not a then return end
  local pal, base = (a.flags >> 9) & 7, a.flags & 0x1FF
  local room = riding and 0x20 or k.room        -- tiles in his part of sprite memory

  -- take out Donkey Kong's pieces
  local free, priority = {}, nil
  local left, right, top, bottom, stale = 999, -999, 999, -999, false
  for i = 0, 127 do
    local at, y = entry(i)
    if y ~= 240 then
      local tile, attr = memory.read_u8(at + 2), memory.read_u8(at + 3)
      local n = tile + (attr & 1) * 256
      if ((attr >> 1) & 7) == pal and n >= base and n < base + room then
        free[#free + 1] = i
        priority = priority or (attr & 0x30)
        -- if this is still our own entry (the game has not redrawn, e.g. paused), keep the old seat
        local x = memory.read_u8(at)
        if k.wrote and x == k.wrote[1] and y == k.wrote[2] and tile == k.wrote[3] then stale = true end
        local high = memory.read_u8(dkc.wram.Global_OAMBuffer + 512 + i // 4) >> ((i % 4) * 2)
        local size = (high & 2) ~= 0 and 16 or 8
        if (high & 1) ~= 0 then x = x - 256 end
        -- a piece poking in from above the screen is stored as 224..255; read it as the small negative it is,
        -- or a high jump looks like a Kong spanning the whole screen
        local top_y = y >= 224 and y - 256 or y
        left, right = math.min(left, x), math.max(right, x + size)
        top, bottom = math.min(top, top_y), math.max(bottom, top_y + size)
        memory.write_u8(at + 1, 240)
      end
    end
  end
  if #free == 0 then return end     -- blinking, off screen or inside a barrel: nothing to draw

  -- In a mine cart our pieces go after the cart's in the sprite table, which puts them behind it.
  local cart, incart, after = nil, false, nil
  for _, other in ipairs(dkc.actors()) do
    if other.id == CART then cart = other end
  end
  local seated
  if k.actor == 1 then seated = a.anim == 23 else seated = a.pose >= 3764 and a.pose <= 3840 end
  if cart and seated and math.abs(a.y - cart.y) < 40 and math.abs(a.x - cart.x) < 40 then   -- the follower lags on jumps
    incart = true
    local cpal, cbase = (cart.flags >> 9) & 7, cart.flags & 0x1FF
    for i = 0, 127 do
      local at, y = entry(i)
      local tile, attr = memory.read_u8(at + 2), memory.read_u8(at + 3)
      local n = tile + (attr & 1) * 256
      if y ~= 240 and ((attr >> 1) & 7) == cpal and n >= cbase and n < cbase + 0x40 then after = i end
    end
    if after then free = {} end
  end

  local moved = k.last_x and math.abs(a.x - k.last_x) or 0
  if moved > 32 then moved = 0 end
  if k.last_y and a.y ~= k.last_y then k.rising = a.y < k.last_y end
  k.last_x, k.last_y = a.x, a.y

  local name, step, first, count = animation(k, skin, a, own, riding, incart, moved)
  local pic = picture(skin, first + step % count)

  -- The game queues the Kong's next animation pose for the coming frame; take it out of the queue, or it
  -- lands on top of our pixels and shows up as blocks. Entries are size, sprite-memory address, source and
  -- source bank. The game stops at the first empty bank, so close the gap: blanking one would also throw
  -- away everything queued after it (Diddy's pose, for one).
  local keep = 0
  for i = 0, 15 do
    local at = UPLOADS + i * 8
    if memory.read_u8(at + 6) < 0xC0 then break end
    local dest = memory.read_u16(at + 2)
    if dest < base * 16 or dest >= (base + room) * 16 then
      if keep ~= i then
        for k = 0, 6, 2 do memory.write_u16(UPLOADS + keep * 8 + k, memory.read_u16(at + k)) end
      end
      keep = keep + 1
    end
  end
  if keep < 16 and memory.read_u8(UPLOADS + keep * 8 + 6) >= 0xC0 then memory.write_u16(UPLOADS + keep * 8 + 6, 0) end

  k.pending = { base, pic.tiles }
  recolour(k, skin, pal)

  local flip = (a.flags & 0x4000) ~= 0
  local sx, sy = dkc.world_to_screen(a.x, a.y)
  local ax, ay = sx - (hud.width() - 256) // 2, sy + GROUND
  if incart then
    ax, ay = ax + CART_X, sy + CART_Y - skin.cart_lift
  elseif riding then
    if not stale or not k.seat then
      k.seat = { (left + right) // 2 + (flip and -RIDE_X or RIDE_X) - ax, bottom + RIDE_Y - sy }
    end
    ax, ay = ax + k.seat[1], sy + k.seat[2]
  elseif name == "swim" or math.abs(sy - bottom) > 96 then
    -- Swimming has no floor to stand on, and in water levels world_to_screen gets the height badly wrong,
    -- so centre our picture on the spot where the game itself drew the Kong.
    if not stale or not k.middle then
      k.middle = { (left + right) // 2 - ax, (top + bottom) // 2 - sy }
    end
    local x1, x2, y1, y2 = 999, -999, 999, -999
    for p = 1, #pic.parts, 4 do
      local dx, dy, size = pic.parts[p], pic.parts[p + 1], pic.parts[p + 2]
      x1, x2 = math.min(x1, dx), math.max(x2, dx + size)
      y1, y2 = math.min(y1, dy), math.max(y2, dy + size)
    end
    local mx = (x1 + x2) // 2
    ax, ay = ax + k.middle[1] - (flip and -mx or mx), sy + k.middle[2] - (y1 + y2) // 2
  end

  -- Online, the other players see this same picture on our ghost.
  net.skin(k.actor, skin.id, first + step % count, ax, ay, flip)

  local ours_now = {}             -- {x, y, tile byte, attribute byte, x high bit, big}
  k.wrote = nil
  local parts = pic.parts
  for p = 1, #parts, 4 do
    local dx, dy, size, tile = parts[p], parts[p + 1], parts[p + 2], base + parts[p + 3]
    local x, y = ax + (flip and -dx - size or dx), ay + dy
    if y > -size and y < 224 and x > -64 and x < 320 then
      ours_now[#ours_now + 1] = { x & 0xFF, y & 0xFF, tile & 0xFF,
                                  (tile >> 8) & 1 | pal << 1 | priority | (flip and 0x40 or 0),
                                  (x >> 8) & 1, size == 16 and 1 or 0 }
      if not k.wrote then k.wrote = { x & 0xFF, y & 0xFF, tile & 0xFF } end
    end
  end

  local function write(i, e)
    local at = entry(i)
    for k = 1, 4 do memory.write_u8(at + k - 1, e[k]) end
    set_high(i, e[5], e[6])
  end

  if after then                   -- in the cart: unused entries behind the cart's pieces
    local i = after + 1
    for _, e in ipairs(ours_now) do
      while i < 128 and select(2, entry(i)) ~= 240 do i = i + 1 end
      if i < 128 then write(i, e) end
    end
    return
  end

  if not riding or #ours_now <= #free then
    -- Every other sprite keeps its place in the table: the widescreen view remembers by place which ones are
    -- off screen, and shows bits of them in the wrong spot if they move. Use his places, then unused ones.
    local mine, slots = {}, {}
    for _, i in ipairs(free) do mine[i] = true; slots[#slots + 1] = i end
    for i = 0, 127 do
      if #slots >= #ours_now then break end
      if not mine[i] and select(2, entry(i)) == 240 then slots[#slots + 1] = i end
    end
    table.sort(slots)
    for n, e in ipairs(ours_now) do if slots[n] then write(slots[n], e) end end
    return
  end

  -- On an animal buddy he must stay in front of it, and may need more pieces than the Kong had. Lower entries are drawn in front, so rather than use
  -- any unused entry (which may be behind the animal he rides), shift the later sprites along and keep all of
  -- ours together where his were.
  local list, here = {}, nil
  for i = 0, 127 do
    if i == free[1] then here = #list end
    local at, y = entry(i)
    if y ~= 240 then
      local high = memory.read_u8(dkc.wram.Global_OAMBuffer + 512 + i // 4) >> ((i % 4) * 2)
      list[#list + 1] = { memory.read_u8(at), y, memory.read_u8(at + 2), memory.read_u8(at + 3),
                          high & 1, (high >> 1) & 1 }
    end
  end
  here = here or #list
  for n, e in ipairs(ours_now) do table.insert(list, here + n, e) end
  for i = 0, 127 do
    if list[i + 1] then write(i, list[i + 1]) else memory.write_u8(entry(i) + 1, 240) end
  end
end

-- ---------------------------------------------------------------- the map screens
-- There the game draws small Kongs from one shared palette: the one in front from the first 32 tiles of
-- sprite memory, the one behind from the next 32. Each skin is shrunk to half size for them, with no extra
-- data, and given a sprite palette nothing else on the screen is using.
local MAP_PAL = 6
local MAP_SIGN = { 0x0444, 0x3a1f, 0x5f1f, 0x0111, 0x0198, 0x088a }     -- how that palette begins
local SPOT = { {}, {} }            -- front, back: where it stands, which way it was last seen moving

local function on_map()
  if dkc.in_level() then return false end
  for i, want in ipairs(MAP_SIGN) do
    local r, g, b = ppu.get_color(128 + MAP_PAL * 16 + i)
    if r | g << 5 | b << 10 ~= want then return false end
  end
  return true
end

-- A skin's picture at half size, cut into 16x16 pieces; x, y are measured from the point between its feet.
local function shrunk(skin, n)
  skin.small = skin.small or {}
  local d = skin.small[n]
  if d then return d end
  local pic, big = picture(skin, n), {}
  local parts = pic.parts
  for p = 1, #parts, 4 do
    local dx, dy, size, tile = parts[p], parts[p + 1], parts[p + 2], parts[p + 3]
    for cy = 0, size // 8 - 1 do
      for cx = 0, size // 8 - 1 do
        local words = pic.tiles[tile + cy * 16 + cx]
        if words then
          for row = 0, 7 do
            local low, high = words[row], words[row + 8]
            for col = 0, 7 do
              local bit = 7 - col
              local v = (low >> bit) & 1 | ((low >> (bit + 8)) & 1) << 1
                        | ((high >> bit) & 1) << 2 | ((high >> (bit + 8)) & 1) << 3
              if v ~= 0 then big[(dy + cy * 8 + row + 512) * 1024 + dx + cx * 8 + col + 512] = v end
            end
          end
        end
      end
    end
  end
  -- every 2x2 block with at least two pixels in it becomes its commonest colour
  local blocks = {}
  for at, v in pairs(big) do
    local x, y = at % 1024 - 512, at // 1024 - 512
    local key = (y // 2 + 512) * 1024 + x // 2 + 512
    local b = blocks[key]
    if not b then b = {}; blocks[key] = b end
    b[#b + 1] = v
  end
  local small, x1, x2, y1, y2 = {}, 999, -999, 999, -999
  for key, b in pairs(blocks) do
    if #b >= 2 then
      table.sort(b)
      local best, most, run = b[1], 0, 0
      for i = 1, #b do
        run = (i > 1 and b[i] == b[i - 1]) and run + 1 or 1
        if run > most then best, most = b[i], run end
      end
      local x, y = key % 1024 - 512, key // 1024 - 512
      small[key] = best
      x1, x2, y1, y2 = math.min(x1, x), math.max(x2, x), math.min(y1, y), math.max(y2, y)
    end
  end
  d = { parts = {}, tiles = {} }
  local count = 0
  for top = y2 - 15, y1 - 15, -16 do                  -- from the feet up
    for left = x1, x2, 16 do
      local tiles, used = {}, false
      for t = 0, 3 do
        local words = {}
        for w = 0, 15 do words[w] = 0 end
        for row = 0, 7 do
          for col = 0, 7 do
            local x, y = left + (t % 2) * 8 + col, top + (t // 2) * 8 + row
            local v = small[(y + 512) * 1024 + x + 512]
            if v then
              used = true
              local bit = 7 - col
              words[row] = words[row] | (v & 1) << bit | ((v >> 1) & 1) << (bit + 8)
              words[row + 8] = words[row + 8] | ((v >> 2) & 1) << bit | ((v >> 3) & 1) << (bit + 8)
            end
          end
        end
        tiles[t] = words
      end
      if used and count < 8 then                       -- 8 pieces fill one Kong's 32 tiles
        local at = count * 2
        d.tiles[at], d.tiles[at + 1], d.tiles[at + 16], d.tiles[at + 17] = tiles[0], tiles[1], tiles[2], tiles[3]
        local parts = d.parts
        parts[#parts + 1], parts[#parts + 2], parts[#parts + 3] = left, top, at
        count = count + 1
      end
    end
  end
  skin.small[n] = d
  return d
end

-- Take the game's own uploads for these tiles out of its queue, or they land on top of ours.
local function unqueue(base, room)
  local keep = 0
  for i = 0, 15 do
    local at = UPLOADS + i * 8
    if memory.read_u8(at + 6) < 0xC0 then break end
    local dest = memory.read_u16(at + 2)
    if dest < base * 16 or dest >= (base + room) * 16 then
      if keep ~= i then
        for w = 0, 6, 2 do memory.write_u16(UPLOADS + keep * 8 + w, memory.read_u16(at + w)) end
      end
      keep = keep + 1
    end
  end
  if keep < 16 and memory.read_u8(UPLOADS + keep * 8 + 6) >= 0xC0 then memory.write_u16(UPLOADS + keep * 8 + 6, 0) end
end

local function dress_map()
  local list, mine, used = {}, { {}, {} }, {}
  for i = 0, 127 do
    local at, y = entry(i)
    if y ~= 240 then
      local high = memory.read_u8(dkc.wram.Global_OAMBuffer + 512 + i // 4) >> ((i % 4) * 2)
      local e = { memory.read_u8(at), y, memory.read_u8(at + 2), memory.read_u8(at + 3),
                  high & 1, (high >> 1) & 1 }
      local pal, n = (e[4] >> 1) & 7, e[3] + (e[4] & 1) * 256
      local slot = n < 0x40 and n // 0x20 + 1
      local spot = slot and SPOT[slot]
      -- the game's entries for a Kong, or ours from last frame if it has not redrawn since
      if slot and (pal == MAP_PAL or pal == spot.pal) then
        e.slot, e.ours = slot, pal ~= MAP_PAL
        mine[slot][#mine[slot] + 1] = e
      else
        used[pal] = true
      end
      list[#list + 1] = e
    end
  end

  local lead = dkc.kong() == 2 and 2 or 1
  local drawn = {}                                     -- slot -> our entries
  for slot = 1, 2 do
    local spot, k = SPOT[slot], KONGS[slot == 1 and lead or 3 - lead]
    local skin = k.skins[k.current]
    if #mine[slot] == 0 then
      spot.x, spot.pal = nil, nil
    elseif skin then
      local x1, x2, y2, flip, priority, redrawn = 999, -999, -999, false, 0, false
      for _, e in ipairs(mine[slot]) do
        if not e.ours then
          local x, size = e[1] - e[5] * 256, e[6] == 1 and 16 or 8
          x1, x2, y2 = math.min(x1, x), math.max(x2, x + size), math.max(y2, e[2] + size)
          flip, priority, redrawn = (e[4] & 0x40) ~= 0, e[4] & 0x30, true
        end
      end
      if redrawn then
        local x, y = (x1 + x2) // 2, y2 - 1
        -- the game's little animation shifts its outline about: only follow real movement
        if not spot.x or math.abs(x - spot.x) > 6 or math.abs(y - spot.y) > 6 then
          if spot.x then spot.walking = 20 end
          spot.x, spot.y = x, y
        elseif (spot.walking or 0) > 0 then
          spot.x, spot.y = x, y
        end
        spot.flip, spot.priority = flip, priority
      end
      spot.walking = math.max(0, (spot.walking or 0) - 1)
      spot.clock = (spot.clock or 0) + 1
      if spot.pal and used[spot.pal] then spot.pal = nil end
      if not spot.pal then
        for _, p in ipairs({ 7, 5, 4, 3, 1, 0 }) do
          if not used[p] and p ~= SPOT[3 - slot].pal then spot.pal = p break end
        end
      end
      if spot.x and spot.pal then
        local anim = spot.walking > 0 and skin.anims.walk or skin.anims.idle
        local pic = shrunk(skin, anim[1] + spot.clock // (spot.walking > 0 and 5 or 8) % anim[2])
        local base = (slot - 1) * 0x20
        k.pending = { base, pic.tiles }
        unqueue(base, 0x20)
        put(spot.pal, skin.colours)
        local ours = {}
        for p = 1, #pic.parts, 3 do
          local dx, dy, tile = pic.parts[p], pic.parts[p + 1], base + pic.parts[p + 2]
          local x, y = spot.x + (spot.flip and -dx - 16 or dx), spot.y + dy
          if y > -16 and y < 224 and x > -16 and x < 256 then
            ours[#ours + 1] = { x & 0xFF, y & 0xFF, tile, spot.pal << 1 | spot.priority | (spot.flip and 0x40 or 0),
                                (x >> 8) & 1, 1 }
          end
        end
        drawn[slot] = ours
      end
    end
  end
  if not drawn[1] and not drawn[2] then return end

  local out, placed = {}, {}                           -- ours go where the game's were: same layering
  for _, e in ipairs(list) do
    local ours = e.slot and drawn[e.slot]
    if not ours then
      out[#out + 1] = e
    elseif not placed[e.slot] then
      placed[e.slot] = true
      for _, o in ipairs(ours) do out[#out + 1] = o end
    end
  end
  for i = 0, 127 do
    local e, at = out[i + 1], entry(i)
    if e then
      for w = 1, 4 do memory.write_u8(at + w - 1, e[w]) end
      set_high(i, e[5], e[6])
    else
      memory.write_u8(at + 1, 240)
    end
  end
end

hook_event(HOOK_UPDATE, function()
  if on_map() then
    dress_map()
    return
  end
  SPOT[1], SPOT[2] = {}, {}
  dress(KONGS[1])
  dress(KONGS[2])
end)
