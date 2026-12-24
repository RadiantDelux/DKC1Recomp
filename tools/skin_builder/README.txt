Builds the skin pack from 3D models (Python 3: numpy, scipy, pillow, trimesh, pycollada, and a C compiler).
  python build_pack.py --game <game folder> --models <folder with the model files> [--only id,id]
Characters are listed in roster.py, roster_diddy.py, roster_more.py, roster_19.py and roster_7.py (the newest eight and the PC robot).
Unusual model files are read by readers.py. The model files are not included.
After building, run  python tools/build_ghost_skins.py  so that online players see the skins.
