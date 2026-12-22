// Screen drawing into an RGB565 frame. No Arduino calls, so it also builds on
// the PC (tools/preview.cpp). The look follows figOS (github.com/lcoutodemos/figOS).
#pragma once
#include <vector>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "font.h"

constexpr int SCREEN = 360;

constexpr int SCROLL_SPEED_MAX = 10;
constexpr int QUICK_BUTTONS = 3, QUICK_NOTES = 3;  // QUICK_NOTES: what quickHit says for a tap on the notifications
constexpr int QUICK_X[QUICK_BUTTONS] = {108, 180, 252}, QUICK_Y = 262;
constexpr int OK_X = 110, OK_Y = 196, OK_W = 140, OK_H = 60;  // the button that ends an adjustment
constexpr int MEDIA_BUTTONS_Y = 218, MEDIA_DOTS_Y = 320;  // dots inside the position ring
constexpr int DICE = 6;
constexpr int DICE_SIDES[DICE] = {4, 6, 8, 10, 12, 20};
constexpr int SLICE_INNER = 57, SLICE_OUTER = 160;
constexpr int DECK_STEP = 62;  // pixels between controller buttons
constexpr int TIMER_CANCEL_MAX_X = 164, TIMER_BUTTONS_Y = 212;  // where a tap cancels a started timer

enum Page { PAGE_HOME, PAGE_STATS, PAGE_FORECAST, PAGE_CLAUDE, PAGE_TIMER, PAGE_SCROLL, PAGE_DECK, PAGE_MEDIA, PAGE_DICE, PAGE_COUNT };

struct Stats {
  int cpu = 0, cpuTemp = 0, ram = 0, ramTenthsGb = 0, gpu = 0, gpuTemp = 0;
};

// Text as the PC formats it; the weather is empty until it is known.
struct Clock {
  char time[8] = "", ampm[4] = "", date[16] = "", day[4] = "", city[32] = "";
  char temp[12] = "", sky[32] = "", range[32] = "";
  int icon = 0;
};

enum Icon {  // numbers are shared with ICONS in host/knob_stats.py
  ICON_NONE, ICON_SUN, ICON_MOON, ICON_PARTLY_DAY, ICON_PARTLY_NIGHT, ICON_CLOUD,
  ICON_FOG, ICON_RAIN, ICON_SLEET, ICON_SNOW, ICON_STORM
};

struct Day {  // forecast, as text from the PC
  char name[12] = "", high[12] = "", low[12] = "", chance[8] = "";  // chance of rain or snow
  int icon = 0;
};
constexpr int FORECAST_DAYS = 3;

struct Usage {  // Claude limits; reset and note are text from the PC
  int fiveHour = -1, sevenDay = -1;
  char fiveReset[28] = "", sevenReset[28] = "", note[28] = "";
};

struct Note {
  char app[44] = "", title[104] = "", body[104] = "";
};
constexpr int NOTES_KEPT = 3;

