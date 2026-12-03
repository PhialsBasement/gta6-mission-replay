#include "install.h"

#include <stddef.h>
#include <string.h>

#include "addresses.h"
#include "engine.h"
#include "loader/mailbox.h"
#include "mailbox_io.h"
#include "missions.h"
#include "platform.h"
#include "text.h"

#define SETTLE_MS 500                       /* frames for a thread inside our code to leave it */
#define HEARTBEAT_MS 300                    /* a counter that rises every frame must move in this time */
#define HIDE_WAIT_MS 1000
#define HIDE_POLL_MS 50
#define LOADER_STALL_MS 30000               /* the loader must reach its next step within this time */
#define LOADER_POLL_MS 100
#define GAP_SIZE (GAP_END - GAP_START)
#define SLACK_SIZE (SLACK_END - SLACK_START)
#define RESTART_GAME "Restart the game, then send the payload again."
/* Game UI, for the checks before the loader goes in and before the switch */
#define SCENE_MGR_PTR 0xE76F4D0u
#define MGR_SCENE_COUNT 0x1C
#define MGR_SCENES 0x20
#define MAX_SCENES 256
#define SCENE_ID_AT 332
#define SCENE_VIEW 4936
#define SCENE_ID 0x56495052u                /* "VIPR", the loader's scene id */
#define VIEW_VTABLE 0xA2CAFB0u
#define COMPONENT_VTABLE 0xA318638u
#define AS3_ROOT_VTABLE 0xA3DE848u
#define VIEW_EXTENT 0xA0
#define VIEW_STATE 208
#define VIEW_MOVIE 192
#define MOVIE_ROOT 24
#define UI_WIDTH 3840.0f                    /* the size the loader builds its view at */
#define UI_HEIGHT 2160.0f
/* Gameplay probe (as True-GTA's): the move action is active only in the world */
#define ACTION_TABLE 0xD7B30ECu
#define ACTION_COUNT 699
#define ACTION_SIZE 0x160
#define ACTION_ID_AT 0x128
#define ACTION_FLAGS_AT 0x158
#define ACTIVE_BIT 2
#define MOVE_UP_ONLY_INDEX 249
#define MOVE_UP_ONLY_HASH 0x8FD015D8u

static const uint8_t HOOK_STOCK[HOOK_LEN] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57};

/* Code the stubs and the call slot depend on, as in PPSA38500 v01.002.001 */
static const struct {
  uint32_t at;
  const char *hex;
} FINGERPRINT[] = {
  {0x8B95A6, "415641554154534883ec"},       /* Pad_EmitInputEvents after the hooked prologue */
  {0x840F873, "488b3dce54c505"},            /* the four pad table loads the stubs mirror */
  {0x840F896, "488b3db354c505"},
  {0x840F8B9, "488b3d9854c505"},
  {0x840F8DC, "488b3d7d54c505"},
  {0x6B377C0, "554889e5415653837f10004889fb0f88fb000000488d3d35f7b707e870984cf9"},   /* native 03cd4ac0 */
  {0x6B36AC0, "554889e55350837f10004889fb0f88f1000000488d3d3604b807e871a54cf98b"},   /* native 03cd6c10 */
  {0x6DCC990, "554889e5415653837f10004889fb783c4c8d3569a58e074c89f7e8a14623f948"},   /* native 04a918b0 */
  {0x6B378F0, "554889e541574156415541545350837f10004889fb0f88f1020000488d3dfef5"},   /* native 03cce580 */
  {0x6B36EA0, "554889e55350837f10004889fb0f8816020000488d3d5600b807e891a14cf948"},   /* native 03cd8a00 */
};

static uint8_t g_scratch[MOVIE_CAP];      /* read-backs and region reads */

static size_t
max_size(size_t a, size_t b) {
  return a > b ? a : b;
}

static void
hook_bytes(uint8_t out[HOOK_LEN]) {
  int32_t rel = (int32_t)(CODE_START - (HOOK_SITE + 5));
  out[0] = 0xE9;                            /* jmp hook_tramp; nop */
  memcpy(out + 1, &rel, sizeof(rel));
  out[5] = 0x90;
}

static int
all_zero(const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (p[i]) {
      return 0;
    }
  }
  return 1;
}

