-- name: Estadísticas
-- description: Cuenta enemigos derrotados, muertes, monturas y fichas; total y por nivel.
-- author: DKC1Recomp
-- version: 1.0

local ANIMALS = {
  [ANIMAL_RAMBI] = "Rambi", [ANIMAL_EXPRESSO] = "Expresso",
  [ANIMAL_WINKY] = "Winky", [ANIMAL_ENGUARDE] = "Enguarde",
}

local level_kills, show = 0, true

local function add(key)
  local n = (mod_storage_load_number(key) or 0) + 1
  mod_storage_save(key, n)
  return n
end

hook_mod_menu_checkbox("Mostrar en pantalla", true, function(v) show = v end)

hook_event(HOOK_ON_LEVEL_INIT, function() level_kills = 0 end)

hook_event(HOOK_ON_ENEMY_DEFEATED, function(sprite)
  level_kills = level_kills + 1
  add("kills")
  add("kills_" .. (dkc.sprite_name(sprite) or sprite))
end)

hook_event(HOOK_ON_DEATH, function() add("deaths") end)
hook_event(HOOK_ON_LEVEL_COMPLETE, function() add("levels") end)
hook_event(HOOK_ON_CHECKPOINT, function() notify("Punto de control") end)

hook_event(HOOK_ON_ANIMAL_MOUNT, function(buddy)
  add("rides")
  notify("¡Montas a " .. (ANIMALS[buddy] or "un animal") .. "!")
end)

hook_event(HOOK_ON_ANIMAL_TOKEN, function(buddy, count)
  notify(string.format("Ficha de %s: %d/3", ANIMALS[buddy] or "?", count))
end)

hook_chat_command("stats", "muestra las estadísticas guardadas", function()
  print(string.format("Enemigos: %d  Muertes: %d  Niveles: %d  Monturas: %d",
    mod_storage_load_number("kills") or 0, mod_storage_load_number("deaths") or 0,
    mod_storage_load_number("levels") or 0, mod_storage_load_number("rides") or 0))
  for _, name in ipairs({"Gnawty", "Kritter", "Klaptrap", "Zinger", "Necky", "Klump"}) do
    local n = mod_storage_load_number("kills_" .. name)
    if n then print("  " .. name .. ": " .. n) end
  end
end)

hook_event(HOOK_ON_HUD_RENDER, function()
  if not show or not dkc.in_level() then return end
  local text = "Enemigos " .. level_kills
  local w, h = hud.measure(text)
  hud.rect(4, hud.height() - h - 10, w + 8, h + 6, hud.rgba(0, 0, 0, 150))
  hud.text(text, 8, hud.height() - h - 7, 0xffffff, 1, 0x000000)
end)
