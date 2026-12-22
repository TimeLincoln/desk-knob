// Games for the round screen. Like ui.h, no Arduino calls, so they also run on
// the PC (tools/test_games.cpp). The ideas come from figOS's Orbit and 2048.
#pragma once
#include <stdlib.h>
#include "ui.h"

enum Buzz { BUZZ_NONE, BUZZ_TICK, BUZZ_CLICK, BUZZ_STRONG };

inline float randomBetween(float lo, float hi) { return lo + (hi - lo) * (rand() / (float)RAND_MAX); }

class Game {
 public:
  int best = 0;
  Buzz buzz = BUZZ_NONE;  // taken and cleared by the caller
  virtual void open() = 0;
  virtual void turn(int steps) {}
  virtual void tap(int x, int y) {}
  virtual void swipe(int dx, int dy) {}  // one of them is -1 or 1
  virtual bool step(float dt) = 0;       // true if the picture changed
  virtual void draw(Ui &ui) = 0;
};

// Turn the paddle round the rim to keep the ball in. A tap slows time.
// Gems: amber 5 points, blue a wider paddle, green a life.
class Orbit : public Game {
 public:
  enum State { DEMO, PLAY, OVER };
  enum Gem { GEM_POINTS, GEM_WIDE, GEM_LIFE };
  State state = DEMO;
  int score = 0, lives = 3;
  float paddle = 180, target = 180;  // degrees clockwise from the top

  void open() override {
    state = DEMO;
    score = 0;
    lives = 3;
    wide = slow = serveIn = lostFor = 0;
    charge = 1;
    gemOn = false;
    paddle = target = 180;
    serve();
  }

  void turn(int steps) override {
    if (state != PLAY) return;
    // Fast turning goes further per click.
    float each = sinceTurn < 0.07f || abs(steps) > 1 ? 21 : 13;
    sinceTurn = 0;
    target += steps * each;
  }

  void tap(int, int) override {
    if (state == PLAY) {
      if (charge < 1 || slow > 0) return;
      slow = 1.5f;
      charge = 0;
      buzz = BUZZ_CLICK;
    } else if (state == DEMO || overFor > 0.8f) {
      open();
      state = PLAY;
      buzz = BUZZ_CLICK;
    }
  }

  bool step(float dt) override {
    sinceTurn += dt;
    if (state == OVER) {
      overFor += dt;
      return false;
    }
    if (state == DEMO) target = nearest(ballAngle(), target);
    paddle += (target - paddle) * fminf(1, dt * 28);
    if (lostFor > 0) lostFor -= dt;
    if (wide > 0) wide -= dt;
    if (slow > 0) slow -= dt;
    else charge = fminf(1, charge + dt / 6);
    if (serveIn > 0) {
      serveIn -= dt;
      return true;
    }
    float t = slow > 0 ? dt * 0.4f : dt;
    x += vx * t;
    y += vy * t;
    if (state == PLAY) gems(t);
    float r = hypotf(x, y);
    if (r >= CATCH && r < CATCH + 14 && x * vx + y * vy > 0) {
      float off = offset(ballAngle());
      if (fabsf(off) <= half() + 4) save(off);
    } else if (r > 200) {
      lose();
    }
    return true;
  }

  void draw(Ui &ui) override {
    ui.clear();
    ui.arc(180, 180, RIM, 6, 0, 360, TRACK);
    if (lostFor > 0) rim(ui, lostAt, 9, 12, RED);
    rim(ui, paddle, half(), 13, wide > 0 ? SKY_BLUE : LAVENDER);
    ui.arc(180, 180, 46, 2, 0, 360, TRACK);
    if (charge > 0) ui.arc(180, 180, 46, 3, 0, 360 * charge, slow > 0 ? CREAM : GREY);
    char n[12];
    snprintf(n, sizeof n, "%d", score);
    ui.centered(kMedium, 190, n, WHITE);
    for (int i = 0; i < 3; i++) ui.disc(168 + i * 12, 118, 3.5f, i < lives ? MINT : TRACK);
    if (gemOn) {
      uint16_t c = gem == GEM_POINTS ? CREAM : gem == GEM_WIDE ? SKY_BLUE : MINT;
      if (gemLeft > 2 || (int)(gemLeft * 6) % 2) {
        ui.disc(180 + gemX, 180 + gemY, 11, c);
        ui.disc(180 + gemX, 180 + gemY, 7, 0);
        ui.disc(180 + gemX, 180 + gemY, 4, c);
      }
    }
    if (state == OVER) {
      ui.centered(kMedium, 92, "Game over", WHITE);
      snprintf(n, sizeof n, "Best %d", best);
      ui.pill(262, n, CARD, WHITE);
      ui.centered(kTiny, 306, "Tap to play", GREY);
      return;
    }
    if (serveIn <= 0 || (int)(serveIn * 8) % 2) ui.disc(180 + x, 180 + y, 8, CREAM);
    if (state == DEMO) {
      ui.centered(kMedium, 92, "Orbit", WHITE);
      ui.pill(262, "Tap to play", LAVENDER, INK);
    }
  }