/* Writes and reads back; live code and mailbox fields the stub reads go through the live paths. */
static int
write_checked(uint64_t addr, const void *data, size_t len, const char *what, int live) {
  int failed = live ? write_live_code(addr, data, len) : target_write(addr, data, len);
  if (failed || len > sizeof(g_scratch) || engine_read(addr, g_scratch, len) != 0 ||
      memcmp(g_scratch, data, len) != 0) {
    set_error("%s: the write didn't read back at %#llx", what, (unsigned long long)addr);
    return -1;
  }
  log_text("  wrote %s (%zu bytes)", what, len);
  return 0;
}

/* mailbox.entry with one aligned qword store: the trampoline reads it every frame. */
static int
set_entry(uint64_t value, const char *what) {
  uint64_t back;
  uint64_t at = RT(SLACK_START) + offsetof(struct loader_mailbox, entry);
  if (target_store_qword(at, value) != 0 || engine_u64(at, &back) != 0 || back != value) {
    set_error("%s: the store didn't read back", what);
    return -1;
  }
  log_text("  %s", what);
  return 0;
}

/* 1 when the u32 at the mailbox offset rises within HEARTBEAT_MS, 0 when not, -1 on a read error. */
static int
frames_moving(size_t offset) {
  uint32_t first, second;
  if (engine_u32(RT(SLACK_START) + offset, &first) != 0) {
    return -1;
  }
  sleep_ms(HEARTBEAT_MS);
  if (engine_u32(RT(SLACK_START) + offset, &second) != 0) {
    return -1;
  }
  return second != first;
}

/* --- checks (reads only) --- */

static int
hex_byte(const char *hex) {
  unsigned v = 0;
  for (int i = 0; i < 2; i++) {
    char c = hex[i];
    v = v * 16 + (unsigned)(c >= 'a' ? c - 'a' + 10 : c - '0');
  }
  return (int)v;
}

int
install_check_game(uint64_t base) {
  if (base != BASE) {
    set_error("the game's eboot is at %#llx, not %#llx", (unsigned long long)base, BASE);
    return 1;
  }
  for (size_t i = 0; i < sizeof(FINGERPRINT) / sizeof(FINGERPRINT[0]); i++) {
    size_t n = strlen(FINGERPRINT[i].hex) / 2;
    uint8_t code[32];
    if (engine_read(RT(FINGERPRINT[i].at), code, n) != 0) {
      return -1;
    }
    for (size_t k = 0; k < n; k++) {
      if (code[k] != hex_byte(FINGERPRINT[i].hex + 2 * k)) {
        set_error("the game's code at %#x isn't v01.002.001's: this version is not supported", FINGERPRINT[i].at);
        return 1;
      }
    }
  }
  return 0;
}

int
install_in_gameplay(void) {
  uint32_t count, id, flags;
  uint64_t array;
  if (engine_u32(RT(ACTION_TABLE), &count) != 0 || engine_u64(RT(ACTION_TABLE) + 4, &array) != 0) {
    return 0;
  }
  if (count != ACTION_COUNT || engine_check_pointer(array, "the action table", 8) != 0) {
    return 0;
  }
  uint64_t action = array + (uint64_t)MOVE_UP_ONLY_INDEX * ACTION_SIZE;
  if (engine_u32(action + ACTION_ID_AT, &id) != 0 || engine_u32(action + ACTION_FLAGS_AT, &flags) != 0) {
    return 0;
  }
  return id == MOVE_UP_ONLY_HASH && (flags & ACTIVE_BIT) != 0;
}

/* The code gap holds exactly this code at CODE_START, with zeros around it. */
static int
gap_holds(const uint8_t *gap, const uint8_t *code, size_t len) {
  size_t at = CODE_START - GAP_START;
  return memcmp(gap + at, code, len) == 0 && all_zero(gap, at) && all_zero(gap + at + len, GAP_SIZE - at - len);
}

static int
read_loader(struct loader_mailbox *mb) {
  return engine_read(RT(SLACK_START), mb, sizeof(*mb));
}

static void
found_set(Found *f, FoundState state, const char *text) {
  f->state = state;
  text_set(f->text, sizeof(f->text), "%s", text);
}

