#include "dkc1_game_font.h"

#include <string.h>

/* 96 ASCII glyphs (U+0020..U+007F), 8x8 2bpp SNES tiles: colour 1 is the
 * white fill and colour 2 the black outline. HiROM file offset of
 * $E9:D6DC in the headerless USA v1.0 ROM; the world map uploads them for
 * level names. */
enum { kFontRomOffset = 0x29D6DC, kFontGlyphs = 96, kFontBytes = kFontGlyphs * 16 };
static const uint32_t kFontFnv1a = 0xec73d6b6u;

/* kRom: the game's own glyph stored at the base character's code. */
enum { kNone, kAcute, kGrave, kCircumflex, kTilde, kDiaeresis, kRing, kTurn, kRom };

/* Latin-1 U+00A0..U+00FF as base ASCII character plus a mark. */
static const struct { char base; uint8_t mark; } kLatin1[96] = {
  {' ',0},{'!',kTurn},{'c',0},{'L',0},{'?',0},{'Y',0},{'|',0},{'S',0},
  {'"',0},{'C',0},{'a',0},{'<',0},{'-',0},{'-',0},{'#',kRom},{'-',0},
  {'o',0},{'+',0},{'2',0},{'3',0},{'\'',0},{'u',0},{'P',0},{'.',0},
  {',',0},{'1',0},{'o',0},{'>',0},{'?',0},{'?',0},{'?',0},{'?',kTurn},
  {'A',kGrave},{'A',kAcute},{'A',kCircumflex},{'A',kTilde},{'A',kDiaeresis},{'A',kRing},{'A',0},{'C',0},
  {'E',kGrave},{'E',kAcute},{'E',kCircumflex},{'E',kDiaeresis},{'I',kGrave},{'I',kAcute},{'I',kCircumflex},{'I',kDiaeresis},
  {'D',0},{'N',kTilde},{'O',kGrave},{'O',kAcute},{'O',kCircumflex},{'O',kTilde},{'O',kDiaeresis},{'*',kRom},
  {'O',0},{'U',kGrave},{'U',kAcute},{'U',kCircumflex},{'U',kDiaeresis},{'Y',kAcute},{'P',0},{'_',kRom},
  {'a',kGrave},{'a',kAcute},{'a',kCircumflex},{'a',kTilde},{'\\',kRom},{'a',kRing},{'a',0},{'`',kRom},
  {'e',kGrave},{'e',kAcute},{'e',kCircumflex},{'e',kDiaeresis},{'i',kGrave},{'i',kAcute},{'i',kCircumflex},{'i',kDiaeresis},
  {'d',0},{'n',kTilde},{'o',kGrave},{'o',kAcute},{'o',kCircumflex},{'o',kTilde},{']',kRom},{'/',0},
  {'o',0},{'u',kGrave},{'u',kAcute},{'u',kCircumflex},{'^',kRom},{'y',kAcute},{'p',0},{'y',kDiaeresis},
};

/* Two rows of fill pixels per mark, drawn centred over the letter. */
static const char *const kMarks[][2] = {
  [kAcute] = {"..##", ".##."},
  [kGrave] = {"##..", ".##."},
  [kCircumflex] = {".##.", "#..#"},
  [kTilde] = {".##.#", "#.##."},
  [kDiaeresis] = {"", "##.##"},
  [kRing] = {"###", "#.#"},
};

/* The game reuses some ASCII codes for other signs (# is (R), [ is TM,
 * \ ] ^ _ ` are a umlaut, o umlaut, u umlaut, sharp s, c cedilla, and
 * { | } ~ DEL hold black-filled shapes). These fill patterns, in the same
 * 2-pixel strokes, put the plain ASCII signs back; the outline is added
 * around them like the game's. '\' and '`' mirror '/' and the apostrophe,
 * and '#' is the game's black '#' (DEL) refilled. */
