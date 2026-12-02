# ps5repl (vendored)

A PS5 payload that reads and writes the game's memory over TCP port 9890. Mission Replay
uses it for every read and write it makes on the console.

**Origin:** copied unchanged from [gta6-mnk-mod](https://github.com/PhialsBasement/gta6-mnk-mod)
(`ps5repl/`, commit `0cc08297aa35e441bb6b153a91c6b7518791e0a3`), by the same author, GPL-3.0.
Fix bugs there first, then copy the files here again.

**Credits:** the page-table write (`kmem.c`) and the debug-register code (`debug.c`) are
adapted from CheatRunner (GPL-3.0), as the files say.

## Build

Needs the [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), by default in
`~/.local/opt/ps5-payload-sdk` (set `PS5_PAYLOAD_SDK` for another place):

```sh
cd ps5repl && make
```

This makes `ps5repl.elf`. A built `ps5repl.elf` is also attached to gta6-mnk-mod's GitHub
releases; it is the same program.

## Commands Mission Replay uses

| Command | Use |
|---|---|
| `base` | the eboot's load address (must be 0x400000) |
| `read <addr> <len>` | reads, up to 0x1000 bytes |
| `write <addr> <hex>` | writes, up to 256 bytes, verified by reading back |
| `awrite <addr> <hex>` | rewrites with aligned 8-byte stores, up to 16 bytes, for code and fields the stub reads while it runs |

`help` on the console lists the rest.