 private:
  static constexpr float RIM = 160, CATCH = 146;
  float x = 0, y = 0, vx = 0, vy = 0, speed = 90;
  float wide = 0, slow = 0, charge = 1, serveIn = 0, lostFor = 0, lostAt = 0, overFor = 0, sinceTurn = 1;
  bool gemOn = false;
  Gem gem = GEM_POINTS;
  float gemX = 0, gemY = 0, gemLeft = 0, gemIn = 4;

  float half() const { return wide > 0 ? 38 : 24; }
  float ballAngle() const { return atan2f(x, -y) * 57.29578f; }
  static float nearest(float angle, float to) { return angle + roundf((to - angle) / 360) * 360; }
  float offset(float angle) const { return nearest(angle, paddle) - paddle; }

  void aim(float deg) {
    vx = sinf(deg / 57.29578f) * speed;
    vy = -cosf(deg / 57.29578f) * speed;
  }

  void serve() {
    speed = fminf(90 + score * 1.2f, 170);
    x = y = 0;
    aim(randomBetween(0, 360));
    serveIn = 0.9f;
  }

  void save(float off) {
    // Back across the glass; hitting off-centre bends the path.
    speed = fminf(speed * 1.03f, 270);
    aim(ballAngle() + 180 - off * 0.9f + randomBetween(-14, 14));
    if (state != PLAY) return;
    score++;
    buzz = BUZZ_TICK;
  }

  void lose() {
    lostAt = ballAngle();
    lostFor = 1.2f;
    if (state == PLAY) {
      buzz = BUZZ_STRONG;
      if (--lives == 0) {
        state = OVER;
        overFor = 0;
        if (score > best) best = score;
        return;
      }
    }
    serve();
  }

  void gems(float t) {
    if (!gemOn) {
      if ((gemIn -= t) > 0) return;
      float a = randomBetween(0, 6.283f), r = randomBetween(65, 120);
      gemX = r * cosf(a);
      gemY = r * sinf(a);
      float kind = randomBetween(0, 1);
      gem = kind < 0.6f ? GEM_POINTS : kind < 0.82f || lives == 3 ? GEM_WIDE : GEM_LIFE;
      gemLeft = 9;
      gemOn = true;
    } else if ((gemLeft -= t) <= 0) {
      gemOn = false;
      gemIn = randomBetween(3, 6);
    } else if (hypotf(x - gemX, y - gemY) < 20) {
      if (gem == GEM_POINTS) score += 5;
      if (gem == GEM_WIDE) wide = 12;
      if (gem == GEM_LIFE && lives < 3) lives++;
      buzz = BUZZ_CLICK;
      gemOn = false;
      gemIn = randomBetween(3, 6);
    }
  }

  // Short strokes instead of arc(): it only touches the pixels near the paddle.
  static void rim(Ui &ui, float at, float half, float thick, uint16_t color) {
    const int parts = (int)(half / 4) + 1;
    float px = 0, py = 0;
    for (int i = 0; i <= parts; i++) {
      float a = (at - half + 2 * half * i / parts) / 57.29578f;
      float nx = 180 + RIM * sinf(a), ny = 180 - RIM * cosf(a);
      if (i) ui.stroke(px, py, nx, ny, thick / 2, color);
      px = nx;
      py = ny;
    }
  }
};

class Tiles : public Game {  // 2048
 public:
  uint8_t board[16] = {};  // powers of two, 0 = empty
  int score = 0;
  bool over = false;

  void open() override {
    bool empty = true;
    for (uint8_t v : board) empty &= v == 0;
    if (empty) restart();
    over = !canMove();
    moving = 0;
    changed = true;
  }

  void restart() {
    memset(board, 0, sizeof board);
    score = 0;
    over = false;
    spawn();
    spawn();
    changed = true;
  }

  void tap(int, int y) override {
    if (over) return restart();
    if (y < 304) return;
    if (confirm > 0) {
      confirm = 0;
      restart();
      buzz = BUZZ_CLICK;
    } else {
      confirm = 2.5f;
    }
    changed = true;
  }

