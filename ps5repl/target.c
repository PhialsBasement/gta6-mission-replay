#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "repl.h"

#define DEFAULT_TITLE "PPSA38500"
#define TITLE_LEN 9

/* Layout as used by CheatRunner, which finds games with it on this firmware: title at +0x10. */
typedef struct app_info {
  uint32_t app_id;
  uint64_t unknown1;
  char title_id[14];
  char unknown2[0x3c];
} app_info_t;

int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static char g_title[TITLE_LEN + 1] = DEFAULT_TITLE;
static pid_t g_pid = -1;
static int g_fixed_pid; /* chosen by pid: never re-found by title */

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
  g_pid = g_fixed_pid ? -1 : find_pid_by_title(g_title);
  return g_pid;
}

int
target_select(const char *title_or_pid, char *err, size_t err_size) {
  uint64_t pid;
  if (strlen(title_or_pid) == TITLE_LEN && !parse_hex(title_or_pid, &pid)) {
    snprintf(g_title, sizeof(g_title), "%s", title_or_pid);
    g_fixed_pid = 0;
    g_pid = -1;
    return 0;
  }
  /* A pid is given in decimal, like everywhere else on the system. */
  char *end = NULL;
  long v = strtol(title_or_pid, &end, 10);
  if (end == title_or_pid || *end || v <= 0 || kill((pid_t)v, 0) != 0) {
    snprintf(err, err_size, "no such title (9 chars, e.g. PPSA38500) or live pid: %s", title_or_pid);
    return -1;
  }
  g_title[0] = 0;
  g_fixed_pid = 1;
  g_pid = (pid_t)v;
  return 0;
}

const char *
target_title(void) {
  return g_title[0] ? g_title : "(by pid)";
}

uint64_t
target_base(void) {
  pid_t pid = target_pid();
  return pid > 0 ? (uint64_t)kernel_dynlib_mapbase_addr(pid, 0) : 0;
}

int
target_regions(Region *out, int max) {
  pid_t pid = target_pid();
  if (pid <= 0) {
    return 0;
  }
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid};
  size_t len = 0;
  if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0) {
    return 0;
  }
  len += len / 4; /* the map can grow between the two calls */
  uint8_t *buf = malloc(len);
  if (!buf || sysctl(mib, 4, buf, &len, NULL, 0) != 0) {
    free(buf);
    return 0;
  }
  int n = 0;
  for (uint8_t *p = buf; n < max && p + sizeof(int) <= buf + len;) {
    struct kinfo_vmentry *e = (struct kinfo_vmentry *)p;
    if (e->kve_structsize <= 0 || (size_t)e->kve_structsize > (size_t)(buf + len - p)) {
      break;
    }
    p += e->kve_structsize;
    if (!(e->kve_protection & KVME_PROT_READ)) {
      continue;
    }
    Region *r = &out[n++];
    r->start = e->kve_start;
    r->end = e->kve_end;
    r->prot = e->kve_protection;
    snprintf(r->path, sizeof(r->path), "%s", e->kve_path);
  }
  free(buf);
  return n;
}

int
target_read(uint64_t addr, void *buf, size_t len) {
  pid_t pid = target_pid();
  if (pid <= 0) {
    return -1;
  }
  return mdbg_copyout(pid, (intptr_t)addr, buf, len) == 0 ? 0 : -1;
}
