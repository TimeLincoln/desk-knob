// Screen drawing into an RGB565 frame. No Arduino calls, so it also builds on
// the PC (tools/preview.cpp). The look follows figOS (github.com/lcoutodemos/figOS).
#pragma once
#include <vector>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "calendar.h"
#include "moon.h"
#include "font.h"
#include "font_narrow.h"
#include "canvas.h"
#include "motion.h"
#include "alarms.h"

// The weather pictures: small animated bitmaps, loaded from the SD card into memory when the knob starts (src/main.cpp, loadWeather).
// Colour is RGB565 and alpha 8 bit, frames one after another, WEATHER_ART pixels square. See tools/make_weather.py.
constexpr int WEATHER_ART = 80;
struct WeatherArt {
  const uint16_t *color = nullptr;
  const uint8_t *alpha = nullptr;
  int frames = 1, loopMs = 0, shiftX = 0, shiftY = 0;  // shift: how far the picture is off the middle of its frame
};
// A picture or its shadow as it comes out at one size and at one place between the pixels, made once: drawing it is then only copying.
struct Sprite {
  const uint8_t *of;  // the alphas it was made from
  float f, fx, fy;    // its size, and its middle past a whole pixel
  int16_t x, y, w, h;  // where it begins from that pixel, and only the part where there is something
  const uint16_t *color;  // none: black, a shadow
  const uint8_t *cover;
};
inline void *farMemory(size_t n) {
#ifdef ARDUINO
  return ps_malloc(n);
#else
  return malloc(n);
#endif
}
struct Sprites {
  static constexpr int MOST = 160;
  static constexpr size_t ROOM = 1536 * 1024;
  Sprite *all = nullptr;
  int count = 0;
  size_t used = 0;
  const Sprite *find(const uint8_t *of, bool shade, float f, float fx, float fy) const {
    for (int i = 0; i < count; i++) {
      const Sprite &s = all[i];
      if (s.of == of && !s.color == shade && s.f == f && fabsf(s.fx - fx) < 0.002f && fabsf(s.fy - fy) < 0.002f) return &s;
    }
    return nullptr;
  }
  bool full() const { return count >= MOST || used >= ROOM; }
  void clear() {  // only while no record that uses them is still to be drawn
    for (int i = 0; i < count; i++) free((void *)(all[i].color ? (const void *)all[i].color : all[i].cover));
    count = 0, used = 0;
  }
};
inline Sprites sprites;
inline WeatherArt kWeatherLine[10], kWeatherFlat[10];  // outlines, and coloured and flat; in the order of Icon after ICON_NONE

constexpr int SCREEN = 360;

constexpr int MEMO_DELETE_X = 302, MEMO_DELETE_ROOM = 52;  // the delete layer under a memo: where its trash can is, and how far the memo slides off it
constexpr int PAD_RADIUS = 162;  // the touchpad; a touch outside it is for the notification and menu swipes
constexpr int QUICK_BUTTONS = 4;
constexpr int QUICK_X[QUICK_BUTTONS] = {81, 147, 213, 279}, QUICK_Y = 258;
constexpr int OK_X = 110, OK_Y = 196, OK_W = 140, OK_H = 60;  // the button that ends an adjustment
constexpr int MEDIA_BUTTONS_Y = 218;
constexpr int DICE = 6;
constexpr int DICE_SIDES[DICE] = {4, 6, 8, 10, 12, 20};
constexpr uint16_t SOFT_GREY = ((200 >> 3) << 11) | ((202 >> 2) << 5) | (210 >> 3);  // the highlight on the settings list, network list and keyboard
constexpr int SLICE_INNER = 57, SLICE_OUTER = 160;
constexpr int TIMER_CANCEL_MAX_X = 164, TIMER_BUTTONS_Y = 212;  // where a tap cancels a started timer
constexpr int SWIPE_BACK_MOVE = 48;  // pixels sideways, on the forecast, to go back to the clock

// One row of a settings submenu (Wi-Fi, Bluetooth). kind: a plain row, a switch (off, on), a remembered thing that a swipe can forget, or a row that does nothing now.
enum MenuIcon { MI_NONE, MI_WIFI, MI_BLUETOOTH, MI_PLUS, MI_PC, MI_PHONE, MI_USB, MI_MUSIC };
// What is on or off, or chosen or not, on its way from the one to the other: switches, toggles, highlights. The program sets now, and draws again while moving is true.
struct Switches {
  struct One { uint32_t key = 0, seen = 0; float at = 0; Settle move; } one[24];
  uint32_t now = 0;
  bool moving = false;
  bool still = false;  // a picture for later: as it will be once all has settled
  void clear() { for (One &o : one) o = One(); }  // another list
  float where(uint32_t key, bool on) {
    One *o = one;
    for (One &x : one) {
      if (x.key == key) { o = &x; break; }
      if (x.seen < o->seen) o = &x;
    }
    if (o->key != key || still) *o = One(), o->key = key, o->at = on;
    o->seen = now;
    if (o->move.step(o->at, on, now, 0.02f)) moving = true;
    return o->at;
  }
};
inline Switches switches;

enum LinkKind { LINK_NONE, LINK_USB, LINK_WIFI, LINK_BLUETOOTH };
enum MenuKind { MK_PLAIN, MK_SWITCH_OFF, MK_SWITCH_ON, MK_FORGET, MK_DIM };
struct MenuRow {
  const char *name, *value;
  int icon, kind;
  bool slides = false;  // can be swiped away, whatever its kind
  bool lifted = false;  // held by a finger, to be put in another place
  float offset = 0;  // how far from its place it is drawn, in rows
  float grown = 0;  // 0 to 1: larger while it is held
  bool nameFirst = false;  // the name is the large line, the value the small one under it
};
enum Page { PAGE_HOME, PAGE_STATS, PAGE_SCROLL, PAGE_MEDIA, PAGE_DICE, PAGE_MEMO, PAGE_CAMERA, PAGE_CLAUDE, PAGE_SETTINGS, PAGE_COUNT };

struct Stats {
  int cpu = 0, cpuTemp = 0, ram = 0, ramTenthsGb = 0, gpu = 0, gpuTemp = 0;
  uint32_t netDown = 0, netUp = 0;  // bytes per second
  float at[3] = {};  // where the rings for cpu, ram and gpu stand: they glide to a new reading
};

// A cover image: 16 bit pixels, as the screen has them.
struct Art {
  const uint16_t *pixels = nullptr;
  int w = 0, h = 0;
};