  void swipe(int dx, int dy) override {
    if (over) return;
    memcpy(before, board, sizeof board);
    uint8_t after[16] = {};
    int gained = 0;
    bool any = false;
    for (int lane = 0; lane < 4; lane++) {
      int out = 0;
      bool merged = false;
      for (int i = 0; i < 4; i++) {
        int from = cell(lane, i, dx, dy);
        slideTo[from] = from;
        uint8_t v = board[from];
        if (!v) continue;
        if (out && !merged && after[cell(lane, out - 1, dx, dy)] == v) {
          int to = cell(lane, out - 1, dx, dy);
          after[to] = v + 1;
          gained += 1 << (v + 1);
          slideTo[from] = to;
          merged = true;
        } else {
          int to = cell(lane, out++, dx, dy);
          after[to] = v;
          slideTo[from] = to;
          merged = false;
        }
        any |= slideTo[from] != from;
      }
    }
    if (!any) return;
    memcpy(board, after, sizeof board);
    score += gained;
    if (score > best) best = score;
    spawn();
    over = !canMove();
    moving = SLIDE_S;
    confirm = 0;
    buzz = over ? BUZZ_STRONG : gained ? BUZZ_CLICK : BUZZ_TICK;
  }

  bool step(float dt) override {
    bool redraw = changed;
    changed = false;
    if (moving > 0) {
      moving -= dt;
      redraw = true;
    }
    if (confirm > 0 && (confirm -= dt) <= 0) redraw = true;
    return redraw;
  }

  void draw(Ui &ui) override {
    ui.clear();
    char n[24];
    snprintf(n, sizeof n, "%d", score);
    ui.centered(kMedium, 42, n, WHITE);
    snprintf(n, sizeof n, "Best %d", best);
    ui.centered(kTiny, 62, n, GREY);
    for (int i = 0; i < 16; i++) ui.box(left(i), top(i), SIZE, SIZE, 13, rgb(32, 30, 37));
    if (moving > 0) {
      float t = 1 - moving / SLIDE_S;
      for (int i = 0; i < 16; i++)
        if (before[i])
          tile(ui, left(i) + (left(slideTo[i]) - left(i)) * t, top(i) + (top(slideTo[i]) - top(i)) * t, before[i]);
    } else {
      for (int i = 0; i < 16; i++)
        if (board[i]) tile(ui, left(i), top(i), board[i]);
    }
    if (over && moving <= 0) {
      ui.box(60, 146, 240, 72, 36, LAVENDER);
      ui.centered(kSmall, 176, "Game over", INK);
      ui.centered(kTiny, 201, "Tap for a new game", INK);
    } else {
      ui.pill(326, confirm > 0 ? "Tap again" : "New game", confirm > 0 ? RED : CARD, confirm > 0 ? INK : GREY);
    }
  }

  bool canMove() const {
    for (int i = 0; i < 16; i++) {
      if (!board[i] || (i % 4 < 3 && board[i] == board[i + 1]) || (i < 12 && board[i] == board[i + 4])) return true;
    }
    return false;
  }

 private:
  static constexpr int SIZE = 52, STEP = 57;
  static constexpr float SLIDE_S = 0.11f;
  uint8_t before[16] = {}, slideTo[16] = {};
  float moving = 0, confirm = 0;
  bool changed = true;

  static int left(int i) { return 68 + i % 4 * STEP; }
  static int top(int i) { return 74 + i / 4 * STEP; }

  // The i-th cell of a lane, counted from the side the tiles move towards.
  static int cell(int lane, int i, int dx, int dy) {
    if (dx || dy) {
      int along = dx + dy > 0 ? 3 - i : i;
      return dx ? lane * 4 + along : along * 4 + lane;
    }
    return 0;
  }

  void spawn() {
    int empty[16], count = 0;
    for (int i = 0; i < 16; i++)
      if (!board[i]) empty[count++] = i;
    if (count) board[empty[rand() % count]] = rand() % 10 ? 1 : 2;
  }

  static void tile(Ui &ui, int x, int y, int power) {
    static const uint16_t fill[] = {rgb(62, 58, 72),    rgb(84, 76, 104),  rgb(120, 104, 160), rgb(160, 140, 212),
                                    LAVENDER,           SKY_BLUE,          MINT,               CREAM,
                                    rgb(251, 197, 117), CORAL,             RED};
    int k = power - 1 > 10 ? 10 : power - 1;
    ui.box(x, y, SIZE, SIZE, 13, fill[k]);
    char n[8];
    snprintf(n, sizeof n, "%d", 1 << power);
    const bool small = strlen(n) > 2;
    ui.centeredAt(small ? kTiny : kMedium, x + SIZE / 2, y + (small ? 32 : 36), n, k < 3 ? WHITE : INK);
  }
};
