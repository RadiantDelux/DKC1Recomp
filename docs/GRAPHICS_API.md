# Graphics API selector

Options > Graphics > **Graphics API (restart)** picks what draws the window.
The choice is saved (`GraphicsV1.graphics_api` in `linux.ini` or
`windows.ini`, by number) and applies at the next launch.
`DKC1_GRAPHICS_API=<name>` overrides it for one run.

| Choice | `DKC1_GRAPHICS_API` | Windows | Linux | macOS | Filters |
| --- | --- | --- | --- | --- | --- |
| Auto (default) | `auto` | OpenGL 3.3, else the SDL list below | same | Metal presenter | all where OpenGL 3.3 or Metal starts |
| OpenGL 3.3 | `opengl33` | yes | yes | - | all (CRT, Reconstruct, upscalers) |
| Direct3D 11 | `d3d11` | yes | - | - | nearest / bilinear |
| Direct3D 12 | `d3d12` | yes | - | - | nearest / bilinear |
| Direct3D 9 | `d3d9` | yes | - | - | nearest / bilinear |
| OpenGL 2.1 | `opengl` | yes | yes | yes | nearest / bilinear |
| OpenGL ES 2 | `gles2` | - (needs ANGLE) | yes | - | nearest / bilinear |
| Metal | `metal` | - | - | yes | nearest / bilinear |
| Software | `software` | yes | yes | yes | nearest / bilinear |

Only what this machine's SDL build has is listed in the menu.

- OpenGL 3.3 is the host's own presenter (`runner/windows_graphics.c`) and
  draws every filter. The other choices are SDL 2's renderers
  (`SDL_HINT_RENDER_DRIVER`); like the old fallback, they have no CRT or
  Reconstruct pass, and those settings fall back to Flat and Nearest.
- Direct3D 9 and OpenGL 2.1 are for old graphics cards (Direct3D 9 runs on
  Windows XP-era GPUs). Software draws with the CPU and runs anywhere.
- Vulkan is not offered: SDL 2 has no Vulkan renderer.

**Fallback.** Nothing fails because of the choice:

1. Auto, or OpenGL 3.3, tries the OpenGL 3.3 presenter first. Before, on
   Windows, a machine without OpenGL 3.3 could not open the game at all.
2. Without it, or with an SDL choice that does not start, the host tries
   the others, newest first: Direct3D 11, Direct3D 9 and OpenGL 2.1 on
   Windows; OpenGL 2.1 and OpenGL ES 2 on Linux; Metal and OpenGL 2.1 on
   macOS. Then SDL's own choice, then Software.
3. SDL 2 itself also tries its other renderers when the asked one fails.
   The log says so: `[video] Direct3D 11 could not start here; fell back`.
4. A choice this machine does not have (a Windows API on Linux) runs as
   Auto.

The log always names what was used: `[video] graphics API: <name>`.

## Checks (2026-12-23)

- Linux (Mesa 26.3.3): `auto` and `opengl33` start the OpenGL 3.3
  presenter, `opengl`, `gles2` and `software` start their SDL renderer, and
  `d3d11` runs as Auto. After 600 frames the save state is the same with
  every choice.
- Windows build under Wine (hidden window, SDL's `windows` video driver):
  `auto` and `opengl33` start OpenGL 3.3; `d3d9`, `opengl` and `software`
  start theirs. `d3d11` and `d3d12` do not start under Wine without DXVK or
  VKD3D and fall back to Direct3D 9. All of them complete the 600-frame
  smoke test.
- Menu: choosing OpenGL 2.1 on the Graphics page writes
  `GraphicsV1.graphics_api=5`, and the next launch uses OpenGL 2.1.

Not checked: Direct3D 11 and 12 on real Windows, any API on real old
hardware, and macOS (not built here).
