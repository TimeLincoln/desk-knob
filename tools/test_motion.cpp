// The bounce at the end of a list: g++ -O2 -o /tmp/t tools/test_motion.cpp && /tmp/t
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "../src/motion.h"

int main() {
  for (int side = -1; side <= 1; side += 2)
    for (int every = 1; every <= 200; every++) {  // a click every so many ms
      Glide glide;
      const int count = 9, last = side > 0 ? count - 1 : 0;
      int selected = side > 0 ? 0 : count - 1;
      float at = selected, furthest = 0;
      uint32_t now = 1000;
      for (int ms = 0; ms < 4000; ms++, now++) {
        if (ms % every == 0) selected = glide.turn(selected, side, count);
        if (ms % 10 == 0) glide.step(at, selected, now);
        furthest = fmaxf(furthest, (at - last) * side);
      }
      assert(selected == last);
      assert(furthest > 0.1f && furthest <= Glide::BOUNCE + 0.001f);  // it bounces, and never further
      for (int i = 0; i < 200; i++, now += 10) glide.step(at, selected, now);
      assert(at == last && glide.speed == 0);  // and comes to rest
      selected = glide.turn(selected, -side, count);
      for (int i = 0; i < 200; i++, now += 10) glide.step(at, selected, now);
      assert(at == last - side);  // and turns back
    }
  float longest = 0;
  for (int first = -1; first <= 0; first++)
    for (int last = first; last < 12; last++)
      for (float from = first - 0.25f; from <= last + 0.25f; from += 0.07f)
        for (float v = -80; v <= 80; v += 0.9f) {  // let go anywhere, at any speed
          Glide glide;
          float at = from, seconds = 0;
          uint32_t now = 1000;
          const int to = glide.release(at, v, first, last, now);
          assert(to >= first && to <= last);
          if (fabsf(v) < 3) assert(abs(to - (int)lroundf(from)) <= 1);
          const int way = v > 0 ? 1 : -1;
          while (glide.step(at, to, now += 10)) {
            assert(at >= first - Glide::BOUNCE - 0.001f && at <= last + Glide::BOUNCE + 0.001f);
            if (fabsf(v) >= 3 && !glide.end) assert((at - to) * way < 0.13f);  // stops there, without swinging past
            assert((seconds += 0.01f) < 1.5f);
          }
          assert(at == to && !glide.flying);
          longest = fmaxf(longest, seconds);
        }
  {  // a harder flick goes further
    int before = 0;
    for (float v = 0; v < 40; v += 1) {
      const int to = Glide().release(0, v, 0, 50, 1);
      assert(to >= before);
      before = to;
    }
    assert(before >= 5);
    printf("a hard flick: %d rows, the longest %.1f s\n", before, longest);
  }
  for (int every = 5; every <= 45; every += 5) {  // as quick however often it is drawn, straight there, and it comes to rest
    Settle settle;
    float at = 0, before = 0, quarter = 0;
    uint32_t now = 1000, ms = 0;
    settle.step(at, 1, now);
    while (settle.step(at, 1, now += every)) {
      assert(at >= before && at <= 1.0001f && (ms += every) < 700);
      if (ms <= 180) quarter = at;
      before = at;
    }
    assert(at == 1 && quarter > 0.85f);
  }
  assert(easeOut(0) == 0 && easeOut(1) == 1 && easeOut(-1) == 0 && easeOut(2) == 1 && easeOut(0.5f) > 0.8f);
  puts("motion ok");
}