// Text as the PC formats it; the weather is empty until it is known.
// The way the wind comes from, in degrees, from the last word of "12 mph NW" (eight points, so in steps of 45); -1 if there is none.
inline int windDegrees(const char *wind) {
  static const char *const points[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  const char *word = strrchr(wind, ' ');
  if (!word) return -1;
  for (int i = 0; i < 8; i++)
    if (!strcmp(word + 1, points[i])) return i * 45;
  return -1;
}

struct Clock {
  char time[8] = "", ampm[4] = "", date[16] = "", day[4] = "", city[32] = "";
  char temp[12] = "", sky[32] = "", range[32] = "", wind[20] = "";  // wind: speed, unit and direction (12 mph NW)
  int icon = 0, windDeg = -1;  // windDeg: the way the wind comes from, in degrees (-1: not known)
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

struct Hours {  // the coming hours, and what more is known about now
  static constexpr int MOST = 30;  // today to midnight, and a little of the night
  uint32_t start = 0;  // the first hour, in seconds since 1970 as if the local time was UTC
  int count = 0;
  int8_t temp[MOST] = {};
  uint8_t icon[MOST] = {}, chance[MOST] = {};
  char feels[8] = "", humidity[8] = "";
  // Which hours to show for the rest of today: n of them, evenly spread to midnight; when there are fewer left, on into the night.
  // now: like start. Returns how many there are, their places in at.
  int pick(uint32_t now, int n, int *at) const {
    const uint32_t first = (now / 3600 + 1) * 3600;
    const int hour = first / 3600 % 24, left = hour ? 24 - hour : 0, step = left > n ? (left - 1) / (n - 1) : 1;
    int got = 0;
    for (int i = 0; i < n; i++) {
      const uint32_t t = first + i * step * 3600;
      if (!start || t < start || (t - start) / 3600 >= (uint32_t)count) continue;
      at[got++] = (t - start) / 3600;
    }
    return got;
  }
};

struct Usage {  // Claude limits; the resets are text (usage.h)
  int fiveHour = -1, sevenDay = -1;
  char fiveReset[28] = "", sevenReset[28] = "";
  float live = 1;  // 0: old numbers, drawn in grey; between the two while the colours fade
};

// A notification. Its app is shown by its icon: a 32 x 32 mask (how much of each pixel is the picture) in the app's colour; one that came
// without (the PC's, say) gets a bell.
constexpr int NOTE_ICON = 32;
struct Note {
  char app[44] = "", title[104] = "", body[520] = "";
  uint8_t icon[NOTE_ICON * NOTE_ICON] = {};
  uint16_t color = 0;
  bool hasIcon = false, seen = false;
};
constexpr int NOTES_KEPT = 20;

constexpr uint16_t rgb(int r, int g, int b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
constexpr uint16_t WHITE = rgb(237, 229, 244), GREY = rgb(169, 163, 177), TRACK = rgb(48, 46, 54);
constexpr uint16_t CARD = rgb(39, 36, 47), CHIP = rgb(70, 60, 96), INK = rgb(40, 32, 20);
constexpr uint16_t LAVENDER = rgb(214, 197, 255), CREAM = rgb(243, 224, 197), CORAL = rgb(255, 191, 172);
constexpr uint16_t MINT = rgb(156, 213, 147), SKY_BLUE = rgb(157, 203, 251), RED = rgb(255, 128, 115);

class Ui {
 public:
  explicit Ui(uint16_t *frame) : fb(frame) {}
  // A small piece of fast memory instead of a whole picture: it holds this area and nothing else.
  void piece(uint16_t *memory, const Area &a) { wide = a.w, fb = memory - a.y * wide - a.x; }
  explicit Ui(Recorder &r) : fb(nullptr), rec(&r) { r.clear(); }  // notes what is drawn instead of drawing it

  // Plays a record back into the frame, only inside the area.
  void play(const Recorder &r, const Area &a) {
    left = a.x, top = a.y, right = a.x + a.w, bottom = a.y + a.h;
    for (int i = 0; i < r.count; i++) {
      const Recorder::Op &op = r.ops[i];
      if (op.x0 < right && op.x1 >= left && op.y0 < bottom && op.y1 >= top) op.run(op.data, *this);
    }
    left = top = 0, right = bottom = SCREEN;
  }

  // CPU and RAM as two rings round the edge, like the Claude limits, the network speeds in the middle.
  void stats(const Stats &s) {
    clear();
    // blue for the CPU, green for the memory, purple for the graphics card; each turns its own warning colour near full: the CPU red, the memory orange, the graphics card yellow
    const uint16_t colors[3] = {rgb(86, 156, 255), rgb(112, 214, 128), rgb(190, 108, 240)};
    const uint16_t warning[3] = {rgb(236, 58, 58), rgb(255, 140, 40), rgb(255, 214, 64)};  // red, orange, yellow
    const float radii[3] = {172, 164, 156};
    // the rings stop a little short of where the labels reach when they are all at their widest
    const char *labels[3] = {"CPU", "RAM", "GPU"}, *widest[3] = {"99%", "99%", "99%"};  // a full 100% pushes its neighbours a little, which is rare
    const float halfGap = (edgeSpan(labels, widest, 3) / 2.0f + 18) / 175 * 57.29578f;  // degrees either side of straight down
    const float start = 180 + halfGap, sweep = 360 - 2 * halfGap;
    char values[3][8];
    uint16_t shown[3];
    const char *rests[3] = {values[0], values[1], values[2]};
    for (int i = 0; i < 3; i++) {
      const float at = fmaxf(0, fminf(100, s.at[i]));
      shown[i] = mix(colors[i], warning[i], (int)(255 * fmaxf(0, fminf(1, (at - 87) / 3))));  // the warning from 90 on
      arc(180, 180, radii[i], 5, start, sweep, TRACK);
      if (at > 0.3f) arc(180, 180, radii[i], 5, start, sweep / 100 * at, shown[i]);
      snprintf(values[i], sizeof values[i], "%d%%", (int)lroundf(at));
    }
    ticks(start, sweep, radii[2]);
    edgeLabels(labels, rests, shown, 3, widest);
    netRow(146, false, s.netDown, rgb(72, 212, 196));  // teal down, orange up
    netRow(216, true, s.netUp, rgb(255, 150, 70));
  }

  // A speed with an arrow in front, centred on cy.
  void netRow(int cy, bool up, uint32_t bytesPerSecond, uint16_t color) {
    char value[12];
    const char *unit;
    if (bytesPerSecond >= 1000000) {
      const float mb = bytesPerSecond / 1e6f;
      snprintf(value, sizeof value, mb >= 100 ? "%.0f" : "%.1f", mb);
      unit = "MB/s";
    } else {
      snprintf(value, sizeof value, "%u", (unsigned)((bytesPerSecond + 500) / 1000));
      unit = "KB/s";
    }
    constexpr float K = 0.62f;  // the speed is drawn in the proportional number font, scaled down
    const int arrowW = 24, gap = 12, vw = lroundf(width(kTemp, value) * K), uw = width(kSmall, unit);
    int x = (SCREEN - (arrowW + gap + vw + 8 + uw)) / 2;
    const float ax = x + arrowW / 2.0f, dir = up ? -1.0f : 1.0f;  // the arrow points down or up
    stroke(ax, cy - 12 * dir, ax, cy + 12 * dir, 2.6f, color);
    stroke(ax - 9, cy + 3 * dir, ax, cy + 12 * dir, 2.6f, color);
    stroke(ax + 9, cy + 3 * dir, ax, cy + 12 * dir, 2.6f, color);
    x += arrowW + gap;
    textScaled(kTemp, x, cy + 17, value, WHITE, K);
    text(kSmall, x + vw + 8, cy + 17, unit, GREY);
  }

  bool onSpeaker = false;  // what is called headphones below is a Bluetooth speaker now
  // The volume, of the PC or (headphones) of the knob's own headphone output; an icon says which.
  void volume(int percent, bool muted, const char *title, const char *artist, bool headphones = false, float ring = -1) {  // ring: where the ring is while it glides to percent
    clear();
    const uint16_t color = muted ? GREY : LAVENDER;
    dial(ring < 0 ? percent : ring, color);
    char n[8];
    snprintf(n, sizeof n, "%d", percent);
    const bool media = title[0] != 0;
    centered(kNumber, media ? 158 : 206, n, muted ? GREY : WHITE);
    if (media) {
      fitted(kSmall, 202, title, 262, WHITE);
      fitted(kTiny, 228, artist, 240, GREY);
    }
    iconCentred(headphones ? onSpeaker ? 0xf001 : 0xf025 : 0xf108, 180, media ? 64 : 96, muted ? GREY : LAVENDER, media ? 0.8f : 0.95f);
    pill(media ? 272 : 256, muted ? "Muted" : headphones ? onSpeaker ? "Speaker" : "Headphones" : "PC volume", muted ? RED : CARD, muted ? INK : WHITE);
  }

  // The clock. timerLeft: seconds on a started timer, or -1 for none; the button beside the weather opens the timer.

  // usage: the Claude limits as bars round the edge, or null for none.
  // The time while it changes: each new digit comes up from below as the old one rises away, the last digit first.
  const char *rollFrom = "";
  int rollMs = -1;  // since the change
  int pressY = -1;  // where a finger is on a row, and how far that is pressed: 0 to 1
  float press = 0;
  int pressX = -1;
  float pressedAt(int cy, int h) const { return pressY >= cy - h / 2 && pressY <= cy + h / 2 ? press : 0; }
  // Everything that can be tapped is one of these: under a finger it grows a little and darkens.
  void button(int x, int y, int w, int h, float radius, uint16_t color) {
    const float p = pressX >= x && pressX < x + w ? pressedAt(y + h / 2, h) : 0;
    const int d = lroundf(p * PRESSED_GROWS);
    box(x - d, y - d, w + 2 * d, h + 2 * d, radius + d, mix(color, 0, (int)(PRESSED_DARKER * p)));
  }
  void roundButton(int cx, int cy, float radius, uint16_t color) {
    const float p = pressY >= 0 && hypotf(pressX - cx, pressY - cy) <= radius + 6 ? press : 0;
    disc(cx, cy, radius + p * PRESSED_GROWS, mix(color, 0, (int)(PRESSED_DARKER * p)));
  }
  void pressSlice(uint16_t *fills, int n) const {
    if (press <= 0 || pressY < 0) return;
    const int i = sliceHit(pressX, pressY, n);
    if (i >= 0 && i < n) fills[i] = mix(fills[i], 0, (int)(PRESSED_DARKER * 1.5f * press));
  }
  static constexpr int ROLL_ONE = 380, ROLL_NEXT = 60, ROLL_MS = ROLL_ONE + 4 * ROLL_NEXT;
  void rolling(const Font &f, float x, int base, const char *now, float k) {
    const int n = strlen(now), before = strlen(rollFrom);
    for (int i = 0; i < n; i++) {
      const int at = before - n + i, late = n - 1 - i;  // both are lined up at the right
      const char to[2] = {now[i], 0}, from[2] = {at >= 0 ? rollFrom[at] : ' ', 0};
      const float w = width(f, to) * k;
      if (to[0] == from[0]) {
        textScaled(f, lroundf(x), base, to, WHITE, k);
      } else {
        const float away = 1 - easeOut((rollMs - late * ROLL_NEXT) / (float)ROLL_ONE), rise = 0.32f * 72 * k;
        const int old = 255 * fmaxf(0, 1 - 2 * (1 - away)), fresh = 255 * fmaxf(0, 1 - 1.6f * away);
        if (old > 4 && from[0] != ' ') textScaled(f, lroundf(x + (w - width(f, from) * k) / 2), base - lroundf(rise * (1 - away)), from, mix(0, WHITE, old), k);
        if (fresh > 4) textScaled(f, lroundf(x), base + lroundf(rise * away), to, mix(0, WHITE, fresh), k);
      }
      x += w;
    }
  }

  void clock(const Clock &c, int timerLeft = -1, int timerTotal = 0, bool timerRunning = false, const Usage *usage = nullptr) {
    clear();
    if (usage) usageBars(*usage);
    // without the usage bars round the edge the rest grows to use their room
    const float G = usage ? 1.0f : 1.08f;
    const int dateBase = usage ? 76 : 71;
    const int dateWidth = lroundf(width(kSmall, c.date) * G), dayWidth = lroundf(width(kSmall, c.day) * G) + 16;
    int x = (SCREEN - dateWidth - 8 - dayWidth) / 2;
    textScaled(kSmall, x, dateBase, c.date, WHITE, G);
    if (c.day[0]) box(x + dateWidth + 8, dateBase - 22 * G, dayWidth, 30 * G, 9, CHIP);
    textScaled(kSmall, x + dateWidth + 16, dateBase, c.day, LAVENDER, G);
    if (timerLeft >= 0) {
      timerClock(c, timerLeft, timerTotal, timerRunning);
    } else {
      if (!c.time[0]) {  // not known yet: a dash for the hours and one for the minutes
        for (int side = -1; side <= 1; side += 2) stroke(180 + side * 46, 152, 180 + side * 22, 152, 4, GREY);
      }
      const int w = lroundf(width(kClock, c.time) * G), suffix = c.ampm[0] ? 4 + width(kTiny, c.ampm) : 0, base = usage ? 178 : 177;
      x = (SCREEN - w - suffix) / 2;
      if (rollMs >= 0 && rollMs < ROLL_MS) rolling(kClock, x, base, c.time, G);
      else textScaled(kClock, x, base, c.time, WHITE, G);
      text(kTiny, x + w + 4, base, c.ampm, GREY);
    }
    if (!c.temp[0]) return;
    // A shape cut into the dial like a complication, its outer edge following the usage bars, in a solid colour for the weather.
    const bool dark = weatherDarkText(c.icon);
    const uint16_t fill = weatherFill(c.icon);
    const uint16_t ink = dark ? rgb(18, 16, 26) : WHITE, dim = mix(fill, ink, dark ? 215 : 205);
    const float R = usage ? 154.0f : 174.0f;  // the card follows the outer edge, which is further out with no bars
    complication(usage ? 200 : 194, R, 24, fill);
    // the description small across the top, a big icon and temperature, the high and low arced above the bottom edge
    char high[20] = "", low[20] = "";
    const char *l = strstr(c.range, " L");
    if (l) {
      const char *h = c.range[0] == 'H' ? c.range + 1 : c.range;
      while (*h == ' ') h++;
      snprintf(high, sizeof high, "H %.*s", (int)(l - h), h);
      snprintf(low, sizeof low, "L %s", l + 2 + (l[2] == ' '));
    }
    const float K = usage ? 0.9f : 1.0f;  // the temperature is a proportional number font, scaled down
    // two sections, the icon in the left one and the temperature in the right one, each centred in its own
    const float scale = fminf(K, (usage ? 96.0f : 120.0f) / width(kTemp, c.temp));  // three digits and a minus sign shrink to fit
    const int row = usage ? 254 : 258;
    const float digitsH = 56.0f * scale / 1.0f, top = row + 9 - digitsH, mid = row + 9 - digitsH / 2;  // the digits' height, where they start and their middle
    // the card narrows towards its curved bottom: each section is centred on half the width it has where the content ends
    const float below = row + 24 - SCREEN / 2.0f, half = sqrtf(R * R - below * below);
    const int leftMid = lroundf(SCREEN / 2.0f - half / 2), rightMid = lroundf(SCREEN / 2.0f + half / 2);
    if (c.icon) {
      {  // the description under the icon in a narrow font the size of the wind's, wrapped at a space when it is too wide for the column; the last line sits on the wind's baseline
        const float maxW = usage ? 100.0f : 112.0f;
        char l1[32] = "", l2[32] = "";
        strlcpy(l1, c.sky, sizeof l1);
        if (width(kNarrow, l1) > maxW) {
          int best = -1, bestW = 1 << 30;
          for (int p = 1; l1[p]; p++)
            if (l1[p] == ' ') {
              char a[32], b[32];
              snprintf(a, sizeof a, "%.*s", p, c.sky), snprintf(b, sizeof b, "%s", c.sky + p + 1);
              const int w = width(kNarrow, a) > width(kNarrow, b) ? width(kNarrow, a) : width(kNarrow, b);
              if (w < bestW) bestW = w, best = p;
            }
          if (best > 0) snprintf(l1, sizeof l1, "%.*s", best, c.sky), snprintf(l2, sizeof l2, "%s", c.sky + best + 1);
        }
        // the icon from level with the top of the digits to just above the words, which lie over its shadow
        const Ink digit = Ui::ink(kTemp, '0');
        iconBetween(c.icon, leftMid, row + 9 + digit.top * scale, row + (l2[0] ? 2 : 13), usage ? 84.0f : 108.0f);
        const char *lines[2] = {l2[0] ? l1 : l2, l2[0] ? l2 : l1};
        for (int n = 0; n < 2; n++)
          if (lines[n][0]) text(kNarrow, leftMid - width(kNarrow, lines[n]) / 2, row + (n ? 29 : 17), lines[n], dim);
      }
      stroke(SCREEN / 2, top, SCREEN / 2, row + 30, 0.8f, mix(fill, ink, 60));
    }
    const int tempMid = c.icon ? rightMid : SCREEN / 2;
    char bare[12];  // centre the number alone: the degree sign hangs off its right side and isn't counted
    strlcpy(bare, c.temp, sizeof bare);
    const size_t n = strlen(bare);
    if (n >= 2 && (uint8_t)bare[n - 2] == 0xC2 && (uint8_t)bare[n - 1] == 0xB0) bare[n - 2] = 0;
    textScaled(kTemp, tempMid - lroundf(width(kTemp, bare) * scale / 2), row + 9, c.temp, ink, scale);
    windSign(tempMid, row + 29, c, dim);
    if (l) {
      const float radius = usage ? 144 : 164, gap = 12;
      const int hw = width(kTiny, high), lw = width(kTiny, low), total = hw + gap + lw;
      arcText(kTiny, radius, (-total / 2.0f + hw / 2.0f) / radius, high, ink);
      arcText(kTiny, radius, (-total / 2.0f + hw + gap + lw / 2.0f) / radius, low, dim);
    }
  }



  // The 5 hour and 7 day limits as two bars round the edge, open at the bottom, with when they reset curved along the edge in the opening, the labels in the bars' colours and the times in white.
  // Marks at 20, 40, 60 and 80% along the gauges at the edge. inner: the radius of the innermost one.
  void ticks(float start, float sweep, float inner) {
    for (int i = 1; i < 5; i++) {
      const float a = (start + sweep * i / 5) / 57.29578f, sn = sinf(a), cs = cosf(a);
      stroke(180 + (inner - 11) * sn, 180 - (inner - 11) * cs, 180 + (inner - 6) * sn, 180 - (inner - 6) * cs, 0.8f, rgb(130, 132, 142));
    }
  }

  void usageBars(const Usage &u) {
    struct Bar { int percent; float radius; uint16_t color; const char *label, *reset; };
    const Bar bars[] = {{u.fiveHour, 172, CORAL, "5h", u.fiveReset}, {u.sevenDay, 164, rgb(176, 156, 236), "7d", u.sevenReset}};
    auto shade = [&](const Bar &b) { return mix(GREY, b.percent >= 90 ? RED : b.color, (int)(255 * u.live)); };
    const char *labels[2], *rests[2];
    char tags[2][12];  // the name and how much of the limit is used: "5h 62%"
    uint16_t colors[2];
    int n = 0;
    for (const Bar &b : bars) {
      if (b.percent < 0) continue;
      snprintf(tags[n], sizeof tags[n], "%s %d%%", b.label, b.percent > 100 ? 100 : b.percent);
      labels[n] = tags[n];
      rests[n] = !strncmp(b.reset, "resets in ", 10) ? b.reset + 10 : !strncmp(b.reset, "resets ", 7) ? b.reset + 7 : b.reset;
      colors[n++] = shade(b);
    }
    // the widest each can be (the widest digit in every place), so the labels stay put as the times count down
    // (only the digits a time can really have: under 5 hours and 60 minutes, under 7 days and 24 hours)
    char widestFive[8], widestSeven[8];
    snprintf(widestFive, sizeof widestFive, "%ch %c%cm", widestDigit('1', '4'), widestDigit('0', '5'), widestDigit('0', '9'));
    snprintf(widestSeven, sizeof widestSeven, "%cd %c%ch", widestDigit('1', '6'), widestDigit('0', '2'), widestDigit('0', '9'));
    const char *widest[2] = {widestFive, widestSeven};
    const char *reserve[2];
    char tagReserve[2][12];  // the percentage at its widest realistic, so the times stay put as it changes
    const char *tagWidest[2];
    int r = 0;
    for (const Bar &b : bars) {
      if (b.percent < 0) continue;
      snprintf(tagReserve[r], sizeof tagReserve[r], "%s %c%c%%", b.label, widestDigit('1', '9'), widestDigit('0', '9'));
      tagWidest[r] = tagReserve[r];
      reserve[r++] = widest[&b - bars];
    }
    // the bars stop short of the labels by as much as the labels are apart from each other (and the round ends of the bars)
    const float halfGap = (edgeSpan(labels, reserve, n, tagWidest) / 2.0f + EDGE_GAP + 2.5f) / 175.0f * 57.29578f;
    for (const Bar &b : bars) {
      if (b.percent < 0) continue;
      arc(180, 180, b.radius, 5, 180 + halfGap, 360 - 2 * halfGap, TRACK);
      if (b.percent > 0) arc(180, 180, b.radius, 5, 180 + halfGap, (360 - 2 * halfGap) * (b.percent > 100 ? 100 : b.percent) / 100.0f, shade(b));
    }
    if (n) ticks(180 + halfGap, 360 - 2 * halfGap, bars[1].percent < 0 ? 172 : 164);
    edgeLabels(labels, rests, colors, n, reserve, tagWidest, mix(GREY, WHITE, (int)(255 * u.live)));
  }

  // The widest of the digits from lo to hi in the small font.
  char widestDigit(char lo, char hi) {
    char best = lo;
    for (char d = lo; d <= hi; d++) {
      char a[2] = {d, 0}, b[2] = {best, 0};
      if (width(kTiny, a) > width(kTiny, b)) best = d;
    }
    return best;
  }

  static constexpr int EDGE_GAP = 14;  // between two labels along the bottom edge (three are closer)
  // One or two labels along the bottom edge, in the opening of the rings: the name in a colour, what follows it in white.
  // How wide the labels are along the edge, spaced for their widest case.
  int edgeSpan(const char *const *labels, const char *const *reserve, int n, const char *const *labelReserve = nullptr) {
    const int gap = n > 2 ? 10 : EDGE_GAP;
    int total = 0;
    for (int i = 0; i < n; i++) {
      char label[14];
      snprintf(label, sizeof label, "%s ", labelReserve && width(kTiny, labelReserve[i]) > width(kTiny, labels[i]) ? labelReserve[i] : labels[i]);
      total += width(kTiny, label) + width(kTiny, reserve[i]) + (i ? gap : 0);
    }
    return total;
  }

  // reserve, if given, is what each one is spaced for (their widest case), so they stay where they are as the numbers change.
  void edgeLabels(const char *const *labels, const char *const *rests, const uint16_t *colors, int n, const char *const *reserve = nullptr, const char *const *labelReserve = nullptr, uint16_t restInk = WHITE) {
    const int gap = n > 2 ? 10 : EDGE_GAP;
    int slots[3] = {0, 0, 0}, labelWidths[3] = {0, 0, 0}, total = 0;
    for (int i = 0; i < n; i++) {
      char label[14];
      snprintf(label, sizeof label, "%s ", labelReserve && width(kTiny, labelReserve[i]) > width(kTiny, labels[i]) ? labelReserve[i] : labels[i]);
      labelWidths[i] = width(kTiny, label);  // the name and the space after it (as wide as it can be, if told)
      const int shown = width(kTiny, rests[i]), spare = reserve ? width(kTiny, reserve[i]) : 0;
      slots[i] = labelWidths[i] + (shown > spare ? shown : spare);  // never narrower than what is shown
      total += slots[i] + (i ? gap : 0);
    }
    int at = -total / 2;
    for (int i = 0; i < n; i++) {
      const float r = 175;
      arcText(kTiny, r, (at + width(kTiny, labels[i]) / 2.0f) / r, labels[i], colors[i]);
      // right-justified in its slot: the end stays put and a longer value grows towards the name
      arcText(kTiny, r, (at + slots[i] - width(kTiny, rests[i]) / 2.0f) / r, rests[i], restInk);
      at += slots[i] + gap;
    }
  }

  // The colour of the weather. Bright ones take dark text, deep ones white.
  static uint16_t weatherFill(int kind) {
    switch (kind) {
      case ICON_SUN: return rgb(255, 200, 56);
      case ICON_MOON: return rgb(66, 70, 168);
      case ICON_PARTLY_DAY: return rgb(122, 200, 255);
      case ICON_PARTLY_NIGHT: return rgb(52, 76, 160);
      case ICON_CLOUD: return rgb(176, 190, 214);
      case ICON_FOG: return rgb(204, 204, 214);
      case ICON_RAIN: return rgb(92, 160, 255);
      case ICON_SLEET: return rgb(104, 214, 224);
      case ICON_SNOW: return rgb(206, 232, 255);
      case ICON_STORM: return rgb(190, 150, 255);
      default: return rgb(176, 184, 204);
    }
  }
  static bool weatherDarkText(int kind) { return kind != ICON_MOON && kind != ICON_PARTLY_NIGHT; }

  // A cap of the dial: the part of a circle round the middle (radius) below from, or above it, corners rounded.
  void complication(int from, float radius, float corner, uint16_t color, bool above = false) {
    const int y0 = above ? 180 - (int)radius - 2 : from - 1, y1 = above ? from : 180 + (int)radius + 2;
    if (rec) return rec->add(180 - (int)radius - 2, y0, 180 + (int)radius + 2, y1, hashOf(1, from, radius, corner, color, above), [=](Ui &u) { u.complication(from, radius, corner, color, above); });
    for (int y = most(y0, top); y <= y1 && y < bottom; y++) {
      const float dy = y + 0.5f - SCREEN / 2.0f, b = (above ? y + 0.5f - from : from - (y + 0.5f)) + corner;
      const float sure = b <= 0 ? radius - 1 : b <= corner - 0.5f ? radius - corner : 0;  // every pixel this near the middle is solid
      const float half2 = sure * sure - dy * dy;
      const int half = sure > 0 && half2 > 4 ? (int)sqrtf(half2) - 1 : 0;
      for (int x = left; x < right; x++) {
        if (half && x == most(left, SCREEN / 2 - half)) {
          const int end = least(right, SCREEN / 2 + half);
          for (; x < end; x++) fb[y * wide + x] = color;
          if (x >= right) break;
        }
        const float dx = x + 0.5f - SCREEN / 2.0f, d2 = dx * dx + dy * dy;
        if (d2 > (radius + 1) * (radius + 1)) continue;
        const float a = sqrtf(d2) - radius + corner;
        const float d = sqrtf(fmaxf(a, 0) * fmaxf(a, 0) + fmaxf(b, 0) * fmaxf(b, 0)) + fminf(fmaxf(a, b), 0) - corner;
        const float coverage = 0.5f - d;
        if (coverage <= 0) continue;
        uint16_t &p = fb[y * wide + x];
        p = coverage >= 1 ? color : mix(p, color, (int)(coverage * 255));
      }
    }
  }

  // With a timer going: the time smaller inside a pill whose outline drains as the timer runs down, the countdown below it.
  void timerClock(const Clock &c, int left, int total, bool running) {
    constexpr float K = 0.68f;
    const int digits = lroundf(width(kClock, c.time) * K), suffix = c.ampm[0] ? 5 + width(kTiny, c.ampm) : 0;
    const int w = digits + suffix + 56, h = 94, cy = 142;  // halfway between the date (ends at 84) and the weather (starts at 200)
    pillOutline(SCREEN / 2, cy, w, h, 4, 1, TRACK);
    if (total > 0 && left > 0) pillOutline(SCREEN / 2, cy, w, h, 4, (float)left / total, running ? CREAM : GREY);
    const int x = (SCREEN - digits - suffix) / 2;
    textScaled(kClock, x, 153, c.time, WHITE, K);
    text(kTiny, x + digits + 5, 153, c.ampm, GREY);
    char t[12];
    snprintf(t, sizeof t, "%d:%02d", left / 60, left % 60);
    const uint16_t color = running ? WHITE : GREY;
    const int tw = width(kSmall, t), gap = 7, size = 18, at = (SCREEN - (size + gap + tw)) / 2;
    const int ix = at + size / 2, iy = 182 - 7;  // a small stopwatch, level with the numbers
    arc(ix, iy + 1, 7, 1.6f, 0, 360, running ? CREAM : GREY);
    stroke(ix - 2, iy - 8, ix + 2, iy - 8, 1.4f, running ? CREAM : GREY);
    stroke(ix, iy + 1, ix + 3, iy - 2, 1.4f, running ? CREAM : GREY);
    text(kSmall, at + size + gap, 182, t, color);
  }

  // The outline of a pill, from the top middle clockwise, as much of it as fraction (0-1).
  void pillOutline(int cx, int cy, int w, int h, float pen, float fraction, uint16_t color) {
    const float r = h / 2.0f, a = (w - h) / 2.0f, pi = 3.14159f, whole = 2 * (w - h) + 2 * pi * r;
    const float s1 = a, s2 = s1 + pi * r, s3 = s2 + (w - h), s4 = s3 + pi * r;
    auto at = [&](float t, float &x, float &y) {
      if (t < s1) x = cx + t, y = cy - r;
      else if (t < s2) x = cx + a + r * sinf((t - s1) / r), y = cy - r * cosf((t - s1) / r);
      else if (t < s3) x = cx + a - (t - s2), y = cy + r;
      else if (t < s4) x = cx - a - r * sinf((t - s3) / r), y = cy + r * cosf((t - s3) / r);
      else x = cx - a + (t - s4), y = cy - r;
    };
    const float end = whole * (fraction > 1 ? 1 : fraction);
    float px, py;
    at(0, px, py);
    for (float t = 3; t < end + 3; t += 3) {
      float x, y;
      at(t < end ? t : end, x, y);
      stroke(px, py, x, y, pen / 2, color);
      px = x, py = y;
    }
  }

  // A tap on the title and artist of now playing opens the scrub screen.
  static bool titleHit(int x, int y) { return y > 56 && y < 166 && x > 30 && x < 330; }

  // A tap on the time opens the timer.
  static bool timeHit(int x, int y) { return y > 98 && y < 196 && abs(x - SCREEN / 2) < 165; }

  // The weather on the clock: its pill and the words below it.
  static bool weatherHit(const Clock &c, int x, int y) { return c.temp[0] && y > 196 && hypotf(x - SCREEN / 2.0f, y - SCREEN / 2.0f) < 158; }  // the whole card, to its curved edge

  // A temperature in the big proportional digits, set closer together. Returns its width.
  int tightText(int x, int baseline, const char *s, uint16_t color, int tight, bool draw = true) {
    const int from = x;
    while (*s) {
      const char *start = s;
      next(s);
      char one[5] = "";
      memcpy(one, start, least((int)(s - start), 4));
      if (draw) text(kTemp, x, baseline, one, color);
      x += width(kTemp, one) - (*s ? tight : 0);
    }
    return x - from;
  }

  // The wind's speed, and an arrow that points the way it blows.
  void windSign(int mid, int baseline, const Clock &c, uint16_t dim) {
    if (!c.wind[0]) return;
    char speed[20]; strlcpy(speed, c.wind, sizeof speed);
    if (c.windDeg >= 0) { char *sp = strchr(speed, ' '); if (sp && (sp = strchr(sp + 1, ' '))) *sp = 0; }  // the arrow replaces the letters
    const bool arrow = c.windDeg >= 0;
    const int aw = arrow ? 20 : 0, tw = width(kNarrow, speed), left = mid - (aw + tw) / 2;
    text(kNarrow, left, baseline, speed, dim);
    if (arrow) {
      const float th = (c.windDeg + 180) / 57.29578f, ux = sinf(th), uy = -cosf(th), cx = left + tw + 4 + 9.0f, cy = baseline - 4.0f, L = 7.0f;  // pointing the way the wind blows
      stroke(cx - ux * L, cy - uy * L, cx + ux * L, cy + uy * L, 1.1f, dim);
      stroke(cx + ux * L, cy + uy * L, cx + ux * (L - 5) - uy * 3.5f, cy + uy * (L - 5) + ux * 3.5f, 1.1f, dim);
      stroke(cx + ux * L, cy + uy * L, cx + ux * (L - 5) + uy * 3.5f, cy + uy * (L - 5) - ux * 3.5f, 1.1f, dim);
    }
  }
  // A tap on the date opens the calendar.
  static bool dateHit(int x, int y) { return y > 36 && y <= 98 && abs(x - SCREEN / 2) < 120; }

  // The months one under the other, moved by a finger or the ring; what leaves the middle fades. scroll: months from the one of today, 0.
  // now: the local time.
  static constexpr int MONTH_STEP = 240, MONTHS_EACH_WAY = 1200;
  void calendar(uint32_t now, float scroll) {
    static const char *const names[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    constexpr int TOP = 108, BOTTOM = 288, COLUMN = 38;  // the middles of the first and the last row, and from one day to the next
    clear();
    int today;
    const int current = Month::indexOf(now, today), nearest = lroundf(scroll);
    const Month shown = Month::at(current + nearest);
    char title[24];
    snprintf(title, sizeof title, "%s %d", names[shown.month - 1], shown.year);
    topTitle(title, mix(0, WHITE, lroundf(255 * (1 - fminf(1, 2 * fabsf(scroll - nearest))))));
    for (int i = 0; i < 7; i++) {
      const char day[2] = {"SMTWTFS"[i], 0};
      centeredAt(kTiny, SCREEN / 2 + (i - 3) * COLUMN, 82, day, LAVENDER);
    }
    for (int m = nearest - 1; m <= nearest + 1; m++) {
      const Month month = Month::at(current + m);
      const float top = TOP + (m - scroll) * MONTH_STEP, row = month.rows() > 5 ? 36 : 43;  // most need five rows, which then have more room
      for (int d = 1; d <= month.days; d++) {
        const int at = month.first + d - 1, x = SCREEN / 2 + (at % 7 - 3) * COLUMN;
        const float y = top + at / 7 * row, out = fmaxf(TOP - y, y - BOTTOM) / 26;  // how far it has left
        if (out >= 1) continue;
        const int seen = lroundf(255 * (1 - fmaxf(0, out)));
        const bool isToday = !m && d == today;
        if (isToday) disc(x, y, 17, mix(0, CORAL, seen));
        char number[4];
        snprintf(number, sizeof number, "%d", d);
        centeredAt(kSmall, x, lroundf(y + 7.5f), number, isToday ? mix(0, INK, seen) : mix(0, WHITE, seen));
      }
    }
  }

  // Now in the top half; under it three pages side by side, moved by a finger: the rest of today, the next days, and the moon.
  // slide: 0 today, 1 the days, 2 the moon, or between them. now: see Hours. zone: what is in it for the time zone. southern: the moon is
  // seen the other way up there.
  static constexpr int FORECAST_PAGES = 3, FORECAST_TOP = 214;  // the pages are below this
  static constexpr float NOW_ICON = 0.95f, DAY_ICON = 0.55f;
  // Another number whenever one of the pictures on it is at another step of its loop: the time to draw it again. Drawn at a pace of its
  // own, some steps would stay twice as long as others.
  static uint32_t forecastSteps(const Clock &c, const Day *days, const Hours &hours, uint32_t now, float slide, uint32_t ms) {
    uint32_t h = iconStep(c.icon, ms);
    int at[4];
    const int shown = slide < 1 ? hours.pick(now, 4, at) : 0;
    for (int i = 0; i < shown; i++) h = h * 41 + iconStep(hours.icon[at[i]], ms);
    for (int i = 0; i < FORECAST_DAYS && slide > 0 && slide < 2; i++) h = h * 41 + iconStep(days[i].icon, ms);
    return h;
  }
  static void spritesFor(int icon) {  // the large picture takes the most room, so the last weather's is not kept
    static int kept = 0;
    if (sprites.full() || kept != icon) sprites.clear(), kept = icon;
  }
  // Makes one picture that the forecast will need and does not have yet; false if it has them all. For when nothing else is going on.
  static bool forecastAhead(const Clock &c, const Day *days, const Hours &hours, uint32_t now, int zone, bool southern) {
    if (now) moonsFor(now, zone, southern);
    spritesFor(c.icon);
    int kinds[4 + FORECAST_DAYS], at[4], n = 0;
    const int shown = hours.pick(now, 4, at);
    for (int i = 0; i < shown; i++) kinds[n++] = hours.icon[at[i]];
    for (int i = 0; i < FORECAST_DAYS; i++) kinds[n++] = days[i].icon;
    if (iconAhead(c.icon, 91, NOW_ICON, true)) return true;
    for (int i = 0; i < n; i++)
      if (iconAhead(kinds[i], 256, DAY_ICON, false)) return true;
    return false;
  }
  void forecast(const Clock &c, const Day *days, const Hours &hours, uint32_t now, bool clock24, float slide, int zone = 0, bool southern = false) {
    if (!days[0].name[0]) return message("No forecast yet");
    if (rec) spritesFor(c.icon);
    clear();
    // the upper half in the weather's colour and the shape it has on the clock, upside down
    const bool dark = weatherDarkText(c.icon);
    const uint16_t fill = weatherFill(c.icon), ink = dark ? rgb(18, 16, 26) : WHITE, dim = mix(fill, ink, dark ? 215 : 205);
    complication(FORECAST_TOP, 174, 24, fill, true);
    topTitle(c.city, ink);
    char high[20] = "", low[20] = "";
    if (const char *l = strstr(c.range, " L")) snprintf(high, sizeof high, "%.*s", (int)(l - c.range), c.range), snprintf(low, sizeof low, "%s", l + 1);
    const int iconWidth = c.icon ? 66 : 0, side = high[0] ? 14 + most(width(kTiny, high), width(kTiny, low)) : 0;
    constexpr int TIGHT = 2;  // taken off between the digits
    const int tempWidth = tightText(0, 0, c.temp, 0, TIGHT, false);
    int x = (SCREEN - iconWidth - tempWidth - side) / 2;
    iconShadow = true;
    icon(c.icon, x + 26, 91, NOW_ICON, 0, false, true);
    iconShadow = false;
    tightText(x + iconWidth, 115, c.temp, ink, TIGHT);
    x += iconWidth + tempWidth + 14;
    text(kTiny, x, 89, high, ink);
    text(kTiny, x, 111, low, dim);
    fitted(kSmall, 149, c.sky, 290, ink);
    // what else is known, in columns
    const char *names[3], *values[3];
    int n = 0, windAt = -1;
    if (hours.feels[0]) names[n] = "Feels like", values[n++] = hours.feels;
    if (c.wind[0]) windAt = n, names[n] = "Wind", values[n++] = "";
    if (hours.humidity[0]) names[n] = "Humidity", values[n++] = hours.humidity;
    for (int i = 0; i < n; i++) {
      const int cx = SCREEN / 2 + lroundf((i - (n - 1) / 2.0f) * 94);
      centeredAt(kNarrow, cx, 178, names[i], dim);
      if (i == windAt) windSign(cx, 198, c, ink);
      else centeredAt(kNarrow, cx, 198, values[i], ink);
    }

    const int off = lroundf(-slide * SCREEN);
    int at[4];
    const int shown = hours.pick(now, 4, at);
    if (!shown && off > -SCREEN) centeredAt(kTiny, SCREEN / 2 + off, 275, "No hourly forecast yet", GREY);
    for (int i = 0; i < shown; i++) {
      const int cx = SCREEN / 2 + off + lroundf((i - (shown - 1) / 2.0f) * 63);
      if (cx < -40 || cx > SCREEN + 40) continue;
      const int h = (hours.start / 3600 + at[i]) % 24;
      char label[12], temp[12], chance[8] = "";
      if (clock24) snprintf(label, sizeof label, "%d:00", h);
      else snprintf(label, sizeof label, "%d %s", h % 12 ? h % 12 : 12, h < 12 ? "AM" : "PM");
      snprintf(temp, sizeof temp, "%d\u00b0", hours.temp[at[i]]);
      if (hours.chance[at[i]]) snprintf(chance, sizeof chance, "%d%%", hours.chance[at[i]]);
      centeredAt(kTiny, cx, 235, label, LAVENDER);
      icon(hours.icon[at[i]], cx, 256, DAY_ICON, 0, false, true);
      centeredAt(kTiny, cx, 292, temp, WHITE);
      centeredAt(kTiny, cx, 313, chance, SKY_BLUE);
    }
    for (int i = 0; i < FORECAST_DAYS; i++) {
      const int cx = SCREEN / 2 + off + SCREEN + (i - 1) * 88;
      if (cx < -50 || cx > SCREEN + 50) continue;
      char temps[28];
      snprintf(temps, sizeof temps, "%s %s", days[i].high, days[i].low);
      centeredAt(kTiny, cx, 235, days[i].name, LAVENDER);
      icon(days[i].icon, cx, 256, DAY_ICON, 0, false, true);
      const int w = width(kTiny, temps), left = cx - w / 2;
      text(kTiny, left, 292, days[i].high, WHITE);
      text(kTiny, left + w - width(kTiny, days[i].low), 292, days[i].low, GREY);
      centeredAt(kTiny, cx, 313, days[i].chance, SKY_BLUE);
    }
    if (slide > 1) moonPage(off + 2 * SCREEN, now, zone, southern);
    for (int i = 0; i < FORECAST_PAGES; i++) {  // which page this is
      const float on = 1 - fminf(1, fabsf(slide - i));
      disc(SCREEN / 2 + (i - 1) * 16, 336, 3.2f, mix(TRACK, WHITE, (int)(255 * on)));
    }
  }

  // The moon today and its next three phases, worked out again every ten minutes; their pictures only when they differ.
  static constexpr int MOON = 38, MOONS = 4;  // the size of a picture
  struct Moons {
    Moon moon;
    uint32_t madeFor = 0, pictureOf[MOONS] = {};
    int zone = 0;
    uint16_t *pictures = nullptr;  // on black
  };
  static Moons &moonsFor(uint32_t now, int zone, bool southern) {
    static Moons all;
    if (const uint32_t at = now / 600 + 1; at != all.madeFor || zone != all.zone) all.moon = Moon::of(now - zone, zone), all.madeFor = at, all.zone = zone;
    if (!all.pictures && !(all.pictures = (uint16_t *)farMemory(MOONS * MOON * MOON * 2))) return all;
    for (int i = 0; i < MOONS; i++) {
      const Moon::Phase phase = i ? all.moon.next[i - 1].phase : Moon::NEW;
      const int lit = !i ? (int)lroundf(all.moon.lit * 100) : phase == Moon::NEW ? 0 : phase == Moon::FULL ? 100 : 50;
      const bool waxing = i ? phase == Moon::FIRST : all.moon.waxing;
      const uint32_t what = 1 + lit * 4 + waxing * 2 + southern;
      if (all.pictureOf[i] != what) moonPicture(all.pictures + i * MOON * MOON, lit / 100.0f, waxing, southern), all.pictureOf[i] = what;
    }
    return all;
  }
  // The moon with its lit part, from 0 to 1; the edge of the shadow is half an ellipse.
  static void moonPicture(uint16_t *out, float lit, bool waxing, bool southern) {
    static constexpr struct { float x, y, r, dark; } seas[] = {{-0.38f, -0.38f, 0.36f, 0.22f}, {0.20f, -0.36f, 0.22f, 0.24f}, {0.40f, -0.08f, 0.24f, 0.24f}, {-0.55f, 0.10f, 0.34f, 0.18f}, {-0.18f, 0.40f, 0.22f, 0.14f}, {0.74f, -0.28f, 0.13f, 0.22f}};
    constexpr float R = MOON / 2 - 1;
    const float edge = 1 - 2 * lit, turn = southern ? -1 : 1;  // where the shadow ends in the middle row, from -1 to 1
    for (int y = 0; y < MOON; y++) {
      for (int x = 0; x < MOON; x++) {
        const float dx = x + 0.5f - MOON / 2.0f, dy = y + 0.5f - MOON / 2.0f, in = fmaxf(0, fminf(1, R + 0.5f - sqrtf(dx * dx + dy * dy)));
        const float u = dx / R * turn, v = dy / R * turn;  // as seen from the north
        const float light = fmaxf(0, fminf(1, ((waxing ? u : -u) - edge * sqrtf(fmaxf(0, 1 - v * v))) * R + lit));
        float bright = 1;
        for (const auto &s : seas) {
          const float a = u - s.x, b = v - s.y, deep = 1 - (a * a + b * b) / (s.r * s.r);
          if (deep > 0) bright -= s.dark * fminf(1, deep * 2);
        }
        bright = fmaxf(bright, 0.62f) * in;
        *out++ = mix(rgb((int)(52 * bright), (int)(54 * bright), (int)(68 * bright)), rgb((int)(246 * bright), (int)(238 * bright), (int)(218 * bright)), (int)(255 * light));
      }
    }
  }
  void moonAt(int x, int y, const uint16_t *picture, uint32_t what) {
    if (x + MOON <= 0 || x >= SCREEN) return;
    if (rec) return rec->add(most(x, 0), y, least(x + MOON, SCREEN) - 1, y + MOON - 1, hashOf(23, x, y, what), [=](Ui &u) { u.moonAt(x, y, picture, what); });
    const int from = most(x, left), to = least(x + MOON, right);
    for (int j = most(y, top); j < y + MOON && j < bottom; j++)
      if (to > from) memcpy(fb + j * wide + from, picture + (j - y) * MOON + from - x, (to - from) * 2);
  }
  // off: how far to the right it is.
  void moonPage(int off, uint32_t now, int zone, bool southern) {
    if (!now) return centeredAt(kTiny, SCREEN / 2 + off, 275, "Waiting for the date", GREY);
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const char *const phases[] = {"New", "First", "Full", "Last"};
    const Moons &all = moonsFor(now, zone, southern);
    for (int i = 0; i < MOONS; i++) {
      const int cx = SCREEN / 2 + off + lroundf((i - 1.5f) * 72);
      if (cx < -40 || cx > SCREEN + 40) continue;
      char day[20] = "Today", under[8];
      if (i) {
        const Moon::Event &e = all.moon.next[i - 1];
        int d;
        const Month m = Month::at(Month::indexOf(e.at + zone, d));
        snprintf(day, sizeof day, "%s %d", months[m.month - 1], d);
        snprintf(under, sizeof under, "%s", phases[e.phase]);
      } else snprintf(under, sizeof under, "%d%%", (int)lroundf(all.moon.lit * 100));
      if (all.pictures) moonAt(cx - MOON / 2, 260 - MOON / 2, all.pictures + i * MOON * MOON, all.pictureOf[i]);
      centeredAt(kTiny, cx, 235, day, LAVENDER);
      centeredAt(kTiny, cx, 295, under, WHITE);
    }
    centeredAt(kTiny, SCREEN / 2 + off, 317, all.moon.name, SKY_BLUE);
  }

  // The timer has the alarms beside it: both names at the top, with a highlight on the one that is shown. at: 0 the timer, 1 the alarms, and
  // between them while a finger moves the pages, which pass under it (the names stay where they are).
  static constexpr int TABS_TOP = 40, TABS_ROWS = 30, TABS_PAD = 12;
  static int tabsLeft() { return 180 - (width(kTiny, "Timer") + width(kTiny, "Alarms") + 4 * TABS_PAD) / 2; }
  void timerTabs(float at) {
    const int first = width(kTiny, "Timer"), second = width(kTiny, "Alarms"), x = tabsLeft(), y = TABS_TOP + 1, h = TABS_ROWS - 2;
    const float on = fmaxf(0, fminf(1, at));
    const int split = first + 2 * TABS_PAD;
    box(x, y, 360 - 2 * x, h, h / 2, CARD);
    box(x + 2 + lroundf(on * (split - 2)), y + 2, lroundf(split + on * (second - first)) - 2, h - 4, h / 2 - 2, WHITE);
    text(kTiny, x + TABS_PAD, y + 20, "Timer", mix(INK, GREY, (int)(255 * on)));
    text(kTiny, x + split + TABS_PAD, y + 20, "Alarms", mix(GREY, INK, (int)(255 * on)));
  }
  static int timerTabHit(int x, int y) { return y > 78 || abs(x - 180) > 92 ? -1 : x > tabsLeft() + width(kTiny, "Timer") + 2 * TABS_PAD; }
  void onlyRows(int from, int to) { top = from, bottom = to; }

  // Setting an alarm, all of it centred: the time, before or after noon, the days, Save. field: what the ring turns, 0 the hour, 1 the minutes.
  static constexpr int ALARM_TIME_Y = 105, ALARM_HALF_Y = 166, DAY_Y = 206, DAY_STEP = 40, ALARM_SAVE_Y = 292;
  static constexpr float ALARM_K = 0.88f;  // of the clock's digits, which are 71 high
  // Where the drawn part of a glyph is, without the faint edge round it: columns and rows from where it is written.
  struct Ink { int left = 999, top = 999, right = -999, bottom = -999; };
  static Ink ink(const Font &f, char c) {
    Ink i;
    const char s[2] = {c, 0}, *p = s;
    const Glyph *g = find(f, next(p));
    if (!g) return Ink{0, 0, 0, 0};
    for (int y = 0; y < g->h; y++)
      for (int x = 0; x < g->w; x++)
        if (f.data[g->offset + y * g->w + x] > 127) i.left = least(i.left, g->ox + x), i.right = most(i.right, g->ox + x + 1), i.top = least(i.top, g->oy + y), i.bottom = most(i.bottom, g->oy + y + 1);
    return i;
  }
  void alarmEdit(const Alarm &a, int field, bool clock24) {
    constexpr int PAD_X = 10, PAD_Y = 16, GAP = 30;  // beside the widest number, 00, so that most have as much there as above and below; between the boxes, for the colon
    clear();
    fitted(kTiny, 43, a.label[0] ? a.label : a.id ? "Edit alarm" : "New alarm", 180, GREY);
    char n[2][4];
    snprintf(n[0], sizeof n[0], "%02d", clock24 ? a.hour % 24 : a.hour % 12 ? a.hour % 12 : 12);
    snprintf(n[1], sizeof n[1], "%02d", a.minute % 60);
    const Ink zero = ink(kClock, '0');  // as high as all of them
    const int cy = ALARM_TIME_Y + (clock24 ? 13 : 0);  // without the line for noon the time takes its room
    const int base = cy - lroundf((zero.top + zero.bottom) * ALARM_K / 2);
    const int boxW = lroundf((width(kClock, "0") + zero.right - zero.left) * ALARM_K) + 2 * PAD_X, boxH = lroundf((zero.bottom - zero.top) * ALARM_K) + 2 * PAD_Y;
    const float chosen = switches.where(hashOf("alarm field"), field == 1);
    for (int i = 0; i < 2; i++) {
      const int cx = 180 + (i ? 1 : -1) * (GAP + boxW) / 2;
      const char last[2] = {n[i][strlen(n[i]) - 1], 0};
      const float from = ink(kClock, n[i][0]).left, to = width(kClock, n[i]) - width(kClock, last) + ink(kClock, last[0]).right;  // what is drawn of it
      const float there = i ? chosen : 1 - chosen;
      if (!i) box(lroundf(180 + (2 * chosen - 1) * ((GAP + boxW) / 2)) - boxW / 2, cy - boxH / 2, boxW, boxH, 26, CHIP);  // the one highlight, which goes from one to the other
      textScaled(kClock, cx - lroundf((from + to) * ALARM_K / 2), base, n[i], mix(GREY, WHITE, (int)(255 * there)), ALARM_K);
    }
    textScaled(kClock, 180 - lroundf(width(kClock, ":") * ALARM_K / 2), base, ":", GREY, ALARM_K);
    if (!clock24) {
      const uint16_t dark = rgb(96, 92, 104);
      centeredAt(kTiny, 180 - 20, ALARM_HALF_Y + 6, "AM", a.hour < 12 ? CREAM : dark);
      centeredAt(kTiny, 180 + 20, ALARM_HALF_Y + 6, "PM", a.hour < 12 ? dark : CREAM);
    }
    for (int i = 0; i < 7; i++) {
      const float on = switches.where(hashOf("alarm day", i), a.days >> i & 1);
      const char letter[2] = {"MTWTFSS"[i], 0};
      roundButton(180 + (i - 3) * DAY_STEP, DAY_Y, 17, mix(CARD, LAVENDER, (int)(255 * on)));
      centeredAt(kTiny, 180 + (i - 3) * DAY_STEP, DAY_Y + 6, letter, mix(WHITE, INK, (int)(255 * on)));
    }
    char days[40];
    fitted(kTiny, 248, Alarms::daysText(a.days, days, sizeof days), 270, GREY);
    button(180 - 60, ALARM_SAVE_Y - 22, 120, 44, 22, CREAM);
    centered(kSmall, ALARM_SAVE_Y + 8, "Save", INK);
  }
  // 0 the hour, 1 the minutes, 2 to 8 the days, 9 Save, 10 the other side of noon, or -1.
  static int alarmEditHit(int x, int y, bool clock24) {
    if (y > 50 && y < (clock24 ? 174 : 152)) return x > 180;
    if (!clock24 && y >= 152 && y < 182) return abs(x - 180) < 60 ? 10 : -1;
    if (abs(y - DAY_Y) < 24 && abs(x - 180) < 7 * DAY_STEP / 2) return 2 + (x - 180 + 7 * DAY_STEP / 2) / DAY_STEP;
    return abs(y - ALARM_SAVE_Y) < 32 && abs(x - 180) < 80 ? 9 : -1;
  }

  void timer(int seconds, int total, bool started, bool running) {
    clear();
    arc(180, 180, 171, 5, 0, 360, TRACK);
    if (total > 0) arc(180, 180, 171, 5, 0, 360.0f * seconds / total, CREAM);
    char t[12];
    snprintf(t, sizeof t, "%d:%02d", seconds / 60, seconds % 60);
    timerTabs(0);
    if (started && !running) centered(kSmall, 92, "Paused", GREY);
    centered(kNumber, 180, t, started && !running ? GREY : WHITE);
    int cx = 180;
    if (started) {  // cancel, left of pause
      cx = TIMER_CANCEL_MAX_X + 54;
      roundButton(TIMER_CANCEL_MAX_X - 30, 252, 31, rgb(48, 46, 54));
      stroke(TIMER_CANCEL_MAX_X - 38, 244, TIMER_CANCEL_MAX_X - 22, 260, 1.6f, WHITE);
      stroke(TIMER_CANCEL_MAX_X - 38, 260, TIMER_CANCEL_MAX_X - 22, 244, 1.6f, WHITE);
    }
    roundButton(cx, 252, 38, CREAM);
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
    button(80, 216, 200, 64, 32, RED);
    centered(kSmall, 255, "Tap to stop", INK);
  }

  // The app's icon in a round badge of radius r at (cx, cy): its mask in white over its colour (darkened), or a bell in lavender over grey.
  void appIcon(const Note &n, int cx, int cy, int r, float there = 1) {  // there: less than 1 while it fades away
    const int lit = (int)(255 * there);
    const uint16_t CHIP = mix(0, ::CHIP, lit);
    if (!n.hasIcon) {
      disc(cx, cy, r, CHIP);
      const float k = r / 24.0f;  // the Android robot's head: a dome with two eyes and two aerials
      const uint16_t droid = mix(0, rgb(164, 198, 57), lit);
      dome(cx, cy + lroundf(9 * k), 14 * k, droid);
      disc(cx - 5.5f * k, cy + 4 * k, 2 * k, CHIP);
      disc(cx + 5.5f * k, cy + 4 * k, 2 * k, CHIP);
      stroke(cx - 7 * k, cy - 3 * k, cx - 11 * k, cy - 10 * k, 1.8f * k, droid);
      stroke(cx + 7 * k, cy - 3 * k, cx + 11 * k, cy - 10 * k, 1.8f * k, droid);
      return;
    }
    disc(cx, cy, r, mix(0, n.color, 150 * lit / 255));
    noteGlyph(n.icon, cx, cy, r, mix(0, WHITE, lit));
  }

  void dome(int cx, int cy, float radius, uint16_t color) {  // the top half of a disc
    if (rec) return rec->add(cx - (int)radius - 1, cy - (int)radius - 1, cx + (int)radius + 1, cy, hashOf(2, cx, cy, radius, color), [=](Ui &u) { u.dome(cx, cy, radius, color); });
    for (int y = (int)-radius; y <= 0; y++) {
      const int half = (int)sqrtf(fmaxf(0.0f, radius * radius - (float)y * y));
      if (cy + y < top || cy + y >= bottom) continue;
      for (int x = most(left, cx - half); x <= cx + half && x < right; x++) fb[(cy + y) * wide + x] = color;
    }
  }

  void noteGlyph(const uint8_t *mask, int cx, int cy, int r, uint16_t color) {
    if (rec) return rec->borrowed = true, rec->add(cx - r, cy - r, cx + r, cy + r, hashBytes(hashOf(3, cx, cy, r, color), mask, NOTE_ICON * NOTE_ICON), [=](Ui &u) { u.noteGlyph(mask, cx, cy, r, color); });
    const float size = r * 1.3f, scale = NOTE_ICON / size;  // the glyph fills about two thirds of the badge
    const int x0 = lroundf(cx - size / 2), y0 = lroundf(cy - size / 2), side = (int)ceilf(size);
    for (int j = 0; j < side; j++) {
      for (int i = 0; i < side; i++) {
        const float fx = (i + 0.5f) * scale - 0.5f, fy = (j + 0.5f) * scale - 0.5f;
        const int ix = (int)floorf(fx), iy = (int)floorf(fy);
        const float tx = fx - ix, ty = fy - iy;
        auto at = [&](int a, int b) { return a < 0 || b < 0 || a >= NOTE_ICON || b >= NOTE_ICON ? 0 : (int)mask[b * NOTE_ICON + a]; };
        const float a = (at(ix, iy) * (1 - tx) + at(ix + 1, iy) * tx) * (1 - ty) + (at(ix, iy + 1) * (1 - tx) + at(ix + 1, iy + 1) * tx) * ty;
        const int px = x0 + i, py = y0 + j;
        if (a < 1 || px < left || py < top || px >= right || py >= bottom) continue;
        uint16_t &p = fb[py * wide + px];
        p = mix(p, color, (int)a);
      }
    }
  }

  void notePopup(const Note &n) {
    clear();
    arc(180, 180, 171, 5, 0, 360, LAVENDER);
    appIcon(n, 180, 80, 30);
    int lines = paragraph(kMedium, 148, 34, n.title, 290, WHITE);
    paragraph(kSmall, 148 + lines * 34 + 6, 28, n.body, 270, GREY);
  }

  struct Line { const char *start; uint16_t bytes; uint8_t tone; bool fresh; };  // fresh: it does not go on from the line before
  // One notification to read, from the panel: its title, then all of its text. Swiped off sideways, like the forecast off the clock.
  static constexpr int NOTE_LINES = 48, NOTE_WIDTH = 276, NOTE_TEXT_TOP = 68, NOTE_SHOWN = 8;
  void noteText(const Note &n, const Line *lines, int count, float scroll) {
    clear();
    char app[136];
    cut(app, kTiny, n.app, 190);
    const int x = 180 - (30 + width(kTiny, app)) / 2;
    appIcon(n, x + 11, 44, 11);
    text(kTiny, x + 30, 50, app, GREY);
    readText(kSmall, lines, count, scroll, NOTE_TEXT_TOP, READ_STEP, NOTE_SHOWN, (SCREEN - NOTE_WIDTH) / 2);
  }

  // While it starts: a rev counter that sweeps up to the red and settles, the ring round it filling. t: 0 to 1.
  void boot(float t) {
    constexpr float START = 225, SWEEP = 270, STEP = SWEEP / 10;  // open at the bottom; eleven places, the last five under the red
    constexpr uint16_t WHITE = 0xFFFF, RED = 0xF800, ORANGE = 0xFD20;
    auto spoke = [&](float deg, float from, float to, float radius, uint16_t color) {
      const float a = deg / 57.29578f, sn = sinf(a), cs = cosf(a);
      stroke(180 + from * sn, 180 - from * cs, 180 + to * sn, 180 - to * cs, radius, color);
    };
    clear();
    for (int i = 0; i < 6; i++) spoke(START + i * STEP, 146.5f, 153.5f, 0.8f, WHITE);
    const float red = START + 6 * STEP - 4, last = START + SWEEP;
    arc(180, 180, 151, 10, red - 360, last - red, RED);
    for (const float deg : {red - 1.4f, last + 1.4f}) spoke(deg, 145, 157, 3.2f, 0);  // its ends are square
    if (t > 0) arc(180, 180, 165, 2, START, SWEEP * t, WHITE);
    const float up = 1 - powf(1 - fminf(t / 0.55f, 1), 3), down = t < 0.55f ? 0 : 1 - powf(fmaxf(0, 1 - (t - 0.55f) / 0.45f), 2.5f);
    const float needle = START + (up - 0.88f * down) * 261;
    constexpr int PARTS = 16;  // from wide at the tail to a point
    for (int k = 0; k < PARTS; k++) spoke(needle, -22 + 158.0f * k / PARTS, -22 + 158.0f * (k + 1) / PARTS, 4 - 3.6f * (k + 0.5f) / PARTS, ORANGE);
    disc(180, 180, 8, ORANGE);
    disc(180, 180, 3, 0);
    char n[8];
    snprintf(n, sizeof n, "%d%%", (int)(t * 100.001f) / 10 * 10);
    centered(kSmall, 243, n, WHITE);
    centered(kSmall, 290, "ESP32-S3", WHITE);
    centered(kTiny, 311, "READY", 0x8410);
  }

  // Unread notifications, or else the time.
  // The time, or the count of unread notifications, at the top; lower and larger when rings run round the edge (below them).
  // waiting: Claude sessions that want the user, on the clock; with notifications too, the two stand side by side.
  void topLine(int count, const char *time, bool belowRings = false, int waiting = 0, bool belowName = false) {  // belowName: of the place, on the forecast
    const int down = belowRings ? 46 : belowName ? 13 : 0;
    if (waiting > 0) {
      const int at = count > 0 ? 199 : 180;
      char n[4];
      snprintf(n, sizeof n, "%d", waiting > 9 ? 9 : waiting);
      disc(at, 28 + down, 16, agentColor);
      centeredAt(kTiny, at, 34 + down, n, INK);
      if (count <= 0) return;
    }
    const int middle = waiting > 0 ? 161 : 180;
    if (count <= 0) return belowRings ? centered(kMedium, 82, time, GREY) : centered(kTiny, 36, time, GREY);
    char n[4];
    snprintf(n, sizeof n, "%d", count > 9 ? 9 : count);
    if (count > 9) strcat(n, "+");
    disc(middle, 28 + down, 16, LAVENDER);
    centeredAt(kTiny, middle, 34 + down, n, INK);
  }

  // Settings, as a list of pills that scrolls past a fixed middle (like the old controller buttons): the one in the middle is
  // the one the knob has chosen, with its value; tap it to change it, or tap another to bring it to the middle.
  enum { SETTING_WIFI, SETTING_BLUETOOTH, SETTING_SPEAKER, SETTING_COMPUTER, SETTING_LINKS, SETTING_CLOCK, SETTING_UNITS, SETTING_PLACE, SETTING_USAGE, SETTING_TURNED, SETTING_DIM, SETTING_SLEEP, SETTING_VOLUME, SETTING_BATTERY, SETTING_STORAGE, SETTING_COUNT };
  static constexpr int SETTING_STEP = 62;
  // The settings belong to sections. The name of the section that the middle one is in stands along the left edge.
  struct Section { const char *name; int first; };
  static constexpr int SECTION_COUNT = 4;
  static constexpr Section SECTIONS[SECTION_COUNT] = {{"Connections", SETTING_WIFI}, {"Clock & weather", SETTING_CLOCK}, {"Display", SETTING_TURNED}, {"System", SETTING_VOLUME}};
  // Between two sections the one name goes up the edge and out of sight, and the next comes up from below, as far as the list has moved.
  void sectionName(float selected) {
    constexpr float RADIUS = 160, LEFT = -1.5708f, TRAVEL = 0.95f;
    const float at = fmaxf(0, fminf(SETTING_COUNT - 1, selected)), there = 1 - fminf(1, fabsf(lift));
    for (int i = 0; i < SECTION_COUNT; i++) {
      const float before = SECTIONS[i].first - at, after = i + 1 < SECTION_COUNT ? at - (SECTIONS[i + 1].first - 1) : 0;  // above 0: that much of the way out of it
      const float out = fmaxf(0, fmaxf(before, after));
      if (out >= 1) continue;
      const float shown = fmaxf(0, 1 - 1.7f * out) * there;  // the two are never on top of each other
      if (shown > 0) arcTextTop(kTiny, RADIUS, LEFT + (after > before ? out : -out) * TRAVEL, SECTIONS[i].name, mix(0, GREY, (int)(255 * shown)));
    }
  }
  static constexpr float PRESSED_GROWS = 3, PRESSED_DARKER = 35;  // what is under a finger: pixels on each side, of 255. Both as in LVGL's theme
  // A list that opens rises into its place (lift from 1 to 0), and one that is gone back to comes down (from -1); the outer rows from further.
  float lift = 0;
  int rowMiddle(float i, float selected) const { return 180 + lroundf((i - selected) * SETTING_STEP + lift * 44 * (1 + 0.3f * fabsf(i - selected))); }
  // How far entry i is from being the selected one, which decides how it looks. In the bounce past an end the entry there stays selected:
  // only its place moves.
  static float rowAway(float i, float selected, int count, int first = 0) { return fabsf(i - fmaxf(first, fminf(count - 1, selected))); }
  // What the knob is connected to, small at the top: a dot (lit when there is a link) and the name of it.
  // Who the knob is connected to, after a sign for how; both follow the edge.
  void linkLine(const char *label, LinkKind kind, float RADIUS = 160) {  // RADIUS: the letters stand on this circle, near the top edge
    constexpr int DOT = 8, GAP = 7;
    const float total = 2 * DOT + GAP + width(kTiny, label), first = -total / 2;
    const float a = (first + DOT) / RADIUS;
    const int x = lroundf(180 + (RADIUS + 5) * sinf(a)), y = lroundf(180 - (RADIUS + 5) * cosf(a));
    if (kind == LINK_USB) usbTrident(x, y, 0.85f, MINT);
    else if (kind == LINK_WIFI) iconCentred(0xf1eb, x, y, MINT, 0.42f);
    else if (kind == LINK_BLUETOOTH) bluetoothRune(x, y, 0.6f, MINT);
    else noWifi(x, y, 0.85f, GREY);
    arcTextTop(kTiny, RADIUS, (first + 2 * DOT + GAP + width(kTiny, label) / 2.0f) / RADIUS, label, kind ? WHITE : GREY);
  }

  void settings(float selected, const char *wifi, const char *place, bool fahrenheit, bool clock24, bool usbOnTop, bool usage, const char *link = nullptr, LinkKind linkKind = LINK_NONE, LinkKind linkFirst = LINK_USB, const char *bluetooth = "Not paired",
                const char *battery = "", int percent = -1, bool external = false, const char *computer = "Automatic", bool volume = true, const char *sleep = "5 minutes", const char *speaker = "Not set up", const char *dim = "1 minute", const char *storage = "Off") {
    clear();
    if (link) linkLine(link, linkKind);
    sectionName(selected);
    static const char *const names[SETTING_COUNT] = {"Wi-Fi", "Bluetooth", "Speaker", "Computer", "Preferred link", "Clock", "Units", "Location", "Claude usage", "Orientation", "Auto-dim", "Screen timeout", "Volume control", "Battery", "USB storage"};
    const char *values[SETTING_COUNT] = {wifi, bluetooth, speaker, computer, linkFirst == LINK_USB ? "USB first" : linkFirst == LINK_WIFI ? "Wi-Fi first" : "Bluetooth first",
                                         clock24 ? "24-hour" : "12-hour", fahrenheit ? "°F · mph" : "°C · kph", place,
                                         usage ? "Shown" : "Hidden", usbOnTop ? "USB on top" : "USB on bottom", dim, sleep, volume ? "On" : "Off", battery, storage};
    for (int i = 0; i < SETTING_COUNT; i++) {
      const float away = rowAway(i, selected, SETTING_COUNT);
      if (away > 2.4f) continue;
      auto between = [&](float at0, float at1, float at2) {
        return away < 1 ? at0 + (at1 - at0) * away : at1 + (at2 - at1) * (away - 1);
      };
      const int cy = rowMiddle(i, selected);
      const float pressed = pressedAt(cy, between(60, 50, 42));
      const int more = 2 * lroundf(pressed * PRESSED_GROWS), w = between(296, 256, 180) + more, h = between(60, 50, 42) + more;
      const bool middle = away < 0.5f;
      const uint16_t fill = mix(away < 1 ? mix(CARD, SOFT_GREY, (int)(255 * fmaxf(0, 1 - away * 1.6f))) : mix(CARD, 0, (int)(255 * fminf(1, (away - 1) / 1.4f))), 0, (int)(PRESSED_DARKER * pressed));
      box((SCREEN - w) / 2, cy - h / 2, w, h, h / 2, fill);
      const uint16_t ink = away < 0.3f ? INK : away < 1.5f ? WHITE : GREY;
      if (i == SETTING_BATTERY) batteryIcon((SCREEN - w) / 2 + h / 2 + 6, cy, h / 50.0f, percent, external, ink, fill);
      else settingIcon(i, (SCREEN - w) / 2 + h / 2 + 6, cy, h / 50.0f, ink);
      if (middle) {  // the name over its value
        centered(kTiny, cy - 4, names[i], away < 0.3f ? rgb(70, 72, 80) : GREY);
        ticker(kSmall, 180, cy + 20, values[i], w - 2 * h - 10, away < 0.3f ? INK : WHITE);
      } else {
        ticker(kTiny, 180, cy + 6, names[i], w - 2 * h - 4, ink, false);  // only its name until it is in the middle
      }
    }
  }

  // Networks the knob found, as the same list of pills that scrolls past the middle. The one in the middle is the one to join.
  void wifiList(float selected, const char *const *names, const int *bars, const bool *locked, int count) {
    clear();
    if (!count) return message("No networks found");
    centered(kTiny, 30, "Networks", GREY);
    backRow(selected, count);
    for (int i = 0; i < count; i++) {
      const float away = rowAway(i, selected, count, LIST_BACK);
      if (away > 2.4f) continue;
      auto between = [&](float at0, float at1, float at2) {
        return away < 1 ? at0 + (at1 - at0) * away : at1 + (at2 - at1) * (away - 1);
      };
      const int w = between(296, 256, 180), h = between(60, 50, 42), cy = rowMiddle(i, selected);
      const bool middle = away < 0.5f;
      const uint16_t fill = away < 1 ? mix(CARD, SOFT_GREY, (int)(255 * fmaxf(0, 1 - away * 1.6f))) : mix(CARD, 0, (int)(255 * fminf(1, (away - 1) / 1.4f)));
      const uint16_t ink = away < 0.3f ? INK : away < 1.5f ? WHITE : GREY;
      box((SCREEN - w) / 2, cy - h / 2, w, h, h / 2, fill);
      const float s = h / 50.0f;
      const int ix = (SCREEN - w) / 2 + h / 2 + 6;
      if (bars[i] < 0) {  // the row for a network that is not in the list
        menuIcon(MI_PLUS, ix, cy, s, ink);
      } else {
        for (int b = 1; b <= 3; b++) arc(ix, cy + 9 * s, 6 * b * s, 2.6f * s, 315, 90, b <= bars[i] ? ink : mix(fill, ink, 70));  // signal strength
        disc(ix, cy + 9 * s, 2.4f * s, ink);
      }
      if (bars[i] >= 0 && locked[i]) {  // a padlock on the right
        const int lx = (SCREEN + w) / 2 - h / 2 - 6;
        box(lx - 7 * s, cy - 1 * s, 14 * s, 11 * s, 2.5f * s, ink);
        arc(lx, cy - 1 * s, 4.5f * s, 2 * s, 270, 180, ink);
      }
      ticker(middle ? kSmall : kTiny, 180, cy + (middle ? 8 : 6), names[i], w - 2 * h - 4, ink, middle);
    }
  }

  // The keyboard works on the bottom half of the screen with nine wedges: five on an outer half ring and four inside, in both of
  // its two layers. The first layer has the nine groups. Pressing one opens its keys in the same wedges, with the pressed
  // wedge left blank: lift there (or off the keys) to type nothing, or slide to a key (it lights up) and lift there. The top half has what has been typed, with delete, space, shift and OK.
  static constexpr int KEY_GROUPS = 9, KEY_OUTSIDE = 5;
  // Every character is on one of the nine: its letters, a digit and a few symbols, in alphabetical order (so all 68 fit,
  // eight or nine keys behind each wedge). The groups are named by their letters, like the keys of a phone.
  static constexpr const char *KEY_SETS[KEY_GROUPS] = {"abc1@._-", "def2!?#$", "ghi3%&*+", "jkl4=/\\|", "mno5()[]",
                                                       "pqr6{}<>", "stu7:;,~", "vwx8'\"`^", "yz90"};
  static constexpr float KEY_INNER = 26, KEY_INNER_TOP = 112, KEY_OUTER_BOTTOM = 116, KEY_OUTER = 172;
  // The letters at the start of a group, as its name.
  static void keyName(int group, char *out) {
    int n = 0;
    for (const char *c = KEY_SETS[group]; isalpha((unsigned char)*c); c++) out[n++] = *c;
    out[n] = 0;
  }

  // The middle of a wedge (0 to 4 outside from the left, 5 to 8 inside from the left), where its label goes.
  static void keySlotCentre(int slot, float &x, float &y) {
    const bool outside = slot < KEY_OUTSIDE;
    const float step = 180.0f / (outside ? KEY_OUTSIDE : KEY_GROUPS - KEY_OUTSIDE), at = outside ? 144 : 72;
    const float mid = (270 - ((outside ? slot : slot - KEY_OUTSIDE) + 0.5f) * step) / 57.29578f;
    x = 180 + at * sinf(mid);
    y = 180 - at * cosf(mid);
  }
  // Which wedge each key of a group goes in: the nearest wedges to the one pressed, which itself is left blank.
  static void keyOrder(int group, int *slotOf) {
    float gx, gy, d[KEY_GROUPS];
    keySlotCentre(group, gx, gy);
    for (int s = 0; s < KEY_GROUPS; s++) {
      float x, y;
      keySlotCentre(s, x, y);
      d[s] = (x - gx) * (x - gx) + (y - gy) * (y - gy);
    }
    bool used[KEY_GROUPS] = {};
    used[group] = true;  // the wedge that was pressed stays blank: lift there to type nothing
    for (int i = 0; i < KEY_GROUPS - 1; i++) {
      int best = -1;
      for (int s = 0; s < KEY_GROUPS; s++) if (!used[s] && (best < 0 || d[s] < d[best] - 0.5f)) best = s;
      used[best] = true;
      slotOf[i] = best;
    }
    slotOf[KEY_GROUPS - 1] = -1;
  }
  // The key of a group in a wedge, or -1 for none.
  static int keyAtSlot(int group, int slot) {
    int slotOf[KEY_GROUPS];
    keyOrder(group, slotOf);
    for (int i = 0; i < (int)strlen(KEY_SETS[group]); i++) if (slotOf[i] == slot) return i;
    return -1;
  }
  // What a key of a group types (capitals if shift is on).
  static char keyChar(int group, int key, int mode) {
    const char c = KEY_SETS[group][key];
    return mode ? toupper(c) : c;  // shift and caps lock only change letters
  }

  // Which wedge a touch is on (0 to 8), or -1 if it is off the keys.
  static int keyHit(int x, int y) {
    const float dx = x - 180, dy = y - 180, radius = sqrtf(dx * dx + dy * dy);
    float angle = atan2f(dx, -dy) * 57.29578f;
    if (angle < 0) angle += 360;
    if (radius < KEY_INNER || radius > KEY_OUTER + 8 || angle < 90 || angle >= 270) return -1;
    const float along = 270 - angle;  // degrees from the left edge
    if (radius <= KEY_INNER_TOP) return KEY_OUTSIDE + (int)(along / (180.0f / (KEY_GROUPS - KEY_OUTSIDE)));
    return radius >= KEY_OUTER_BOTTOM ? (int)(along / (180.0f / KEY_OUTSIDE)) : -1;
  }
  // The four buttons in the top half: 0 delete, 1 space, 2 shift, 3 OK; -1 for none.
  static int keyButtonHit(int x, int y) {
    if (y < 112 || y > 166 || x < 31 || x >= 329) return -1;
    return (x - 31) / 76 > 3 ? -1 : (x - 31) / 76;
  }
  // The box with what has been typed: a tap on it shows or hides the text.
  static bool keyFieldHit(int x, int y) { return x > 102 && x < 308 && y > 50 && y < 100; }
  // The round button beside it, which closes the keyboard.
  static bool keyBackHit(int x, int y, bool field) { return hypotf(x - (field ? 74 : 180), y - 75) < (field ? 28 : 34); }

  // One character, centred on a point by its own shape (a dash or a quote does not sit where it would in a line of text).
  void glyphCentred(const Font &f, int cx, int cy, char c, uint16_t color) {
    const Glyph *g = find(f, (unsigned char)c);
    if (!g) return;
    const char one[2] = {c, 0};
    text(f, cx - g->ox - g->w / 2, cy - g->oy - g->h / 2, one, color);
  }

  // The shift symbol: an arrow pointing up, as an outline or filled; locked adds a bar underneath.
  void shiftArrow(int cx, int cy, uint16_t color, bool filled, bool locked) {
    constexpr int tip = -13, shoulder = 0, bottom = 11;
    if (filled) {
      for (int y = tip; y <= shoulder; y++) {
        const int half = (y - tip) * 12 / (shoulder - tip);
        box(cx - half, cy + y, 2 * half + 1, 1, 0, color);
      }
      box(cx - 5, cy + shoulder, 11, bottom - shoulder, 1, color);
    } else {
      const float pts[7][2] = {{0, tip}, {12, shoulder}, {5, shoulder}, {5, bottom}, {-5, bottom}, {-5, shoulder}, {-12, shoulder}};
      for (int i = 0; i < 7; i++) stroke(cx + pts[i][0], cy + pts[i][1], cx + pts[(i + 1) % 7][0], cy + pts[(i + 1) % 7][1], 1.5f, color);
    }
    if (locked) box(cx - 6, cy + bottom + 4, 13, 3, 1, color);
  }

  // typed: null when it goes straight to the PC, which shows it: there is no field then.
  // group: -1 for the nine groups, otherwise the open group's keys. hot: the wedge under the finger. hidden: dots for the text.
  bool noEye = false;  // typing to the PC: the text is not a secret, so no eye
  void keyboard(const char *title, const char *typed, bool hidden, int group, int mode, int hot = -1, const char *okLabel = "OK") {
    clear();
    topTitle(title);
    const int bx = typed ? 74 : 180;  // back: beside the text, or in its place
    roundButton(bx, 75, typed ? 21 : 23, CARD);
    stroke(bx + 4, 67, bx - 4, 75, 1.9f, WHITE);
    stroke(bx - 4, 75, bx + 4, 83, 1.9f, WHITE);
    if (typed) {
      box(104, 52, 200, 46, 23, CARD);
      const int middle = noEye ? 204 : 188, room = noEye ? 164 : 132;  // of the text: the eye takes some at the right
      const int len = strlen(typed);
      if (hidden) {
        const int shown = len < 8 ? len : 8, x0 = middle - shown * 8;
        for (int i = 0; i < shown; i++) disc(x0 + i * 16 + 8, 75, 4.8f, WHITE);
        box(x0 + shown * 16 + 4, 64, 2, 22, 1, LAVENDER);
      } else {
        const char *tail = typed;  // only the end if it is too long to fit
        while (*tail && width(kSmall, tail) > room) tail++;
        const int w = width(kSmall, tail);
        text(kSmall, middle - w / 2 - 2, 83, tail, WHITE);
        box(middle + w / 2 + 2, 64, 2, 22, 1, LAVENDER);
      }
      if (!noEye) iconCentred(hidden ? 0xf070 : 0xf06e, 276, 75, hidden ? GREY : LAVENDER, 0.62f);  // tap the field to show or hide what has been typed
    }
    const uint16_t soft = mix(CARD, WHITE, 40);
    button(31, 116, 70, 46, 16, soft);  // delete
    stroke(53, 139, 79, 139, 2, WHITE);
    stroke(53, 139, 61, 131, 2, WHITE);
    stroke(53, 139, 61, 147, 2, WHITE);
    button(107, 116, 70, 46, 16, soft);  // space
    stroke(129, 140, 129, 146, 2, WHITE);
    stroke(129, 146, 155, 146, 2, WHITE);
    stroke(155, 146, 155, 140, 2, WHITE);
    button(183, 116, 70, 46, 16, mode ? LAVENDER : soft);  // shift: an arrow, filled when on, with a bar under it when locked
    shiftArrow(218, 139, mode ? INK : WHITE, mode > 0, mode == 2);
    button(259, 116, 70, 46, 16, LAVENDER);  // OK
    centeredAt(kSmall, 294, 147, okLabel, INK);

    // the wedges, in one pass over the lower half; the same nine in both layers
    int keyOf[KEY_GROUPS];  // the key in each wedge when a group is open, or -1
    for (int s = 0; s < KEY_GROUPS; s++) keyOf[s] = group < 0 ? s : keyAtSlot(group, s);
    WedgeFills fills;
    for (int k = 0; k < KEY_GROUPS; k++) fills.at[k] = k == hot && keyOf[k] >= 0 ? LAVENDER : keyOf[k] < 0 ? mix(CARD, 0, 150) : CARD;  // empty wedges are dim
    wedges(fills);
    for (int s = 0; s < KEY_GROUPS; s++) {
      if (keyOf[s] < 0) continue;
      float fx, fy;
      keySlotCentre(s, fx, fy);
      const int cx = lroundf(fx), cy = lroundf(fy);
      const uint16_t ink = s == hot ? INK : WHITE;
      if (group < 0) {
        char name[8];
        keyName(s, name);
        centeredAt(kSmall, cx, cy + 2, name, ink);
        const char *hint = KEY_SETS[s] + strlen(name);  // the digit and symbols behind it, much smaller
        textScaled(kTiny, cx - (int)(width(kTiny, hint) * 0.62f / 2), cy + 19, hint, s == hot ? INK : GREY, 0.62f);
      } else {
        glyphCentred(kMedium, cx, cy, keyChar(group, keyOf[s], mode), ink);
      }
    }
  }

  struct WedgeFills { uint16_t at[KEY_GROUPS]; };
  void wedges(const WedgeFills &fills) {
    if (rec) return rec->add(180 - (int)KEY_OUTER, 180, 180 + (int)KEY_OUTER, 180 + (int)KEY_OUTER, hashOf(4, fills), [=](Ui &u) { u.wedges(fills); });
    constexpr float GAP = 1.6f, ROUND = 11;
    for (int y = most(180, top); y <= 180 + (int)KEY_OUTER && y < bottom; y++) {
      for (int x = most(180 - (int)KEY_OUTER, left); x <= 180 + (int)KEY_OUTER && x < right; x++) {
        const float dx = x + 0.5f - 180, dy = y + 0.5f - 180, radius = sqrtf(dx * dx + dy * dy);
        if (radius < KEY_INNER - 1 || radius > KEY_OUTER + 1) continue;
        float angle = atan2f(dx, -dy) * 57.29578f;
        if (angle < 0) angle += 360;
        if (angle < 90 || angle >= 270) continue;
        const float along = 270 - angle;  // degrees from the left edge
        float r0 = KEY_INNER, r1 = KEY_INNER_TOP, step = 180.0f / (KEY_GROUPS - KEY_OUTSIDE);
        int first = KEY_OUTSIDE;
        if (radius >= KEY_OUTER_BOTTOM - 1) r0 = KEY_OUTER_BOTTOM, r1 = KEY_OUTER, step = 180.0f / KEY_OUTSIDE, first = 0;
        else if (radius > KEY_INNER_TOP + 1) continue;
        const int i = (int)(along / step);
        const int slot = first + i;
        const float into = (along - i * step) * radius * 0.0174533f, toNext = (step - (along - i * step)) * radius * 0.0174533f;
        const float side = fminf(into, toNext) - GAP - ROUND, rim = fminf(radius - r0, r1 - radius) - ROUND;
        const float inside = side < 0 && rim < 0 ? ROUND - sqrtf(side * side + rim * rim) : fminf(side, rim) + ROUND;
        const float coverage = inside + 0.5f;
        const uint16_t fill = fills.at[slot];
        if (coverage >= 1) fb[y * wide + x] = fill;
        else if (coverage > 0) fb[y * wide + x] = mix(fb[y * wide + x], fill, (int)(coverage * 255));
      }
    }
  }

  // A small picture for each setting; s scales it with the pill.
  // An icon from the Font Awesome glyphs in kIcon, centred on a point by its own shape, at k times its size.
  void iconCentred(uint32_t code, float cx, float cy, uint16_t color, float k = 1) {
    const Glyph *g = find(kIcon, code);
    if (!g || g->code != code) return;
    const char utf8[4] = {(char)(0xE0 | (code >> 12)), (char)(0x80 | ((code >> 6) & 0x3F)), (char)(0x80 | (code & 0x3F)), 0};
    textScaled(kIcon, lroundf(cx - (g->ox + g->w / 2.0f) * k), lroundf(cy - (g->oy + g->h / 2.0f) * k), utf8, color, k);
  }

  // The icon for each setting (Wi-Fi, location, units, clock), sized by s (1 on the middle pill).
  // The camera remote: a shutter, and the self-timer under it (a tap steps it: off, 3, 10 seconds). countdown > 0: counting down to the picture.
  struct CameraView {
    int timer = 0, countdown = 0;
    bool taken = false;  // the shutter was just pressed
  };
  static bool cameraShutterHit(int x, int y) { return hypotf(x - 180, y - 150) < 80; }
  static bool cameraTimerHit(int x, int y) { return y > 232 && y < 306 && x > 70 && x < 290; }

  void camera(const CameraView &v, int pressed = -1) {
    clear();
    arc(180, 180, 172, 4, 0, 360, TRACK);
    char timer[8];
    if (v.timer) snprintf(timer, sizeof timer, "%d s", v.timer);
    else snprintf(timer, sizeof timer, "Off");
    if (v.countdown > 0) {  // counting down
      char n[8];
      snprintf(n, sizeof n, "%d", v.countdown);
      disc(180, 150, 68, mix(CARD, WHITE, 20));
      centered(kNumber, 150 + 27, n, WHITE);
    } else {
      disc(180, 150, pressed == 4 || v.taken ? 64 : 68, WHITE);
      disc(180, 150, pressed == 4 || v.taken ? 56 : 61, pressed == 4 || v.taken ? mix(CORAL, 0, 40) : CORAL);
    }
    box(76, 240, 208, 54, 27, pressed == 0 ? mix(CARD, LAVENDER, 60) : CARD);
    iconCentred(0xf017, 112, 267, v.timer ? LAVENDER : WHITE, 0.62f);
    text(kTiny, 136, 273, "Timer", GREY);
    text(kTiny, 136 + width(kTiny, "Timer ") + 4, 273, timer, v.timer ? LAVENDER : WHITE);
  }

  // The photo that was just taken, filling the round screen (pixels: SCREEN x SCREEN, RGB565). A preview only: a swipe sends it away.
  void photo(const uint16_t *pixels, bool note = false) {
    clear();
    photoPixels(pixels);
    if (note) {  // a short, darker strip behind the hint, so it shows on any picture
      darken(248);
      centered(kTiny, 330, "swipe to close", WHITE);
    }
  }
  void photoPixels(const uint16_t *pixels) {
    if (rec) return rec->borrowed = true, rec->add(0, 0, SCREEN - 1, SCREEN - 1, hashBytes(5, pixels, SCREEN * SCREEN * 2), [=](Ui &u) { u.photoPixels(pixels); });
    for (int y = top; y < bottom; y++) {
      const float dy = y - 180 + 0.5f, span = sqrtf(fmaxf(0.0f, 176.0f * 176.0f - dy * dy));
      const int x0 = lroundf(180 - span), x1 = lroundf(180 + span);
      for (int x = most(x0, left); x < x1 && x < right; x++) fb[y * wide + x] = pixels[y * SCREEN + x];
    }
  }
  void darken(int from) {
    if (rec) return rec->add(0, from, SCREEN - 1, SCREEN - 1, hashOf(6, from), [=](Ui &u) { u.darken(from); });
    constexpr int DARK = 165, WAY = 64;  // how dark at the end, over how many rows
    static const uint8_t grain[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};  // so that no steps are seen
    for (int y = most(from, top); y < bottom; y++) {
      const float t = fminf(1, (y - from) / (float)WAY);
      const int by = (int)(DARK * t * t * (3 - 2 * t));
      for (int x = left; x < right; x++)
        if (uint16_t &p = fb[y * wide + x]) p = mix(p, 0, least(255, by + (by ? grain[y & 3][x & 3] / 2 : 0)));
    }
  }

  // The Bluetooth rune: a spine with two arrowheads on the right.
  void bluetoothRune(int x, int y, float k, uint16_t color) {
    const float w = 1.9f * k;
    stroke(x, y - 12 * k, x, y + 12 * k, w, color);
    stroke(x - 7 * k, y - 6 * k, x + 7 * k, y + 6 * k, w, color);
    stroke(x - 7 * k, y + 6 * k, x + 7 * k, y - 6 * k, w, color);
    stroke(x, y - 12 * k, x + 7 * k, y - 6 * k, w, color);
    stroke(x, y + 12 * k, x + 7 * k, y + 6 * k, w, color);
  }

  void menuIcon(int icon, int x, int y, float s, uint16_t color) {
    const float k = 0.8f * s;
    if (icon == MI_WIFI) iconCentred(0xf1eb, x, y, color, k);
    else if (icon == MI_BLUETOOTH) bluetoothRune(x, y, k, color);
    else if (icon == MI_USB) usbTrident(x, y, 1.3f * k, color);
    else if (icon == MI_PC) iconCentred(0xf108, x, y, color, k);
    else if (icon == MI_MUSIC) iconCentred(0xf001, x, y, color, 0.66f * s);
    else if (icon == MI_PLUS) {
      stroke(x - 10 * k, y, x + 10 * k, y, 1.9f * k, color);
      stroke(x, y - 10 * k, x, y + 10 * k, 1.9f * k, color);
    } else if (icon == MI_PHONE) {
      box(x - 7 * k, y - 12 * k, 14 * k, 24 * k, 3.5f * k, color);
      disc(x, y + 8 * k, 1.4f * k, mix(color, 0, 160));
    }
  }

  // A scrolling list of pills like Settings, with a title above. The row in the middle shows its name over its value; a switch shows
  // on the right; a remembered thing slides left to show a red delete button, the same as a voice memo (reveal: how far, 0 to 1).
  // The first entry of every list under Settings, before entry 0: one step back, as a swipe sideways does.
  void backRow(float selected, int count) {
    const float away = rowAway(LIST_BACK, selected, count, LIST_BACK);
    if (away > 2.4f) return;
    auto between = [&](float at0, float at1, float at2) { return away < 1 ? at0 + (at1 - at0) * away : at1 + (at2 - at1) * (away - 1); };
    const int w = between(296, 256, 180), h = between(60, 50, 42), cy = rowMiddle(LIST_BACK, selected);
    const uint16_t fill = away < 1 ? mix(CARD, SOFT_GREY, (int)(255 * fmaxf(0, 1 - away * 1.6f))) : mix(CARD, 0, (int)(255 * fminf(1, (away - 1) / 1.4f)));
    const uint16_t ink = away < 0.3f ? INK : away < 1.5f ? WHITE : GREY;
    box((SCREEN - w) / 2, cy - h / 2, w, h, h / 2, fill);
    const float s = h / 50.0f;
    const int ix = (SCREEN - w) / 2 + h / 2 + 6;
    stroke(ix + 4 * s, cy - 8 * s, ix - 4 * s, cy, 1.9f * s, ink);
    stroke(ix - 4 * s, cy, ix + 4 * s, cy + 8 * s, 1.9f * s, ink);
    centered(away < 0.5f ? kSmall : kTiny, cy + (away < 0.5f ? 8 : 6), "Back", ink);
  }
  static constexpr int LIST_BACK = -1;
  // Whether a touch is on that entry.
  static bool backRowHit(int y, int selected, int count) { return listHit(y, selected + 1, count + 1) == 0; }

  // The name of a page, along its top edge, or inside its rings. A swipe sideways is the way back, so there is no button for it.
  void topTitle(const char *title, uint16_t ink = WHITE, float radius = 155) {
    char line[136];
    cut(line, kTiny, title, 1.48f * radius);
    arcTextTop(kTiny, radius, 0, line, ink);
  }

  // A device wants to pair: the code that must be the same on both. Cancel refuses; a tap anywhere else accepts.
  void pairCode(const char *who, const char *code) {
    clear();
    topTitle("Bluetooth");
    char title[48];
    snprintf(title, sizeof title, "Pair with %s?", who);
    fitted(kTiny, 86, title, 290, GREY);
    constexpr float K = 0.88f;  // the two halves apart: these digits have no space of their own
    char half[8];
    snprintf(half, sizeof half, "%.3s", code);
    textScaled(kNumber, 180 - 11 - lroundf(width(kNumber, half) * K), 172, half, WHITE, K);
    textScaled(kNumber, 180 + 11, 172, code + strlen(code) - 3, WHITE, K);
    centered(kTiny, 216, "Same code on the other device?", GREY);
    centered(kTiny, 240, "Tap to pair", WHITE);
    button(116, 262, 128, 46, 23, CARD);
    centered(kSmall, 293, "Cancel", WHITE);
  }
  static bool pairCancelHit(int x, int y) { return y >= 252 && abs(x - 180) < 90; }

  void menu(float selected, const char *title, const MenuRow *rows, int count, float reveal = 0, bool tabs = false, bool back = true) {  // back: it starts with the entry that goes back; tabs: at the top are the names of the timer's pages, and there is no Back
    clear();
    if (tabs) timerTabs(1);
    else centered(kTiny, 30, title, GREY);
    if (!tabs && back) backRow(selected, count);
    int held = count;  // drawn last, over the others
    for (int i = 0; i < count; i++)
      if (rows[i].lifted) held = i;
    for (int n = 0; n < count; n++) {
      const int i = n < held ? n : n + 1 < count ? n + 1 : held;
      const float at = i + rows[i].offset;
      const float away = rowAway(at, selected, count, tabs || !back ? 0 : LIST_BACK);
      if (away > (tabs && at < selected ? 1.4f : 2.4f)) continue;
      auto between = [&](float at0, float at1, float at2) { return away < 1 ? at0 + (at1 - at0) * away : at1 + (at2 - at1) * (away - 1); };
      const int cy = rowMiddle(at, selected);
      const float pressed = rows[i].lifted ? 0 : pressedAt(cy, between(60, 50, 42)), k = 1 + rows[i].grown * 0.1f;
      const int more = 2 * lroundf(pressed * PRESSED_GROWS), full = between(296, 256, 180) * k + more, h = between(60, 50, 42) * k + more;
      const bool middle = away < 0.5f, forget = rows[i].kind == MK_FORGET || rows[i].slides, dim = rows[i].kind == MK_DIM;
      const float slide = middle && forget ? reveal : 0;
      const int under = (SCREEN - full) / 2, x0 = under - lroundf(slide * MEMO_DELETE_ROOM);
      const uint16_t rest = rows[i].lifted ? LAVENDER : away < 1 ? mix(CARD, SOFT_GREY, (int)(255 * fmaxf(0, 1 - away * 1.6f))) : mix(CARD, 0, (int)(255 * fminf(1, (away - 1) / 1.4f)));
      const uint16_t fill = mix(rest, 0, (int)(PRESSED_DARKER * pressed));
      uint16_t ink = away < 0.3f || rows[i].lifted ? INK : away < 1.5f ? WHITE : GREY;
      if (rows[i].lifted) box(x0 - 4, cy - h / 2 - 4, full + 8, h + 8, h / 2 + 4, 0);  // stands off from the ones it passes
      if (dim) ink = mix(fill, ink, 128);  // half, as in LVGL's theme
      if (slide > 0.01f) {
        box(under, cy - h / 2, full, h, h / 2, rgb(255, 107, 107));
        iconCentred(0xf1f8, MEMO_DELETE_X, cy, WHITE, 0.62f);
      }
      box(x0, cy - h / 2, full, h, h / 2, fill);
      const bool sw = rows[i].kind == MK_SWITCH_OFF || rows[i].kind == MK_SWITCH_ON;
      const int left = x0 + h / 2 + 6, right = x0 + full - h / 2 - 4, room = full - (rows[i].icon ? 2 * h : h) - (sw ? 44 : 0) - 6;
      if (rows[i].icon) menuIcon(rows[i].icon, left, cy, h / 50.0f, ink);
      if (sw) {  // a switch: a track with a knob at one end
        const float on = switches.where(hashOf(rows[i].name, title, i), rows[i].kind == MK_SWITCH_ON);
        const float k = h / 50.0f;
        const int tw = lroundf(38 * k), th = lroundf(22 * k), tx = right - tw + 4;
        box(tx, cy - th / 2, tw, th, th / 2, mix(mix(fill, ink, 60), middle ? INK : LAVENDER, (int)(255 * on)));
        const int kx = tx + th / 2 + lroundf((tw - th / 2 * 2) * on), kr = th / 2 - 3;
        shadow(kx - kr, cy - kr, 2 * kr, 2 * kr, kr, 5, 0.4f);
        disc(tx + th / 2 + (tw - th / 2 * 2) * on, cy, th / 2 - 3, mix(mix(fill, ink, 150), middle ? SOFT_GREY : INK, (int)(255 * on)));
      }
      const int textX = rows[i].icon ? x0 + full / 2 + (sw ? -10 : 0) : x0 + full / 2 + (sw ? -18 : 0);
      (void)textX;
      const int mid = x0 + (rows[i].icon ? h + 6 : h / 2 + 6) + (room) / 2;
      auto centredAt = [&](const Font &f, int baseline, const char *t, uint16_t c) {
        ticker(f, mid, baseline, t, room, c, middle);
      };
      if (middle && rows[i].nameFirst) {
        centredAt(kSmall, rows[i].value && rows[i].value[0] ? cy + 1 : cy + 8, rows[i].name, ink);
        if (rows[i].value && rows[i].value[0]) centredAt(kTiny, cy + 20, rows[i].value, away < 0.3f ? rgb(70, 72, 80) : GREY);
      } else if (middle) {
        centredAt(kTiny, cy - 4, rows[i].name, away < 0.3f || rows[i].lifted ? rgb(70, 72, 80) : GREY);
        if (rows[i].value && rows[i].value[0]) centredAt(kSmall, cy + 20, rows[i].value, ink);
      } else {
        centredAt(kTiny, cy + 6, rows[i].name, ink);
      }
    }
  }

  // The battery as a ring round the edge: green, then yellow, orange and red as it empties; its percentage stands at the bottom, over
  // the gap. On a cable the level cannot be measured: the ring stays empty.
  void batteryRing(int percent, bool external) {
    if (!external && percent < 0) return;
    constexpr float HALF_GAP = 24, START = 180 + HALF_GAP, SWEEP = 360 - 2 * HALF_GAP;
    arc(180, 180, 174, 5, START, SWEEP, TRACK);
    if (!external && percent > 0) arc(180, 180, 174, 5, START, SWEEP * percent / 100, percent > 50 ? MINT : percent > 20 ? rgb(250, 215, 110) : percent > 10 ? rgb(255, 170, 90) : RED);
    ticks(START, SWEEP, 174);
    char t[16] = "Plugged in";
    if (!external) snprintf(t, sizeof t, "%d%%", percent);
    constexpr int ICON = 21, GAP = 5, Y = 325;
    const int x = 180 - (ICON + GAP + width(kTiny, t)) / 2;
    box(x, Y - 6, ICON - 3, 12, 3, GREY);
    stroke(x + ICON - 1, Y - 1, x + ICON - 1, Y + 1, 1, GREY);
    if (external) bolt(x + (ICON - 3) / 2, Y, 0.65f, 0);
    text(kTiny, x + ICON + GAP, Y + 6, t, WHITE);
  }
  void batteryIcon(int x, int y, float s, int percent, bool external, uint16_t ink, uint16_t behind) {
    const int w = lroundf(26 * s), h = lroundf(15 * s), left = x - w / 2 - 1, top = y - h / 2;
    box(left, top, w, h, 4 * s, ink);
    box(left + 2, top + 2, w - 4, h - 4, 2.5f * s, behind);
    stroke(left + w + 2, y - 2 * s, left + w + 2, y + 2 * s, 1.2f * s, ink);
    if (external) bolt(left + w / 2, y, 0.8f * s, ink);
    else if (percent > 0) box(left + 4, top + 4, 1 + (w - 9) * percent / 100, h - 8, 1, ink);
  }

  void bolt(float x, float y, float k, uint16_t color) {
    stroke(x + 2.2f * k, y - 7 * k, x - 3 * k, y + 0.8f * k, 1.1f * k, color);
    stroke(x - 3 * k, y + 0.8f * k, x + 3 * k, y - 0.8f * k, 1.1f * k, color);
    stroke(x + 3 * k, y - 0.8f * k, x - 2.2f * k, y + 7 * k, 1.1f * k, color);
  }

  void usbTrident(float x, float y, float k, uint16_t color) {
    const float w = 0.8f * k;
    stroke(x, y - 5 * k, x, y + 6 * k, w, color);
    disc(x, y + 6.5f * k, 2 * k, color);
    stroke(x, y - 8 * k, x - 2 * k, y - 5 * k, w, color);  // the arrow
    stroke(x, y - 8 * k, x + 2 * k, y - 5 * k, w, color);
    stroke(x - 2 * k, y - 5 * k, x + 2 * k, y - 5 * k, w, color);
    stroke(x, y + 3.5f * k, x - 4 * k, y + 0.5f * k, w, color);  // left, ending in a dot
    stroke(x - 4 * k, y + 0.5f * k, x - 4 * k, y - 1.5f * k, w, color);
    disc(x - 4 * k, y - 2 * k, 1.5f * k, color);
    stroke(x, y + 1 * k, x + 4 * k, y - 1.5f * k, w, color);  // right, ending in a square
    stroke(x + 4 * k, y - 1.5f * k, x + 4 * k, y - 3 * k, w, color);
    stroke(x + 3.4f * k, y - 3.8f * k, x + 4.6f * k, y - 3.8f * k, 0.9f * k, color);
  }

  // Very small, above the clock's date: on a cable, connected over USB, connected over Bluetooth. Round the notification count if there is one.
  void noWifi(float x, float y, float k, uint16_t color) {  // the Wi-Fi sign, crossed out
    const float foot = y + 5.5f * k;
    arc(x, foot, 11 * k, 1.9f * k, 315, 90, color);
    arc(x, foot, 6.3f * k, 1.9f * k, 315, 90, color);
    disc(x, foot - 0.6f * k, 1.7f * k, color);
    stroke(x - 5.6f * k, y - 7 * k, x + 7.4f * k, y + 6 * k, 1.0f * k, 0);  // a gap beside the stroke, so it stands out
    stroke(x - 6.5f * k, y - 6 * k, x + 6.5f * k, y + 7 * k, 0.9f * k, color);
  }
  // wifi: 0 not there, 1 on a network, 2 a computer is reached over it. The cable's sign goes before it.
  void linkSymbols(bool external, bool usb, bool bluetooth, int badges, bool usageBarsShown, int wifi = 1) {
    const bool none = !usb && !bluetooth && !wifi;  // in the place of the USB sign
    const bool on[3] = {external, usb || none || wifi, bluetooth};
    const int STEP = badges > 1 ? 14 : 20;  // closer together with two counts beside them
    const int y = usageBarsShown ? 38 : 32, count = on[0] + on[1] + on[2], aside = badges > 1 ? 13 : 0;
    int x = 180 - (count - 1) * STEP / 2, right = 210 + aside;
    for (int i = 0; i < 3; i++) {
      if (!on[i]) continue;
      int at = x;
      x += STEP;
      if (badges) at = i == 0 ? 150 - aside : right, right += i == 0 ? 0 : STEP;
      if (i == 0) bolt(at, y, 0.95f, CREAM);
      else if (i == 1 && none) noWifi(at, y, 1.0f, CORAL);
      else if (i == 1 && usb) usbTrident(at, y, 0.95f, GREY);
      else if (i == 1) iconCentred(0xf1eb, at, y, wifi == 2 ? MINT : SKY_BLUE, 0.42f);
      else bluetoothRune(at, y, 0.55f, SKY_BLUE);
    }
  }

  void settingIcon(int which, int x, int y, float s, uint16_t color) {
    static const uint32_t codes[SETTING_COUNT] = {0xf1eb, 0, 0xf001, 0xf108, 0xf0c1, 0xf017, 0xf2c9, 0xf3c5, 0xf625, 0xf07d, 0xf042, 0xf186, 0xf028, 0, 0xf7c2};
    if (!codes[which]) {  // the Bluetooth rune: a spine with two arrowheads on the right
      bluetoothRune(x, y, 0.8f * s, color);
      return;
    }
    iconCentred(codes[which], x, y, color, (which == SETTING_SPEAKER ? 0.66f : 0.8f) * s);
  }

  // Text to read, longer than the screen: wrapped once into lines, then scrolled by lines (scroll: the line at the top).
  static constexpr int READ_WIDTH = 262, READ_TOP = 66, READ_STEP = 27, READ_LINES = 7;
  static constexpr int ASK_WIDTH = 276, ASK_TOP = 105, ASK_STEP = 21, ASK_LINES = 6;
  // At spaces where it can, inside a word that is too long; \x1e is a new line. Returns how many lines.
  static int wrap(const Font &f, const char *s, int most, Line *out, int room, uint8_t tone) {
    int n = 0;
    bool fresh = true;
    while (*s && n < room) {
      const char *start = s, *space = nullptr, *p = s;
      int w = 0;
      while (*p && *p != 0x1e) {
        const char *at = p;
        const Glyph *g = find(f, next(p));
        w += g ? g->advance : 0;
        if (w > most && at > start) {
          p = at;
          break;
        }
        if (*at == ' ') space = at;
      }
      const char *end = p;
      if (*p && *p != 0x1e && *p != ' ' && space && space > start) end = space;
      out[n++] = {start, (uint16_t)(end - start), tone, fresh};
      s = end;
      fresh = *s == 0x1e;
      if (*s == 0x1e || *s == ' ') s++;
    }
    return n;
  }
  static int scrollRange(int count, int shown) { return count > shown ? count - shown : 0; }
  void readText(const Font &f, const Line *lines, int count, float scroll, int top_, int step, int shown, int x, bool dots = false) {
    for (int i = (int)scroll - 1; i < count && i < scroll + shown + 1; i++) {
      if (i < 0 || !lines[i].bytes) continue;
      const float row = i - scroll, out = fmaxf(-row, row - (shown - 1));  // past the first or last place it fades away
      if (out >= 0.8f) continue;
      if (dots && lines[i].fresh) disc(x - 7, top_ + lroundf((row + 0.75f) * step) - 5, 2, mix(0, LAVENDER, (int)(255 * (1 - fmaxf(0, out) / 0.8f))));
      char line[260];
      snprintf(line, sizeof line, "%.*s", (int)lines[i].bytes, lines[i].start);
      const uint16_t color = lines[i].tone ? LAVENDER : WHITE;
      text(f, x, top_ + lroundf((row + 0.75f) * step), line, out > 0 ? mix(0, color, (int)(255 * (1 - out / 0.8f))) : color);
    }
    if (count > shown) {  // how far, along the right edge
      const float span = 50.0f, size = fmaxf(8, span * shown / count), at = 90 - span / 2 + (span - size) * fmaxf(0, fminf(1, scroll / (count - shown)));
      arc(180, 180, 174, 2, 90 - span / 2, span, TRACK);
      static float was = -1;
      static uint32_t movedAt = 0;
      if (!switches.still && scroll != was) was = scroll, movedAt = switches.now;
      const bool moves = !switches.still && switches.now - movedAt < 700;  // plain while it is turned, faint at rest
      if (moves) switches.moving = true;
      arc(180, 180, 174, 2, at, size, mix(TRACK, GREY, 110 + (int)(145 * switches.where(hashOf("marker"), moves))));
    }
  }

  // The assistant the user chose on the computer: its name and colour, and whether it has the general icon instead of Claude's.
  static inline char agentName[20] = "Claude";
  static inline uint16_t agentColor = CORAL;
  static inline bool agentPrompt = false;

  // The assistant: a big button to hold and talk; then what it heard and its answer, with the button small at the bottom.
  static constexpr int TALK_Y = 308, TALK_R = 34;
  static bool talkHit(int x, int y, bool text) { return text ? hypotf(x - 180, y - TALK_Y) < TALK_R + 14 : memoHit(x, y); }
  // In the place of the microphone while Claude is at work: a tap stops it.
  void stopButton(int cy, int radius, uint32_t at) {
    const uint16_t red = rgb(255, 107, 107);
    arc(180, cy, radius + 7, 3, 0, 360, TRACK);
    arc(180, cy, radius + 7, 3, (at % 1200) * 0.3f, 80, agentColor);
    roundButton(180, cy, radius, red);
    const int side = radius * 7 / 10;
    box(180 - side / 2, cy - side / 2, side, side, side / 5, INK);
  }
  void claudeTalk(bool recording, int seconds, float needle, const char *problem, bool busy = false, uint32_t at = 0, const char *foot = "") {
    clear();
    if (!recording && foot[0]) arcText(kTiny, 172, 0, foot, rgb(150, 150, 162));  // the way to the list of sessions
    if (busy) {
      stopButton(180, MIC_RADIUS, at);
      centered(kSmall, 62, agentName, GREY);
      return fitted(kSmall, 292, problem, 250, GREY);
    }
    microphone(recording ? 1 : 0, needle);
    if (recording) centered(kTiny, 258, "Listening", rgb(255, 107, 107));
    else centered(kSmall, 62, agentName, GREY);
    char t[16];
    snprintf(t, sizeof t, "%d:%02d", seconds / 60, seconds % 60);
    if (recording) centered(kMedium, 294, t, WHITE);
    else fitted(problem && problem[0] ? kTiny : kSmall, 292, problem && problem[0] ? problem : "Hold to talk", 250, GREY);
  }
  // busy: it is at work, and note says on what; at: milliseconds, for what turns.
  void claudeText(const Line *lines, int count, float scroll, bool busy, const char *note, uint32_t at) {
    clear();
    fitted(kTiny, 40, note && note[0] ? note : busy ? "Thinking" : agentName, 170, busy ? agentColor : GREY);
    readText(kSmall, lines, count, scroll, READ_TOP, READ_STEP, READ_LINES, (SCREEN - READ_WIDTH) / 2);
    if (busy) {
      stopButton(TALK_Y, TALK_R - 4, at);
    } else {
      roundButton(180, TALK_Y, TALK_R, agentColor);
      iconCentred(0xf130, 180, TALK_Y, INK, 0.75f);
    }
  }

  // What was said in a session, the newest at the bottom, and a button to speak to it. A tap on its name shows the rest about it.
  static constexpr int HISTORY_TOP = 74;
  static bool historyNameHit(int x, int y) { return y < HISTORY_TOP - 4 && abs(x - 180) < 130; }
  void history(const char *name, int state, const char *note, bool here, const Line *lines, int count, float scroll) {
    clear();
    ticker(kSmall, 180, 40, name, 190, WHITE);
    const uint16_t hue = state == 2 ? rgb(255, 224, 130) : state == 1 ? agentColor : GREY;
    fitted(kTiny, 62, note[0] ? note : state == 2 ? "Waiting for you" : state == 1 ? "Working" : "Idle", 230, note[0] ? WHITE : hue);
    if (count) readText(kSmall, lines, count, scroll, HISTORY_TOP, READ_STEP, READ_LINES, (SCREEN - READ_WIDTH) / 2);
    else centered(kSmall, 176, here ? "Nothing said yet" : "One moment", GREY);
    roundButton(180, TALK_Y, TALK_R, agentColor);
    iconCentred(0xf130, 180, TALK_Y, INK, 0.75f);
  }

  // One session: what it does, how full its context is (along the edge), and a button to ask about it. stop: 0 can't, 1 can, 2 sure?
  static bool sessionStopHit(int x, int y) { return abs(x - 180) < 92 && abs(y - 236) < 26; }
  void session(const char *name, int state, int context, int cents, const char *model, int stop) {
    clear();
    const uint16_t hue = state == 2 ? rgb(255, 224, 130) : state == 1 ? agentColor : GREY;
    if (context >= 0) {
      arc(180, 180, 174, 5, 40, 280, TRACK);
      if (context > 0) arc(180, 180, 174, 5, 40, 280 * fminf(1, context / 100.0f), context >= 80 ? RED : MINT);
    }
    ticker(kMedium, 180, 88, name, 260, WHITE);
    centered(kSmall, 122, state == 2 ? "Waiting for you" : state == 1 ? "Working" : "Idle", hue);
    char full[12] = "\u2013", cost[16] = "\u2013";
    if (context >= 0) snprintf(full, sizeof full, "%d%%", context);
    if (cents >= 0) snprintf(cost, sizeof cost, cents < 10000 ? "$%d.%02d" : "$%d", cents / 100, cents % 100);
    const char *const names[] = {"Context", "Cost", "Model"}, *const values[] = {full, cost, model[0] ? model : "\u2013"};
    for (int i = 0; i < 3; i++) {
      centeredAt(kTiny, 84 + i * 96, 158, names[i], GREY);
      char line[40];
      cut(line, kTiny, values[i], 98);
      centeredAt(kTiny, 84 + i * 96, 182, line, WHITE);
    }
    if (stop) {
      button(180 - 88, 214, 176, 44, 22, stop == 2 ? rgb(255, 107, 107) : CARD);
      centered(kSmall, 243, stop == 2 ? "Tap to stop" : "Stop session", stop == 2 ? INK : WHITE);
    }
    roundButton(180, TALK_Y, TALK_R, agentColor);
    iconCentred(0xf130, 180, TALK_Y, INK, 0.75f);
  }

  // The Claude limits: each a gauge with how much is used and, dimmer, on to where that is heading by the time it resets: to the end
  // if it will be used up before (over). Both are open at the bottom and go from the same place to the same place, so the marks at 20, 40, 60 and 80% inside them are for both.
  struct Limit { int percent = -1, heading = -1; char reset[28] = "", pace[40] = ""; bool over = false; };
  void limits(const Limit *two, float live) {
    constexpr float HALF_GAP = 28, START = 180 + HALF_GAP, SWEEP = 360 - 2 * HALF_GAP;  // the marks: two level with the space between the limits, two well clear of the title
    clear();
    ticks(START, SWEEP, 162);
    static const char *const names[] = {"5 hours", "7 days"};
    const uint16_t hues[] = {CORAL, rgb(176, 156, 236)};
    for (int i = 0; i < 2; i++) {
      const Limit &l = two[i];
      const float radius = i ? 162 : 172;
      const uint16_t hue = mix(GREY, l.percent >= 90 ? RED : hues[i], (int)(255 * live));
      const int y = i ? 212 : 106;
      arc(180, 180, radius, 6, START, SWEEP, TRACK);
      const int used = l.percent > 100 ? 100 : l.percent;
      if (l.heading > used && used >= 0) arc(180, 180, radius, 6, START, SWEEP / 100 * (l.heading > 100 ? 100 : l.heading), mix(TRACK, hue, 95));
      if (used > 0) arc(180, 180, radius, 6, START, SWEEP / 100 * used, hue);
      char t[32];
      if (l.percent < 0) snprintf(t, sizeof t, "%s", names[i]);
      else snprintf(t, sizeof t, "%s  %d%%", names[i], l.percent);
      centered(kMedium, y, t, hue);
      centered(kTiny, y + 24, l.percent < 0 ? "Not known" : l.reset, GREY);
      centered(kTiny, y + 46, l.pace, l.over ? rgb(255, 130, 120) : WHITE);
    }
    topTitle("Usage", GREY, 134);
  }

  // A session asks permission: who, for what in its own words, and exactly what it would do. end: all of it has been on the screen.
  static int askHit(int x, int y) { return y < 246 || y > 306 || x < 40 || x > 320 ? -1 : x < 180 ? 0 : 1; }  // 0 deny, 1 allow
  void ask(const char *session, const char *why, const Line *lines, int count, float scroll, bool whole, bool end, int waiting) {
    clear();
    char t[64];
    fitted(kTiny, 34, session, 150, LAVENDER);
    Line two[2];
    const int n = wrap(kSmall, why, 270, two, 2, 0);
    for (int i = 0; i < n; i++) {
      char line[260];
      const bool more = i == 1 && two[1].start[two[1].bytes];
      snprintf(line, sizeof line, "%.*s%s", (int)two[i].bytes, two[i].start, more ? "\u2026" : "");
      fitted(kSmall, n == 1 ? 74 : 62 + i * 24, line, 276, WHITE);
    }
    box(26, 98, 308, 142, 16, CARD);
    readText(kTiny, lines, count, scroll, ASK_TOP, ASK_STEP, ASK_LINES, 46, true);  // a dot where a new line of it starts, unlike one that only goes on
    const bool can = whole && end;
    const float may = switches.where(hashOf("allow"), can);
    button(48, 252, 126, 48, 24, rgb(255, 107, 107));
    button(186, 252, 126, 48, 24, mix(CARD, MINT, (int)(255 * may)));
    centeredAt(kSmall, 111, 283, "Deny", INK);
    centeredAt(kSmall, 249, 283, "Allow", mix(rgb(110, 110, 120), INK, (int)(255 * may)));
    if (!whole) snprintf(t, sizeof t, "Too long: allow at the PC");
    else if (!end) snprintf(t, sizeof t, "Turn to read it all");
    else if (waiting > 1) snprintf(t, sizeof t, "%d more", waiting - 1);
    else t[0] = 0;
    centered(kTiny, 326, t, GREY);
  }

  // Which entry of a scrolling list of pills (the networks) a touch is on, or -1.
  static int listHit(int y, int selected, int count) {
    const int i = selected + (int)lroundf((y - 180) / (float)SETTING_STEP);
    return i >= 0 && i < count && abs(y - (180 + (i - selected) * SETTING_STEP)) < 30 ? i : -1;
  }

  // Voice memo: hold the screen to record, let go to stop. state: 0 ready, 1 recording, 2 saved, 3 a problem (note says what).
  // seconds: how long the recording is, needle: how loud it is now, count and freeMinutes: what is on the card.
  static constexpr int MEMO_RADIUS = 76, MEMO_CY = 168;
  static bool memoFooterHit(int x, int y) { return y > 296; }  // the "12 memos" at the bottom: it opens the list
  static bool memoHit(int x, int y) { return hypotf(x - 180, y - MEMO_CY) < MEMO_RADIUS + 36; }
  // The round button of the voice pages. state: 0 ready, 1 recording, 2 done, 3 a problem. While it records it is the pivot of a VU meter.
  // needle: where that stands, 0 to 1 (+3 VU). As on a real one it follows the voltage, so the decibels are wider apart towards the loud end.
  static constexpr int MIC_RADIUS = 44;
  static constexpr float VU_ZERO = 0.708f, VU_SWEEP = 140;  // 0 VU is 3 dB under the end
  static float vuDegrees(float at) { return (at - 0.5f) * VU_SWEEP; }  // from straight up
  void microphone(int state, float needle) {
    const uint16_t red = rgb(255, 107, 107), color = state == 1 ? red : state == 2 ? MINT : state == 3 ? CARD : CORAL;
    if (state == 1) {
      constexpr int R = 148;
      const uint16_t scale = rgb(190, 192, 200);
      const float zero = vuDegrees(VU_ZERO), first = vuDegrees(0), last = vuDegrees(1);
      arc(180, 180, R, 1.5f, first, zero - first, scale);
      arc(180, 180, R + 2, 5, zero, last - zero, red);
      static const int8_t marks[] = {-20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3};
      for (const int db : marks) {
        const float a = vuDegrees(powf(10, (db - 3) / 20.0f)) * 0.0174533f, sn = sinf(a), cs = cosf(a);
        const bool named = db < -2 || db == 0 || db == 3;
        const uint16_t ink = db < 0 ? scale : red;
        stroke(180 + R * sn, 180 - R * cs, 180 + (R + (named ? 8 : 5)) * sn, 180 - (R + (named ? 8 : 5)) * cs, named ? 0.9f : 0.6f, ink);
        if (!named) continue;
        char t[8];
        snprintf(t, sizeof t, db > 0 ? "+%d" : "%d", db < 0 ? -db : db);
        text(kFine, lroundf(180 + (R + 18) * sn - width(kFine, t) / 2.0f), lroundf(180 - (R + 18) * cs) + 4, t, ink);
      }
      centered(kSmall, 112, "VU", rgb(110, 112, 122));
      const float a = vuDegrees(needle) * 0.0174533f, sn = sinf(a), cs = cosf(a);
constexpr int BLADE = 10, FROM = 40, TIP = R + 3;  // a blade: wide at the pivot, fine at the tip, which reaches the scale
      auto blade = [&](float dx, float dy, uint16_t ink) {
        for (int k = 0; k < BLADE; k++) {
          const float r0 = FROM + (TIP - FROM) * k / (float)BLADE, r1 = FROM + (TIP - FROM) * (k + 1) / (float)BLADE;
          stroke(180 + dx + r0 * sn, 180 + dy - r0 * cs, 180 + dx + r1 * sn, 180 + dy - r1 * cs, 3.4f - 2.6f * (k + 0.5f) / BLADE, ink);
        }
      };
      blade(3, 4, rgb(34, 24, 16));  // its shadow on the face
      blade(0, 0, rgb(255, 138, 30));
    } else {
      arc(180, 180, MIC_RADIUS + 10, 1, 0, 360, rgb(62, 63, 72));
    }
    roundButton(180, 180, MIC_RADIUS, color);
    iconCentred(state == 2 ? 0xf00c : state == 3 ? 0xf071 : 0xf130, 180, 180, state == 3 ? red : INK, 1.05f);
  }
  void memo(int state, int seconds, float needle, int count, int freeMinutes, const char *note, int headphones = 0) {
    clear();
    const uint16_t red = rgb(255, 107, 107);
    microphone(state, needle);
    if (state == 1) centered(kTiny, 258, "Recording", red);
    else centered(kSmall, 62, state == 2 ? "Saved" : state == 3 ? "Can't record" : "Voice memo", state == 2 ? MINT : state == 3 ? red : GREY);
    char t[16];
    if (state == 3) {
      centered(kTiny, 292, note, GREY);
    } else {
      snprintf(t, sizeof t, "%d:%02d", seconds / 60, seconds % 60);
      if (state == 1 || state == 2) centered(kMedium, 294, t, WHITE);
      else centered(kSmall, 292, "Hold to record", GREY);
    }
    snprintf(t, sizeof t, count == 1 ? "1 memo" : "%d memos", count);
    char foot[40];
    snprintf(foot, sizeof foot, "%s · %d min left", t, freeMinutes);
    if (headphones > 0) {  // for a moment after the ring is turned
      snprintf(foot, sizeof foot, "%s %d%%", onSpeaker ? "Speaker" : "Headphones", headphones);
      arcText(kTiny, 172, 0, foot, MINT);
    } else {
      arcText(kTiny, 172, 0, foot, rgb(110, 110, 120));  // along the bottom edge
    }
  }

  // The memos as a list of pills like the networks: when it was made and how long it is. Names are made by memoTitle.
  void memoList(float selected, const char *const *titles, const int *seconds, int count, int headphones = 0, float reveal = 0) {
    clear();
    if (!count) return message("No memos yet");
    centered(kTiny, 40, "Voice memos", GREY);
    (void)headphones;
    for (int i = 0; i < count; i++) {
      const float away = rowAway(i, selected, count);
      if (away > 2.4f) continue;
      auto between = [&](float at0, float at1, float at2) { return away < 1 ? at0 + (at1 - at0) * away : at1 + (at2 - at1) * (away - 1); };
      const int full = between(296, 256, 180), h = between(60, 50, 42), cy = rowMiddle(i, selected);
      const bool middle = away < 0.5f;
      const float slide = middle ? reveal : 0;  // swiped sideways: the pill gives way to a delete button
      const int w = full, under = (SCREEN - full) / 2, x0 = under - lroundf(slide * MEMO_DELETE_ROOM);
      const uint16_t fill = away < 1 ? mix(CARD, SOFT_GREY, (int)(255 * fmaxf(0, 1 - away * 1.6f))) : mix(CARD, 0, (int)(255 * fminf(1, (away - 1) / 1.4f)));
      const uint16_t ink = away < 0.3f ? INK : away < 1.5f ? WHITE : GREY;
      if (slide > 0.01f) {  // the layer underneath, red with a trash can; the memo is the layer on top, sliding off it
        box(under, cy - h / 2, full, h, h / 2, rgb(255, 107, 107));
        iconCentred(0xf1f8, MEMO_DELETE_X, cy, WHITE, 0.62f);
      }
      box(x0, cy - h / 2, w, h, h / 2, fill);
      char length[12];
      snprintf(length, sizeof length, "%d:%02d", seconds[i] / 60, seconds[i] % 60);
      const int lw = width(kTiny, length), left = x0 + h / 2;
      text(kTiny, x0 + w - h / 2 - lw + 4, cy + 6, length, away < 0.3f ? INK : GREY);
      const Font &f = middle ? kSmall : kTiny;
      const int room = w - h - lw - 18, wide = width(f, titles[i]);
      ticker(f, left + (wide < room ? wide : room) / 2, cy + (middle ? 8 : 6), titles[i], room, ink, middle);
    }
  }

  // The delete button that a swipe reveals on the middle memo.
  static bool memoDeleteHit(int x, int y) { return x >= MEMO_DELETE_X - 28 && abs(y - 180) < 30; }

  // A memo playing: a ring that fills as it plays, its time, and the volume for a moment after it changes (volume: 0 for not shown).
  void memoPlayer(const char *title, int position, int length, bool playing, int volume) {
    clear();
    const uint16_t color = LAVENDER;
    centered(kTiny, 54, title, GREY);
    arc(180, MEMO_CY, MEMO_RADIUS + 14, 4, 0, 360, TRACK);
    if (length > 0) arc(180, MEMO_CY, MEMO_RADIUS + 14, 4, 0, 360.0f * fminf(1.0f, (float)position / length), color);
    roundButton(180, MEMO_CY, MEMO_RADIUS, color);
    iconCentred(playing ? 0xf04c : 0xf04b, 180 + (playing ? 0 : 5), MEMO_CY, INK, 1.7f);
    char t[24];
    snprintf(t, sizeof t, "%d:%02d / %d:%02d", position / 60, position % 60, length / 60, length % 60);
    centered(kSmall, 292, t, WHITE);
    (void)volume;
  }

  // Which setting a touch is on (its pill), or -1.
  static int settingsHit(int y, int selected) {
    const int i = selected + (int)lroundf((y - 180) / (float)SETTING_STEP);
    return i >= 0 && i < SETTING_COUNT && abs(y - (180 + (i - selected) * SETTING_STEP)) < 30 ? i : -1;
  }

  // A touchpad over nearly the whole screen: slide to move the pointer, tap to click. The knob is the wheel.
  // The keyboard button on the touchpad: only a tap on it opens the keyboard, a slide from it still moves the pointer.
  static constexpr int PAD_KEY_Y = 240;
  static bool padKeyHit(int x, int y) { return hypotf(x - 180, y - PAD_KEY_Y) < 34; }
  void scroll(bool keyPressed = false) {
    clear();
    disc(180, 180, PAD_RADIUS - 2, rgb(22, 24, 30));
    arc(180, 180, PAD_RADIUS - 1, 2, 0, 360, rgb(96, 100, 112));  // the edge of the active area
    centered(kSmall, 150, "Touchpad", GREY);
    centered(kTiny, 178, "tap to click", rgb(110, 110, 120));
    disc(180, PAD_KEY_Y, keyPressed ? 25 : 27, keyPressed ? LAVENDER : mix(CARD, WHITE, 40));  // a press shows on the button at once
    iconCentred(0xf11c, 180, PAD_KEY_Y, keyPressed ? INK : WHITE, 0.62f);
  }


  void message(const char *text) {
    clear();
    centered(kMedium, 188, text, GREY);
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
    pressSlice(fills, DICE);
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
  static int diceHit(int x, int y) { return sliceHit(x, y, DICE); }

  // Which of n slices, clockwise from the top; n for the middle, -1 outside.
  static int sliceHit(int x, int y, int n) {
    const float dx = x - 180, dy = y - 180, r = sqrtf(dx * dx + dy * dy);
    if (r < SLICE_INNER) return n;
    if (r > SLICE_OUTER + 12) return -1;
    float a = atan2f(dx, -dy) / 6.28319f;
    if (a < 0) a += 1;
    return (int)(a * n) % n;
  }

  // n equal slices (up to 7) with a hole in the middle, a gap between them and soft corners.
  // The shape is worked out once for each n and kept as runs of whole pixels and single edge pixels.
  void slices(const uint16_t *fills, int n = DICE) {
    struct Run { uint16_t y, x, length, slice; };
    struct Edge { uint32_t at : 17, slice : 4, coverage : 8; };
    static std::vector<Run> runsFor[13];
    static std::vector<Edge> edgesFor[13];
    std::vector<Run> &runs = runsFor[n];
    std::vector<Edge> &edges = edgesFor[n];
    if (runs.empty()) shapeSlices(runs, edges, n);
    if (rec) {
      struct { uint16_t at[13]; } kept = {};
      memcpy(kept.at, fills, n * sizeof *fills);
      return rec->add(180 - SLICE_OUTER - 1, 180 - SLICE_OUTER - 1, 180 + SLICE_OUTER, 180 + SLICE_OUTER, hashOf(8, n, kept), [=](Ui &u) { u.slices(kept.at, n); });
    }
    for (const Run &run : runs) {
      if (run.y < top) continue;
      if (run.y >= bottom) break;
      uint16_t *p = fb + run.y * wide;
      const uint16_t fill = fills[run.slice];
      const int end = least(run.x + run.length, right);
      for (int i = most(run.x, left); i < end; i++) p[i] = fill;
    }
    for (const Edge &e : edges) {
      const int y = e.at / SCREEN, x = e.at % SCREEN;
      if (y >= bottom) break;
      if (y < top || x < left || x >= right) continue;
      uint16_t &p = fb[y * wide + x];
      p = mix(p, fills[e.slice], e.coverage);
    }
  }

  template <class Runs, class Edges>
  static void shapeSlices(Runs &runs, Edges &edges, int n) {
    constexpr float ROUND = 12, GAP = 3;  // GAP = half the space between two
    constexpr float solidIn = (SLICE_INNER + ROUND) * (SLICE_INNER + ROUND), solidOut = (SLICE_OUTER - ROUND) * (SLICE_OUTER - ROUND);
    constexpr float in2 = (SLICE_INNER - 1) * (SLICE_INNER - 1), out2 = (SLICE_OUTER + 1) * (SLICE_OUTER + 1);
    for (int y = 180 - SLICE_OUTER - 1; y <= 180 + SLICE_OUTER; y++) {
      for (int x = 180 - SLICE_OUTER - 1; x <= 180 + SLICE_OUTER; x++) {
        const float dx = x + 0.5f - 180, dy = y + 0.5f - 180, d2 = dx * dx + dy * dy;
        if (d2 < in2 || d2 > out2) continue;
        // The slice, and how far from the two lines that bound it (each at a whole number of slice widths from the top).
        const float step = 6.28319f / n;
        float angle = atan2f(dx, -dy);
        if (angle < 0) angle += 6.28319f;
        const int slice = (int)(angle / step) % n;
        auto from = [&](float turn) { return fabsf(dx * cosf(turn) + dy * sinf(turn)); };
        const float side = fminf(from(slice * step), from((slice + 1) * step)) - GAP - ROUND;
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
  void media(const char *title, const char *artist, bool playing, int seconds, int length, bool canSeek, bool live = false) {
    clear();
    const bool idle = !title[0];  // nothing playing: the buttons stay, to start something
    const uint16_t pink = rgb(255, 170, 200);
    if (idle) centered(kMedium, 130, "Nothing playing", GREY);
    if (!idle) {
      const int lines = songTitle(88, 106, 32, title, 250, 262);
      ticker(kSmall, 180, lines > 1 ? 150 : 140, artist, 262, GREY);
    }
    for (int side = -1; side <= 1; side += 2) {
      const int x = 180 + side * 84;
      roundButton(x, MEDIA_BUTTONS_Y, 27, TRACK);
      triangle(x - side * 2, MEDIA_BUTTONS_Y, 8, side, WHITE);
      stroke(x + side * 9, MEDIA_BUTTONS_Y - 7, x + side * 9, MEDIA_BUTTONS_Y + 7, 1.5f, WHITE);
    }
    roundButton(180, MEDIA_BUTTONS_Y, 38, pink);
    if (playing) {
      stroke(172, MEDIA_BUTTONS_Y - 10, 172, MEDIA_BUTTONS_Y + 10, 3.5f, INK);
      stroke(188, MEDIA_BUTTONS_Y - 10, 188, MEDIA_BUTTONS_Y + 10, 3.5f, INK);
    } else {
      triangle(182, MEDIA_BUTTONS_Y, 12, 1, INK);
    }
    if (idle || seconds < 0) return;
    progress(90, 270, 180, 6, seconds, length, pink, false);  // only shows how far, it cannot be turned
    position(304, kSmall, seconds, length, 236, 0, live);
  }

  // The scrub screen: the cover if there is one, how far into the track, and a turn of the knob moves it.
  void scrub(const char *title, const char *artist, int seconds, int length, bool canSeek, const Art *art, bool live = false) {
    clear();
    const uint16_t pink = rgb(255, 170, 200);
    const int shown = seconds < 0 ? 0 : seconds;
    arc(180, 180, SCRUB_RING, 8, 0, 360, TRACK);  // the ring round the edge is the track: drag it, or turn the knob
    if (length > 0) {
      const float at = 360.0f * (shown < length ? shown : length) / length;
      if (at > 0) arc(180, 180, SCRUB_RING, 8, 0, at, pink);
      if (canSeek) {
        const float x = 180 + SCRUB_RING * sinf(at / 57.29578f), y = 180 - SCRUB_RING * cosf(at / 57.29578f);
        disc(x, y, 13, 0);
        disc(x, y, 10, pink);
      }
    }
    if (art && art->pixels) {
      blit(*art, (SCREEN - art->w) / 2, 44 + (128 - art->h) / 2, 12);
      ticker(kSmall, 180, 204, title, 250, WHITE);
      ticker(kTiny, 180, 226, artist, 250, GREY);
    } else {
      const int lines = songTitle(92, 118, 34, title, 222, 254);
      ticker(kMedium, 180, lines > 1 ? 168 : 160, artist, 254, GREY);
    }
    position(284, kMedium, shown, length, 236, 8, live);  // lifted a little if it wraps, to clear the hint
    centered(kTiny, 316, canSeek ? "Turn or drag" : "Can't scrub", GREY);
  }

  // Where a touch on the scrub screen's ring is, as seconds; -1 when it is not on the ring.
  static constexpr float SCRUB_RING = 168;
  static int scrubTouch(int x, int y, int length) {
    const float dx = x - 180, dy = y - 180;
    if (length <= 0 || dx * dx + dy * dy < 120 * 120) return -1;
    float angle = atan2f(dx, -dy) * 57.29578f;  // from straight up, clockwise
    if (angle < 0) angle += 360;
    return (int)(angle / 360 * length);
  }

  // How far through, as a bar; with a dot on the end when it can be moved.
  void progress(int x, int y, int w, int h, int seconds, int length, uint16_t color, bool dot) {
    box(x, y, w, h, h / 2.0f, TRACK);
    if (length <= 0) return;
    const int filled = (int)((float)w * (seconds < length ? seconds : length) / length);
    if (filled > 0) box(x, y, filled < h ? h : filled, h, h / 2.0f, color);
    if (dot) disc(x + (filled < h / 2 ? h / 2 : filled), y + h / 2.0f, h * 0.95f, color);
  }

  // "1:23 / 4:05" (or "LIVE" / "-2:10" behind the live edge of a stream): the two halves are fixed either side of the slash, so nothing moves as the digits change. When the length is
  // an hour or more and they would not fit side by side, the length wraps to a second line ("/ 2:10:00") under the position.
  void position(int baseline, const Font &f, int seconds, int length, int maxWidth = 236, int wrapLift = 0, bool live = false) {
    char a[12], b[12];
    if (live && length > 0) {  // a stream: there is no end, so it says how far behind the live edge it is
      const int behind = length - seconds;
      if (behind < 6) return centered(f, baseline, "LIVE", rgb(255, 150, 140));
      clockTime(b, sizeof b, behind);
      snprintf(a, sizeof a, "-%s", b);
      return centered(f, baseline, a, WHITE);
    }
    clockTime(a, sizeof a, seconds);
    if (length <= 0) return centered(f, baseline, a, WHITE);
    clockTime(b, sizeof b, length);
    char digit[2] = "0", widest[12];  // the position takes as much room as the widest digits of its form
    for (char d = '1'; d <= '9'; d++) {
      char t[2] = {d, 0};
      if (width(f, t) > width(f, digit)) digit[0] = d;
    }
    int n = 0;
    for (const char *c = b; *c; c++) widest[n++] = *c == ':' ? ':' : digit[0];
    widest[n] = 0;
    const int slash = width(f, "/") / 2;
    if (width(f, widest) * 2 + 16 + slash * 2 > maxWidth) {  // two lines
      centered(f, baseline - 14 - wrapLift, a, WHITE);
      char second[16];
      snprintf(second, sizeof second, "/ %s", b);
      centered(f, baseline + 14 - wrapLift, second, GREY);
      return;
    }
    text(f, SCREEN / 2 - slash - 8 - width(f, a), baseline, a, WHITE);
    text(f, SCREEN / 2 - slash, baseline, "/", GREY);
    text(f, SCREEN / 2 + slash + 8, baseline, b, GREY);
  }

  // A cover image with rounded corners.
  void blit(const Art &a, int x, int y, float radius) {
    if (rec) return rec->borrowed = true, rec->add(x, y, x + a.w - 1, y + a.h - 1, hashBytes(hashOf(9, x, y, radius, a.w, a.h), a.pixels, a.w * a.h * 2), [=](Ui &u) { u.blit(a, x, y, radius); });
    for (int j = most(0, top - y); j < a.h && y + j < bottom; j++) {
      for (int i = most(0, left - x); i < a.w && x + i < right; i++) {
        const float dx = fmaxf(radius - i - 0.5f, i + 0.5f - (a.w - radius)), dy = fmaxf(radius - j - 0.5f, j + 0.5f - (a.h - radius));
        const float coverage = dx > 0 && dy > 0 ? fminf(fmaxf(radius + 0.5f - sqrtf(dx * dx + dy * dy), 0), 1) : 1;
        if (coverage <= 0) continue;
        uint16_t &p = fb[(y + j) * wide + x + i];
        p = coverage >= 1 ? a.pixels[j * a.w + i] : mix(p, a.pixels[j * a.w + i], (int)(coverage * 255));
      }
    }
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

  // Swiped down: the notifications, then buttons for brightness, vibrate, quiet and sleep.
  // scroll: the row at the top. swiped: the one that is moved aside, by reveal (0 to 1).
  static constexpr int NOTE_TOP = 96, NOTE_STEP = 70;  // the middle of the upper card, and down to the next
  static int noteWidth(float row) { return 260 + lroundf(32 * fmaxf(0, fminf(1, row))); }  // as wide as the round screen allows
  static int noteHit(int y, int top, int count) {  // the row under a finger; count is the one that clears them all, -1 none
    for (int row = 0; row < 2; row++)
      if (count && top + row <= count && abs(y - NOTE_TOP - row * NOTE_STEP) < 33) return top + row;
    return -1;
  }
  static bool noteDeleteHit(int x, int row) { return x > (SCREEN + noteWidth(row)) / 2 - MEMO_DELETE_ROOM; }
  void quickPanel(const Note *list, int count, bool vibrate, bool quiet, const char *link = nullptr, LinkKind linkKind = LINK_NONE, int battery = -1, bool external = false, float scroll = 0, int swiped = -1, float reveal = 0) {
    clear();
    if (link) linkLine(link, linkKind, 150);  // inside the battery's ring
    if (!count) centered(kSmall, 132, "No notifications", GREY);
    for (int i = 0; count && i <= count; i++) {  // the last row clears them all
      const float row = i - scroll, out = fmaxf(-row, row - 1);  // two are shown; past them a card shrinks and fades away
      if (out >= 0.8f) continue;
      const float there = out > 0 ? 1 - out / 0.8f : 1;
      auto lit = [&](uint16_t c) { return there < 1 ? mix(0, c, (int)(255 * there)) : c; };
      const int cy = NOTE_TOP + lroundf(row * NOTE_STEP), h = lroundf(64 - 18 * (1 - there));
      if (i == count) {
        const int w = width(kSmall, "Clear all") + 48;
        box((SCREEN - w) / 2, cy - 23, w, 46, 23, lit(CARD));
        centered(kSmall, cy + 7, "Clear all", lit(WHITE));
        continue;
      }
      const int w = noteWidth(row) - lroundf(40 * (1 - there)), under = (SCREEN - w) / 2;
      const float slide = i == swiped ? reveal : 0;  // swiped sideways: the card gives way to a delete button
      const int x = under - lroundf(slide * MEMO_DELETE_ROOM);
      if (slide > 0.01f) {
        box(under, cy - h / 2, w, h, 24, rgb(255, 107, 107));
        iconCentred(0xf1f8, under + w - 26, cy, WHITE, 0.62f);
      }
      box(x, cy - h / 2, w, h, 24, lit(CARD));
      appIcon(list[i], x + 36, cy, 22, there);
      const int room = w - 84 - (list[i].seen ? 0 : 8), wide = width(kSmall, list[i].title);
      ticker(kSmall, x + 70 + (wide < room ? wide : room) / 2, cy + 8, list[i].title, room, lit(list[i].seen ? GREY : WHITE), fabsf(row) < 0.5f);  // the upper one is the one the knob is on
      if (!list[i].seen) disc(x + w - 13, cy, 4, lit(LAVENDER));  // not read yet
    }
    const int top = lroundf(scroll), more = count - top - 2;
    if (const float still = 1 - 5 * fabsf(scroll - top); more > 0 && still > 0) {
      char n[16];
      snprintf(n, sizeof n, "%d more", more);
      centered(kTiny, 216, n, mix(0, GREY, (int)(255 * still)));
    }
    const float on[QUICK_BUTTONS] = {0, switches.where(hashOf("vibrate"), vibrate), switches.where(hashOf("quiet"), quiet), 0};
    for (int i = 0; i < QUICK_BUTTONS; i++) {
      const int cx = QUICK_X[i], cy = QUICK_Y;
      const uint16_t ink = mix(WHITE, INK, (int)(255 * on[i])), full = mix(TRACK, LAVENDER, (int)(255 * on[i]));
      const uint16_t back = mix(full, 0, (int)(PRESSED_DARKER * (pressY >= 0 && hypotf(pressX - cx, pressY - cy) <= 35 ? press : 0)));  // the moon is cut out with it
      roundButton(cx, cy, 29, full);
      if (i == 0) {  // a sun
        disc(cx, cy, 7, ink);
        for (int k = 0; k < 8; k++) {
          const float a = k * 0.785398f, s = sinf(a), c = cosf(a);
          stroke(cx + 12 * s, cy - 12 * c, cx + 16 * s, cy - 16 * c, 1.5f, ink);
        }
      } else if (i == 1) {  // a phone shaking
        box(cx - 7, cy - 12, 14, 24, 4, ink);
        for (int side = -1; side <= 1; side += 2) stroke(cx + side * 14, cy - 7, cx + side * 14, cy + 7, 1.5f, ink);
      } else if (i == 2) {  // a moon
        disc(cx - 1, cy, 13, ink);
        disc(cx + 6, cy - 5, 11, back);
      } else {  // the power sign: sleep
        arc(cx, cy + 1, 11.5f, 3, 38, 284, ink);
        stroke(cx, cy - 13, cx, cy - 2, 1.5f, ink);
      }
    }
    batteryRing(battery, external);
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
    button(OK_X, OK_Y, OK_W, OK_H, OK_H / 2, color);
    centered(kSmall, OK_Y + 40, "OK", INK);
  }

  static bool okHit(int x, int y) { return x > OK_X - 16 && x < OK_X + OK_W + 16 && y > OK_Y - 16 && y < OK_Y + OK_H + 24; }

  // A button of quickPanel, or -1.
  static int quickHit(int x, int y) {
    for (int i = 0; i < QUICK_BUTTONS; i++)
      if (abs(x - QUICK_X[i]) < 33 && abs(y - QUICK_Y) < 40) return i;
    return -1;
  }

  // The pages that are shown as slices like the dice, the one the knob is on lit and its name in the middle. pages lists the ones shown
  // (the rest are hidden for now, such as the PC ones with no computer connected); selected is a page, not a slice.
  struct RadialDrag {  // a shortcut being dragged to another's place
    int page = -1, over = -1;  // which, and the slice it would go to
    float grown = 0;  // 0 to 1: it is larger while it is held
    float x[PAGE_COUNT] = {}, y[PAGE_COUNT] = {};  // where every icon is now, by page
  };
  static void radialPlace(int i, int n, float &x, float &y) {
    const float a = (i + 0.5f) * 6.28319f / n;
    x = 180 + 110 * sinf(a), y = 180 - 110 * cosf(a);
  }
  void radial(int selected, const int *pages = nullptr, int n = PAGE_COUNT, const RadialDrag *drag = nullptr) {
    const char *const names[PAGE_COUNT] = {"Home", "PC stats", "Scroll", "Now playing", "Dice", "Voice memo", "Camera", agentName, "Settings"};
    static const int all[PAGE_COUNT] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    if (!pages) pages = all;
    clear();
    uint16_t fills[PAGE_COUNT];
    for (int i = 0; i < n; i++) fills[i] = mix(CARD, pageColor(pages[i]), (int)(70 * switches.where(hashOf("menu", pages[i]), pages[i] == selected)));
    if (drag)  // while one is held only the place it would go to is lit
      for (int i = 0; i < n; i++) fills[i] = i == drag->over ? mix(CARD, LAVENDER, 110) : mix(0, CARD, 130);
    if (!drag) pressSlice(fills, n);
    slices(fills, n);
    for (int i = 0; i < n; i++) {
      float x, y;
      radialPlace(i, n, x, y);
      if (drag) x = drag->x[pages[i]], y = drag->y[pages[i]];
      if (!drag || pages[i] != drag->page) pageIcon(pages[i], lroundf(x), lroundf(y));
    }
    if (drag) {
      const int x = lroundf(drag->x[drag->page]), y = lroundf(drag->y[drag->page]);
      const float k = 1 + 0.3f * drag->grown;
      const int held = lroundf(33 * k + 5 * drag->grown);
      shadow(x - held, y - held, 2 * held, 2 * held, held, 18, 0.7f * drag->grown);
      disc(x, y, 33 * k + 5 * drag->grown, WHITE);
      pageIcon(drag->page, x, y, k);
      selected = drag->page;
    }
    // its name, in as many lines as it needs, their capitals and all between them level with the middle of the screen
    constexpr int STEP = 26, ROOM = 3;
    Line lines[ROOM];
    const int count = wrap(kSmall, names[selected], 100, lines, ROOM, 0);
    const Glyph *capital = find(kSmall, 'H');
    const int top = 180 + ((capital ? capital->h : 18) - (count - 1) * STEP) / 2;  // the first line's baseline
    for (int i = 0; i < count; i++) {
      char line[24];
      snprintf(line, sizeof line, "%.*s", (int)lines[i].bytes, lines[i].start);
      centered(kSmall, top + i * STEP, line, WHITE);
    }
  }

  // Which slice, of the n shown, clockwise from the top; n for the middle, -1 outside.
  static int radialHit(int x, int y, int n = PAGE_COUNT) {
    return sliceHit(x, y, n);
  }

  static uint16_t pageColor(int page) {
    static const uint16_t fills[PAGE_COUNT] = {LAVENDER, MINT, SKY_BLUE, rgb(255, 170, 200), MINT, rgb(255, 140, 140), rgb(255, 224, 130), CORAL, rgb(255, 196, 140)};
    return page == PAGE_CLAUDE ? agentColor : fills[page];
  }

  void pageIcon(int page, int x, int y, float k = 1) {
    const uint16_t fill = pageColor(page);
    disc(x, y, 33 * k, fill);
    switch (page) {
      case PAGE_HOME:  // a house
        iconCentred(0xf015, x, y, INK, 0.72f * k);
        break;
      case PAGE_STATS:
        for (int i = 0; i < 3; i++) stroke(x + (- 12 + i * 12) * k, y + (12) * k, x + (- 12 + i * 12) * k, y + (2 - (i == 1 ? 14 : i * 4)) * k, 3.2f * k, INK);
        break;
      case PAGE_SCROLL:
        box(lroundf(x + (- 11) * k), lroundf(y + (- 17) * k), lroundf(22 * k), lroundf(34 * k), lroundf(11 * k), INK);
        box(lroundf(x + (- 8) * k), lroundf(y + (- 14) * k), lroundf(16 * k), lroundf(28 * k), lroundf(8 * k), fill);
        stroke(x, y + (- 8) * k, x, y + (- 3) * k, 1.8f * k, INK);
        break;
      case PAGE_DICE:
        box(lroundf(x + (- 15) * k), lroundf(y + (- 15) * k), lroundf(30 * k), lroundf(30 * k), lroundf(7 * k), INK);
        for (int i = -1; i <= 1; i++) disc(x + (i * 8) * k, y + (i * 8) * k, 2.8f * k, fill);
        for (int i = -1; i <= 1; i += 2) disc(x + (i * 8) * k, y + (- i * 8) * k, 2.8f * k, fill);
        break;
      case PAGE_MEMO:  // a microphone
        iconCentred(0xf130, x, y, INK, 0.7f * k);
        break;
      case PAGE_SETTINGS:  // a gear
        for (int i = 0; i < 8; i++) {  // eight short teeth round a ring with a wide hole
          const float a = i * 0.7854f;
          stroke(x + (11 * sinf(a)) * k, y + (- 11 * cosf(a)) * k, x + (15.5f * sinf(a)) * k, y + (- 15.5f * cosf(a)) * k, 2.1f * k, INK);
        }
        disc(x, y, 12.5f * k, INK);
        disc(x, y, 7.5f * k, fill);
        break;
      case PAGE_CLAUDE:
        if (agentPrompt) {  // a prompt: >_
          stroke(x - 13 * k, y - 10 * k, x - 3 * k, y, 2.4f * k, INK);
          stroke(x - 3 * k, y, x - 13 * k, y + 10 * k, 2.4f * k, INK);
          stroke(x + 2 * k, y + 11 * k, x + 14 * k, y + 11 * k, 2.4f * k, INK);
          break;
        }
        // rays
        for (int i = 0; i < 6; i++) {
          const float a = i * 0.5236f, c = 15 * cosf(a), d = 15 * sinf(a);
          stroke(x + (- c) * k, y + (- d) * k, x + (c) * k, y + (d) * k, 1.9f * k, INK);
        }
        break;
      case PAGE_CAMERA:  // a camera: a body with a lens
        box(lroundf(x + (- 16) * k), lroundf(y + (- 10) * k), lroundf(32 * k), lroundf(24 * k), lroundf(6 * k), INK);
        box(lroundf(x + (- 7) * k), lroundf(y + (- 15) * k), lroundf(14 * k), lroundf(8 * k), lroundf(3 * k), INK);
        disc(x, y + (2) * k, 8 * k, fill);
        disc(x, y + (2) * k, 4.5f * k, INK);
        break;
      case PAGE_MEDIA:  // a note
        disc(x + (- 8) * k, y + (11) * k, 6 * k, INK);
        disc(x + (9) * k, y + (7) * k, 6 * k, INK);
        stroke(x + (- 3.5f) * k, y + (10) * k, x + (- 3.5f) * k, y + (- 12) * k, 1.8f * k, INK);
        stroke(x + (13.5f) * k, y + (6) * k, x + (13.5f) * k, y + (- 16) * k, 1.8f * k, INK);
        stroke(x + (- 3) * k, y + (- 11) * k, x + (13) * k, y + (- 15) * k, 3 * k, INK);
        break;
    }
  }

  // Drawing primitives.
  void clear() {
    if (rec) return rec->add(0, 0, SCREEN - 1, SCREEN - 1, 7, [](Ui &u) { u.clear(); });
    for (int y = top; y < bottom; y++) memset(fb + y * wide + left, 0, (right - left) * sizeof(uint16_t));
  }

 private:
  uint16_t *fb;
  int wide = SCREEN;  // pixels from one row of it to the next
  Recorder *rec = nullptr;
  static constexpr int FADE = 14;
  int fadeFrom = 0, fadeTo = 0;
  int left = 0, top = 0, right = SCREEN, bottom = SCREEN;  // where drawing is allowed; right and bottom are the first not
  static int most(int a, int b) { return a > b ? a : b; }
  static int least(int a, int b) { return a < b ? a : b; }
  static int down(float v) { return (int)(v + 1024) - 1024; }  // rounded down; much quicker than floorf here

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
    if (rec) return rec->addRing(cx, cy, radius, thick / 2, startDeg, sweepDeg, color, [=](Ui &u) { u.arc(cx, cy, radius, thick, startDeg, sweepDeg, color); });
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
    const float sx = x0 - cx, sy = y0 - cy, ex = x1 - cx, ey = y1 - cy;  // towards the two ends
    auto covers = [&](float dx, float dy) {  // between the ends, clockwise
      const bool afterStart = sx * dy - sy * dx >= 0, beforeEnd = dx * ey - dy * ex >= 0;
      return sweepDeg <= 180 ? afterStart && beforeEnd : afterStart || beforeEnd;
    };
    const int first = most(fmaxf(0, cy - outer), top), last = least(fminf(SCREEN - 1, cy + outer), bottom - 1);
    for (int y = first; y <= last; y++) {
      const float dy = y - cy;
      const float reach = sqrtf(fmaxf(0, outer * outer - dy * dy));
      const float hole = fabsf(dy) < inner ? sqrtf(inner * inner - dy * dy) : 0;
      const int end = least(fminf(SCREEN - 1, cx + reach + 1), right - 1);
      for (int x = most(fmaxf(0, cx - reach), left); x <= end; x++) {
        float dx = x - cx, d2 = dx * dx + dy * dy;
        if (hole > 2 && dx > -hole + 1 && dx < hole - 1) {  // jump over the inside
          x = (int)(cx + hole - 1);
          continue;
        }
        if (d2 > outer * outer || d2 < inner * inner) continue;
        const bool inside = d2 > solidInner && d2 < solidOuter;  // no square root needed
        float distance = inside ? 0 : fabsf(sqrtf(d2) - radius);
        if (inside && sweepDeg >= 360) {
          fb[y * wide + x] = color;
          continue;
        }
        if (sweepDeg < 360) {
          if (!covers(dx, dy)) distance = fminf(hypotf(x - x0, y - y0), hypotf(x - x1, y - y1));
        }
        blend(x, y, color, half + 0.5f - distance);
      }
    }
  }

  void blend(int x, int y, uint16_t color, float coverage) {
    if (coverage <= 0 || x < left || y < top || x >= right || y >= bottom) return;
    uint16_t &px = fb[y * wide + x];
    px = coverage >= 1 ? color : mix(px, color, (int)(coverage * 255));
  }

  void disc(float cx, float cy, float radius, uint16_t color) { stroke(cx, cy, cx, cy, radius, color); }

  // The soft shadow of a rounded rectangle, a little below it. Drawn before what casts it.
  void shadow(int x, int y, int w, int h, float radius, int spread, float strength) {
    const int down = spread / 3, x0 = most(0, x - spread), y0 = most(0, y + down - spread), x1 = least(SCREEN - 1, x + w - 1 + spread), y1 = least(SCREEN - 1, y + down + h - 1 + spread);
    if (x1 < x0 || y1 < y0) return;
    if (rec) return rec->add(x0, y0, x1, y1, hashOf(22, x, y, w, h, radius, spread, strength), [=](Ui &u) { u.shadow(x, y, w, h, radius, spread, strength); });
    const float cx = x + w / 2.0f, cy = y + down + h / 2.0f, hw = w / 2.0f - radius, hh = h / 2.0f - radius;
    for (int j = most(y0, top); j <= y1 && j < bottom; j++) {
      uint16_t *row = fb + j * wide;
      const float dy = fmaxf(fabsf(j + 0.5f - cy) - hh, 0);
      for (int i = most(x0, left); i <= x1 && i < right; i++) {
        if (!row[i]) continue;  // black already
        const float dx = fmaxf(fabsf(i + 0.5f - cx) - hw, 0), out = sqrtf(dx * dx + dy * dy) - radius;
        if (out >= spread) continue;
        const float k = out <= 0 ? 1 : 1 - out / spread;
        row[i] = mix(row[i], 0, (int)(255 * strength * k * k));
      }
    }
  }

  // Rounded rectangle, inside the screen.
  void box(int x, int y, int w, int h, float radius, uint16_t color) {
    if (rec) return rec->add(x, y, x + w - 1, y + h - 1, hashOf(10, x, y, w, h, radius, color), [=](Ui &u) { u.box(x, y, w, h, radius, color); });
    for (int j = most(0, top - y); j < h && y + j < bottom; j++) {
      uint16_t *row = fb + (y + j) * wide + x;
      const float dy = fmaxf(radius - j - 0.5f, j + 0.5f - (h - radius));
      int edge = 0, solid = 0;  // from where there is something, and from where it is whole
      if (dy > 0) {
        const float out2 = (radius + 0.5f) * (radius + 0.5f) - dy * dy, in2 = radius > 0.5f ? (radius - 0.5f) * (radius - 0.5f) - dy * dy : -1;
        if (out2 <= 0) continue;
        edge = most(0, (int)(radius - 0.5f - sqrtf(out2)) - 1);
        solid = least((int)ceilf(radius), in2 > 0 ? (int)(radius - 0.5f - sqrtf(in2)) + 2 : (int)ceilf(radius));
      }
      fill(row, most(solid, left - x), least(w - solid, right - x), color);
      for (int i = edge; i < solid; i++) {
        const float dx = radius - i - 0.5f, coverage = dx > 0 ? radius + 0.5f - sqrtf(dx * dx + dy * dy) : 1;
        blend(x + i, y + j, color, coverage);
        blend(x + w - 1 - i, y + j, color, coverage);
      }
    }
  }
  static void fill(uint16_t *row, int from, int to, uint16_t color) {  // two pixels at a time
    if (from < to && (uintptr_t)(row + from) & 2) row[from++] = color;
    const uint32_t two = color | (uint32_t)color << 16;
    for (; from + 1 < to; from += 2) *(uint32_t *)(row + from) = two;
    if (from < to) row[from] = color;
  }

  void pill(int cy, const char *label, uint16_t fill, uint16_t ink) {
    int w = width(kTiny, label) + 32;
    box((SCREEN - w) / 2, cy - 17, w, 34, 17, fill);
    centered(kTiny, cy + 6, label, ink);
  }

  // Volume dial: open at the bottom, with a handle at the level.
  void dial(float percent, uint16_t color) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    float at = 270.0f * percent / 100, a = (225 + at) / 57.29578f;
    arc(180, 180, 160, 14, 225, 270, TRACK);
    arc(180, 180, 160, 14, 225, at, color);
    float x = 180 + 160 * sinf(a), y = 180 - 160 * cosf(a);
    disc(x, y, 15, 0);
    disc(x, y, 10, color);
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
    if (code >= 32 && (int)code - 32 < f.count && f.glyphs[code - 32].code == code) return &f.glyphs[code - 32];  // the usual letters are in order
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

  // The box round what a text draws at k times its size, from where it starts; false if that is nothing.
  static bool textBounds(const Font &f, const char *s, float k, int &x0, int &y0, int &x1, int &y1) {
    float pen = 0, l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
    while (*s) {
      const Glyph *g = find(f, next(s));
      if (!g) continue;
      if (g->w && g->h) l = fminf(l, pen + g->ox * k), r = fmaxf(r, pen + (g->ox + g->w) * k), t = fminf(t, g->oy * k), b = fmaxf(b, (g->oy + g->h) * k);
      pen += g->advance * k;
    }
    x0 = (int)floorf(l) - 2, y0 = (int)floorf(t) - 2, x1 = (int)ceilf(r) + 2, y1 = (int)ceilf(b) + 2;
    return r > l;
  }

  void text(const Font &f, int x, int baseline, const char *s, uint16_t color) {
    if (rec) {
      const char *kept = rec->keep(s);
      const Font *font = &f;
      int x0, y0, x1, y1;
      if (kept && textBounds(f, s, 1, x0, y0, x1, y1)) rec->add(x + x0, baseline + y0, x + x1, baseline + y1, hashOf(11, font, x, baseline, s, color), [=](Ui &u) { u.text(*font, x, baseline, kept, color); });
      return;
    }
    while (*s) {
      const Glyph *g = find(f, next(s));
      if (!g) continue;
      const int above = baseline + g->oy;
      for (int j = most(0, top - above); j < g->h && above + j < bottom && x + g->ox < right && x + g->ox + g->w > left; j++) {
        for (int i = 0; i < g->w; i++) {
          int px = x + g->ox + i, py = baseline + g->oy + j;
          int a = f.data[g->offset + j * g->w + i];
          if (!a || px < left || px >= right) continue;
          if (fadeTo) {  // text that runs through a gap: thinner towards its ends
            const int in = px - fadeFrom < fadeTo - px ? px - fadeFrom : fadeTo - px;
            if (in < FADE) a = a * (in + 1) / (FADE + 1);
          }
          uint16_t &p = fb[py * wide + px];
          p = a == 255 ? color : mix(p, color, a);
        }
      }
      x += g->advance;
    }
  }

  // Text along the bottom of a circle round the middle of the screen, reading left to right with the tops of the letters
  // towards the middle. centre = where its middle is, in radians from straight down, to the right; radius is of the baseline.
  void arcText(const Font &f, float radius, float centre, const char *s, uint16_t color) { alongArc(f, radius, centre, s, color, false); }

  // Text along the top edge, reading left to right, its letters standing on a circle of this radius and pointing outwards; centre is the
  // angle of its middle in radians, 0 at the top and clockwise.
  void arcTextTop(const Font &f, float radius, float centre, const char *s, uint16_t color) { alongArc(f, radius, centre, s, color, true); }

  // Each letter is recorded by itself: only the tiles it is in depend on it, and drawing one of them does not go through the whole text.
  void alongArc(const Font &f, float radius, float centre, const char *s, uint16_t color, bool outwards) {
    float along = -width(f, s) / 2.0f;
    while (*s) {
      const Glyph *g = find(f, next(s));
      if (!g) continue;
      const float u = centre + (along + g->advance / 2.0f) / radius, su = sinf(u), cu = cosf(u);
      arcLetter(f, g, 180 + radius * su, outwards ? 180 - radius * cu : 180 + radius * cu, outwards ? su : -su, cu, color);
      along += g->advance;
    }
  }

  // One letter, turned clockwise by the angle with this sine and cosine; the middle of its foot is at gx, gy.
  void arcLetter(const Font &f, const Glyph *g, float gx, float gy, float su, float cu, uint16_t color) {
    if (!g->w || !g->h) return;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;  // its box, turned, and a pixel more for the soft edge
    for (int i = 0; i < 4; i++) {
      const float a = g->ox - g->advance / 2.0f + (i & 1 ? g->w + 1 : -1), b = g->oy + (i & 2 ? g->h + 1 : -1), x = a * cu - b * su, y = a * su + b * cu;
      x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
    }
    const int l = (int)floorf(gx + x0) - 1, t = (int)floorf(gy + y0) - 1, r = (int)ceilf(gx + x1), b = (int)ceilf(gy + y1);
    if (rec) {
      const Font *font = &f;
      rec->add(l, t, r, b, hashOf(12, font, g->offset, gx, gy, su, color), [=](Ui &u) { u.arcLetter(*font, g, gx, gy, su, cu, color); });
      return;
    }
    auto alpha = [&](int i, int j) { return i < 0 || j < 0 || i >= g->w || j >= g->h ? 0 : (int)f.data[g->offset + j * g->w + i]; };
    const int from = most(l, left), to = least(r + 1, right);
    const float w = g->w, h = g->h;
    for (int py = most(t, top); py <= b && py < bottom; py++) {
      const float dx = l + 0.5f - gx, dy = py + 0.5f - gy;  // turned into the letter's own directions, which a step to the right changes by cu and -su
      const float fx0 = dx * cu + dy * su + g->advance / 2.0f - g->ox - 0.5f, fy0 = -dx * su + dy * cu - g->oy - 0.5f;
      for (int px = from; px < to; px++) {
        const float fx = fx0 + (px - l) * cu, fy = fy0 - (px - l) * su;  // the same whichever part of the letter is drawn
        if (fx <= -1 || fy <= -1 || fx >= w || fy >= h) continue;
        const int i = down(fx), j = down(fy);
        const int u0 = alpha(i, j), u1 = alpha(i + 1, j), d0 = alpha(i, j + 1), d1 = alpha(i + 1, j + 1);
        if (!(u0 | u1 | d0 | d1)) continue;
        const float tx = fx - i, ty = fy - j;
        const float a = (u0 * (1 - tx) + u1 * tx) * (1 - ty) + (d0 * (1 - tx) + d1 * tx) * ty;
        if (a < 1) continue;
        uint16_t &p = fb[py * wide + px];
        p = mix(p, color, (int)a);
      }
    }
  }

  // text() drawn at k times its size (smaller, in practice): each pixel looked up between four of the glyph's.
  void textScaled(const Font &f, int x, int baseline, const char *s, uint16_t color, float k) {
    if (rec) {
      const char *kept = rec->keep(s);
      const Font *font = &f;
      int x0, y0, x1, y1;
      if (kept && textBounds(f, s, k, x0, y0, x1, y1)) rec->add(x + x0, baseline + y0, x + x1, baseline + y1, hashOf(14, font, x, baseline, s, color, k), [=](Ui &u) { u.textScaled(*font, x, baseline, kept, color, k); });
      return;
    }
    float pen = x;
    while (*s) {
      const Glyph *g = find(f, next(s));
      if (!g) continue;
      const float gl = pen + g->ox * k, gt = baseline + g->oy * k;
      const uint8_t *data = f.data + g->offset;
      const float step = 1 / k;
      for (int py = most((int)gt - 1, top); py <= (int)(gt + g->h * k) + 1 && py < bottom; py++) {
        const float fy = (py + 0.5f - gt) * step - 0.5f;
        const int j = (int)floorf(fy);
        if (j < -1 || j >= g->h) continue;
        const uint8_t *up = j >= 0 ? data + j * g->w : nullptr, *down = j + 1 < g->h ? data + (j + 1) * g->w : nullptr;
        const int ty = (int)((fy - j) * 256);
        for (int px = most((int)gl - 1, left); px <= (int)(gl + g->w * k) + 1 && px < right; px++) {
          const float fx = (px + 0.5f - gl) * step - 0.5f;
          const int i = (int)(fx + 2) - 2;  // rounded down
          if (i < -1 || i >= g->w) continue;
          const bool l = i >= 0, r = i + 1 < g->w;
          const int u0 = up && l ? up[i] : 0, u1 = up && r ? up[i + 1] : 0, d0 = down && l ? down[i] : 0, d1 = down && r ? down[i + 1] : 0;
          if (!(u0 | u1 | d0 | d1)) continue;
          uint16_t &p = fb[py * wide + px];
          if ((u0 & u1 & d0 & d1) == 255) {
            p = color;
            continue;
          }
          const int tx = (int)((fx - i) * 256);
          const int a = ((u0 * (256 - tx) + u1 * tx) * (256 - ty) + (d0 * (256 - tx) + d1 * tx) * ty) >> 16;
          if (a) p = mix(p, color, a);
        }
      }
      pen += g->advance * k;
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

  // Text in the middle of a button. Too long for it: it stands a moment, then runs to the left, round and round.
  static inline uint32_t tickMs = 0;    // how long the list has stood still
  static inline bool ticking = false;  // something runs: draw again soon
  void ticker(const Font &f, int middle, int baseline, const char *s, int room, uint16_t color, bool runs = true) {  // runs: in a list, only the one that is selected
    const int w = width(f, s);
    if (w <= room) return text(f, middle - w / 2, baseline, s, color);
    constexpr int GAP = 34, STAND = 1400, PER_S = 38;
    const uint32_t cycle = STAND + (w + GAP) * 1000 / PER_S, at = runs ? tickMs % cycle : 0;
    if (runs) ticking = true;
    running(f, middle - room / 2 + 7, baseline, s, room - 7, at < STAND ? 0 : (at - STAND) * PER_S / 1000, w + GAP, color);
  }
  void running(const Font &f, int x, int baseline, const char *s, int room, int gone, int again, uint16_t color) {
    if (rec) {
      const char *kept = rec->keep(s);
      const Font *font = &f;
      int x0, y0, x1, y1;
      if (kept && textBounds(f, s, 1, x0, y0, x1, y1))
        rec->add(x, baseline + y0, x + room, baseline + y1, hashOf(47, font, x, baseline, s, room, gone, color), [=](Ui &u) { u.running(*font, x, baseline, kept, room, gone, again, color); });
      return;
    }
    const int wasLeft = left, wasRight = right;
    left = most(left, x), right = right < x + room ? right : x + room;
    fadeFrom = gone ? x : x - FADE, fadeTo = x + room;  // while it stands its first letter is whole
    if (left < right) text(f, x - gone, baseline, s, color), text(f, x - gone + again, baseline, s, color);
    left = wasLeft, right = wasRight, fadeTo = 0;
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

  // A song's title: one line, or two narrower ones; too long even for two, it runs on one. Returns how many lines.
  int songTitle(int first, int only, int lineHeight, const char *s, int narrow, int wide) {
    if (width(kMedium, s) > wide) {
      int split = 0;  // where the first line ends
      char line[136];
      for (int i = 1; s[i] && i < 128; i++) {
        if (s[i] != ' ') continue;
        memcpy(line, s, i);
        line[i] = 0;
        if (width(kMedium, line) > narrow) break;
        split = i;
      }
      if (split && width(kMedium, s + split + 1) <= narrow) return paragraph(kMedium, first, lineHeight, s, narrow, WHITE);
    }
    ticker(kMedium, 180, only, s, wide, WHITE);
    return 1;
  }

  void centeredAt(const Font &f, int cx, int baseline, const char *s, uint16_t color) {
    text(f, cx - width(f, s) / 2, baseline, s, color);
  }

  // Line with round ends; a dot when both ends are the same point.
  void stroke(float x0, float y0, float x1, float y1, float radius, uint16_t color) {
    if (rec) return rec->add((int)floorf(fminf(x0, x1) - radius - 1), (int)floorf(fminf(y0, y1) - radius - 1), (int)ceilf(fmaxf(x0, x1) + radius + 1), (int)ceilf(fmaxf(y0, y1) + radius + 1), hashOf(15, x0, y0, x1, y1, radius, color), [=](Ui &u) { u.stroke(x0, y0, x1, y1, radius, color); });
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    const float edge2 = (radius + 0.5f) * (radius + 0.5f), solid2 = radius > 0.5f ? (radius - 0.5f) * (radius - 0.5f) : -1;
    const int xa = most((int)(fminf(x0, x1) - radius - 1), left), xb = least((int)(fmaxf(x0, x1) + radius + 2), right - 1);
    const int ya = most((int)(fminf(y0, y1) - radius - 1), top), yb = least((int)(fmaxf(y0, y1) + radius + 2), bottom - 1);
    for (int y = ya; y <= yb; y++) {
      for (int x = xa; x <= xb; x++) {
        float t = len2 > 0 ? fmaxf(0, fminf(1, ((x - x0) * dx + (y - y0) * dy) / len2)) : 0;
        float ex = x - x0 - t * dx, ey = y - y0 - t * dy;
        float d2 = ex * ex + ey * ey;
        if (d2 >= edge2) continue;
        if (d2 <= solid2) fb[y * wide + x] = color;
        else blend(x, y, color, radius + 0.5f - sqrtf(d2));
      }
    }
  }

  // The weather icon (Meteocons, see tools/make_weather.py), about 60 pixels wide at scale 1; the first picture of its loop unless animMs is set.
  // back is not used, dark draws a flat silhouette in ink instead of the colours.
  uint32_t animMs = 0;
  bool iconShadow = false;  // see pictureShadow()
  void icon(int kind, float cx, float cy, float s, uint16_t back, bool dark = false, bool flat = false) {
    (void)back;
    if (kind < 1 || kind > 10) return;
    WeatherArt &art = (flat ? kWeatherFlat : kWeatherLine)[kind - 1];  // flat: the coloured set
    if (!art.color) return;  // not loaded (no card)
    const int N = WEATHER_ART;
    const int frame = iconStep(art, animMs);
    const float f = 1.1f * s, px = cx - art.shiftX * f, py = cy - art.shiftY * f;  // centred by the picture itself, not its frame
    const uint16_t *color = art.color + frame * N * N;
    const uint8_t *alpha = art.alpha + frame * N * N;
    if (iconShadow && !(rec && spriteAt(nullptr, alpha, px + SHADE_FALL, py + SHADE_FALL, f))) pictureShadow(alpha, px, py, f);
    if (dark || !(rec && spriteAt(color, alpha, px, py, f))) iconPicture(color, alpha, px, py, f, dark);
  }

  static int iconStep(const WeatherArt &art, uint32_t ms) { return art.loopMs ? (int)((ms % art.loopMs) * art.frames / art.loopMs) : 0; }
  static int iconStep(int kind, uint32_t ms) { return kind < 1 || kind > 10 ? 0 : iconStep(kWeatherFlat[kind - 1], ms); }

  // Makes one step of a picture's loop, or of its shadow's, that is not there yet; false if all are.
  static bool iconAhead(int kind, float cy, float s, bool shadow) {
    if (kind < 1 || kind > 10) return false;
    const WeatherArt &art = kWeatherFlat[kind - 1];
    if (!art.color) return false;
    const float f = 1.1f * s, px = 180 - art.shiftX * f, py = cy - art.shiftY * f;
    for (int frame = 0; frame < art.frames; frame++) {
      const int from = frame * WEATHER_ART * WEATHER_ART;
      bool made = false;
      if (!sprite(art.color + from, art.alpha + from, px, py, f, made) || made) return made;
      if (shadow && (!sprite(nullptr, art.alpha + from, px + SHADE_FALL, py + SHADE_FALL, f, made) || made)) return made;
    }
    return false;
  }

  // The prepared picture (without colours: its shadow) for this place, made now if need be; none if there is no room for it.
  static const Sprite *sprite(const uint16_t *color, const uint8_t *alpha, float cx, float cy, float f, bool &made) {
    const int wx = down(cx), wy = down(cy);
    const float fx = cx - wx, fy = cy - wy;
    if (const Sprite *s = sprites.find(alpha, !color, f, fx, fy)) return s;
    if (sprites.full()) return nullptr;
    if (!sprites.all && !(sprites.all = (Sprite *)farMemory(Sprites::MOST * sizeof(Sprite)))) return nullptr;
    const float half = color ? WEATHER_ART / 2.0f * f : SHADE * f;
    const int from = (int)floorf(-half), side = (int)ceilf(half) + 2 - from;
    static uint16_t *colors = nullptr;  // the whole square, before it is cut to size
    static uint8_t *covers = nullptr;
    static int room = 0;
    if (side > room) {
      free(colors), free(covers);
      colors = (uint16_t *)farMemory(side * side * 2), covers = (uint8_t *)farMemory(side * side), room = colors && covers ? side : 0;
      if (!room) return nullptr;
    }
    const uint8_t *shade = color ? nullptr : shadeOf(alpha);
    int x0 = side, y0 = side, x1 = 0, y1 = 0;
    for (int y = 0; y < side; y++)
      for (int x = 0; x < side; x++) {
        uint16_t &c = colors[y * side + x];
        const int cover = color ? iconPixel(color, alpha, x + from - fx, y + from - fy, f, c) : shadePixel(shade, x + from - fx, y + from - fy, f);
        covers[y * side + x] = cover;
        if (cover) x0 = least(x0, x), x1 = most(x1, x + 1), y0 = least(y0, y), y1 = most(y1, y + 1);
      }
    const int w = most(x1 - x0, 0), h = most(y1 - y0, 0);
    const size_t size = most(w * h * (color ? 3 : 1), 1);
    uint8_t *kept = (uint8_t *)farMemory(size), *cover = kept + (color ? w * h * 2 : 0);
    if (!kept) return nullptr;
    for (int y = 0; y < h; y++) {
      if (color) memcpy(kept + y * w * 2, colors + (y0 + y) * side + x0, w * 2);
      memcpy(cover + y * w, covers + (y0 + y) * side + x0, w);
    }
    sprites.used += size, made = true;
    Sprite &s = sprites.all[sprites.count++];
    s = {alpha, f, fx, fy, (int16_t)(from + x0), (int16_t)(from + y0), (int16_t)w, (int16_t)h, color ? (const uint16_t *)kept : nullptr, cover};
    return &s;
  }
  bool spriteAt(const uint16_t *color, const uint8_t *alpha, float cx, float cy, float f) {
    bool made = false;
    const Sprite *s = sprite(color, alpha, cx, cy, f, made);
    if (s && s->w) spriteDraw(s, down(cx) + s->x, down(cy) + s->y);
    return s;
  }
  void spriteDraw(const Sprite *s, int x0, int y0) {
    if (rec) return rec->add(x0, y0, x0 + s->w - 1, y0 + s->h - 1, hashOf(24, s->of, !s->color, x0, y0, s->f), [=](Ui &u) { u.spriteDraw(s, x0, y0); });
    const int from = most(x0, left), to = least(x0 + s->w, right);
    for (int y = most(y0, top); y < y0 + s->h && y < bottom; y++) {
      const uint8_t *cover = s->cover + (y - y0) * s->w - x0;
      const uint16_t *color = s->color ? s->color + (y - y0) * s->w - x0 : nullptr;
      uint16_t *p = fb + y * wide;
      for (int x = from; x < to; x++) {
        const int a = cover[x];
        if (a) p[x] = a == 255 && color ? color[x] : mix(p[x], color ? color[x] : 0, a);
      }
    }
  }

  // The coloured picture standing still, what is drawn of it (not its frame) from one row to another and no wider than maxW, with its shadow.
  void iconBetween(int kind, float cx, float from, float to, float maxW) {
    if (kind < 1 || kind > 10) return;
    const WeatherArt &art = kWeatherFlat[kind - 1];
    if (!art.color) return;  // not loaded (no card)
    const int N = WEATHER_ART;
    static int known = 0, x0, y0, x1, y1;  // of the one it was last asked for
    static const uint8_t *of = nullptr;
    if (known != kind || of != art.alpha) {
      known = kind, of = art.alpha, x0 = y0 = N, x1 = y1 = 0;
      for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
          if (art.alpha[y * N + x] > 100) x0 = least(x0, x), x1 = most(x1, x + 1), y0 = least(y0, y), y1 = most(y1, y + 1);
    }
    if (x1 <= x0) return;
    const float f = fminf((to - from) / (y1 - y0), maxW / (x1 - x0));
    const float px = cx + (N / 2.0f - (x0 + x1) / 2.0f) * f, py = from + (N / 2.0f - y0) * f;
    pictureShadow(art.alpha, px, py, f);
    iconPicture(art.color, art.alpha, px, py, f, false);
  }

  // The picture's shape at half its size and blurred, made once for each picture of the loop, then drawn in black.
  // The light comes from the top left, so it falls the same way right and down.
  static constexpr float SHADE_FALL = 6, SHADE_DARK = 0.62f;
  static constexpr int BLUR = 2, SHADE_EDGE = 2 * BLUR + 1, SHADE = WEATHER_ART / 2 + 2 * SHADE_EDGE;
  void pictureShadow(const uint8_t *alpha, float cx, float cy, float f) { shadeDraw(shadeOf(alpha), alpha, cx + SHADE_FALL, cy + SHADE_FALL, f); }
  static const uint8_t *shadeOf(const uint8_t *alpha) {
    static uint8_t shade[SHADE * SHADE];
    static const uint8_t *made = nullptr;
    if (made != alpha) {
      made = alpha;
      memset(shade, 0, sizeof shade);
      for (int y = 0; y < WEATHER_ART / 2; y++)
        for (int x = 0; x < WEATHER_ART / 2; x++) {
          const uint8_t *a = alpha + 2 * y * WEATHER_ART + 2 * x;
          shade[(y + SHADE_EDGE) * SHADE + x + SHADE_EDGE] = (a[0] + a[1] + a[WEATHER_ART] + a[WEATHER_ART + 1]) / 4;
        }
      uint8_t line[SHADE];
      for (int pass = 0; pass < 4; pass++) {  // along the rows and the columns, twice
        const int step = pass & 1 ? SHADE : 1, next = pass & 1 ? 1 : SHADE;
        for (int n = 0; n < SHADE; n++) {
          uint8_t *p = shade + n * next;
          int sum = 0;
          for (int i = 0; i < SHADE; i++) line[i] = p[i * step];
          for (int i = -BLUR; i < SHADE; i++) {
            if (i + BLUR < SHADE) sum += line[i + BLUR];
            if (i - BLUR - 1 >= 0) sum -= line[i - BLUR - 1];
            if (i >= 0) p[i * step] = sum / (2 * BLUR + 1);
          }
        }
      }
    }
    return shade;
  }
  void shadeDraw(const uint8_t *shade, const uint8_t *of, float cx, float cy, float f) {
    const float half = SHADE * f;
    const int x0 = (int)floorf(cx - half), y0 = (int)floorf(cy - half), x1 = (int)ceilf(cx + half), y1 = (int)ceilf(cy + half);
    if (rec) return rec->add(x0, y0, x1, y1, hashOf(23, of, cx, cy, f), [=](Ui &u) { u.shadeDraw(shade, of, cx, cy, f); });
    for (int y = most(y0, top); y <= y1 && y < bottom; y++)
      for (int x = most(x0, left); x <= x1 && x < right; x++)
        if (const int a = shadePixel(shade, x - cx, y - cy, f)) fb[y * wide + x] = mix(fb[y * wide + x], 0, a);
  }
  // How dark the shadow is on the pixel this far from its middle.
  static int shadePixel(const uint8_t *shade, float x, float y, float f) {
    const float sx = (x + 0.5f) / (2 * f) + SHADE / 2.0f - 0.5f, sy = (y + 0.5f) / (2 * f) + SHADE / 2.0f - 0.5f;
    const int i = down(sx), j = down(sy);
    if (i < 0 || i + 1 >= SHADE || j < 0 || j + 1 >= SHADE) return 0;
    const uint8_t *a = shade + j * SHADE + i;
    if (!(a[0] | a[1] | a[SHADE] | a[SHADE + 1])) return 0;
    const float tx = sx - i, ty = sy - j;
    return (int)(((a[0] * (1 - tx) + a[1] * tx) * (1 - ty) + (a[SHADE] * (1 - tx) + a[SHADE + 1] * tx) * ty) * SHADE_DARK);
  }

  void iconPicture(const uint16_t *color, const uint8_t *alpha, float cx, float cy, float f, bool dark) {
    const int N = WEATHER_ART;
    const float half = N / 2.0f * f;
    if (rec) return rec->add((int)floorf(cx - half), (int)floorf(cy - half), (int)ceilf(cx + half), (int)ceilf(cy + half), hashOf(16, color, cx, cy, f, dark), [=](Ui &u) { u.iconPicture(color, alpha, cx, cy, f, dark); });
    const uint16_t silhouette = rgb(18, 16, 26);
    for (int y = most((int)floorf(cy - half), top); y <= (int)ceilf(cy + half) && y < bottom; y++) {
      for (int x = most((int)floorf(cx - half), left); x <= (int)ceilf(cx + half) && x < right; x++) {
        uint16_t px;
        const int cover = iconPixel(color, alpha, x - cx, y - cy, f, px);
        if (!cover) continue;
        if (dark) px = silhouette;
        uint16_t &p = fb[y * wide + x];
        p = cover >= 255 ? px : mix(p, px, cover);
      }
    }
  }
  // The picture's colour on the pixel this far from its middle, and how much of the pixel it covers (0-255).
  static int iconPixel(const uint16_t *color, const uint8_t *alpha, float x, float y, float f, uint16_t &out) {
    const int N = WEATHER_ART;
    const bool soft = f < 0.9f;  // a smaller picture takes four samples a pixel
    const int taps = soft ? 4 : 1;
    float r = 0, g = 0, b = 0, a = 0;
    for (int t = 0; t < taps; t++) {
      const float sx = (x + (soft ? 0.25f + 0.5f * (t & 1) : 0.5f)) / f + N / 2.0f - 0.5f, sy = (y + (soft ? 0.25f + 0.5f * (t >> 1) : 0.5f)) / f + N / 2.0f - 0.5f;
      const int x0 = down(sx), y0 = down(sy);
      const float fx = sx - x0, fy = sy - y0;
      for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 2; i++) {
          const int px = x0 + i, py = y0 + j;
          if (px < 0 || py < 0 || px >= N || py >= N) continue;
          const int there = alpha[py * N + px];
          if (!there) continue;
          const float w = (i ? fx : 1 - fx) * (j ? fy : 1 - fy), pa = there * w;
          const uint16_t c = color[py * N + px];
          r += ((c >> 11) << 3) * pa, g += (((c >> 5) & 63) << 2) * pa, b += ((c & 31) << 3) * pa, a += pa;
        }
      }
    }
    if (a < 1) return 0;
    const float k = 1.0f / a;
    out = rgb(r * k, g * k, b * k);
    return (int)fminf(a / taps, 255.0f);
  }

  void centered(const Font &f, int baseline, const char *s, uint16_t color) {
    text(f, (SCREEN - width(f, s)) / 2, baseline, s, color);
  }

};
