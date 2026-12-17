-- name: Salto lunar
-- description: Mantén R para flotar hacia arriba. Solo para explorar.
-- author: DKC1Recomp
-- version: 1.0

local power = 3
hook_mod_menu_slider("Fuerza", 3, 1, 8, function(v) power = v end)

hook_event(HOOK_UPDATE, function()
  if not dkc.in_level() then return end
  if input.held() & BUTTON_R == 0 then return end
  local p = dkc.player()
  -- Actor Y grows upward, so a positive vertical speed lifts the Kong.
  if p then dkc.set_actor(p.slot, "vy", power * 0x100) end
end)
