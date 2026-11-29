#pragma once

#include <chrono>
#include <memory>
#include <string>

namespace ledger {

class Clock {
public:
    virtual ~Clock() = default;
    virtual std::chrono::system_clock::time_point now() const = 0; // 当前时间
};

class SystemClock : public Clock {
public:
    std::chrono::system_clock::time_point now() const override; // 系统时钟的当前时间
};

class ManualClock : public Clock {
public:
    explicit ManualClock(std::chrono::system_clock::time_point current);
    std::chrono::system_clock::time_point now() const override; // 固定住的当前时间
    void advance(std::chrono::seconds delta);                   // 把当前时间往前拨

private:
    std::chrono::system_clock::time_point current_; // 固定住的当前时间
};

std::chrono::system_clock::time_point civil_time(int year, int month, int day, int hour, int minute, int second);

} // namespace ledger
