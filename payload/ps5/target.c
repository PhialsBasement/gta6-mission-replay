/* The game process: found by title, re-found after it restarts. Read through mdbg.
 * From True-GTA (src/target.c, GPL-3.0, same author), unchanged apart from the includes.
 */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "game.h"

#define GAME_TITLE "PPSA38500"
#define TITLE_LEN 9

/* Layout as used by CheatRunner, which finds games with it on this firmware: title at +0x10. */
typedef struct app_info {
  uint32_t app_id;
  uint64_t unknown1;
  char title_id[14];
  char unknown2[0x3c];
} app_info_t;

int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static pid_t g_pid = -1;

static pid_t
find_pid_by_title(const char *title) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  size_t size = 0;
  if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0) {
    return -1;
  }
  uint8_t *buf = malloc(size);
  if (!buf) {
    return -1;
  }
  pid_t found = -1;
  if (sysctl(mib, 4, buf, &size, NULL, 0) == 0) {
    for (uint8_t *p = buf; p + sizeof(int) <= buf + size;) {
      struct kinfo_proc *ki = (struct kinfo_proc *)p;
      if (ki->ki_structsize <= 0) {
        break;
      }
      p += ki->ki_structsize;
      app_info_t info;
      memset(&info, 0, sizeof(info));
      if (sceKernelGetAppInfo(ki->ki_pid, &info) == 0 && strncmp(info.title_id, title, TITLE_LEN) == 0) {
        found = ki->ki_pid;
        break;
      }
    }
  }
  free(buf);
  return found;
}

pid_t
target_pid(void) {
  if (g_pid > 0 && kill(g_pid, 0) == 0) {
    return g_pid;
  }
  g_pid = find_pid_by_title(GAME_TITLE);
  return g_pid;
}

uint64_t
target_base(void) {
  pid_t pid = target_pid();
  return pid > 0 ? (uint64_t)kernel_dynlib_mapbase_addr(pid, 0) : 0;
}

int
target_read(uint64_t addr, void *buf, size_t len) {
  pid_t pid = target_pid();
  if (pid <= 0) {
    return -1;
  }
  return mdbg_copyout(pid, (intptr_t)addr, buf, len) == 0 ? 0 : -1;
}
