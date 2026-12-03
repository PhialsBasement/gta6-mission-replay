# How it works

Three parts: the game's story state (what a replay changes), two small stubs inside the game (the
menu's screen, the controller and a call slot), and the payload on the console (all the logic).

Addresses in the code are static addresses of the eboot of v01.002.001, as a disassembler shows it
loaded at 0. In the running game, address = static + 0x400000.

## 1. The game's story state

### Mission records and their flags

Every story mission has a **story key** (a 32-bit hash, e.g. `cc9c15c2`) and a **record** in the
mission table (static 0xC359118, a hash table of 0xD0-byte records). The record holds a node, and the
node's flag word (record +0x18) is what the story's script natives test and change:

| Bit | Meaning |
|---|---|
| 0 | the node is on: the story may offer it |
| 2 | suppressed (the menu doesn't clear it: "Not supported yet") |
| 7 | **completed**: set when the mission is finished |
| 10 | hidden |

While bit 7 or bit 10 is set, the story flow doesn't place the mission's location, so no marker
appears.

### Content enable and the status entry

Most missions also have a 16-byte **content id**. The engine keeps an **enabled set** of content
(keyed by the id's 64-bit hash, `engine.id_hash`). A finished mission's content is usually no longer
in it.

An engine job walks the enabled content and **admits** each one: it evaluates the content's
conditions and, if they pass, creates a **status entry** for it (the status map, keyed by the same
hash). Only admitted content gets its location placed. The conditions the job evaluates include:

- **character:** the player must be Jason or Lucia (38 keys are Jason only, 25 Lucia only);
- **contact availability:** a contact's state byte (+0x12, "unavailable") must be 0. Loading a save
  can restore it as 1, which then holds back a replay;
- a contact cooldown, a story flag, an unlock, an in-game time window, or another mission still
  active.

`conditions.c` evaluates these the way the job does, so the menu can say "Not now: time" before it
changes anything.

### Locations and delegation

A mission's marker comes from a **location state** on a node (handle, hash, key). Two cases:

- **own location:** the mission's own node gets a location state whose key is the mission;
- **delegated:** a hub node (e.g. `e4458b5b`) holds the location, and the mission is in the hub's
  **redirect list**. The hub must be on (bit 0) too.

`missions.tsv` lists, per mission, whether it owns its location or which hubs delegate to it. 16 keys
have no node at all; the menu can't replay those.

### What Replay changes

Through five allow-listed script natives, called with the game's own handlers:

| Native | Handler | Does |
|---|---|---|
| `04a918b0(id, 1/0)` | 0x6DCC990 | puts the content in the enabled set, or takes it out |
| `03cd6c10(key, 1/0)` | 0x6B36AC0 | node bit 0 on or off |
| `03cce580(key, bit)` | 0x6B378F0 | clears bit 7 or 10, then re-queues the node in the story flow |
| `03cd8a00(key, bit)` | 0x6B36EA0 | sets bit 7 or 10 again (Restore of a clear) |
| `03cd4ac0(key, bit)` | 0x6B377C0 | reads one flag bit (read-only) |

and one direct byte write: a contact's "unavailable" byte, cleared when that is what holds the
mission back (and set again by Restore). The contact's state object is found by key each time and
must have the expected class and owner, and read the expected value, before the byte is written.

The order is: content on, nodes on, then the completed bits cleared last, so the re-queue finds the
rest in place. Each step is confirmed by reading the state again. Then the driver waits for the
marker: content enabled, a status entry, and the location state filled (own, or the hub's with the
mission in its redirect list).

## 2. The stubs

Two small position-independent programs (`src/`), written into the game's memory by the installer:
code into a free gap of padding after the game's code (static 0x8F6A7B0..0x8F6B000), data into
spare room after the game's writable data (static 0xE7C5500..0xE7C8000, the **RW slack**).

### The hook

`Pad_EmitInputEvents` (static 0x8B95A0) runs for every controller, every frame. Its first six bytes
are replaced by `jmp hook_tramp; nop`. The trampoline (`src/hook.asm`) calls `menu_frame(pad)` when
the mailbox's `entry` field holds its address (0 = skip), then runs the six displaced bytes and jumps
back. Both stubs share this trampoline byte for byte, so switching stubs never rewrites the hook.

### The loader (`src/loader/loader.c`)

Runs once, one step per frame, on the first connected controller, and records each step's result in
its mailbox:

| Step | Does |
|---|---|
| S0 | allocates a block for the movie |
| S1 | waits for the installer to copy `menu.gfx` into the block, then loads it through the game's Scaleform store |
| S2 | builds a movie view at the UI's size (3840x2160) |
| S3 | adds a UI scene `VIPR` with the view, on an overlay layer |
| S4 | waits for the movie's first frame |
| S5 | adds a movie component to the draw list, on top |
| S6 | calls `root.viper_set(...)` once, under the UI scene manager's lock |

A failure stops it with a code (`FAIL_*` in the source).

### The runtime stub (`src/runtime/runtime.c`)

Replaces the loader and keeps its view, scene and component. Once per frame, on the first connected
controller, it:

- copies the buttons and sticks into the mailbox, with a press counter per button and one for the
  open combo (L3 + Square + Cross all held);
- hides input from the game: everything while the driver holds the menu open, and the combo's three
  buttons whenever all three are held;
- runs one **UI request** (`viper_set`, `viper_hide`, set a number such as `root.y`, draw register or
  unregister), under the lock the game uses for it;
- runs one **call request**: `call_fn(call_args[0..5])`, only for an address inside the game's own
  code (static 0x1000..0x8F692DC).

### The mailbox

The runtime stub's data starts with its mailbox (`struct runtime_mailbox`, 0x890 bytes, in
`src/runtime/mailbox.h`). Each part is written by one side only:

| Part | Written by | Holds |
|---|---|---|
| 0x000..0x07F | stub | magic, `entry`, frame count, pad mask, sticks, press counters, the last request's and call's results |
| 0x080..0x0AF | installer | the loader's view, scene and component |
| 0x0B0..0x11F | payload | `open_until` (the lease), the request's sequence and kind, the call's sequence, function and arguments |
| 0x120..0x80F | payload | the strings for `viper_set` (title, counter, description, rows) |
| 0x810..0x88F | payload | the **native area**: a native call's context (args pointer, result pointer, count) and its argument slots |

Sequences and the lease are written last with one aligned 8-byte store, so the stub never sees half
of a request. **The lease:** input is hidden only while `open_until` is 1 to 300 frames ahead of the
game's frame counter; the payload renews it every poll while the menu is open. If the payload stops,
the controller comes back to the game within about two seconds.

**The call slot:** a script native's handler takes one argument, a context. The payload writes the
context into the native area (argument slots, a result slot preset to a sentinel), puts the handler's
address in `call_fn` and the context's address in `call_args[0]`, then bumps `call_seq`. The stub runs
it on the game's thread on the next frame and sets `call_done`. Only the five natives in
`natives.c` are ever called.

## 3. The payload (`payload/`)

| File | Job |
|---|---|
| `ps5/main.c` | waits for the game and gameplay, installs, then polls the mailbox at 20 Hz until the game closes, Uninstall, or a newer copy |
| `ps5/kmem.c`, `ps5/target.c`, `ps5/livecode.c` | game memory through the kernel: reads, writes, atomic qwords, code writes |
| `ps5/system.c` | the clock, `/data/mission-replay/mission-replay.log`, PS5 notifications |
| `core/install.c` | version check, detection, install, uninstall |
| `core/mailbox_io.c` | the mailbox reads and writes |
| `core/menu.c`, `core/pages.c`, `core/driver.c` | the menu's pages and selection (a port of Viper's `menu.rs`), the Mission Replay pages, and what each row does |
| `core/engine.c` | reads only: mission records, enabled set, status map, locations, redirect lists, the player's character, contacts |
| `core/conditions.c` | reads only: the admission conditions |
| `core/replay.c` | per-mission state, the variant choice, the steps a state needs, the marker check |
| `core/runs.c` | Replay and Restore as queues of small units |
| `core/natives.c` | the allow-list and the call slot |
| `core/contacts.c` | the contact byte write |
| `build/gen/` | the mission table and `menu.gfx` compiled in at build time |

