#include "ledger/common.hpp"

namespace ledger {
namespace {

std::string write_kind(const std::string &kind) {
    if (kind == "expense" || kind == "支出")
        return "expense";
    if (kind == "income" || kind == "收入")
        return "income";
    throw DomainError("类型不合法");
}

struct Prepared {
    std::string kind;            // income 或 expense
    long long category_id = 0;   // 分类编号
    long long amount_cents = 0;  // 金额，单位是分
    std::string occurred_at;     // 发生时间
    long long membership_id = 0; // 所属成员关系
    std::string note;            // 备注
    int shared = 0;              // 1 表示参与分摊
};

Prepared prepare(sqlite3 *db, const Clock &clock, long long ledger_id, const std::string &kind, long long category_id, const std::string &amount, const std::string &occurred_at, long long member_user_id, const std::string &note, const std::optional<bool> &shared) {
    Prepared row;
    row.kind = write_kind(kind);
    detail::Stmt category(db, "SELECT kind FROM categories WHERE id = ? AND ledger_id = ?");
    category.bind(1, category_id);
    category.bind(2, ledger_id);
    if (!category.step())
        throw DomainError("分类不存在", "", ledger_id);
    if (category.text("kind") != row.kind)
        throw DomainError("分类与类型不一致", "", ledger_id);
    row.category_id = category_id;
    row.amount_cents = detail::parse_amount(amount, false);
    detail::Minute occurred = detail::parse_minute(occurred_at);
    detail::ensure_not_future(occurred, clock);
    row.occurred_at = occurred.text;
    auto member = detail::current_membership(db, ledger_id, member_user_id);
    if (!member)
        throw DomainError("归属成员无效", "", ledger_id);
    row.membership_id = member->id;
    row.note = detail::check_note(note);
    row.shared = detail::resolve_shared(row.kind, shared, ledger_id);
    return row;
}

void ensure_editable(const Entry &entry, const detail::Membership &actor) {
    if (entry.status == "approved")
        throw DomainError("不能直接修改已通过记录", std::to_string(entry.id), entry.ledger_id);
    if (entry.status == "pending") {
        if (actor.user_id != entry.author_id && actor.role != "owner") {
            throw DomainError("无权修改该记录", std::to_string(entry.id), entry.ledger_id);
        }
        return;
    }
    if (entry.status == "rejected") {
        if (actor.user_id != entry.author_id) {
            throw DomainError("无权修改该记录", std::to_string(entry.id), entry.ledger_id);
        }
        return;
    }
    throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
}

Result saved(const std::string &message, long long id, long long ledger_id) {
    Result result;
    result.message = message;
    result.object_id = std::to_string(id);
    result.ledger_id = ledger_id;
    return result;
}

} // namespace

Result App::add_entry(const std::string &token, long long ledger_id, const std::string &request_id, const EntryDraft &draft) {
    User user = require_user(token);
    const char *action = draft.corrects_id ? "更正" : "新增记录";
    return run_mutation(user.id, request_id, ledger_id, action, "收支", [&](sqlite3 *db) {
        auto access = detail::require_active_member(db, ledger_id, user.id);
        if (draft.corrects_id) {
            Entry original = detail::load_entry(db, *draft.corrects_id);
            if (original.ledger_id != ledger_id || original.status != "approved") {
                throw DomainError("原记录不能更正", std::to_string(*draft.corrects_id), ledger_id);
            }
            if (user.id != original.author_id && access.member.role != "owner") {
                throw DomainError("无权操作", std::to_string(original.id), ledger_id);
            }
        }
        Prepared row = prepare(db, *impl_->clock, ledger_id, draft.kind, draft.category_id, draft.amount, draft.occurred_at, draft.member_user_id, draft.note, draft.shared);
        if (draft.corrects_id) {
            Entry original = detail::load_entry(db, *draft.corrects_id);
            std::string original_day = original.occurred_at.substr(0, 10);
            std::string new_day = row.occurred_at.substr(0, 10);
            if (detail::date_in_settlement(db, ledger_id, original_day) && detail::date_in_settlement(db, ledger_id, new_day)) {
                throw DomainError("更正发生时间落入已结算区间", std::to_string(original.id), ledger_id);
            }
        }
        std::string now = detail::now_text(*impl_->clock);
        detail::Stmt insert(db, "INSERT INTO entries (ledger_id, kind, "
                                "category_id, amount_cents, occurred_at, "
                                "membership_id, author_id, note, shared, "
                                "status, corrects_id, created_at, "
                                "updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, "
                                "?, ?, 'pending', ?, ?, ?)");
        insert.bind(1, ledger_id);
        insert.bind(2, row.kind);
        insert.bind(3, row.category_id);
        insert.bind(4, row.amount_cents);
        insert.bind(5, row.occurred_at);
        insert.bind(6, row.membership_id);
        insert.bind(7, user.id);
        insert.bind(8, row.note);
        insert.bind(9, static_cast<long long>(row.shared));
        if (draft.corrects_id)
            insert.bind(10, *draft.corrects_id);
        else
            insert.bind_null(10);
        insert.bind(11, now);
        insert.bind(12, now);
        insert.step();
        return saved(draft.corrects_id ? "更正已提交" : "记录已提交", detail::last_id(db), ledger_id);
    });
}

Result App::modify_entry(const std::string &token, long long entry_id, const std::string &request_id, const EntryPatch &patch) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "修改", "收支", [&](sqlite3 *db) {
        Entry entry = detail::load_entry(db, entry_id);
        auto access = detail::require_active_member(db, entry.ledger_id, user.id);
        ensure_editable(entry, access.member);
        std::string kind = patch.kind ? *patch.kind : entry.kind;
        long long category_id = patch.category_id ? *patch.category_id : entry.category_id;
        std::string amount = patch.amount ? *patch.amount : detail::format_yuan(entry.amount_cents);
        std::string occurred = patch.occurred_at ? *patch.occurred_at : entry.occurred_at;
        long long member_user = patch.member_user_id ? *patch.member_user_id : entry.member_user_id;
        std::string note = patch.note ? *patch.note : entry.note;
        std::optional<bool> shared = patch.shared;
        if (!shared) {
            if (write_kind(kind) == "income")
                shared = false;
            else
                shared = entry.shared;
        }
        Prepared row = prepare(db, *impl_->clock, entry.ledger_id, kind, category_id, amount, occurred, member_user, note, shared);
        detail::Stmt update(db, "UPDATE entries SET kind = ?, category_id "
                                "= ?, amount_cents = ?, occurred_at = ?, "
                                "membership_id = ?, note = ?, shared = ?, "
                                "updated_at = ? WHERE id = ?");
        update.bind(1, row.kind);
        update.bind(2, row.category_id);
        update.bind(3, row.amount_cents);
        update.bind(4, row.occurred_at);
        update.bind(5, row.membership_id);
        update.bind(6, row.note);
        update.bind(7, static_cast<long long>(row.shared));
        update.bind(8, detail::now_text(*impl_->clock));
        update.bind(9, entry.id);
        update.step();
        return saved("记录已修改", entry.id, entry.ledger_id);
    });
}

