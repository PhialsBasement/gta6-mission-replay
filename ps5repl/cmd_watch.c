/* watch: hardware watchpoint on every thread of the target, to find the code that reads,
 * writes or executes an address. The game runs normally between hits; on return the
 * watchpoint is cleared on every thread and the process is detached, whatever happened.
 *
 * The server is single-threaded: other clients wait until a watch finishes.
 */
#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <machine/reg.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "repl.h"

#define THREADS_MAX 1024
#define SITES_MAX 32
#define HITS_DEFAULT 16
#define SECONDS_DEFAULT 5
#define SECONDS_MAX 30
#define WAIT_STEP_US 1000
#define STOP_WAIT_MS 2000

/* DR7: local enable for slot 0, then its access type and length fields. */
#define DR7_L0 0x1ul
#define DR7_RW0_SHIFT 16
#define DR7_LEN0_SHIFT 18
#define DR6_B0 0x1ul
/* Not a DR7 value: marks a dry run, which arms nothing. */
#define DR7_DRY_RUN (1ul << 63)
/* In a dry run the address marks code: a thread whose stack holds a return address within
 * MARK_SPAN bytes after it is the thread of interest (reported if the game hangs). */
#define MARK_SPAN 0x400
#define STACK_SCAN_QWORDS 512
#define STACK_REPORT_QWORDS 48

typedef struct {
  uint64_t rip;
  int count;
  struct reg regs; /* registers at the first hit */
} Site;

typedef struct {
  pid_t pid;
  lwpid_t threads[THREADS_MAX];
  int nthreads;
  Site sites[SITES_MAX];
  int nsites;
  int hits;
  int stop_sig;            /* the fault signal that ended the watch, 0 if none */
  int caught;              /* a thread was caught: by a fault, or on the mark at timeout */
  lwpid_t caught_lwp;
  struct reg caught_regs;
  uint64_t caught_stack[STACK_REPORT_QWORDS];
} Watch;

static double
now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* DR7 value for slot 0; 0 for an unsupported kind or length. */
static uint64_t
dr7_for(char kind, uint64_t len) {
  uint64_t rw, ln;
  switch (kind) {
  case 'x': rw = 0; break;
  case 'w': rw = 1; break;
  case 'r': rw = 3; break; /* x86 has no read-only watch: read or write */
  case 'n': return DR7_DRY_RUN; /* attach and resume without a watchpoint */
  default: return 0;
  }
  switch (len) {
  case 1: ln = 0; break;
  case 2: ln = 1; break;
  case 4: ln = 3; break;
  case 8: ln = 2; break;
  default: return 0;
  }
  if (kind == 'x') {
    ln = 0; /* execute breakpoints must use length 1 */
  }
  return DR7_L0 | rw << DR7_RW0_SHIFT | ln << DR7_LEN0_SHIFT;
}

static int
load_threads(Watch *w) {
  int n = dbg_ptrace(PT_GETNUMLWPS, w->pid, NULL, 0);
  if (n <= 0) {
    return -1;
  }
  if (n > THREADS_MAX) {
    n = THREADS_MAX;
  }
  w->nthreads = dbg_ptrace(PT_GETLWPLIST, w->pid, w->threads, n);
  repl_log("watch: %d threads, list returned %d", n, w->nthreads);
  return w->nthreads > 0 ? 0 : -1;
}

/* Sets slot 0 on every thread (dr7 = 0 clears it); returns the number of threads set. */
static int
arm_all(Watch *w, uint64_t addr, uint64_t dr7) {
  int ok = 0;
  for (int i = 0; i < w->nthreads; i++) {
    struct dbreg d;
    if (dbg_ptrace(PT_GETDBREGS, w->threads[i], &d, 0) != 0) {
      continue;
    }
    d.dr[0] = dr7 ? addr : 0;
    d.dr[6] = 0;
    d.dr[7] = dr7;
    int rc = dbg_ptrace(PT_SETDBREGS, w->threads[i], &d, 0);
    if (i == 0) {
      repl_log("watch: SETDBREGS lwp %d dr7 %lx -> %d", (int)w->threads[i], (unsigned long)dr7, rc);
    }
    ok += rc == 0;
  }
  return ok;
}

static void
record_hit(Watch *w, lwpid_t lwp) {
  struct reg regs;
  struct dbreg d;
  if (dbg_ptrace(PT_GETREGS, lwp, &regs, 0) != 0) {
    return;
  }
  if (dbg_ptrace(PT_GETDBREGS, lwp, &d, 0) == 0) {
    d.dr[6] = 0; /* acknowledge, so the next hit is reported afresh */
    dbg_ptrace(PT_SETDBREGS, lwp, &d, 0);
  }
  w->hits++;
  for (int i = 0; i < w->nsites; i++) {
    if (w->sites[i].rip == (uint64_t)regs.r_rip) {
      w->sites[i].count++;
      return;
    }
  }
  if (w->nsites < SITES_MAX) {
    w->sites[w->nsites++] = (Site){.rip = (uint64_t)regs.r_rip, .count = 1, .regs = regs};
  }
}

