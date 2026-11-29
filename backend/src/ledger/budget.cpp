#include "ledger/common.hpp"

namespace ledger {
namespace {

long long used_cents(sqlite3 *db, long long ledger_id, long long category_id, const std::string &start, const std::string &end) {
    std::string sql = "SELECT COALESCE(SUM(amount_cents), 0) AS total FROM entries "
                      "WHERE ledger_id = ? AND kind = 'expense' AND status = 'approved' "
                      "AND occurred_at >= ? AND occurred_at <= ?";
    if (category_id > 0)
        sql += " AND category_id = ?";
    detail::Stmt stmt(db, sql.c_str());
    stmt.bind(1, ledger_id);
    stmt.bind(2, start);
    stmt.bind(3, end);
    if (category_id > 0)
        stmt.bind(4, category_id);
    stmt.step();
    return stmt.i64("total");
}

std::optional<long long> budget_amount(sqlite3 *db, long long ledger_id, long long category_id, const std::string &year_month) {
    std::string sql = "SELECT amount_cents FROM budgets WHERE ledger_id = ? "
                      "AND year_month = ? AND ";
    sql += category_id > 0 ? "category_id = ?" : "category_id IS NULL";
    detail::Stmt stmt(db, sql.c_str());
    stmt.bind(1, ledger_id);
    stmt.bind(2, year_month);
    if (category_id > 0)
        stmt.bind(3, category_id);
    if (!stmt.step())
        return std::nullopt;
    return stmt.i64("amount_cents");
}

BudgetLine make_line(sqlite3 *db, long long ledger_id, long long category_id, const std::string &name, const std::string &year_month, const std::string &start, const std::string &end) {
    BudgetLine line;
    line.category_id = category_id;
    line.name = name;
    line.used_cents = used_cents(db, ledger_id, category_id, start, end);
    auto budget = budget_amount(db, ledger_id, category_id, year_month);
    line.has_budget = budget.has_value();
    line.budget_cents = budget.value_or(0);
    line.overspent = line.has_budget && line.used_cents >= line.budget_cents;
    return line;
}

} // namespace

Result App::set_budget(const std::string &token, long long ledger_id, const std::string &year_month, const std::string &amount, const std::string &request_id, long long category_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "设置预算", "预算", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        std::string month = detail::parse_year_month(year_month);
        long long cents = detail::parse_amount(amount, false);
        if (category_id > 0) {
            detail::Stmt category(db, "SELECT kind FROM categories WHERE "
                                      "id = ? AND ledger_id = ?");
            category.bind(1, category_id);
            category.bind(2, ledger_id);
            if (!category.step())
                throw DomainError("分类不存在", "", ledger_id);
            if (category.text("kind") != "expense")
                throw DomainError("只能为支出分类设置预算", "", ledger_id);
        }
        auto existing = budget_amount(db, ledger_id, category_id, month);
        if (existing) {
            std::string sql = "UPDATE budgets SET amount_cents = ? WHERE "
                              "ledger_id = ? AND year_month = ? AND ";
            sql += category_id > 0 ? "category_id = ?" : "category_id IS NULL";
            detail::Stmt update(db, sql.c_str());
            update.bind(1, cents);
            update.bind(2, ledger_id);
            update.bind(3, month);
            if (category_id > 0)
                update.bind(4, category_id);
            update.step();
        } else {
            detail::Stmt insert(db, "INSERT INTO budgets (ledger_id, "
                                    "category_id, year_month, amount_cents) "
                                    "VALUES (?, ?, ?, ?)");
            insert.bind(1, ledger_id);
            if (category_id > 0)
                insert.bind(2, category_id);
            else
                insert.bind_null(2);
            insert.bind(3, month);
            insert.bind(4, cents);
            insert.step();
        }
        Result result;
        result.message = "预算已设置";
        result.object_id = month;
        result.ledger_id = ledger_id;
        return result;
    });
}

BudgetReport App::budget_report(const std::string &token, long long ledger_id, const std::string &year_month) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::require_member(conn.get(), ledger_id, user.id);
    std::string month = detail::parse_year_month(year_month);
    auto bounds = detail::month_bounds(month);
    BudgetReport report;
    report.year_month = month;
    report.total = make_line(conn.get(), ledger_id, 0, "支出合计", month, bounds.first, bounds.second);
    detail::Stmt categories(conn.get(), "SELECT id, name FROM categories WHERE ledger_id = "
                                        "? AND kind = 'expense' ORDER BY id");
    categories.bind(1, ledger_id);
    while (categories.step()) {
        report.categories.push_back(make_line(conn.get(), ledger_id, categories.i64("id"), categories.text("name"), month, bounds.first, bounds.second));
    }
    return report;
}

StatsReport App::stats(const std::string &token, long long ledger_id, const std::string &start_date, const std::string &end_date) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::require_member(conn.get(), ledger_id, user.id);
    std::string start = detail::parse_date(start_date);
    std::string end = detail::parse_date(end_date);
    if (start > end)
        throw DomainError("日期区间不合法");
    std::string from = start + " 00:00:00";
    std::string to = end + " 23:59:59";
    StatsReport report;
    detail::Stmt categories(conn.get(), "SELECT c.id, c.name, c.kind, COALESCE(SUM(e.amount_cents), 0) AS "
                                        "total "
                                        "FROM categories c LEFT JOIN entries e ON e.category_id = c.id "
                                        "AND e.status = 'approved' AND e.occurred_at >= ? AND e.occurred_at <= "
                                        "? "
                                        "WHERE c.ledger_id = ? GROUP BY c.id ORDER BY c.id");
    categories.bind(1, from);
    categories.bind(2, to);
    categories.bind(3, ledger_id);
    while (categories.step()) {
        report.by_category.push_back({categories.i64("id"), categories.text("name"), categories.text("kind"), categories.i64("total"), 0, 0});
    }
    detail::Stmt members(conn.get(), "SELECT m.id AS membership_id, m.user_id, m.display_name, e.kind, "
                                     "COALESCE(SUM(e.amount_cents), 0) AS total "
                                     "FROM entries e JOIN memberships m ON m.id = e.membership_id "
                                     "WHERE e.ledger_id = ? AND e.status = 'approved' AND e.occurred_at >= "
                                     "? "
                                     "AND e.occurred_at <= ? GROUP BY m.user_id, e.kind ORDER BY m.user_id, "
                                     "e.kind");
    members.bind(1, ledger_id);
    members.bind(2, from);
    members.bind(3, to);
    while (members.step()) {
        report.by_member.push_back({0, members.text("display_name"), members.text("kind"), members.i64("total"), members.i64("user_id"), members.i64("membership_id")});
    }
    return report;
}

} // namespace ledger
