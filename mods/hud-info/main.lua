-- name: Info en pantalla
-- description: Muestra plátanos, vidas, letras KONG y nivel en una esquina. Tiene opciones.
-- author: DKC1Recomp
-- version: 1.0

local show_position = false
local scale = 1
local opacity = 160

hook_mod_menu_checkbox("Mostrar posición del Kong", false, function(v) show_position = v end)
hook_mod_menu_slider("Tamaño del texto", 1, 1, 2, function(v) scale = v end)
hook_mod_menu_slider("Opacidad del fondo", 160, 0, 255, function(v) opacity = v end)

local function letters_text(mask)
  local out = ""
  for i, c in ipairs({"K", "O", "N", "G"}) do
    out = out .. ((mask & (1 << (i - 1))) ~= 0 and c or "·")
  end
  return out
end

hook_event(HOOK_ON_HUD_RENDER, function()
  if not dkc.in_level() then return end
  local lines = {
    string.format("Plátanos %3d", dkc.bananas()),
    string.format("Vidas    %3d", dkc.lives()),
    "KONG     " .. letters_text(dkc.kong_letters()),
    string.format("Nivel   $%02X", dkc.level() & 0xff),
  }
  if show_position then
    local p = dkc.player()
    if p then lines[#lines + 1] = string.format("X %d  Y %d", p.x, p.y) end
  end
  local text = table.concat(lines, "\n")
  local w, h = hud.measure(text, scale)
  local x, y = 4, hud.height() - h - 8
  hud.rect(x, y, w + 8, h + 6, hud.rgba(0, 0, 0, opacity))
  hud.text(text, x + 4, y + 3, 0xffe080, scale, 0x000000)
end)
