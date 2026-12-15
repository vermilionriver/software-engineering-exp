#include "gui/gui.hpp"

#include "ledger/app.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace ledger {
namespace {

std::string json_escape(const std::string &text) {
    std::string out;
    for (unsigned char ch : text) {
        switch (ch) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (ch < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", ch);
                out += buffer;
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
    }
    return out;
}

class Json {
public:
    Json &str(const std::string &key, const std::string &value) {
        comma();
        body_ += "\"" + json_escape(key) + "\":\"" + json_escape(value) + "\"";
        return *this;
    }
    Json &num(const std::string &key, long long value) {
        comma();
        body_ += "\"" + json_escape(key) + "\":" + std::to_string(value);
        return *this;
    }
    Json &boolean(const std::string &key, bool value) {
        comma();
        body_ += "\"" + json_escape(key) + "\":" + (value ? "true" : "false");
        return *this;
    }
    Json &null(const std::string &key) {
        comma();
        body_ += "\"" + json_escape(key) + "\":null";
        return *this;
    }
    Json &raw(const std::string &key, const std::string &json) {
        comma();
        body_ += "\"" + json_escape(key) + "\":" + json;
        return *this;
    }
    std::string done() const { return "{" + body_ + "}"; }

private:
    void comma() {
        if (!body_.empty())
            body_ += ",";
    }
    std::string body_; // 花括号内部已经拼好的字段
};

std::string join_array(const std::vector<std::string> &items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i)
            out += ",";
        out += items[i];
    }
    return out + "]";
}

void skip_ws(const std::string &text, std::size_t &index) {
    while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
        ++index;
}

void append_utf8(std::string &out, int code) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

std::string parse_json_string(const std::string &text, std::size_t &index) {
    if (index >= text.size() || text[index] != '"')
        throw DomainError("参数不足");
    ++index;
    std::string out;
    while (index < text.size()) {
        char ch = text[index++];
        if (ch == '"')
            return out;
        if (ch != '\\') {
            out.push_back(ch);
            continue;
        }
        if (index >= text.size())
            break;
        char escaped = text[index++];
        if (escaped == 'n')
            out.push_back('\n');
        else if (escaped == 'r')
            out.push_back('\r');
        else if (escaped == 't')
            out.push_back('\t');
        else if (escaped == 'u' && index + 4 <= text.size()) {
            for (std::size_t k = 0; k < 4; ++k) {
                if (!std::isxdigit(static_cast<unsigned char>(text[index + k])))
                    throw DomainError("参数不合法");
            }
            int code = std::stoi(text.substr(index, 4), nullptr, 16);
            index += 4;
            append_utf8(out, code);
        } else {
            out.push_back(escaped);
        }
    }
    throw DomainError("参数不足");
}

std::map<std::string, std::string> parse_json_object(const std::string &text) {
    std::map<std::string, std::string> fields;
    if (text.empty())
        return fields;
    std::size_t index = 0;
    skip_ws(text, index);
    if (index >= text.size() || text[index] != '{')
        throw DomainError("参数不足");
    ++index;
    skip_ws(text, index);
    if (index < text.size() && text[index] == '}')
        return fields;
    while (index < text.size()) {
        skip_ws(text, index);
        std::string key = parse_json_string(text, index);
        skip_ws(text, index);
        if (index >= text.size() || text[index] != ':')
            throw DomainError("参数不足");
        ++index;
        skip_ws(text, index);
        if (index >= text.size())
            throw DomainError("参数不足");
        std::string value;
        if (text[index] == '"') {
            value = parse_json_string(text, index);
        } else {
            std::size_t start = index;
            while (index < text.size() && text[index] != ',' && text[index] != '}' && !std::isspace(static_cast<unsigned char>(text[index]))) {
                ++index;
            }
            value = text.substr(start, index - start);
        }
        fields[key] = value;
        skip_ws(text, index);
        if (index < text.size() && text[index] == ',') {
            ++index;
            continue;
        }
        break;
    }
    return fields;
}

