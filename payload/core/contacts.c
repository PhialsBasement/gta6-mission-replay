#include "contacts.h"

#include "engine.h"
#include "platform.h"
#include "text.h"

int
contact_set_unavailable(uint32_t key, int value) {
  uint64_t ext;
  uint8_t now, after, wanted = (uint8_t)value;
  if (value != 0 && value != 1) {
    set_error("contact value %d", value);
    return -1;
  }
  int found = engine_contact_ext(key, &ext);
  if (found <= 0) {
    if (found == 0) {
      set_error("contact %08x has no state object", key);
    }
    return -1;
  }
  if (engine_read(ext + EXT_BUSY, &now, 1) != 0) {
    return -1;
  }
  if (now != 1 - value) {
    set_error("contact %08x +0x12 reads %d, expected %d; nothing written", key, now, 1 - value);
    return -1;
  }
  if (target_write(ext + EXT_BUSY, &wanted, 1) != 0 || engine_read(ext + EXT_BUSY, &after, 1) != 0) {
    set_error("contact %08x: the write failed", key);
    return -1;
  }
  if (after != wanted) {
    set_error("contact %08x +0x12 reads %d after writing %d", key, after, value);
    return -1;
  }
  return 0;
}
