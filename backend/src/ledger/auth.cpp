#include "ledger/common.hpp"

#include <openssl/rand.h>

namespace ledger {
namespace {

std::string random_token() {
    unsigned char bytes[32];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1)
        throw std::runtime_error("随机数不可用");
    static const char *digits = "0123456789abcdef";
    std::string token(sizeof(bytes) * 2, '0');
    for (std::size_t i = 0; i < sizeof(bytes); ++i) {
        token[i * 2] = digits[bytes[i] >> 4];
        token[i * 2 + 1] = digits[bytes[i] & 0x0f];
    }
    return token;
}

const std::string &dummy_hash() {
    static const std::string value = detail::hash_password("placeholder-secret");
    return value;
}

} // namespace

User App::register_user(const std::string &username, const std::string &password, const std::string &display_name) {
    std::string name = detail::check_username(username);
    std::string secret = detail::check_password(password);
    std::string shown = detail::check_bounded(display_name, "显示名称不合法", 30);
    detail::Connection conn(impl_->path);
    detail::Stmt exists(conn.get(), "SELECT id FROM users WHERE username = ?");
    exists.bind(1, name);
    if (exists.step())
        throw DomainError("用户名已被使用");
    std::string hashed = detail::hash_password(secret);
    if (hashed == secret || hashed.find(secret) != std::string::npos) {
        throw std::runtime_error("口令保存形式不正确");
    }
    detail::Stmt insert(conn.get(), "INSERT INTO users (username, password_hash, display_name, created_at) "
                                    "VALUES (?, ?, ?, ?)");
    insert.bind(1, name);
    insert.bind(2, hashed);
    insert.bind(3, shown);
    insert.bind(4, detail::now_text(*impl_->clock));
    insert.step();
    return User{detail::last_id(conn.get()), name, shown};
}

Session App::login(const std::string &username, const std::string &password) {
    detail::Connection conn(impl_->path);
    detail::Stmt stmt(conn.get(), "SELECT id, username, display_name, password_hash FROM "
                                  "users WHERE username = ?");
    stmt.bind(1, detail::trim_copy(username));
    if (!stmt.step()) {
        detail::verify_password(password, dummy_hash());
        throw DomainError("账号或密码错误");
    }
    long long user_id = stmt.i64("id");
    std::string name = stmt.text("username");
    std::string shown = stmt.text("display_name");
    std::string stored = stmt.text("password_hash");
    if (!detail::verify_password(password, stored))
        throw DomainError("账号或密码错误");
    std::string token = random_token();
    auto expires = impl_->clock->now() + std::chrono::hours(24 * 7);
    detail::Stmt insert(conn.get(), "INSERT INTO sessions (token, user_id, "
                                    "expires_at, revoked) VALUES (?, ?, ?, 0)");
    insert.bind(1, token);
    insert.bind(2, user_id);
    insert.bind(3, detail::format_time(expires));
    insert.step();
    return Session{token, user_id, name, shown, detail::format_time(expires)};
}

void App::logout(const std::string &token) {
    if (token.empty())
        throw DomainError("未登录");
    detail::Connection conn(impl_->path);
    detail::Stmt update(conn.get(), "UPDATE sessions SET revoked = 1 WHERE token = ? AND revoked = 0");
    update.bind(1, token);
    update.step();
    if (detail::changed_rows(conn.get()) == 0)
        throw DomainError("会话已失效");
}

User App::require_user(const std::string &token) {
    if (token.empty())
        throw DomainError("未登录");
    detail::Connection conn(impl_->path);
    detail::Stmt stmt(conn.get(), "SELECT s.expires_at, s.revoked, u.id, u.username, u.display_name "
                                  "FROM sessions s JOIN users u ON u.id = s.user_id WHERE s.token = ?");
    stmt.bind(1, token);
    if (!stmt.step())
        throw DomainError("会话已失效");
    if (stmt.i64("revoked") != 0 || detail::parse_stored(stmt.text("expires_at")) <= impl_->clock->now()) {
        throw DomainError("会话已失效");
    }
    return User{stmt.i64("id"), stmt.text("username"), stmt.text("display_name")};
}

} // namespace ledger
