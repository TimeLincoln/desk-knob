// The last known Claude limits. The computer sends numbers and moments, and the knob works out the rest with its own clock, so it
// counts down by itself. When the numbers get old everything stops as it was then, and is drawn in grey.
// No Arduino calls (tools/test_usage.cpp).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include "ui.h"

struct UsageKnown {
  static constexpr uint32_t FRESH_S = 600;  // older numbers are not live
  int32_t five = -1, seven = -1;               // percent used, -1: not known
  uint32_t fiveReset = 0, sevenReset = 0, seen = 0;  // seconds since 1970; seen: when Claude reported them

  // "UL <5h %> <reset> <7d %> <reset> <seen> <now>". True if it is news: of two computers, the latest report counts.
  bool parse(const char *line, uint32_t &computerNow) {
    int f, s;
    unsigned fr, sr, at, now;
    if (sscanf(line, "UL %d %u %d %u %u %u", &f, &fr, &s, &sr, &at, &now) != 6) return false;
    computerNow = now;
    if (at > now + 60 || at < seen || (at == seen && f == five && s == seven && fr == fiveReset && sr == sevenReset)) return false;
    five = f, seven = s, fiveReset = fr, sevenReset = sr, seen = at;
    return true;
  }

  // How it goes on at this rate. window: how long the limit counts, in seconds. elapsed: how much of that has gone, 0 to 1.
  struct Pace { float elapsed = 0; int percent = -1; uint32_t outAt = 0; };  // percent: at the end, -1 too early to say; outAt: when it is used up
  static Pace pace(int used, uint32_t reset, uint32_t window, uint32_t now) {
    Pace p;
    if (used < 0 || !now || reset <= now || reset - now > window) return p;
    const uint32_t gone = window - (reset - now);
    p.elapsed = gone / (float)window;
    if (p.elapsed < 0.05f) return p;
    const float end = used / p.elapsed;
    p.percent = end > 999 ? 999 : (int)(end + 0.5f);
    if (end > 100 && used < 100) p.outAt = now + (uint32_t)((100 - used) * (gone / (float)used));
    return p;
  }

  bool live(uint32_t now) const { return now && now < seen + FRESH_S; }

  // What to show at a moment (0: the time is not known). True if it differs from what out had.
  bool show(uint32_t now, Usage &out) const {
    if (!live(now)) now = seen + FRESH_S;  // old numbers stay as they were
    Usage u = out;
    one(five, fiveReset, now, u.fiveHour, u.fiveReset, sizeof u.fiveReset);
    one(seven, sevenReset, now, u.sevenDay, u.sevenReset, sizeof u.sevenReset);
    const bool differs = u.fiveHour != out.fiveHour || u.sevenDay != out.sevenDay || strcmp(u.fiveReset, out.fiveReset) || strcmp(u.sevenReset, out.sevenReset);
    out = u;
    return differs;
  }

 private:
  static void one(int percent, uint32_t reset, uint32_t now, int &shown, char *text, size_t size) {
    shown = percent;
    text[0] = 0;
    if (percent < 0 || !reset) return;
    if (reset <= now) {
      shown = 0;
      snprintf(text, size, "has reset");
      return;
    }
    const unsigned minutes = (reset - now) / 60, days = minutes / 1440, hours = minutes / 60 % 24;
    if (days) snprintf(text, size, "resets in %ud %uh", days, hours);
    else if (hours) snprintf(text, size, "resets in %uh %um", hours, minutes % 60);
    else snprintf(text, size, "resets in %um", minutes);
  }
};
