# bc7enc (from bc7enc_rdo)

Host block-compression encoders for the vinyl sheet (`src/renderer/texture_encoding.cpp`):
`bc7enc.cpp`/`bc7enc.h` (BC7) and `rgbcx.cpp`/`rgbcx.h` with its tables (BC1-BC5; SBX uses
BC3 for the game's own DXT5 texture).

- Source: https://github.com/richgel999/bc7enc_rdo (Richard Geldreich, Jr.), the files as
  they are on its master branch, taken 2026-12-07. Unchanged.
- License: MIT or public domain (Unlicense), at your choice; see `LICENSE` (the repository's
  license file, copied whole: its notes on `bc7e.ispc` (Apache 2.0) and LodePNG are for files
  not copied here).
- Build: compile `bc7enc.cpp` and `rgbcx.cpp` with this folder on the include path (warnings
  off; they're third-party).
