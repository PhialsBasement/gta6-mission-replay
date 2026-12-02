/* Runtime stub layout and the game symbols it uses. Every address is an IDA address of the PS5
 * eboot (PPSA38500 v01.002.001), as the disassembler shows it with the eboot loaded at 0.
 * The code is position independent (rel32 calls, RIP-relative data), so the same base shift
 * applies to it and to every symbol here: runtime = IDA + 0x400000. */

ENTRY(hook_tramp)

CODE_START = 0x8F6A7D0;   /* the loader's start: the trampoline bytes stay as they are live */
CODE_END   = 0x8F6B000;
DATA_START = 0xE7C5500;   /* RW slack past the RW segment's memsz */
DATA_END   = 0xE7C8000;

SECTIONS
{
	. = CODE_START;
	.text : { *(.text.tramp) *(.text .text.*) }
	. = DATA_START;
	.data : {
		*(.mailbox)
		*(.rodata .rodata.*)
		*(.data .data.*)
		*(.bss .bss.*)
		*(COMMON)
	}
	.got : { *(.got .got.*) }
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.llvm_addrsig) }
}

ASSERT(ADDR(.text) == CODE_START, "the trampoline must start the code")
ASSERT(ADDR(.text) + SIZEOF(.text) <= CODE_END, "code past the free gap")
ASSERT(ADDR(.data) == DATA_START, "the mailbox must start the data")
ASSERT(ADDR(.data) + SIZEOF(.data) <= DATA_END, "data past the RW slack")
ASSERT(SIZEOF(.got) == 0, "a GOT would hold link-time (IDA) addresses")

/* Functions */
game_lock_leave        = 0x1000;     /* void (lock*) */
game_lock_enter        = 0x1050;     /* void (lock*), recursive: owner thread at lock+8 */
emit_resume            = 0x8B95A6;   /* Pad_EmitInputEvents 0x8B95A0 + its 6-byte prologue */
game_value_release     = 0x1D513D0;  /* void (Value*, data) */
game_draw_unregister   = 0x2752AF0;  /* void (comp): takes the draw list lock, ignores unlisted */
game_draw_register     = 0x3828040;  /* void (comp, int 0) */
game_root_set_variable = 0x3874060;  /* bool (root, path, const Value*, u32 1): root vt+400 */
game_root_invoke       = 0x8DE0280;  /* bool (root, path, Value* out, const Value* args, u32 n): root vt+456 */

/* The call slot's range: eboot code below the padding (padding from 0x8F692DC) */
eboot_code_start       = 0x1000;
eboot_code_end         = 0x8F692DC;

/* Vtables (compared, never called through) */
game_view_vtable       = 0xA2CAFB0;
game_component_vtable  = 0xA318638;
game_as3_root_vtable   = 0xA3DE848;

/* Globals (RW) */
game_draw_list_lock    = 0xAFAA090;
game_draw_list         = 0xAFAA0B0;  /* {u32 cap, u32 count, Comp** items} */
game_pad_ptrs          = 0xE064D48;  /* PadSlot*[4], what PadMgr_UpdateAll passes Emit */
game_frame_counter     = 0xE768854;  /* u32 */
game_scene_mgr_ptr     = 0xE76F4D0;  /* UiSceneMgr* */
