/* The runtime stub's mailbox, shared by the stub (runtime.c) and the payload, which reads and
 * writes it in the game's memory. Changing it changes the stub: rebuild src/bin. */
#ifndef RUNTIME_MAILBOX_H
#define RUNTIME_MAILBOX_H

#define PAD_AXIS_COUNT 6
#define BUTTON_COUNT 16
/* The driver renews open_until every poll; a stale or bad value hides input at most this long */
#define OPEN_MAX_FRAMES 300u

#define RESULT_OK 1
/* Failure codes: 0x2000 UI requests, 0x3000 call requests */
#define FAIL_KIND          0x2001
#define FAIL_VIEW          0x2002
#define FAIL_VIEW_NOT_READY 0x2003
#define FAIL_MOVIE         0x2004
#define FAIL_ROOT          0x2005
#define FAIL_ROOT_CLASS    0x2006
#define FAIL_ROOT_SLOT     0x2007
#define FAIL_MGR           0x2008
#define FAIL_CALL_FALSE    0x2009
#define FAIL_COMP          0x200A
#define FAIL_DRAW_LIST     0x200B
#define FAIL_CALL_RANGE    0x3001

/* UI request kinds */
enum { REQ_SET = 1, REQ_HIDE = 2, REQ_SET_NUMBER = 3, REQ_REGISTER = 4, REQ_UNREGISTER = 5 };

#define RUNTIME_MAGIC 0x594C504552554E4Dull  /* "MNUREPLY" */

/* Driver strings: fixed buffers, the stub ends each with a NUL before use */
#define TITLE_CAP 64
#define SEARCH_CAP 64
#define COUNTER_CAP 16
#define PATH_CAP 48
#define DESCRIPTION_CAP 304
#define ROWS_CAP 1280

/* Each part is written by one side only, and no qword holds bytes of both. */
struct runtime_mailbox {
	/* 0x000 stub-written */
	unsigned long long magic;                   /* 0x000 RUNTIME_MAGIC */
	unsigned long long entry;                   /* 0x008 runtime menu_frame; 0 = the trampoline skips it (install) */
	unsigned int frames;                        /* 0x010 gated frames */
	unsigned int last_frame;                    /* 0x014 game frame counter at the last gated frame */
	unsigned int mask;                          /* 0x018 first pad's button mask, before any masking */
	unsigned int prev_mask;                     /* 0x01C mask at the gated frame before */
	unsigned int axes[PAD_AXIS_COUNT];          /* 0x020 first pad's floats +0x38..+0x4F, raw bits */
	unsigned char presses[BUTTON_COUNT];        /* 0x038 rising edges per mask bit, mod 256 */
	unsigned int combo_presses;                 /* 0x048 rising edges of OPEN_COMBO all held */
	unsigned int masked_calls;                  /* 0x04C Emit calls whose input was hidden for the open menu */
	unsigned int done_seq;                      /* 0x050 the last UI request run */
	unsigned int req_result;                    /* 0x054 its RESULT_OK or failure code */
	unsigned int req_out;                       /* 0x058 Invoke/SetVariable bool; for register: 1 = added */
	unsigned int req_out_kind;                  /* 0x05C kind of the value Invoke returned */
	unsigned int call_done;                     /* 0x060 the last call request run */
	unsigned int call_result;                   /* 0x064 RESULT_OK or FAIL_CALL_RANGE */
	unsigned long long call_rax;                /* 0x068 what the call returned */
	unsigned long long reserved0[2];            /* 0x070 */
	/* 0x080 objects the loader built (install copies them from the loader's mailbox) */
	unsigned long long view;                    /* 0x080 */
	unsigned long long scene;                   /* 0x088 informational */
	unsigned long long comp;                    /* 0x090 */
	unsigned long long reserved1[3];            /* 0x098 */
	/* 0x0B0 driver-written */
	unsigned long long open_until;              /* 0x0B0 low u32: input is hidden while this frame is ahead */
	unsigned long long req_seq;                 /* 0x0B8 low u32; written last, with one qword store */
	unsigned int req_kind;                      /* 0x0C0 REQ_* */
	unsigned int req_search_null;               /* 0x0C4 viper_set: search argument is null */
	int req_highlighted;                        /* 0x0C8 viper_set: highlighted row or -1 */
	unsigned int reserved2;                     /* 0x0CC */
	unsigned long long req_number;              /* 0x0D0 REQ_SET_NUMBER: f64 bits */
	unsigned long long call_seq;                /* 0x0D8 low u32; written last, with one qword store */
	unsigned long long call_fn;                 /* 0x0E0 runtime address, inside the eboot's code */
	unsigned long long call_args[6];            /* 0x0E8 */
	unsigned long long reserved3[1];            /* 0x118 */
	char title[TITLE_CAP];                      /* 0x120 */
	char search[SEARCH_CAP];                    /* 0x160 */
	char counter[COUNTER_CAP];                  /* 0x1A0 */
	char path[PATH_CAP];                        /* 0x1B0 REQ_SET_NUMBER variable path */
	char description[DESCRIPTION_CAP];          /* 0x1E0 */
	char rows[ROWS_CAP];                        /* 0x310 */
	unsigned long long native_area[16];         /* 0x810 driver-written: a native's context and args; the stub never reads it */
};
_Static_assert(__builtin_offsetof(struct runtime_mailbox, presses) == 0x38, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, call_rax) == 0x68, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, view) == 0x80, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, open_until) == 0xB0, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, call_args) == 0xE8, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, title) == 0x120, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, rows) == 0x310, "mailbox layout");
_Static_assert(__builtin_offsetof(struct runtime_mailbox, native_area) == 0x810, "mailbox layout");
_Static_assert(sizeof(struct runtime_mailbox) == 0x890, "mailbox layout");

#endif
