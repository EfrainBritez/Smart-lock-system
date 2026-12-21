// Event queue and tiny JSON helpers for the Smart Lock link.
// No hardware dependencies, so it can be unit-tested on a PC (see tests/test_events.cpp).
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------- event queue
// Events wait here until the server acknowledges them (by `seq`). If the server is
// unreachable the queue fills up; then the oldest heartbeat is dropped first, and the
// oldest event of any kind only if there is no heartbeat left.
#define EQ_SLOTS     32
#define EQ_JSON_MAX  200     // one serialized event, including the braces

enum EqKind : uint8_t { EK_NORMAL = 0, EK_HEARTBEAT = 1, EK_SNAPSHOT = 2, EK_SCREEN = 3 };   // EK_SCREEN: only the newest is kept

struct EqSlot {
  uint32_t seq;              // 0 = free slot
  uint8_t kind;
  uint16_t len;
  char json[EQ_JSON_MAX];    // snapshot slots keep only seq and t; their body is built at send time
  uint32_t t;
};

struct EventQueue {
  EqSlot slot[EQ_SLOTS];
  uint32_t nextSeq;
  uint32_t acked;
  uint32_t dropped;
};

static void eq_init(EventQueue *q) {
  memset(q, 0, sizeof(*q));
  q->nextSeq = 1;
}

static int eq_free_slot(EventQueue *q) {
  for (int i = 0; i < EQ_SLOTS; i++) if (q->slot[i].seq == 0) return i;
  int victim = -1;                       // oldest heartbeat first
  for (int i = 0; i < EQ_SLOTS; i++)
    if (q->slot[i].kind == EK_HEARTBEAT && (victim < 0 || q->slot[i].seq < q->slot[victim].seq)) victim = i;
  if (victim < 0)                        // otherwise the oldest of all
    for (int i = 0; i < EQ_SLOTS; i++)
      if (victim < 0 || q->slot[i].seq < q->slot[victim].seq) victim = i;
  q->slot[victim].seq = 0;
  q->dropped++;
  return victim;
}

// Queue an event. `fields` is an optional printf format producing JSON members WITHOUT the
// surrounding braces, e.g. "\"user\":%d,\"score\":%.2f". Returns the seq, or 0 if it did not fit.
static uint32_t eq_push(EventQueue *q, uint8_t kind, uint32_t nowMs, const char *name,
                        const char *fields, ...) {
  if (kind == EK_SCREEN)                 // a newer screen state replaces the one still waiting to be sent
    for (int k = 0; k < EQ_SLOTS; k++)
      if (q->slot[k].seq > q->acked && q->slot[k].kind == EK_SCREEN) q->slot[k].seq = 0;
  int i = eq_free_slot(q);
  EqSlot *s = &q->slot[i];
  s->seq = q->nextSeq++;
  s->kind = kind;
  s->t = nowMs;
  s->json[0] = 0;
  s->len = 0;
  if (kind == EK_SNAPSHOT) return s->seq;
  int n = snprintf(s->json, EQ_JSON_MAX, "{\"seq\":%lu,\"t\":%lu,\"ev\":\"%s\"",
                   (unsigned long)s->seq, (unsigned long)nowMs, name);
  if (fields && fields[0] && n > 0 && n < EQ_JSON_MAX - 3) {
    s->json[n++] = ',';
    va_list ap;
    va_start(ap, fields);
    int m = vsnprintf(s->json + n, EQ_JSON_MAX - n - 2, fields, ap);
    va_end(ap);
    if (m < 0) m = 0;
    if (m > EQ_JSON_MAX - n - 3) m = EQ_JSON_MAX - n - 3;   // truncated: keep it valid below
    n += m;
  }
  if (n > EQ_JSON_MAX - 2) n = EQ_JSON_MAX - 2;
  s->json[n++] = '}';
  s->json[n] = 0;
  s->len = (uint16_t)n;
  return s->seq;
}

static bool eq_has_kind(const EventQueue *q, uint8_t kind) {
  for (int i = 0; i < EQ_SLOTS; i++) if (q->slot[i].seq > q->acked && q->slot[i].kind == kind) return true;
  return false;
}

