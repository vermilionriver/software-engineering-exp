#include "ledger/app.hpp"
#include "ledger/common.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace ledger;

namespace {

int g_passed = 0;
int g_failed = 0;

void check_impl(bool cond, const char *expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failed;
    }
}

#define CHECK(expr) check_impl((expr), #expr, __LINE__)

std::string catch_domain_error(const std::function<void()> &fn) {
    try {
        fn();
    } catch (const DomainError &e) {
        return e.message;
    }
    return "";
}

struct TestEnv {
    fs::path dir;
    std::shared_ptr<ManualClock> clock;
    App app;

    TestEnv()
        : dir(fs::temp_directory_path() / ("ledger-lab4-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))),
          clock(std::make_shared<ManualClock>(civil_time(2026, 11, 20, 12, 0, 0))),
          app((fs::create_directories(dir), (dir / "test.db").string()), clock) {}

    ~TestEnv() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    std::string db_path() const { return (dir / "test.db").string(); }
};

struct LedgerFixture {
    TestEnv env;
    Session owner;
    Session reviewer;
    Session member;
    long long ledger_id = 0;
    long long dining_id = 0;
    long long travel_id = 0;
    long long salary_id = 0;
    int seq = 0;

    LedgerFixture() {
        env.app.register_user("alice", "AlicePass123", "Alice");
        env.app.register_user("bob_rev", "BobPass123", "Bob");
        env.app.register_user("carol_m", "CarolPass123", "Carol");
        owner = env.app.login("alice", "AlicePass123");
        reviewer = env.app.login("bob_rev", "BobPass123");
        member = env.app.login("carol_m", "CarolPass123");

        ledger_id = std::stoll(env.app.create_ledger(owner.token, "Lab4测试账本", req()).object_id);
        long long inv_b = std::stoll(env.app.invite(owner.token, ledger_id, "bob_rev", "reviewer", req()).object_id);
        long long inv_c = std::stoll(env.app.invite(owner.token, ledger_id, "carol_m", "member", req()).object_id);
        env.app.accept_invite(reviewer.token, inv_b, req());
        env.app.accept_invite(member.token, inv_c, req());

        for (const auto &cat : env.app.list_categories(owner.token, ledger_id)) {
            if (cat.name == "餐饮") dining_id = cat.id;
            if (cat.name == "交通") travel_id = cat.id;
            if (cat.name == "工资") salary_id = cat.id;
        }
    }

    std::string req() { return "lab4-req-" + std::to_string(++seq); }

    long long add_approved(const std::string &kind, long long cat_id, const std::string &amount,
                           const std::string &when, long long member_uid, bool shared = true) {
        EntryDraft d;
        d.kind = kind;
        d.category_id = cat_id;
        d.amount = amount;
        d.occurred_at = when;
        d.member_user_id = member_uid;
        d.note = "unit-test";
        d.shared = shared;
        Result r = env.app.add_entry(owner.token, ledger_id, req(), d);
        long long eid = std::stoll(r.object_id);
        env.app.approve_entry(reviewer.token, eid, req());
        return eid;
    }
};

/* ============================================================================
 * PART 1: 单元测试（聚焦 budget 子模块 + 缺陷修复回归，共 16 个用例）
 * ============================================================================ */

// UT-01: 设置整本账本总预算并验证报表
void ut_01_set_total_budget() {
    LedgerFixture fx;
    Result r = fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "500.00", fx.req(), 0);
    CHECK(r.message == "预算已设置");
    BudgetReport rep = fx.env.app.budget_report(fx.owner.token, fx.ledger_id, "2026-11");
    CHECK(rep.year_month == "2026-11");
    CHECK(rep.total.has_budget == true);
    CHECK(rep.total.budget_cents == 50000);
    CHECK(rep.total.used_cents == 0);
    CHECK(rep.total.overspent == false);
}

// UT-02: 更新已有整本账本总预算（覆盖 UPDATE 分支）
void ut_02_update_total_budget() {
    LedgerFixture fx;
    fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "500.00", fx.req(), 0);
    fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "300.00", fx.req(), 0);
    BudgetReport rep = fx.env.app.budget_report(fx.owner.token, fx.ledger_id, "2026-11");
    CHECK(rep.total.budget_cents == 30000);
}