static const struct { char code; const char *rows[8]; } kAsciiFill[] = {
  {'[', {"", "..###...", "..##....", "..##....", "..##....", "..##....", "..###...", ""}},
  {']', {"", "...###..", "....##..", "....##..", "....##..", "....##..", "...###..", ""}},
  {'^', {"", "...##...", "..####..", ".##..##.", "", "", "", ""}},
  {'_', {"", "", "", "", "", "", ".######.", ""}},
  {'{', {"", "...###..", "...##...", "..##....", "..##....", "...##...", "...###..", ""}},
  {'}', {"", "..###...", "...##...", "....##..", "....##..", "...##...", "..###...", ""}},
  {'|', {"", "...##...", "...##...", "...##...", "...##...", "...##...", "...##...", ""}},
  {'~', {"", "", "", ".###.##.", ".##.###.", "", "", ""}},
};

static Dkc1GameGlyph s_glyphs[kDkc1GameFontLast - kDkc1GameFontFirst + 1];
static bool s_ready;

static Dkc1GameGlyph s_rom[96];  /* the 96 glyphs as the game has them */

static void Outline(Dkc1GameGlyph *g) {
  for (int r = 0; r < kDkc1GameFontCell; r++) {
    uint8_t around = (uint8_t)(g->fill[r] << 1 | g->fill[r] >> 1);
    if (r > 0) around |= g->fill[r - 1];
    if (r + 1 < kDkc1GameFontCell) around |= g->fill[r + 1];
    g->line[r] = (uint8_t)(around & ~g->fill[r]);
  }
}

static void Measure(Dkc1GameGlyph *g) {
  uint8_t ink = 0;
  for (int r = 0; r < kDkc1GameFontCell; r++) ink |= g->fill[r] | g->line[r];
  g->left = g->width = 0;
  if (!ink) return;
  int l = 0, r = 7;
  while (!(ink & (0x80 >> l))) l++;
  while (!(ink & (0x80 >> r))) r--;
  g->left = (uint8_t)l;
  g->width = (uint8_t)(r - l + 1);
}

static uint8_t Reverse(uint8_t b) {
  b = (uint8_t)((b & 0xf0) >> 4 | (b & 0x0f) << 4);
  b = (uint8_t)((b & 0xcc) >> 2 | (b & 0x33) << 2);
  return (uint8_t)((b & 0xaa) >> 1 | (b & 0x55) << 1);
}

static void AddMark(Dkc1GameGlyph *g, int mark) {
  if (mark == kTurn) { /* ¡ and ¿: the glyph turned half a circle */
    Dkc1GameGlyph t = *g;
    for (int r = 0; r < 8; r++) {
      g->fill[2 + r] = Reverse(t.fill[9 - r]);
      g->line[2 + r] = Reverse(t.line[9 - r]);
    }
    return;
  }
  /* Letters whose first glyph row is empty (lower case) take the mark one
   * row lower, so it sits right above them. */
  const int top = (g->fill[2] | g->line[2]) ? 0 : 1;
  const int centre = g->left * 2 + g->width; /* in half pixels */
  uint8_t add[kDkc1GameFontCell] = {0};
  for (int r = 0; r < 2; r++) {
    const char *row = kMarks[mark][r];
    const int n = (int)strlen(row);
    const int x0 = (centre - n + 1) / 2;
    for (int i = 0; i < n; i++)
      if (row[i] == '#' && x0 + i >= 0 && x0 + i < 8)
        add[top + r] |= (uint8_t)(0x80 >> (x0 + i));
  }
  for (int r = 0; r < kDkc1GameFontCell; r++) {
    uint8_t around = (uint8_t)(add[r] << 1 | add[r] >> 1);
    if (r > 0) around |= add[r - 1];
    if (r + 1 < kDkc1GameFontCell) around |= add[r + 1];
    g->fill[r] |= add[r];
    g->line[r] = (uint8_t)((g->line[r] | around) & ~g->fill[r]);
  }
}