std::string url_decode(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            if (!std::isxdigit(static_cast<unsigned char>(text[i + 1])) ||
                !std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
                throw DomainError("参数不合法");
            }
            int value = std::stoi(text.substr(i + 1, 2), nullptr, 16);
            out.push_back(static_cast<char>(value));
            i += 2;
        } else if (text[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

std::map<std::string, std::string> parse_query(const std::string &query) {
    std::map<std::string, std::string> fields;
    std::size_t start = 0;
    while (start < query.size()) {
        std::size_t amp = query.find('&', start);
        if (amp == std::string::npos)
            amp = query.size();
        std::string pair = query.substr(start, amp - start);
        std::size_t eq = pair.find('=');
        if (eq != std::string::npos)
            fields[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
        start = amp + 1;
    }
    return fields;
}

std::string field(const std::map<std::string, std::string> &body, const std::string &key) {
    auto found = body.find(key);
    if (found == body.end())
        throw DomainError("参数不足");
    return found->second;
}

std::string optional_field(const std::map<std::string, std::string> &body, const std::string &key) {
    auto found = body.find(key);
    return found == body.end() ? "" : found->second;
}

long long as_ll(const std::string &text) {
    try {
        return std::stoll(text);
    } catch (const std::exception &) {
        throw DomainError("参数不足");
    }
}

long long as_ll_key(const std::map<std::string, std::string> &body, const std::string &key) { return as_ll(field(body, key)); }

bool as_bool(const std::string &text) { return text == "1" || text == "true"; }

std::string money(long long cents) {
    bool negative = cents < 0;
    long long absolute = negative ? -cents : cents;
    std::string text = (negative ? "-" : "") + std::to_string(absolute / 100) + ".";
    int fraction = static_cast<int>(absolute % 100);
    if (fraction < 10)
        text += "0";
    return text + std::to_string(fraction);
}

std::string role_label(const std::string &role) {
    if (role == "owner")
        return "拥有者";
    if (role == "reviewer")
        return "审核成员";
    if (role == "member")
        return "普通成员";
    return role;
}

std::string status_label(const std::string &status) {
    if (status == "active")
        return "使用中";
    if (status == "archived")
        return "已归档";
    if (status == "pending")
        return "待审核";
    if (status == "approved")
        return "已通过";
    if (status == "rejected")
        return "已驳回";
    if (status == "withdrawn")
        return "已撤回";
    if (status == "voided")
        return "已作废";
    if (status == "expired")
        return "已失效";
    return status;
}

std::string kind_label(const std::string &kind) { return kind == "income" ? "收入" : "支出"; }

std::string invite_status_label(const std::string &status) {
    if (status == "pending")
        return "待处理";
    if (status == "accepted")
        return "已接受";
    if (status == "rejected")
        return "已拒绝";
    if (status == "expired")
        return "已失效";
    return status;
}

std::string now_text() {
    std::time_t raw = std::time(nullptr);
    std::tm parts{};
    localtime_r(&raw, &parts);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &parts);
    return buffer;
}

std::string current_month() {
    std::time_t raw = std::time(nullptr);
    std::tm parts{};
    localtime_r(&raw, &parts);
    char buffer[16];
    std::strftime(buffer, sizeof(buffer), "%Y-%m", &parts);
    return buffer;
}

std::string month_end(const std::string &month) {
    int year = 0;
    int number = 0;
    if (std::sscanf(month.c_str(), "%d-%d", &year, &number) != 2 || number < 1 || number > 12) {
        throw DomainError("月份不合法");
    }
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int limit = days[number];
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (number == 2 && leap)
        limit = 29;
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", year, number, limit);
    return buffer;
}

std::string user_json(const User &user) { return Json().num("id", user.id).str("username", user.username).str("display_name", user.display_name).done(); }

std::string result_json(const Result &result) { return Json().str("message", result.message).str("object_id", result.object_id).num("ledger_id", result.ledger_id).boolean("replayed", result.replayed).num("withdrawn", result.withdrawn).done(); }

std::string entry_json(const Entry &entry) { return Json().num("id", entry.id).num("ledger_id", entry.ledger_id).str("kind", entry.kind).str("kind_label", kind_label(entry.kind)).num("category_id", entry.category_id).str("category_name", entry.category_name).num("amount_cents", entry.amount_cents).str("amount", money(entry.amount_cents)).str("occurred_at", entry.occurred_at).num("member_user_id", entry.member_user_id).str("member_name", entry.member_name).num("author_id", entry.author_id).str("author_username", entry.author_username).str("note", entry.note).boolean("shared", entry.shared).str("status", entry.status).str("status_label", status_label(entry.status)).str("rejection_reason", entry.rejection_reason).str("void_reason", entry.void_reason).num("corrects_id", entry.corrects_id).done(); }

std::string member_json(const Member &member) { return Json().num("id", member.id).num("user_id", member.user_id).str("username", member.username).str("display_name", member.display_name).str("role", member.role).str("role_label", role_label(member.role)).boolean("active", member.active).done(); }

std::string invitation_json(const InvitationView &row) { return Json().num("id", row.id).num("ledger_id", row.ledger_id).str("ledger_name", row.ledger_name).str("ledger_status", row.ledger_status).num("inviter_id", row.inviter_id).str("inviter_name", row.inviter_name).str("inviter_display_name", row.inviter_name).str("inviter_username", row.inviter_username).num("invitee_id", row.invitee_id).str("invitee_username", row.invitee_username).str("role", row.role).str("role_label", role_label(row.role)).str("status", row.status).str("status_label", invite_status_label(row.status)).str("created_at", row.created_at).str("expires_at", row.expires_at).done(); }

std::string ledger_json(const LedgerInfo &ledger) { return Json().num("id", ledger.id).str("name", ledger.name).str("status", ledger.status).str("status_label", status_label(ledger.status)).str("role", ledger.role).str("role_label", role_label(ledger.role)).str("display_name", ledger.display_name).done(); }

std::string category_json(const Category &category) { return Json().num("id", category.id).str("name", category.name).str("kind", category.kind).done(); }

std::string budget_line_json(const BudgetLine &line) {
    Json out;
    out.num("category_id", line.category_id).str("name", line.name).boolean("has_budget", line.has_budget);
    if (line.has_budget)
        out.num("budget_cents", line.budget_cents);
    else
        out.null("budget_cents");
    out.num("used_cents", line.used_cents).boolean("overspent", line.overspent).str("used", money(line.used_cents));
    if (line.has_budget)
        out.str("budget", money(line.budget_cents));
    else
        out.null("budget");
    return out.done();
}

std::string budget_json(const BudgetReport &report) {
    std::vector<std::string> categories;
    for (const auto &line : report.categories)
        categories.push_back(budget_line_json(line));
    return Json().str("year_month", report.year_month).raw("total", budget_line_json(report.total)).raw("categories", join_array(categories)).done();
}

std::string stats_json(const StatsReport &report, const std::string &start, const std::string &end) {
    std::vector<std::string> categories;
    std::vector<std::string> members;
    for (const auto &row : report.by_category) {
        categories.push_back(Json().num("category_id", row.id).str("name", row.name).str("kind", row.kind).num("total_cents", row.total_cents).str("total", money(row.total_cents)).done());
    }
    for (const auto &row : report.by_member) {
        members.push_back(Json().num("membership_id", row.membership_id).num("user_id", row.user_id).str("display_name", row.name).str("kind", row.kind).num("total_cents", row.total_cents).str("total", money(row.total_cents)).done());
    }
    return Json().str("start_date", start).str("end_date", end).raw("by_category", join_array(categories)).raw("by_member", join_array(members)).done();
}

std::string settlement_summary_json(const Settlement &sheet) { return Json().num("id", sheet.id).str("code", sheet.code).str("start_date", sheet.start_date).str("end_date", sheet.end_date).num("total_cents", sheet.snapshot_total_cents).str("total", money(sheet.snapshot_total_cents)).num("snapshot_count", sheet.snapshot_count).done(); }

std::string settlement_detail_json(const Settlement &sheet) {
    std::vector<std::string> nets;
    for (const auto &net : sheet.nets) {
        nets.push_back(Json().num("membership_id", net.membership_id).num("user_id", net.user_id).str("display_name", net.display_name).str("role", net.role).str("role_label", role_label(net.role)).num("paid_cents", net.paid_cents).str("paid", money(net.paid_cents)).num("owed_cents", net.owed_cents).str("owed", money(net.owed_cents)).num("net_cents", net.net_cents).str("net", money(net.net_cents)).done());
    }
    return Json().num("id", sheet.id).num("ledger_id", sheet.ledger_id).str("code", sheet.code).str("start_date", sheet.start_date).str("end_date", sheet.end_date).num("stored_total_cents", sheet.stored_total_cents).num("snapshot_total_cents", sheet.snapshot_total_cents).str("total", money(sheet.snapshot_total_cents)).num("snapshot_count", sheet.snapshot_count).raw("nets", join_array(nets)).done();
}

std::string log_json(const LogRow &row) { return Json().num("id", row.id).str("happened_at", row.happened_at).num("operator_id", row.operator_id).str("operator_username", row.operator_username).str("action", row.action).str("object_type", row.object_type).str("object_id", row.object_id).boolean("success", row.success).str("reason", row.reason).done(); }

std::string error_json(const std::string &message) { return Json().str("error", message).done(); }

std::string summary_json(App &app, const std::string &token, const LedgerInfo &ledger, const std::string &month) {
    BudgetReport report = app.budget_report(token, ledger.id, month);
    std::string start = month + "-01";
    std::string end = month_end(month);
    StatsReport stats = app.stats(token, ledger.id, start, end);
    EntryFilter pending_filter;
    pending_filter.status = "pending";
    pending_filter.page = 1;
    QueryPage pending = app.search_entries(token, ledger.id, pending_filter);
    std::vector<Member> members = app.list_members(token, ledger.id);
    std::vector<Settlement> sheets = app.list_settlements(token, ledger.id);
    long long income = 0;
    for (const auto &row : stats.by_category) {
        if (row.kind == "income")
            income += row.total_cents;
    }
    long long member_count = 0;
    for (const auto &member : members) {
        if (member.active)
            ++member_count;
    }
    std::vector<std::string> overspent;
    for (const auto &line : report.categories) {
        if (line.overspent)
            overspent.push_back("\"" + json_escape(line.name) + "\"");
    }
    bool flagged = report.total.overspent || !overspent.empty();
    std::string last = sheets.empty() ? "null" : settlement_summary_json(sheets.back());
    return Json().str("month", month).num("expense_cents", report.total.used_cents).str("expense", money(report.total.used_cents)).num("budget_cents", report.total.budget_cents).str("budget", report.total.has_budget ? money(report.total.budget_cents) : "").boolean("overspent", flagged).raw("overspent_categories", join_array(overspent)).num("pending_count", pending.total).num("member_count", member_count).num("income_cents", income).str("income", money(income)).raw("last_settlement", last).done();
}

std::string meta_json(App &app, const std::string &token, long long ledger_id) {
    User viewer = app.require_user(token);
    std::vector<LedgerInfo> ledgers = app.list_ledgers(token);
    const LedgerInfo *found = nullptr;
    for (const auto &ledger : ledgers) {
        if (ledger.id == ledger_id)
            found = &ledger;
    }
    if (found == nullptr)
        throw DomainError("账本不存在", "", ledger_id);
    std::vector<Member> members = app.list_members(token, ledger_id);
    std::vector<Category> categories = app.list_categories(token, ledger_id);
    EntryFilter pending_filter;
    pending_filter.status = "pending";
    pending_filter.page = 1;
    QueryPage pending = app.search_entries(token, ledger_id, pending_filter);
    std::vector<std::string> member_rows;
    std::vector<std::string> reviewers;
    std::vector<std::string> pending_pairs;
    for (const auto &member : members) {
        member_rows.push_back(member_json(member));
        if (!member.active)
            continue;
        if (member.role == "owner" || member.role == "reviewer") {
            reviewers.push_back(std::to_string(member.user_id));
        }
        EntryFilter by_member;
        by_member.member_user_id = member.user_id;
        by_member.status = "pending";
        by_member.page = 1;
        QueryPage rows = app.search_entries(token, ledger_id, by_member);
        pending_pairs.push_back("\"" + std::to_string(member.user_id) + "\":" + std::to_string(rows.total));
    }
    std::vector<std::string> category_rows;
    for (const auto &category : categories)
        category_rows.push_back(category_json(category));
    std::string pending_map = "{";
    for (std::size_t i = 0; i < pending_pairs.size(); ++i) {
        if (i)
            pending_map += ",";
        pending_map += pending_pairs[i];
    }
    pending_map += "}";
    return Json().raw("ledger", ledger_json(*found)).raw("viewer", Json().num("id", viewer.id).str("username", viewer.username).str("display_name", viewer.display_name).str("role", found->role).str("role_label", role_label(found->role)).done()).raw("members", join_array(member_rows)).raw("categories", join_array(category_rows)).num("pending_count", pending.total).raw("pending_by_member", pending_map).raw("reviewers", join_array(reviewers)).str("now", now_text()).done();
}

std::string hall_json(App &app, const std::string &token, const std::string &month) {
    std::vector<std::string> items;
    for (const auto &ledger : app.list_ledgers(token)) {
        items.push_back(Json().num("id", ledger.id).str("name", ledger.name).str("status", ledger.status).str("status_label", status_label(ledger.status)).str("role", ledger.role).str("role_label", role_label(ledger.role)).str("display_name", ledger.display_name).raw("summary", summary_json(app, token, ledger, month)).done());
    }
    std::vector<std::string> invitations;
    for (const auto &row : app.list_incoming(token))
        invitations.push_back(invitation_json(row));
    return Json().raw("items", join_array(items)).raw("invitations", join_array(invitations)).str("month", month).done();
}

struct HttpRequest {
    std::string method;                         // HTTP 方法
    std::string path;                           // 路径，不含查询串
    std::map<std::string, std::string> query;   // 查询参数
    std::map<std::string, std::string> headers; // 请求头
    std::string body;                           // 原始正文
    std::string token;                          // 登录令牌
};

struct RouteCall {
    App *app = nullptr;                        // 已打开的账本
    int fd = -1;                               // 连接套接字
    const HttpRequest *request = nullptr;      // 原始请求
    std::map<std::string, std::string> body;   // 解析后的 JSON 对象
    std::map<std::string, std::string> params; // 路径参数

    long long id(const char *name) const { return as_ll(params.at(name)); }
};

// ':' 开头的路径段是参数。
struct PathPiece {
    bool parameter = false; // 这一段是路径参数
    std::string value;      // 字面文本，或参数名
};

struct Route {
    std::string method;            // HTTP 方法
    std::vector<PathPiece> pieces; // 路径各段
    void (*run)(RouteCall &);      // 命中后调用的处理函数
};

std::vector<PathPiece> compile_pattern(const char *pattern) {
    std::vector<PathPiece> pieces;
    std::string text = pattern;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t slash = text.find('/', start);
        if (slash == std::string::npos)
            slash = text.size();
        if (slash > start) {
            std::string part = text.substr(start, slash - start);
            PathPiece piece;
            if (!part.empty() && part[0] == ':') {
                piece.parameter = true;
                piece.value = part.substr(1);
            } else {
                piece.value = std::move(part);
            }
            pieces.push_back(std::move(piece));
        }
        start = slash + 1;
    }
    return pieces;
}

// 路由登记表，键是「方法 路径」。别名要写在原路由之后。
std::vector<Route> route_table;
std::map<std::string, std::size_t> route_keys;

// 登记一条路由。传入已有键时复用它的处理函数。
struct RouteRegistrar {
    RouteRegistrar(const char *method, const char *pattern, void (*run)(RouteCall &)) {
        route_keys.emplace(std::string(method) + " " + pattern, route_table.size());
        route_table.push_back(Route{method, compile_pattern(pattern), run});
    }
    RouteRegistrar(const char *method, const char *pattern, const char *existing) {
        void (*run)(RouteCall &) = route_table.at(route_keys.at(existing)).run;
        route_keys.emplace(std::string(method) + " " + pattern, route_table.size());
        route_table.push_back(Route{method, compile_pattern(pattern), run});
    }
};

#include "gui/route.hpp"

bool send_all(int fd, const std::string &data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        ssize_t count = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (count <= 0)
            return false;
        sent += static_cast<std::size_t>(count);
    }
    return true;
}