Every pointer and size read from the game is checked before it is followed; a bad one stops the
replay with "bad engine data" and changes nothing more.

**Replay and Restore** run one unit per poll (a check, one native call and its re-read, one contact
write, or one marker read), so the menu keeps reading the controller while the game works. Back on
the progress page leaves at once: queued steps still finish, so nothing is left half done, and the
marker wait stops. Only one run at a time (there is one call slot).

**Cross** is both the combo's and the menu's select: the payload ignores menu input in the poll that
opened the menu and while L3 or Square is held.

## 4. Install, detection, uninstall

`payload/core/install.c` reads before it writes:

1. **Version:** the game's eboot must be loaded at 0x400000, and the bytes of the hook's function, the pad table
   loads and the five native handlers must equal v01.002.001's.
2. **Detection:** the hook site, the code gap and the mailbox's magic say what is there: nothing,
   the loader (and its step), the runtime stub (running, or paused with `entry` 0), something partly
   installed, or something that isn't ours. Only the first four are acted on.
3. **From nothing:** the game must already show a 3840x2160 UI view and have no `VIPR` scene. Then the
   loader's data, its code, and the hook last. The installer copies `menu.gfx` into the loader's block
   when the loader asks, and waits for it to finish.
4. **The switch:** `entry` = 0, wait, and confirm the loader's frame count stopped (if it still moves,
   `entry` goes back and nothing else is written). Then the runtime stub's data (with the loader's
   objects copied in) and its code after the trampoline, then `entry` = the runtime stub.
5. **Already installed:** nothing is written; the menu starts.

Uninstall: hide the panel, `entry` = 0, the stock bytes back at the hook site, then zeros over the
stubs' code and data, each only if it is ours. The loader's scene, view and component stay in the
game's memory until it restarts.
