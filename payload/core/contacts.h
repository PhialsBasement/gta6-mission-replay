/* The one memory write the replay makes outside the call slot: a contact's "unavailable" byte (state
 * object +0x12), which the contact condition fails on. */
#ifndef CONTACTS_H
#define CONTACTS_H
#include <stdint.h>

/* Sets +0x12 to value (0 or 1). The state object is found by key and checked by class and owner, it must
 * read the other value now, and it is read back. 0, or -1 with last_error(). */
int contact_set_unavailable(uint32_t key, int value);
#endif
