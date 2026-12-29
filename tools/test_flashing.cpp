// g++ -std=c++17 -o /tmp/t tools/test_flashing.cpp && /tmp/t
#include <cstdio>
#include <vector>
#include "../src/flashing.h"
struct Step { bool dtr, rts; int ms; };
int bad = 0;
void check(const char *name, bool want, std::vector<Step> steps, uint32_t from = 5000) {
  FlashingAsked asked;
  bool got = false;
  for (const Step &s : steps) got |= asked.lines(from, s.dtr, s.rts), from += s.ms;
  if (got != want) bad++;
  printf("%s %s\n", got == want ? "ok  " : "FAIL", name);
}
int main() {
  check("browser, classic", true, {{0, 1, 100}, {1, 0, 50}, {0, 0, 0}});
  check("browser, classic, longer", true, {{0, 1, 100}, {1, 0, 550}, {0, 0, 0}});
  check("browser, classic, DTR a moment before RTS", true, {{0, 1, 100}, {1, 1, 2}, {1, 0, 50}, {0, 0, 0}});
  check("browser, classic, RTS a moment before DTR", true, {{0, 1, 100}, {0, 0, 2}, {1, 0, 50}, {0, 0, 0}});
  check("browser, built-in USB", true, {{0, 0, 100}, {1, 0, 100}, {1, 1, 1}, {0, 1, 100}, {0, 0, 0}});
  check("after a terminal was open", true, {{1, 1, 3000}, {0, 1, 100}, {1, 0, 50}, {0, 0, 0}});
  check("second try", true, {{0, 1, 100}, {0, 0, 500}, {0, 1, 100}, {1, 0, 50}, {0, 0, 0}});
  check("while the clock runs over", true, {{0, 1, 100}, {1, 0, 50}, {0, 0, 0}}, 0xFFFFFFC0u);
  check("terminal opened and closed", false, {{1, 1, 300}, {0, 0, 100}, {1, 1, 300}, {0, 0, 100}});
  check("terminal without RTS", false, {{1, 1, 300}, {1, 0, 300}, {0, 0, 100}, {1, 0, 300}, {0, 0, 100}});
  check("lines dropped one by one", false, {{1, 1, 300}, {0, 1, 1}, {0, 0, 100}, {1, 0, 1}, {1, 1, 300}, {1, 0, 1}, {0, 0, 9}});
  check("plain reset", false, {{0, 1, 100}, {0, 0, 100}, {0, 1, 100}, {0, 0, 100}});
  check("by hand, slowly", false, {{0, 1, 2000}, {1, 0, 2000}, {0, 0, 0}});
  check("with a pause between", false, {{0, 1, 100}, {0, 0, 300}, {1, 0, 100}, {0, 0, 0}});
  printf(bad ? "%d FAILED\n" : "all ok\n", bad);
  return bad;
}
