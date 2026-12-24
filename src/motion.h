// How things move: a spring that settles without swinging back, and where a finger was at a given moment.
// Both ideas are from HaloWatch (github.com/PopaSpinka/HaloWatch); no code of it is used.
#pragma once
#include <math.h>
#include <stdint.h>

// One step of a critically damped spring, worked out exactly, so it looks the same at any frame rate. speed carries on from a flick.
inline void springStep(float &x, float &speed, float target, float stiffness, float dt) {
  const float d = x - target, c = speed + stiffness * d, e = expf(-stiffness * dt);
  x = target + (d + c * dt) * e;
  speed = (speed - stiffness * c * dt) * e;
}

struct FingerSample { uint32_t us; float x, y; };

// The last readings of the touch chip. It reports about every 10 ms, out of step with the pictures; asking where the finger was a fixed
// time before each picture makes what it drags move by even steps.
struct FingerPath {
  static constexpr int KEPT = 8;
  FingerSample at[KEPT];  // newest first
  int count = 0;

  void add(uint32_t us, float x, float y) {
    for (int i = KEPT - 1; i > 0; i--) at[i] = at[i - 1];
    at[0] = {us, x, y};
    if (count < KEPT) count++;
  }
  void clear() { count = 0; }

  // Pixels a second, over the last 60 ms.
  void speed(float &vx, float &vy) const {
    vx = vy = 0;
    int k = 0;
    while (k + 1 < count && at[0].us - at[k + 1].us <= 60000) k++;
    const float seconds = k ? (at[0].us - at[k].us) / 1e6f : 0;
    if (seconds < 0.004f) return;
    vx = (at[0].x - at[k].x) / seconds, vy = (at[0].y - at[k].y) / seconds;
  }

  bool where(uint32_t us, float &x, float &y) const {
    if (!count) return false;
    int j = 0;
    while (j + 1 < count && (int32_t)(at[j].us - us) > 0) j++;
    if (j == 0) {  // after the last reading: carried on a little
      float vx, vy;
      speed(vx, vy);
      const float ahead = fminf((us - at[0].us) / 1e6f, 0.008f);
      x = at[0].x + vx * ahead, y = at[0].y + vy * ahead;
    } else if ((int32_t)(at[j].us - us) > 0) {  // before the first
      x = at[j].x, y = at[j].y;
    } else {
      const float part = (float)(us - at[j].us) / (float)(at[j - 1].us - at[j].us);
      x = at[j].x + (at[j - 1].x - at[j].x) * part, y = at[j].y + (at[j - 1].y - at[j].y) * part;
    }
    return true;
  }
};

// A list that glides to the chosen row. Turning past an end gives it a small push, so it gives a little and comes back.
struct Glide {
  float speed = 0;
  uint32_t ms = 0;
  // True while it moves.
  bool step(float &at, float target, float stiffness, uint32_t now) {
    if (at == target && speed == 0) return false;
    const uint32_t passed = now - ms;
    springStep(at, speed, target, stiffness, ms && passed < 50 ? passed / 1000.0f : ms ? 0.05f : 0.016f);
    ms = now;
    if (fabsf(target - at) < 0.01f && fabsf(speed) < 0.3f) at = target, speed = 0, ms = 0;
    return true;
  }
  int turn(int selected, int steps, int count) {
    const int wanted = selected + steps, kept = wanted < 0 || count < 1 ? 0 : wanted >= count ? count - 1 : wanted;
    if (kept != wanted) speed = wanted > kept ? 16 : -16;  // about a quarter of a row
    return kept;
  }
};