// UT-03: 设置并更新单个支出分类预算（覆盖 category_id > 0 的 INSERT 与 UPDATE 分支）
void ut_03_set_and_update_category_budget() {
    LedgerFixture fx;
    fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "100.00", fx.req(), fx.dining_id);
    fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "150.00", fx.req(), fx.dining_id);
    BudgetReport rep = fx.env.app.budget_report(fx.owner.token, fx.ledger_id, "2026-11");
    bool found = false;
    for (const auto &line : rep.categories) {
        if (line.category_id == fx.dining_id) {
            found = true;
            CHECK(line.has_budget == true);
            CHECK(line.budget_cents == 15000);
        }
    }
    CHECK(found);
}

// UT-04: 边界值测试——已用金额恰好等于预算时不应判为超支（验证 Bug 修复 #3）
void ut_04_budget_exact_boundary_not_overspent() {
    LedgerFixture fx;
    fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "100.00", fx.req(), fx.dining_id);
    fx.add_approved("expense", fx.dining_id, "100.00", "2026-11-05 10:00", fx.owner.user_id);
    BudgetReport rep = fx.env.app.budget_report(fx.owner.token, fx.ledger_id, "2026-11");
    for (const auto &line : rep.categories) {
        if (line.category_id == fx.dining_id) {
            CHECK(line.used_cents == 10000);
            CHECK(line.budget_cents == 10000);
            CHECK(line.overspent == false);
        }
    }
}

// UT-05: 边界值测试——已用金额超过预算 1 分钱即判为超支
void ut_05_budget_exceeded_by_one_cent_is_overspent() {
    LedgerFixture fx;
    fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "100.00", fx.req(), fx.dining_id);
    fx.add_approved("expense", fx.dining_id, "100.01", "2026-11-05 10:00", fx.owner.user_id);
    BudgetReport rep = fx.env.app.budget_report(fx.owner.token, fx.ledger_id, "2026-11");
    for (const auto &line : rep.categories) {
        if (line.category_id == fx.dining_id) {
            CHECK(line.used_cents == 10001);
            CHECK(line.overspent == true);
        }
    }
}

// UT-06: 未设置预算的分类即使有支出也不判为超支
void ut_06_no_budget_never_overspent() {
    LedgerFixture fx;
    fx.add_approved("expense", fx.travel_id, "50.00", "2026-11-06 09:00", fx.owner.user_id);
    BudgetReport rep = fx.env.app.budget_report(fx.owner.token, fx.ledger_id, "2026-11");
    for (const auto &line : rep.categories) {
        if (line.category_id == fx.travel_id) {
            CHECK(line.has_budget == false);
            CHECK(line.used_cents == 5000);
            CHECK(line.overspent == false);
        }
    }
}

// UT-07: 非拥有者无权设置预算
void ut_07_non_owner_cannot_set_budget() {
    LedgerFixture fx;
    CHECK(catch_domain_error([&] {
        fx.env.app.set_budget(fx.member.token, fx.ledger_id, "2026-11", "100.00", fx.req(), 0);
    }) == "无权操作");
}

// UT-08: 为不存在的分类设置预算应报错
void ut_08_nonexistent_category_budget_rejected() {
    LedgerFixture fx;
    CHECK(catch_domain_error([&] {
        fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "100.00", fx.req(), 999999);
    }) == "分类不存在");
}

// UT-09: 为收入分类设置预算应报错
void ut_09_income_category_budget_rejected() {
    LedgerFixture fx;
    CHECK(catch_domain_error([&] {
        fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "100.00", fx.req(), fx.salary_id);
    }) == "只能为支出分类设置预算");
}

