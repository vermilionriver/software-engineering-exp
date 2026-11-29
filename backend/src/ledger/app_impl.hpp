#pragma once

#include "ledger/app.hpp"

#include <functional>
#include <string>

namespace ledger {

struct App::Impl {
    std::string path;                          // 数据库文件路径
    std::shared_ptr<Clock> clock;              // 当前时间
    std::function<void()> crash_before_commit; // 提交前调用，用来模拟中断
};

} // namespace ledger