void reply(int fd, int status, const std::string &type, const std::string &body, const std::string &extra = "") {
    std::string reason = "OK";
    if (status == 400)
        reason = "Bad Request";
    else if (status == 401)
        reason = "Unauthorized";
    else if (status == 403)
        reason = "Forbidden";
    else if (status == 404)
        reason = "Not Found";
    else if (status == 500)
        reason = "Error";
    std::ostringstream head;
    head << "HTTP/1.1 " << status << " " << reason << "\r\nContent-Type: " << type << "\r\nContent-Length: " << body.size() << "\r\nConnection: close\r\n"
         << extra << "\r\n";
    send_all(fd, head.str());
    send_all(fd, body);
}

void reply_json(int fd, int status, const std::string &body, const std::string &extra = "") { reply(fd, status, "application/json; charset=utf-8", body, extra); }

std::string header_value(const HttpRequest &request, const std::string &name) {
    for (const auto &item : request.headers) {
        if (item.first.size() != name.size())
            continue;
        bool same = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(item.first[i])) != std::tolower(static_cast<unsigned char>(name[i]))) {
                same = false;
            }
        }
        if (same)
            return item.second;
    }
    return "";
}

std::string cookie_token(const std::string &cookie) {
    std::size_t start = 0;
    while (start < cookie.size()) {
        std::size_t end = cookie.find(';', start);
        if (end == std::string::npos)
            end = cookie.size();
        std::string part = cookie.substr(start, end - start);
        std::size_t begin = 0;
        while (begin < part.size() && part[begin] == ' ')
            ++begin;
        if (part.compare(begin, 13, "ledger_token=") == 0)
            return part.substr(begin + 13);
        start = end + 1;
    }
    return "";
}

