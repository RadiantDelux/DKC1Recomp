# Touch controls art

`snes_phone_portrait_purple.png` is the US (purple) SNES portrait overlay
from stunrelay's [PocketArch](https://github.com/stunrelay/PocketArch),
`Touch Overlays/Phone (18x37, 211x108)/SNES/`, unmodified
(1080x2220, SHA-256
`ddffb76cfa9070dd777fcd18c8c91664b51565270fc4f0890672bb1123d888c6`). It is MIT-licensed; see `LICENSE` here.

`tools/build_touch_art.py` cuts the cross, the face-button well, L, R,
SELECT, START and MENU out of it. It keys out the grey pad body, keeps the
soft shadows as translucent black, whitens the small buttons' labels for dark
backgrounds and finds the four face buttons. It writes
`runner/dkc1_touch_art_data.h` (PNG bytes) and
`runner/dkc1_touch_art_layout.h` (sizes and face-button circles):

```bash
python3 -I tools/build_touch_art.py runner/dkc1_touch_art_data.h runner/dkc1_touch_art_layout.h
```

Pass `--dump DIR` to also write the cut pieces as PNG files.
