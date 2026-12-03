/* The runtime stub's mailbox in the game's memory. Sequence and lease fields are written with one
 * aligned 8-byte store each, so the stub never sees half of one. All return 0, or -1 with last_error(). */
#ifndef MAILBOX_IO_H
#define MAILBOX_IO_H
#include <stddef.h>
#include <stdint.h>

#include "addresses.h"
#include "runtime/mailbox.h"

#define MAILBOX_AT RT(SLACK_START)
#define MB_OFF(field) offsetof(struct runtime_mailbox, field)
#define STATUS_SIZE 0x100                   /* what each poll reads: the stub's half and the driver's fields */

/* The first STATUS_SIZE bytes (the rest zeroed); -1 unless the magic is the runtime stub's. */
int mailbox_status(struct runtime_mailbox *st);
int mailbox_read(size_t off, void *buf, size_t len);
int mailbox_write(size_t off, const void *data, size_t len);
int mailbox_store(size_t off, uint64_t value);
/* open_until: input is hidden while this frame is ahead of the game's; 0 gives the pad back. */
int mailbox_set_lease(uint32_t until_frame);
/* A UI request: req's fields from req_kind up to fields_end and its strings from title up to strings_end,
 * then the sequence last. */
int mailbox_request(uint32_t seq, const struct runtime_mailbox *req, size_t fields_end, size_t strings_end);
#endif
