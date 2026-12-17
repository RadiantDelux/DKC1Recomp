-- name: Infinite lives
-- description: Keeps the lives counter at the chosen value.
-- author: DKC1Recomp
-- version: 1.0

local lives = 25
hook_mod_menu_slider("Lives", 25, 1, 99, function(v) lives = v end)

hook_event(HOOK_UPDATE, function()
  if dkc.lives() < lives then dkc.set_lives(lives) end
end)
