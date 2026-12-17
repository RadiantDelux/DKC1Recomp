-- name: Cronómetro de nivel
-- description: Mide cuánto tardas en cada nivel y guarda tu mejor tiempo.
-- author: DKC1Recomp
-- version: 1.2

local clock = hud.load_image("clock.png")
local level, frames, running, best = nil, 0, false, nil
-- Records only count from the start of a level, not from a checkpoint barrel.
local from_start = false

local function fmt(f)
  local s = f / 60
  return string.format("%d:%05.2f", math.floor(s / 60), s % 60)
end

local function key(l) return "best_" .. l end

hook_event(HOOK_ON_LEVEL_INIT, function(l, start)
  level, frames, running = l, 0, true
  from_start = start == "main"
  best = mod_storage_load_number(key(l))
end)

-- Only reaching the goal counts. Bonus rooms belong to the same level, so
-- the clock keeps running through them.
hook_event(HOOK_ON_LEVEL_COMPLETE, function(l)
  if not running then return end
  running = false
  local name = dkc.level_name(l) or ("nivel " .. l)
  if not from_start then
    notify(name .. ": " .. fmt(frames) .. " (desde el barril, sin récord)")
  elseif not best or frames < best then
    best = frames
    mod_storage_save(key(l), frames)
    notify(name .. ": ¡nuevo récord! " .. fmt(frames))
  else
    notify(name .. ": " .. fmt(frames) .. "  (récord " .. fmt(best) .. ")")
  end
end)

hook_event(HOOK_ON_DEATH, function() running = false end)
hook_event(HOOK_ON_LEVEL_EXIT, function() running = false end)
-- Quick saves keep the clock: save its state and pick it up on load.
hook_event(HOOK_ON_STATE_SAVE, function()
  if not level then return nil end
  return string.format("%d %d %d %d", level, frames, running and 1 or 0,
    from_start and 1 or 0)
end)

hook_event(HOOK_ON_STATE_LOAD, function(data)
  local l, f, r, s = (data or ""):match("^(%d+) (%d+) (%d) (%d)$")
  if l and dkc.level() == tonumber(l) then
    level, frames = tonumber(l), tonumber(f)
    running, from_start = r == "1", s == "1"
    best = mod_storage_load_number(key(level))
  else
    running = false
  end
end)

hook_event(HOOK_UPDATE, function()
  if running then frames = frames + 1 end
end)

hook_mod_menu_button("Borrar récord de este nivel", function()
  if level then
    mod_storage_remove(key(level))
    best = nil
    notify("Récord borrado")
  end
end)

hook_event(HOOK_ON_HUD_RENDER, function()
  if not level or not dkc.in_level() then return end
  local text = fmt(frames)
  if best then text = text .. "\nMejor " .. fmt(best) end
  local w, h = hud.measure(text)
  local x = hud.width() - w - 22
  hud.rect(x - 4, 4, w + 24, h + 6, hud.rgba(0, 0, 0, 150))
  hud.image(clock, x, 6)
  hud.text(text, x + 16, 7, running and 0xffffff or 0x80ff80, 1, 0x000000)
end)
