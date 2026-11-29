#include "ledger/demo.hpp"

#include "ledger/app.hpp"
#include "ledger/error.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <sstream>

namespace ledger {
namespace {

long long category_id(const std::vector<Category> &rows, const std::string &name) {
    for (const auto &row : rows) {
        if (row.name == name)
            return row.id;
    }
    throw DomainError("分类不存在");
}

long long user_id_of(const std::vector<Member> &rows, const std::string &display_name) {
    for (const auto &row : rows) {
        if (row.display_name == display_name)
            return row.user_id;
    }
    throw DomainError("成员不存在");
}

std::string yuan(long long cents) {
    bool negative = cents < 0;
    long long absolute = negative ? -cents : cents;
    std::ostringstream out;
    if (negative)
        out << '-';
    out << (absolute / 100) << '.';
    int fraction = static_cast<int>(absolute % 100);
    if (fraction < 10)
        out << '0';
    out << fraction;
    return out.str();
}

std::string format_time(std::chrono::system_clock::time_point point) {
    std::time_t raw = std::chrono::system_clock::to_time_t(point);
    std::tm parts{};
    localtime_r(&raw, &parts);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &parts);
    return buffer;
}

std::string month_text(std::chrono::system_clock::time_point point) {
    std::time_t raw = std::chrono::system_clock::to_time_t(point);
    std::tm parts{};
    localtime_r(&raw, &parts);
    char buffer[16];
    std::strftime(buffer, sizeof(buffer), "%Y-%m", &parts);
    return buffer;
}

std::chrono::system_clock::time_point stamp(std::chrono::system_clock::time_point start, int day, int hour, int minute, std::chrono::system_clock::time_point now) {
    std::time_t raw = std::chrono::system_clock::to_time_t(start);
    std::tm parts{};
    localtime_r(&raw, &parts);
    auto candidate = civil_time(parts.tm_year + 1900, parts.tm_mon + 1, day, hour, minute, 0);
    return candidate > now ? now : candidate;
}

std::string month_first(std::chrono::system_clock::time_point point) { return month_text(point) + "-01"; }

std::string month_last(std::chrono::system_clock::time_point point) {
    std::time_t raw = std::chrono::system_clock::to_time_t(point);
    std::tm parts{};
    localtime_r(&raw, &parts);
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int year = parts.tm_year + 1900;
    int limit = days[parts.tm_mon + 1];
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (parts.tm_mon + 1 == 2 && leap)
        limit = 29;
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", year, parts.tm_mon + 1, limit);
    return buffer;
}

void print_nets(const Settlement &sheet) {
    long long sum = 0;
    std::cout << "结算单 " << sheet.code << "  " << sheet.start_date << " 至 " << sheet.end_date << "\n";
    std::cout << "  成员      已付      应付      净额\n";
    for (const auto &net : sheet.nets) {
        sum += net.net_cents;
        std::cout << "  " << net.display_name;
        std::cout << std::string(net.display_name.size() >= 6 ? 2 : 8 - net.display_name.size() * 2, ' ');
        std::cout << yuan(net.paid_cents) << "    " << yuan(net.owed_cents) << "    " << yuan(net.net_cents) << "\n";
    }
    std::cout << "快照合计: " << yuan(sheet.snapshot_total_cents) << "    净额之和（分）: " << sum << "\n";
}

} // namespace