static int
loader_found(Found *f) {
  struct loader_mailbox mb;
  if (read_loader(&mb) != 0) {
    return -1;
  }
  if (mb.error) {
    f->state = FOUND_PARTIAL;
    text_set(f->text, sizeof(f->text), "the loader stopped with error %#x. " RESTART_GAME, mb.error);
  } else if (mb.entry != RT(MENU_FRAME)) {
    f->state = FOUND_PARTIAL;
    text_set(f->text, sizeof(f->text), "the loader is in place but not running (entry %#llx). " RESTART_GAME,
             mb.entry);
  } else if (mb.state >= LOADER_STEP_COUNT) {
    found_set(f, FOUND_LOADER, "the loader has put the panel up; the runtime stub goes in next");
  } else {
    f->state = FOUND_LOADER;
    text_set(f->text, sizeof(f->text), "the loader is running (step S%u)", mb.state);
  }
  return 0;
}

static int
runtime_found(Found *f) {
  uint64_t entry;
  if (engine_u64(RT(SLACK_START) + MB_OFF(entry), &entry) != 0) {
    return -1;
  }
  if (entry == RT(MENU_FRAME)) {
    found_set(f, FOUND_RUNTIME, "installed and in place");
  } else if (entry == 0) {
    found_set(f, FOUND_PAUSED, "installed, but paused (entry 0, an interrupted install): install resumes it");
  } else {
    f->state = FOUND_PARTIAL;
    text_set(f->text, sizeof(f->text), "the runtime stub is in place with an unknown entry %#llx. " RESTART_GAME,
             (unsigned long long)entry);
  }
  return 0;
}

int
install_detect(Found *f) {
  static uint8_t gap[GAP_SIZE], slack[SLACK_SIZE];
  uint8_t site[HOOK_LEN], ours[HOOK_LEN];
  uint64_t magic;
  hook_bytes(ours);
  if (engine_read(RT(HOOK_SITE), site, sizeof(site)) != 0 || engine_read(RT(GAP_START), gap, GAP_SIZE) != 0 ||
      engine_read(RT(SLACK_START), slack, SLACK_SIZE) != 0) {
    return -1;
  }
  memcpy(&magic, slack, sizeof(magic));
  int stock = memcmp(site, HOOK_STOCK, HOOK_LEN) == 0, hooked = memcmp(site, ours, HOOK_LEN) == 0;
  if (stock && all_zero(gap, GAP_SIZE) && all_zero(slack, SLACK_SIZE)) {
    found_set(f, FOUND_CLEAN, "not installed");
    return 0;
  }
  if (hooked && magic == LOADER_MAGIC && gap_holds(gap, g_loader_code, g_loader_code_len)) {
    return loader_found(f);
  }
  if (hooked && magic == RUNTIME_MAGIC && gap_holds(gap, g_runtime_code, g_runtime_code_len)) {
    return runtime_found(f);
  }
  int our_code = memcmp(gap + (CODE_START - GAP_START), g_loader_code, TRAMPOLINE_SIZE) == 0;
  if ((stock || hooked) && (magic == LOADER_MAGIC || magic == RUNTIME_MAGIC || our_code)) {
    found_set(f, FOUND_PARTIAL, "partly installed or partly removed. " RESTART_GAME);
    return 0;
  }
  found_set(f, FOUND_FOREIGN, "something else uses the hook site, the code gap or the RW slack; nothing written");
  return 0;
}

/* The scene manager's scene table: its count and pointer, both checked. */
static int
scene_table(uint32_t *count, uint64_t *table) {
  uint64_t mgr;
  if (engine_u64(RT(SCENE_MGR_PTR), &mgr) != 0 || engine_check_pointer(mgr, "the UI scene manager", 8) != 0 ||
      engine_u32(mgr + MGR_SCENE_COUNT, count) != 0 || engine_u64(mgr + MGR_SCENES, table) != 0) {
    return -1;
  }
  if (*count > MAX_SCENES) {
    set_error("scene count %u is not plausible", *count);
    return -1;
  }
  return *count ? engine_check_pointer(*table, "the scene table", 8) : 0;
}

