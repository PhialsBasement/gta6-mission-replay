#include "mailbox_io.h"

#include <string.h>

#include "platform.h"
#include "text.h"

int
mailbox_status(struct runtime_mailbox *st) {
  memset(st, 0, sizeof(*st));
  if (target_read(MAILBOX_AT, st, STATUS_SIZE) != 0) {
    set_error("can't read the mailbox");
    return -1;
  }
  if (st->magic != RUNTIME_MAGIC) {
    set_error("no runtime mailbox (magic %#llx)", st->magic);
    return -1;
  }
  return 0;
}

int
mailbox_read(size_t off, void *buf, size_t len) {
  if (target_read(MAILBOX_AT + off, buf, len) != 0) {
    set_error("can't read the mailbox at +%#zx", off);
    return -1;
  }
  return 0;
}

int
mailbox_write(size_t off, const void *data, size_t len) {
  if (target_write(MAILBOX_AT + off, data, len) != 0) {
    set_error("can't write the mailbox at +%#zx", off);
    return -1;
  }
  return 0;
}

int
mailbox_store(size_t off, uint64_t value) {
  if (target_store_qword(MAILBOX_AT + off, value) != 0) {
    set_error("can't store into the mailbox at +%#zx", off);
    return -1;
  }
  return 0;
}

int
mailbox_set_lease(uint32_t until_frame) {
  return mailbox_store(MB_OFF(open_until), until_frame);
}

int
mailbox_request(uint32_t seq, const struct runtime_mailbox *req, size_t fields_end, size_t strings_end) {
  const uint8_t *raw = (const uint8_t *)req;
  size_t fields = MB_OFF(req_kind), strings = MB_OFF(title);
  if (mailbox_write(fields, raw + fields, fields_end - fields) != 0) {
    return -1;
  }
  if (strings_end > strings && mailbox_write(strings, raw + strings, strings_end - strings) != 0) {
    return -1;
  }
  return mailbox_store(MB_OFF(req_seq), seq);
}
