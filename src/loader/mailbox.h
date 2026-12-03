/* The loader stub's mailbox, shared by the stub (loader.c) and the payload, which feeds it the
 * movie and reads its progress. Changing it changes the stub: rebuild src/bin. */
#ifndef LOADER_MAILBOX_H
#define LOADER_MAILBOX_H

#define LOADER_MAGIC 0x3144414F4C554E4Dull   /* "MNULOAD1" */
#define LOADER_INVOKE_NOT_RUN 0xFFFFFFFFu
#define LOADER_STEP_COUNT 7                  /* S0..S6; state = LOADER_STEP_COUNT when done */
#define MOVIE_CAP 0x10000u                   /* the movie's room at the start of the block */

struct loader_mailbox {
	unsigned long long magic;               /* 0x00 LOADER_MAGIC */
	unsigned long long entry;               /* 0x08 runtime address of menu_frame; 0 = the trampoline skips it */
	unsigned int state;                     /* 0x10 the step to run next; STATE_DONE once all ran */
	unsigned int error;                     /* 0x14 0, or the failure code that stopped the loader */
	unsigned int movie_len;                 /* 0x18 set by the installer once the movie is in the block */
	unsigned int frames;                    /* 0x1C gated frames run */
	unsigned int last_frame;                /* 0x20 game frame counter at the last gated frame */
	unsigned int waited;                    /* 0x24 frames S4 waited for the view */
	unsigned long long block;               /* 0x28 S0 */
	unsigned int hash;                      /* 0x30 S1 */
	unsigned int slot;                      /* 0x34 S1 */
	unsigned long long store_entry;         /* 0x38 S1 */
	unsigned long long def;                 /* 0x40 S1 */
	unsigned long long view;                /* 0x48 S2 */
	unsigned long long scene;               /* 0x50 S3 */
	unsigned long long comp;                /* 0x58 S5 */
	unsigned long long root;                /* 0x60 S6 */
	unsigned int invoke;                    /* 0x68 S6: Invoke's bool, LOADER_INVOKE_NOT_RUN before */
	unsigned int out_kind;                  /* 0x6C S6: kind of the value Invoke returned */
	unsigned int result[LOADER_STEP_COUNT]; /* 0x70 per step: RESULT_* or a failure code */
};
_Static_assert(__builtin_offsetof(struct loader_mailbox, block) == 0x28, "mailbox layout");
_Static_assert(__builtin_offsetof(struct loader_mailbox, invoke) == 0x68, "mailbox layout");
_Static_assert(__builtin_offsetof(struct loader_mailbox, result) == 0x70, "mailbox layout");
_Static_assert(sizeof(struct loader_mailbox) == 0x90, "mailbox layout");

#endif
