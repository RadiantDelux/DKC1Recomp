-- name: Console commands
-- description: Adds /lives, /bananas, /letters, /info, /enemy and /warp to the mods console (the key left of 1).
-- author: DKC1Recomp
-- version: 1.3

local function number(arg, lo, hi)
  local n = tonumber(arg)
  if not n or n < lo or n > hi then return nil end
  return math.floor(n)
end

hook_chat_command("lives", "<0-99>  sets the lives", function(arg)
  local n = number(arg, 0, 99)
  if not n then return false end
  dkc.set_lives(n)
  print("Lives: " .. n)
  return true
end)

hook_chat_command("bananas", "<0-99>  sets the bananas", function(arg)
  local n = number(arg, 0, 99)
  if not n then return false end
  dkc.set_bananas(n)
  print("Bananas: " .. n)
  return true
end)

hook_chat_command("letters", "gives the K-O-N-G letters", function()
  dkc.set_kong_letters(15)
  print("K-O-N-G complete")
end)

hook_chat_command("info", "shows level, area and time", function()
  local level = dkc.level()
  if level then
    local area = dkc.entrance_info()
    print(string.format("%s (%s), %.1f s in", dkc.level_name() or level,
      area and area.kind or "?", dkc.level_frames() / 60))
  else
    print("Not in a level")
  end
end)

-- Experimental: uses the game's own routine for placing level objects.
hook_chat_command("enemy", "<name>  spawns an enemy ahead (no name: list)", function(arg)
  if not arg or arg == "" then
    local names = {}
    for _, s in ipairs(dkc.spawnable()) do names[#names + 1] = s.name or string.format("$%02X", s.id) end
    print(table.concat(names, ", "))
    return true
  end
  local p = dkc.player()
  if not p then print("Not in a level") return true end
  local ahead = (p.flags & 0x4000) ~= 0 and -60 or 60
  local slot, err = dkc.spawn(arg, p.x + ahead, p.y)
  print(slot and ("Spawned in slot " .. slot) or ("Could not spawn: " .. err))
  return true
end)

hook_chat_command("warp", "<level>  the next level you enter from the map loads this one instead", function(arg)
  if not arg or arg == "" then
    local names = {}
    for _, l in ipairs(dkc.levels()) do names[#names + 1] = l.name end
    print(table.concat(names, ", "))
    return true
  end
  local wanted = arg:lower()
  local id = tonumber(arg)
  if not id then
    for _, l in ipairs(dkc.levels()) do
      if l.name:lower():find(wanted, 1, true) then id = l.id break end
    end
  end
  if not id then print("No level matches '" .. arg .. "'") return true end
  local ok, err = dkc.warp_next(id)
  print(ok and ("Next level from the map: " .. (dkc.level_name(id) or id)) or ("Cannot warp: " .. err))
  return true
end)
