/* Where things are in GTA VI v01.002.001. Static addresses as the disassembler shows the eboot loaded
 * at 0; in the running game, address = static + BASE. */
#ifndef ADDRESSES_H
#define ADDRESSES_H

#define BASE 0x400000ull                    /* the eboot's load address the stubs are linked for */
#define RT(static_address) (BASE + (static_address))

#define HOOK_SITE 0x8B95A0ull               /* Pad_EmitInputEvents */
#define HOOK_LEN 6                          /* push rbp; mov rbp, rsp; push r15 */
#define GAP_START 0x8F6A7B0ull              /* free code padding; zero on a fresh game */
#define GAP_END 0x8F6B000ull
#define CODE_START 0x8F6A7D0ull             /* both stubs start here, with the same trampoline */
#define TRAMPOLINE_SIZE 0x20
#define MENU_FRAME (CODE_START + TRAMPOLINE_SIZE)
#define SLACK_START 0xE7C5500ull            /* RW slack past the RW segment; the mailbox; zero on a fresh game */
#define SLACK_END 0xE7C8000ull
#define CALL_RANGE_START 0x1000ull          /* the stub only calls inside the eboot's code */
#define CALL_RANGE_END 0x8F692DCull

/* Pointers read from the game must be user-space heap addresses */
#define USER_MIN 0x10000ull
#define USER_MAX (1ull << 47)
#endif
