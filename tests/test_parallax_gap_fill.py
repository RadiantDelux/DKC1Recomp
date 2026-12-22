"""The parallax table gap fill (Dkc1FillParallaxGaps, docs/WIDESCREEN.md).

Misty Mine's fog was striped in 16:9 because the table left out every other
4-line band of it. These tests pin the runtime wiring and, with a model of
the same rule over the generated table, which scenes the fill changes.
"""
import re
import unittest
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GAME = (ROOT / "runner" / "dkc1_game.c").read_text(encoding="utf-8")
TABLE = (ROOT / "runner" / "dkc1_parallax_table.h").read_text(encoding="utf-8")
LINES = 225
GAP, EDGE = 8, 4
MISTY_MINE = (0x0003, 0x806800A0CC05CCDB, 0, 1)


def table_lines():
    rows = re.findall(r"\{(0x[0-9a-f]+), (0x[0-9a-f]+)ull, (-?\d+), (\d+), "
                      r"(\d+), (\d+), (-?\d+)\}", TABLE)
    per = defaultdict(dict)
    for level, source, terrain, layer, first, last, ratio in rows:
        key = (int(level, 16), int(source, 16), int(terrain), int(layer))
        for line in range(int(first), min(int(last), LINES - 1) + 1):
            per[key][line] = int(ratio)
    return per


def fill(lines):
    """The rule of Dkc1FillParallaxGaps, in sixteenths."""
    known = sorted(lines)
    out = {}
    for line in range(LINES):
        if line in lines:
            continue
        up = max((k for k in known if k < line), default=None)
        down = min((k for k in known if k > line), default=None)
        if up is not None and down is not None:
            if line - up > GAP or down - line > GAP:
                continue
            if abs(lines[up] - lines[down]) > 1:
                continue
            out[line] = lines[up] if line - up <= down - line else lines[down]
        elif up is not None and line - up <= EDGE:
            out[line] = lines[up]
        elif down is not None and down - line <= EDGE:
            out[line] = lines[down]
    return out


class ParallaxGapFillTests(unittest.TestCase):
    def test_runs_when_a_scene_table_loads_and_can_be_turned_off(self):
        enter = GAME[GAME.index("static void Dkc1ParallaxEnterScene(int terrain) {"):]
        enter = enter[:enter.index("\n}\n")]
        self.assertTrue(enter.rstrip().endswith("Dkc1FillParallaxGaps();"))
        gaps = GAME[GAME.index("static void Dkc1FillParallaxGaps(void) {"):]
        gaps = gaps[:gaps.index("\n}\n")]
        self.assertIn("enum { kGap = 8, kEdgeGap = 4 };", gaps)
        self.assertIn('getenv("DKC1_PARALLAX_GAP_FILL")', gaps)
        self.assertIn("fabsf(a - b) > 1.0f / 16.0f + 1e-4f", gaps)

    def test_only_misty_mine_fog_has_gaps_to_fill(self):
        filled = {key: fill(lines) for key, lines in table_lines().items()}
        changed = {key for key, out in filled.items() if out}
        self.assertEqual(changed, {MISTY_MINE})
        self.assertEqual(len(filled[MISTY_MINE]), 113)

    def test_misty_mine_fog_gets_one_ratio_on_every_line(self):
        lines = table_lines()[MISTY_MINE]
        whole = {**lines, **fill(lines)}
        self.assertEqual(sorted(whole), list(range(LINES)))
        self.assertLessEqual(set(whole.values()), {23, 24})

    def test_bands_with_different_depths_are_not_joined(self):
        # Jungle Hijinxs' BG3 has real depth bands (2, 3, 4, 5 sixteenths).
        lines = {line: 2 for line in range(0, 73)}
        lines.update({line: 5 for line in range(81, 225)})
        self.assertEqual(fill(lines), {})


if __name__ == "__main__":
    unittest.main()
