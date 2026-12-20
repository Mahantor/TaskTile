# Tools

Asset generators for TaskTile. Both scripts are deterministic and their outputs are checked in,
so a normal build never needs Python.

| Script | Output |
| --- | --- |
| `make_icon.py` | `resources/tasktile.ico` and `docs/images/icon-*.png` |
| `prepare_fonts.py` | `resources/fonts/*.ttf` from the MiSans WOFF2 sources |

`prepare_fonts.py` needs `pip install fonttools brotli`.

My interactive probe and capture scripts live outside this repository; they are not part of the
product or the build.