Result App::withdraw_entry(const std::string &token, long long entry_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "撤回", "收支", [&](sqlite3 *db) {
        Entry entry = detail::load_entry(db, entry_id);
        auto access = detail::require_active_member(db, entry.ledger_id, user.id);
        if (entry.status != "pending")
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        if (user.id != entry.author_id && access.member.role != "owner") {
            throw DomainError("无权操作", std::to_string(entry.id), entry.ledger_id);
        }
        detail::Stmt update(db, "UPDATE entries SET status = 'withdrawn', "
                                "updated_at = ? WHERE id = ?");
        update.bind(1, detail::now_text(*impl_->clock));
        update.bind(2, entry.id);
        update.step();
        return saved("记录已撤回", entry.id, entry.ledger_id);
    });
}

Result App::approve_entry(const std::string &token, long long entry_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "审核通过", "收支", [&](sqlite3 *db) {
        Entry entry = detail::load_entry(db, entry_id);
        auto access = detail::require_active_member(db, entry.ledger_id, user.id);
        if (entry.status != "pending")
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        auto reviewers = detail::review_user_ids(db, entry.ledger_id);
        if (!detail::can_review(access.member.role, user.id, entry.author_id, reviewers)) {
            if (user.id == entry.author_id)
                throw DomainError("不能审核自己填写的记录", std::to_string(entry.id), entry.ledger_id);
            throw DomainError("无权审核", std::to_string(entry.id), entry.ledger_id);
        }
        detail::Stmt update(db, "UPDATE entries SET status = 'approved', updated_at = ? "
                                "WHERE id = ? AND status = 'pending'");
        update.bind(1, detail::now_text(*impl_->clock));
        update.bind(2, entry.id);
        update.step();
        if (detail::changed_rows(db) == 0)
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        return saved("记录已通过", entry.id, entry.ledger_id);
    });
}

