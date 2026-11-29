#include "ledger/common.hpp"

#include <cstdio>

namespace ledger {
namespace {

std::string settlement_code(sqlite3 *db, long long ledger_id, const std::string &start_date) {
    int month = std::stoi(start_date.substr(5, 2));
    char plain[8];
    std::snprintf(plain, sizeof(plain), "S%02d", month);
    detail::Stmt exists(db, "SELECT 1 FROM settlements WHERE ledger_id = ? AND code = ?");
    exists.bind(1, ledger_id);
    exists.bind(2, plain);
    if (!exists.step())
        return plain;
    detail::Stmt count(db, "SELECT COUNT(*) AS n FROM settlements WHERE ledger_id = ?");
    count.bind(1, ledger_id);
    count.step();
    char extra[32];
    std::snprintf(extra, sizeof(extra), "S%02d-%d", month, static_cast<int>(count.i64("n") + 1));
    return extra;
}

Settlement load_settlement(sqlite3 *db, long long settlement_id) {
    detail::Stmt head(db, "SELECT id, ledger_id, code, start_date, end_date, "
                          "total_cents FROM settlements "
                          "WHERE id = ?");
    head.bind(1, settlement_id);
    if (!head.step())
        throw DomainError("结算单不存在");
    Settlement row;
    row.id = head.i64("id");
    row.ledger_id = head.i64("ledger_id");
    row.code = head.text("code");
    row.start_date = head.text("start_date");
    row.end_date = head.text("end_date");
    row.stored_total_cents = head.i64("total_cents");
    detail::Stmt sum(db, "SELECT COALESCE(SUM(amount_cents), 0) AS total FROM "
                         "snapshots WHERE settlement_id = ?");
    sum.bind(1, settlement_id);
    sum.step();
    row.snapshot_total_cents = sum.i64("total");
    detail::Stmt count(db, "SELECT COUNT(*) AS n FROM snapshots WHERE settlement_id = ?");
    count.bind(1, settlement_id);
    count.step();
    row.snapshot_count = count.i64("n");
    detail::Stmt nets(db, "SELECT membership_id, user_id, display_name, role, paid_cents, "
                          "owed_cents, net_cents "
                          "FROM member_nets WHERE settlement_id = ? ORDER BY membership_id");
    nets.bind(1, settlement_id);
    while (nets.step()) {
        NetLine line;
        line.membership_id = nets.i64("membership_id");
        line.user_id = nets.i64("user_id");
        line.display_name = nets.text("display_name");
        line.role = nets.text("role");
        line.paid_cents = nets.i64("paid_cents");
        line.owed_cents = nets.i64("owed_cents");
        line.net_cents = nets.i64("net_cents");
        row.nets.push_back(line);
    }
    return row;
}

} // namespace

Result App::settle(const std::string &token, long long ledger_id, const std::string &start_date, const std::string &end_date, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "结算", "结算单", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        std::string start = detail::parse_date(start_date);
        std::string end = detail::parse_date(end_date);
        if (start > end)
            throw DomainError("日期区间不合法", "", ledger_id);
        detail::Stmt overlap(db, "SELECT 1 FROM settlements WHERE "
                                 "ledger_id = ? AND start_date <= ? "
                                 "AND end_date >= ?");
        overlap.bind(1, ledger_id);
        overlap.bind(2, end);
        overlap.bind(3, start);
        if (overlap.step())
            throw DomainError("结算区间重叠", "", ledger_id);
        detail::Stmt members(db, "SELECT id, user_id, role, display_name FROM memberships "
                                 "WHERE ledger_id = ? AND left_at IS NULL ORDER BY id");
        members.bind(1, ledger_id);
        std::vector<detail::ShareMember> share_members;
        long long owner_id = 0;
        while (members.step()) {
            detail::ShareMember member{members.i64("id"), members.i64("user_id"), members.text("role"), members.text("display_name")};
            if (member.role == "owner")
                owner_id = member.id;
            share_members.push_back(member);
        }
        if (owner_id == 0)
            throw DomainError("账本没有拥有者", "", ledger_id);
        detail::Stmt entries(db, "SELECT e.id, e.membership_id, e.amount_cents FROM entries e "
                                 "JOIN memberships m ON m.id = e.membership_id "
                                 "WHERE e.ledger_id = ? AND e.status = 'approved' AND e.kind = "
                                 "'expense' "
                                 "AND e.shared = 1 AND substr(e.occurred_at, 1, 10) >= ? "
                                 "AND substr(e.occurred_at, 1, 10) <= ? AND m.left_at IS NULL");
        entries.bind(1, ledger_id);
        entries.bind(2, start);
        entries.bind(3, end);
        std::vector<detail::ShareEntry> share_entries;
        while (entries.step()) {
            share_entries.push_back({entries.i64("id"), entries.i64("membership_id"), entries.i64("amount_cents")});
        }
        auto split = detail::split_expenses(share_entries, share_members, owner_id);
        std::string code = settlement_code(db, ledger_id, start);
        detail::Stmt insert(db, "INSERT INTO settlements (ledger_id, code, "
                                "start_date, end_date, total_cents, "
                                "created_at) VALUES (?, ?, ?, ?, ?, ?)");
        insert.bind(1, ledger_id);
        insert.bind(2, code);
        insert.bind(3, start);
        insert.bind(4, end);
        insert.bind(5, split.second);
        insert.bind(6, detail::now_text(*impl_->clock));
        insert.step();
        long long settlement_id = detail::last_id(db);
        for (const auto &net : split.first) {
            detail::Stmt row(db, "INSERT INTO member_nets (settlement_id, "
                                 "membership_id, user_id, role, display_name, "
                                 "paid_cents, owed_cents, net_cents) VALUES "
                                 "(?, ?, ?, ?, ?, ?, ?, ?)");
            row.bind(1, settlement_id);
            row.bind(2, net.membership_id);
            row.bind(3, net.user_id);
            row.bind(4, net.role);
            row.bind(5, net.display_name);
            row.bind(6, net.paid_cents);
            row.bind(7, net.owed_cents);
            row.bind(8, net.net_cents);
            row.step();
        }
        for (const auto &entry : share_entries) {
            detail::Stmt snap(db, "INSERT INTO snapshots (settlement_id, "
                                  "entry_id, amount_cents, membership_id) "
                                  "VALUES (?, ?, ?, ?)");
            snap.bind(1, settlement_id);
            snap.bind(2, entry.id);
            snap.bind(3, entry.amount_cents);
            snap.bind(4, entry.membership_id);
            snap.step();
        }
        if (impl_->crash_before_commit)
            impl_->crash_before_commit();
        Result result;
        result.message = code;
        result.object_id = std::to_string(settlement_id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Settlement App::get_settlement(const std::string &token, long long settlement_id) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    Settlement row = load_settlement(conn.get(), settlement_id);
    detail::require_member(conn.get(), row.ledger_id, user.id);
    return row;
}

std::vector<Settlement> App::list_settlements(const std::string &token, long long ledger_id) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::require_member(conn.get(), ledger_id, user.id);
    detail::Stmt stmt(conn.get(), "SELECT id FROM settlements WHERE ledger_id = ? ORDER BY id");
    stmt.bind(1, ledger_id);
    std::vector<long long> ids;
    while (stmt.step())
        ids.push_back(stmt.i64("id"));
    std::vector<Settlement> rows;
    for (long long id : ids)
        rows.push_back(load_settlement(conn.get(), id));
    return rows;
}

} // namespace ledger
