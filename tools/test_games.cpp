// Plays both games without a screen and checks their rules.
#include <assert.h>
#include <vector>
#include "../src/games.h"
int main() {
  std::vector<uint16_t> f(SCREEN * SCREEN);
  Ui ui(f.data());
  Tiles t;
  t.board[0] = t.board[1] = t.board[2] = t.board[3] = 1;  // 2 2 2 2 -> 4 4
  t.swipe(-1, 0);
  assert(t.board[0] == 2 && t.board[1] == 2 && t.score == 8);
  Tiles u;
  u.board[0] = 2; u.board[4] = 1; u.board[8] = 1;  // down: 4 / 2+2 -> 4, 4 (no double merge)
  u.swipe(0, 1);
  assert(u.board[12] == 2 && u.board[8] == 2 && u.score == 4);
  for (int g = 0; g < 200; g++) {
    Tiles p; p.open();
    int moves = 0;
    while (!p.over && moves++ < 5000) {
      int sum = 0, after = 0; for (int v : p.board) sum += v ? 1 << v : 0;
      uint8_t old[16]; memcpy(old, p.board, 16);
      int d = rand() % 4; p.swipe(d == 0 ? 1 : d == 1 ? -1 : 0, d == 2 ? 1 : d == 3 ? -1 : 0);
      for (int v : p.board) after += v ? 1 << v : 0;
      if (memcmp(old, p.board, 16)) assert(after == sum + 2 || after == sum + 4); else assert(after == sum);
      p.step(0.05f); if (g < 2) p.draw(ui); p.step(0.1f);
    }
    assert(p.over && !p.canMove());
  }
  Orbit demo; demo.open();
  for (int i = 0; i < 60 * 120; i++) { demo.step(1 / 60.f); if (i % 50 == 0) demo.draw(ui); }
  assert(demo.state == Orbit::DEMO && demo.lives == 3);
  long total = 0;
  for (int g = 0; g < 50; g++) {  // nobody turning: rounds end
    Orbit o; o.open(); o.tap(0, 0); assert(o.state == Orbit::PLAY);
    int i = 0; while (o.state == Orbit::PLAY && i++ < 60 * 600) { if (i % 200 == 0) o.tap(0, 0); if (i % 30 == 0) o.turn(1); o.step(1 / 60.f); }
    assert(o.state == Orbit::OVER && o.lives == 0 && o.best == o.score); total += o.score;
    for (int k = 0; k < 60; k++) o.step(1 / 60.f);
    o.draw(ui); o.tap(0, 0); assert(o.state == Orbit::PLAY && o.score == 0);
  }
  printf("games ok, idle Orbit rounds average %ld points\n", total / 50);
}
