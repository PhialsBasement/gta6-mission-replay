/* Loader stub layout and the game symbols it uses. Every address is an IDA address of the PS5
 * eboot (PPSA38500 v01.002.001), as the disassembler shows it with the eboot loaded at 0.
 * The code is position independent (rel32 calls, RIP-relative data), so the same base shift
 * applies to it and to every symbol here: runtime = IDA + 0x400000. */

ENTRY(hook_tramp)

CODE_START = 0x8F6A7D0;   /* in the free gap 0x8F6A7B0..0x8F6AFFF */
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
game_lock_enter        = 0x1050;     /* void (lock*) */
game_alloc             = 0x6B700;    /* void* (size), 16-aligned */
game_alloc_aligned     = 0x5D0100;   /* void* (size, align) */
emit_resume            = 0x8B95A6;   /* Pad_EmitInputEvents 0x8B95A0 + its 6-byte prologue */
game_value_release     = 0x1D513D0;  /* void (Value*, data) */
game_hash32_ns         = 0x21FBD60;  /* u32 (ns, const char*) */
game_component_ctor    = 0x2F9E9A0;  /* void (comp) */
game_store_add_slot    = 0x3360D70;  /* u32 (store, hash, extra): store vt slot 29 */
game_scene_ctor        = 0x359AF20;  /* void (scene, ctx, const u32* id, u8 kind) */
game_scene_add         = 0x359DC40;  /* bool (mgr, scene) */
game_draw_register     = 0x3828040;  /* void (comp, int 0) */
game_scene_set_view    = 0x8CAE020;  /* void (scene, view) */
game_store_load        = 0x8CF3FF0;  /* void (store, u32 slot, Resource**): store vt slot 4 */
game_root_invoke       = 0x8DE0280;  /* bool (root, path, Value* out, const Value* args, u32 n): root vt+456 */

/* Vtables (compared, never called through) */
game_cb_vtable         = 0xA1CB7B0;  /* view control block */
game_cb_sub_vtable     = 0xA2BEA50;  /* control block + 0x10 */
game_view_sub_vtable   = 0xA2BEAB0;  /* view + 0x18 */
game_scene_vtable      = 0xA2C43B0;
game_view_vtable       = 0xA2CAFB0;
game_store_vtable      = 0xA2CB078;
game_component_vtable  = 0xA318638;
game_as3_root_vtable   = 0xA3DE848;

/* Globals (RW) */
game_pad_ptrs          = 0xE064D48;  /* PadSlot*[4], what PadMgr_UpdateAll passes Emit */
game_store             = 0xE76B108;  /* ScaleformStore */
game_view_id_counter   = 0xE76B1FC;  /* u32, lock xadd */
game_scene_mgr_ptr     = 0xE76F4D0;  /* UiSceneMgr* */
game_frame_counter     = 0xE768854;  /* u32 */