static uint64_t
read_qword(pid_t pid, uint64_t addr) {
  uint32_t lo = (uint32_t)dbg_ptrace(PT_READ_D, pid, (void *)addr, 0);
  uint32_t hi = (uint32_t)dbg_ptrace(PT_READ_D, pid, (void *)(addr + 4), 0);
  return (uint64_t)hi << 32 | lo;
}

static void
catch_thread(Watch *w, lwpid_t lwp, const struct reg *regs) {
  w->caught = 1;
  w->caught_lwp = lwp;
  w->caught_regs = *regs;
  for (int i = 0; i < STACK_REPORT_QWORDS; i++) {
    w->caught_stack[i] = read_qword(w->pid, regs->r_rsp + 8ul * i);
  }
}

static int
is_fault(int sig) {
  return sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGABRT;
}

/* Finds the thread whose stack holds a return address in [mark, mark + MARK_SPAN). */
static void
catch_marked_thread(Watch *w, uint64_t mark) {
  for (int i = 0; i < w->nthreads; i++) {
    struct reg regs;
    if (dbg_ptrace(PT_GETREGS, w->threads[i], &regs, 0) != 0) {
      continue;
    }
    for (int k = 0; k < STACK_SCAN_QWORDS; k++) {
      uint64_t v = read_qword(w->pid, regs.r_rsp + 8ul * k);
      if (v >= mark && v < mark + MARK_SPAN) {
        catch_thread(w, w->threads[i], &regs);
        return;
      }
    }
  }
}

/* Waits for the process to stop; returns the stop signal, 0 on timeout, -1 if it is gone. */
static int
wait_stop(pid_t pid, double deadline) {
  while (now_s() < deadline) {
    int status;
    pid_t got = waitpid(pid, &status, WNOHANG);
    if (got == pid) {
      return WIFSTOPPED(status) ? WSTOPSIG(status) : -1;
    }
    if (got < 0) {
      return -1;
    }
    usleep(WAIT_STEP_US);
  }
  return 0;
}

/* Runs the process, recording hits until the hit limit or the deadline; leaves it stopped. */
static void
collect(Watch *w, int max_hits, double deadline) {
  int pass_sig = 0;
  while (w->hits < max_hits) {
    repl_log("watch: continue (pass sig %d)", pass_sig);
    int crc = dbg_ptrace(PT_CONTINUE, w->pid, (void *)1, pass_sig);
    repl_log("watch: continue -> %d", crc);
    if (crc != 0) {
      return;
    }
    int sig = wait_stop(w->pid, deadline);
    repl_log("watch: stop sig %d (hits so far %d)", sig, w->hits);
    if (sig == 0) {
      kill(w->pid, SIGSTOP); /* time is up: stop it so the watchpoint can be cleared */
      wait_stop(w->pid, now_s() + STOP_WAIT_MS / 1000.0);
      return;
    }
    if (sig < 0) {
      return;
    }
    struct ptrace_lwpinfo info;
    memset(&info, 0, sizeof(info));
    dbg_ptrace(PT_LWPINFO, w->pid, &info, sizeof(info));
    pass_sig = 0;
    if (is_fault(sig)) {
      struct reg regs;
      w->stop_sig = sig;
      if (dbg_ptrace(PT_GETREGS, info.pl_lwpid, &regs, 0) == 0) {
        catch_thread(w, info.pl_lwpid, &regs);
      }
      return; /* left stopped; after detach the fault repeats and the game crashes as it would */
    }
    if (sig == SIGTRAP) {
      record_hit(w, info.pl_lwpid);
      repl_log("watch: hit lwp %d", (int)info.pl_lwpid);
    } else if (sig != SIGSTOP) {
      pass_sig = sig; /* the game's own signal: hand it back */
    }
  }
}

