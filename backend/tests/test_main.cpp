#include "ledger/app.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using namespace ledger;

namespace {

int g_failures = 0;

void expect(bool condition, const char *text, int line) {
    if (!condition) {
        std::cerr << "FAIL " << line << " " << text << "\n";
        ++g_failures;
    }
}

#include "check.hpp"

std::string catch_message(const std::function<void()> &fn) {
    try {
        fn();
    } catch (const DomainError &error) {
        return error.message;
    }
    return "";
}

struct World {
    fs::path dir;                       // 临时目录
    std::shared_ptr<ManualClock> clock; // 可拨动的时钟
    App app;                            // 连到临时库的账本

    World() : dir(fs::temp_directory_path() / ("ledger-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))), clock(std::make_shared<ManualClock>(civil_time(2026, 11, 27, 18, 0, 0))), app((fs::create_directories(dir), (dir / "book.db").string()), clock) {}

    ~World() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }

    std::string path() const { return (dir / "book.db").string(); }
};

struct Book {
    World world;               // 测试环境
    Session owner;             // 拥有者的登录会话
    Session reviewer;          // 审核者的登录会话
    Session member;            // 普通成员的登录会话
    long long ledger = 0;      // 账本编号
    long long dining = 0;      // 餐饮分类编号
    long long travel = 0;      // 交通分类编号
    long long owner_id = 0;    // 拥有者用户编号
    long long reviewer_id = 0; // 审核者用户编号
    long long member_id = 0;   // 普通成员用户编号
    int sequence = 0;          // 已用过的请求号序号

    Book() {
        world.app.register_user("avery", "AveryPass1", "Avery");
        world.app.register_user("blake", "BlakePass1", "Blake");
        world.app.register_user("corey", "CoreyPass1", "Corey");
        owner = world.app.login("avery", "AveryPass1");
        reviewer = world.app.login("blake", "BlakePass1");
        member = world.app.login("corey", "CoreyPass1");
        ledger = std::stoll(world.app.create_ledger(owner.token, "City Weekend", next()).object_id);
        long long blake = std::stoll(world.app.invite(owner.token, ledger, "blake", "reviewer", next()).object_id);
        long long corey = std::stoll(world.app.invite(owner.token, ledger, "corey", "member", next()).object_id);
        world.app.accept_invite(reviewer.token, blake, next());
        world.app.accept_invite(member.token, corey, next());
        for (const auto &category : world.app.list_categories(owner.token, ledger)) {
            if (category.name == "餐饮")
                dining = category.id;
            if (category.name == "交通")
                travel = category.id;
        }
        for (const auto &person : world.app.list_members(owner.token, ledger)) {
            if (person.username == "avery")
                owner_id = person.user_id;
            if (person.username == "blake")
                reviewer_id = person.user_id;
            if (person.username == "corey")
                member_id = person.user_id;
        }
    }

    std::string next() { return "req-" + std::to_string(++sequence); }

