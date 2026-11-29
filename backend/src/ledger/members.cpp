#include "ledger/common.hpp"

namespace ledger {
namespace {

std::string invite_role(const std::string &role) {
    if (role == "owner" || role == "拥有者")
        throw DomainError("不能邀请为拥有者");
    if (role == "reviewer" || role == "审核人")
        return "reviewer";
    if (role == "member" || role == "成员")
        return "member";
    throw DomainError("角色不合法");
}

std::string next_role(const std::string &role) {
    if (role == "owner" || role == "拥有者")
        throw DomainError("不能直接变更为拥有者");
    if (role == "reviewer" || role == "审核人")
        return "reviewer";
    if (role == "member" || role == "成员")
        return "member";
    throw DomainError("角色不合法");
}

void add_default_categories(sqlite3 *db, long long ledger_id) {
    const char *rows[][2] = {{"餐饮", "expense"}, {"交通", "expense"}, {"工资", "income"}, {"其他", "income"}};
    for (const auto &row : rows) {
        detail::Stmt insert(db, "INSERT INTO categories (ledger_id, name, kind) VALUES (?, ?, ?)");
        insert.bind(1, ledger_id);
        insert.bind(2, row[0]);
        insert.bind(3, row[1]);
        insert.step();
    }
}

long long withdraw_pending(sqlite3 *db, long long ledger_id, long long user_id, long long membership_id, const std::string &now) {
    detail::Stmt update(db, "UPDATE entries SET status = 'withdrawn', updated_at = ? "
                            "WHERE ledger_id = ? AND status = 'pending' "
                            "AND (author_id = ? OR membership_id = ?)");
    update.bind(1, now);
    update.bind(2, ledger_id);
    update.bind(3, user_id);
    update.bind(4, membership_id);
    update.step();
    return detail::changed_rows(db);
}

} // namespace

Result App::create_ledger(const std::string &token, const std::string &name, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "创建账本", "账本", [&](sqlite3 *db) {
        std::string ledger_name = detail::check_bounded(name, "账本名称不合法", 30);
        std::string now = detail::now_text(*impl_->clock);
        detail::Stmt ledger(db, "INSERT INTO ledgers (name, status, "
                                "created_at) VALUES (?, 'active', ?)");
        ledger.bind(1, ledger_name);
        ledger.bind(2, now);
        ledger.step();
        long long ledger_id = detail::last_id(db);
        detail::Stmt member(db, "INSERT INTO memberships (ledger_id, "
                                "user_id, role, display_name, joined_at) "
                                "VALUES (?, ?, 'owner', ?, ?)");
        member.bind(1, ledger_id);
        member.bind(2, user.id);
        member.bind(3, user.display_name);
        member.bind(4, now);
        member.step();
        add_default_categories(db, ledger_id);
        Result result;
        result.message = "账本已创建";
        result.object_id = std::to_string(ledger_id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::archive_ledger(const std::string &token, long long ledger_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "归档", "账本", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        detail::Stmt update(db, "UPDATE ledgers SET status = 'archived' "
                                "WHERE id = ? AND status = 'active'");
        update.bind(1, ledger_id);
        update.step();
        if (detail::changed_rows(db) == 0)
            throw DomainError("账本已归档", std::to_string(ledger_id), ledger_id);
        Result result;
        result.message = "账本已归档";
        result.object_id = std::to_string(ledger_id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::add_category(const std::string &token, long long ledger_id, const std::string &name, const std::string &kind, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "新增分类", "分类", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        std::string category_name = detail::check_bounded(name, "分类名称不合法", 20);
        std::string category_kind = kind == "income" || kind == "收入" ? "income" : kind == "expense" || kind == "支出" ? "expense" : "";
        if (category_kind.empty())
            throw DomainError("类型不合法", "", ledger_id);
        detail::Stmt exists(db, "SELECT id FROM categories WHERE ledger_id = ? AND name = ?");
        exists.bind(1, ledger_id);
        exists.bind(2, category_name);
        if (exists.step())
            throw DomainError("分类已存在", "", ledger_id);
        detail::Stmt insert(db, "INSERT INTO categories (ledger_id, name, "
                                "kind) VALUES (?, ?, ?)");
        insert.bind(1, ledger_id);
        insert.bind(2, category_name);
        insert.bind(3, category_kind);
        insert.step();
        Result result;
        result.message = "分类已新增";
        result.object_id = std::to_string(detail::last_id(db));
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::invite(const std::string &token, long long ledger_id, const std::string &username, const std::string &role, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "邀请", "邀请", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        std::string assigned = invite_role(role);
        auto invitee = detail::find_user_by_name(db, detail::check_username(username));
        if (!invitee)
            throw DomainError("用户不存在", "", ledger_id);
        if (invitee->id == user.id)
            throw DomainError("不能邀请自己", "", ledger_id);
        if (detail::current_membership(db, ledger_id, invitee->id)) {
            throw DomainError("对方已是成员", "", ledger_id);
        }
        detail::Stmt pending(db, "SELECT id, status, created_at, expires_at FROM invitations "
                                 "WHERE ledger_id = ? AND invitee_id = ? AND status = "
                                 "'pending'");
        pending.bind(1, ledger_id);
        pending.bind(2, invitee->id);
        while (pending.step()) {
            if (!detail::invitation_expired(pending.text("created_at"), pending.text("expires_at"), pending.text("status"), impl_->clock->now())) {
                throw DomainError("已有未处理邀请", "", ledger_id);
            }
            detail::Stmt expire(db, "UPDATE invitations SET status = 'expired' WHERE id = ?");
            expire.bind(1, pending.i64("id"));
            expire.step();
        }
        std::string now = detail::now_text(*impl_->clock);
        std::string expires = detail::format_time(impl_->clock->now() + std::chrono::hours(24 * 7));
        detail::Stmt insert(db, "INSERT INTO invitations (ledger_id, inviter_id, invitee_id, "
                                "role, status, "
                                "created_at, expires_at) VALUES (?, ?, ?, ?, 'pending', ?, ?)");
        insert.bind(1, ledger_id);
        insert.bind(2, user.id);
        insert.bind(3, invitee->id);
        insert.bind(4, assigned);
        insert.bind(5, now);
        insert.bind(6, expires);
        insert.step();
        Result result;
        result.message = "邀请已发出";
        result.object_id = std::to_string(detail::last_id(db));
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::accept_invite(const std::string &token, long long invitation_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "接受邀请", "邀请", [&](sqlite3 *db) {
        detail::Stmt invite(db, "SELECT id, ledger_id, invitee_id, role, "
                                "status, created_at, expires_at "
                                "FROM invitations WHERE id = ?");
        invite.bind(1, invitation_id);
        if (!invite.step())
            throw DomainError("邀请不存在");
        long long ledger_id = invite.i64("ledger_id");
        if (invite.i64("invitee_id") != user.id)
            throw DomainError("无权操作", "", ledger_id);
        std::string status = invite.text("status");
        if (status != "pending" || detail::invitation_expired(invite.text("created_at"), invite.text("expires_at"), status, impl_->clock->now())) {
            throw DomainError("邀请已失效", std::to_string(invitation_id), ledger_id);
        }
        auto ledger = detail::get_ledger(db, ledger_id);
        if (ledger.status == "archived")
            throw DomainError("账本已归档", "", ledger_id);
        if (detail::current_membership(db, ledger_id, user.id)) {
            throw DomainError("你已是该账本成员", "", ledger_id);
        }
        std::string now = detail::now_text(*impl_->clock);
        detail::Stmt member(db, "INSERT INTO memberships (ledger_id, "
                                "user_id, role, display_name, joined_at) "
                                "VALUES (?, ?, ?, ?, ?)");
        member.bind(1, ledger_id);
        member.bind(2, user.id);
        member.bind(3, invite.text("role"));
        member.bind(4, user.display_name);
        member.bind(5, now);
        member.step();
        detail::Stmt update(db, "UPDATE invitations SET status = 'accepted' WHERE id = ?");
        update.bind(1, invitation_id);
        update.step();
        Result result;
        result.message = "已加入账本";
        result.object_id = std::to_string(invitation_id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::decline_invite(const std::string &token, long long invitation_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, -1, "拒绝邀请", "邀请", [&](sqlite3 *db) {
        detail::Stmt invite(db, "SELECT id, ledger_id, invitee_id, status, "
                                "created_at, expires_at "
                                "FROM invitations WHERE id = ?");
        invite.bind(1, invitation_id);
        if (!invite.step())
            throw DomainError("邀请不存在");
        long long ledger_id = invite.i64("ledger_id");
        if (invite.i64("invitee_id") != user.id)
            throw DomainError("无权操作", "", ledger_id);
        if (invite.text("status") != "pending")
            throw DomainError("邀请已失效", "", ledger_id);
        detail::Stmt update(db, "UPDATE invitations SET status = 'declined' WHERE id = ?");
        update.bind(1, invitation_id);
        update.step();
        Result result;
        result.message = "已拒绝邀请";
        result.object_id = std::to_string(invitation_id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::change_role(const std::string &token, long long ledger_id, long long user_id, const std::string &role, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "角色变更", "成员", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        std::string assigned = next_role(role);
        auto target = detail::current_membership(db, ledger_id, user_id);
        if (!target)
            throw DomainError("对方不是成员", "", ledger_id);
        if (target->role == "owner")
            throw DomainError("无权操作", "", ledger_id);
        detail::Stmt update(db, "UPDATE memberships SET role = ? WHERE id = ?");
        update.bind(1, assigned);
        update.bind(2, target->id);
        update.step();
        Result result;
        result.message = "角色已变更";
        result.object_id = std::to_string(target->id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::transfer_owner(const std::string &token, long long ledger_id, long long user_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "移交拥有者", "成员", [&](sqlite3 *db) {
        auto owner = detail::require_owner(db, ledger_id, user.id);
        if (user_id == user.id)
            throw DomainError("不能移交给自己", "", ledger_id);
        detail::Stmt count(db, "SELECT COUNT(*) AS n FROM memberships "
                               "WHERE ledger_id = ? AND left_at IS NULL");
        count.bind(1, ledger_id);
        count.step();
        if (count.i64("n") < 2)
            throw DomainError("账本至少需要另一名成员才能移交", "", ledger_id);
        auto target = detail::current_membership(db, ledger_id, user_id);
        if (!target)
            throw DomainError("对方不是成员", "", ledger_id);
        detail::Stmt demote(db, "UPDATE memberships SET role = 'member' WHERE id = ?");
        demote.bind(1, owner.member.id);
        demote.step();
        detail::Stmt promote(db, "UPDATE memberships SET role = 'owner' WHERE id = ?");
        promote.bind(1, target->id);
        promote.step();
        Result result;
        result.message = "拥有者已移交";
        result.object_id = std::to_string(target->id);
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::remove_member(const std::string &token, long long ledger_id, long long user_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "移除", "成员", [&](sqlite3 *db) {
        detail::require_owner(db, ledger_id, user.id);
        auto target = detail::current_membership(db, ledger_id, user_id);
        if (!target)
            throw DomainError("对方不是成员", "", ledger_id);
        if (target->role == "owner")
            throw DomainError("不能移除拥有者", "", ledger_id);
        std::string now = detail::now_text(*impl_->clock);
        long long withdrawn = withdraw_pending(db, ledger_id, user_id, target->id, now);
        detail::Stmt update(db, "UPDATE memberships SET left_at = ? WHERE id = ?");
        update.bind(1, now);
        update.bind(2, target->id);
        update.step();
        Result result;
        result.message = "成员已移除";
        result.object_id = std::to_string(target->id);
        result.withdrawn = withdrawn;
        result.ledger_id = ledger_id;
        return result;
    });
}

Result App::leave_ledger(const std::string &token, long long ledger_id, const std::string &request_id) {
    User user = require_user(token);
    return run_mutation(user.id, request_id, ledger_id, "退出", "成员", [&](sqlite3 *db) {
        auto access = detail::require_active_member(db, ledger_id, user.id);
        if (access.member.role == "owner")
            throw DomainError("拥有者不能直接退出", "", ledger_id);
        detail::Stmt pending(db, "SELECT COUNT(*) AS n FROM entries WHERE "
                                 "ledger_id = ? AND author_id = ? "
                                 "AND status = 'pending'");
        pending.bind(1, ledger_id);
        pending.bind(2, user.id);
        pending.step();
        if (pending.i64("n") > 0)
            throw DomainError("仍有待审核记录，不能退出", "", ledger_id);
        detail::Stmt update(db, "UPDATE memberships SET left_at = ? WHERE id = ?");
        update.bind(1, detail::now_text(*impl_->clock));
        update.bind(2, access.member.id);
        update.step();
        Result result;
        result.message = "已退出账本";
        result.object_id = std::to_string(access.member.id);
        result.ledger_id = ledger_id;
        return result;
    });
}

std::vector<LedgerInfo> App::list_ledgers(const std::string &token) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::Stmt stmt(conn.get(), "SELECT l.id, l.name, l.status, m.role, "
                                  "m.display_name FROM memberships m "
                                  "JOIN ledgers l ON l.id = m.ledger_id WHERE "
                                  "m.user_id = ? AND m.left_at IS NULL "
                                  "ORDER BY l.id");
    stmt.bind(1, user.id);
    std::vector<LedgerInfo> rows;
    while (stmt.step()) {
        rows.push_back({stmt.i64("id"), stmt.text("name"), stmt.text("status"), stmt.text("role"), stmt.text("display_name")});
    }
    return rows;
}

std::vector<Category> App::list_categories(const std::string &token, long long ledger_id) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::require_member(conn.get(), ledger_id, user.id);
    detail::Stmt stmt(conn.get(), "SELECT id, name, kind FROM categories WHERE "
                                  "ledger_id = ? ORDER BY id");
    stmt.bind(1, ledger_id);
    std::vector<Category> rows;
    while (stmt.step())
        rows.push_back({stmt.i64("id"), stmt.text("name"), stmt.text("kind")});
    return rows;
}

std::vector<Member> App::list_members(const std::string &token, long long ledger_id) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    detail::require_member(conn.get(), ledger_id, user.id);
    detail::Stmt stmt(conn.get(), "SELECT m.id, m.user_id, u.username, m.display_name, m.role, m.left_at "
                                  "FROM memberships m JOIN users u ON u.id = m.user_id WHERE m.ledger_id "
                                  "= ? "
                                  "ORDER BY m.id");
    stmt.bind(1, ledger_id);
    std::vector<Member> rows;
    while (stmt.step()) {
        Member member;
        member.id = stmt.i64("id");
        member.user_id = stmt.i64("user_id");
        member.username = stmt.text("username");
        member.display_name = stmt.text("display_name");
        member.role = stmt.text("role");
        member.active = stmt.is_null("left_at");
        rows.push_back(member);
    }
    return rows;
}

namespace {

InvitationView read_invitation(detail::Stmt &stmt) {
    InvitationView row;
    row.id = stmt.i64("id");
    row.ledger_id = stmt.i64("ledger_id");
    row.ledger_name = stmt.text("ledger_name");
    row.ledger_status = stmt.text("ledger_status");
    row.inviter_id = stmt.i64("inviter_id");
    row.inviter_name = stmt.text("inviter_name");
    row.inviter_username = stmt.text("inviter_username");
    row.invitee_id = stmt.i64("invitee_id");
    row.invitee_username = stmt.text("invitee_username");
    row.role = stmt.text("role");
    row.status = stmt.text("status");
    row.created_at = stmt.text("created_at");
    row.expires_at = stmt.text("expires_at");
    return row;
}

const char *kInvitationSql = "SELECT i.id, i.ledger_id, l.name AS ledger_name, l.status AS "
                             "ledger_status, i.inviter_id, "
                             "u.display_name AS inviter_name, u.username AS inviter_username, "
                             "i.invitee_id, "
                             "iu.username AS invitee_username, i.role, i.status, "
                             "i.created_at, i.expires_at FROM invitations i "
                             "JOIN ledgers l ON l.id = i.ledger_id "
                             "JOIN users u ON u.id = i.inviter_id "
                             "JOIN users iu ON iu.id = i.invitee_id ";

} // namespace

std::vector<InvitationView> App::list_incoming(const std::string &token) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    std::string sql = std::string(kInvitationSql) + "WHERE i.invitee_id = ? ORDER BY i.id DESC";
    detail::Stmt stmt(conn.get(), sql.c_str());
    stmt.bind(1, user.id);
    std::vector<InvitationView> rows;
    while (stmt.step())
        rows.push_back(read_invitation(stmt));
    return rows;
}

std::vector<InvitationView> App::list_outgoing(const std::string &token, long long ledger_id) {
    User user = require_user(token);
    detail::Connection conn(impl_->path);
    auto member = detail::require_member(conn.get(), ledger_id, user.id);
    if (member.role != "owner")
        throw DomainError("无权操作", "", ledger_id);
    std::string sql = std::string(kInvitationSql) + "WHERE i.ledger_id = ? ORDER BY i.id DESC";
    detail::Stmt stmt(conn.get(), sql.c_str());
    stmt.bind(1, ledger_id);
    std::vector<InvitationView> rows;
    while (stmt.step())
        rows.push_back(read_invitation(stmt));
    return rows;
}

} // namespace ledger
