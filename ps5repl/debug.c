/* ptrace on PS5 needs a debugger's auth id and capabilities; they are raised only for
 * the duration of each call and always restored. Adapted from CheatRunner (pt.c, GPL-3.0).
 */
#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "repl.h"

#define DEBUGGER_AUTHID 0x4800000000010003l
#define LOG_PATH "/data/ps5repl.log"

void
repl_log(const char *fmt, ...) {
  FILE *f = fopen(LOG_PATH, "a");
  if (!f) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fputc('\n', f);
  fclose(f);
}

int
dbg_ptrace(int request, pid_t pid, void *addr, int data) {
  static const uint8_t all_caps[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                       0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  pid_t me = getpid();
  uint8_t caps[16];
  uint64_t authid = kernel_get_ucred_authid(me);
  if (!authid || kernel_get_ucred_caps(me, caps)) {
    return -1;
  }
  if (kernel_set_ucred_authid(me, DEBUGGER_AUTHID)) {
    return -1;
  }
  int ret = -1;
  if (!kernel_set_ucred_caps(me, all_caps)) {
    ret = (int)syscall(SYS_ptrace, request, pid, addr, data);
  }
  kernel_set_ucred_authid(me, authid);
  kernel_set_ucred_caps(me, caps);
  return ret;
}