bool Dkc1GameFontLoad(const uint8_t *rom, size_t rom_size) {
  s_ready = false;
  if (!rom || rom_size < kFontRomOffset + kFontBytes) return false;
  const uint8_t *src = rom + kFontRomOffset;
  uint32_t h = 0x811c9dc5u;
  for (int i = 0; i < kFontBytes; i++) h = (h ^ src[i]) * 0x01000193u;
  if (h != kFontFnv1a) return false;
  memset(s_glyphs, 0, sizeof s_glyphs);
  for (int c = 0; c < kFontGlyphs; c++) {
    Dkc1GameGlyph *g = &s_glyphs[c];
    for (int r = 0; r < 8; r++) {
      const uint8_t p0 = src[c * 16 + r * 2], p1 = src[c * 16 + r * 2 + 1];
      g->fill[2 + r] = (uint8_t)(p0 & ~p1);
      g->line[2 + r] = (uint8_t)(p1 & ~p0);
    }
    Measure(g);
  }
  memcpy(s_rom, s_glyphs, sizeof s_rom);
  for (size_t i = 0; i < sizeof kAsciiFill / sizeof kAsciiFill[0]; i++) {
    Dkc1GameGlyph *g = &s_glyphs[kAsciiFill[i].code - kDkc1GameFontFirst];
    memset(g, 0, sizeof *g);
    for (int r = 0; r < 8; r++)
      for (int x = 0; kAsciiFill[i].rows[r][x]; x++)
        if (kAsciiFill[i].rows[r][x] == '#') g->fill[2 + r] |= (uint8_t)(0x80 >> x);
    Outline(g);
    Measure(g);
  }
  {
    const Dkc1GameGlyph *slash = &s_rom['/' - kDkc1GameFontFirst];
    const Dkc1GameGlyph *quote = &s_rom['\'' - kDkc1GameFontFirst];
    const Dkc1GameGlyph *hash = &s_rom[0x7F - kDkc1GameFontFirst];
    Dkc1GameGlyph *back = &s_glyphs['\\' - kDkc1GameFontFirst];
    Dkc1GameGlyph *grave = &s_glyphs['`' - kDkc1GameFontFirst];
    Dkc1GameGlyph *sharp = &s_glyphs['#' - kDkc1GameFontFirst];
    for (int r = 0; r < kDkc1GameFontCell; r++) {
      back->fill[r] = Reverse(slash->fill[r]);
      back->line[r] = Reverse(slash->line[r]);
      grave->fill[r] = Reverse(quote->fill[r]);
      grave->line[r] = Reverse(quote->line[r]);
      sharp->fill[r] = (uint8_t)(hash->fill[r] | hash->line[r]);
    }
    Outline(sharp);
    Measure(back);
    Measure(grave);
    Measure(sharp);
    /* DEL: a blank. */
    memset(&s_glyphs[0x7F - kDkc1GameFontFirst], 0, sizeof(Dkc1GameGlyph));
  }
  for (int c = 0xA0; c <= 0xFF; c++) {
    Dkc1GameGlyph *g = &s_glyphs[c - kDkc1GameFontFirst];
    const char base = kLatin1[c - 0xA0].base;
    const int mark = kLatin1[c - 0xA0].mark;
    *g = mark == kRom ? s_rom[base - kDkc1GameFontFirst]
                      : s_glyphs[base - kDkc1GameFontFirst];
    if (mark != kNone && (base == 'i')) { /* dotless i under the mark */
      g->fill[2] = 0;
      g->line[2] = 0;
    }
    if (mark != kNone && mark != kRom) AddMark(g, mark);
    Measure(g);
  }
  /* U+0080..U+009F are control codes: show them as '?'. */
  for (int c = 0x80; c < 0xA0; c++)
    s_glyphs[c - kDkc1GameFontFirst] = s_glyphs['?' - kDkc1GameFontFirst];
  s_ready = true;
  return true;
}

bool Dkc1GameFontReady(void) { return s_ready; }

const Dkc1GameGlyph *Dkc1GameFontGlyph(int code_point) {
  if (code_point < kDkc1GameFontFirst || code_point > kDkc1GameFontLast)
    code_point = '?';
  return &s_glyphs[code_point - kDkc1GameFontFirst];
}
