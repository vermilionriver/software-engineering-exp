#include "ledger/common.hpp"

namespace ledger {

std::vector<LogRow> App::search_logs(const std::string &token, long long ledger_id, long long operator_id, const std::string &action, const std::string &start, const std::string &end) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    auto member = detail::require_member(conn.get(), ledger_id, user.id);
    long long forced = operator_id;
    if (member.role == "member") {
        if (operator_id > 0 && operator_id != user.id)
            return {};
        forced = user.id;
    }
    std::string sql = "SELECT l.id, l.happened_at, l.operator_id, u.username, "
                      "l.action, l.object_type, l.object_id, "
                      "l.success, l.reason FROM audit_logs l JOIN users u ON "
                      "u.id = l.operator_id "
                      "WHERE l.ledger_id = ?";
    if (forced > 0)
        sql += " AND l.operator_id = ?";
    if (!action.empty())
        sql += " AND l.action = ?";
    if (!start.empty())
        sql += " AND l.happened_at >= ?";
    if (!end.empty())
        sql += " AND l.happened_at <= ?";
    sql += " ORDER BY l.id DESC";
    detail::Stmt stmt(conn.get(), sql.c_str());
    int index = 1;
    stmt.bind(index++, ledger_id);
    if (forced > 0)
        stmt.bind(index++, forced);
    if (!action.empty())
        stmt.bind(index++, action);
    if (!start.empty())
        stmt.bind(index++, detail::parse_bound(start, false));
    if (!end.empty())
        stmt.bind(index++, detail::parse_bound(end, true));
    std::vector<LogRow> rows;
    while (stmt.step()) {
        LogRow row;
        row.id = stmt.i64("id");
        row.happened_at = stmt.text("happened_at");
        row.operator_id = stmt.i64("operator_id");
        row.operator_username = stmt.text("username");
        row.action = stmt.text("action");
        row.object_type = stmt.text("object_type");
        row.object_id = stmt.text("object_id");
        row.success = stmt.i64("success") != 0;
        row.reason = stmt.text("reason");
        rows.push_back(row);
    }
    return rows;
}

} // namespace ledger
