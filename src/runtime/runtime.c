/* The runtime stub: the game-side half of the Mission Replay menu.
 *
 * Called by the Pad_EmitInputEvents hook (hook.asm) for each pad Emit is about to handle. All
 * menu logic runs on the PC (mission_replay/driver.py); this stub only:
 *   - copies the first connected pad's buttons and sticks into the mailbox, once per frame,
 *     with a press counter per button and one for the open combo (OPEN_COMBO);
 *   - hides input from the game: everything while the driver holds the menu open, and the
 *     combo's buttons whenever all of them are held;
 *   - runs one UI request per frame (viper_set, viper_hide, SetVariable, draw register and
 *     unregister) under the lock the game uses for it;
 *   - runs one call request per frame: a function inside the eboot's code with six integer args.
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
extern void game_value_release(struct gfx_value *value, u64 data);
extern void game_draw_register(u64 comp, u32 must_be_zero);
extern void game_draw_unregister(u64 comp);
extern u8 game_root_invoke(u64 root, const char *path, struct gfx_value *out,
			   const struct gfx_value *args, u32 count);
extern u8 game_root_set_variable(u64 root, const char *path, const struct gfx_value *value,
				 u32 count);
extern char game_view_vtable[], game_component_vtable[], game_as3_root_vtable[];
extern char game_draw_list_lock[];
extern char eboot_code_start[], eboot_code_end[];
extern u32 game_draw_list[4];            /* {u32 cap, u32 count, Comp **items} */
extern u64 game_pad_ptrs[4];
extern u64 game_scene_mgr_ptr;
extern u32 game_frame_counter;
#pragma GCC visibility pop

#define U8(base, off)  (*(u8 *)((base) + (off)))
#define U32(base, off) (*(u32 *)((base) + (off)))
#define U64(base, off) (*(u64 *)((base) + (off)))
#define ADDR(symbol) ((u64)(symbol))

/* Pointers we follow must be user-space and 8-aligned */
#define USER_MIN 0x10000ull
#define USER_MAX 0x800000000000ull

#include "mailbox.h"

/* Pad slot and the bytes PadMgr_UpdateAll tests before it calls Emit */
#define PAD_SLOT_COUNT 4
#define PAD_MASK 0x30
#define PAD_AXES 0x38                        /* LX, LY, RX, RY, L2, R2: six floats */
#define PAD_CONNECTED 0x45C
#define PAD_STATE 0x45D
#define BUTTON_CROSS 0x0040u
#define BUTTON_SQUARE 0x0080u
#define BUTTON_L3 0x0200u
/* L3+R3 is the game's focus action, so the menu opens on L3 + Square + Cross held together */
#define OPEN_COMBO (BUTTON_L3 | BUTTON_SQUARE | BUTTON_CROSS)

/* UI scene manager, movie view, AS3 root, component, draw list */
#define MGR_LOCK 5200
#define VIEW_MOVIE 192
#define VIEW_STATE 208
#define VIEW_STATE_READY 1
#define MOVIE_ROOT 24
#define VT_ROOT_SET_VARIABLE 400
#define VT_ROOT_INVOKE 456
#define DRAW_LIST_COUNT 1                    /* u32 index into game_draw_list */
#define DRAW_LIST_ITEMS 2                    /* u64 at byte 8 */
#define DRAW_LIST_MAX 4096
#define VALUE_UNDEFINED 0
#define VALUE_NULL 1
#define VALUE_INT 3
#define VALUE_NUMBER 5
#define VALUE_STRING 6
#define VALUE_MANAGED 0x40
#define SET_ARG_COUNT 6


__attribute__((section(".mailbox"), used))
struct runtime_mailbox mailbox = { .magic = RUNTIME_MAGIC };

static const char set_path[] = "root.viper_set";
static const char hide_path[] = "root.viper_hide";

/* Kinds and data pointers are set at run time: data holds no addresses. */
#define VALUE(kind) { { ~0ull, ~0ull }, 0, (kind), 0, 0, 0 }
static struct gfx_value set_args[SET_ARG_COUNT] = {
	VALUE(VALUE_STRING), VALUE(VALUE_NULL), VALUE(VALUE_STRING),
	VALUE(VALUE_STRING), VALUE(VALUE_INT), VALUE(VALUE_STRING),
};
static struct gfx_value number_value = VALUE(VALUE_NUMBER);
static struct gfx_value invoke_out = VALUE(VALUE_UNDEFINED);

