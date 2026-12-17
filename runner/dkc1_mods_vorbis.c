/* stb_vorbis implementation for the Lua mod audio API, kept in its own
 * translation unit: its single-letter macros (L, C, R) clash with Lua. */
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "stb_vorbis.c"