constexpr uint16_t rgb(int r, int g, int b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
constexpr uint16_t WHITE = rgb(237, 229, 244), GREY = rgb(169, 163, 177), TRACK = rgb(48, 46, 54);
constexpr uint16_t CARD = rgb(39, 36, 47), CHIP = rgb(70, 60, 96), INK = rgb(40, 32, 20);
constexpr uint16_t LAVENDER = rgb(214, 197, 255), CREAM = rgb(243, 224, 197), CORAL = rgb(255, 191, 172);
constexpr uint16_t MINT = rgb(156, 213, 147), SKY_BLUE = rgb(157, 203, 251), RED = rgb(255, 128, 115);

class Ui {
 public:
  explicit Ui(uint16_t *frame) : fb(frame) {}

  void stats(const Stats &s) {
    clear();
    char detail[24];
    snprintf(detail, sizeof detail, "%d°", s.cpuTemp);
    gauge(110, 132, "CPU", s.cpu, detail, LAVENDER);
    snprintf(detail, sizeof detail, "%d°", s.gpuTemp);
    gauge(250, 132, "GPU", s.gpu, detail, CREAM);
    snprintf(detail, sizeof detail, "%d.%d GB", s.ramTenthsGb / 10, s.ramTenthsGb % 10);
    gauge(180, 254, "RAM", s.ram, detail, MINT);
  }

  void volume(int percent, bool muted, const char *title, const char *artist) {
    clear();
    const uint16_t color = muted ? GREY : LAVENDER;
    dial(percent, color);
    char n[8];
    snprintf(n, sizeof n, "%d", percent);
    const bool media = title[0] != 0;
    centered(kNumber, media ? 158 : 206, n, muted ? GREY : WHITE);
    if (media) {
      fitted(kSmall, 202, title, 262, WHITE);
      fitted(kTiny, 228, artist, 240, GREY);
    }
    pill(media ? 272 : 256, muted ? "Muted" : "Volume", muted ? RED : CARD, muted ? INK : WHITE);
  }

  void clock(const Clock &c) {
    clear();
    int dateWidth = width(kSmall, c.date), dayWidth = width(kSmall, c.day) + 16;
    int x = (SCREEN - dateWidth - 8 - dayWidth) / 2;
    text(kSmall, x, 84, c.date, WHITE);
    if (c.day[0]) box(x + dateWidth + 8, 62, dayWidth, 30, 9, CHIP);
    text(kSmall, x + dateWidth + 16, 84, c.day, LAVENDER);
    int w = width(kClock, c.time), suffix = c.ampm[0] ? 4 + width(kTiny, c.ampm) : 0;
    x = (SCREEN - w - suffix) / 2;
    text(kClock, x, 178, c.time, WHITE);
    text(kTiny, x + w + 4, 178, c.ampm, GREY);
    if (!c.temp[0]) return;
    int iconWidth = c.icon ? 44 : 0;
    int inner = iconWidth + width(kMedium, c.temp);
    box((SCREEN - inner - 36) / 2, 204, inner + 36, 48, 24, CARD);
    icon(c.icon, (SCREEN - inner) / 2 + 16, 228, 0.6f, CARD);
    text(kMedium, (SCREEN - inner) / 2 + iconWidth, 238, c.temp, WHITE);
    fitted(kSmall, 281, c.sky, 260, WHITE);
    fitted(kTiny, 306, c.range, 200, GREY);
  }

  void forecast(const Clock &c, const Day *days) {
    if (!days[0].name[0]) return message("No forecast yet");
    clear();
    char city[sizeof c.city + 4];
    cut(city, kTiny, c.city, 150);
    if (city[0]) pill(63, city, CARD, WHITE);
    int iconWidth = c.icon ? 66 : 0, x = (SCREEN - iconWidth - width(kNumber, c.temp)) / 2;
    icon(c.icon, x + 26, 124, 0.95f, 0);
    text(kNumber, x + iconWidth, 150, c.temp, WHITE);
    char now[80];
    snprintf(now, sizeof now, "%s", c.sky);
    fitted(kSmall, 182, now, 300, WHITE);
    fitted(kTiny, 206, c.range, 280, GREY);
    stroke(76, 221, 284, 221, 0.6f, TRACK);
    for (int i = 0; i < FORECAST_DAYS; i++) {
      int cx = SCREEN / 2 + (i - 1) * 88;
      char temps[28];
      snprintf(temps, sizeof temps, "%s %s", days[i].high, days[i].low);
      centeredAt(kTiny, cx, 244, days[i].name, LAVENDER);
      icon(days[i].icon, cx, 266, 0.55f, 0);
      int w = width(kTiny, temps), left = cx - w / 2;
      text(kTiny, left, 304, days[i].high, WHITE);
      text(kTiny, left + w - width(kTiny, days[i].low), 304, days[i].low, GREY);
      if (i == 1) centeredAt(kTiny, cx, 326, days[i].chance, SKY_BLUE);
      else centeredAt(kTiny, cx + (i - 1) * -14, 326, days[i].chance, SKY_BLUE);
    }
  }

  void usage(const Usage &u) {
    if (u.fiveHour < 0 && u.sevenDay < 0) return message("No Claude data yet");
    clear();
    centered(kSmall, 66, "Claude", CORAL);
    limit(84, "5 hours", u.fiveHour, u.fiveReset);
    limit(184, "7 days", u.sevenDay, u.sevenReset);
    centered(kTiny, 306, u.note, GREY);
  }

  void timer(int seconds, int total, bool started, bool running) {
    clear();
    arc(180, 180, 171, 5, 0, 360, TRACK);
    if (total > 0) arc(180, 180, 171, 5, 0, 360.0f * seconds / total, CREAM);
    char t[12];
    snprintf(t, sizeof t, "%d:%02d", seconds / 60, seconds % 60);
    centered(kSmall, 92, started && !running ? "Paused" : "Timer", GREY);
    centered(kNumber, 180, t, started && !running ? GREY : WHITE);
    int cx = 180;
    if (started) {  // cancel, left of pause
      cx = TIMER_CANCEL_MAX_X + 54;
      disc(TIMER_CANCEL_MAX_X - 30, 252, 31, rgb(48, 46, 54));
      stroke(TIMER_CANCEL_MAX_X - 38, 244, TIMER_CANCEL_MAX_X - 22, 260, 1.6f, WHITE);
      stroke(TIMER_CANCEL_MAX_X - 38, 260, TIMER_CANCEL_MAX_X - 22, 244, 1.6f, WHITE);
    }
    disc(cx, 252, 38, CREAM);
    if (running) {
      stroke(cx - 8, 242, cx - 8, 262, 3.5f, INK);
      stroke(cx + 8, 242, cx + 8, 262, 3.5f, INK);
    } else {
      for (int i = 0; i <= 20; i++) stroke(cx - 7 + i, 252 - (20 - i) * 0.6f, cx - 7 + i, 252 + (20 - i) * 0.6f, 1, INK);
    }
  }

  void ringing(const char *label) {
    clear();
    arc(180, 180, 171, 7, 0, 360, RED);
    paragraph(kMedium, 146, 34, label, 280, WHITE);
    box(80, 216, 200, 64, 32, RED);
    centered(kSmall, 255, "Tap to stop", INK);
  }

  void notePopup(const Note &n) {
    clear();
    arc(180, 180, 171, 5, 0, 360, LAVENDER);
    char app[sizeof n.app + 4];
    cut(app, kTiny, n.app, 170);
    pill(86, app, CHIP, LAVENDER);
    int lines = paragraph(kMedium, 148, 34, n.title, 290, WHITE);
    paragraph(kSmall, 148 + lines * 34 + 6, 28, n.body, 270, GREY);
  }

  // Unread notifications, or else the time.
  void topLine(int count, const char *time) {
    if (count <= 0) return centered(kTiny, 36, time, GREY);
    char n[4];
    snprintf(n, sizeof n, "%d", count > 9 ? 9 : count);
    if (count > 9) strcat(n, "+");
    disc(180, 28, 16, LAVENDER);
    centered(kTiny, 34, n, INK);
  }

  void scroll(int position, int speed) {
    clear();
    arc(180, 180, 160, 12, 0, 360, TRACK);
    float a = position * 15 / 57.29578f;
    disc(180 + 160 * sinf(a), 180 - 160 * cosf(a), 13, 0);
    disc(180 + 160 * sinf(a), 180 - 160 * cosf(a), 9, SKY_BLUE);
    char n[8];
    snprintf(n, sizeof n, "%d", speed);
    centered(kNumber, 206, n, WHITE);
    pill(256, "Scroll speed", CARD, WHITE);
    disc(66, 180, 26, CARD);
    stroke(57, 180, 75, 180, 2, speed > 1 ? SKY_BLUE : TRACK);
    disc(294, 180, 26, CARD);
    stroke(285, 180, 303, 180, 2, speed < SCROLL_SPEED_MAX ? SKY_BLUE : TRACK);
    stroke(294, 171, 294, 189, 2, speed < SCROLL_SPEED_MAX ? SKY_BLUE : TRACK);
  }

  void pageDots(int current, int count, int y = 347) {
    if (count < 2 || current < 0) return;
    float half = (count - 1) * 6;
    stroke(180 - half, y, 180 + half, y, 8, 0);  // clear of a ring behind
    for (int p = 0; p < count; p++)
      disc(180 - half + p * 12, y, p == current ? 4 : 3, p == current ? WHITE : rgb(92, 88, 100));
  }

  void message(const char *text) {
    clear();
    centered(kMedium, 188, text, GREY);
  }

  // Buttons that act on the PC. scroll = the one in the middle, between two while moving.
  void deck(const char (*labels)[24], int count, float scroll, bool pressed) {
    if (!count) return message("No buttons yet");
    clear();
    for (int i = 0; i < count; i++) {
      const float d = i - scroll, away = fabsf(d);
      if (away > 2.4f) continue;
      auto between = [&](float at0, float at1, float at2) {
        return away < 1 ? at0 + (at1 - at0) * away : at1 + (at2 - at1) * (away - 1);
      };
      const int w = between(296, 256, 180), h = between(60, 50, 42), cy = 180 + lroundf(d * DECK_STEP);
      const bool middle = away < 0.5f;
      uint16_t fill = away < 1 ? mix(CARD, pressed ? MINT : LAVENDER, (int)(255 * fmaxf(0, 1 - away * 1.6f)))
                               : mix(CARD, 0, (int)(255 * fminf(1, (away - 1) / 1.4f)));
      box((SCREEN - w) / 2, cy - h / 2, w, h, h / 2, fill);
      fitted(middle ? kSmall : kTiny, cy + (middle ? 8 : 6), labels[i], w - 40,
             away < 0.3f ? INK : away < 1.5f ? WHITE : GREY);
    }
  }

  // A slice of the screen for each die, clockwise from the top; the last roll in the middle.
  // shown = number on each die, 0 = not rolled yet; roll = 0-1 while it tumbles, 1 = landed;
  // scale 1 = at rest;
  // lit = 0-255, how bright its slice is; last = the die rolled last, or -1.
  void dice(const int *shown, const float *roll, const float *scale, const int *lit, int last) {
    clear();
    static const uint16_t colors[DICE] = {CORAL, SKY_BLUE, MINT, LAVENDER, RED, CREAM};
    static const int numberAt[DICE] = {13, 13, 5, 4, 7, 6};  // baseline, on the front face
    uint16_t fills[DICE];
    for (int i = 0; i < DICE; i++) fills[i] = mix(CARD, colors[i], lit[i]);
    slices(fills);
    char text[8];
    for (int i = 0; i < DICE; i++) {
      const float a = (i + 0.5f) * 6.28319f / DICE;
      const int x = 180 + lroundf(110 * sinf(a)), y = 180 - lroundf(110 * cosf(a));
      if (roll[i] >= 1) die(i, x, y, scale[i] * 0.74f, colors[i], fills[i]);
      else if (i != last) tumble(i, x, y, 32, roll[i], colors[i], fills[i]);
      snprintf(text, sizeof text, "%d", shown[i]);
      if (shown[i] && roll[i] >= 1) centeredAt(kTiny, x + (i == 0 ? -1 : i == 1 ? -6 : 0), y + numberAt[i], text, WHITE);
    }
    if (last < 0) {
      centered(kTiny, 178, "Tap a", GREY);
      centered(kTiny, 198, "die", GREY);
      return;
    }
    if (roll[last] < 1) {  // from its slice to the middle, bouncing lower each time
      const float a = (last + 0.5f) * 6.28319f / DICE, t = roll[last], away = t < 0.25f ? (1 - t * 4) * (1 - t * 4) : 0;
      const float bounce = fabsf(cosf(t * t * 3.14159f * 3.5f)) * (1 - t) * 16;
      tumble(last, 180 + 110 * away * sinf(a), 180 - 110 * away * cosf(a) - bounce, 48 - 14 * away, t, colors[last], 0);
      return;
    }
    snprintf(text, sizeof text, "%d", shown[last]);
    centered(kNumber, 206, text, colors[last]);
  }

  // The die whose slice this is, DICE for the middle, -1 outside.
  static int diceHit(int x, int y) {
    const float dx = x - 180, dy = y - 180, r = sqrtf(dx * dx + dy * dy);
    if (r < SLICE_INNER) return DICE;
    if (r > SLICE_OUTER + 12) return -1;
    float a = atan2f(dx, -dy) / 6.28319f;
    if (a < 0) a += 1;
    return (int)(a * DICE) % DICE;
  }

  // Six equal slices with a hole in the middle, a gap between them and soft corners.
  // The shape is worked out once and kept as runs of whole pixels and single edge pixels.
  void slices(const uint16_t *fills) {
    struct Run { uint16_t y, x, length, slice; };
    struct Edge { uint32_t at : 17, slice : 3, coverage : 8; };
    static std::vector<Run> runs;
    static std::vector<Edge> edges;
    if (runs.empty()) shapeSlices(runs, edges);
    for (const Run &run : runs) {
      uint16_t *p = fb + run.y * SCREEN + run.x;
      const uint16_t fill = fills[run.slice];
      for (int i = 0; i < run.length; i++) p[i] = fill;
    }
    for (const Edge &e : edges) fb[e.at] = mix(fb[e.at], fills[e.slice], e.coverage);
  }

  template <class Runs, class Edges>
  static void shapeSlices(Runs &runs, Edges &edges) {
    constexpr float ROUND = 12, GAP = 3;  // GAP = half the space between two
    constexpr float solidIn = (SLICE_INNER + ROUND) * (SLICE_INNER + ROUND), solidOut = (SLICE_OUTER - ROUND) * (SLICE_OUTER - ROUND);
    constexpr float in2 = (SLICE_INNER - 1) * (SLICE_INNER - 1), out2 = (SLICE_OUTER + 1) * (SLICE_OUTER + 1);
    for (int y = 180 - SLICE_OUTER - 1; y <= 180 + SLICE_OUTER; y++) {
      for (int x = 180 - SLICE_OUTER - 1; x <= 180 + SLICE_OUTER; x++) {
        const float dx = x + 0.5f - 180, dy = y + 0.5f - 180, d2 = dx * dx + dy * dy;
        if (d2 < in2 || d2 > out2) continue;
        // Distances from the three lines between slices: upright, and 60 degrees either way.
        const float p = dx, q = dx * 0.5f + dy * 0.86603f, r = dx * 0.5f - dy * 0.86603f;
        const int slice = p >= 0 ? (q < 0 ? 0 : r > 0 ? 1 : 2) : (q > 0 ? 3 : r < 0 ? 4 : 5);
        const float side = fminf(fabsf(p), fminf(fabsf(q), fabsf(r))) - GAP - ROUND;
        auto solid = [&] {
          if (!runs.empty() && runs.back().y == y && runs.back().slice == slice && runs.back().x + runs.back().length == x) runs.back().length++;
          else runs.push_back({(uint16_t)y, (uint16_t)x, 1, (uint16_t)slice});
        };
        if (side >= 0 && d2 > solidIn && d2 < solidOut) {
          solid();
          continue;
        }
        const float d = sqrtf(d2), rim = fminf(SLICE_OUTER - d, d - SLICE_INNER) - ROUND;
        const float inside = side < 0 && rim < 0 ? ROUND - sqrtf(side * side + rim * rim) : fminf(side, rim) + ROUND;
        const float coverage = inside + 0.5f;
        if (coverage >= 1) solid();
        else if (coverage > 0) edges.push_back({(uint32_t)(y * SCREEN + x), (uint32_t)slice, (uint32_t)(coverage * 255)});
      }
    }
  }

  // The solid itself as a wire frame, turning; the far edges are dimmer.
  void tumble(int kind, float cx, float cy, float size, float roll, uint16_t color, uint16_t behind) {
    static Solid solids[DICE];
    Solid &s = solids[kind];
    if (!s.points) s.build(DICE_SIDES[kind]);
    const float left = (1 - roll) * (1 - roll);  // slows to a stop
    const float a = 0.5f + 11 * left, b = 0.35f - 8 * left, ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
    float px[20], py[20], pz[20];
    for (int i = 0; i < s.points; i++) {
      const float *v = s.at[i], y = v[1] * ca - v[2] * sa, z = v[1] * sa + v[2] * ca, x = v[0] * cb + z * sb;
      pz[i] = z * cb - v[0] * sb;
      const float nearer = size / (1.12f - 0.12f * pz[i]);
      px[i] = cx + x * nearer;
      py[i] = cy + y * nearer;
    }
    // Every edge is a hairline, the far ones dimmer; the thick pen goes only round the outline of what is seen,
    // wherever that falls as the die turns, as it does round the die at rest.
    for (int pass = 0; pass < 2; pass++) {  // far edges first
      for (int e = 0; e < s.edges; e++) {
        const int i = s.edge[e][0], j = s.edge[e][1];
        const float depth = (pz[i] + pz[j]) / 2;
        if ((depth > 0) != (pass == 1)) continue;
        stroke(px[i], py[i], px[j], py[j], INNER_PEN, mix(color, behind, pass ? 110 : 170));
      }
    }
    int order[20], hull[41], h = 0;  // the outline: the corners round the edge, found by sweeping across them
    for (int i = 0; i < s.points; i++) {
      int k = i;
      while (k > 0 && (px[order[k - 1]] > px[i] || (px[order[k - 1]] == px[i] && py[order[k - 1]] > py[i]))) order[k] = order[k - 1], k--;
      order[k] = i;
    }
    auto turn = [&](int o, int a, int b) { return (px[a] - px[o]) * (py[b] - py[o]) - (py[a] - py[o]) * (px[b] - px[o]); };
    for (int i = 0; i < s.points; i++) {
      while (h >= 2 && turn(hull[h - 2], hull[h - 1], order[i]) <= 0) h--;
      hull[h++] = order[i];
    }
    for (int i = s.points - 2, from = h + 1; i >= 0; i--) {
      while (h >= from && turn(hull[h - 2], hull[h - 1], order[i]) <= 0) h--;
      hull[h++] = order[i];
    }
    for (int k = 0; k + 1 < h; k++) stroke(px[hull[k]], py[hull[k]], px[hull[k + 1]], py[hull[k + 1]], OUTER_PEN, color);
  }

  struct Solid {
    float at[20][3];
    uint8_t edge[30][2];
    int points = 0, edges = 0;
    void add(float x, float y, float z) {
      const float r = sqrtf(x * x + y * y + z * z);
      at[points][0] = x / r, at[points][1] = y / r, at[points++][2] = z / r;
    }
    void build(int sides) {
      const float g = 1.618034f;  // golden ratio
      if (sides == 10) {
        for (int i = 0; i < 10; i++) {
          const float a = i * 0.628319f;
          at[points][0] = 0.95f * sinf(a), at[points][1] = i % 2 ? 0.1056f : -0.1056f, at[points++][2] = 0.95f * cosf(a);
          edge[edges][0] = i, edge[edges++][1] = (i + 1) % 10;
          edge[edges][0] = i, edge[edges++][1] = i % 2 ? 11 : 10;
        }
        add(0, -1, 0);
        add(0, 1, 0);
        return;
      }
      if (sides == 4) {
        add(1, 1, 1), add(1, -1, -1), add(-1, 1, -1), add(-1, -1, 1);
      } else if (sides == 8) {
        for (int k = -1; k <= 1; k += 2) add(k, 0, 0), add(0, k, 0), add(0, 0, k);
      } else {
        if (sides != 20)
          for (int k = 0; k < 8; k++) add(k & 1 ? 1 : -1, k & 2 ? 1 : -1, k & 4 ? 1 : -1);
        for (int k = 0; k < 4 && sides != 6; k++) {
          const float p = (k & 1 ? 1 : -1) * (sides == 12 ? 1 / g : 1), q = (k & 2 ? 1 : -1) * g;
          add(0, p, q), add(p, q, 0), add(q, 0, p);
        }
      }
      auto apart = [&](int i, int j) {
        float d = 0;
        for (int k = 0; k < 3; k++) d += (at[i][k] - at[j][k]) * (at[i][k] - at[j][k]);
        return d;
      };
      float shortest = 9;  // every edge of these is equally long, and nothing else is as short
      for (int i = 0; i < points; i++) for (int j = 0; j < i; j++) shortest = fminf(shortest, apart(i, j));
      for (int i = 0; i < points; i++)
        for (int j = 0; j < i; j++)
          if (apart(i, j) < shortest * 1.05f && edges < 30) edge[edges][0] = i, edge[edges++][1] = j;
    }
  };

  static constexpr float OUTER_PEN = 2.1f, INNER_PEN = 0.65f;  // half line widths: a thick outline, hairline edges inside

  void die(int kind, int cx, int cy, float scale, uint16_t color, uint16_t behind) {
    const uint16_t inner = mix(color, behind, 110);
    // Corners from the middle at rest, then pairs of corners to join: first the outline, then the inner edges.
    struct Shape {
      int8_t at[15][2];
      int8_t outline, edges;
      int8_t join[20][2];
    };
    static const Shape shapes[DICE] = {
        {{{-10, -44}, {-46, 28}, {22, 40}, {46, 14}}, 4, 5, {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {0, 2}}},
        {{{-38, -22}, {-20, -40}, {40, -40}, {40, 20}, {22, 38}, {-38, 38}, {22, -22}}, 6, 9,
         {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 0}, {6, 0}, {6, 2}, {6, 4}}},
        {{{0, -48}, {42, -24}, {42, 24}, {0, 48}, {-42, 24}, {-42, -24}}, 6, 9,
         {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 0}, {0, 2}, {2, 4}, {4, 0}}},
        {{{0, -48}, {46, -10}, {46, 12}, {0, 48}, {-46, 12}, {-46, -10}, {25, 11}, {0, 24}, {-25, 11}}, 6, 12,
         {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 0}, {0, 6}, {6, 7}, {7, 8}, {8, 0}, {6, 2}, {8, 4}}},
        {{{0, -47}, {28, -38}, {45, -15}, {45, 15}, {28, 38}, {0, 47}, {-28, 38}, {-45, 15}, {-45, -15}, {-28, -38},
          {0, -28}, {27, -9}, {17, 23}, {-17, 23}, {-27, -9}}, 10, 20,
         {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 7}, {7, 8}, {8, 9}, {9, 0}, {10, 11}, {11, 12}, {12, 13},
          {13, 14}, {14, 10}, {10, 0}, {11, 2}, {12, 4}, {13, 6}, {14, 8}}},
        {{{0, -50}, {43, -25}, {43, 25}, {0, 50}, {-43, 25}, {-43, -25}, {0, -28}, {25, 15}, {-25, 15}}, 6, 18,
         {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 0}, {6, 7}, {7, 8}, {8, 6}, {6, 0}, {6, 1}, {6, 5},
          {7, 1}, {7, 2}, {7, 3}, {8, 3}, {8, 4}, {8, 5}}},
    };
    const Shape &s = shapes[kind];
    auto X = [&](int i) { return cx + s.at[i][0] * scale; };
    auto Y = [&](int i) { return cy + s.at[i][1] * scale; };
    if (kind == 3) stroke(X(7), Y(7), X(3), Y(3), INNER_PEN, inner);
    for (int e = s.edges - 1; e >= 0; e--) {  // the outline last, over the ends of the others
      const int a = s.join[e][0], b = s.join[e][1];
      const bool outer = e < s.outline;
      stroke(X(a), Y(a), X(b), Y(b), outer ? OUTER_PEN : INNER_PEN, outer ? color : inner);
    }
  }

  // seconds < 0: the player does not say where it is.
  void media(const char *title, const char *artist, bool playing, int seconds, int length, bool canSeek) {
    if (!title[0]) return message("Nothing playing");
    clear();
    const uint16_t pink = rgb(255, 170, 200);
    arc(180, 180, 169, 6, 0, 360, TRACK);
    if (length > 0 && seconds >= 0) {
      const float at = 360.0f * (seconds < length ? seconds : length) / length;
      arc(180, 180, 169, 6, 0, at, pink);
      if (canSeek) {
        const float x = 180 + 169 * sinf(at / 57.29578f), y = 180 - 169 * cosf(at / 57.29578f);
        disc(x, y, 10, 0);
        disc(x, y, 7, pink);
      }
    }
    const int lines = paragraph(kMedium, width(kMedium, title) > 270 ? 88 : 106, 32, title, 270, WHITE);
    fitted(kSmall, lines > 1 ? 150 : 140, artist, 270, GREY);
    for (int side = -1; side <= 1; side += 2) {
      const int x = 180 + side * 84;
      disc(x, MEDIA_BUTTONS_Y, 27, TRACK);
      triangle(x - side * 2, MEDIA_BUTTONS_Y, 8, side, WHITE);
      stroke(x + side * 9, MEDIA_BUTTONS_Y - 7, x + side * 9, MEDIA_BUTTONS_Y + 7, 1.5f, WHITE);
    }
    disc(180, MEDIA_BUTTONS_Y, 38, pink);
    if (playing) {
      stroke(172, MEDIA_BUTTONS_Y - 10, 172, MEDIA_BUTTONS_Y + 10, 3.5f, INK);
      stroke(188, MEDIA_BUTTONS_Y - 10, 188, MEDIA_BUTTONS_Y + 10, 3.5f, INK);
    } else {
      triangle(182, MEDIA_BUTTONS_Y, 12, 1, INK);
    }
    if (seconds < 0) return;
    char a[12], b[12], both[28];
    clockTime(a, sizeof a, seconds);
    clockTime(b, sizeof b, length);
    snprintf(both, sizeof both, length > 0 ? "%s / %s" : "%s", a, b);
    centered(kTiny, 290, both, GREY);
  }

  static void clockTime(char *out, size_t size, int s) {
    if (s >= 3600) snprintf(out, size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, size, "%d:%02d", s / 60, s % 60);
  }

  // Pointing left (-1) or right (1), middle at x.
  void triangle(int x, int y, int size, int direction, uint16_t color) {
    for (int i = 0; i <= 2 * size; i++) {
      const float half = (2 * size - i) * 0.6f;
      stroke(x + direction * (i - size), y - half, x + direction * (i - size), y + half, 1, color);
    }
  }

  // Swiped down: the notifications, then buttons for brightness, vibrate and quiet.
  void quickPanel(const Note *list, int unread, bool vibrate, bool quiet) {
    clear();
    if (!unread) {
      centered(kSmall, 132, "No notifications", GREY);
    } else {
      for (int i = 0; i < 2 && i < NOTES_KEPT && i < unread; i++) {
        const int w = i ? 292 : 260, x = (SCREEN - w) / 2, y = 64 + i * 70;
        char line[136];
        box(x, y, w, 64, 24, CARD);
        cut(line, kTiny, list[i].app, w - 40);
        text(kTiny, x + 20, y + 26, line, LAVENDER);
        cut(line, kSmall, list[i].title, w - 40);
        text(kSmall, x + 20, y + 51, line, WHITE);
      }
      char more[24];
      if (unread > 2) snprintf(more, sizeof more, "%d more, tap to clear", unread - 2);
      else snprintf(more, sizeof more, "Tap to clear");
      centered(kTiny, 216, more, GREY);
    }
    const bool on[QUICK_BUTTONS] = {false, vibrate, quiet};
    for (int i = 0; i < QUICK_BUTTONS; i++) {
      const int cx = QUICK_X[i], cy = QUICK_Y;
      const uint16_t ink = on[i] ? INK : WHITE, back = on[i] ? LAVENDER : TRACK;
      disc(cx, cy, 29, back);
      if (i == 0) {  // a sun
        disc(cx, cy, 7, ink);
        for (int k = 0; k < 8; k++) {
          const float a = k * 0.785398f, s = sinf(a), c = cosf(a);
          stroke(cx + 12 * s, cy - 12 * c, cx + 16 * s, cy - 16 * c, 1.5f, ink);
        }
      } else if (i == 1) {  // a phone shaking
        box(cx - 7, cy - 12, 14, 24, 4, ink);
        for (int side = -1; side <= 1; side += 2) stroke(cx + side * 14, cy - 7, cx + side * 14, cy + 7, 1.5f, ink);
      } else {  // a moon
        disc(cx - 1, cy, 13, ink);
        disc(cx + 6, cy - 5, 11, back);
      }
    }
    stroke(164, 346, 196, 346, 2, GREY);
  }

  // The brightness: a dial and the number to turn the knob for, and OK in the middle to go back.
  void adjust(const char *label, int value, bool known, uint16_t color) {
    clear();
    dial(known ? value : 0, color);
    char n[8];
    if (known) snprintf(n, sizeof n, "%d", value);
    else snprintf(n, sizeof n, "--");
    centered(kSmall, 98, label, GREY);
    centered(kNumber, 164, n, WHITE);
    box(OK_X, OK_Y, OK_W, OK_H, OK_H / 2, color);
    centered(kSmall, OK_Y + 40, "OK", INK);
  }

  static bool okHit(int x, int y) { return x > OK_X - 16 && x < OK_X + OK_W + 16 && y > OK_Y - 16 && y < OK_Y + OK_H + 24; }

  // A button of quickPanel, or QUICK_NOTES for the notifications above them, or -1.
  static int quickHit(int x, int y) {
    for (int i = 0; i < QUICK_BUTTONS; i++)
      if (abs(x - QUICK_X[i]) < 34 && abs(y - QUICK_Y) < 40) return i;
    return y < 232 && y > 48 ? QUICK_NOTES : -1;
  }

  // Where the i-th of count icons goes: rows of three, a short last row in the middle; ten make 3, 4, 3, eleven 3, 4, 4.
  static void launcherSpot(int i, int count, int &x, int &y) {
    if (count > 9) {
      const int row = i < 3 ? 0 : i < 7 ? 1 : 2, inRow = row == 0 ? 3 : row == 1 ? 4 : count - 7;
      const int at = i - (row == 0 ? 0 : row == 1 ? 3 : 7);
      x = 180 + (2 * at - (inRow - 1)) * (row == 2 && inRow == 4 ? 37 : 40);
      y = 186 + (row - 1) * 78;
      return;
    }
    const int rows = (count + 2) / 3, row = i / 3, inRow = row < rows - 1 ? 3 : count - row * 3;
    x = 180 + (2 * (i % 3) - (inRow - 1)) * 44;
    y = 190 + (2 * row - (rows - 1)) * 44;
  }

  static int launcherHit(int x, int y, int count) {
    int best = -1, nearest = 44 * 44;
    for (int i = 0; i < count; i++) {
      int cx, cy;
      launcherSpot(i, count, cx, cy);
      const int d2 = (x - cx) * (x - cx) + (y - cy) * (y - cy);
      if (d2 <= nearest) nearest = d2, best = i;
    }
    return best;
  }

  void launcher(const int *pages, int count, int selected) {
    static const char *const names[PAGE_COUNT] = {"Clock", "PC stats", "Weather", "Claude", "Timer",
                                                  "Scroll", "Controller", "Now playing", "Dice"};
    clear();
    if (selected < count) centered(kSmall, 48, names[pages[selected]], WHITE);
    for (int i = 0; i < count; i++) {
      int x, y;
      launcherSpot(i, count, x, y);
      if (i == selected) arc(x, y, 38, 3, 0, 360, WHITE);
      pageIcon(pages[i], x, y);
    }
    stroke(164, 14, 196, 14, 2, GREY);
  }

  void pageIcon(int page, int x, int y) {
    static const uint16_t fills[PAGE_COUNT] = {LAVENDER, MINT, rgb(38, 68, 98), CORAL, CREAM,
                                               SKY_BLUE, rgb(200, 170, 240), rgb(255, 170, 200), MINT};
    const uint16_t fill = fills[page];
    disc(x, y, 33, fill);
    switch (page) {
      case PAGE_HOME:
        arc(x, y, 16, 3.5f, 0, 360, INK);
        stroke(x, y, x, y - 9, 1.7f, INK);
        stroke(x, y, x + 7, y + 3, 1.7f, INK);
        break;
      case PAGE_STATS:
        for (int i = 0; i < 3; i++) stroke(x - 12 + i * 12, y + 12, x - 12 + i * 12, y + 2 - (i == 1 ? 14 : i * 4), 3.2f, INK);
        break;
      case PAGE_FORECAST: icon(ICON_PARTLY_DAY, x, y, 0.75f, fill); break;
      case PAGE_CLAUDE:
        for (int i = 0; i < 10; i++) {
          const float a = i * 0.6283f;
          stroke(x + 4 * sinf(a), y - 4 * cosf(a), x + 16 * sinf(a), y - 16 * cosf(a), 1.8f, INK);
        }
        break;
      case PAGE_TIMER:
        arc(x, y + 2, 14, 3.5f, 0, 360, INK);
        stroke(x - 4, y - 18, x + 4, y - 18, 1.8f, INK);
        stroke(x, y + 2, x + 5, y - 5, 1.7f, INK);
        break;
      case PAGE_SCROLL:
        box(x - 11, y - 17, 22, 34, 11, INK);
        box(x - 8, y - 14, 16, 28, 8, fill);
        stroke(x, y - 8, x, y - 3, 1.8f, INK);
        break;
      case PAGE_DECK:  // stacked buttons
        for (int i = -1; i <= 1; i++) stroke(x - (i ? 8 : 13), y + i * 11, x + (i ? 8 : 13), y + i * 11, i ? 2.6f : 4, INK);
        break;
      case PAGE_DICE:
        box(x - 15, y - 15, 30, 30, 7, INK);
        for (int i = -1; i <= 1; i++) disc(x + i * 8, y + i * 8, 2.8f, fill);
        for (int i = -1; i <= 1; i += 2) disc(x + i * 8, y - i * 8, 2.8f, fill);
        break;
      case PAGE_MEDIA:  // a note
        disc(x - 8, y + 11, 6, INK);
        disc(x + 9, y + 7, 6, INK);
        stroke(x - 3.5f, y + 10, x - 3.5f, y - 12, 1.8f, INK);
        stroke(x + 13.5f, y + 6, x + 13.5f, y - 16, 1.8f, INK);
        stroke(x - 3, y - 11, x + 13, y - 15, 3, INK);
        break;
    }
  }

  // Drawing primitives.
  void clear() { memset(fb, 0, SCREEN * SCREEN * sizeof(uint16_t)); }

 private:
  uint16_t *fb;

 public:

  static uint16_t mix(uint16_t bg, uint16_t fg, int a) {  // a: 0..255
    int r = ((bg >> 11) * (255 - a) + (fg >> 11) * a) / 255;
    int g = (((bg >> 5) & 63) * (255 - a) + ((fg >> 5) & 63) * a) / 255;
    int b = ((bg & 31) * (255 - a) + (fg & 31) * a) / 255;
    return (r << 11) | (g << 5) | b;
  }

  // Arc clockwise from startDeg (0 = 12 o'clock), with round ends.
  void arc(float cx, float cy, float radius, float thick, float startDeg, float sweepDeg, uint16_t color) {
    if (sweepDeg <= 0) return;
    const float half = thick / 2, outer = radius + half + 1, inner = radius - half - 1;
    auto end = [&](float deg, float &x, float &y) {
      x = cx + radius * sinf(deg / 57.29578f);
      y = cy - radius * cosf(deg / 57.29578f);
    };
    const float solidInner = (radius - half + 0.5f) * (radius - half + 0.5f);
    const float solidOuter = half > 0.5f ? (radius + half - 0.5f) * (radius + half - 0.5f) : 0;
    float x0, y0, x1, y1;
    end(startDeg, x0, y0);
    end(startDeg + sweepDeg, x1, y1);
    int top = fmaxf(0, cy - outer), bottom = fminf(SCREEN - 1, cy + outer);
    for (int y = top; y <= bottom; y++) {
      const float dy = y - cy;
      const float reach = sqrtf(fmaxf(0, outer * outer - dy * dy));
      const float hole = fabsf(dy) < inner ? sqrtf(inner * inner - dy * dy) : 0;
      const int right = fminf(SCREEN - 1, cx + reach + 1);
      for (int x = fmaxf(0, cx - reach); x <= right; x++) {
        float dx = x - cx, d2 = dx * dx + dy * dy;
        if (hole > 2 && dx > -hole + 1 && dx < hole - 1) {  // jump over the inside
          x = (int)(cx + hole - 1);
          continue;
        }
        if (d2 > outer * outer || d2 < inner * inner) continue;
        const bool inside = d2 > solidInner && d2 < solidOuter;  // no square root needed
        float distance = inside ? 0 : fabsf(sqrtf(d2) - radius);
        if (sweepDeg < 360) {
          float deg = atan2f(dx, -dy) * 57.29578f - startDeg;
          while (deg < 0) deg += 360;
          if (deg > sweepDeg) distance = fminf(hypotf(x - x0, y - y0), hypotf(x - x1, y - y1));
        }
        blend(x, y, color, half + 0.5f - distance);
      }
    }
  }

  void blend(int x, int y, uint16_t color, float coverage) {
    if (coverage <= 0) return;
    uint16_t &px = fb[y * SCREEN + x];
    px = coverage >= 1 ? color : mix(px, color, (int)(coverage * 255));
  }

  void disc(float cx, float cy, float radius, uint16_t color) { stroke(cx, cy, cx, cy, radius, color); }

  // Rounded rectangle, inside the screen.
  void box(int x, int y, int w, int h, float radius, uint16_t color) {
    const int corner = (int)ceilf(radius);
    for (int j = 0; j < h; j++) {
      uint16_t *row = fb + (y + j) * SCREEN + x;
      const float dy = fmaxf(radius - j - 0.5f, j + 0.5f - (h - radius));
      const int inset = dy > 0 ? corner : 0;
      for (int i = inset; i < w - inset; i++) row[i] = color;
      for (int i = 0; i < inset; i++) {  // both corners of this row
        const float dx = radius - i - 0.5f;
        const float coverage = dx > 0 ? radius + 0.5f - sqrtf(dx * dx + dy * dy) : 1;
        blend(x + i, y + j, color, coverage);
        blend(x + w - 1 - i, y + j, color, coverage);
      }
    }
  }

  void pill(int cy, const char *label, uint16_t fill, uint16_t ink) {
    int w = width(kTiny, label) + 32;
    box((SCREEN - w) / 2, cy - 17, w, 34, 17, fill);
    centered(kTiny, cy + 6, label, ink);
  }

  // Volume dial: open at the bottom, with a handle at the level.
  void dial(int percent, uint16_t color) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    float at = 270.0f * percent / 100, a = (225 + at) / 57.29578f;
    arc(180, 180, 160, 14, 225, 270, TRACK);
    arc(180, 180, 160, 14, 225, at, color);
    float x = 180 + 160 * sinf(a), y = 180 - 160 * cosf(a);
    disc(x, y, 15, 0);
    disc(x, y, 10, color);
  }

  void gauge(int cx, int cy, const char *label, int percent, const char *detail, uint16_t color) {
    arc(cx, cy, 57, 8, 225, 270, TRACK);
    arc(cx, cy, 57, 8, 225, 2.7f * (percent > 100 ? 100 : percent), color);
    char p[8];
    snprintf(p, sizeof p, "%d%%", percent);
    centeredAt(kTiny, cx, cy - 19, label, color);
    centeredAt(kMedium, cx, cy + 11, p, WHITE);
    centeredAt(kTiny, cx, cy + 36, detail, GREY);
  }

  // Next UTF-8 character; advances s.
  static uint32_t next(const char *&s) {
    uint8_t c = *s++;
    if (c < 0x80) return c;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t code = c & (0x3F >> extra);
    while (extra-- > 0 && (*s & 0xC0) == 0x80) code = (code << 6) | (*s++ & 0x3F);
    return code;
  }

  static const Glyph *find(const Font &f, uint32_t code) {
    const Glyph *fallback = nullptr;
    for (int i = 0; i < f.count; i++) {
      if (f.glyphs[i].code == code) return &f.glyphs[i];
      if (f.glyphs[i].code == '?') fallback = &f.glyphs[i];
    }
    return fallback;
  }

  static int width(const Font &f, const char *s) {
    int w = 0;
    while (*s)
      if (const Glyph *g = find(f, next(s))) w += g->advance;
    return w;
  }

  void text(const Font &f, int x, int baseline, const char *s, uint16_t color) {
    while (*s) {
      const Glyph *g = find(f, next(s));
      if (!g) continue;
      for (int j = 0; j < g->h; j++) {
        for (int i = 0; i < g->w; i++) {
          int px = x + g->ox + i, py = baseline + g->oy + j;
          int a = f.data[g->offset + j * g->w + i];
          if (!a || px < 0 || py < 0 || px >= SCREEN || py >= SCREEN) continue;
          uint16_t &p = fb[py * SCREEN + px];
          p = mix(p, color, a);
        }
      }
      x += g->advance;
    }
  }

  // Copies s to out, cut with an ellipsis if wider than maxWidth. out holds up to 132 bytes.
  static void cut(char *out, const Font &f, const char *s, int maxWidth) {
    if (width(f, s) <= maxWidth) {
      strcpy(out, s);
      return;
    }
    int w = width(f, "\u2026"), len = 0;
    for (const char *p = s; *p;) {
      const char *start = p;
      const Glyph *g = find(f, next(p));
      if (g) w += g->advance;
      if (w > maxWidth || p - s > 128) break;
      memcpy(out + len, start, p - start);
      len += p - start;
    }
    while (len > 0 && out[len - 1] == ' ') len--;
    strcpy(out + len, "\u2026");
  }

  void fitted(const Font &f, int baseline, const char *s, int maxWidth, uint16_t color) {
    char line[136];
    cut(line, f, s, maxWidth);
    centered(f, baseline, line, color);
  }

  // Up to two centered lines; returns how many were used.
  int paragraph(const Font &f, int baseline, int lineHeight, const char *s, int maxWidth, uint16_t color) {
    char first[136] = "";
    if (!*s) return 0;
    if (width(f, s) <= maxWidth) {
      centered(f, baseline, s, color);
      return 1;
    }
    int split = 0;
    for (int i = 1; s[i] && i < 128; i++) {
      if (s[i] != ' ') continue;
      memcpy(first, s, i);
      first[i] = 0;
      if (width(f, first) > maxWidth) break;
      split = i;
    }
    if (!split) {  // one long word
      fitted(f, baseline, s, maxWidth, color);
      return 1;
    }
    first[split] = 0;
    centered(f, baseline, first, color);
    fitted(f, baseline + lineHeight, s + split + 1, maxWidth, color);
    return 2;
  }

  void centeredAt(const Font &f, int cx, int baseline, const char *s, uint16_t color) {
    text(f, cx - width(f, s) / 2, baseline, s, color);
  }

  // Line with round ends; a dot when both ends are the same point.
  void stroke(float x0, float y0, float x1, float y1, float radius, uint16_t color) {
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    const float edge2 = (radius + 0.5f) * (radius + 0.5f), solid2 = radius > 0.5f ? (radius - 0.5f) * (radius - 0.5f) : -1;
    int left = (int)(fminf(x0, x1) - radius - 1), right = (int)(fmaxf(x0, x1) + radius + 2);
    int top = (int)(fminf(y0, y1) - radius - 1), bottom = (int)(fmaxf(y0, y1) + radius + 2);
    for (int y = top < 0 ? 0 : top; y <= bottom && y < SCREEN; y++) {
      for (int x = left < 0 ? 0 : left; x <= right && x < SCREEN; x++) {
        float t = len2 > 0 ? fmaxf(0, fminf(1, ((x - x0) * dx + (y - y0) * dy) / len2)) : 0;
        float ex = x - x0 - t * dx, ey = y - y0 - t * dy;
        float d2 = ex * ex + ey * ey;
        if (d2 >= edge2) continue;
        if (d2 <= solid2) fb[y * SCREEN + x] = color;
        else blend(x, y, color, radius + 0.5f - sqrtf(d2));
      }
    }
  }

  // Outline weather icon about 60 pixels wide at scale 1; back = what it is drawn on.
  void icon(int kind, float cx, float cy, float s, uint16_t back) {
    const float pen = 1.7f / (s < 0.75f ? 0.75f : 1);  // half the line width
    auto line = [&](float x0, float y0, float x1, float y1, float r, uint16_t c) {
      stroke(cx + x0 * s, cy + y0 * s, cx + x1 * s, cy + y1 * s, r * s, c);
    };
    auto dot = [&](float x, float y, float r, uint16_t c) { line(x, y, x, y, r, c); };
    auto sun = [&](float x, float y, float k) {
      dot(x, y, 11 * k + pen, CREAM);
      dot(x, y, 11 * k - pen, back);
      for (int i = 0; i < 8; i++) {
        float ux = cosf(i * 0.785398f), uy = sinf(i * 0.785398f);
        line(x + ux * 19 * k, y + uy * 19 * k, x + ux * 24 * k, y + uy * 24 * k, pen, CREAM);
      }
    };
    auto moon = [&](float x, float y, float k) {
      dot(x, y, 18 * k, LAVENDER);
      dot(x + 9 * k, y - 6 * k, 16 * k, back);
    };
    auto cloud = [&](float x, float y) {
      const float grow[] = {pen + 3, pen, -pen};  // a gap behind it, the outline, the inside
      const uint16_t fill[] = {back, WHITE, back};
      for (int pass = 0; pass < 3; pass++) {
        line(x - 15, y + 7, x + 16, y + 7, 9 + grow[pass], fill[pass]);
        dot(x - 4, y - 3, 14 + grow[pass], fill[pass]);
        dot(x + 12, y + 2, 11 + grow[pass], fill[pass]);
      }
    };
    switch (kind) {
      case ICON_SUN: sun(0, 0, 1.1f); break;
      case ICON_MOON: moon(-2, 0, 1.15f); break;
      case ICON_PARTLY_DAY: sun(9, -9, 0.85f); cloud(-3, 8); break;
      case ICON_PARTLY_NIGHT: moon(10, -10, 0.8f); cloud(-3, 8); break;
      case ICON_CLOUD: cloud(0, 0); break;
      case ICON_FOG:
        cloud(0, -8);
        line(-20, 17, 16, 17, pen, GREY);
        line(-12, 25, 22, 25, pen, GREY);
        break;
      case ICON_RAIN:
        cloud(0, -8);
        for (int i = -1; i <= 1; i++) line(i * 12 + 2, 17, i * 12 - 2, 26, pen, SKY_BLUE);
        break;
      case ICON_SLEET:
        cloud(0, -8);
        line(-10, 17, -14, 26, pen, SKY_BLUE);
        dot(0, 22, 3, WHITE);
        line(14, 17, 10, 26, pen, SKY_BLUE);
        break;
      case ICON_SNOW:
        cloud(0, -8);
        dot(-13, 18, 2.8f, WHITE);
        dot(0, 25, 2.8f, WHITE);
        dot(13, 18, 2.8f, WHITE);
        break;
      case ICON_STORM:
        cloud(0, -8);
        line(4, 8, -4, 18, pen, CREAM);
        line(-4, 18, 5, 18, pen, CREAM);
        line(5, 18, -3, 28, pen, CREAM);
        break;
    }
  }

  void centered(const Font &f, int baseline, const char *s, uint16_t color) {
    text(f, (SCREEN - width(f, s)) / 2, baseline, s, color);
  }

  void limit(int y, const char *label, int percent, const char *reset) {
    char p[8] = "--";
    if (percent >= 0) snprintf(p, sizeof p, "%d%%", percent);
    box(38, y, 284, 92, 28, CARD);
    text(kSmall, 60, y + 33, label, WHITE);
    text(kMedium, 300 - width(kMedium, p), y + 34, p, WHITE);
    stroke(63, y + 50, 297, y + 50, 4, TRACK);
    if (percent > 0) stroke(63, y + 50, 63 + 234 * (percent > 100 ? 100 : percent) / 100.0f, y + 50, 4, percent >= 90 ? RED : CORAL);
    text(kTiny, 60, y + 77, reset, GREY);
  }
};
