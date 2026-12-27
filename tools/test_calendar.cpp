// Checks the calendar's months against the C library: g++ -o /tmp/test_calendar tools/test_calendar.cpp && /tmp/test_calendar
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include "../src/calendar.h"
int main() {
  for (int i = 1870 * 12; i < 2230 * 12; i++) {
    const Month m = Month::at(i);
    struct tm t = {};
    t.tm_year = m.year - 1900, t.tm_mon = m.month - 1, t.tm_mday = 1;
    const time_t start = timegm(&t);
    assert(t.tm_wday == m.first && start == (time_t)daysTo(m.year, m.month, 1) * 86400);
    t = {}, t.tm_year = m.year - 1900, t.tm_mon = m.month, t.tm_mday = 1;
    assert((timegm(&t) - start) / 86400 == m.days && m.rows() >= 4 && m.rows() <= 6);
  }
  for (int64_t s = 0; s < 0xFFFFFFFFll; s += 86400 / 2 + 1) {
    const time_t at = s;
    struct tm t;
    gmtime_r(&at, &t);
    int day;
    assert(Month::indexOf(s, day) == (t.tm_year + 1900) * 12 + t.tm_mon && day == t.tm_mday);
  }
  puts("calendar ok");
}