// UT-10: 非法月份格式与非法预算金额应报错
void ut_10_invalid_month_and_amount_rejected() {
    LedgerFixture fx;
    CHECK(catch_domain_error([&] {
        fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-13", "100.00", fx.req(), 0);
    }) == "月份不合法");
    CHECK(catch_domain_error([&] {
        fx.env.app.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "0.00", fx.req(), 0);
    }) == "金额不合法");
}

// UT-11: stats 按分类与按成员统计，且仅统计已通过记录
void ut_11_stats_by_category_and_member() {
    LedgerFixture fx;
    fx.add_approved("expense", fx.dining_id, "60.00", "2026-11-01 08:00", fx.owner.user_id);
    fx.add_approved("expense", fx.travel_id, "40.00", "2026-11-10 15:00", fx.member.user_id);
    fx.add_approved("income", fx.salary_id, "500.00", "2026-11-12 09:00", fx.owner.user_id, false);
    // 待审核记录不应计入统计
    EntryDraft pending;
    pending.kind = "expense";
    pending.category_id = fx.dining_id;
    pending.amount = "99.00";
    pending.occurred_at = "2026-11-15 10:00";
    pending.member_user_id = fx.owner.user_id;
    fx.env.app.add_entry(fx.owner.token, fx.ledger_id, fx.req(), pending);

    StatsReport st = fx.env.app.stats(fx.owner.token, fx.ledger_id, "2026-11-01", "2026-11-30");
    long long dining_sum = 0, salary_sum = 0;
    for (const auto &row : st.by_category) {
        if (row.id == fx.dining_id) dining_sum = row.total_cents;
        if (row.id == fx.salary_id) salary_sum = row.total_cents;
    }
    CHECK(dining_sum == 6000);
    CHECK(salary_sum == 50000);
    CHECK(st.by_member.size() == 3);
}

// UT-12: stats 起始日期晚于结束日期应报错
void ut_12_stats_invalid_date_range() {
    LedgerFixture fx;
    CHECK(catch_domain_error([&] {
        fx.env.app.stats(fx.owner.token, fx.ledger_id, "2026-11-20", "2026-11-01");
    }) == "日期区间不合法");
}

// UT-13: 回归测试 Bug #1 —— parse_amount 超大整数输入不再触发有符号整数溢出
void ut_13_parse_amount_overflow_safe() {
    CHECK(detail::parse_amount("9999999.99", false) == 999999999LL);
    CHECK(catch_domain_error([] { detail::parse_amount("99999999999999999", true); }) == "金额不合法");
    CHECK(catch_domain_error([] { detail::parse_amount("92233720368547758.00", true); }) == "金额不合法");
    CHECK(catch_domain_error([] { detail::parse_amount("10000000.00", false); }) == "金额不合法");
}

// UT-14: 回归测试 Bug #2 —— parse_bound 对 10 字符非法日期应拒绝
void ut_14_parse_bound_validates_10_char_date() {
    CHECK(detail::parse_bound("2026-11-15", false) == "2026-11-15 00:00:00");
    CHECK(detail::parse_bound("2026-11-15", true) == "2026-11-15 23:59:59");
    CHECK(catch_domain_error([] { detail::parse_bound("2026-99-99", false); }) == "日期区间不合法");
    CHECK(catch_domain_error([] { detail::parse_bound("invalid-dt", true); }) == "日期区间不合法");
}

// UT-15: 回归测试 Bug #4 —— 并发相同 request_id 幂等键不触发主键冲突异常
void ut_15_concurrent_idempotency_no_race() {
    LedgerFixture fx;
    std::atomic<int> first_ok{0};
    std::atomic<int> replayed{0};
    std::atomic<int> unexpected_err{0};
    std::vector<std::thread> workers;
    for (int i = 0; i < 6; ++i) {
        workers.emplace_back([&] {
            App local(fx.env.db_path(), fx.env.clock);
            try {
                Result r = local.set_budget(fx.owner.token, fx.ledger_id, "2026-11", "250.00", "same-idem-key-1", 0);
                if (r.replayed)
                    replayed.fetch_add(1);
                else
                    first_ok.fetch_add(1);
            } catch (const std::exception &) {
                unexpected_err.fetch_add(1);
            }
        });
    }
    for (auto &t : workers) t.join();
    CHECK(unexpected_err.load() == 0);
    CHECK(first_ok.load() == 1);
    CHECK(replayed.load() == 5);
}

