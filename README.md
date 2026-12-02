# gta6-mission-replay

An in-game menu for GTA VI on a jailbroken PS5 that offers finished story missions again. Pick a
mission, choose Replay, and its marker comes back on the map; walk in to play it again.

> **SAVE YOUR GAME FIRST: replaying a mission can break story progression.**
> The replay changes the story's own state. Saving keeps those changes. Use Restore (below) before
> you save if you want them gone, and keep a save from before you started.

The menu is drawn by the game itself, with the menu movie from
[Viper](https://github.com/viper-community/viper). All of the menu's logic runs on your PC and talks
to the game through the ps5repl payload.

## Requirements

- **Game:** GTA VI, PPSA38500, version **01.002.001**. Other versions are refused: the installer
  checks the game's code before it writes anything.
- **PS5:** jailbroken, able to run ELF payloads built with the
  [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), for example through Payload Manager.
- **PC:** Python 3.9 or newer, on the same network as the PS5. Nothing else is needed to play.
- **A controller** connected to the PS5 (or Remote Play with a virtual one): the game-side code runs
  on the game's controller updates.

## Install

1. **Get the ps5repl payload.** Download `ps5repl.elf` from the latest
   [gta6-mnk-mod release](https://github.com/PhialsBasement/gta6-mnk-mod/releases), or build it from
   `ps5repl/` here (see `ps5repl/README.md`). If you already run gta6-mnk-mod, you already have it.
2. **Start the game** and load your save. Wait until you are in the world.
3. **Send the payload** to the PS5. With Payload Manager (port 8084):
   ```
   curl -X POST -H 'X-PLDMGR-Request: 1' -H 'Content-Type: application/octet-stream' \
        --data-binary @ps5repl.elf \
        'http://<ps5>:8084/manage:upload?filename=ps5repl.elf&mode=replace'
   ```
   Then launch it from Payload Manager. A new instance replaces a running one.
4. **Run Mission Replay** on the PC, from this folder:
   ```
   export PS5_HOST=<ps5 ip>
   ./mission-replay
   ```
   (or `python3 -m mission_replay`, or `--host <ps5 ip>` instead of the variable).

It checks the game version, installs the game-side code, puts the menu in place, and then waits for
you to open the menu. It prints each step. Leave it running while you play; **Ctrl-C** hides the menu
and gives the controller back to the game. Running it again later finds what is already installed and
starts the menu without writing anything.

`./mission-replay check` shows, without writing anything, what is installed and what the install would
do.

## Controls

| Action | Controller | gta6-mnk-mod keyboard (on foot) |
|---|---|---|
| Open / close the menu | **L3 + Square + Cross**, held together | **Left Shift + T + Space** |
| Move | D-pad Up / Down; L1 / R1 page | Arrow keys; Tab / Q page |
| Select | Cross | Space or Enter |
| Back (closes the menu from the first page) | Circle | Backspace or H |

While the menu is open the game gets no input. Press the three buttons together: the first one down
reaches the game for a frame or two before the menu takes over.

## What it does

The menu lists the 103 story mission titles. Choosing one shows its Replay page; Replay then:

1. checks that you are playing the right character, and that nothing the menu can't fix is blocking
   the mission. If something is, it says so and changes nothing;
2. switches the mission back on in the story's state, step by step, checking each step;
3. waits up to 8 seconds for the game to show the marker, and tells you where it is.

The result page lists what was changed and offers **Restore**.

### What works

- **89 of the 103 titles** are expected to work (checked on the author's save with `tools/table.py`;
  4 more were already on offer there). "Expected to work" means every check the menu can read passes.
  A few were started from the returned marker in testing; not every one was played through.
- **Character-specific missions:** 38 of the 132 story keys are Jason only and 25 Lucia only. The
  Replay row says "Jason only" or "Lucia only"; switch to that character first. Otherwise Replay
  refuses and changes nothing.
- **"Not now: …":** something the game itself checks blocks the mission right now, and the menu won't
  change it. Examples: a time window ("Not now: time": only 17:00 to 10:00 in game; wait or sleep), a
  story flag, an unlock, another mission still active, a contact on cooldown. Nothing was changed.
- **"Not supported yet":** 10 titles have no story node the menu can switch back on (for example
  Prologue). They are listed but can't be replayed.
- **Missions with several variants:** the menu picks the one you completed on this save, and says so.

## Restore

After a replay, its result page has a **Restore** row. It undoes the replay's changes in reverse
order and checks each one. Leaving the menu keeps the result: open the mission again and choose
"Last result" to reach Restore.

The results are kept only while `mission-replay` runs. When you quit with changes not restored, it
prints them with the command that undoes each one by hand, for example
`./mission-replay call 03cd8a00 cc9c15c2 7` (run it while the menu is not running). A contact made
available by a replay can only be set back by Restore.

**Uninstall:** quit the menu (Ctrl-C), then `./mission-replay uninstall`. It hides the menu, removes the
game-side code and puts the game's own code back. The menu's screen objects stay in the game's memory
until the game restarts, so restart the game before installing again. Uninstall does not undo
replays: Restore them first.

## Known limitations

- Only v01.002.001 of the game.
- Restore is only available while the same `mission-replay` run is going.
- What finishing a mission a second time does to the rest of the story is not known. This is why the
  save warning matters.
- A few missions have conditions the menu doesn't decode yet (an area check, a position check). Then
  the marker may not come; the result says which check is still closed.
- The menu panel's position is fixed (`--x`, `--y` move it).

## Works with gta6-mnk-mod

Both use the same ps5repl payload, so one running copy serves both. Mission Replay's game-side code
uses its own free space and doesn't touch gta6-mnk-mod's patches.

## For developers

- `docs/HOW_IT_WORKS.md`: the game mechanism, the stubs, the mailbox and the driver.
- `src/`: the two game-side stubs (C and assembly). `src/build.sh` rebuilds `src/bin/`, and
  `src/build.sh --check` confirms the committed binaries match the source (needs clang, nasm, lld).
- `tests/run_all.py`: every offline test suite. `pip install -r tests/requirements.txt` (unicorn,
  capstone) for the stub suites; `--eboot` with your own eboot.bin runs the native handlers too.
- `tools/table.py`, `tools/survey.py`: read-only reports from the live game.
- `data/`: the mission table and the menu movie.

## Credits

- **Viper** ([viper-community/viper](https://github.com/viper-community/viper), GPL-3.0-or-later):
  the menu movie (`data/viper-menu/menu.gfx`, with its source) and the menu logic that
  `mission_replay/menu_model.py` ports.
- **DejaVu fonts:** the menu movie embeds DejaVu Sans (`data/viper-menu/DejaVu-LICENSE`).
- **ps5repl** from [gta6-mnk-mod](https://github.com/PhialsBasement/gta6-mnk-mod) (GPL-3.0); its
  page-table write is adapted from CheatRunner (GPL-3.0).

## License

GPL-3.0 (see `LICENSE`).
