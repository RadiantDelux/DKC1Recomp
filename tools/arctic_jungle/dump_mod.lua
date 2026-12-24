do local n=0; local last
hook_event(HOOK_UPDATE, function() if not dkc.in_level() then return end n=n+1
 if n==200 or n==260 then
  local t={} for i=0,255 do local r,g,b=ppu.get_color(i); t[#t+1]=("%d,%d,%d"):format(r,g,b) end print("CG"..n.." "..table.concat(t,";"))
  for r=0,63 do local q={} for i=0,511 do q[#q+1]=("%04x"):format(ppu.read_vram(r*512+i)&0xffff) end print("VR"..n.." "..r.." "..table.concat(q)) end
  for r=0,255 do local q={} for i=0,255 do q[#q+1]=("%04x"):format(memory.read_u16(0x7e0000+r*512+i*2)) end print("WR"..n.." "..r.." "..table.concat(q)) end
  for l=1,4 do local h,v=ppu.scroll(l); print("SC"..n.." "..l.." "..tostring(h).." "..tostring(v)) end
 end end) end
