#include "ledger/common.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sstream>
#include <stdexcept>

namespace ledger::detail {
namespace {

constexpr int kIterations = 50000;
constexpr long long kMaxCents = 999999999;

std::string hex_of(const unsigned char *data, std::size_t size) {
    static const char *digits = "0123456789abcdef";
    std::string out(size * 2, '0');
    for (std::size_t i = 0; i < size; ++i) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 0x0f];
    }
    return out;
}

int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

bool decode_hex(const std::string &text, std::vector<unsigned char> &out) {
    if (text.size() % 2 != 0)
        return false;
    out.resize(text.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        int high = hex_digit(text[i * 2]);
        int low = hex_digit(text[i * 2 + 1]);
        if (high < 0 || low < 0)
            return false;
        out[i] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

bool valid_calendar(int year, int month, int day, int hour, int minute, int second) {
    if (year < 1970 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return false;
    }
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int limit = days[month];
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (month == 2 && leap)
        limit = 29;
    return day <= limit;
}

std::chrono::system_clock::time_point from_parts(int year, int month, int day, int hour, int minute, int second) { return civil_time(year, month, day, hour, minute, second); }

} // namespace

void exec(sqlite3 *db, const char *sql) {
    char *error = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        std::string message = error ? error : "数据库错误";
        sqlite3_free(error);
        throw std::runtime_error(message);
    }
}

Connection::Connection(const std::string &path) {
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
        std::string message = db_ ? sqlite3_errmsg(db_) : "无法打开数据库";
        if (db_)
            sqlite3_close(db_);
        db_ = nullptr;
        throw std::runtime_error(message);
    }
    exec(db_, "PRAGMA foreign_keys = ON");
    exec(db_, "PRAGMA busy_timeout = 30000");
    exec(db_, "PRAGMA journal_mode = WAL");
    ensure_schema(db_);
}

Connection::~Connection() {
    if (db_)
        sqlite3_close_v2(db_);
}