int run_demo(const std::string &path) {
    std::remove(path.c_str());
    std::time_t raw_now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm parts{};
    localtime_r(&raw_now, &parts);
    auto now = civil_time(parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, 0);
    auto clock = std::make_shared<ManualClock>(now);
    App app(path, clock);

    app.register_user("user_alpha", "UserAlpha1", "成员甲");
    app.register_user("user_beta", "UserBeta01", "成员乙");
    app.register_user("user_gamma", "UserGamma1", "成员丙");
    Session owner = app.login("user_alpha", "UserAlpha1");
    Session reviewer = app.login("user_beta", "UserBeta01");
    Session member = app.login("user_gamma", "UserGamma1");

    Result created = app.create_ledger(owner.token, "三号寝室", "demo-create");
    long long ledger_id = std::stoll(created.object_id);
    Result to_reviewer = app.invite(owner.token, ledger_id, "user_beta", "reviewer", "demo-invite-lin");
    Result to_member = app.invite(owner.token, ledger_id, "user_gamma", "member", "demo-invite-zhou");
    app.accept_invite(reviewer.token, std::stoll(to_reviewer.object_id), "demo-accept-lin");
    app.accept_invite(member.token, std::stoll(to_member.object_id), "demo-accept-zhou");

    auto categories = app.list_categories(owner.token, ledger_id);
    long long dining = category_id(categories, "餐饮");
    long long travel = category_id(categories, "交通");
    long long wage = category_id(categories, "工资");
    auto members = app.list_members(owner.token, ledger_id);
    long long alpha = user_id_of(members, "成员甲");
    long long gamma = user_id_of(members, "成员丙");

    std::time_t month_raw = std::chrono::system_clock::to_time_t(now);
    std::tm month_parts{};
    localtime_r(&month_raw, &month_parts);
    int settlement_year = month_parts.tm_mon + 1 > 9 ? month_parts.tm_year + 1900 : month_parts.tm_year + 1899;
    auto settlement_start = civil_time(settlement_year, 9, 1, 0, 0, 0);
    auto month_start = civil_time(month_parts.tm_year + 1900, month_parts.tm_mon + 1, 1, 0, 0, 0);
    std::string settlement_first = month_first(settlement_start);
    std::string settlement_last = month_last(settlement_start);
    std::string current_month = month_text(now);

    auto add_approved = [&](const Session &author, const Session &approver, long long who, long long category, const std::string &amount, const std::string &when, const std::string &kind, const std::string &request) {
        EntryDraft draft;
        draft.kind = kind;
        draft.category_id = category;
        draft.amount = amount;
        draft.occurred_at = when;
        draft.member_user_id = who;
        draft.note = "";
        draft.shared = kind == "expense";
        Result row = app.add_entry(author.token, ledger_id, request, draft);
        app.approve_entry(approver.token, std::stoll(row.object_id), request + "-ok");
        return row;
    };

    add_approved(owner, reviewer, alpha, dining, "30.00", format_time(stamp(settlement_start, 15, 12, 0, now)), "expense", "demo-sep");
    Result settled = app.settle(owner.token, ledger_id, settlement_first, settlement_last, "demo-settle");
    Settlement sheet = app.get_settlement(owner.token, std::stoll(settled.object_id));

    add_approved(member, reviewer, gamma, dining, "120.00", format_time(stamp(month_start, 5, 18, 0, now)), "expense", "demo-dining-zhou");
    add_approved(owner, reviewer, alpha, dining, "100.00", format_time(stamp(month_start, 18, 12, 30, now)), "expense", "demo-dining-owner");
    add_approved(reviewer, owner, user_id_of(members, "成员乙"), travel, "47.50", format_time(stamp(month_start, 20, 9, 0, now)), "expense", "demo-travel-lin");
    add_approved(member, reviewer, gamma, wage, "200.00", format_time(stamp(month_start, 2, 9, 0, now)), "income", "demo-wage-zhou");

    app.set_budget(owner.token, ledger_id, current_month, "600.00", "demo-budget-total", 0);
    app.set_budget(owner.token, ledger_id, current_month, "200.00", "demo-budget-dining", dining);
    StatsReport stats = app.stats(owner.token, ledger_id, month_first(now), month_last(now));
    BudgetReport budgets = app.budget_report(owner.token, ledger_id, current_month);

    EntryDraft pending;
    pending.kind = "expense";
    pending.category_id = dining;
    pending.amount = "15.00";
    pending.occurred_at = format_time(stamp(month_start, 2, 19, 30, now));
    pending.member_user_id = gamma;
    pending.note = "待审核，不进统计";
    pending.shared = true;
    app.add_entry(member.token, ledger_id, "demo-pending", pending);

    std::string late_day = format_time(stamp(settlement_start, 20, 8, 0, now));
    add_approved(member, owner, gamma, dining, "10.00", late_day, "expense", "demo-late");
    Settlement again = app.get_settlement(owner.token, sheet.id);
    std::string overlap;
    try {
        app.settle(owner.token, ledger_id, settlement_first, settlement_last, "demo-settle-again");
        overlap = "没有拒绝";
    } catch (const DomainError &error) {
        overlap = error.message;
    }

    app.register_user("user_delta", "UserDelta1", "成员丁");
    Session delta_session = app.login("user_delta", "UserDelta1");
    Result lab = app.create_ledger(delta_session.token, "实验室聚餐", "demo-lab");
    app.invite(delta_session.token, std::stoll(lab.object_id), "user_alpha", "member", "demo-lab-invite");

    Result photo = app.create_ledger(reviewer.token, "摄影社活动经费", "demo-photo");
    long long photo_id = std::stoll(photo.object_id);
    Result photo_invite = app.invite(reviewer.token, photo_id, "user_alpha", "reviewer", "demo-photo-invite");
    app.accept_invite(owner.token, std::stoll(photo_invite.object_id), "demo-photo-accept");
    auto photo_categories = app.list_categories(owner.token, photo_id);
    EntryDraft photo_draft;
    photo_draft.kind = "expense";
    photo_draft.category_id = category_id(photo_categories, "餐饮");
    photo_draft.amount = "1280.00";
    photo_draft.occurred_at = format_time(stamp(month_start, 12, 19, 0, now));
    photo_draft.member_user_id = user_id_of(members, "成员乙");
    photo_draft.note = "社团聚餐";
    photo_draft.shared = true;
    Result photo_row = app.add_entry(reviewer.token, photo_id, "demo-photo-entry", photo_draft);
    app.approve_entry(owner.token, std::stoll(photo_row.object_id), "demo-photo-approve");

    Result trip = app.create_ledger(member.token, "2026 春游结账", "demo-trip");
    long long trip_id = std::stoll(trip.object_id);
    Result trip_invite = app.invite(member.token, trip_id, "user_alpha", "member", "demo-trip-invite");
    app.accept_invite(owner.token, std::stoll(trip_invite.object_id), "demo-trip-accept");
    auto trip_categories = app.list_categories(owner.token, trip_id);
    EntryDraft trip_draft;
    trip_draft.kind = "expense";
    trip_draft.category_id = category_id(trip_categories, "交通");
    trip_draft.amount = "860.00";
    trip_draft.occurred_at = format_time(stamp(month_start, 8, 10, 0, now));
    trip_draft.member_user_id = gamma;
    trip_draft.note = "春游包车";
    trip_draft.shared = true;
    Result trip_row = app.add_entry(member.token, trip_id, "demo-trip-entry", trip_draft);
    app.approve_entry(member.token, std::stoll(trip_row.object_id), "demo-trip-approve");
    app.archive_ledger(member.token, trip_id, "demo-trip-archive");

    std::string password_hash = app.password_hash_for("user_alpha");

    std::cout << "多人共享记账\n";
    std::cout << "数据库: " << path << "\n";
    std::cout << "示例账本: "
                 "三号寝室。成员甲是拥有者，成员乙是审核成员，成员丙是普通成员。\n\n";
    std::cout << "口令没有按明文保存。\n";
    std::cout << "成员甲的口令哈希: " << password_hash << "\n";
    std::cout << "哈希与 UserAlpha1 不相同。\n\n";
    print_nets(sheet);
    std::cout << "\n";

    long long spent = 0;
    for (const auto &row : stats.by_category) {
        if (row.kind == "expense")
            spent += row.total_cents;
    }
    std::cout << current_month << " 已通过支出合计: " << yuan(spent) << "\n";
    std::cout << "  分类    类型    合计\n";
    for (const auto &row : stats.by_category) {
        if (row.total_cents == 0)
            continue;
        std::cout << "  " << row.name << "    " << (row.kind == "expense" ? "支出" : "收入") << "    " << yuan(row.total_cents) << "\n";
    }
    std::cout << "  预算    已用    预算额    超支\n";
    for (const auto &line : budgets.categories) {
        std::cout << "  " << line.name << "    " << yuan(line.used_cents) << "    " << (line.has_budget ? yuan(line.budget_cents) : "未设置") << "    " << (line.overspent ? "是" : "否") << "\n";
    }

    std::cout << "\n结算之后又通过了一笔 " << late_day << " 的 10.00 元支出。\n";
    std::cout << "再次查询 " << again.code << "，快照合计仍是 " << yuan(again.snapshot_total_cents) << "。\n";
    std::cout << "对同一区间再结算: " << overlap << "。\n\n";
    std::cout << "示例跑完。上面这几项可以当作运行结果。\n";
    return 0;
}

} // namespace ledger
