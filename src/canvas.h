// Draws only what changed. A page is first recorded: every drawing routine of Ui notes what it would draw, and adds a number for it to
// each of the tiles (24 x 24 pixels) it touches. A tile whose number is the same as last time holds the same picture and is left alone;
// the others are drawn again by playing the record back, clipped to them, on both processor cores. No Arduino calls; "preview record"
// (tools/preview.cpp) draws this way, to compare with drawing directly.
#pragma once
#include <new>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

class Ui;
constexpr int TILE = 24, TILES = 360 / TILE;

struct Tiles {  // what a picture holds, tile by tile; 0 = not known
  uint32_t at[TILES * TILES] = {};
  void forget() { memset(at, 0, sizeof at); }
};

struct Area { int16_t x, y, w, h; };

inline uint32_t hashBytes(uint32_t h, const void *data, size_t size) {
  const uint8_t *p = (const uint8_t *)data;
  for (; size >= 4; size -= 4, p += 4) {
    uint32_t v;
    memcpy(&v, p, 4);
    h = (h ^ v) * 0x9E3779B1u, h ^= h >> 15;
  }
  for (; size; size--) h = (h ^ *p++) * 0x01000193u;
  return h;
}
template <class T> uint32_t hashOne(uint32_t h, const T &v) { return hashBytes(h, &v, sizeof v); }
inline uint32_t hashOne(uint32_t h, const char *s) { return hashBytes(h, s, strlen(s) + 1); }  // text by what it says, not where it is
template <class... A> uint32_t hashOf(const A &...a) {
  uint32_t h = 2166136261u;
  ((h = hashOne(h, a)), ...);
  return h;
}

class Recorder {
 public:
  static constexpr int OPS = 1400;
  static constexpr size_t ROOM = 64 * 1024;
  struct Op {
    int16_t x0, y0, x1, y1;  // the pixels it can touch, the last ones included
    void (*run)(const void *, Ui &);
    const void *data;
  };
  Op *ops = nullptr;
  int count = 0;
  bool full = false;  // more than there is room for: the record is not usable
  bool borrowed = false;  // it points to pictures of others, which can change: it has to be drawn at once
  Tiles tiles;

  // room: where the record is kept (OPS * sizeof(Op) + ROOM bytes)
  void begin(void *room) { ops = (Op *)room, arena = (uint8_t *)room + OPS * sizeof(Op); }
  static constexpr size_t size() { return OPS * sizeof(Op) + ROOM; }

  void clear() {
    count = 0, used = 0, full = borrowed = false;
    for (uint32_t &t : tiles.at) t = 1;
  }

  const char *keep(const char *s) {
    const size_t n = strlen(s) + 1;
    char *p = (char *)take(n);
    if (p) memcpy(p, s, n);
    return p;
  }

  template <class Draw> void add(int x0, int y0, int x1, int y1, uint32_t hash, Draw draw) {
    if (!put(x0, y0, x1, y1, draw)) return;
    for (int ty = y0 / TILE; ty <= y1 / TILE; ty++)
      for (int tx = x0 / TILE; tx <= x1 / TILE; tx++) mark(tx, ty, hash);
  }

  // Part of a ring. Only the tiles the ring passes through count, and one that is wholly inside the drawn part does not depend on where
  // the part ends: when a bar grows, only its end is drawn again.
  template <class Draw> void addRing(float cx, float cy, float radius, float half, float start, float sweep, uint32_t look, Draw draw) {
    const float out = radius + half + 2;
    int x0 = (int)floorf(cx - out), y0 = (int)floorf(cy - out), x1 = (int)ceilf(cx + out), y1 = (int)ceilf(cy + out);
    if (!put(x0, y0, x1, y1, draw)) return;
    const uint32_t whole = hashOf(look, cx, cy, radius, half), ends = hashOf(whole, start, sweep);
    const float in = radius - half - 2, margin = (half + 3) / fmaxf(radius, 1) * 57.29578f;
    for (int ty = y0 / TILE; ty <= y1 / TILE; ty++) {
      for (int tx = x0 / TILE; tx <= x1 / TILE; tx++) {
        const float l = tx * TILE - 1 - cx, t = ty * TILE - 1 - cy, r = l + TILE + 2, b = t + TILE + 2;
        const float nx = l > 0 ? l : r < 0 ? r : 0, ny = t > 0 ? t : b < 0 ? b : 0;
        const float fx = fmaxf(fabsf(l), fabsf(r)), fy = fmaxf(fabsf(t), fabsf(b));
        if (nx * nx + ny * ny > out * out || (in > 0 && fx * fx + fy * fy < in * in)) continue;
        uint32_t h = ends;
        if (sweep >= 360) h = whole;
        else if (nx || ny) {
          float low = 1e9f, high = -1e9f;
          const float px[4] = {l, r, l, r}, py[4] = {t, t, b, b};
          for (int i = 0; i < 4; i++) {
            float deg = fmodf(atan2f(px[i], -py[i]) * 57.29578f - start, 360);
            if (deg < 0) deg += 360;
            low = fminf(low, deg), high = fmaxf(high, deg);
          }
          if (high - low < 180) {
            if (low > margin && high < sweep - margin) h = whole;
            else if (low > sweep + margin && high < 360 - margin) continue;  // in the gap
          }
        }
        mark(tx, ty, h);
      }
    }
  }

 private:
  uint8_t *arena = nullptr;
  size_t used = 0;

  void mark(int tx, int ty, uint32_t h) {
    uint32_t &t = tiles.at[ty * TILES + tx];
    t = ((t << 5 | t >> 27) ^ h) * 0x9E3779B1u;
  }
  void *take(size_t n) {
    used = (used + 7) & ~(size_t)7;
    if (used + n > ROOM) return full = true, nullptr;
    void *p = arena + used;
    used += n;
    return p;
  }
  // Notes a routine and clips its bounds to the screen; false if it is off it.
  template <class Draw> bool put(int &x0, int &y0, int &x1, int &y1, const Draw &draw) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 359) x1 = 359;
    if (y1 > 359) y1 = 359;
    if (x0 > x1 || y0 > y1) return false;
    static_assert(__is_trivially_copyable(Draw), "a record is never destroyed");
    void *p = take(sizeof(Draw));
    if (!p || count >= OPS) return full = true, false;
    new (p) Draw(draw);
    ops[count++] = {(int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, [](const void *d, Ui &u) { (*(const Draw *)d)(u); }, p};
    return true;
  }
};

// The areas where two pictures differ: runs of tiles, at most `most` long.
inline int changedAreas(const Tiles &now, const Tiles &before, Area *out, int most = TILES) {
  int n = 0;
  for (int ty = 0; ty < TILES; ty++) {
    for (int tx = 0; tx < TILES; tx++) {
      const int i = ty * TILES + tx;
      if (now.at[i] && now.at[i] == before.at[i]) continue;
      Area *last = n ? &out[n - 1] : nullptr;
      if (last && last->y == ty * TILE && last->x + last->w == tx * TILE && last->w < most * TILE) last->w += TILE;
      else out[n++] = {(int16_t)(tx * TILE), (int16_t)(ty * TILE), TILE, TILE};
    }
  }
  return n;
}
constexpr int AREAS_MAX = TILES * TILES;
