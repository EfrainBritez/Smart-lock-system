// Host test for smartlock_events.h:  g++ -std=c++11 -Wall -Wextra -o /tmp/te test_events.cpp && /tmp/te
#include "../smartlock_events.h"
#include <assert.h>
#include <string>
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
  static EventQueue q; eq_init(&q);
  // basic push / json
  uint32_t s1 = eq_push(&q, EK_NORMAL, 1234, "boot", "\"users_enrolled\":%d,\"threshold\":%.2f,\"sd\":%s", 2, 0.29, "true");
  CHECK(s1 == 1);
  EqSlot *e = eq_next(&q, 0);
  CHECK(e && std::string(e->json) == "{\"seq\":1,\"t\":1234,\"ev\":\"boot\",\"users_enrolled\":2,\"threshold\":0.29,\"sd\":true}");
  uint32_t s2 = eq_push(&q, EK_NORMAL, 1300, "face_appeared", NULL);
  e = eq_next(&q, 1);
  CHECK(e && e->seq == s2 && std::string(e->json) == "{\"seq\":2,\"t\":1300,\"ev\":\"face_appeared\"}");
  CHECK(eq_pending(&q) == 2);
  // ordering + ack
  CHECK(eq_next(&q, 0)->seq == 1);
  eq_ack(&q, 1);
  CHECK(eq_pending(&q) == 1 && eq_next(&q, 0)->seq == 2);
  eq_ack(&q, 0);                                   // an older ack never moves backwards
  CHECK(q.acked == 1);
  eq_ack(&q, 2);
  CHECK(eq_pending(&q) == 0 && eq_next(&q, 0) == NULL);
  // snapshot kind has no body
  eq_push(&q, EK_SNAPSHOT, 5, "users_snapshot", NULL);
  CHECK(eq_has_kind(&q, EK_SNAPSHOT) && eq_next(&q, 0)->len == 0);
  eq_ack(&q, 99);
  CHECK(!eq_has_kind(&q, EK_SNAPSHOT));

  // full queue: heartbeats are dropped first, oldest first
  EventQueue *r = &q; eq_init(r);
  eq_push(r, EK_NORMAL, 1, "boot", NULL);
  for (int i = 0; i < 5; i++) eq_push(r, EK_HEARTBEAT, 10 + i, "heartbeat", "\"uptime_s\":%d", i);
  for (int i = 0; i < EQ_SLOTS - 6; i++) eq_push(r, EK_NORMAL, 100 + i, "face_appeared", NULL);
  CHECK(eq_pending(r) == EQ_SLOTS && r->dropped == 0);
  eq_push(r, EK_NORMAL, 999, "face_left", NULL);   // needs a slot: drops heartbeat seq 2
  CHECK(r->dropped == 1 && eq_pending(r) == EQ_SLOTS);
  bool seq2 = false; for (int i = 0; i < EQ_SLOTS; i++) if (r->slot[i].seq == 2) seq2 = true;
  CHECK(!seq2);
  CHECK(eq_next(r, 0)->seq == 1);                  // boot (normal) kept
  // no heartbeats left -> oldest of any kind goes
  eq_init(r);
  for (int i = 0; i < EQ_SLOTS + 3; i++) eq_push(r, EK_NORMAL, i, "face_appeared", NULL);
  CHECK(r->dropped == 3 && eq_next(r, 0)->seq == 4);

  // very long fields are cut but the JSON stays valid
  eq_init(r);
  char big[400]; memset(big, 'x', sizeof(big) - 1); big[sizeof(big) - 1] = 0;
  eq_push(r, EK_NORMAL, 1, "storage", "\"status\":\"%s\"", big);
  e = eq_next(r, 0);
  CHECK(e->len < EQ_JSON_MAX && e->json[e->len - 1] == '}' && e->json[e->len] == 0 && strlen(e->json) == e->len);

  // JSON helpers
  const char *rep = "{\"ack\":42,\"commands\":[{\"id\":7,\"op\":\"rename\",\"user\":2,\"name\":\"Diego Z\"},"
                    "{\"id\":8,\"op\":\"delete\",\"user\":5},{\"id\":9,\"op\":\"bogus\",\"user\":1},"
                    "{\"id\":10,\"op\":\"rename\",\"user\":11,\"name\":\"X\"}]}";
  long v = 0;
  CHECK(js_int(rep, "ack", &v) && v == 42);
  SrvCmd c[CMD_MAX];
  int n = parse_commands(rep, c, CMD_MAX);
  CHECK(n == 2);
  CHECK(c[0].id == 7 && c[0].op == CMD_RENAME && c[0].user == 2 && std::string(c[0].name) == "Diego Z");
  CHECK(c[1].id == 8 && c[1].op == CMD_DELETE && c[1].user == 5);
  CHECK(parse_commands("{\"ack\":1,\"commands\":[]}", c, CMD_MAX) == 0);
  CHECK(parse_commands("{\"ack\":1}", c, CMD_MAX) == 0);
  CHECK(parse_commands("{\"ack\":1,\"commands\":[{\"id\":1,\"op\":\"rena", c, CMD_MAX) == 0);   // truncated reply
  char nm[16]; sanitize_name("Al\"an\\ \xC3\xA9", nm, sizeof(nm));
  CHECK(std::string(nm) == "Al_an__ __" || std::string(nm).find('"') == std::string::npos);
  sanitize_name("0123456789ABCDEFGHIJ", nm, 16);
  CHECK(strlen(nm) == 15);

  {   // EK_SCREEN: only the newest unsent screen state is kept
    EventQueue *r = new EventQueue; eq_init(r);
    eq_push(r, EK_NORMAL, 1, "boot", NULL);
    uint32_t a = eq_push(r, EK_SCREEN, 2, "screen_changed", "\"screen\":\"%s\"", "no_face");
    uint32_t b = eq_push(r, EK_SCREEN, 3, "screen_changed", "\"screen\":\"%s\"", "known");
    CHECK(eq_pending(r) == 2);
    CHECK(eq_next(r, 0)->kind == EK_NORMAL);
    EqSlot *n2 = eq_next(r, eq_next(r, 0)->seq);
    CHECK(n2 && n2->seq == b && std::string(n2->json).find("known") != std::string::npos && a != b);
    eq_ack(r, b);
    uint32_t c2 = eq_push(r, EK_SCREEN, 4, "screen_changed", "\"screen\":\"%s\"", "unknown");   // after an ack: a new one is kept
    CHECK(eq_pending(r) == 1 && eq_next(r, 0)->seq == c2);
    delete r;
  }
  printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
  return fails != 0;
}
