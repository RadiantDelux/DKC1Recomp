-- name: Mi mod
-- description: Describe aquí lo que hace tu mod.
-- author: Tu nombre
-- version: 1.0
--
-- Copia esta carpeta a la carpeta de mods con otro nombre (sin "_" delante),
-- edita este archivo y pulsa F5 en el juego para recargar. Referencia de la
-- API completa: docs/LUA_MODS.md.

hook_event(HOOK_ON_LEVEL_INIT, function(level)
  print("Nivel empezado", level)
end)

hook_event(HOOK_ON_HUD_RENDER, function()
  hud.text("¡Hola!", 8, 8, 0xffffff, 1, 0x000000)
end)
