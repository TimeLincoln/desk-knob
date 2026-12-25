// Checks when alarms ring: g++ -o /tmp/test_alarms tools/test_alarms.cpp && /tmp/test_alarms
#include <assert.h>
#include "../src/alarms.h"
int main() {
  Alarms l;
  Alarm a;
  assert(Alarms::parse("0 07:30 1 31 Get up, now", a) && a.hour == 7 && a.minute == 30 && a.days == 31 && a.on && !strcmp(a.label, "Get up, now"));
  assert(l.put(a) == 0 && l.at[0].id == 1);
  assert(Alarms::parse("0 6:05 1 0", a) && !a.label[0] && l.put(a) == 0 && l.at[0].id == 2 && l.at[1].id == 1);  // by time
  assert(!Alarms::parse("0 24:00 1 0 x", a) && !Alarms::parse("junk", a) && !Alarms::parse("1 7:00 1 200", a));
  Alarm none;
  none.id = 77;
  assert(l.put(none) == -1 && l.count == 2);
  const uint32_t monday = 1782086400;  // 22 June 2026, 00:00 UTC
  const int zone = -4 * 3600;
  auto local = [&](int day, int h, int m, int s = 0) { return monday + day * 86400 + h * 3600 + m * 60 + s - zone; };
  bool changed = false;
  assert(!l.due(0, zone, changed) && !l.due(local(0, 6, 4), zone, changed));
  const Alarm *r = l.due(local(0, 6, 5, 1), zone, changed);
  assert(r && r->id == 2 && changed && !r->on);  // once: off now
  changed = false;
  assert(!l.due(local(0, 6, 5, 30), zone, changed) && !l.due(local(0, 7, 29, 59), zone, changed));
  assert((r = l.due(local(0, 7, 30), zone, changed)) && r->id == 1 && !changed && r->on);
  assert(!l.due(local(0, 7, 30, 40), zone, changed));  // one time only
  assert(!l.due(local(4, 7, 29), zone, changed) && l.due(local(4, 7, 33), zone, changed));    // Friday, seen three minutes late
  assert(!l.due(local(5, 7, 29), zone, changed) && !l.due(local(5, 7, 31), zone, changed));   // not on Saturday
  assert(!l.due(local(7, 7, 50), zone, changed));                                             // twenty minutes late: not any more
  assert(!l.due(local(7, 7, 10), zone, changed) && l.due(local(7, 7, 30), zone, changed));     // the clock went back
  for (int i = 0; i < 20; i++) l.put(Alarm());
  assert(l.count == Alarms::MOST);
  assert(l.remove(1) && !l.remove(1) && l.count == Alarms::MOST - 1 && !l.find(1));
  char t[40];
  assert(!strcmp(Alarms::daysText(0, t, sizeof t), "Once") && !strcmp(Alarms::daysText(31, t, sizeof t), "Weekdays") && !strcmp(Alarms::daysText(5, t, sizeof t), "Mon Wed"));
  a.hour = 0, a.minute = 5;
  assert(!strcmp(Alarms::timeText(a, false, t, sizeof t), "12:05 AM") && !strcmp(Alarms::timeText(a, true, t, sizeof t), "0:05"));
  {  // when the next one rings
    Alarms n;
    const uint32_t monday = 1735516800;  // 30 December 2024, 00:00 UTC
    assert(n.next(monday, 0) == 0);
    Alarm a;
    a.hour = 7, a.minute = 30;
    n.put(a);
    assert(n.next(0, 0) == 0);
    assert(n.next(monday, 0) == monday + 27000);
    assert(n.next(monday + 27000, 0) == monday + 27000 + 86400);  // the one of now has rung
    assert(n.next(monday, 3600) == monday + 27000 - 3600 && n.next(monday, -8 * 3600) == monday + 27000 + 8 * 3600 - (27000 + 8 * 3600 >= 86400 ? 86400 : 0));
    n.at[0].days = 1 << 2;  // Wednesdays
    assert(n.next(monday, 0) == monday + 2 * 86400 + 27000);
    n.at[0].days = 1;
    assert(n.next(monday + 27000, 0) == monday + 7 * 86400 + 27000);  // in a week
    a.minute = 10, a.days = 127;
    n.put(a);
    assert(n.next(monday, 0) == monday + 25800);
    n.at[0].on = n.at[1].on = 0;
    assert(n.next(monday, 0) == 0);
  }
  puts("alarms ok");
}
