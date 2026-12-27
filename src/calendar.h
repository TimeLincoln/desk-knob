// Days and months, worked out without the C library, which knows only one time zone and few years.
#pragma once
#include <stdint.h>

// Days since 1 January 1970, before it negative. m: 1 to 12.
inline int daysTo(int y, int m, int d) {
  y -= m <= 2;
  const int era = y / 400, year = y - era * 400, day = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + year * 365 + year / 4 - year / 100 + day - 719468;
}

struct Month {
  int year, month;  // month: 1 to 12
  int first, days;  // the weekday it begins on, 0 = Sunday, and how many days it has
  int rows() const { return (first + days + 6) / 7; }  // weeks it touches
  static Month at(int index) {  // counted from January of the year 0
    Month m = {index / 12, index % 12 + 1, 0, 0};
    const int start = daysTo(m.year, m.month, 1);
    m.first = ((start + 4) % 7 + 7) % 7;  // 1 January 1970 was a Thursday
    m.days = daysTo(m.year + (m.month == 12), m.month % 12 + 1, 1) - start;
    return m;
  }
  // The month and the day of it, for a local time in seconds since 1970.
  static int indexOf(uint32_t now, int &day) {
    const int days = now / 86400;
    int index = (1970 + days / 366) * 12;  // not after it
    while (daysTo((index + 1) / 12, (index + 1) % 12 + 1, 1) <= days) index++;
    day = days - daysTo(index / 12, index % 12 + 1, 1) + 1;
    return index;
  }
};
