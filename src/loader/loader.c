/* The loader stub: puts the Viper menu movie on screen once, then the runtime stub takes over.
 *
 * Called by the Pad_EmitInputEvents hook (hook.asm) with the pad slot Emit is about to handle.
 * Runs one step per game frame, only for the first connected pad: S0 allocates the movie block,
 * S1 loads menu.gfx through the store, S2 builds a movie view, S3 puts it on a UI scene, S4 waits
 * for the movie to run, S5 adds it to the draw list, S6 calls root.viper_set once.
 * Every step writes its result to the mailbox; a failure stops the loader for good.
 *
 * Code runs in the eboot's execute-only padding: no data may live in .text. game.ld places the
 * mailbox, .rodata, .data and .bss in the RW slack.
 */

typedef unsigned char u8;
typedef unsigned int u32;
typedef int i32;
typedef unsigned long long u64;

struct gfx_value {               /* GFx Value, 48 bytes */
	u64 managed[2];
	u64 object;
	u32 kind;
	u32 pad;
	u64 data;
	u64 pad2;
};

#pragma GCC visibility push(hidden)
/* Game functions and objects, addresses in game.ld */
extern void game_lock_enter(u64 lock);
extern void game_lock_leave(u64 lock);
extern u64 game_alloc(u64 size);
extern u64 game_alloc_aligned(u64 size, u64 align);
extern void game_value_release(struct gfx_value *value, u64 data);
extern u32 game_hash32_ns(u32 ns, const char *name);
extern void game_component_ctor(u64 comp);
extern u32 game_store_add_slot(u64 store, u32 hash, u64 extra);
extern void game_scene_ctor(u64 scene, u64 ctx, const u32 *id, u8 kind);
extern u8 game_scene_add(u64 mgr, u64 scene);
extern void game_draw_register(u64 comp, u32 must_be_zero);
extern void game_scene_set_view(u64 scene, u64 view);
extern void game_store_load(u64 store, u32 slot, u64 *resource);
extern u8 game_root_invoke(u64 root, const char *path, struct gfx_value *out,
			   const struct gfx_value *args, u32 count);
extern char game_cb_vtable[], game_cb_sub_vtable[], game_view_sub_vtable[];
extern char game_scene_vtable[], game_view_vtable[], game_store_vtable[];
extern char game_component_vtable[], game_as3_root_vtable[];
extern char game_store[];
extern u64 game_pad_ptrs[4];
extern u64 game_scene_mgr_ptr;
extern u32 game_view_id_counter;
extern u32 game_frame_counter;
#pragma GCC visibility pop

#define U8(base, off)  (*(u8 *)((base) + (off)))
#define U32(base, off) (*(u32 *)((base) + (off)))
#define I32(base, off) (*(i32 *)((base) + (off)))
#define U64(base, off) (*(u64 *)((base) + (off)))
#define ADDR(symbol) ((u64)(symbol))

/* Pointers we follow must be user-space and 8-aligned */
#define USER_MIN 0x10000ull
#define USER_MAX 0x800000000000ull

/* Steps and results */
enum { S0_BLOCK, S1_LOAD, S2_VIEW, S3_SCENE, S4_READY, S5_DRAW, S6_INVOKE, STATE_DONE };
#define STEP_COUNT STATE_DONE
#define RESULT_OK 1                        /* 0 = not run yet */
#define RESULT_WAITING 2
/* Failure codes: 0x1000 + 0x100 * step + check */
#define FAIL_S0_ALLOC          0x1001
#define FAIL_S1_MOVIE_LEN      0x1101
#define FAIL_S1_MOVIE_MAGIC    0x1102
#define FAIL_S1_MOVIE_HDR_LEN  0x1103
#define FAIL_S1_STORE_VTABLE   0x1104
#define FAIL_S1_STORE_SLOTS    0x1105
#define FAIL_S1_LOADER         0x1106
#define FAIL_S1_STRIDE         0x1107
#define FAIL_S1_ADD_SLOT       0x1108
#define FAIL_S1_ENTRY          0x1109
#define FAIL_S1_ENTRY_USED     0x110A
#define FAIL_S1_NO_DEF         0x110B
#define FAIL_S2_VIEW_ALLOC     0x1201
#define FAIL_S2_CB_ALLOC       0x1202
#define FAIL_S3_NO_MGR         0x1301
#define FAIL_S3_NO_CTX         0x1302
#define FAIL_S3_ALLOC          0x1303
#define FAIL_S3_CTOR           0x1304
#define FAIL_S3_SET_VIEW       0x1305
#define FAIL_S3_ADD            0x1306
#define FAIL_S4_TIMEOUT        0x1401
#define FAIL_S5_ALLOC          0x1501
#define FAIL_S5_CTOR           0x1502
#define FAIL_S6_NO_MOVIE       0x1601
#define FAIL_S6_NO_ROOT        0x1602
#define FAIL_S6_ROOT_CLASS     0x1603
#define FAIL_S6_INVOKE_SLOT    0x1604
#define FAIL_S6_NO_MGR         0x1605
#define FAIL_S6_INVOKE_FALSE   0x1606