HttpRequest read_request(int fd) {
    std::string raw;
    char buffer[4096];
    while (raw.find("\r\n\r\n") == std::string::npos) {
        ssize_t count = ::recv(fd, buffer, sizeof(buffer), 0);
        if (count <= 0)
            break;
        raw.append(buffer, static_cast<std::size_t>(count));
        if (raw.size() > 2000000)
            break;
    }
    HttpRequest request;
    std::size_t head_end = raw.find("\r\n\r\n");
    if (head_end == std::string::npos)
        return request;
    std::string head = raw.substr(0, head_end);
    std::istringstream lines(head);
    std::string request_line;
    std::getline(lines, request_line);
    if (!request_line.empty() && request_line.back() == '\r')
        request_line.pop_back();
    std::istringstream request_parser(request_line);
    std::string target;
    request_parser >> request.method >> target;
    std::size_t query_at = target.find('?');
    request.path = query_at == std::string::npos ? target : target.substr(0, query_at);
    if (query_at != std::string::npos)
        request.query = parse_query(target.substr(query_at + 1));
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        std::size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        std::string value = line.substr(colon + 1);
        std::size_t begin = 0;
        while (begin < value.size() && value[begin] == ' ')
            ++begin;
        request.headers[line.substr(0, colon)] = value.substr(begin);
    }
    std::size_t length = 0;
    std::string declared = header_value(request, "Content-Length");
    if (!declared.empty()) {
        long long parsed = 0;
        try {
            std::size_t pos = 0;
            parsed = std::stoll(declared, &pos);
            if (pos != declared.size())
                throw DomainError("请求体长度不合法");
        } catch (const DomainError &) {
            throw;
        } catch (const std::exception &) {
            throw DomainError("请求体长度不合法");
        }
        if (parsed < 0 || parsed > 2000000)
            throw DomainError("请求体长度不合法");
        length = static_cast<std::size_t>(parsed);
    }
    request.body = raw.substr(head_end + 4);
    while (request.body.size() < length) {
        ssize_t count = ::recv(fd, buffer, sizeof(buffer), 0);
        if (count <= 0)
            break;
        request.body.append(buffer, static_cast<std::size_t>(count));
    }
    if (request.body.size() > length)
        request.body.resize(length);
    request.token = cookie_token(header_value(request, "Cookie"));
    return request;
}