    Result add(const std::string &amount, const std::string &when, long long category, long long user, bool shared = true, const std::string &kind = "expense") {
        EntryDraft draft;
        draft.kind = kind;
        draft.category_id = category;
        draft.amount = amount;
        draft.occurred_at = when;
        draft.member_user_id = user;
        draft.note = "note";
        draft.shared = shared;
        return world.app.add_entry(owner.token, ledger, next(), draft);
    }
};

void test_login_and_hash() {
    World world;
    world.app.register_user("avery", "AveryPass1", "Avery");
    std::string stored = world.app.password_hash_for("avery");
    CHECK(stored != "AveryPass1");
    CHECK(stored.find("AveryPass1") == std::string::npos);
    CHECK(catch_message([&] { world.app.login("avery", "wrong-password"); }) == "账号或密码错误");
    CHECK(catch_message([&] { world.app.login("missing", "AveryPass1"); }) == "账号或密码错误");
    CHECK(catch_message([&] { world.app.register_user("avery", "AveryPass1", "Avery"); }) == "用户名已被使用");
}

void test_owner_self_review_then_blocked() {
    World world;
    world.app.register_user("avery", "AveryPass1", "Avery");
    Session owner = world.app.login("avery", "AveryPass1");
    long long ledger = std::stoll(world.app.create_ledger(owner.token, "Solo", "solo").object_id);
    long long dining = 0;
    long long user_id = 0;
    for (const auto &category : world.app.list_categories(owner.token, ledger)) {
        if (category.name == "餐饮")
            dining = category.id;
    }
    for (const auto &person : world.app.list_members(owner.token, ledger))
        user_id = person.user_id;
    EntryDraft draft;
    draft.kind = "expense";
    draft.category_id = dining;
    draft.amount = "12.00";
    draft.occurred_at = "2026-10-01 10:00";
    draft.member_user_id = user_id;
    draft.note = "alone";
    Result added = world.app.add_entry(owner.token, ledger, "add", draft);
    Result approved = world.app.approve_entry(owner.token, std::stoll(added.object_id), "same");
    Result replay = world.app.approve_entry(owner.token, std::stoll(added.object_id), "same");
    CHECK(replay.replayed);
    CHECK(replay.object_id == approved.object_id);
    world.app.register_user("blake", "BlakePass1", "Blake");
    Session reviewer = world.app.login("blake", "BlakePass1");
    long long invite = std::stoll(world.app.invite(owner.token, ledger, "blake", "reviewer", "inv").object_id);
    world.app.accept_invite(reviewer.token, invite, "acc");
    EntryDraft second = draft;
    second.amount = "8.00";
    Result later = world.app.add_entry(owner.token, ledger, "add2", second);
    CHECK(catch_message([&] { world.app.approve_entry(owner.token, std::stoll(later.object_id), "no"); }) == "不能审核自己填写的记录");
}

void test_october_and_september() {
    Book book;
    Result september = book.add("30.00", "2026-09-15 12:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(september.object_id), book.next());
    Result settled = book.world.app.settle(book.owner.token, book.ledger, "2026-09-01", "2026-09-30", book.next());
    CHECK(settled.message == "S09");
    Settlement sheet = book.world.app.get_settlement(book.owner.token, std::stoll(settled.object_id));
    long long sum = 0;
    for (const auto &net : sheet.nets)
        sum += net.net_cents;
    CHECK(sum == 0);
    CHECK(sheet.snapshot_total_cents == 3000);
    Result lunch = book.add("220.00", "2026-10-08 13:00", book.dining, book.owner_id);
    Result ride = book.add("47.50", "2026-10-09 09:30", book.travel, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(lunch.object_id), book.next());
    book.world.app.approve_entry(book.reviewer.token, std::stoll(ride.object_id), book.next());
    book.world.app.set_budget(book.owner.token, book.ledger, "2026-10", "200.00", book.next(), book.dining);
    BudgetReport report = book.world.app.budget_report(book.owner.token, book.ledger, "2026-10");
    long long spent = 0;
    bool dining_over = false;
    bool travel_over = true;
    for (const auto &line : report.categories) {
        spent += line.used_cents;
        if (line.name == "餐饮") {
            dining_over = line.overspent && line.used_cents == 22000 && line.budget_cents == 20000;
        }
        if (line.name == "交通")
            travel_over = line.overspent;
    }
    CHECK(dining_over);
    CHECK(!travel_over);
    CHECK(spent == 26750);
    Result later = book.add("10.00", "2026-09-20 18:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(later.object_id), book.next());
    Settlement again = book.world.app.get_settlement(book.owner.token, sheet.id);
    CHECK(again.snapshot_total_cents == 3000);
    CHECK(catch_message([&] { book.world.app.settle(book.owner.token, book.ledger, "2026-09-01", "2026-09-30", book.next()); }) == "结算区间重叠");
}

void test_invalid_amount_and_income() {
    Book book;
    CHECK(catch_message([&] { book.add("0", "2026-10-01 10:00", book.dining, book.owner_id); }) == "金额不合法");
    long long wage = 0;
    for (const auto &category : book.world.app.list_categories(book.owner.token, book.ledger)) {
        if (category.name == "工资")
            wage = category.id;
    }
    CHECK(catch_message([&] { book.add("100.00", "2026-10-01 10:00", wage, book.owner_id, true, "income"); }) == "收入不能分摊");
}

void test_void_and_stats() {
    Book book;
    Result first = book.add("30.00", "2026-10-02 10:00", book.dining, book.owner_id);
    Result second = book.add("80.00", "2026-10-03 10:00", book.dining, book.owner_id);
    Result pending = book.add("50.00", "2026-10-04 10:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(first.object_id), book.next());
    book.world.app.approve_entry(book.reviewer.token, std::stoll(second.object_id), book.next());
    CHECK(catch_message([&] { book.world.app.void_entry(book.owner.token, std::stoll(first.object_id), "太短", book.next()); }) == "作废原因长度不合法");
    book.world.app.void_entry(book.owner.token, std::stoll(first.object_id), "这笔支出记错了，不能算进统计。", book.next());
    StatsReport after_void = book.world.app.stats(book.owner.token, book.ledger, "2026-10-01", "2026-10-31");
    long long dining_total = 0;
    for (const auto &row : after_void.by_category) {
        if (row.name == "餐饮")
            dining_total = row.total_cents;
    }
    CHECK(dining_total == 8000);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(pending.object_id), book.next());
    StatsReport after_approve = book.world.app.stats(book.owner.token, book.ledger, "2026-10-01", "2026-10-31");
    dining_total = 0;
    for (const auto &row : after_approve.by_category) {
        if (row.name == "餐饮")
            dining_total = row.total_cents;
    }
    CHECK(dining_total == 13000);
}

void test_logs_are_private() {
    Book book;
    CHECK(catch_message([&] { book.add("0", "2026-10-01 10:00", book.dining, book.owner_id); }).empty() == false);
    CHECK(catch_message([&] { book.world.app.settle(book.owner.token, book.ledger, "2026-08-01", "2026-08-31", book.next()); }) == "没有可分摊的支出");
    auto member_logs = book.world.app.search_logs(book.member.token, book.ledger, book.owner_id, "", "", "");
    CHECK(member_logs.empty());
    auto own_logs = book.world.app.search_logs(book.member.token, book.ledger, 0, "", "", "");
    CHECK(!own_logs.empty());
    for (const auto &row : own_logs)
        CHECK(row.operator_id == book.member_id);
    auto owner_logs = book.world.app.search_logs(book.owner.token, book.ledger, 0, "结算", "", "");
    CHECK(!owner_logs.empty());
    CHECK(!owner_logs[0].success);
}

void test_missing_request_and_crash() {
    Book book;
    CHECK(catch_message([&] { book.add("12.00", "2026-10-01 10:00", book.dining, book.owner_id); }) == "");
    EntryDraft draft;
    draft.kind = "expense";
    draft.category_id = book.dining;
    draft.amount = "9.00";
    draft.occurred_at = "2026-10-02 10:00";
    draft.member_user_id = book.owner_id;
    draft.note = "x";
    CHECK(catch_message([&] { book.world.app.add_entry(book.owner.token, book.ledger, "", draft); }) == "缺少请求号");
    book.world.app.set_crash_before_commit([] { throw std::runtime_error("killed"); });
    Result first = book.add("15.00", "2026-10-05 10:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(first.object_id), book.next());
    bool crashed = false;
    try {
        book.world.app.settle(book.owner.token, book.ledger, "2026-10-01", "2026-10-31", "crash-once");
    } catch (const std::runtime_error &error) {
        crashed = std::string(error.what()) == "killed";
    }
    CHECK(crashed);
    book.world.app.set_crash_before_commit(nullptr);
    Result retried = book.world.app.settle(book.owner.token, book.ledger, "2026-10-01", "2026-10-31", "crash-once");
    CHECK(!retried.replayed);
    CHECK(book.world.app.ledger_counts(book.ledger).settlements == 1);
}

void test_invitation_expiry() {
    World world;
    world.app.register_user("avery", "AveryPass1", "Avery");
    world.app.register_user("blake", "BlakePass1", "Blake");
    Session owner = world.app.login("avery", "AveryPass1");
    long long ledger = std::stoll(world.app.create_ledger(owner.token, "City Weekend", "c").object_id);
    long long invite = std::stoll(world.app.invite(owner.token, ledger, "blake", "member", "i").object_id);
    world.clock->advance(std::chrono::hours(24 * 7));
    Session reviewer = world.app.login("blake", "BlakePass1");
    CHECK(catch_message([&] { world.app.accept_invite(reviewer.token, invite, "late"); }) == "邀请已失效");
}

void test_query_page_and_non_member() {
    Book book;
    for (int i = 0; i < 25; ++i) {
        char when[32];
        std::snprintf(when, sizeof(when), "2026-10-01 %02d:00", i % 24);
        Result added = book.add(i < 12 ? "5.50" : "1.00", when, i < 12 ? book.travel : book.dining, book.owner_id);
        book.world.app.approve_entry(book.reviewer.token, std::stoll(added.object_id), book.next());
    }
    EntryFilter filter;
    filter.category_id = book.travel;
    filter.occurred_from = "2026-10-01";
    filter.occurred_to = "2026-10-01";
    QueryPage page = book.world.app.search_entries(book.owner.token, book.ledger, filter);
    CHECK(page.total == 12);
    CHECK(page.items.size() == 12);
    EntryFilter all;
    QueryPage first = book.world.app.search_entries(book.owner.token, book.ledger, all);
    all.page = 2;
    QueryPage second = book.world.app.search_entries(book.owner.token, book.ledger, all);
    CHECK(first.items.size() == 20);
    CHECK(second.items.size() == 5);
    book.world.app.register_user("drew", "DrewPass01", "Drew");
    Session stranger = book.world.app.login("drew", "DrewPass01");
    CHECK(catch_message([&] { book.world.app.search_entries(stranger.token, book.ledger, EntryFilter{}); }) == "非成员不能访问该账本");
}

void test_archive_and_correction() {
    Book book;
    Result row = book.add("18.00", "2026-09-10 11:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(row.object_id), book.next());
    book.world.app.settle(book.owner.token, book.ledger, "2026-09-01", "2026-09-30", book.next());
    EntryDraft correction;
    correction.kind = "expense";
    correction.category_id = book.dining;
    correction.amount = "18.00";
    correction.occurred_at = "2026-09-12 11:00";
    correction.member_user_id = book.owner_id;
    correction.note = "fix";
    correction.shared = true;
    correction.corrects_id = std::stoll(row.object_id);
    CHECK(catch_message([&] { book.world.app.add_entry(book.owner.token, book.ledger, book.next(), correction); }) == "更正发生时间落入已结算区间");
    correction.occurred_at = "2026-10-12 11:00";
    Result fixed = book.world.app.add_entry(book.owner.token, book.ledger, book.next(), correction);
    CHECK(!fixed.object_id.empty());
    CHECK(catch_message([&] {
              EntryPatch patch;
              patch.amount = "19.00";
              book.world.app.modify_entry(book.owner.token, std::stoll(row.object_id), book.next(), patch);
          }) == "不能直接修改已通过记录");
    book.world.app.archive_ledger(book.owner.token, book.ledger, book.next());
    CHECK(catch_message([&] { book.add("3.00", "2026-10-13 11:00", book.dining, book.owner_id); }) == "账本已归档");
    CHECK(!book.world.app.list_ledgers(book.owner.token).empty());
}

void test_remove_and_leave() {
    Book book;
    Result pending = book.add("6.00", "2026-10-06 10:00", book.dining, book.member_id);
    Entry entry = book.world.app.get_entry(book.owner.token, std::stoll(pending.object_id));
    CHECK(entry.author_id == book.owner_id);
    EntryDraft by_member;
    by_member.kind = "expense";
    by_member.category_id = book.dining;
    by_member.amount = "7.00";
    by_member.occurred_at = "2026-10-06 11:00";
    by_member.member_user_id = book.member_id;
    by_member.note = "member wrote";
    by_member.shared = true;
    Result authored = book.world.app.add_entry(book.member.token, book.ledger, book.next(), by_member);
    CHECK(catch_message([&] { book.world.app.leave_ledger(book.member.token, book.ledger, book.next()); }) == "仍有待审核记录，不能退出");
    Result removed = book.world.app.remove_member(book.owner.token, book.ledger, book.member_id, book.next());
    CHECK(removed.withdrawn >= 1);
    CHECK(book.world.app.get_entry(book.owner.token, std::stoll(authored.object_id)).status == "withdrawn");
    CHECK(catch_message([&] { book.world.app.leave_ledger(book.owner.token, book.ledger, book.next()); }) == "拥有者不能直接退出");
}

void test_split_remainder_and_overlap_race() {
    Book book;
    Result row = book.add("10.00", "2026-07-02 10:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(row.object_id), book.next());
    Result settled = book.world.app.settle(book.owner.token, book.ledger, "2026-07-01", "2026-07-31", book.next());
    Settlement sheet = book.world.app.get_settlement(book.owner.token, std::stoll(settled.object_id));
    long long owner_owed = 0;
    long long other_owed = 0;
    for (const auto &net : sheet.nets) {
        if (net.user_id == book.owner_id)
            owner_owed = net.owed_cents;
        else
            other_owed += net.owed_cents;
    }
    CHECK(owner_owed == 334);
    CHECK(other_owed == 666);
    Result august = book.add("20.00", "2026-08-01 10:00", book.dining, book.owner_id);
    book.world.app.approve_entry(book.reviewer.token, std::stoll(august.object_id), book.next());
    std::atomic<int> wins{0};
    std::atomic<int> overlaps{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&, i] {
            App local(book.world.path(), book.world.clock);
            try {
                local.settle(book.owner.token, book.ledger, "2026-08-01", "2026-08-02", "race-" + std::to_string(i));
                wins.fetch_add(1);
            } catch (const DomainError &error) {
                if (error.message == "结算区间重叠" || error.message == "没有可分摊的支出")
                    overlaps.fetch_add(1);
            }
        });
    }
    for (auto &thread : threads)
        thread.join();
    CHECK(wins.load() + overlaps.load() == 8);
}

void test_many_queries() {
    Book book;
    for (int i = 0; i < 200; ++i) {
        Result added = book.add("1.00", "2026-10-11 10:00", book.dining, book.owner_id);
        if (i == 0)
            book.world.app.approve_entry(book.reviewer.token, std::stoll(added.object_id), book.next());
    }
    int slow = 0;
    for (int i = 0; i < 40; ++i) {
        auto started = std::chrono::steady_clock::now();
        EntryFilter filter;
        filter.status = "approved";
        book.world.app.search_entries(book.owner.token, book.ledger, filter);
        auto elapsed = std::chrono::steady_clock::now() - started;
        if (elapsed > std::chrono::seconds(1))
            ++slow;
    }
    CHECK(slow == 0);
}

} // namespace

int main() {
    test_login_and_hash();
    test_owner_self_review_then_blocked();
    test_october_and_september();
    test_invalid_amount_and_income();
    test_void_and_stats();
    test_logs_are_private();
    test_missing_request_and_crash();
    test_invitation_expiry();
    test_query_page_and_non_member();
    test_archive_and_correction();
    test_remove_and_leave();
    test_split_remainder_and_overlap_race();
    test_many_queries();
    if (g_failures) {
        std::cerr << g_failures << " failed\n";
        return 1;
    }
    std::cout << "ok\n";
    return 0;
}
