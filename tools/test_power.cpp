// Runs a made-up battery through src/power.h. g++ -o /tmp/t tools/test_power.cpp && /tmp/t
#include "../src/power.h"
#include <string.h>
static int bad = 0;
static void expect(const Power &p, int row, const char *want) {
  char v[32];
  p.value(row, v, sizeof v);
  if (strcmp(v, want)) printf("%s: \"%s\", not \"%s\"\n", Power::name(row), v, want), bad++;
}
int main() {
  Power p;
  uint32_t now = 0xFFFF0000u;  // the clock wraps round during the test
  srand(1);
  auto noise = [] { return rand() % 41 - 20; };
  for (int i = 0; i < 30; i++) p.read(4620 + noise(), now += 1000);
  expect(p, Power::STATUS, "Plugged in"), expect(p, Power::LEVEL, "Unplug to measure"), expect(p, Power::LEFT, "Unplug to measure");
  if (strcmp(p.text(), "Plugged in")) bad++, puts("text");
  int changes = p.read(4030, now += 1000);
  expect(p, Power::STATUS, "On battery"), expect(p, Power::LEVEL, "100%"), expect(p, Power::USE, "Measuring"), expect(p, Power::TIME, "0 min");
  // two hours from 100% to 79%: 10.5% an hour
  for (int s = 1; s <= 7200; s++) changes += p.read(4030 - 130 * s / 7200 + noise(), now += 1000);
  printf("after 2 hours: %d%%, %d mV, %.1f%% an hour, %d changes shown\n", p.percent, p.batteryMv, p.perHour, changes);
  if (abs(p.percent - 79) > 2 || p.perHour < 9 || p.perHour > 11 || changes > 25) bad++, puts("wrong");
  expect(p, Power::TIME, "2 h 0 min");
  char left[32]; p.value(Power::LEFT, left, sizeof left); puts(left);
  p.read(4600, now += 1000);
  expect(p, Power::STATUS, "Plugged in"), expect(p, Power::TIME, "Last 2 h 0 min"), expect(p, Power::LEFT, "Plugged in");
  for (int i = 0; i < 600; i++) p.read(3400, now += 1000);
  expect(p, Power::STATUS, "Battery low"), expect(p, Power::USE, "Measuring");
  for (int i = 0; i < 100; i++) p.read(0, now += 1000);
  expect(p, Power::LEVEL, "0%");
  puts(bad ? "power FAILED" : "power ok");
  return bad;
}