#define MAILBOX_MAGIC 0x3154534554554E4Dull   /* the loader mailbox; mission_replay/install.py LOADER_MAGIC */
#define INVOKE_NOT_RUN 0xFFFFFFFFu

/* The movie block (S0): menu.gfx, then the reference and the resource Load reads */
#define MOVIE_CAP     0x10000u
#define BLOCK_SIZE    (MOVIE_CAP + 0x1000u)
#define BLOCK_REF     (MOVIE_CAP + 0x00u)     /* {u32 hash, u32 request, u32 flags} */
#define BLOCK_RES     (MOVIE_CAP + 0x10u)     /* Resource {+8 bytes, +32 u32 len} */
#define BLOCK_RES_PTR (MOVIE_CAP + 0x40u)     /* Resource*, what Load gets the address of */
#define RES_DATA 8
#define RES_LEN  32
#define GFX_MAGIC 0x584647u                   /* "GFX" */
#define GFX_HEADER_SIZE 8                     /* magic, version, u32 file length */
#define GFX_FILE_LEN 4

/* ScaleformStore */
#define STORE_MODULE_BASE 8
#define STORE_ENTRIES 56
#define STORE_ENTRY_STRIDE 64
#define STORE_VALID_BITMAP 88
#define STORE_LOADER 176
#define LOADER_IMPL 8
#define VT_STORE_LOAD 32                      /* slot 4 */
#define VT_STORE_ADD_SLOT 232                 /* slot 29 */
#define ENTRY_SIZE 288
#define ENTRY_REF 0
#define ENTRY_DEF 8
#define SLOT_INDEX_MASK 0x3FFFFFu
#define REQUEST_LOADED 0x50000000u
#define REF_FLAGS 6u
#define HASH_NS_UI 1

/* UI scene manager and scenes */
#define MGR_CTX 5152
#define MGR_LOCK 5200
#define SCENE_SIZE 4976
#define SCENE_ID_AT 332
#define SCENE_VIEW 4936
#define SCENE_LAYER 4932
#define SCENE_ID 0x56495052u                  /* "VIPR" */
#define SCENE_KIND_LAYERED 2
#define SCENE_LAYER_OVERLAY 10

/* Movie view */
#define VIEW_SIZE 4352
#define VIEW_MOVIE 192
#define VIEW_STATE 208
#define VIEW_STATE_READY 1
#define CB_SIZE 32
#define CB_ALIGN 8
#define F32_3840 0x45700000u
#define F32_2160 0x45070000u
#define VIEW_FLAGS (6u | 0x80u | 0x40u)       /* params flags 6|0x80, the ctor ORs in 0x40 */
#define READY_WAIT_FRAMES 300u

/* Movie component */
#define COMP_SIZE 208
#define COMP_ORDER 88
#define COMP_VIEW 120
#define COMP_CTRL 128
#define COMP_MODE 200
#define COMP_MODE_VIEW 2
#define COMP_FLAGS 205                        /* three flag bytes, 205..207 */
#define ORDER_ON_TOP 0x40000000