static int eq_pending(const EventQueue *q) {
  int c = 0;
  for (int i = 0; i < EQ_SLOTS; i++) if (q->slot[i].seq > q->acked) c++;
  return c;
}

// The pending slot with the smallest seq greater than `after` (NULL if none).
static EqSlot *eq_next(EventQueue *q, uint32_t after) {
  EqSlot *best = NULL;
  for (int i = 0; i < EQ_SLOTS; i++) {
    EqSlot *s = &q->slot[i];
    if (s->seq > after && s->seq > q->acked && (!best || s->seq < best->seq)) best = s;
  }
  return best;
}

static void eq_ack(EventQueue *q, uint32_t ack) {
  if (ack > q->acked) q->acked = ack;
  for (int i = 0; i < EQ_SLOTS; i++) if (q->slot[i].seq && q->slot[i].seq <= q->acked) q->slot[i].seq = 0;
}

// ---------------------------------------------------------------------- tiny JSON helpers
// The server replies are small and flat, so a full parser is not needed.
static const char *js_find(const char *json, const char *key) {
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(json, pat);
  return p ? p + strlen(pat) : NULL;
}

static bool js_int(const char *json, const char *key, long *out) {
  const char *p = js_find(json, key);
  if (!p) return false;
  while (*p == ' ') p++;
  char *end;
  long v = strtol(p, &end, 10);
  if (end == p) return false;
  *out = v;
  return true;
}

static bool js_str(const char *json, const char *key, char *out, int max) {
  const char *p = js_find(json, key);
  if (!p) return false;
  while (*p == ' ') p++;
  if (*p != '"') return false;
  p++;
  int n = 0;
  while (*p && *p != '"' && n < max - 1) {
    if (*p == '\\' && p[1]) p++;          // names never contain escapes, but do not choke on them
    out[n++] = *p++;
  }
  out[n] = 0;
  return *p == '"';
}

// ---------------------------------------------------------------------- server commands
enum CmdOp : uint8_t { CMD_NONE = 0, CMD_RENAME = 1, CMD_DELETE = 2 };
#define CMD_MAX 4
#define NAME_MAX_CHARS 15

struct SrvCmd {
  uint32_t id;
  uint8_t op;
  uint8_t user;                   // 1..8
  char name[NAME_MAX_CHARS + 1];  // rename only
};

// Parses {"commands":[{"id":7,"op":"rename","user":2,"name":"Diego"}, ...]}. Returns how many.
static int parse_commands(const char *body, SrvCmd *out, int max) {
  const char *p = strstr(body, "\"commands\":[");
  if (!p) return 0;
  p += strlen("\"commands\":[");
  int n = 0;
  while (*p && *p != ']' && n < max) {
    const char *a = strchr(p, '{');
    const char *b = a ? strchr(a, '}') : NULL;
    if (!a || !b) break;
    char one[128];
    int len = (int)(b - a + 1);
    if (len >= (int)sizeof(one)) { p = b + 1; continue; }
    memcpy(one, a, len);
    one[len] = 0;
    long id = 0, user = 0;
    char op[12];
    if (js_int(one, "id", &id) && js_int(one, "user", &user) && js_str(one, "op", op, sizeof(op)) &&
        user >= 1 && user <= 8) {
      SrvCmd *c = &out[n];
      memset(c, 0, sizeof(*c));
      c->id = (uint32_t)id;
      c->user = (uint8_t)user;
      if (strcmp(op, "rename") == 0 && js_str(one, "name", c->name, sizeof(c->name))) c->op = CMD_RENAME;
      else if (strcmp(op, "delete") == 0) c->op = CMD_DELETE;
      if (c->op != CMD_NONE) n++;
    }
    p = b + 1;
  }
  return n;
}

// Keeps names printable and JSON-safe: letters, digits, space . _ -  (everything else -> '_').
static void sanitize_name(const char *in, char *out, int max) {
  int n = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && n < max - 1; p++) {
    char c = (char)*p;
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == ' ' || c == '.' || c == '_' || c == '-';
    out[n++] = ok ? c : '_';
  }
  out[n] = 0;
}
