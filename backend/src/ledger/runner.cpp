#include "ledger/common.hpp"

namespace ledger {

Result App::run_mutation(long long user_id, const std::string &request_id, long long ledger_id, const std::string &action, const std::string &object_type, const std::function<Result(sqlite3 *)> &fn) {
    detail::Connection conn(impl_->path);
    if (request_id.empty()) {
        detail::append_log(conn.get(), *impl_->clock, user_id, ledger_id, action, object_type, "", false, "缺少请求号");
        throw DomainError("缺少请求号", "", ledger_id);
    }
    detail::Tx tx(conn.get());
    {
        detail::Stmt existing(conn.get(), "SELECT success, message, object_id FROM idempotency_keys "
                                          "WHERE user_id = ? AND request_id = ?");
        existing.bind(1, user_id);
        existing.bind(2, request_id);
        if (existing.step()) {
            tx.rollback();
            if (existing.i64("success") == 0) {
                DomainError error(existing.text("message"), existing.text("object_id"), ledger_id);
                error.replayed = true;
                throw error;
            }
            Result replay;
            replay.message = existing.text("message");
            replay.object_id = existing.text("object_id");
            replay.replayed = true;
            replay.ledger_id = ledger_id;
            return replay;
        }
    }

    try {
        Result result = fn(conn.get());
        long long logged = result.ledger_id >= 0 ? result.ledger_id : ledger_id;
        detail::Stmt store(conn.get(), "INSERT INTO idempotency_keys (user_id, request_id, "
                                       "success, message, "
                                       "object_id, created_at) VALUES (?, ?, 1, ?, ?, ?)");
        store.bind(1, user_id);
        store.bind(2, request_id);
        store.bind(3, result.message);
        store.bind(4, result.object_id);
        store.bind(5, detail::now_text(*impl_->clock));
        store.step();
        detail::append_log(conn.get(), *impl_->clock, user_id, logged, action, object_type, result.object_id, true, "");
        tx.commit();
        return result;
    } catch (const DomainError &error) {
        tx.rollback();
        detail::Tx failure(conn.get());
        detail::Stmt store(conn.get(), "INSERT INTO idempotency_keys (user_id, request_id, "
                                       "success, message, "
                                       "object_id, created_at) VALUES (?, ?, 0, ?, ?, ?)");
        store.bind(1, user_id);
        store.bind(2, request_id);
        store.bind(3, error.message);
        store.bind(4, error.object_id);
        store.bind(5, detail::now_text(*impl_->clock));
        store.step();
        long long logged = error.ledger_id >= 0 ? error.ledger_id : ledger_id;
        detail::append_log(conn.get(), *impl_->clock, user_id, logged, action, object_type, error.object_id, false, error.message);
        failure.commit();
        throw;
    } catch (const std::exception &) {
        tx.rollback();
        detail::append_log(conn.get(), *impl_->clock, user_id, ledger_id, action, object_type, "", false, "操作未完成");
        throw;
    }
}

} // namespace ledger
