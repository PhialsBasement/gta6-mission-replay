#include <sys/socket.h>
#include <sys/syscall.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "repl.h"

#define LOG_PATH "/data/ps5repl.log"
#define LINE_MAX_LEN 1024
#define RESP_CAP (1u << 20)
#define CLIENTS_MAX 8
#define RECV_CHUNK 512
/* A new instance asks the running one to exit, then waits this long for the port. */
#define TAKEOVER_WAIT_MS 5000
#define TAKEOVER_STEP_MS 100
#define BANNER "ps5repl (PS5 debug REPL)\ntype 'help' for commands\n> "

typedef const Command *(*TableFn)(int *count);
static const TableFn g_tables[] = {mem_commands, scan_commands, write_commands, watch_commands, notif_commands, gta_commands};
#define TABLE_COUNT (int)(sizeof(g_tables) / sizeof(g_tables[0]))

typedef struct {
  int fd;
  char line[LINE_MAX_LEN];
  size_t used;
} Client;

enum { KEEP = 0, HANG_UP = 1, EXIT_SERVER = 2 };

/* Startup and fatal errors only; a payload's stdout is not visible. err = 0 omits errno. */
static void
log_line(const char *what, int err) {
  FILE *f = fopen(LOG_PATH, "a");
  if (!f) {
    return;
  }
  if (err) {
    fprintf(f, "%s (errno %d)\n", what, err);
  } else {
    fprintf(f, "%s\n", what);
  }
  fclose(f);
}

static void
cmd_help(Resp *r) {
  rappend(r, "commands (all addresses are hex):\n");
  for (int t = 0; t < TABLE_COUNT; t++) {
    int n;
    const Command *cmds = g_tables[t](&n);
    for (int i = 0; i < n; i++) {
      rappend(r, "  %-8s %s\n", cmds[i].name, cmds[i].usage);
    }
  }
  rappend(r, "  %-8s %s\n  %-8s %s\n  %-8s %s\n", "help", "this message", "quit", "close the connection",
          "shutdown", "stop this ps5repl (a newly started one sends this)");
}

static void
dispatch(Resp *r, char *line) {
  char *name = line + strspn(line, " ");
  char *args = name + strcspn(name, " ");
  if (*args) {
    *args++ = 0;
    args += strspn(args, " ");
  }
  if (!*name) {
    return;
  }
  if (!strcmp(name, "help")) {
    cmd_help(r);
    return;
  }
  for (int t = 0; t < TABLE_COUNT; t++) {
    int n;
    const Command *cmds = g_tables[t](&n);
    for (int i = 0; i < n; i++) {
      if (!strcmp(name, cmds[i].name)) {
        cmds[i].fn(r, args);
        return;
      }
    }
  }
  rappend(r, "unknown command: %s (try help)\n", name);
}

static int
send_all(int fd, const char *buf, size_t len) {
  for (size_t off = 0; off < len;) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) {
      return -1;
    }
    off += (size_t)n;
  }
  return 0;
}

/* Runs one command line and sends its reply and the prompt. */
static int
handle_line(int fd, char *line) {
  line[strcspn(line, "\r")] = 0;
  if (!strcmp(line, "quit") || !strcmp(line, "shutdown")) {
    send_all(fd, "bye\n", 4);
    return strcmp(line, "quit") ? EXIT_SERVER : HANG_UP;
  }
  Resp r;
  resp_init(&r, RESP_CAP);
  if (!r.buf) {
    return send_all(fd, "out of memory\n> ", 16) ? HANG_UP : KEEP;
  }
  dispatch(&r, line);
  if (r.truncated) {
    r.truncated = 0;
    r.len = r.len > r.cap - 16 ? r.cap - 16 : r.len;
    rappend(&r, "[truncated]\n");
  }
  int rc = send_all(fd, r.buf, r.len);
  resp_free(&r);
  return rc == 0 && send_all(fd, "> ", 2) == 0 ? KEEP : HANG_UP;
}

/* Feeds received bytes to a client's line buffer, running each complete line. */
static int
client_feed(Client *c, const char *data, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (data[i] != '\n') {
      if (c->used < sizeof(c->line) - 1) {
        c->line[c->used++] = data[i];
      }
      continue;
    }
    c->line[c->used] = 0;
    c->used = 0;
    int rc = handle_line(c->fd, c->line);
    if (rc != KEEP) {
      return rc;
    }
  }
  return KEEP;
}