/* 1 when the scene's view is a UI-sized movie view, 0 when not, -1 on bad data or an earlier VIPR scene. */
static int
ui_sized_scene(uint64_t scene) {
  uint32_t id;
  uint64_t view, vtable;
  float extent[2];
  if (engine_check_pointer(scene, "a UI scene", 8) != 0 || engine_u32(scene + SCENE_ID_AT, &id) != 0) {
    return -1;
  }
  if (id == SCENE_ID) {
    set_error("a UI scene from an earlier install exists. " RESTART_GAME);
    return -1;
  }
  if (engine_u64(scene + SCENE_VIEW, &view) != 0) {
    return -1;
  }
  if (view == 0 || engine_check_pointer(view, "a scene view", 8) != 0 || engine_u64(view, &vtable) != 0) {
    return view == 0 ? 0 : -1;
  }
  if (vtable != RT(VIEW_VTABLE) || engine_read(view + VIEW_EXTENT, extent, sizeof(extent)) != 0) {
    return vtable != RT(VIEW_VTABLE) ? 0 : -1;
  }
  return extent[0] == UI_WIDTH && extent[1] == UI_HEIGHT;
}

/* The loader's view will match the game's UI, and no earlier VIPR scene exists. */
static int
check_ui(void) {
  uint32_t count;
  uint64_t table, scene;
  int sized = 0;
  if (scene_table(&count, &table) != 0) {
    return -1;
  }
  for (uint32_t i = 0; i < count; i++) {
    if (engine_u64(table + 8ull * i, &scene) != 0) {
      return -1;
    }
    int ui = scene ? ui_sized_scene(scene) : 0;
    if (ui < 0) {
      return -1;
    }
    sized |= ui;
  }
  if (!sized) {
    set_error("no game view is 3840x2160 yet: wait until the game is in the world");
    return -1;
  }
  return 0;
}

/* The loader's view is ready and holds its AS3 root, and its component is one. */
static int
check_loader_objects(const struct loader_mailbox *mb) {
  uint64_t vtable, movie, root, comp_vtable;
  uint32_t state;
  if (!mb->view || !mb->scene || !mb->comp || !mb->root) {
    set_error("the loader's view/scene/comp/root are not all set");
    return -1;
  }
  if (engine_check_pointer(mb->view, "the loader's view", 8) != 0 || engine_u64(mb->view, &vtable) != 0 ||
      engine_u32(mb->view + VIEW_STATE, &state) != 0 || engine_u64(mb->view + VIEW_MOVIE, &movie) != 0 ||
      engine_check_pointer(movie, "the loader's movie", 8) != 0 || engine_u64(movie + MOVIE_ROOT, &root) != 0 ||
      engine_check_pointer(mb->comp, "the loader's component", 8) != 0 || engine_u64(mb->comp, &comp_vtable) != 0) {
    return -1;
  }
  if (vtable != RT(VIEW_VTABLE) || state != 1) {
    set_error("the loader's view %#llx is not a ready movie view", mb->view);
    return -1;
  }
  uint64_t root_vtable;
  if (root != mb->root || engine_u64(root, &root_vtable) != 0 || root_vtable != RT(AS3_ROOT_VTABLE)) {
    set_error("the view's root %#llx is not the loader's AS3 root", (unsigned long long)root);
    return -1;
  }
  if (comp_vtable != RT(COMPONENT_VTABLE)) {
    set_error("the loader's component %#llx has the wrong vtable", mb->comp);
    return -1;
  }
  return 0;
}

/* --- install --- */

static int
write_loader(void) {
  static uint8_t image[SLACK_SIZE];
  uint8_t hook[HOOK_LEN];
  uint64_t entry = RT(MENU_FRAME);
  if (g_loader_data_len < sizeof(struct loader_mailbox) || g_loader_data_len > SLACK_SIZE) {
    set_error("the built loader data is %zu bytes", g_loader_data_len);
    return -1;
  }
  log_text("installing the loader");
  memcpy(image, g_loader_data, g_loader_data_len);
  memcpy(image + offsetof(struct loader_mailbox, entry), &entry, sizeof(entry));
  hook_bytes(hook);
  if (write_checked(RT(SLACK_START), image, g_loader_data_len, "the loader's data and mailbox", 0) != 0 ||
      write_checked(RT(CODE_START), g_loader_code, g_loader_code_len, "the loader's code", 0) != 0 ||
      write_checked(RT(HOOK_SITE), hook, HOOK_LEN, "the hook", 1) != 0) {
    return -1;
  }
  return 0;
}

