#include "ledger/common.hpp"

namespace ledger {
namespace {

struct Clause {
    std::string sql;                // 拼好的条件片段
    std::vector<std::string> texts; // 文本绑定值
    std::vector<long long> numbers; // 整数绑定值
    std::vector<bool> number_at;    // 与绑定顺序对应，真表示该位置是整数
};

void add_text(Clause &clause, const std::string &piece, const std::string &value) {
    clause.sql += piece;
    clause.texts.push_back(value);
    clause.number_at.push_back(false);
}

void add_number(Clause &clause, const std::string &piece, long long value) {
    clause.sql += piece;
    clause.numbers.push_back(value);
    clause.number_at.push_back(true);
}

void bind_clause(detail::Stmt &stmt, const Clause &clause) {
    std::size_t text_index = 0;
    std::size_t number_index = 0;
    int bind_index = 1;
    for (bool is_number : clause.number_at) {
        if (is_number)
            stmt.bind(bind_index++, clause.numbers[number_index++]);
        else
            stmt.bind(bind_index++, clause.texts[text_index++]);
    }
}

} // namespace

QueryPage App::search_entries(const std::string &token, long long ledger_id, const EntryFilter &filter) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::require_member(conn.get(), ledger_id, user.id);
    std::string from = filter.occurred_from ? detail::parse_bound(*filter.occurred_from, false) : "";
    std::string to = filter.occurred_to ? detail::parse_bound(*filter.occurred_to, true) : "";
    if (!from.empty() && !to.empty() && from > to)
        throw DomainError("查询条件不合法");
    long long min_cents = -1;
    long long max_cents = -1;
    if (filter.amount_min)
        min_cents = detail::parse_amount(*filter.amount_min, true);
    if (filter.amount_max)
        max_cents = detail::parse_amount(*filter.amount_max, true);
    if (min_cents >= 0 && max_cents >= 0 && min_cents > max_cents)
        throw DomainError("查询条件不合法");

    Clause clause;
    add_number(clause, " WHERE e.ledger_id = ?", ledger_id);
    if (filter.category_id)
        add_number(clause, " AND e.category_id = ?", *filter.category_id);
    if (filter.member_user_id)
        add_number(clause, " AND m.user_id = ?", *filter.member_user_id);
    if (!from.empty())
        add_text(clause, " AND e.occurred_at >= ?", from);
    if (!to.empty())
        add_text(clause, " AND e.occurred_at <= ?", to);
    if (min_cents >= 0)
        add_number(clause, " AND e.amount_cents >= ?", min_cents);
    if (max_cents >= 0)
        add_number(clause, " AND e.amount_cents <= ?", max_cents);
    if (filter.status)
        add_text(clause, " AND e.status = ?", detail::canonical_status(*filter.status));
    if (filter.kind)
        add_text(clause, " AND e.kind = ?", detail::canonical_kind(*filter.kind));

    std::string count_sql = "SELECT COUNT(*) AS n FROM entries e JOIN "
                            "memberships m ON m.id = e.membership_id" +
                            clause.sql;
    detail::Stmt count(conn.get(), count_sql.c_str());
    bind_clause(count, clause);
    count.step();
    QueryPage page;
    page.total = count.i64("n");
    page.page = filter.page < 1 ? 1 : filter.page;
    page.page_size = 20;
    long long offset = static_cast<long long>(page.page - 1) * page.page_size;
    std::string list_sql = "SELECT e.id FROM entries e JOIN memberships m ON m.id = "
                           "e.membership_id" +
                           clause.sql + " ORDER BY e.occurred_at DESC, e.id DESC LIMIT 20 OFFSET ?";
    detail::Stmt list(conn.get(), list_sql.c_str());
    bind_clause(list, clause);
    int extra = static_cast<int>(clause.number_at.size()) + 1;
    list.bind(extra, offset);
    std::vector<long long> ids;
    while (list.step())
        ids.push_back(list.i64("id"));
    for (long long id : ids)
        page.items.push_back(detail::load_entry(conn.get(), id));
    return page;
}

} // namespace ledger