__attribute__((noinline)) static int bad_ptr(u64 p)
{
	return p < USER_MIN || p >= USER_MAX || (p & 7) != 0;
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

static int is_pad_slot(u64 pad)
{
	for (u32 i = 0; i < PAD_SLOT_COUNT; i++) {
		if (pad != 0 && game_pad_ptrs[i] == pad)
			return 1;
	}
	return 0;
}

/* Buttons and sticks of the first pad, before any masking, with press counters. */
static void record_pad(u64 pad, u32 mask)
{
	for (u32 i = 0; i < PAD_AXIS_COUNT; i++)
		mailbox.axes[i] = U32(pad, PAD_AXES + 4 * (u64)i);
	u32 prev = mailbox.prev_mask;
	u32 rising = mask & ~prev;
	for (u32 i = 0; i < BUTTON_COUNT; i++) {
		if ((rising >> i) & 1)
			mailbox.presses[i]++;
	}
	if ((mask & OPEN_COMBO) == OPEN_COMBO && (prev & OPEN_COMBO) != OPEN_COMBO)
		mailbox.combo_presses++;
	mailbox.mask = mask;
	mailbox.prev_mask = mask;
}

/* Open while open_until is 1..OPEN_MAX_FRAMES frames ahead of the game's frame counter. */
static int menu_open(u32 frame)
{
	u32 ahead = (u32)mailbox.open_until - frame;
	return ahead - 1 < OPEN_MAX_FRAMES;
}

/* The game sees nothing while the menu is open, and never OPEN_COMBO held together. Emit only sends
 * events for bits that differ from what it reported, so a cleared bit is never a press. */
static void filter_input(u64 pad, u32 mask, u32 frame)
{
	if (menu_open(frame)) {
		U32(pad, PAD_MASK) = 0;
		for (u32 i = 0; i < PAD_AXIS_COUNT; i++)
			U32(pad, PAD_AXES + 4 * (u64)i) = 0;
		mailbox.masked_calls++;
		return;
	}
	if ((mask & OPEN_COMBO) == OPEN_COMBO)
		U32(pad, PAD_MASK) = mask & ~OPEN_COMBO;
}

/* The AS3 root of the loader's view, checked by class, and the vtable slot the request calls. */
static u32 find_root(u32 slot, u64 target, u64 *root_out)
{
	u64 view = mailbox.view;
	if (bad_ptr(view) || U64(view, 0) != ADDR(game_view_vtable))
		return FAIL_VIEW;
	if (U32(view, VIEW_STATE) != VIEW_STATE_READY)
		return FAIL_VIEW_NOT_READY;
	u64 movie = U64(view, VIEW_MOVIE);
	if (bad_ptr(movie))
		return FAIL_MOVIE;
	u64 root = U64(movie, MOVIE_ROOT);
	if (bad_ptr(root))
		return FAIL_ROOT;
	u64 vtable = U64(root, 0);
	if (vtable != ADDR(game_as3_root_vtable))
		return FAIL_ROOT_CLASS;
	if (U64(vtable, slot) != target)
		return FAIL_ROOT_SLOT;
	*root_out = root;
	return RESULT_OK;
}

static void end_string(char *s, u32 cap)
{
	s[cap - 1] = 0;
}

/* viper_set(title, search or null, counter, rows, highlighted, description) */
static void fill_set_args(void)
{
	end_string(mailbox.title, TITLE_CAP);
	end_string(mailbox.search, SEARCH_CAP);
	end_string(mailbox.counter, COUNTER_CAP);
	end_string(mailbox.rows, ROWS_CAP);
	end_string(mailbox.description, DESCRIPTION_CAP);
	set_args[0].data = ADDR(mailbox.title);
	set_args[1].kind = mailbox.req_search_null ? VALUE_NULL : VALUE_STRING;
	set_args[1].data = mailbox.req_search_null ? 0 : ADDR(mailbox.search);
	set_args[2].data = ADDR(mailbox.counter);
	set_args[3].data = ADDR(mailbox.rows);
	set_args[4].data = (u32)mailbox.req_highlighted;
	set_args[5].data = ADDR(mailbox.description);
}

static u8 invoke(u64 root, const char *path, u32 count)
{
	u8 ok = game_root_invoke(root, path, &invoke_out, set_args, count);
	mailbox.req_out_kind = invoke_out.kind;
	if (invoke_out.kind & VALUE_MANAGED)
		game_value_release(&invoke_out, invoke_out.data);
	return ok;
}

/* Called with the scene manager's lock held. */
static u8 call_movie(u32 kind, u64 root)
{
	if (kind == REQ_SET_NUMBER) {
		end_string(mailbox.path, PATH_CAP);
		number_value.data = mailbox.req_number;
		return game_root_set_variable(root, mailbox.path, &number_value, 1);
	}
	if (kind == REQ_HIDE)
		return invoke(root, hide_path, 0);
	fill_set_args();
	return invoke(root, set_path, SET_ARG_COUNT);
}

/* Kinds 1-3: under the UI scene manager's lock, as the game advances movies under it. */
static u32 movie_request(u32 kind)
{
	u64 root = 0;
	u32 result = kind == REQ_SET_NUMBER
		? find_root(VT_ROOT_SET_VARIABLE, ADDR(game_root_set_variable), &root)
		: find_root(VT_ROOT_INVOKE, ADDR(game_root_invoke), &root);
	if (result != RESULT_OK)
		return result;
	u64 mgr = game_scene_mgr_ptr;
	if (bad_ptr(mgr))
		return FAIL_MGR;
	game_lock_enter(mgr + MGR_LOCK);
	u8 ok = call_movie(kind, root);
	game_lock_leave(mgr + MGR_LOCK);
	mailbox.req_out = ok;
	return ok ? RESULT_OK : FAIL_CALL_FALSE;
}

static u32 checked_comp(u64 *comp_out)
{
	u64 comp = mailbox.comp;
	if (bad_ptr(comp) || U64(comp, 0) != ADDR(game_component_vtable))
		return FAIL_COMP;
	*comp_out = comp;
	return RESULT_OK;
}

/* 1 if comp is in the draw list, 0 if not, -1 if the list doesn't look like one.
 * Called with the draw list's lock held. */
static i32 draw_list_has(u64 comp)
{
	u32 count = game_draw_list[DRAW_LIST_COUNT];
	u64 items = *(u64 *)&game_draw_list[DRAW_LIST_ITEMS];
	if (count > DRAW_LIST_MAX || (count != 0 && bad_ptr(items)))
		return -1;
	for (u32 i = 0; i < count; i++) {
		if (U64(items, 8 * (u64)i) == comp)
			return 1;
	}
	return 0;
}

/* Kind 4: registers the component unless it is listed already. The lock is recursive
 * (owner thread at lock+8), so Register taking it again inside is fine. */
static u32 draw_register(void)
{
	u64 comp = 0;
	u32 result = checked_comp(&comp);
	if (result != RESULT_OK)
		return result;
	game_lock_enter(ADDR(game_draw_list_lock));
	i32 listed = draw_list_has(comp);
	if (listed == 0)
		game_draw_register(comp, 0);
	game_lock_leave(ADDR(game_draw_list_lock));
	mailbox.req_out = listed == 0;
	return listed < 0 ? FAIL_DRAW_LIST : RESULT_OK;
}

/* Kind 5: Unregister takes the lock itself and ignores a component that isn't listed. */
static u32 draw_unregister(void)
{
	u64 comp = 0;
	u32 result = checked_comp(&comp);
	if (result != RESULT_OK)
		return result;
	game_draw_unregister(comp);
	mailbox.req_out = 1;
	return RESULT_OK;
}

static u32 ui_request(u32 kind)
{
	if (kind == REQ_SET || kind == REQ_HIDE || kind == REQ_SET_NUMBER)
		return movie_request(kind);
	if (kind == REQ_REGISTER)
		return draw_register();
	if (kind == REQ_UNREGISTER)
		return draw_unregister();
	return FAIL_KIND;
}

static void run_ui_request(void)
{
	u32 seq = (u32)mailbox.req_seq;
	if (seq == mailbox.done_seq)
		return;
	mailbox.req_out = 0;
	mailbox.req_result = ui_request(mailbox.req_kind);
	mailbox.done_seq = seq;
}

typedef u64 (*call_fn)(u64, u64, u64, u64, u64, u64);

/* The driver fills call_fn from its allow-list; the stub only calls inside the eboot's code,
 * below the padding our code and the other caves live in. */
static void run_call_request(void)
{
	u32 seq = (u32)mailbox.call_seq;
	if (seq == mailbox.call_done)
		return;
	u64 fn = mailbox.call_fn;
	u64 *a = mailbox.call_args;
	mailbox.call_rax = 0;
	if (fn < ADDR(eboot_code_start) || fn >= ADDR(eboot_code_end)) {
		mailbox.call_result = FAIL_CALL_RANGE;
	} else {
		mailbox.call_rax = ((call_fn)fn)(a[0], a[1], a[2], a[3], a[4], a[5]);
		mailbox.call_result = RESULT_OK;
	}
	mailbox.call_done = seq;
}

/* Once per game frame, on the first connected pad. */
static void frame_work(u64 pad, u32 mask, u32 frame)
{
	if (pad != first_connected_pad())
		return;
	if (mailbox.frames != 0 && frame == mailbox.last_frame)
		return;
	mailbox.last_frame = frame;
	mailbox.frames++;
	record_pad(pad, mask);
	run_ui_request();
	run_call_request();
}

void menu_frame(u64 pad)
{
	if (!is_pad_slot(pad))
		return;
	u32 frame = game_frame_counter;
	u32 mask = U32(pad, PAD_MASK);
	frame_work(pad, mask, frame);
	filter_input(pad, mask, frame);
}
