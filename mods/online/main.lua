-- name: Online play
-- description: Play alongside up to 3 friends over the internet: their Kongs appear as ghosts in your level. Console: /host, /join, /say, /players, /name, /leave.
-- author: DKC1Recomp
-- version: 1.0

local saved = mod_storage_load("name")
if saved and saved ~= "" then net.set_name(saved) end

local function where(p)
  if not p.in_level then return "on the map" end
  return dkc.level_name(p.level) or string.format("level $%02X", p.level)
end

hook_chat_command("name", "<name>  your name for online play (15 characters)", function(arg)
  if not arg or arg == "" then print("Your name: " .. net.name()) return true end
  net.set_name(arg)
  mod_storage_save("name", net.name())
  print("Name set to " .. net.name() .. (net.status() == "off" and "" or " (used the next time you host or join)"))
  return true
end)

hook_chat_command("host", "[port]  starts a game others can join (UDP, default 27615)", function(arg)
  local port = tonumber(arg ~= "" and arg or nil) or 27615
  local ok, err = net.host(port)
  if ok then
    print("Hosting on UDP port " .. port .. ". Friends join with /join <your address>:" .. port)
    print("Over the internet, forward UDP port " .. port .. " on your router to this computer.")
  else
    print("Cannot host: " .. err)
  end
  return true
end)

hook_chat_command("join", "<address[:port]>  joins a friend's game", function(arg)
  if not arg or arg == "" then print("Usage: /join <address[:port]>") return true end
  local ok, err = net.join(arg)
  print(ok and ("Joining " .. arg .. "...") or ("Cannot join: " .. err))
  return true
end)

hook_chat_command("leave", "leaves the online game", function()
  if net.status() == "off" then print("You are not online") return true end
  net.leave()
  print("Left the online game")
  return true
end)

hook_chat_command("say", "<text>  sends a message to everyone", function(arg)
  if not arg or arg == "" then print("Usage: /say <text>") return true end
  if not net.say(arg) then print("You are not in an online game") end
  return true
end)

hook_chat_command("players", "lists who is playing and where", function()
  if net.status() == "off" then print("You are not online") return true end
  if net.status() == "connecting" then print("Still connecting...") return true end
  for _, p in ipairs(net.players()) do
    print(string.format("%d. %s%s - %s", p.id, p.name, p.me and " (you)" or "", where(p)))
  end
  return true
end)