Stmt::Stmt(sqlite3 *db, const char *sql) {
    if (sqlite3_prepare_v2(db, sql, -1, &raw_, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
}

Stmt::~Stmt() {
    if (raw_)
        sqlite3_finalize(raw_);
}

void Stmt::bind(int index, long long value) {
    if (sqlite3_bind_int64(raw_, index, value) != SQLITE_OK) {
        throw std::runtime_error("参数绑定失败");
    }
}

void Stmt::bind(int index, const std::string &value) {
    if (sqlite3_bind_text(raw_, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) {
        throw std::runtime_error("参数绑定失败");
    }
}

void Stmt::bind_null(int index) {
    if (sqlite3_bind_null(raw_, index) != SQLITE_OK)
        throw std::runtime_error("参数绑定失败");
}

bool Stmt::step() {
    int code = sqlite3_step(raw_);
    if (code == SQLITE_ROW)
        return true;
    if (code == SQLITE_DONE)
        return false;
    throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(raw_)));
}

int Stmt::find(const char *name) const {
    int count = sqlite3_column_count(raw_);
    for (int i = 0; i < count; ++i) {
        const char *label = sqlite3_column_name(raw_, i);
        if (label && std::strcmp(label, name) == 0)
            return i;
    }
    throw std::runtime_error(std::string("缺少列 ") + name);
}

long long Stmt::i64(const char *name) const { return sqlite3_column_int64(raw_, find(name)); }

std::string Stmt::text(const char *name) const {
    int index = find(name);
    const unsigned char *value = sqlite3_column_text(raw_, index);
    if (!value)
        return "";
    return reinterpret_cast<const char *>(value);
}

bool Stmt::is_null(const char *name) const { return sqlite3_column_type(raw_, find(name)) == SQLITE_NULL; }

Tx::Tx(sqlite3 *db) : db_(db), open_(true) { exec(db_, "BEGIN IMMEDIATE"); }

Tx::~Tx() {
    if (open_)
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
}

void Tx::commit() {
    exec(db_, "COMMIT");
    open_ = false;
}

void Tx::rollback() {
    if (!open_)
        return;
    exec(db_, "ROLLBACK");
    open_ = false;
}

long long last_id(sqlite3 *db) { return sqlite3_last_insert_rowid(db); }

int changed_rows(sqlite3 *db) { return sqlite3_changes(db); }

void ensure_schema(sqlite3 *db) {
    exec(db, R"SQL(
CREATE TABLE IF NOT EXISTS users (
  id INTEGER PRIMARY KEY,
  username TEXT NOT NULL UNIQUE,
  password_hash TEXT NOT NULL,
  display_name TEXT NOT NULL,
  created_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS sessions (
  token TEXT PRIMARY KEY,
  user_id INTEGER NOT NULL REFERENCES users(id),
  expires_at TEXT NOT NULL,
  revoked INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS idempotency_keys (
  user_id INTEGER NOT NULL,
  request_id TEXT NOT NULL,
  success INTEGER NOT NULL,
  message TEXT NOT NULL,
  object_id TEXT NOT NULL,
  created_at TEXT NOT NULL,
  PRIMARY KEY (user_id, request_id)
);
CREATE TABLE IF NOT EXISTS audit_logs (
  id INTEGER PRIMARY KEY,
  happened_at TEXT NOT NULL,
  operator_id INTEGER NOT NULL,
  ledger_id INTEGER,
  action TEXT NOT NULL,
  object_type TEXT NOT NULL,
  object_id TEXT NOT NULL,
  success INTEGER NOT NULL,
  reason TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS ledgers (
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  status TEXT NOT NULL,
  created_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS categories (
  id INTEGER PRIMARY KEY,
  ledger_id INTEGER NOT NULL REFERENCES ledgers(id),
  name TEXT NOT NULL,
  kind TEXT NOT NULL,
  UNIQUE (ledger_id, name)
);
CREATE TABLE IF NOT EXISTS memberships (
  id INTEGER PRIMARY KEY,
  ledger_id INTEGER NOT NULL REFERENCES ledgers(id),
  user_id INTEGER NOT NULL REFERENCES users(id),
  role TEXT NOT NULL,
  display_name TEXT NOT NULL,
  joined_at TEXT NOT NULL,
  left_at TEXT
);
CREATE TABLE IF NOT EXISTS invitations (
  id INTEGER PRIMARY KEY,
  ledger_id INTEGER NOT NULL REFERENCES ledgers(id),
  inviter_id INTEGER NOT NULL,
  invitee_id INTEGER NOT NULL,
  role TEXT NOT NULL,
  status TEXT NOT NULL,
  created_at TEXT NOT NULL,
  expires_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS entries (
  id INTEGER PRIMARY KEY,
  ledger_id INTEGER NOT NULL REFERENCES ledgers(id),
  kind TEXT NOT NULL,
  category_id INTEGER NOT NULL REFERENCES categories(id),
  amount_cents INTEGER NOT NULL,
  occurred_at TEXT NOT NULL,
  membership_id INTEGER NOT NULL REFERENCES memberships(id),
  author_id INTEGER NOT NULL,
  note TEXT NOT NULL,
  shared INTEGER NOT NULL,
  status TEXT NOT NULL,
  rejection_reason TEXT NOT NULL DEFAULT '',
  void_reason TEXT NOT NULL DEFAULT '',
  corrects_id INTEGER,
  created_at TEXT NOT NULL,
  updated_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS budgets (
  id INTEGER PRIMARY KEY,
  ledger_id INTEGER NOT NULL REFERENCES ledgers(id),
  category_id INTEGER,
  year_month TEXT NOT NULL,
  amount_cents INTEGER NOT NULL
);
CREATE UNIQUE INDEX IF NOT EXISTS budgets_total
  ON budgets(ledger_id, year_month) WHERE category_id IS NULL;
CREATE UNIQUE INDEX IF NOT EXISTS budgets_category
  ON budgets(ledger_id, category_id, year_month) WHERE category_id IS NOT NULL;
CREATE TABLE IF NOT EXISTS settlements (
  id INTEGER PRIMARY KEY,
  ledger_id INTEGER NOT NULL REFERENCES ledgers(id),
  code TEXT NOT NULL,
  start_date TEXT NOT NULL,
  end_date TEXT NOT NULL,
  total_cents INTEGER NOT NULL,
  created_at TEXT NOT NULL,
  UNIQUE (ledger_id, code)
);
CREATE TABLE IF NOT EXISTS member_nets (
  settlement_id INTEGER NOT NULL REFERENCES settlements(id),
  membership_id INTEGER NOT NULL,
  user_id INTEGER NOT NULL,
  role TEXT NOT NULL,
  display_name TEXT NOT NULL,
  paid_cents INTEGER NOT NULL,
  owed_cents INTEGER NOT NULL,
  net_cents INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS snapshots (
  settlement_id INTEGER NOT NULL REFERENCES settlements(id),
  entry_id INTEGER NOT NULL,
  amount_cents INTEGER NOT NULL,
  membership_id INTEGER NOT NULL,
  PRIMARY KEY (settlement_id, entry_id)
);
CREATE INDEX IF NOT EXISTS entries_query
  ON entries(ledger_id, occurred_at, id);
CREATE INDEX IF NOT EXISTS logs_query
  ON audit_logs(ledger_id, happened_at, id);
)SQL");
}

std::string format_time(std::chrono::system_clock::time_point point) {
    std::time_t raw = std::chrono::system_clock::to_time_t(point);
    std::tm parts{};
    localtime_r(&raw, &parts);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d", parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
    return buffer;
}

std::string now_text(const Clock &clock) { return format_time(clock.now()); }

std::chrono::system_clock::time_point parse_stored(const std::string &text) {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(text.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6) {
        throw DomainError("时间不合法");
    }
    return from_parts(year, month, day, hour, minute, second);
}

Minute parse_minute(const std::string &input) {
    std::string text = trim_copy(input);
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    int matched = std::sscanf(text.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second);
    if (matched == 5)
        second = 0;
    if ((matched != 5 && matched != 6) || !valid_calendar(year, month, day, hour, minute, second)) {
        throw DomainError("发生时间不合法");
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d", year, month, day, hour, minute, second);
    Minute result;
    result.text = buffer;
    result.point = from_parts(year, month, day, hour, minute, second);
    return result;
}

void ensure_not_future(const Minute &occurred, const Clock &clock) {
    if (occurred.point > clock.now())
        throw DomainError("发生时间晚于当前时间");
}

std::string parse_date(const std::string &text) {
    int year = 0, month = 0, day = 0;
    if (std::sscanf(trim_copy(text).c_str(), "%d-%d-%d", &year, &month, &day) != 3 || !valid_calendar(year, month, day, 0, 0, 0)) {
        throw DomainError("日期区间不合法");
    }
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", year, month, day);
    return buffer;
}

std::string parse_year_month(const std::string &text) {
    int year = 0, month = 0;
    std::string trimmed = trim_copy(text);
    if (std::sscanf(trimmed.c_str(), "%d-%d", &year, &month) != 2 || month < 1 || month > 12 || year < 1970) {
        throw DomainError("月份不合法");
    }
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d", year, month);
    return buffer;
}

std::pair<std::string, std::string> month_bounds(const std::string &year_month) {
    int year = 0, month = 0;
    std::sscanf(year_month.c_str(), "%d-%d", &year, &month);
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int limit = days[month];
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (month == 2 && leap)
        limit = 29;
    char start[32];
    char end[32];
    std::snprintf(start, sizeof(start), "%04d-%02d-01 00:00:00", year, month);
    std::snprintf(end, sizeof(end), "%04d-%02d-%02d 23:59:59", year, month, limit);
    return {start, end};
}

std::string parse_bound(const std::string &text, bool end) {
    std::string trimmed = trim_copy(text);
    if (trimmed.size() == 10)
        return parse_date(trimmed) + (end ? " 23:59:59" : " 00:00:00");
    return parse_minute(trimmed).text;
}

bool invitation_expired(const std::string &created_at, const std::string &expires_at, const std::string &status, std::chrono::system_clock::time_point now) {
    if (status == "expired")
        return true;
    auto created = parse_stored(created_at);
    auto expires = parse_stored(expires_at);
    return now >= created + std::chrono::hours(24 * 7) || now >= expires;
}

std::size_t utf8_length(const std::string &text) {
    std::size_t count = 0;
    for (unsigned char byte : text) {
        if ((byte & 0xC0) != 0x80)
            ++count;
    }
    return count;
}

std::string trim_copy(const std::string &text) {
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return text.substr(begin, end - begin);
}

std::string check_username(const std::string &username) {
    std::string value = trim_copy(username);
    if (value.size() < 4 || value.size() > 32)
        throw DomainError("用户名不合法");
    for (unsigned char ch : value) {
        if (!std::isalnum(ch) && ch != '_')
            throw DomainError("用户名不合法");
    }
    return value;
}

std::string check_password(const std::string &password) {
    if (utf8_length(password) < 8 || utf8_length(password) > 64)
        throw DomainError("密码长度不合法");
    return password;
}

std::string check_bounded(const std::string &value, const std::string &message, std::size_t max_len) {
    std::string trimmed = trim_copy(value);
    std::size_t length = utf8_length(trimmed);
    if (length < 1 || length > max_len)
        throw DomainError(message);
    return trimmed;
}

std::string check_note(const std::string &note) {
    if (utf8_length(note) > 200)
        throw DomainError("备注过长");
    return note;
}

std::string check_reason(const std::string &reason, const std::string &message) {
    std::size_t length = utf8_length(trim_copy(reason));
    if (length < 10 || length > 200)
        throw DomainError(message);
    return trim_copy(reason);
}

long long parse_amount(const std::string &text, bool allow_zero) {
    std::string value = trim_copy(text);
    if (value.empty() || value[0] == '+' || value[0] == '-')
        throw DomainError("金额不合法");
    std::size_t dot = value.find('.');
    std::string whole = dot == std::string::npos ? value : value.substr(0, dot);
    std::string frac = dot == std::string::npos ? "" : value.substr(dot + 1);
    if (whole.empty() || frac.size() > 2)
        throw DomainError("金额不合法");
    if (dot != std::string::npos && value.find('.', dot + 1) != std::string::npos) {
        throw DomainError("金额不合法");
    }
    for (char ch : whole) {
        if (!std::isdigit(static_cast<unsigned char>(ch)))
            throw DomainError("金额不合法");
    }
    for (char ch : frac) {
        if (!std::isdigit(static_cast<unsigned char>(ch)))
            throw DomainError("金额不合法");
    }
    while (frac.size() < 2)
        frac.push_back('0');
    long long yuan = 0;
    try {
        yuan = std::stoll(whole);
    } catch (const std::exception &) {
        throw DomainError("金额不合法");
    }
    if (yuan < 0 || yuan > kMaxCents / 100)
        throw DomainError("金额不合法");
    long long cents = yuan * 100 + std::stoll(frac);
    if ((!allow_zero && cents <= 0) || cents > kMaxCents)
        throw DomainError("金额不合法");
    if (allow_zero && cents < 0)
        throw DomainError("金额不合法");
    return cents;
}

std::string format_yuan(long long cents) {
    bool negative = cents < 0;
    long long abs_cents = negative ? -cents : cents;
    std::ostringstream out;
    if (negative)
        out << '-';
    out << (abs_cents / 100) << '.';
    int frac = static_cast<int>(abs_cents % 100);
    if (frac < 10)
        out << '0';
    out << frac;
    return out.str();
}

std::string hash_password(const std::string &password) {
    unsigned char salt[16];
    unsigned char digest[32];
    if (RAND_bytes(salt, sizeof(salt)) != 1)
        throw std::runtime_error("随机数不可用");
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt, sizeof(salt), kIterations, EVP_sha256(), sizeof(digest), digest) != 1) {
        throw std::runtime_error("口令无法保存");
    }
    return "pbkdf2_sha256$50000$" + hex_of(salt, sizeof(salt)) + "$" + hex_of(digest, sizeof(digest));
}

bool verify_password(const std::string &password, const std::string &stored) {
    auto first = stored.find('$');
    auto second = stored.find('$', first == std::string::npos ? 0 : first + 1);
    auto third = stored.find('$', second == std::string::npos ? 0 : second + 1);
    if (first == std::string::npos || second == std::string::npos || third == std::string::npos) {
        return false;
    }
    if (stored.substr(0, first) != "pbkdf2_sha256")
        return false;
    int iterations = std::stoi(stored.substr(first + 1, second - first - 1));
    std::vector<unsigned char> salt;
    std::vector<unsigned char> expected;
    if (!decode_hex(stored.substr(second + 1, third - second - 1), salt) || !decode_hex(stored.substr(third + 1), expected) || expected.empty()) {
        return false;
    }
    std::vector<unsigned char> actual(expected.size());
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(), static_cast<int>(salt.size()), iterations, EVP_sha256(), static_cast<int>(actual.size()), actual.data()) != 1) {
        return false;
    }
    return CRYPTO_memcmp(actual.data(), expected.data(), expected.size()) == 0;
}

std::string canonical_status(const std::string &value) {
    if (value == "pending" || value == "待审核")
        return "pending";
    if (value == "approved" || value == "已通过")
        return "approved";
    if (value == "rejected" || value == "已驳回")
        return "rejected";
    if (value == "withdrawn" || value == "已撤回")
        return "withdrawn";
    if (value == "voided" || value == "已作废")
        return "voided";
    throw DomainError("查询条件不合法");
}

std::string canonical_kind(const std::string &value) {
    if (value == "expense" || value == "支出")
        return "expense";
    if (value == "income" || value == "收入")
        return "income";
    throw DomainError("查询条件不合法");
}

LedgerRow get_ledger(sqlite3 *db, long long ledger_id) {
    Stmt stmt(db, "SELECT id, name, status FROM ledgers WHERE id = ?");
    stmt.bind(1, ledger_id);
    if (!stmt.step())
        throw DomainError("账本不存在");
    return {stmt.i64("id"), stmt.text("name"), stmt.text("status")};
}

std::optional<Membership> current_membership(sqlite3 *db, long long ledger_id, long long user_id) {
    Stmt stmt(db, "SELECT id, ledger_id, user_id, role, display_name FROM memberships "
                  "WHERE ledger_id = ? AND user_id = ? AND left_at IS NULL");
    stmt.bind(1, ledger_id);
    stmt.bind(2, user_id);
    if (!stmt.step())
        return std::nullopt;
    return Membership{stmt.i64("id"), stmt.i64("ledger_id"), stmt.i64("user_id"), stmt.text("role"), stmt.text("display_name")};
}

Membership require_member(sqlite3 *db, long long ledger_id, long long user_id) {
    get_ledger(db, ledger_id);
    auto member = current_membership(db, ledger_id, user_id);
    if (!member)
        throw DomainError("非成员不能访问该账本", "", ledger_id);
    return *member;
}

ActiveAccess require_active_member(sqlite3 *db, long long ledger_id, long long user_id) {
    auto ledger = get_ledger(db, ledger_id);
    auto member = current_membership(db, ledger_id, user_id);
    if (!member)
        throw DomainError("非成员不能访问该账本", "", ledger_id);
    if (ledger.status == "archived")
        throw DomainError("账本已归档", "", ledger_id);
    return {ledger, *member};
}

ActiveAccess require_owner(sqlite3 *db, long long ledger_id, long long user_id) {
    auto access = require_active_member(db, ledger_id, user_id);
    if (access.member.role != "owner")
        throw DomainError("无权操作", "", ledger_id);
    return access;
}

std::vector<long long> review_user_ids(sqlite3 *db, long long ledger_id) {
    Stmt stmt(db, "SELECT user_id FROM memberships WHERE ledger_id = ? AND "
                  "left_at IS NULL "
                  "AND role IN ('owner', 'reviewer')");
    stmt.bind(1, ledger_id);
    std::vector<long long> ids;
    while (stmt.step())
        ids.push_back(stmt.i64("user_id"));
    return ids;
}

std::optional<User> find_user_by_name(sqlite3 *db, const std::string &username) {
    Stmt stmt(db, "SELECT id, username, display_name FROM users WHERE username = ?");
    stmt.bind(1, username);
    if (!stmt.step())
        return std::nullopt;
    return User{stmt.i64("id"), stmt.text("username"), stmt.text("display_name")};
}

bool can_review(const std::string &actor_role, long long actor_id, long long author_id, const std::vector<long long> &reviewers) {
    if (actor_role != "owner" && actor_role != "reviewer")
        return false;
    if (actor_id != author_id)
        return true;
    return reviewers.size() == 1 && reviewers[0] == actor_id && actor_role == "owner";
}

bool can_void(const std::string &role) { return role == "owner" || role == "reviewer"; }

std::pair<std::vector<ShareNet>, long long> split_expenses(const std::vector<ShareEntry> &entries, const std::vector<ShareMember> &members, long long owner_membership_id) {
    if (members.empty())
        throw DomainError("账本没有拥有者");
    long long total = 0;
    std::vector<ShareNet> nets;
    for (const auto &member : members) {
        ShareNet net;
        net.membership_id = member.id;
        net.user_id = member.user_id;
        net.role = member.role;
        net.display_name = member.display_name;
        nets.push_back(net);
    }
    for (const auto &entry : entries) {
        total += entry.amount_cents;
        bool found = false;
        for (auto &net : nets) {
            if (net.membership_id == entry.membership_id) {
                net.paid_cents += entry.amount_cents;
                found = true;
            }
        }
        if (!found)
            throw DomainError("分摊结果不正确");
    }
    if (total <= 0)
        throw DomainError("没有可分摊的支出");
    long long count = static_cast<long long>(nets.size());
    long long base = total / count;
    long long remainder = total % count;
    long long owed_sum = 0;
    long long net_sum = 0;
    bool owner_seen = false;
    for (auto &net : nets) {
        net.owed_cents = base;
        if (net.membership_id == owner_membership_id) {
            net.owed_cents += remainder;
            owner_seen = true;
        }
        net.net_cents = net.paid_cents - net.owed_cents;
        owed_sum += net.owed_cents;
        net_sum += net.net_cents;
    }
    if (!owner_seen || owed_sum != total || net_sum != 0)
        throw DomainError("分摊结果不正确");
    return {nets, total};
}

void append_log(sqlite3 *db, const Clock &clock, long long user_id, long long ledger_id, const std::string &action, const std::string &object_type, const std::string &object_id, bool success, const std::string &reason) {
    Stmt stmt(db, "INSERT INTO audit_logs (happened_at, operator_id, ledger_id, "
                  "action, object_type, "
                  "object_id, success, reason) VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
    stmt.bind(1, now_text(clock));
    stmt.bind(2, user_id);
    if (ledger_id < 0)
        stmt.bind_null(3);
    else
        stmt.bind(3, ledger_id);
    stmt.bind(4, action);
    stmt.bind(5, object_type);
    stmt.bind(6, object_id);
    stmt.bind(7, success ? 1LL : 0LL);
    stmt.bind(8, reason);
    stmt.step();
}

Entry load_entry(sqlite3 *db, long long entry_id) {
    Stmt stmt(db, R"SQL(
SELECT e.id, e.ledger_id, e.kind, e.category_id, c.name AS category_name, e.amount_cents,
       e.occurred_at, e.membership_id, m.user_id AS member_user_id, m.display_name AS member_name,
       e.author_id, u.username AS author_username, e.note, e.shared, e.status,
       e.rejection_reason, e.void_reason, e.corrects_id
FROM entries e
JOIN categories c ON c.id = e.category_id
JOIN memberships m ON m.id = e.membership_id
JOIN users u ON u.id = e.author_id
WHERE e.id = ?
)SQL");
    stmt.bind(1, entry_id);
    if (!stmt.step())
        throw DomainError("记录不存在");
    Entry entry;
    entry.id = stmt.i64("id");
    entry.ledger_id = stmt.i64("ledger_id");
    entry.kind = stmt.text("kind");
    entry.category_id = stmt.i64("category_id");
    entry.category_name = stmt.text("category_name");
    entry.amount_cents = stmt.i64("amount_cents");
    entry.occurred_at = stmt.text("occurred_at");
    entry.membership_id = stmt.i64("membership_id");
    entry.member_user_id = stmt.i64("member_user_id");
    entry.member_name = stmt.text("member_name");
    entry.author_id = stmt.i64("author_id");
    entry.author_username = stmt.text("author_username");
    entry.note = stmt.text("note");
    entry.shared = stmt.i64("shared") != 0;
    entry.status = stmt.text("status");
    entry.rejection_reason = stmt.text("rejection_reason");
    entry.void_reason = stmt.text("void_reason");
    entry.corrects_id = stmt.is_null("corrects_id") ? 0 : stmt.i64("corrects_id");
    return entry;
}

bool date_in_settlement(sqlite3 *db, long long ledger_id, const std::string &day) {
    Stmt stmt(db, "SELECT 1 FROM settlements WHERE ledger_id = ? AND "
                  "start_date <= ? AND end_date >= ?");
    stmt.bind(1, ledger_id);
    stmt.bind(2, day);
    stmt.bind(3, day);
    return stmt.step();
}

bool entry_in_settlement(sqlite3 *db, long long entry_id) {
    Stmt stmt(db, "SELECT 1 FROM snapshots WHERE entry_id = ?");
    stmt.bind(1, entry_id);
    return stmt.step();
}

int resolve_shared(const std::string &kind, const std::optional<bool> &shared, long long) {
    if (kind == "income") {
        if (shared && *shared)
            throw DomainError("收入不能分摊");
        return 0;
    }
    if (shared)
        return *shared ? 1 : 0;
    return 1;
}

} // namespace ledger::detail
