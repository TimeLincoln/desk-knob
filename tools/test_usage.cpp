// g++ -o /tmp/t tools/test_usage.cpp && /tmp/t
#include <ctype.h>
#include <stdlib.h>
#include "../src/usage.h"
#include <cassert>
static int bad = 0;
#define CHECK(x) do { if (!(x)) printf("line %d: %s\n", __LINE__, #x), bad++; } while (0)
int main() {
  UsageKnown k;
  Usage u;
  uint32_t pc = 0;
  const uint32_t T = 1800000000;
  char line[100];
  auto send = [&](int f, uint32_t fr, int s, uint32_t sr, uint32_t at, uint32_t now) {
    snprintf(line, sizeof line, "UL %d %u %d %u %u %u", f, fr, s, sr, at, now);
    return k.parse(line, pc);
  };
  CHECK(!k.live(T));
  CHECK(send(34, T + 3 * 3600 + 34 * 60, 78, T + 6 * 86400 + 23 * 3600, T, T + 5) && pc == T + 5);
  CHECK(!send(34, T + 3 * 3600 + 34 * 60, 78, T + 6 * 86400 + 23 * 3600, T, T + 6));  // the same again
  CHECK(k.show(T, u) && u.fiveHour == 34 && !strcmp(u.fiveReset, "resets in 3h 34m") && !strcmp(u.sevenReset, "resets in 6d 23h"));
  CHECK(!k.show(T, u));
  CHECK(k.live(T + 599) && !k.live(T + 600) && !k.live(0));
  CHECK(!send(5, T, 5, T, T - 100, T + 10) && k.five == 34);   // an older report of another computer
  CHECK(!send(5, T, 5, T, T + 9999, T + 10) && k.five == 34);  // from the future
  CHECK(!k.parse("UL 1 2 3", pc) && k.five == 34);
  CHECK(k.show(T + 300, u) && !strcmp(u.fiveReset, "resets in 3h 29m"));  // live: it counts down
  CHECK(k.show(T + 600, u) && !strcmp(u.fiveReset, "resets in 3h 24m"));  // old: it stops there
  CHECK(!k.show(T + 3 * 3600, u) && !k.show(T + 90 * 86400, u) && u.fiveHour == 34 && u.sevenDay == 78);
  CHECK(!k.show(0, u));  // just started, no clock yet: the same
  Usage fresh;
  CHECK(k.show(0, fresh) && !strcmp(fresh.fiveReset, "resets in 3h 24m") && fresh.fiveHour == 34);
  CHECK(send(90, T + 1000, 78, T + 86400, T + 900, T + 900) && k.show(T + 1001, u) && u.fiveHour == 0 && !strcmp(u.fiveReset, "has reset"));  // a reset while live
  CHECK(send(-1, 0, 80, T + 86400, T + 1020, T + 1020) && k.show(T + 1020, u) && u.fiveHour == -1 && u.sevenDay == 80);
  {  // half the time gone
    const UsageKnown::Pace p = UsageKnown::pace(30, 1000000 + 9000, 18000, 1000000);
    assert(p.elapsed == 0.5f && p.percent == 60 && !p.outAt);
    const UsageKnown::Pace q = UsageKnown::pace(80, 1000000 + 9000, 18000, 1000000);
    assert(q.percent == 160 && q.outAt == 1000000 + 2250);
    assert(UsageKnown::pace(1, 1000000 + 17900, 18000, 1000000).percent == -1 && UsageKnown::pace(50, 999999, 18000, 1000000).percent == -1);
  }
  puts(bad ? "usage FAILED" : "usage ok");
  return bad;
}