/* ============================================================================
 * PART 2: 集成测试（自底向上串联 7 个模块：auth -> members -> entries ->
 *         query -> budget -> settlement -> logs）
 * ============================================================================ */

void it_full_7_module_lifecycle() {
    TestEnv env;
    int seq = 0;
    auto req = [&] { return "it-req-" + std::to_string(++seq); };

    // 模块 1: auth —— 注册、登录、会话校验
    User u1 = env.app.register_user("owner_it", "OwnerPass1", "张拥有");
    User u2 = env.app.register_user("review_it", "ReviewPass1", "李审核");
    User u3 = env.app.register_user("member_it", "MemberPass1", "王成员");
    Session s_owner = env.app.login("owner_it", "OwnerPass1");
    Session s_rev = env.app.login("review_it", "ReviewPass1");
    Session s_mem = env.app.login("member_it", "MemberPass1");
    CHECK(env.app.require_user(s_owner.token).id == u1.id);

    // 模块 2: members —— 创建账本、自定义分类、邀请并接受加入
    long long lid = std::stoll(env.app.create_ledger(s_owner.token, "宿舍日常账本", req()).object_id);
    long long custom_cat = std::stoll(env.app.add_category(s_owner.token, lid, "水电费", "expense", req()).object_id);
    long long inv1 = std::stoll(env.app.invite(s_owner.token, lid, "review_it", "reviewer", req()).object_id);
    long long inv2 = std::stoll(env.app.invite(s_owner.token, lid, "member_it", "member", req()).object_id);
    env.app.accept_invite(s_rev.token, inv1, req());
    env.app.accept_invite(s_mem.token, inv2, req());
    CHECK(env.app.list_members(s_owner.token, lid).size() == 3);

    // 模块 3: entries —— 新增、驳回、修改、重提、审核通过
    EntryDraft d1;
    d1.kind = "expense";
    d1.category_id = custom_cat;
    d1.amount = "90.00";
    d1.occurred_at = "2026-11-05 14:00";
    d1.member_user_id = u1.id;
    d1.note = "十一月宿舍电费";
    d1.shared = true;
    long long e1 = std::stoll(env.app.add_entry(s_owner.token, lid, req(), d1).object_id);

    // 审核员驳回 -> 作者修改金额 -> 重新提交 -> 审核员通过
    env.app.reject_entry(s_rev.token, e1, "电费单据金额核对有误需要更正为120元", req());
    CHECK(env.app.get_entry(s_owner.token, e1).status == "rejected");

    EntryPatch patch;
    patch.amount = "120.00";
    env.app.modify_entry(s_owner.token, e1, req(), patch);
    env.app.resubmit_entry(s_owner.token, e1, req());
    env.app.approve_entry(s_rev.token, e1, req());
    CHECK(env.app.get_entry(s_owner.token, e1).status == "approved");
    CHECK(env.app.get_entry(s_owner.token, e1).amount_cents == 12000);

    // 成员再记一笔并审核通过
    EntryDraft d2;
    d2.kind = "expense";
    d2.category_id = custom_cat;
    d2.amount = "30.00";
    d2.occurred_at = "2026-11-10 18:30";
    d2.member_user_id = u3.id;
    d2.note = "十一月宿舍水费";
    d2.shared = true;
    long long e2 = std::stoll(env.app.add_entry(s_mem.token, lid, req(), d2).object_id);
    env.app.approve_entry(s_rev.token, e2, req());

    // 模块 4: query —— 多条件筛选与分页查询
    EntryFilter f;
    f.category_id = custom_cat;
    f.status = "approved";
    f.occurred_from = "2026-11-01";
    f.occurred_to = "2026-11-30";
    f.amount_min = "20.00";
    f.amount_max = "200.00";
    QueryPage page = env.app.search_entries(s_mem.token, lid, f);
    CHECK(page.total == 2);
    CHECK(page.items.size() == 2);

    // 模块 5: budget —— 设置预算并校验预算报告与统计汇总
    env.app.set_budget(s_owner.token, lid, "2026-11", "150.00", req(), custom_cat);
    BudgetReport brep = env.app.budget_report(s_owner.token, lid, "2026-11");
    CHECK(brep.total.used_cents == 15000);
    for (const auto &line : brep.categories) {
        if (line.category_id == custom_cat) {
            CHECK(line.used_cents == 15000);
            CHECK(line.overspent == false); // 恰好等于预算 150.00，不超支
        }
    }
    StatsReport srep = env.app.stats(s_owner.token, lid, "2026-11-01", "2026-11-30");
    CHECK(!srep.by_member.empty());

    // 模块 6: settlement —— 结算分摊并验证净额守恒与结算后禁止作废
    Result sr = env.app.settle(s_owner.token, lid, "2026-11-01", "2026-11-30", req());
    Settlement sheet = env.app.get_settlement(s_owner.token, std::stoll(sr.object_id));
    CHECK(sheet.snapshot_count == 2);
    CHECK(sheet.snapshot_total_cents == 15000);
    long long net_sum = 0;
    for (const auto &n : sheet.nets) {
        net_sum += n.net_cents;
        if (n.user_id == u1.id) CHECK(n.net_cents == 7000);  // 垫付 120 - 应付 50 = +70
        if (n.user_id == u2.id) CHECK(n.net_cents == -5000); // 垫付 0   - 应付 50 = -50
        if (n.user_id == u3.id) CHECK(n.net_cents == -2000); // 垫付 30  - 应付 50 = -20
    }
    CHECK(net_sum == 0);
    CHECK(catch_domain_error([&] {
        env.app.void_entry(s_owner.token, e1, "尝试作废已经纳入结算单的历史记录", req());
    }) == "记录已纳入结算");

    // 模块 7: logs —— 审计日志完整性与成员可见性隔离
    auto owner_logs = env.app.search_logs(s_owner.token, lid, 0, "", "2026-11-01", "2026-11-30");
    auto member_logs = env.app.search_logs(s_mem.token, lid, 0, "", "2026-11-01", "2026-11-30");
    CHECK(owner_logs.size() >= 10);
    CHECK(member_logs.size() < owner_logs.size());
    for (const auto &row : member_logs) {
        CHECK(row.operator_id == u3.id);
    }

    // 登出后会话失效
    env.app.logout(s_owner.token);
    CHECK(catch_domain_error([&] { env.app.require_user(s_owner.token); }) == "会话已失效");
}

} // namespace

int main() {
    ut_01_set_total_budget();
    ut_02_update_total_budget();
    ut_03_set_and_update_category_budget();
    ut_04_budget_exact_boundary_not_overspent();
    ut_05_budget_exceeded_by_one_cent_is_overspent();
    ut_06_no_budget_never_overspent();
    ut_07_non_owner_cannot_set_budget();
    ut_08_nonexistent_category_budget_rejected();
    ut_09_income_category_budget_rejected();
    ut_10_invalid_month_and_amount_rejected();
    ut_11_stats_by_category_and_member();
    ut_12_stats_invalid_date_range();
    ut_13_parse_amount_overflow_safe();
    ut_14_parse_bound_validates_10_char_date();
    ut_15_concurrent_idempotency_no_race();
    it_full_7_module_lifecycle();

    std::cout << "Lab4 Unit & Integration Tests: " << g_passed << " assertions passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}