std::vector<std::string> split_path(const std::string &path) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start < path.size()) {
        std::size_t slash = path.find('/', start);
        if (slash == std::string::npos)
            slash = path.size();
        if (slash > start)
            parts.push_back(path.substr(start, slash - start));
        start = slash + 1;
    }
    return parts;
}

std::string read_file(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

std::string content_type(const std::filesystem::path &path) {
    std::string extension = path.extension().string();
    if (extension == ".css")
        return "text/css; charset=utf-8";
    if (extension == ".js")
        return "text/javascript; charset=utf-8";
    if (extension == ".html")
        return "text/html; charset=utf-8";
    if (extension == ".svg")
        return "image/svg+xml";
    if (extension == ".png")
        return "image/png";
    if (extension == ".ico")
        return "image/x-icon";
    return "application/octet-stream";
}

bool serve_file(int fd, const std::filesystem::path &web_root, const std::string &path) {
    std::string relative;
    if (path == "/" || path == "/index.html")
        relative = "index.html";
    else if (path == "/app.js")
        relative = "app.js";
    else if (path == "/styles.css")
        relative = "styles.css";
    else if (path.rfind("/assets/", 0) == 0)
        relative = path.substr(1);
    else
        return false;
    if (relative.find("..") != std::string::npos || relative.find('\\') != std::string::npos) {
        reply(fd, 404, "text/plain; charset=utf-8", "not found");
        return true;
    }
    std::filesystem::path file = web_root / relative;
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        reply(fd, 404, "text/plain; charset=utf-8", "not found");
        return true;
    }
    reply(fd, 200, content_type(file), read_file(file));
    return true;
}

EntryDraft draft_from(const std::map<std::string, std::string> &body) {
    EntryDraft draft;
    draft.kind = field(body, "kind");
    draft.category_id = as_ll_key(body, "category_id");
    draft.amount = field(body, "amount");
    draft.occurred_at = field(body, "occurred_at");
    draft.member_user_id = as_ll_key(body, "member_user_id");
    draft.note = optional_field(body, "note");
    draft.shared = as_bool(optional_field(body, "shared").empty() ? "true" : field(body, "shared"));
    if (!optional_field(body, "corrects_id").empty())
        draft.corrects_id = as_ll_key(body, "corrects_id");
    return draft;
}

EntryPatch patch_from(const std::map<std::string, std::string> &body) {
    EntryPatch patch;
    if (body.count("kind"))
        patch.kind = body.at("kind");
    if (body.count("category_id"))
        patch.category_id = as_ll(body.at("category_id"));
    if (body.count("amount"))
        patch.amount = body.at("amount");
    if (body.count("occurred_at"))
        patch.occurred_at = body.at("occurred_at");
    if (body.count("member_user_id"))
        patch.member_user_id = as_ll(body.at("member_user_id"));
    if (body.count("note"))
        patch.note = body.at("note");
    if (body.count("shared"))
        patch.shared = as_bool(body.at("shared"));
    return patch;
}

std::string request_id_of(const std::map<std::string, std::string> &body) { return field(body, "request_id"); }

int status_for_error(const DomainError &error) {
    if (error.message == "未登录" || error.message == "会话已失效")
        return 401;
    if (error.message.find("不存在") != std::string::npos)
        return 404;
    if (error.message.find("无权") != std::string::npos || error.message.find("非成员") != std::string::npos) {
        return 403;
    }
    return 400;
}