/* AS3 root */
#define MOVIE_ROOT 24
#define VT_ROOT_INVOKE 456
#define VALUE_UNDEFINED 0
#define VALUE_NULL 1
#define VALUE_INT 3
#define VALUE_STRING 6
#define VALUE_MANAGED 0x40
#define ARG_COUNT 6

/* Pad slot: the bytes PadMgr_UpdateAll tests before it calls Emit */
#define PAD_SLOT_COUNT 4
#define PAD_CONNECTED 0x45C
#define PAD_STATE 0x45D

struct mailbox {
	u64 magic;            /* 0x00 MAILBOX_MAGIC */
	u64 entry;            /* 0x08 runtime address of menu_frame; 0 = the trampoline skips it */
	u32 state;            /* 0x10 the step to run next; STATE_DONE once all ran */
	u32 error;            /* 0x14 0, or the failure code that stopped the loader */
	u32 movie_len;        /* 0x18 set by the installer once the movie is in the block */
	u32 frames;           /* 0x1C gated frames run */
	u32 last_frame;       /* 0x20 game frame counter at the last gated frame */
	u32 waited;           /* 0x24 frames S4 waited for the view */
	u64 block;            /* 0x28 S0 */
	u32 hash;             /* 0x30 S1 */
	u32 slot;             /* 0x34 S1 */
	u64 store_entry;      /* 0x38 S1 */
	u64 def;              /* 0x40 S1 */
	u64 view;             /* 0x48 S2 */
	u64 scene;            /* 0x50 S3 */
	u64 comp;             /* 0x58 S5 */
	u64 root;             /* 0x60 S6 */
	u32 invoke;           /* 0x68 S6: Invoke's bool, INVOKE_NOT_RUN before */
	u32 out_kind;         /* 0x6C S6: kind of the value Invoke returned */
	u32 result[STEP_COUNT]; /* 0x70 per step: RESULT_* or a failure code */
};
_Static_assert(__builtin_offsetof(struct mailbox, block) == 0x28, "mailbox layout");
_Static_assert(__builtin_offsetof(struct mailbox, invoke) == 0x68, "mailbox layout");
_Static_assert(__builtin_offsetof(struct mailbox, result) == 0x70, "mailbox layout");
_Static_assert(sizeof(struct mailbox) == 0x90, "mailbox layout");

__attribute__((section(".mailbox"), used))
struct mailbox mailbox = { .magic = MAILBOX_MAGIC, .invoke = INVOKE_NOT_RUN };

static const char movie_name[] = "viper_menu";
static const char invoke_path[] = "root.viper_set";
static const char menu_title[] = "Mission Replay";
static const char menu_counter[] = "1/3";
static const char menu_rows[] = "a\tReplay last mission\t\ns\tChapters\t\n1\tSkip cutscenes\t";
static const char menu_description[] = "Pick a mission to replay.";

/* The string arguments' data pointers are set at run time: data holds no addresses. */
#define VALUE(kind) { { ~0ull, ~0ull }, 0, (kind), 0, 0, 0 }
static struct gfx_value invoke_args[ARG_COUNT] = {
	VALUE(VALUE_STRING), VALUE(VALUE_NULL), VALUE(VALUE_STRING),
	VALUE(VALUE_STRING), VALUE(VALUE_INT), VALUE(VALUE_STRING),
};
static struct gfx_value invoke_out = VALUE(VALUE_UNDEFINED);

/* Not inlined: it is called at every pointer check, and the code must fit the gap. */
__attribute__((noinline)) static int bad_ptr(u64 p)
{
	return p < USER_MIN || p >= USER_MAX || (p & 7) != 0;
}

/* S0: the block menu.gfx is copied into; never freed, the movie reads it in place. */
static u32 step_block(void)
{
	u64 block = game_alloc(BLOCK_SIZE);
	if (bad_ptr(block))
		return FAIL_S0_ALLOC;
	mailbox.block = block;
	return RESULT_OK;
}

static u32 check_movie(u64 block, u32 len)
{
	if (len < GFX_HEADER_SIZE || len > MOVIE_CAP)
		return FAIL_S1_MOVIE_LEN;
	if ((U32(block, 0) & 0xFFFFFF) != GFX_MAGIC)
		return FAIL_S1_MOVIE_MAGIC;
	if (U32(block, GFX_FILE_LEN) != len)
		return FAIL_S1_MOVIE_HDR_LEN;
	return RESULT_OK;
}

