/* notif: a PS5 system notification (the simple debug kind, from libkernel). */
#include <stdio.h>
#include <string.h>

#include "repl.h"

typedef struct notify_request {
  char reserved[45];
  char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

static void
cmd_notif(Resp *r, const char *args) {
  if (!*args) {
    rappend(r, "usage: notif <text>\n");
    return;
  }
  notify_request_t req;
  memset(&req, 0, sizeof(req));
  snprintf(req.message, sizeof(req.message), "%s", args);
  int rc = sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
  rappend(r, rc == 0 ? "sent\n" : "notification failed (%d)\n", rc);
}

static const Command g_notif[] = {
    {"notif", cmd_notif, "<text>  show a PS5 notification"},
};

const Command *
notif_commands(int *count) {
  *count = (int)(sizeof(g_notif) / sizeof(g_notif[0]));
  return g_notif;
}
