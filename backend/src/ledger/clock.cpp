#include "ledger/clock.hpp"

#include <ctime>

namespace ledger {

std::chrono::system_clock::time_point SystemClock::now() const { return std::chrono::system_clock::now(); }

ManualClock::ManualClock(std::chrono::system_clock::time_point current) : current_(current) {}

std::chrono::system_clock::time_point ManualClock::now() const { return current_; }

void ManualClock::advance(std::chrono::seconds delta) { current_ += delta; }

std::chrono::system_clock::time_point civil_time(int year, int month, int day, int hour, int minute, int second) {
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min = minute;
    parts.tm_sec = second;
    parts.tm_isdst = -1;
    std::time_t raw = std::mktime(&parts);
    return std::chrono::system_clock::from_time_t(raw);
}

} // namespace ledger
