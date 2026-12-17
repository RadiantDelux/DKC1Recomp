-- name: My mod
-- description: Describe what your mod does here.
-- author: Your name
-- version: 1.0
--
-- Copy this folder into the mods folder under another name (without the
-- leading "_"), edit this file and press F5 in the game to reload. Full API
-- reference: docs/LUA_MODS.md.

hook_event(HOOK_ON_LEVEL_INIT, function(level)
  print("Level started", level)
end)

hook_event(HOOK_ON_HUD_RENDER, function()
  hud.text("Hello!", 8, 8, 0xffffff, 1, 0x000000)
end)
