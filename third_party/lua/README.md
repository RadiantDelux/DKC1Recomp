# Lua 5.5.1

Library sources (`src/`, without the `lua` and `luac` programs) from the
official release `lua-5.5.1.tar.gz`, https://www.lua.org/ftp/, unmodified.

- sha256 of the archive:
  `1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce`
  (matches the checksum published on lua.org).
- License: MIT, see `LICENSE`.

Built as the static library `dkc1_lua` for the Lua mod system
(`docs/LUA_MODS.md`). Configure with `-DDKC1_USE_SYSTEM_LUA=ON` to link the
system Lua through pkg-config instead.
