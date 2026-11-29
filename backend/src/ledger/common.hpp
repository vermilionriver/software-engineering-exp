#pragma once

#include "ledger/app_impl.hpp"
#include "ledger/error.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ledger::detail {

class Connection {
public:
    explicit Connection(const std::string &path);
    ~Connection();
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;
    sqlite3 *get() const { return db_; }

private:
    sqlite3 *db_ = nullptr; // 打开的 SQLite 连接
};

class Stmt {
public:
    Stmt(sqlite3 *db, const char *sql);
    ~Stmt();
    Stmt(const Stmt &) = delete;
    Stmt &operator=(const Stmt &) = delete;
    void bind(int index, long long value);
    void bind(int index, const std::string &value);
    void bind_null(int index);
    bool step();
    int find(const char *name) const;
    long long i64(const char *name) const;
    std::string text(const char *name) const;
    bool is_null(const char *name) const;

private:
    sqlite3_stmt *raw_ = nullptr; // 已准备的语句
};

class Tx {
public:
    explicit Tx(sqlite3 *db);
    ~Tx();
    void commit();
    void rollback();

private:
    sqlite3 *db_; // 事务所在的连接
    bool open_;   // 尚未提交或回滚
};

void exec(sqlite3 *db, const char *sql);
void ensure_schema(sqlite3 *db);
long long last_id(sqlite3 *db);
int changed_rows(sqlite3 *db);

std::string format_time(std::chrono::system_clock::time_point point);
std::string now_text(const Clock &clock);
std::chrono::system_clock::time_point parse_stored(const std::string &text);

struct Minute {
    std::string text;                            // 精确到分钟的时间文本
    std::chrono::system_clock::time_point point; // 对应的时间点
};

Minute parse_minute(const std::string &input);
void ensure_not_future(const Minute &occurred, const Clock &clock);
std::string parse_date(const std::string &text);
std::string parse_year_month(const std::string &text);
std::pair<std::string, std::string> month_bounds(const std::string &year_month);
std::string parse_bound(const std::string &text, bool end);
bool invitation_expired(const std::string &created_at, const std::string &expires_at, const std::string &status, std::chrono::system_clock::time_point now);

std::size_t utf8_length(const std::string &text);
std::string trim_copy(const std::string &text);
std::string check_username(const std::string &username);
std::string check_password(const std::string &password);
std::string check_bounded(const std::string &value, const std::string &message, std::size_t max_len);
std::string check_note(const std::string &note);
std::string check_reason(const std::string &reason, const std::string &message);
long long parse_amount(const std::string &text, bool allow_zero);
std::string format_yuan(long long cents);
std::string hash_password(const std::string &password);
bool verify_password(const std::string &password, const std::string &stored);
std::string canonical_status(const std::string &value);
std::string canonical_kind(const std::string &value);

struct Membership {
    long long id = 0;         // 成员关系编号
    long long ledger_id = 0;  // 账本编号
    long long user_id = 0;    // 用户编号
    std::string role;         // owner、reviewer 或 member
    std::string display_name; // 账本内显示名
};

struct LedgerRow {
    long long id = 0;   // 账本编号
    std::string name;   // 账本名称
    std::string status; // active 或 archived
};

LedgerRow get_ledger(sqlite3 *db, long long ledger_id);
std::optional<Membership> current_membership(sqlite3 *db, long long ledger_id, long long user_id);
Membership require_member(sqlite3 *db, long long ledger_id, long long user_id);
struct ActiveAccess {
    LedgerRow ledger;  // 账本
    Membership member; // 当前用户在该账本的成员关系
};
ActiveAccess require_active_member(sqlite3 *db, long long ledger_id, long long user_id);
ActiveAccess require_owner(sqlite3 *db, long long ledger_id, long long user_id);
std::vector<long long> review_user_ids(sqlite3 *db, long long ledger_id);
std::optional<User> find_user_by_name(sqlite3 *db, const std::string &username);

bool can_review(const std::string &actor_role, long long actor_id, long long author_id, const std::vector<long long> &reviewers);
bool can_void(const std::string &role);

struct ShareMember {
    long long id = 0;         // 成员关系编号
    long long user_id = 0;    // 用户编号
    std::string role;         // 角色
    std::string display_name; // 显示名
};
struct ShareEntry {
    long long id = 0;            // 收支编号
    long long membership_id = 0; // 垫付人的成员关系
    long long amount_cents = 0;  // 金额，单位是分
};
struct ShareNet {
    long long membership_id = 0; // 成员关系编号
    long long user_id = 0;       // 用户编号
    std::string role;            // 角色
    std::string display_name;    // 显示名
    long long paid_cents = 0;    // 垫付的分摊支出，单位是分
    long long owed_cents = 0;    // 应承担的份额，单位是分
    long long net_cents = 0;     // 垫付减去应承担
};
std::pair<std::vector<ShareNet>, long long> split_expenses(const std::vector<ShareEntry> &entries, const std::vector<ShareMember> &members, long long owner_membership_id);

void append_log(sqlite3 *db, const Clock &clock, long long user_id, long long ledger_id, const std::string &action, const std::string &object_type, const std::string &object_id, bool success, const std::string &reason);

Entry load_entry(sqlite3 *db, long long entry_id);
bool date_in_settlement(sqlite3 *db, long long ledger_id, const std::string &day);
bool entry_in_settlement(sqlite3 *db, long long entry_id);
int resolve_shared(const std::string &kind, const std::optional<bool> &shared, long long ledger_id);

} // namespace ledger::detail
