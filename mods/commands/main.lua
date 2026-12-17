-- name: Comandos de consola
-- description: Añade /vidas, /bananas, /letras, /info y /enemigo a la consola de mods (tecla º).
-- author: DKC1Recomp
-- version: 1.1

local function number(arg, lo, hi)
  local n = tonumber(arg)
  if not n or n < lo or n > hi then return nil end
  return math.floor(n)
end

hook_chat_command("vidas", "<0-99>  cambia las vidas", function(arg)
  local n = number(arg, 0, 99)
  if not n then return false end
  dkc.set_lives(n)
  print("Vidas: " .. n)
  return true
end)

hook_chat_command("bananas", "<0-99>  cambia las bananas", function(arg)
  local n = number(arg, 0, 99)
  if not n then return false end
  dkc.set_bananas(n)
  print("Bananas: " .. n)
  return true
end)

hook_chat_command("letras", "da las letras K-O-N-G", function()
  dkc.set_kong_letters(15)
  print("K-O-N-G completo")
end)

hook_chat_command("info", "muestra nivel, zona y tiempo", function()
  local level = dkc.level()
  if level then
    local area = dkc.entrance_info()
    print(string.format("%s (%s), %.1f s dentro", dkc.level_name() or level,
      area and area.kind or "?", dkc.level_frames() / 60))
  else
    print("Fuera de un nivel")
  end
end)

-- Experimental: uses the game's own routine for placing level objects.
hook_chat_command("enemigo", "<nombre>  crea un enemigo delante (sin nombre: lista)", function(arg)
  if not arg or arg == "" then
    local names = {}
    for _, s in ipairs(dkc.spawnable()) do names[#names + 1] = s.name or string.format("$%02X", s.id) end
    print(table.concat(names, ", "))
    return true
  end
  local p = dkc.player()
  if not p then print("Fuera de un nivel") return true end
  local ahead = (p.flags & 0x4000) ~= 0 and -60 or 60
  local slot, err = dkc.spawn(arg, p.x + ahead, p.y)
  print(slot and ("Creado en el hueco " .. slot) or ("No se pudo: " .. err))
  return true
end)
