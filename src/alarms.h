// The alarms, which the knob keeps and rings by its own clock. No Arduino calls: tools/test_alarms.cpp runs it.
#pragma once
#include <algorithm>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct Alarm {
  uint8_t id = 0;  // stays the same while it exists; 0: not in the list yet
  uint8_t hour = 7, minute = 0;
  uint8_t days = 0;  // bit 0 is Monday; none: it rings once and switches itself off
  uint8_t on = 1;
  char label[43] = "";
};

struct Alarms {
  static constexpr int MOST = 12, LATE = 10;  // LATE: minutes in which a missed one still rings
  Alarm at[MOST];  // by time of day
  int count = 0;

  Alarm *find(int id) {
    for (int i = 0; i < count; i++)
      if (at[i].id == id) return &at[i];
    return nullptr;
  }
  // Adds it (id 0) or changes the one with its id. Returns where it is now, -1 if there is no room or no such one.
  int put(Alarm a) {
    if (a.hour > 23 || a.minute > 59) return -1;
    a.days &= 127, a.on = !!a.on;
    if (Alarm *old = a.id ? find(a.id) : nullptr) *old = a;
    else if (a.id || count >= MOST) return -1;
    else {
      while (find(++a.id)) {}
      at[count++] = a;
    }
    std::stable_sort(at, at + count, [](const Alarm &x, const Alarm &y) { return x.hour * 60 + x.minute < y.hour * 60 + y.minute; });
    return find(a.id) - at;
  }
  bool remove(int id) {
    Alarm *a = find(id);
    if (!a) return false;
    std::copy(a + 1, at + count, a);
    count--;
    return true;
  }

  // "<id> <hour>:<minute> <on> <days> <label>", as a computer sends it; id 0 adds one.
  static bool parse(const char *s, Alarm &a) {
    int id, hour, minute, on, days, used = 0;
    if (sscanf(s, "%d %d:%d %d %d%n", &id, &hour, &minute, &on, &days, &used) != 5 || id < 0 || id > 255 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || days < 0 || days > 127) return false;
    a.id = id, a.hour = hour, a.minute = minute, a.on = on == 1, a.days = days;
    s += used;
    if (*s == ' ') s++;
    snprintf(a.label, sizeof a.label, "%s", s);
    return true;
  }

  // What rings now: called often, with the seconds since 1970 (0: not known) and the time zone. Looks at each minute once, also at the
  // last few if the clock was set forward or the knob was busy. ones that ring once are switched off: changed says so.
  const Alarm *due(uint32_t now, int zone, bool &changed) {
    if (!now) return nullptr;
    const uint32_t minute = now / 60;
    if (!checked || minute < checked) {
      checked = minute;
      return nullptr;
    }
    const Alarm *rings = nullptr;
    for (uint32_t m = std::max(checked + 1, minute - LATE); m <= minute; m++) {
      const uint32_t local = m * 60 + zone, day = local / 86400, inDay = local % 86400 / 60;
      const int weekday = (day + 3) % 7;  // 1 January 1970 was a Thursday
      for (int i = 0; i < count; i++) {
        Alarm &a = at[i];
        if (!a.on || a.hour * 60u + a.minute != inDay || (a.days && !(a.days >> weekday & 1))) continue;
        if (!a.days) a.on = 0, changed = true;
        rings = &a;
      }
    }
    checked = minute;
    return rings;
  }
  // When the next one rings, in seconds since 1970; 0 if none does.
  uint32_t next(uint32_t now, int zone) const {
    if (!now) return 0;
    uint32_t soonest = 0;
    const uint32_t day = (now + zone) / 86400;
    for (int i = 0; i < count; i++) {
      const Alarm &a = at[i];
      for (uint32_t d = day; a.on && d <= day + 7; d++) {
        const uint32_t when = d * 86400 + a.hour * 3600 + a.minute * 60 - zone;
        if (when <= now || (a.days && !(a.days >> ((d + 3) % 7) & 1))) continue;
        if (!soonest || when < soonest) soonest = when;
        break;
      }
    }
    return soonest;
  }
  uint32_t checked = 0;

  static const char *daysText(int days, char *out, size_t size) {
    static const char *const names[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    const char *whole = !days ? "Once" : days == 127 ? "Every day" : days == 31 ? "Weekdays" : days == 96 ? "Weekends" : nullptr;
    if (whole) snprintf(out, size, "%s", whole);
    else {
      out[0] = 0;
      for (int i = 0; i < 7; i++)
        if (days >> i & 1) snprintf(out + strlen(out), size - strlen(out), "%s%s", out[0] ? " " : "", names[i]);
    }
    return out;
  }
  static const char *timeText(const Alarm &a, bool clock24, char *out, size_t size) {
    if (clock24) snprintf(out, size, "%d:%02d", a.hour, a.minute);
    else snprintf(out, size, "%d:%02d %s", a.hour % 12 ? a.hour % 12 : 12, a.minute, a.hour < 12 ? "AM" : "PM");
    return out;
  }
};
