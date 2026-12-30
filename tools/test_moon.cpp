// Checks the moon's phases: g++ -o /tmp/test_moon tools/test_moon.cpp && /tmp/test_moon
// The times are from the U.S. Naval Observatory (aa.usno.navy.mil/api/moon/phases). "test_moon list <year>" prints a year's phases.
#include <assert.h>
#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/calendar.h"
#include "../src/moon.h"
static uint32_t when(int y, int m, int d, int h, int min) { return daysTo(y, m, d) * 86400u + h * 3600 + min * 60; }
int main(int argc, char **argv) {
  if (argc == 3) {
    for (int q = 0; q < 5000; q++) {
      const Moon::Event e = Moon::event(q);
      int day;
      const Month m = Month::at(Month::indexOf(e.at, day));
      if (m.year == atoi(argv[2])) printf("%d %u\n", e.phase, (unsigned)e.at);
    }
    return 0;
  }
  const struct { uint32_t at; Moon::Phase phase; } known[] = {
    {when(2026, 1, 3, 10, 3), Moon::FULL},
    {when(2026, 1, 10, 15, 48), Moon::LAST},
    {when(2026, 1, 18, 19, 52), Moon::NEW},
    {when(2026, 1, 26, 4, 47), Moon::FIRST},
    {when(2027, 6, 4, 19, 40), Moon::NEW},
    {when(2027, 6, 11, 10, 56), Moon::FIRST},
    {when(2027, 6, 19, 0, 44), Moon::FULL},
    {when(2027, 6, 27, 4, 54), Moon::LAST},
    {when(2031, 12, 7, 3, 19), Moon::LAST},
    {when(2031, 12, 14, 9, 6), Moon::NEW},
    {when(2031, 12, 21, 0, 0), Moon::FIRST},
    {when(2031, 12, 28, 17, 33), Moon::FULL},
  };
  for (const auto &k : known) {
    bool there = false;
    for (int q = 0; q < 5000 && !there; q++) {
      const Moon::Event e = Moon::event(q);
      there = e.phase == k.phase && llabs((long long)e.at - k.at) <= 5 * 60;
    }
    assert(there);
    const Moon m = Moon::of(k.at, 0);
    assert(k.phase == Moon::NEW ? m.lit < 0.01f : k.phase == Moon::FULL ? m.lit > 0.99f : fabsf(m.lit - 0.5f) < 0.02f);
  }
  // Going through some years: the names, what is lit and the days to come agree with each other, whatever the time zone.
  float was = -1;
  for (uint32_t now = when(2025, 1, 1, 0, 0); now < when(2040, 1, 1, 0, 0); now += 3 * 3600 + 7) {
    for (const int zone : {-10 * 3600, 0, 13 * 3600}) {
      const Moon m = Moon::of(now, zone);
      assert(m.name[0] && (m.next[0].at + zone) / 86400 > (now + zone) / 86400);
      assert(m.next[0].at < m.next[1].at && m.next[1].at < m.next[2].at && m.next[2].at - now < 24 * 86400u);
      assert(m.next[1].phase == (m.next[0].phase + 1) % 4);
      if (strstr(m.name, "crescent")) assert(m.lit < 0.52f);
      if (strstr(m.name, "gibbous")) assert(m.lit > 0.48f);
      if (!zone && was >= 0 && m.lit > 0.02f && m.lit < 0.98f) assert((m.lit > was) == m.waxing);
      if (!zone) was = m.lit;
    }
  }
  puts("moon ok");
}
