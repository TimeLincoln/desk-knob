// Checks which hours the forecast shows: g++ -o /tmp/test_hours tools/test_hours.cpp && /tmp/test_hours
#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <algorithm>
#include "../src/ui.h"
using namespace std;
static Hours h;
static void expect(int nowHour, int count, int a, int b, int c, int d) {
  const uint32_t day = 20000 * 86400u;
  int at[4], want[4] = {a, b, c, d};
  const int n = h.pick(day + nowHour * 3600 + 1200, 4, at);
  assert(n == count);
  for (int i = 0; i < n; i++) assert((int)(h.start / 3600 + at[i] - day / 3600) == want[i]);
}
int main() {
  h.start = 20000 * 86400u, h.count = 30;
  expect(0, 4, 1, 8, 15, 22), expect(8, 4, 9, 13, 17, 21), expect(17, 4, 18, 19, 20, 21), expect(19, 4, 20, 21, 22, 23);
  expect(21, 4, 22, 23, 24, 25), expect(23, 4, 24, 25, 26, 27);  // on into the night
  h.count = 21, expect(17, 3, 18, 19, 20, 0);  // old data: only what it has
  h.count = 5, expect(17, 0, 0, 0, 0, 0);
  h.start = 0, expect(8, 0, 0, 0, 0, 0);
  puts("hours ok");
}
