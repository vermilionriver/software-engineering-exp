#pragma once

#include "ledger/clock.hpp"
#include "ledger/error.hpp"
#include "ledger/model.hpp"

#include <sqlite3.h>

#include <functional>
#include <memory>
#include <string>

namespace ledger {

class App {
public:
    explicit App(std::string path);
    App(std::string path, std::shared_ptr<Clock> clock);
    ~App();

    App(const App &) = delete;
    App &operator=(const App &) = delete;

    User register_user(const std::string &username, const std::string &password, const std::string &display_name);
    Session login(const std::string &username, const std::string &password);
    void logout(const std::string &token);
    User require_user(const std::string &token);

    Result create_ledger(const std::string &token, const std::string &name, const std::string &request_id);
    Result archive_ledger(const std::string &token, long long ledger_id, const std::string &request_id);
    Result add_category(const std::string &token, long long ledger_id, const std::string &name, const std::string &kind, const std::string &request_id);
    Result invite(const std::string &token, long long ledger_id, const std::string &username, const std::string &role, const std::string &request_id);
    Result accept_invite(const std::string &token, long long invitation_id, const std::string &request_id);
    Result decline_invite(const std::string &token, long long invitation_id, const std::string &request_id);
    Result change_role(const std::string &token, long long ledger_id, long long user_id, const std::string &role, const std::string &request_id);
    Result transfer_owner(const std::string &token, long long ledger_id, long long user_id, const std::string &request_id);
    Result remove_member(const std::string &token, long long ledger_id, long long user_id, const std::string &request_id);
    Result leave_ledger(const std::string &token, long long ledger_id, const std::string &request_id);

    std::vector<LedgerInfo> list_ledgers(const std::string &token);
    std::vector<Category> list_categories(const std::string &token, long long ledger_id);
    std::vector<Member> list_members(const std::string &token, long long ledger_id);
    std::vector<InvitationView> list_incoming(const std::string &token);
    std::vector<InvitationView> list_outgoing(const std::string &token, long long ledger_id);

    Result add_entry(const std::string &token, long long ledger_id, const std::string &request_id, const EntryDraft &draft);
    Result modify_entry(const std::string &token, long long entry_id, const std::string &request_id, const EntryPatch &patch);
    Result withdraw_entry(const std::string &token, long long entry_id, const std::string &request_id);
    Result approve_entry(const std::string &token, long long entry_id, const std::string &request_id);
    Result reject_entry(const std::string &token, long long entry_id, const std::string &reason, const std::string &request_id);
    Result void_entry(const std::string &token, long long entry_id, const std::string &reason, const std::string &request_id);
    Result resubmit_entry(const std::string &token, long long entry_id, const std::string &request_id);
    Entry get_entry(const std::string &token, long long entry_id);

    QueryPage search_entries(const std::string &token, long long ledger_id, const EntryFilter &filter);
    Result set_budget(const std::string &token, long long ledger_id, const std::string &year_month, const std::string &amount, const std::string &request_id, long long category_id);
    BudgetReport budget_report(const std::string &token, long long ledger_id, const std::string &year_month);
    StatsReport stats(const std::string &token, long long ledger_id, const std::string &start_date, const std::string &end_date);

    Result settle(const std::string &token, long long ledger_id, const std::string &start_date, const std::string &end_date, const std::string &request_id);
    Settlement get_settlement(const std::string &token, long long settlement_id);
    std::vector<Settlement> list_settlements(const std::string &token, long long ledger_id);
    void set_crash_before_commit(std::function<void()> hook);

    std::vector<LogRow> search_logs(const std::string &token, long long ledger_id, long long operator_id, const std::string &action, const std::string &start, const std::string &end);

    std::string password_hash_for(const std::string &username);
    long long user_count();
    LedgerCounts ledger_counts(long long ledger_id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_; // 数据库路径、时钟和提交前钩子

    Result run_mutation(long long user_id, const std::string &request_id, long long ledger_id, const std::string &action, const std::string &object_type, const std::function<Result(sqlite3 *)> &fn);
};

} // namespace ledger
