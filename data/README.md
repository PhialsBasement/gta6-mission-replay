# Data

| File | What |
|---|---|
| `missions.tsv` | The story missions the menu lists: 132 keys, 103 titles |
| `viper-menu/` | The menu movie `menu.gfx` from Viper, with its source and licenses (see its README) |

## missions.tsv

One row per story key, tab-separated, in title order. A title with several keys (variants) has
several rows. The table was built once from the game's own story tables, read from the running game,
and is read-only data for the driver.

| Column | Use |
|---|---|
| `title` | the menu row |
| `key` | the mission's story key (8 hex digits): its record in the mission table |
| `contact`, `groups`, `scripts` | for reference only |
| `character` | `Jason` or `Lucia` when only that character may start it, else `either` or `-` |
| `content_id` | the mission's 16-byte content id (`-` when it has none); `id_hash` is its engine hash, checked at load |
| `location_nodes` | `KEY(own)` when the mission owns its location; else the node keys that delegate a location to it; `NOT_IN_ENGINE_TABLE` when the engine has no node for it (not supported) |
| `delegated_via`, `own_def_pos`, `own_locs` | for reference only |
| `start_pos` | the marker positions (`x,y,z;...`), shown on the result page |
| `live_*` | the state on the save the table was built from; the driver reads live state instead, except `live_completed`, which ranks variants when nothing live decides |
| `replay_steps` | the steps from that state, kept for the tests |
