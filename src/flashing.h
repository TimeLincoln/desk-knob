#pragma once
#include <stdint.h>

// Flashing programs ask a board for its flashing mode with the serial port's two control lines, DTR and RTS: first the one alone, then the
// other alone, then neither. On most boards those lines are wired to the reset and BOOT pins; here they are only messages over USB, so the
// firmware has to understand them. The Arduino core knows esptool's way, with both lines on in between, but not that of esptool-js, which
// browsers flash with: it changes both at once, or takes the other line first. Without this, a knob could only be flashed from a browser
// after opening it to reach the BOOT button.
class FlashingAsked {
 public:
  // The lines changed. True: a flashing program asks for the flashing mode.
  bool lines(uint32_t ms, bool dtr, bool rts) {
    const uint8_t next = dtr << 1 | rts;
    if (next == now) return false;
    const uint32_t held = ms - since;
    if (alone(now) && held >= HELD_MIN && held <= HELD_MAX) {
      const bool second = first && first != now && since - firstEnd <= GAP_MAX;
      if (second && !next) return first = now = 0, since = ms, true;
      first = now, firstEnd = ms;
    } else if (alone(now) && held > HELD_MAX) {
      first = 0;
    }
    now = next, since = ms;
    return false;
  }

 private:
  static constexpr uint32_t HELD_MIN = 25, HELD_MAX = 1000, GAP_MAX = 25;  // ms
  static bool alone(uint8_t s) { return s == 1 || s == 2; }
  uint8_t now = 0, first = 0;  // the lines; the one that was on alone last (0: none)
  uint32_t since = 0, firstEnd = 0;
};