bool bind_route(const Route &route, const HttpRequest &request, std::map<std::string, std::string> &params) {
    if (route.method != request.method)
        return false;
    const auto parts = split_path(request.path);
    if (parts.size() != route.pieces.size())
        return false;
    params.clear();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (route.pieces[i].parameter)
            params[route.pieces[i].value] = parts[i];
        else if (route.pieces[i].value != parts[i])
            return false;
    }
    return true;
}

ROUTE("GET", "/api/me") {
    User user = call.app->require_user(call.request->token);
    reply_json(call.fd, 200, Json().raw("user", user_json(user)).str("now", now_text()).done());
}

ROUTE("POST", "/api/register") {
    std::string display_name = optional_field(call.body, "display_name");
    std::string username = field(call.body, "username");
    if (display_name.empty())
        display_name = username;
    User user = call.app->register_user(username, field(call.body, "password"), display_name);
    reply_json(call.fd, 200, user_json(user));
}

ROUTE("POST", "/api/login") {
    Session session = call.app->login(field(call.body, "username"), field(call.body, "password"));
    reply_json(call.fd, 200, Json().raw("user", Json().num("id", session.user_id).str("username", session.username).str("display_name", session.display_name).done()).str("expires_at", session.expires_at).done(), "Set-Cookie: ledger_token=" + session.token + "; HttpOnly; Path=/; SameSite=Lax\r\n");
}

ROUTE("POST", "/api/logout") {
    call.app->logout(call.request->token);
    reply_json(call.fd, 200, Json().str("message", "已退出").done(), "Set-Cookie: ledger_token=; HttpOnly; Path=/; Max-Age=0\r\n");
}

ROUTE("GET", "/api/invitations") {
    std::vector<std::string> rows;
    for (const auto &row : call.app->list_incoming(call.request->token))
        rows.push_back(invitation_json(row));
    reply_json(call.fd, 200, Json().raw("items", join_array(rows)).done());
}

ROUTE("POST", "/api/invitations/:invitation/accept") { reply_json(call.fd, 200, result_json(call.app->accept_invite(call.request->token, call.id("invitation"), request_id_of(call.body)))); }

ROUTE("POST", "/api/invitations/:invitation/decline") { reply_json(call.fd, 200, result_json(call.app->decline_invite(call.request->token, call.id("invitation"), request_id_of(call.body)))); }

ROUTE("GET", "/api/ledgers") {
    std::string month = optional_field(call.request->query, "month");
    if (month.empty())
        month = current_month();
    reply_json(call.fd, 200, hall_json(*call.app, call.request->token, month));
}

ROUTE("POST", "/api/ledgers") { reply_json(call.fd, 200, result_json(call.app->create_ledger(call.request->token, field(call.body, "name"), request_id_of(call.body)))); }

ROUTE("GET", "/api/ledgers/:ledger") { reply_json(call.fd, 200, meta_json(*call.app, call.request->token, call.id("ledger"))); }

ROUTE("GET", "/api/ledgers/:ledger/summary") {
    App &app = *call.app;
    const std::string &token = call.request->token;
    long long ledger_id = call.id("ledger");
    std::string month = optional_field(call.request->query, "month");
    if (month.empty())
        month = current_month();
    std::vector<LedgerInfo> ledgers = app.list_ledgers(token);
    const LedgerInfo *found = nullptr;
    for (const auto &ledger : ledgers) {
        if (ledger.id == ledger_id)
            found = &ledger;
    }
    if (found == nullptr)
        throw DomainError("账本不存在", "", ledger_id);
    reply_json(call.fd, 200, summary_json(app, token, *found, month));
}

ROUTE("POST", "/api/ledgers/:ledger/archive") { reply_json(call.fd, 200, result_json(call.app->archive_ledger(call.request->token, call.id("ledger"), request_id_of(call.body)))); }

ROUTE("POST", "/api/ledgers/:ledger/leave") { reply_json(call.fd, 200, result_json(call.app->leave_ledger(call.request->token, call.id("ledger"), request_id_of(call.body)))); }

ROUTE("GET", "/api/ledgers/:ledger/categories") {
    std::vector<std::string> rows;
    for (const auto &row : call.app->list_categories(call.request->token, call.id("ledger"))) {
        rows.push_back(category_json(row));
    }
    reply_json(call.fd, 200, Json().raw("items", join_array(rows)).done());
}

ROUTE("POST", "/api/ledgers/:ledger/categories") { reply_json(call.fd, 200, result_json(call.app->add_category(call.request->token, call.id("ledger"), field(call.body, "name"), field(call.body, "kind"), request_id_of(call.body)))); }

ROUTE("GET", "/api/ledgers/:ledger/members") {
    std::vector<std::string> rows;
    for (const auto &row : call.app->list_members(call.request->token, call.id("ledger"))) {
        rows.push_back(member_json(row));
    }
    reply_json(call.fd, 200, Json().raw("items", join_array(rows)).done());
}

ROUTE("POST", "/api/ledgers/:ledger/members/:user/role") { reply_json(call.fd, 200, result_json(call.app->change_role(call.request->token, call.id("ledger"), call.id("user"), field(call.body, "role"), request_id_of(call.body)))); }

ROUTE("POST", "/api/ledgers/:ledger/members/:user/transfer") { reply_json(call.fd, 200, result_json(call.app->transfer_owner(call.request->token, call.id("ledger"), call.id("user"), request_id_of(call.body)))); }

