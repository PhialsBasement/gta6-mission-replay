/* The game process and its memory (target.c, kmem.c, livecode.c). The memory functions the core uses
 * are declared in core/platform.h. */
#ifndef GAME_H
#define GAME_H
#include <stdint.h>
#include <sys/types.h>

#include "platform.h"

/* GTA VI's process, re-found by title after it restarts; -1 when it is not running. */
pid_t target_pid(void);
/* Load address of its eboot; 0 when it is not running. */
uint64_t target_base(void);
/* Physical address the target's page tables map addr to; (unsigned long)-1 if unmapped. */
unsigned long target_phys(uint64_t addr);
#endif
