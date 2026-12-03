#include "instance.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "platform.h"

#define INSTANCE_PORT 9893                  /* loopback only: nothing outside the console can reach it */
#define QUIT_LINE "quit\n"
#define TAKEOVER_WAIT_MS 15000              /* the old copy hides the menu before it lets go */
#define TAKEOVER_STEP_MS 100
#define REPLY_TIMEOUT_S 1

static int g_listener = -1;
static int g_quit;

static struct sockaddr_in
loopback(void) {
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(INSTANCE_PORT);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return addr;
}

static int
open_listener(void) {
  struct sockaddr_in addr = loopback();
  int one = 1;
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }
  if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0 ||
      bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 2) != 0 ||
      fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
    int err = errno;
    close(fd);
    errno = err;
    return -1;
  }
  return fd;
}

/* Asks the running copy to quit; it closes the connection when it has. */
static void
ask_running_to_quit(void) {
  struct sockaddr_in addr = loopback();
  struct timeval timeout = {REPLY_TIMEOUT_S, 0};
  char buf[16];
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return;
  }
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    send(fd, QUIT_LINE, strlen(QUIT_LINE), 0);
    recv(fd, buf, sizeof(buf), 0);
  }
  close(fd);
}

static int
claim(void) {
  int fd = open_listener();
  if (fd >= 0 || errno != EADDRINUSE) {
    return fd;
  }
  log_text("another copy is running: asking it to quit");
  ask_running_to_quit();
  for (int waited = 0; waited < TAKEOVER_WAIT_MS; waited += TAKEOVER_STEP_MS) {
    sleep_ms(TAKEOVER_STEP_MS);
    if ((fd = open_listener()) >= 0) {
      return fd;
    }
  }
  return -1;
}

int
instance_claim(void) {
  g_listener = claim();
  return g_listener;
}

/* 1 when a newer copy sent the quit line on a new connection. */
static int
quit_line_arrived(void) {
  struct timeval timeout = {REPLY_TIMEOUT_S, 0};
  char line[sizeof(QUIT_LINE)];
  int fd = accept(g_listener, NULL, NULL);
  if (fd < 0) {
    return 0;
  }
  fcntl(fd, F_SETFL, 0);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  ssize_t n = recv(fd, line, sizeof(line) - 1, 0);
  int quit = n == (ssize_t)strlen(QUIT_LINE) && memcmp(line, QUIT_LINE, (size_t)n) == 0;
  if (!quit) {
    close(fd);
    return 0;
  }
  /* Kept open until this copy exits: the new one waits for the port, not for a reply. */
  return 1;
}

int
stop_requested(void) {
  if (!g_quit && g_listener >= 0) {
    g_quit = quit_line_arrived();
  }
  return g_quit;
}
