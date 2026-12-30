// The moon's phases, worked out from the date alone, after chapters 48 and 49 of Meeus, "Astronomical Algorithms".
#pragma once
#include <math.h>
#include <stdint.h>

struct Moon {
  enum Phase { NEW, FIRST, FULL, LAST };
  struct Event { uint32_t at; Phase phase; };  // at: in seconds since 1970, UTC
  float lit = 0;        // how much of it is seen lit, 0 to 1
  bool waxing = false;
  const char *name = "";
  Event next[3];        // the phases on the days after today

  // One of the four phases; q counts them from the new moon of 6 January 2000.
  static Event event(int q) {
    const double k = q / 4.0, t = k / 1236.85;
    const Phase phase = Phase(((q % 4) + 4) % 4);
    auto angle = [](double degrees) { return (float)(fmod(degrees, 360) * 0.017453292519943); };
    const float e = 1 - 0.002516f * (float)t, m = angle(2.5534 + 29.10535670 * k), l = angle(201.5643 + 385.81693528 * k + 0.0107582 * t * t),
                f = angle(160.7108 + 390.67050284 * k - 0.0016118 * t * t), node = angle(124.7746 - 1.56375588 * k);
    float days;
    if (phase == NEW || phase == FULL) {
      const bool full = phase == FULL;
      days = (full ? -0.40614f : -0.40720f) * sinf(l) + (full ? 0.17302f : 0.17241f) * e * sinf(m) + (full ? 0.01614f : 0.01608f) * sinf(2 * l) + (full ? 0.01043f : 0.01039f) * sinf(2 * f) +
             (full ? 0.00734f : 0.00739f) * e * sinf(l - m) - 0.00515f * e * sinf(l + m) + 0.00209f * e * e * sinf(2 * m) - 0.00111f * sinf(l - 2 * f) - 0.00057f * sinf(l + 2 * f) +
             0.00056f * e * sinf(2 * l + m) - 0.00042f * sinf(3 * l) + 0.00042f * e * sinf(m + 2 * f) + 0.00038f * e * sinf(m - 2 * f) - 0.00024f * e * sinf(2 * l - m) - 0.00017f * sinf(node);
    } else {
      days = -0.62801f * sinf(l) + 0.17172f * e * sinf(m) - 0.01183f * e * sinf(l + m) + 0.00862f * sinf(2 * l) + 0.00804f * sinf(2 * f) + 0.00454f * e * sinf(l - m) +
             0.00204f * e * e * sinf(2 * m) - 0.00180f * sinf(l - 2 * f) - 0.00070f * sinf(l + 2 * f) - 0.00040f * sinf(3 * l) - 0.00034f * e * sinf(2 * l - m) + 0.00032f * e * sinf(m + 2 * f) +
             0.00032f * e * sinf(m - 2 * f) - 0.00028f * e * e * sinf(l + 2 * m) + 0.00027f * e * sinf(2 * l + m) - 0.00017f * sinf(node);
      const float w = 0.00306f - 0.00038f * e * cosf(m) + 0.00026f * cosf(l);
      days += phase == FIRST ? w : -w;
    }
    const double julian = 2451550.09766 + 29.530588861 * k + 0.00015437 * t * t + days;
    return {(uint32_t)((julian - 2440587.5) * 86400 - 70), phase};  // 70 s: that time scale is ahead of the clock's
  }

  // now: seconds since 1970, UTC. zone: what the local time is ahead of that, for what counts as today.
  static Moon of(uint32_t now, int zone) {
    static const char *const at[] = {"New moon", "First quarter", "Full moon", "Last quarter"};
    static const char *const after[] = {"Waxing crescent", "Waxing gibbous", "Waning gibbous", "Waning crescent"};
    Moon moon;
    const double days = now / 86400.0 + 2440587.5 - 2451545.0, t = days / 36525;
    auto angle = [](double degrees) { return (float)(fmod(degrees, 360) * 0.017453292519943); };
    const float d = angle(297.8501921 + 445267.1114034 * t), m = angle(357.5291092 + 35999.0502909 * t), l = angle(134.9633964 + 477198.8675055 * t);
    const float phase = 3.14159265f - d + 0.017453293f * (-6.289f * sinf(l) + 2.100f * sinf(m) - 1.274f * sinf(2 * d - l) - 0.658f * sinf(2 * d) - 0.214f * sinf(2 * l) - 0.110f * sinf(d));
    moon.lit = (1 + cosf(phase)) / 2;
    const uint32_t today = (now + zone) / 86400;
    int found = 0;
    for (int q = (int)floor((now / 86400.0 + 2440587.5 - 2451550.1) / 29.530589 * 4) - 2; found < 3; q++) {
      const Event e = event(q);
      const uint32_t day = (e.at + zone) / 86400;
      if (e.at <= now) moon.waxing = e.phase < FULL, moon.name = after[e.phase];
      if (day == today) moon.name = at[e.phase];
      else if (day > today) moon.next[found++] = e;
    }
    return moon;
  }
};