static void
report(Resp *r, const Watch *w, uint64_t base) {
  rappend(r, "%d hits at %d code sites:\n", w->hits, w->nsites);
  for (int i = 0; i < w->nsites; i++) {
    const Site *s = &w->sites[i];
    const struct reg *g = &s->regs;
    rappend(r, "  rip 0x%lx (base+0x%lx) x%d\n", (unsigned long)s->rip, (unsigned long)(s->rip - base), s->count);
    rappend(r, "    rax %lx rbx %lx rcx %lx rdx %lx rsi %lx rdi %lx\n", g->r_rax, g->r_rbx, g->r_rcx, g->r_rdx,
            g->r_rsi, g->r_rdi);
    rappend(r, "    rbp %lx rsp %lx r8 %lx r9 %lx r12 %lx r13 %lx r14 %lx r15 %lx\n", g->r_rbp, g->r_rsp, g->r_r8,
            g->r_r9, g->r_r12, g->r_r13, g->r_r14, g->r_r15);
  }
  rappend(r, "(x86 reports data watch hits after the access: rip is the next instruction)\n");
  if (!w->caught) {
    return;
  }
  const struct reg *g = &w->caught_regs;
  rappend(r, "%s lwp %d: rip 0x%lx (base+0x%lx)\n", w->stop_sig ? "fault" : "marked thread at timeout",
          (int)w->caught_lwp, (unsigned long)g->r_rip, (unsigned long)(g->r_rip - base));
  if (w->stop_sig) {
    rappend(r, "  signal %d\n", w->stop_sig);
  }
  rappend(r, "  rax %lx rbx %lx rcx %lx rdx %lx rsi %lx rdi %lx\n", g->r_rax, g->r_rbx, g->r_rcx, g->r_rdx,
          g->r_rsi, g->r_rdi);
  rappend(r, "  rbp %lx rsp %lx r8 %lx r9 %lx r10 %lx r11 %lx r12 %lx r13 %lx r14 %lx r15 %lx\n", g->r_rbp,
          g->r_rsp, g->r_r8, g->r_r9, g->r_r10, g->r_r11, g->r_r12, g->r_r13, g->r_r14, g->r_r15);
  rappend(r, "  stack:");
  for (int i = 0; i < STACK_REPORT_QWORDS; i++) {
    rappend(r, "%s %lx", i % 8 ? "" : "\n   ", (unsigned long)w->caught_stack[i]);
  }
  rappend(r, "\n");
}

static void
cmd_watch(Resp *r, const char *args) {
  char as[64] = {0}, kind[8] = {0};
  uint64_t addr, len = 4;
  int max_hits = HITS_DEFAULT, seconds = SECONDS_DEFAULT;
  int got = sscanf(args, "%63s %7s %lu %d %d", as, kind, (unsigned long *)&len, &max_hits, &seconds);
  uint64_t dr7 = got >= 2 ? dr7_for(kind[0], len) : 0;
  if (got < 2 || !parse_hex(as, &addr) || !dr7 || max_hits < 1 || seconds < 1 || seconds > SECONDS_MAX) {
    rappend(r, "usage: watch <addr> <r|w|x> [len 1|2|4|8, default 4] (n = dry run) [hits, default %d] [seconds 1-%d, default %d]\n",
            HITS_DEFAULT, SECONDS_MAX, SECONDS_DEFAULT);
    return;
  }
  if (kind[0] != 'x' && addr % len) {
    rappend(r, "address must be aligned to the length\n");
    return;
  }
  Watch *w = calloc(1, sizeof(*w));
  if (!w) {
    rappend(r, "out of memory\n");
    return;
  }
  w->pid = target_pid();
  uint64_t base = target_base();
  repl_log("watch: attach pid %d addr %lx", (int)w->pid, (unsigned long)addr);
  if (w->pid <= 0 || dbg_ptrace(PT_ATTACH, w->pid, NULL, 0) != 0) {
    repl_log("watch: attach failed");
    rappend(r, "cannot attach (no target, or ptrace refused)\n");
    free(w);
    return;
  }
  int first = wait_stop(w->pid, now_s() + STOP_WAIT_MS / 1000.0);
  repl_log("watch: attached, first stop sig %d", first);
  if (first > 0 && load_threads(w) == 0) {
    int armed = dr7 == DR7_DRY_RUN ? w->nthreads : arm_all(w, addr, dr7);
    rappend(r, "watching 0x%lx (%c, %lu bytes) on %d/%d threads for up to %d s\n", (unsigned long)addr, kind[0],
            (unsigned long)len, armed, w->nthreads, seconds);
    if (armed > 0) {
      collect(w, max_hits, now_s() + seconds);
    }
    if (dr7 == DR7_DRY_RUN && !w->caught) {
      catch_marked_thread(w, addr);
    }
    repl_log("watch: clearing (%d hits)", w->hits);
    if (dr7 != DR7_DRY_RUN) {
      arm_all(w, addr, 0);
    }
    report(r, w, base);
  } else {
    rappend(r, "attached but the process did not stop; detaching\n");
  }
  int drc = dbg_ptrace(PT_DETACH, w->pid, (void *)1, 0);
  repl_log("watch: detach -> %d", drc);
  free(w);
}

static const Command g_watch[] = {
    {"watch", cmd_watch, "<addr> <r|w|x> [len] [hits] [secs]  hardware watchpoint, lists code that hits it"},
};

const Command *
watch_commands(int *count) {
  *count = (int)(sizeof(g_watch) / sizeof(g_watch[0]));
  return g_watch;
}