static int
feed(uint64_t block) {
  uint32_t len = (uint32_t)g_menu_gfx_len;
  if (engine_check_pointer(block, "the loader's movie block", 8) != 0 || g_menu_gfx_len > MOVIE_CAP) {
    return -1;
  }
  if (write_checked(block, g_menu_gfx, g_menu_gfx_len, "menu.gfx into the loader's block", 0) != 0) {
    return -1;
  }
  return write_checked(RT(SLACK_START) + offsetof(struct loader_mailbox, movie_len), &len, sizeof(len), "movie_len",
                       0);
}

/* Feeds the movie when the loader asks, until it reports done; -1 on an error or a stall. */
static int
run_loader(void) {
  struct loader_mailbox mb;
  uint32_t seen = ~0u;
  uint64_t since = clock_ms();
  for (;;) {
    if (stop_requested()) {
      set_error("replaced by a newer copy during install; it carries on from here");
      return -1;
    }
    if (read_loader(&mb) != 0) {
      return -1;
    }
    if (mb.error) {
      set_error("the loader stopped at step S%u with error %#x. " RESTART_GAME, mb.state, mb.error);
      return -1;
    }
    if (mb.state >= LOADER_STEP_COUNT) {
      log_text("  the panel is up");
      return 0;
    }
    if (mb.state != seen) {
      seen = mb.state;
      since = clock_ms();
      log_text("  loader: step S%u", mb.state);
    }
    if (mb.state == 1 && mb.movie_len == 0 && mb.block && feed(mb.block) != 0) {
      return -1;
    }
    if (clock_ms() - since > LOADER_STALL_MS) {
      set_error("the loader made no progress in %d s: is a controller connected?", LOADER_STALL_MS / 1000);
      return -1;
    }
    sleep_ms(LOADER_POLL_MS);
  }
}

static int
check_switch(const struct loader_mailbox *mb) {
  size_t rest = SLACK_SIZE - g_loader_data_len;
  if (mb->entry != RT(MENU_FRAME) || mb->state < LOADER_STEP_COUNT || mb->error) {
    set_error("the loader isn't finished: step S%u error %#x", mb->state, mb->error);
    return -1;
  }
  if (rest > sizeof(g_scratch) || engine_read(RT(SLACK_START) + g_loader_data_len, g_scratch, rest) != 0) {
    return -1;
  }
  if (!all_zero(g_scratch, rest)) {
    set_error("the RW slack past the loader's data is not all zero");
    return -1;
  }
  return check_loader_objects(mb);
}

/* The loader's mailbox and objects are checked, the loader stopped, then the runtime stub goes in. */
static int
switch_to_runtime(void) {
  static uint8_t image[SLACK_SIZE], code[GAP_SIZE];
  struct loader_mailbox mb;
  size_t span = max_size(g_loader_code_len, g_runtime_code_len) - TRAMPOLINE_SIZE;
  if (read_loader(&mb) != 0 || check_switch(&mb) != 0 || g_runtime_data_len > SLACK_SIZE) {
    return -1;
  }
  log_text("switching to the runtime stub");
  if (set_entry(0, "entry = 0 (the trampoline now skips the call)") != 0) {
    return -1;
  }
  sleep_ms(SETTLE_MS);
  int moving = frames_moving(offsetof(struct loader_mailbox, frames));
  if (moving != 0) {
    set_entry(RT(MENU_FRAME), "entry restored to the loader");
    set_error("the loader still runs with entry 0: nothing else changed, entry restored");
    return -1;
  }
  uint64_t objects[3] = {mb.view, mb.scene, mb.comp};
  memcpy(image, g_runtime_data, g_runtime_data_len);
  memcpy(image + MB_OFF(view), objects, sizeof(objects));
  memset(code, 0, sizeof(code));
  memcpy(code, g_runtime_code + TRAMPOLINE_SIZE, g_runtime_code_len - TRAMPOLINE_SIZE);
  if (write_checked(RT(SLACK_START), image, g_runtime_data_len, "the runtime stub's data", 0) != 0 ||
      write_checked(RT(CODE_START) + TRAMPOLINE_SIZE, code, span, "the runtime stub's code", 0) != 0) {
    return -1;
  }
  return set_entry(RT(MENU_FRAME), "entry = the runtime stub's menu_frame");
}

static int
confirm_running(void) {
  sleep_ms(SETTLE_MS);
  int moving = frames_moving(MB_OFF(frames));
  if (moving <= 0) {
    if (moving == 0) {
      set_error("the runtime stub runs no frames: is a controller connected?");
    }
    return -1;
  }
  log_text("installed: the runtime stub is running");
  return 0;
}

