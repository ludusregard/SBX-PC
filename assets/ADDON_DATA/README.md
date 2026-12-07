# Addon data

New content loaded beside the base game. Replacements for the game's own
files go in `assets/PATCH_DATA/`.

- `ADDON.xml`: the master TOC. It names the languages and font scripts
  and their folders (`docs/modding-plan.md`, "Languages").
- `LANGUAGE/<code>/`: a language's files (text tables and menu screens by
  archive id, its TOC and texture redraws); `LANGUAGE/FONTS/`: the fonts
  (`docs/game_data.md`, "SDF fonts").
- `CUSTOM_MUSIC/`: your own music in the place of the game's (see
  `CUSTOM_MUSIC/CUSTOM_MUSIC_README.md`).
- `LANGUAGE/<code>/MOVIE/`: a language's cutscenes. A movie named as one of
  the game's (`OPENING`, `STAGE1_OPENING`, `ENDING`...) plays in its place;
  only the name counts, not the extension or codec (MP4 with HEVC or H.264,
  or WMV). `INTRO` is the intro movie (`--intro_movie`; `docs/menus.md`,
  "Boot, title and the intro movie"). Which language's play:
  `--movie_language` (F4, Game/Language), else `--language`.
- The addon loader for new cars and other content isn't built yet
  (`docs/modding-plan.md`).
