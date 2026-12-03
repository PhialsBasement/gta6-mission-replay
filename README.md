# gta6-mission-replay

An in-game menu for GTA VI on a jailbroken PS5 that offers finished story missions again. Pick a
mission, choose Replay, and its marker comes back on the map; walk in to play it again. Everything
runs on the console: one payload, no PC.

> **SAVE YOUR GAME FIRST: replaying a mission can break story progression.**
> The replay changes the story's own state, and saving keeps those changes. Use Restore (below) before
> you save if you want them gone, and keep a save from before you started.

The menu is drawn by the game itself, with the menu movie from
[Viper](https://github.com/viper-community/viper). Mission Replay talks to the game from a payload,
using the same kernel-memory approach as [gta6-mnk-mod](https://github.com/PhialsBasement/gta6-mnk-mod).

## Requirements

- **Game:** GTA VI, `PPSA38500`, version **01.002.001**. Other versions are refused: the payload checks
  the game's code before it writes anything.
- **PS5:** jailbroken, able to run ELF payloads built with the
  [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), for example through Payload Manager.
- **A controller** connected to the PS5 (or Remote Play with a virtual one).

## Install

1. **Start the game** and load your save.
2. **Send `mission-replay.elf`** to the PS5 with Payload Manager, the same way as any payload. With
   Payload Manager's upload port (8084):
   ```
   curl -X POST -H 'X-PLDMGR-Request: 1' -H 'Content-Type: application/octet-stream' \
        --data-binary @mission-replay.elf \
        'http://<ps5>:8084/manage:upload?filename=mission-replay.elf&mode=replace'
   ```
   Then launch it from Payload Manager. You can also send it before starting the game: it waits.
3. **Wait for the notification.** It says when it is waiting for the world, then
   **"Mission Replay ready: hold L3 + Square + Cross to open the menu."**
4. **Open the menu** and choose **Mission Replay**, then a mission, then **Replay**.
   The result page says **"Marker active: go to the marker"** (with the position) or names what is
   still blocking the mission.

The payload keeps running while you play. It stops when the game closes, when you choose
**Uninstall** in the menu, or when you send a newer copy (the old one hides the menu and lets go).
`/data/mission-replay/mission-replay.log` has the details if something goes wrong.

## Controls

| Action | Controller |
|---|---|
| Open / close the menu | **L3 + Square + Cross**, all held together |
| Move | D-pad Up / Down; L1 / R1 page |
| Select | Cross |
| Back (closes the menu from the first page) | Circle |

Hold the three buttons together; pressed one after another, the first reaches the game until the
third arrives.

## What works

- **One row per mission title** (103), not per story variant: a title with several variants replays the
  one you actually played. The confirm page warns when the mission is Jason only or Lucia only, and
  Replay checks before it changes anything.
- **Replay** enables the mission's content, switches on its story node (and the node its location is
  delegated to, for missions like The Cartel Heist), and clears the completed bits. When a contact's
  "unavailable" flag from your save blocks the mission, Replay clears that too.
- **Restore** on the result page undoes everything that replay changed. **Saving the game keeps the
  changes until you restore them.** The last result of each mission stays reachable while the payload
  runs, through "Last result" on its confirm page.
- **Not now:** when a mission is held back by something the menu can't change (time of day, a story
  flag, an unlock, another mission still active), it says so before changing anything.
- **Not supported yet:** 10 of the 103 titles have no engine node to re-offer.
- **On a typical save, most titles work.** How many depends on your progress and character.

## Uninstall

Choose **Uninstall** in the menu and confirm. It hides the panel, puts the game's own code back and
zeroes the payload's code and data. **Restart the game before sending the payload again:** the game
keeps the panel's objects until it restarts. Replay changes you didn't restore stay in the game.

## Build

Needs the [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) and Python 3.9+ (for the
generated data). With the SDK at `~/.local/opt/ps5-payload-sdk` (or `PS5_PAYLOAD_SDK` set):

```
make -C payload            # payload/build/mission-replay.elf
make -C payload test       # the unit tests, with the system compiler (clang or gcc)
```

The game-side stubs (`src/`) are built separately and committed as binaries; `src/build.sh --check`
rebuilds them and compares.

## Credits

- **Viper** for the menu movie (`data/viper-menu`, GPL-3.0):
  https://github.com/viper-community/viper
- **gta6-mnk-mod** for the PS5 payload plumbing (kernel memory, notifications, instance handling) this
  payload is modelled on: https://github.com/PhialsBasement/gta6-mnk-mod
- The menu movie's font is DejaVu Sans; see `data/viper-menu/DejaVu-LICENSE`.

Not affiliated with, endorsed by or sponsored by Rockstar Games or Take-Two Interactive. Use it only
with a game you own. Provided "as is", without warranty of any kind.

## License

GPL-3.0-or-later; see [LICENSE](LICENSE).