ROUTE("POST", "/api/ledgers/:ledger/members/:user/remove") { reply_json(call.fd, 200, result_json(call.app->remove_member(call.request->token, call.id("ledger"), call.id("user"), request_id_of(call.body)))); }

ROUTE("GET", "/api/ledgers/:ledger/invitations") {
    std::vector<std::string> rows;
    for (const auto &row : call.app->list_outgoing(call.request->token, call.id("ledger"))) {
        rows.push_back(invitation_json(row));
    }
    reply_json(call.fd, 200, Json().raw("items", join_array(rows)).done());
}

// 同一处理函数的其他路径。
ROUTE_ALIAS("GET", "/api/ledgers/:ledger/outgoing", "GET /api/ledgers/:ledger/invitations");

ROUTE("POST", "/api/ledgers/:ledger/invitations") { reply_json(call.fd, 200, result_json(call.app->invite(call.request->token, call.id("ledger"), field(call.body, "username"), field(call.body, "role"), request_id_of(call.body)))); }

ROUTE_ALIAS("POST", "/api/ledgers/:ledger/invite", "POST /api/ledgers/:ledger/invitations");

ROUTE("GET", "/api/ledgers/:ledger/entries") {
    App &app = *call.app;
    const HttpRequest &request = *call.request;
    const std::string &token = request.token;
    long long ledger_id = call.id("ledger");
    EntryFilter filter;
    if (request.query.count("kind") && !request.query.at("kind").empty())
        filter.kind = request.query.at("kind");
    if (request.query.count("status") && !request.query.at("status").empty()) {
        filter.status = request.query.at("status");
    }
    std::string category = request.query.count("category") ? request.query.at("category") : optional_field(request.query, "category_id");
    std::string member = request.query.count("member") ? request.query.at("member") : optional_field(request.query, "member_user_id");
    if (!category.empty())
        filter.category_id = as_ll(category);
    if (!member.empty())
        filter.member_user_id = as_ll(member);
    if (request.query.count("from") && !request.query.at("from").empty()) {
        filter.occurred_from = request.query.at("from");
    }
    if (request.query.count("to") && !request.query.at("to").empty())
        filter.occurred_to = request.query.at("to");
    if (request.query.count("min") && !request.query.at("min").empty())
        filter.amount_min = request.query.at("min");
    if (request.query.count("max") && !request.query.at("max").empty())
        filter.amount_max = request.query.at("max");
    if (request.query.count("page") && !request.query.at("page").empty()) {
        filter.page = static_cast<int>(as_ll(request.query.at("page")));
    }
    QueryPage page = app.search_entries(token, ledger_id, filter);
    std::vector<std::string> items;
    for (const auto &entry : page.items)
        items.push_back(entry_json(entry));
    reply_json(call.fd, 200, Json().raw("items", join_array(items)).num("total", page.total).num("page", page.page).num("page_size", page.page_size).done());
}

ROUTE("POST", "/api/ledgers/:ledger/entries") { reply_json(call.fd, 200, result_json(call.app->add_entry(call.request->token, call.id("ledger"), request_id_of(call.body), draft_from(call.body)))); }

ROUTE("GET", "/api/ledgers/:ledger/budgets") {
    std::string month = optional_field(call.request->query, "month");
    if (month.empty())
        month = current_month();
    reply_json(call.fd, 200, budget_json(call.app->budget_report(call.request->token, call.id("ledger"), month)));
}

ROUTE_ALIAS("GET", "/api/ledgers/:ledger/budget", "GET /api/ledgers/:ledger/budgets");

ROUTE("POST", "/api/ledgers/:ledger/budgets") {
    std::string month = call.body.count("month") ? call.body.at("month") : field(call.body, "year_month");
    std::string category_text = optional_field(call.body, "category_id");
    long long category = (category_text.empty() || category_text == "null") ? 0 : as_ll(category_text);
    reply_json(call.fd, 200, result_json(call.app->set_budget(call.request->token, call.id("ledger"), month, field(call.body, "amount"), request_id_of(call.body), category)));
}

ROUTE_ALIAS("POST", "/api/ledgers/:ledger/budget", "POST /api/ledgers/:ledger/budgets");

ROUTE("GET", "/api/ledgers/:ledger/stats") {
    const auto &query = call.request->query;
    std::string start = query.count("start") ? query.at("start") : optional_field(query, "from");
    std::string end = query.count("end") ? query.at("end") : optional_field(query, "to");
    reply_json(call.fd, 200, stats_json(call.app->stats(call.request->token, call.id("ledger"), start, end), start, end));
}

ROUTE("GET", "/api/ledgers/:ledger/settlements") {
    std::vector<std::string> rows;
    for (const auto &row : call.app->list_settlements(call.request->token, call.id("ledger"))) {
        rows.push_back(settlement_summary_json(row));
    }
    reply_json(call.fd, 200, Json().raw("items", join_array(rows)).done());
}

ROUTE_ALIAS("GET", "/api/ledgers/:ledger/settle", "GET /api/ledgers/:ledger/settlements");

ROUTE("POST", "/api/ledgers/:ledger/settlements") {
    std::string start = call.body.count("start") ? call.body.at("start") : field(call.body, "start_date");
    std::string end = call.body.count("end") ? call.body.at("end") : field(call.body, "end_date");
    reply_json(call.fd, 200, result_json(call.app->settle(call.request->token, call.id("ledger"), start, end, request_id_of(call.body))));
}

ROUTE_ALIAS("POST", "/api/ledgers/:ledger/settle", "POST /api/ledgers/:ledger/settlements");

