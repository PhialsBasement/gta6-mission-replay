# The menu movie (from Viper)

`menu.gfx` is the menu movie of [Viper](https://github.com/viper-community/viper)
(`crates/viper/menu/`, commit `654e30f0e12e1e42eb1e1571907f42e30313535c`), used unchanged. The loader
stub loads it into the game, and the driver calls its `viper_set` and `viper_hide`.

- **License:** Viper is GPL-3.0-or-later (`LICENSE` here is its license text).
- **Source:** `Menu.hx` and `MenuBuild.hx` are the movie's source; `build.sh` and `swf2gfx.py`
  rebuild it (Haxe 4), all copied unchanged from the same commit. `build.sh` also writes a
  `menu.swf`, for previews only.
- **Font:** the movie embeds DejaVu Sans. Its license is `DejaVu-LICENSE`. The font files
  themselves are in Viper's repository; `build.sh` needs them (`DejaVuSans.ttf`,
  `DejaVuSans-Bold.ttf`) next to `Menu.hx` to rebuild.

`mission_replay/menu_model.py` is a Python port of Viper's menu state (`crates/viper/src/menu.rs`).
