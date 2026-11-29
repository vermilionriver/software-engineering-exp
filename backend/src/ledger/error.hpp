#pragma once

#include <stdexcept>
#include <string>

namespace ledger {

class DomainError : public std::runtime_error {
public:
    std::string message;      // 给调用方看的原因
    std::string object_id;    // 相关对象编号，没有则为空
    long long ledger_id = -1; // 相关账本，没有则为 -1
    bool replayed = false;    // 同一请求号的再次提交

    explicit DomainError(std::string text, std::string object = "", long long ledger = -1) : std::runtime_error(text), message(std::move(text)), object_id(std::move(object)), ledger_id(ledger) {}
};

} // namespace ledger