Result App::reject_entry(const std::string &token, long long entry_id, const std::string &reason, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "驳回", "收支", [&](sqlite3 *db) {
        Entry entry = detail::load_entry(db, entry_id);
        auto access = detail::require_active_member(db, entry.ledger_id, user.id);
        if (entry.status != "pending")
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        auto reviewers = detail::review_user_ids(db, entry.ledger_id);
        if (!detail::can_review(access.member.role, user.id, entry.author_id, reviewers)) {
            if (user.id == entry.author_id)
                throw DomainError("不能审核自己填写的记录", std::to_string(entry.id), entry.ledger_id);
            throw DomainError("无权审核", std::to_string(entry.id), entry.ledger_id);
        }
        std::string text = detail::check_reason(reason, "驳回原因长度不合法");
        detail::Stmt update(db, "UPDATE entries SET status = 'rejected', "
                                "rejection_reason = ?, updated_at = ? "
                                "WHERE id = ? AND status = 'pending'");
        update.bind(1, text);
        update.bind(2, detail::now_text(*impl_->clock));
        update.bind(3, entry.id);
        update.step();
        if (detail::changed_rows(db) == 0)
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        return saved("记录已驳回", entry.id, entry.ledger_id);
    });
}

Result App::void_entry(const std::string &token, long long entry_id, const std::string &reason, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "作废", "收支", [&](sqlite3 *db) {
        Entry entry = detail::load_entry(db, entry_id);
        auto access = detail::require_active_member(db, entry.ledger_id, user.id);
        if (!detail::can_void(access.member.role))
            throw DomainError("无权操作", std::to_string(entry.id), entry.ledger_id);
        if (entry.status != "approved")
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        if (detail::entry_in_settlement(db, entry.id)) {
            throw DomainError("记录已纳入结算", std::to_string(entry.id), entry.ledger_id);
        }
        std::string text = detail::check_reason(reason, "作废原因长度不合法");
        detail::Stmt update(db, "UPDATE entries SET status = 'voided', "
                                "void_reason = ?, updated_at = ? WHERE id = ?");
        update.bind(1, text);
        update.bind(2, detail::now_text(*impl_->clock));
        update.bind(3, entry.id);
        update.step();
        return saved("记录已作废", entry.id, entry.ledger_id);
    });
}

Result App::resubmit_entry(const std::string &token, long long entry_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "重新提交", "收支", [&](sqlite3 *db) {
        Entry entry = detail::load_entry(db, entry_id);
        detail::require_active_member(db, entry.ledger_id, user.id);
        if (entry.status != "rejected")
            throw DomainError("状态不允许该操作", std::to_string(entry.id), entry.ledger_id);
        if (user.id != entry.author_id)
            throw DomainError("无权操作", std::to_string(entry.id), entry.ledger_id);
        detail::Stmt update(db, "UPDATE entries SET status = 'pending', "
                                "rejection_reason = '', updated_at = ? "
                                "WHERE id = ?");
        update.bind(1, detail::now_text(*impl_->clock));
        update.bind(2, entry.id);
        update.step();
        return saved("记录已重新提交", entry.id, entry.ledger_id);
    });
}

Entry App::get_entry(const std::string &token, long long entry_id) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    Entry entry = detail::load_entry(conn.get(), entry_id);
    detail::require_member(conn.get(), entry.ledger_id, user.id);
    return entry;
}

} // namespace ledger
