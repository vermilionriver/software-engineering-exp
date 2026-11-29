#include "ledger/common.hpp"

namespace ledger {

App::App(std::string path) : App(std::move(path), std::make_shared<SystemClock>()) {}

App::App(std::string path, std::shared_ptr<Clock> clock) : impl_(std::make_unique<Impl>()) {
    impl_->path = std::move(path);
    impl_->clock = std::move(clock);
    detail::Connection conn(impl_->path);
}

App::~App() = default;

void App::set_crash_before_commit(std::function<void()> hook) { impl_->crash_before_commit = std::move(hook); }

std::string App::password_hash_for(const std::string &username) {
    detail::Connection conn(impl_->path);
    detail::Stmt stmt(conn.get(), "SELECT password_hash FROM users WHERE username = ?");
    stmt.bind(1, username);
    if (!stmt.step())
        throw DomainError("用户不存在");
    return stmt.text("password_hash");
}

long long App::user_count() {
    detail::Connection conn(impl_->path);
    detail::Stmt stmt(conn.get(), "SELECT COUNT(*) AS n FROM users");
    stmt.step();
    return stmt.i64("n");
}

LedgerCounts App::ledger_counts(long long ledger_id) {
    detail::Connection conn(impl_->path);
    LedgerCounts counts;
    detail::Stmt entries(conn.get(), "SELECT COUNT(*) AS n, COALESCE(SUM(amount_cents), 0) AS total "
                                     "FROM entries WHERE ledger_id = ?");
    entries.bind(1, ledger_id);
    entries.step();
    counts.entries = entries.i64("n");
    counts.amount_cents = entries.i64("total");
    detail::Stmt settlements(conn.get(), "SELECT COUNT(*) AS n FROM settlements WHERE ledger_id = ?");
    settlements.bind(1, ledger_id);
    settlements.step();
    counts.settlements = settlements.i64("n");
    return counts;
}

} // namespace ledger