/* The store is the class we know, with Load and AddSlot where we expect them. */
static u32 check_store(u64 store)
{
	u64 vtable = U64(store, 0);
	if (vtable != ADDR(game_store_vtable))
		return FAIL_S1_STORE_VTABLE;
	if (U64(vtable, VT_STORE_LOAD) != ADDR(game_store_load) ||
	    U64(vtable, VT_STORE_ADD_SLOT) != ADDR(game_store_add_slot))
		return FAIL_S1_STORE_SLOTS;
	u64 loader = U64(store, STORE_LOADER);
	if (bad_ptr(loader) || U64(loader, LOADER_IMPL) == 0)
		return FAIL_S1_LOADER;
	if (U32(store, STORE_ENTRY_STRIDE) != ENTRY_SIZE)
		return FAIL_S1_STRIDE;
	return RESULT_OK;
}

/* The entry of a valid slot index, or 0 (SCALEFORM_STORE_ENTRY is inlined on PS5). */
static u64 store_entry(u64 store, u32 index)
{
	u64 bitmap = U64(store, STORE_VALID_BITMAP);
	u64 entries = U64(store, STORE_ENTRIES);
	if (bitmap == 0 || bad_ptr(entries))
		return 0;
	if (((U8(bitmap, index >> 3) >> (index & 7)) & 1) == 0)
		return 0;
	return entries + (u64)index * ENTRY_SIZE;
}

/* Fills the reference and resource in the block, then calls the store's Load. */
static u32 load_into_slot(u64 store, u64 block, u32 len)
{
	u32 hash = game_hash32_ns(HASH_NS_UI, movie_name);
	u32 slot = game_store_add_slot(store, hash, 0);
	mailbox.hash = hash;
	mailbox.slot = slot;
	u32 index = slot & SLOT_INDEX_MASK;
	if (index == SLOT_INDEX_MASK)
		return FAIL_S1_ADD_SLOT;
	u64 entry = store_entry(store, index);
	if (bad_ptr(entry))
		return FAIL_S1_ENTRY;
	mailbox.store_entry = entry;
	if (U64(entry, ENTRY_REF) != 0 || U64(entry, ENTRY_DEF) != 0)
		return FAIL_S1_ENTRY_USED;

	u64 ref = block + BLOCK_REF;
	U32(ref, 0) = hash;
	U32(ref, 4) = REQUEST_LOADED | (U32(store, STORE_MODULE_BASE) + index);
	U32(ref, 8) = REF_FLAGS;
	u64 res = block + BLOCK_RES;
	U64(res, RES_DATA) = block;
	U32(res, RES_LEN) = len;
	U64(block, BLOCK_RES_PTR) = res;
	U64(entry, ENTRY_REF) = ref;
	game_store_load(store, slot, (u64 *)(block + BLOCK_RES_PTR));

	u64 def = U64(entry, ENTRY_DEF);
	mailbox.def = def;
	if (bad_ptr(def))
		return FAIL_S1_NO_DEF;
	return RESULT_OK;
}

/* S1: waits for `feed`, then loads the movie into a new store slot. */
static u32 step_load(void)
{
	u32 len = *(volatile u32 *)&mailbox.movie_len;   /* written by `feed` */
	if (len == 0)
		return RESULT_WAITING;
	u64 block = mailbox.block;
	u32 result = check_movie(block, len);
	if (result != RESULT_OK)
		return result;
	u64 store = ADDR(game_store);
	result = check_store(store);
	if (result != RESULT_OK)
		return result;
	return load_into_slot(store, block, len);
}

/* The view header the game's inlined view constructor (0x2637FD4..0x263811A) writes, for params
 * {pos 0, extent and scaled extent 3840x2160, flags 6|0x80, @40 0, @44 1, @48 1}. init_view adds
 * the addresses. Bytes the constructor leaves as allocated are zero here. */