static void
client_accept(int srv, Client *clients) {
  int fd = accept(srv, NULL, NULL);
  if (fd < 0) {
    return;
  }
  for (int i = 0; i < CLIENTS_MAX; i++) {
    if (clients[i].fd < 0) {
      int one = 1; /* reply and prompt go out as two sends; don't let Nagle hold the prompt */
      setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      clients[i].fd = fd;
      clients[i].used = 0;
      if (send_all(fd, BANNER, strlen(BANNER)) != 0) {
        close(fd);
        clients[i].fd = -1;
      }
      return;
    }
  }
  send_all(fd, "busy\n", 5);
  close(fd);
}

/* Serves every client from one thread until a client sends `shutdown`. */
static void
serve(int srv) {
  Client clients[CLIENTS_MAX];
  for (int i = 0; i < CLIENTS_MAX; i++) {
    clients[i].fd = -1;
  }
  for (int stop = 0; !stop;) {
    struct pollfd pfd[CLIENTS_MAX + 1] = {{.fd = srv, .events = POLLIN}};
    for (int i = 0; i < CLIENTS_MAX; i++) {
      pfd[i + 1] = (struct pollfd){.fd = clients[i].fd, .events = POLLIN};
    }
    if (poll(pfd, CLIENTS_MAX + 1, -1) < 0) {
      if (errno == EINTR) {
        continue;
      }
      log_line("ps5repl: poll failed", errno);
      break;
    }
    if (pfd[0].revents & POLLIN) {
      client_accept(srv, clients);
    }
    for (int i = 0; i < CLIENTS_MAX && !stop; i++) {
      if (clients[i].fd < 0 || !pfd[i + 1].revents) {
        continue;
      }
      char buf[RECV_CHUNK];
      ssize_t n = recv(clients[i].fd, buf, sizeof(buf), 0);
      int rc = n > 0 ? client_feed(&clients[i], buf, (size_t)n) : HANG_UP;
      if (rc == HANG_UP) {
        close(clients[i].fd);
        clients[i].fd = -1;
      }
      stop = rc == EXIT_SERVER;
    }
  }
  for (int i = 0; i < CLIENTS_MAX; i++) {
    if (clients[i].fd >= 0) {
      close(clients[i].fd);
    }
  }
}

/* Listening socket on REPL_PORT, or -1 with errno set. */
static int
open_listener(void) {
  int srv = socket(AF_INET, SOCK_STREAM, 0);
  if (srv < 0) {
    return -1;
  }
  int one = 1;
  struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(REPL_PORT)};
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0 ||
      bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(srv, 4) != 0) {
    int err = errno;
    close(srv);
    errno = err;
    return -1;
  }
  return srv;
}

/* Asks an already running ps5repl to exit; it answers "bye" and closes its port. */
static void
ask_running_to_exit(void) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(REPL_PORT)};
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    if (fd >= 0) {
      close(fd);
    }
    return;
  }
  send_all(fd, "shutdown\n", 9);
  char buf[256];
  while (recv(fd, buf, sizeof(buf), 0) > 0) {
    /* drain the banner and "bye" until it hangs up */
  }
  close(fd);
}

/* Takes the port over from an older instance if one holds it. */
static int
claim_port(void) {
  int srv = open_listener();
  if (srv >= 0 || errno != EADDRINUSE) {
    return srv;
  }
  log_line("ps5repl: port in use, asking the running instance to exit", 0);
  ask_running_to_exit();
  for (int waited = 0; waited < TAKEOVER_WAIT_MS; waited += TAKEOVER_STEP_MS) {
    usleep(TAKEOVER_STEP_MS * 1000);
    if ((srv = open_listener()) >= 0) {
      return srv;
    }
  }
  return -1;
}

int
main(void) {
  /* Name shown in process lists (Payload Manager reads it) instead of payload.elf. */
  syscall(SYS_thr_set_name, -1, "ps5repl.elf");
  signal(SIGPIPE, SIG_IGN);
  log_line("ps5repl: started", 0);
  int srv = claim_port();
  if (srv < 0) {
    log_line("ps5repl: cannot listen", errno);
    return 1;
  }
  log_line("ps5repl: listening", 0);
  serve(srv);
  close(srv);
  log_line("ps5repl: shut down", 0);
  return 0;
}