int
install_run(void) {
  Found found;
  if (install_detect(&found) != 0) {
    return -1;
  }
  log_text("found: %s", found.text);
  if (found.state == FOUND_PARTIAL || found.state == FOUND_FOREIGN) {
    set_error("%s", found.text);
    return -1;
  }
  if (found.state == FOUND_CLEAN && (check_ui() != 0 || write_loader() != 0)) {
    return -1;
  }
  if ((found.state == FOUND_CLEAN || found.state == FOUND_LOADER) && (run_loader() != 0 || switch_to_runtime() != 0)) {
    return -1;
  }
  if (found.state == FOUND_PAUSED && set_entry(RT(MENU_FRAME), "entry = the runtime stub's menu_frame") != 0) {
    return -1;
  }
  return confirm_running();
}

/* --- uninstall --- */

/* Best effort: the pad given back and one viper_hide request. */
static void
hide_panel(void) {
  struct runtime_mailbox st, req;
  if (mailbox_status(&st) != 0 || st.entry == 0) {
    return;
  }
  uint32_t seq = (uint32_t)st.req_seq + 1;
  memset(&req, 0, sizeof(req));
  req.req_kind = REQ_HIDE;
  if (mailbox_set_lease(0) != 0 || mailbox_request(seq, &req, MB_OFF(req_kind) + sizeof(req.req_kind), 0) != 0) {
    return;
  }
  uint64_t deadline = clock_ms() + HIDE_WAIT_MS;
  while (mailbox_status(&st) == 0 && st.done_seq != seq) {
    if (clock_ms() >= deadline) {
      log_text("  viper_hide didn't run in 1 s (no controller?): the panel may stay on screen");
      return;
    }
    sleep_ms(HIDE_POLL_MS);
  }
  log_text("  panel hidden");
}

static int
zero_if_ours(uint64_t start, size_t len, const char *what, int (*is_ours)(const uint8_t *)) {
  static const uint8_t zeros[SLACK_SIZE];
  if (len > sizeof(g_scratch) || len > sizeof(zeros) || engine_read(RT(start), g_scratch, len) != 0) {
    return -1;
  }
  if (all_zero(g_scratch, len)) {
    log_text("  %s already zero", what);
    return 0;
  }
  if (!is_ours(g_scratch)) {
    set_error("the %s at %#llx is not ours: not zeroing it", what, (unsigned long long)start);
    return -1;
  }
  return write_checked(RT(start), zeros, len, what, 0);
}

static int
code_is_ours(const uint8_t *code) {
  return memcmp(code, g_loader_code, TRAMPOLINE_SIZE) == 0;
}

static int
data_is_ours(const uint8_t *data) {
  uint64_t magic;
  memcpy(&magic, data, sizeof(magic));
  return magic == LOADER_MAGIC || magic == RUNTIME_MAGIC;
}

int
install_uninstall(void) {
  uint8_t site[HOOK_LEN], ours[HOOK_LEN];
  uint64_t magic;
  hook_bytes(ours);
  if (engine_read(RT(HOOK_SITE), site, HOOK_LEN) != 0 || engine_u64(RT(SLACK_START), &magic) != 0) {
    return -1;
  }
  int stock = memcmp(site, HOOK_STOCK, HOOK_LEN) == 0;
  if (!stock && memcmp(site, ours, HOOK_LEN) != 0) {
    set_error("the hook site isn't ours or stock: nothing written");
    return -1;
  }
  if (magic == RUNTIME_MAGIC) {
    hide_panel();
  }
  if ((magic == RUNTIME_MAGIC || magic == LOADER_MAGIC) && set_entry(0, "entry = 0") != 0) {
    return -1;
  }
  if (!stock && write_checked(RT(HOOK_SITE), HOOK_STOCK, HOOK_LEN, "the stock prologue", 1) != 0) {
    return -1;
  }
  sleep_ms(SETTLE_MS);
  if (zero_if_ours(CODE_START, max_size(g_loader_code_len, g_runtime_code_len), "code", code_is_ours) != 0 ||
      zero_if_ours(SLACK_START, max_size(g_loader_data_len, g_runtime_data_len), "data", data_is_ours) != 0) {
    return -1;
  }
  log_text("uninstalled");
  return 0;
}
