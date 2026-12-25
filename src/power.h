// The battery, from the voltage on its pin. No Arduino calls (tools/test_power.cpp).
// The pin shows the battery only while no cable is in; with one, the 5 V supply is on it (about 4.6 V, more than a lithium battery can
// have). The board does not say whether the battery is charging or full, nor its health: with a cable, the last values seen are kept.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct Power {
  static constexpr int CABLE_MV = 4350;
  static constexpr uint32_t RATE_MS = 10 * 60000;  // how long on battery before its use is worked out
  bool external = false;
  int pinMv = 0, percent = -1;  // -1: not seen on battery since the start
  int batteryMv = 0;            // smoothed
  uint32_t batteryAt = 0;       // when it was last read
  uint32_t onBatteryMs = 0;     // this time on battery, or the last one
  float perHour = 0;            // percent used an hour, 0 = not known yet

  // As the battery reads while the knob runs on it: a full one settles at about 4.03 V, not at the 4.2 V it is charged to.
  static float levelOf(int mv) {
    static const int points[][2] = {{3000, 0}, {3300, 5}, {3500, 10}, {3600, 20}, {3650, 30}, {3700, 40}, {3750, 50}, {3800, 62}, {3900, 79}, {4030, 100}};
    if (mv <= points[0][0]) return 0;
    for (size_t i = 1; i < sizeof points / sizeof *points; i++)
      if (mv < points[i][0]) return points[i - 1][1] + (float)(mv - points[i - 1][0]) * (points[i][1] - points[i - 1][1]) / (points[i][0] - points[i - 1][0]);
    return 100;
  }

  // Once a second, with the voltage (twice what is on the pin); true if the level or the cable changed.
  bool read(int mv, uint32_t now) {
    pinMv = mv;
    const bool cable = mv > CABLE_MV, changed = cable != external || (!cable && percent < 0);
    external = cable;
    if (cable) return changed;
    if (changed) smooth = mv, startedAt = now, perHour = 0, startLevel = -1;  // just unplugged
    smooth += (mv - smooth) / 16;
    batteryMv = (int)(smooth + 0.5f);
    batteryAt = now;
    onBatteryMs = now - startedAt;
    const float level = levelOf(batteryMv);
    if (startLevel < 0 && onBatteryMs >= 60000) startLevel = level, startLevelAt = now;  // the voltage drops at first, which is not use
    if (startLevel >= 0 && now - startLevelAt >= RATE_MS && startLevel - level >= 2) perHour = (startLevel - level) * 3600000.0f / (now - startLevelAt);
    const int shown = (int)(level + 0.5f);
    if (!changed && abs(shown - percent) < 2 && !(shown == 0 && percent)) return false;  // not flickering between two
    const bool different = shown != percent;
    percent = shown;
    return changed || different;
  }

  // The rows of the battery list.
  enum { STATUS, LEVEL, VOLTAGE, TIME, USE, LEFT, ROWS };
  static const char *name(int row) {
    static const char *const names[ROWS] = {"Status", "Charge level", "Voltage", "Time on battery", "Battery use", "Time left"};
    return names[row];
  }
  void value(int row, char *out, size_t size) const {
    const char *last = external ? "Last seen " : "";
    if (row == STATUS) snprintf(out, size, "%s", external ? "Plugged in" : percent <= 10 ? "Battery low" : "On battery");
    else if (percent < 0) snprintf(out, size, "Unplug to measure");
    else if (row == LEVEL) snprintf(out, size, "%s%d%%", last, percent);
    else if (row == VOLTAGE) snprintf(out, size, "%s%d.%02d V", last, batteryMv / 1000, batteryMv % 1000 / 10);
    else if (row == TIME) duration(out, size, external ? "Last " : "", onBatteryMs / 60000);
    else if (perHour <= 0) snprintf(out, size, external ? "Not measured yet" : "Measuring");
    else if (row == USE) snprintf(out, size, "%.*f%% an hour", perHour < 10 ? 1 : 0, perHour);
    else if (external) snprintf(out, size, "Plugged in");
    else duration(out, size, "About ", (uint32_t)(percent / perHour * 60));
  }
  const char *text() const {  // for the row in Settings
    static char t[32];
    if (percent < 0) return "Plugged in";
    value(LEVEL, t, sizeof t);
    return t;
  }

 private:
  float smooth = 0, startLevel = -1;
  uint32_t startedAt = 0, startLevelAt = 0;

  static void duration(char *out, size_t size, const char *before, uint32_t minutes) {
    if (minutes >= 60) snprintf(out, size, "%s%u h %u min", before, (unsigned)minutes / 60, (unsigned)minutes % 60);
    else snprintf(out, size, "%s%u min", before, (unsigned)minutes);
  }
};
