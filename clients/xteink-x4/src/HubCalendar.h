#pragma once

#include <cstdint>
#include <ctime>

namespace epaper_hub {
struct Month {
  int year, month, first;  // Monday = 0
  int days() const {
    constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return lengths[month - 1] + (month == 2 && leap);
  }
};

inline Month calendarMonth(const tm& date, int offset) {
  Month m{date.tm_year + 1900, date.tm_mon + 1, (date.tm_wday + 35 - date.tm_mday) % 7};
  while (offset > 0) {
    m.first = (m.first + m.days()) % 7;
    if (++m.month > 12) { m.month = 1; ++m.year; }
    --offset;
  }
  while (offset < 0) {
    if (--m.month < 1) { m.month = 12; --m.year; }
    m.first = (m.first + 35 - m.days()) % 7;
    ++offset;
  }
  return m;
}

// Daily content follows the gateway's UTC+8 civil day even when the reader
// has not set its clock. Cached dates always refer to the captured snapshot.
inline tm gatewayDate(uint32_t ts) {
  const time_t local = static_cast<time_t>(ts) + 8 * 3600;
  tm date{};
  gmtime_r(&local, &date);
  return date;
}
}  // namespace epaper_hub