ROUTE("GET", "/api/ledgers/:ledger/logs") {
    const auto &query = call.request->query;
    std::string operator_text = query.count("operator") ? query.at("operator") : optional_field(query, "operator_id");
    long long operator_id = operator_text.empty() ? 0 : as_ll(operator_text);
    std::vector<std::string> rows;
    for (const auto &row : call.app->search_logs(call.request->token, call.id("ledger"), operator_id, optional_field(query, "action"), optional_field(query, "from"), optional_field(query, "to"))) {
        rows.push_back(log_json(row));
    }
    reply_json(call.fd, 200, Json().raw("items", join_array(rows)).done());
}

ROUTE("POST", "/api/ledgers/:ledger/role") { reply_json(call.fd, 200, result_json(call.app->change_role(call.request->token, call.id("ledger"), as_ll_key(call.body, "user_id"), field(call.body, "role"), request_id_of(call.body)))); }

ROUTE("POST", "/api/ledgers/:ledger/transfer") { reply_json(call.fd, 200, result_json(call.app->transfer_owner(call.request->token, call.id("ledger"), as_ll_key(call.body, "user_id"), request_id_of(call.body)))); }

ROUTE("POST", "/api/ledgers/:ledger/remove") { reply_json(call.fd, 200, result_json(call.app->remove_member(call.request->token, call.id("ledger"), as_ll_key(call.body, "user_id"), request_id_of(call.body)))); }

ROUTE("GET", "/api/entries/:entry") { reply_json(call.fd, 200, entry_json(call.app->get_entry(call.request->token, call.id("entry")))); }

ROUTE("POST", "/api/entries/:entry/modify") { reply_json(call.fd, 200, result_json(call.app->modify_entry(call.request->token, call.id("entry"), request_id_of(call.body), patch_from(call.body)))); }

ROUTE("POST", "/api/entries/:entry/correct") {
    Entry original = call.app->get_entry(call.request->token, call.id("entry"));
    EntryDraft draft = draft_from(call.body);
    draft.corrects_id = call.id("entry");
    reply_json(call.fd, 200, result_json(call.app->add_entry(call.request->token, original.ledger_id, request_id_of(call.body), draft)));
}

ROUTE("POST", "/api/entries/:entry/withdraw") { reply_json(call.fd, 200, result_json(call.app->withdraw_entry(call.request->token, call.id("entry"), request_id_of(call.body)))); }

ROUTE("POST", "/api/entries/:entry/approve") { reply_json(call.fd, 200, result_json(call.app->approve_entry(call.request->token, call.id("entry"), request_id_of(call.body)))); }

ROUTE("POST", "/api/entries/:entry/reject") { reply_json(call.fd, 200, result_json(call.app->reject_entry(call.request->token, call.id("entry"), field(call.body, "reason"), request_id_of(call.body)))); }

ROUTE("POST", "/api/entries/:entry/void") { reply_json(call.fd, 200, result_json(call.app->void_entry(call.request->token, call.id("entry"), field(call.body, "reason"), request_id_of(call.body)))); }

ROUTE("POST", "/api/entries/:entry/resubmit") { reply_json(call.fd, 200, result_json(call.app->resubmit_entry(call.request->token, call.id("entry"), request_id_of(call.body)))); }

ROUTE("GET", "/api/settlements/:settlement") { reply_json(call.fd, 200, settlement_detail_json(call.app->get_settlement(call.request->token, call.id("settlement")))); }

#undef ROUTE_ALIAS
#undef ROUTE
#undef ROUTE_DEFINE
#undef ROUTE_CAT
#undef ROUTE_CAT_IMPL

// 先找静态文件，再按登记顺序匹配接口。
void handle(App &app, int fd, const HttpRequest &request, const std::filesystem::path &web_root) {
    if (request.method == "GET" && serve_file(fd, web_root, request.path))
        return;
    auto body = request.body.empty() ? std::map<std::string, std::string>{} : parse_json_object(request.body);
    for (const Route &route : route_table) {
        std::map<std::string, std::string> params;
        if (!bind_route(route, request, params))
            continue;
        RouteCall call;
        call.app = &app;
        call.fd = fd;
        call.request = &request;
        call.body = body;
        call.params = std::move(params);
        route.run(call);
        return;
    }
    reply_json(fd, 404, error_json("接口不存在"));
}

std::filesystem::path resolve_web(const std::string &preferred) {
    namespace fs = std::filesystem;
    if (!preferred.empty() && fs::exists(fs::path(preferred) / "index.html"))
        return preferred;
    if (fs::exists("frontend/index.html"))
        return "frontend";
    if (fs::exists("../frontend/index.html"))
        return "../frontend";
    return preferred;
}

} // namespace

int run_gui(const std::string &database_path, int port, const std::string &web_root) {
    App app(database_path);
    auto root = resolve_web(web_root);
    int server = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0)
        throw std::runtime_error("图形界面无法启动");
    int yes = 1;
    ::setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (::bind(server, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        ::close(server);
        throw std::runtime_error("端口已被占用");
    }
    if (::listen(server, 32) != 0) {
        ::close(server);
        throw std::runtime_error("图形界面无法启动");
    }
    std::cout << "图形界面: http://127.0.0.1:" << port << "\n数据库: " << database_path << "\n";
    while (true) {
        int client = ::accept(server, nullptr, nullptr);
        if (client < 0)
            continue;
        std::thread([client, &app, root] {
            try {
                HttpRequest request = read_request(client);
                handle(app, client, request, root);
            } catch (const DomainError &error) {
                reply_json(client, status_for_error(error), error_json(error.message));
            } catch (const std::exception &error) {
                reply_json(client, 500, error_json(error.what()));
            }
            ::close(client);
        }).detach();
    }
}

} // namespace ledger