#define VIEW_HEADER_QWORDS 31                /* 0x00..0xF7 */
static const u64 view_header[VIEW_HEADER_QWORDS] = {
	[0x08 / 8] = ~0ull,                      /* +0x08 -1, +0x10 u32 0 */
	[0x20 / 8] = ~0ull,                      /* +0x20 -1, +0x28 0, +0x30 u8 0, +0x38..0x87 0 */
	[0xA0 / 8] = (u64)F32_2160 << 32 | F32_3840,   /* params extent */
	[0xA8 / 8] = (u64)F32_2160 << 32 | F32_3840,   /* params scaled extent */
	[0xC8 / 8] = (u64)VIEW_FLAGS << 32,      /* +0xC8 id (set below), +0xCC flags */
	[0xD0 / 8] = 1ull << 32,                 /* +0xD0 0, +0xD4 params @44 */
	[0xD8 / 8] = 1ull << 32,                 /* +0xD8 params @40, +0xDC params @48 */
};                                           /* +0xE0 u32 0, +0xE8..0xF7 0 */

static void init_view(u64 view, u64 cb, u64 ref)
{
	for (u32 i = 0; i < VIEW_HEADER_QWORDS; i++)
		U64(view, 8 * (u64)i) = view_header[i];
	U64(view, 0x00) = ADDR(game_view_vtable);
	U64(view, 0x18) = ADDR(game_view_sub_vtable);
	U64(cb, 0x00) = ADDR(game_cb_vtable);
	U64(cb, 0x08) = 0x100000001ull;
	U64(cb, 0x10) = ADDR(game_cb_sub_vtable);
	U64(cb, 0x18) = view + 0x18;
	U64(view, 0x58) = cb + 0x10;
	U64(view, 0x60) = cb;
	U64(view, 0xB0) = ref;                   /* {ref, ctrl 0} */
	U32(view, 0xC8) = __atomic_add_fetch(&game_view_id_counter, 1, __ATOMIC_SEQ_CST);
}

/* S2: a view of our movie at the UI size (the installer checks a game view has that size). */
static u32 step_view(void)
{
	u64 view = game_alloc(VIEW_SIZE);
	if (bad_ptr(view))
		return FAIL_S2_VIEW_ALLOC;
	mailbox.view = view;
	u64 cb = game_alloc_aligned(CB_SIZE, CB_ALIGN);
	if (bad_ptr(cb))
		return FAIL_S2_CB_ALLOC;
	init_view(view, cb, mailbox.block + BLOCK_REF);
	return RESULT_OK;
}

/* S3: a layered UI scene "VIPR" on layer 10 holding our view, added to the manager
 * (the installer checks no scene has that id yet: UI_SCENE_FIND is inlined on PS5). */
static u32 step_scene(void)
{
	u64 mgr = game_scene_mgr_ptr;
	if (bad_ptr(mgr))
		return FAIL_S3_NO_MGR;
	u64 ctx = U64(mgr, MGR_CTX);
	if (bad_ptr(ctx))
		return FAIL_S3_NO_CTX;
	u64 scene = game_alloc(SCENE_SIZE);
	if (bad_ptr(scene))
		return FAIL_S3_ALLOC;
	mailbox.scene = scene;
	u32 id = SCENE_ID;
	game_scene_ctor(scene, ctx, &id, SCENE_KIND_LAYERED);
	if (U64(scene, 0) != ADDR(game_scene_vtable) || U32(scene, SCENE_ID_AT) != SCENE_ID)
		return FAIL_S3_CTOR;
	U32(scene, SCENE_LAYER) = SCENE_LAYER_OVERLAY;
	u64 view = mailbox.view;
	game_scene_set_view(scene, view);
	if (U64(scene, SCENE_VIEW) != view)
		return FAIL_S3_SET_VIEW;
	if (!game_scene_add(mgr, scene))
		return FAIL_S3_ADD;
	return RESULT_OK;
}

/* S4: the movie has run its first frame. */
static u32 step_ready(void)
{
	if (U32(mailbox.view, VIEW_STATE) == VIEW_STATE_READY)
		return RESULT_OK;
	mailbox.waited++;
	if (mailbox.waited >= READY_WAIT_FRAMES)
		return FAIL_S4_TIMEOUT;
	return RESULT_WAITING;
}

