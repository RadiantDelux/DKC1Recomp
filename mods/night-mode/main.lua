-- name: Night mode
-- description: Darkens the game palette and tints it blue. Example of ppu.set_color.
-- author: DKC1Recomp
-- version: 1.0

local strength = 50          -- percent
local written = {}           -- last colour we wrote to each CGRAM entry
local base = {}              -- the game's own colour behind it

hook_mod_menu_slider("Strength", 50, 0, 100, function(v)
  strength = v
  written = {}               -- re-tint everything with the new strength
end)

local function tint(r, g, b)
  local k = strength / 100
  local dark = 1 - 0.55 * k
  r = math.floor(r * dark * (1 - 0.35 * k))
  g = math.floor(g * dark * (1 - 0.15 * k))
  b = math.floor(math.min(31, b * dark + 4 * k))
  return r, g, b
end

hook_event(HOOK_UPDATE, function()
  for i = 0, 255 do
    local r, g, b = ppu.get_color(i)
    local packed = r | g << 5 | b << 10
    -- The game uploads palettes only now and then; a colour that differs
    -- from what we wrote is a fresh game colour, so tint from it.
    if written[i] ~= packed then base[i] = packed end
    local br, bg, bb = base[i] & 31, (base[i] >> 5) & 31, (base[i] >> 10) & 31
    local tr, tg, tb = tint(br, bg, bb)
    ppu.set_color(i, tr, tg, tb)
    written[i] = tr | tg << 5 | tb << 10
  end
end)

hook_event(HOOK_ON_STATE_LOAD, function() written = {} end)