/* S5: a movie component for our view, registered on top of the draw list. */
static u32 step_draw(void)
{
	u64 comp = game_alloc(COMP_SIZE);
	if (bad_ptr(comp))
		return FAIL_S5_ALLOC;
	mailbox.comp = comp;
	game_component_ctor(comp);
	if (U64(comp, 0) != ADDR(game_component_vtable))
		return FAIL_S5_CTOR;
	U64(comp, COMP_VIEW) = mailbox.view;
	U64(comp, COMP_CTRL) = 0;
	U32(comp, COMP_MODE) = COMP_MODE_VIEW;
	U8(comp, COMP_FLAGS) = 0;
	U8(comp, COMP_FLAGS + 1) = 0;
	U8(comp, COMP_FLAGS + 2) = 0;
	I32(comp, COMP_ORDER) = ORDER_ON_TOP;
	game_draw_register(comp, 0);
	return RESULT_OK;
}

/* viper_set(title, search null, counter, rows, highlighted 0, description) */
static void fill_args(void)
{
	invoke_args[0].data = ADDR(menu_title);
	invoke_args[2].data = ADDR(menu_counter);
	invoke_args[3].data = ADDR(menu_rows);
	invoke_args[5].data = ADDR(menu_description);
}

/* S6: root.viper_set(...) once, under the UI scene manager's lock. */
static u32 step_invoke(void)
{
	u64 movie = U64(mailbox.view, VIEW_MOVIE);
	if (bad_ptr(movie))
		return FAIL_S6_NO_MOVIE;
	u64 root = U64(movie, MOVIE_ROOT);
	if (bad_ptr(root))
		return FAIL_S6_NO_ROOT;
	mailbox.root = root;
	u64 vtable = U64(root, 0);
	if (vtable != ADDR(game_as3_root_vtable))
		return FAIL_S6_ROOT_CLASS;
	if (U64(vtable, VT_ROOT_INVOKE) != ADDR(game_root_invoke))
		return FAIL_S6_INVOKE_SLOT;
	u64 mgr = game_scene_mgr_ptr;
	if (bad_ptr(mgr))
		return FAIL_S6_NO_MGR;
	fill_args();
	game_lock_enter(mgr + MGR_LOCK);
	u8 ok = game_root_invoke(root, invoke_path, &invoke_out, invoke_args, ARG_COUNT);
	mailbox.out_kind = invoke_out.kind;
	if (invoke_out.kind & VALUE_MANAGED)
		game_value_release(&invoke_out, invoke_out.data);
	game_lock_leave(mgr + MGR_LOCK);
	mailbox.invoke = ok;
	return ok ? RESULT_OK : FAIL_S6_INVOKE_FALSE;
}

static u32 run_step(u32 state)
{
	switch (state) {
	case S0_BLOCK: return step_block();
	case S1_LOAD: return step_load();
	case S2_VIEW: return step_view();
	case S3_SCENE: return step_scene();
	case S4_READY: return step_ready();
	case S5_DRAW: return step_draw();
	default: return step_invoke();
	}
}

/* The pad Emit is called for first this frame (PadMgr_UpdateAll's own test). */
static u64 first_connected_pad(void)
{
	for (u32 i = 0; i < PAD_SLOT_COUNT; i++) {
		u64 pad = game_pad_ptrs[i];
		if (pad == 0)
			continue;
		if (U8(pad, PAD_CONNECTED) != 0 || U8(pad, PAD_STATE) == 1)
			return pad;
	}
	return 0;
}

void menu_frame(u64 pad)
{
	if (pad != first_connected_pad())
		return;
	u32 frame = game_frame_counter;
	if (mailbox.frames != 0 && frame == mailbox.last_frame)
		return;
	mailbox.last_frame = frame;
	mailbox.frames++;
	u32 state = mailbox.state;
	if (mailbox.error != 0 || state >= STATE_DONE)
		return;
	u32 result = run_step(state);
	mailbox.result[state] = result;
	if (result == RESULT_WAITING)
		return;
	if (result != RESULT_OK) {
		mailbox.error = result;
		return;
	}
	mailbox.state = state + 1;
}
