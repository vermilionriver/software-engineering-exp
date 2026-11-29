#include "cli/cli.hpp"

#include "gui/gui.hpp"
#include "ledger/app.hpp"
#include "ledger/demo.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace {
constexpr const char *kSessionFile = ".ledger-session";

struct Args {
    std::string db = "ledger.db";             // 数据库文件
    std::string request_id;                   // 本次写操作的请求号
    std::string command;                      // 命令名
    std::vector<std::string> positionals;     // 命令名之后的位置参数
    std::map<std::string, std::string> flags; // --name 对应的值
};

// 参数来自位置参数或 --name。标志可以带缺省值。
enum class Source { Positional,
                    Flag };

struct Param {
    const char *name;               // 绑定时使用的名字
    Source source;                  // 从位置参数还是标志读取
    const char *fallback = nullptr; // 标志缺省值，空指针表示没有缺省
};

Param pos(const char *name) { return {name, Source::Positional, nullptr}; }

Param opt(const char *name, const char *fallback = nullptr) { return {name, Source::Flag, fallback}; }

struct Call {
    const Args &args;                          // 本次命令行
    ledger::App *app = nullptr;                // 已打开的账本，不需要数据库时为空
    std::string token;                         // 当前登录令牌
    std::map<std::string, std::string> params; // 按名字取到的参数值

    std::string text(const char *name) const {
        auto found = params.find(name);
        return found == params.end() ? std::string() : found->second;
    }
    bool has(const char *name) const { return params.find(name) != params.end(); }
    long long integer(const char *name) const { return std::stoll(text(name)); }
};

std::map<std::string, std::string> bind_params(const std::vector<Param> &params, const Args &args) {
    std::map<std::string, std::string> bound;
    std::size_t index = 0;
    for (const Param &param : params) {
        switch (param.source) {
        case Source::Positional:
            if (index >= args.positionals.size())
                throw ledger::DomainError("参数不足");
            bound[param.name] = args.positionals[index++];
            break;
        case Source::Flag: {
            auto found = args.flags.find(param.name);
            if (found != args.flags.end())
                bound[param.name] = found->second;
            else if (param.fallback != nullptr)
                bound[param.name] = param.fallback;
            break;
        }
        }
    }
    return bound;
}

struct Command {
    std::vector<Param> params; // 这条命令要绑定的参数
    bool uses_app = true;      // 执行前是否打开数据库
    int (*run)(const Call &);  // 处理函数
};

// 命令登记表。别名要写在被复制的命令之后。
std::map<std::string, Command> command_table;

// 构造时写入登记表。传入已有命令时，再登记一个名字。
struct CommandRegistrar {
    CommandRegistrar(const char *name, bool uses_app, std::vector<Param> params, int (*run)(const Call &)) {
        command_table.emplace(name, Command{std::move(params), uses_app, run});
    }
    CommandRegistrar(const char *name, const Command &command) {
        command_table.emplace(name, command);
    }
};

Args parse_args(int argc, char **argv) {
    Args args;
    for (int i = 1; i < argc; ++i) {
        std::string item = argv[i];
        if (item == "--db" && i + 1 < argc) {
            args.db = argv[++i];
        } else if (item.rfind("--", 0) == 0 && i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
            args.flags[item.substr(2)] = argv[++i];
        } else if (args.command.empty()) {
            args.command = item;
        } else {
            args.positionals.push_back(item);
        }
    }
    args.request_id = "cli-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    return args;
}

std::string read_token() {
    std::ifstream input(kSessionFile);
    std::string token;
    std::getline(input, token);
    return token;
}

void write_token(const std::string &token) {
    std::ofstream output(kSessionFile, std::ios::trunc);
    output << token << "\n";
}

std::string yuan(long long cents) {
    bool negative = cents < 0;
    long long absolute = negative ? -cents : cents;
    std::string text = (negative ? "-" : "") + std::to_string(absolute / 100) + ".";
    int fraction = static_cast<int>(absolute % 100);
    if (fraction < 10)
        text += "0";
    return text + std::to_string(fraction);
}

void print_result(const ledger::Result &result) {
    std::cout << result.object_id << " " << result.message;
    if (result.replayed)
        std::cout << " replayed";
    if (result.withdrawn)
        std::cout << " withdrawn " << result.withdrawn;
    std::cout << "\n";
}

void print_entry(const ledger::Entry &entry) { std::cout << entry.id << " " << entry.occurred_at << " " << entry.kind << " " << entry.category_name << " " << yuan(entry.amount_cents) << " " << entry.member_name << " " << entry.status << " " << entry.note << "\n"; }

void print_usage() {
    std::cerr << "用法: ledger <命令> [--db 文件]\n"
              << "账号: register login logout whoami\n"
              << "账本: create-ledger ledgers archive categories category\n"
              << "成员: invitations outgoing invite accept decline members role "
                 "transfer remove leave\n"
              << "收支: add correct modify withdraw approve reject void resubmit "
                 "entry entries\n"
              << "汇总: budget budgets stats settle settlements settlement logs\n"
              << "其他: demo gui\n";
}

COMMAND_OFFLINE_NONE("demo") { return ledger::run_demo(call.args.db); }

COMMAND_OFFLINE("gui", opt("port", "8765")) { return ledger::run_gui(call.args.db, std::stoi(call.text("port")), LEDGER_SOURCE_WEB); }

COMMAND("register", pos("username"), pos("password"), pos("display")) {
    auto user = call.app->register_user(call.text("username"), call.text("password"), call.text("display"));
    std::cout << user.id << " " << user.username << " " << user.display_name << "\n";
    return 0;
}

COMMAND("login", pos("username"), pos("password")) {
    auto session = call.app->login(call.text("username"), call.text("password"));
    write_token(session.token);
    std::cout << session.username << "\n";
    return 0;
}

COMMAND_NONE("logout") {
    call.app->logout(call.token);
    write_token("");
    std::cout << "已退出\n";
    return 0;
}

COMMAND_NONE("whoami") {
    auto user = call.app->require_user(call.token);
    std::cout << user.id << " " << user.username << " " << user.display_name << "\n";
    return 0;
}

COMMAND("create-ledger", pos("name")) {
    print_result(call.app->create_ledger(call.token, call.text("name"), call.args.request_id));
    return 0;
}

COMMAND_NONE("ledgers") {
    for (const auto &row : call.app->list_ledgers(call.token)) {
        std::cout << row.id << " " << row.name << " " << row.role << " " << row.status << "\n";
    }
    return 0;
}

COMMAND("archive", pos("ledger")) {
    print_result(call.app->archive_ledger(call.token, call.integer("ledger"), call.args.request_id));
    return 0;
}

COMMAND("categories", pos("ledger")) {
    for (const auto &row : call.app->list_categories(call.token, call.integer("ledger"))) {
        std::cout << row.id << " " << row.name << " " << row.kind << "\n";
    }
    return 0;
}

COMMAND("category", pos("ledger"), pos("name"), pos("kind")) {
    print_result(call.app->add_category(call.token, call.integer("ledger"), call.text("name"), call.text("kind"), call.args.request_id));
    return 0;
}

COMMAND_NONE("invitations") {
    for (const auto &row : call.app->list_incoming(call.token)) {
        std::cout << row.id << " " << row.ledger_name << " " << row.role << " " << row.status << " " << row.inviter_name << "\n";
    }
    return 0;
}

COMMAND("outgoing", pos("ledger")) {
    for (const auto &row : call.app->list_outgoing(call.token, call.integer("ledger"))) {
        std::cout << row.id << " " << row.invitee_username << " " << row.role << " " << row.status << "\n";
    }
    return 0;
}

COMMAND("invite", pos("ledger"), pos("username"), pos("role")) {
    print_result(call.app->invite(call.token, call.integer("ledger"), call.text("username"), call.text("role"), call.args.request_id));
    return 0;
}

COMMAND("accept", pos("invitation")) {
    print_result(call.app->accept_invite(call.token, call.integer("invitation"), call.args.request_id));
    return 0;
}

COMMAND("decline", pos("invitation")) {
    print_result(call.app->decline_invite(call.token, call.integer("invitation"), call.args.request_id));
    return 0;
}

COMMAND("members", pos("ledger")) {
    for (const auto &row : call.app->list_members(call.token, call.integer("ledger"))) {
        std::cout << row.user_id << " " << row.username << " " << row.role << " " << row.display_name << (row.active ? "" : " left") << "\n";
    }
    return 0;
}

COMMAND("role", pos("ledger"), pos("user"), pos("role")) {
    print_result(call.app->change_role(call.token, call.integer("ledger"), call.integer("user"), call.text("role"), call.args.request_id));
    return 0;
}

COMMAND("transfer", pos("ledger"), pos("user")) {
    print_result(call.app->transfer_owner(call.token, call.integer("ledger"), call.integer("user"), call.args.request_id));
    return 0;
}

COMMAND("remove", pos("ledger"), pos("user")) {
    print_result(call.app->remove_member(call.token, call.integer("ledger"), call.integer("user"), call.args.request_id));
    return 0;
}

COMMAND("leave", pos("ledger")) {
    print_result(call.app->leave_ledger(call.token, call.integer("ledger"), call.args.request_id));
    return 0;
}

int add_entry(const Call &call, bool correction) {
    ledger::EntryDraft draft;
    draft.kind = call.text("kind");
    draft.category_id = call.integer("category");
    draft.amount = call.text("amount");
    draft.occurred_at = call.text("at");
    draft.member_user_id = call.integer("member");
    draft.note = call.text("note");
    draft.shared = call.text("shared") != "0";
    if (correction)
        draft.corrects_id = call.integer("corrects");
    print_result(call.app->add_entry(call.token, call.integer("ledger"), call.args.request_id, draft));
    return 0;
}

COMMAND("add", pos("ledger"), opt("kind", "expense"), opt("category"), opt("amount"), opt("at"), opt("member"), opt("note"), opt("shared", "1")) { return add_entry(call, false); }

COMMAND("correct", pos("ledger"), opt("kind", "expense"), opt("category"), opt("amount"), opt("at"), opt("member"), opt("note"), opt("shared", "1"), opt("corrects")) { return add_entry(call, true); }

COMMAND("modify", pos("entry"), opt("kind"), opt("category"), opt("amount"), opt("at"), opt("member"), opt("note"), opt("shared")) {
    ledger::EntryPatch patch;
    if (call.has("kind"))
        patch.kind = call.text("kind");
    if (call.has("category"))
        patch.category_id = call.integer("category");
    if (call.has("amount"))
        patch.amount = call.text("amount");
    if (call.has("at"))
        patch.occurred_at = call.text("at");
    if (call.has("member"))
        patch.member_user_id = call.integer("member");
    if (call.has("note"))
        patch.note = call.text("note");
    if (call.has("shared"))
        patch.shared = call.text("shared") != "0";
    print_result(call.app->modify_entry(call.token, call.integer("entry"), call.args.request_id, patch));
    return 0;
}

COMMAND("withdraw", pos("entry")) {
    print_result(call.app->withdraw_entry(call.token, call.integer("entry"), call.args.request_id));
    return 0;
}

COMMAND("approve", pos("entry")) {
    print_result(call.app->approve_entry(call.token, call.integer("entry"), call.args.request_id));
    return 0;
}

COMMAND("reject", pos("entry"), opt("reason")) {
    print_result(call.app->reject_entry(call.token, call.integer("entry"), call.text("reason"), call.args.request_id));
    return 0;
}

COMMAND("void", pos("entry"), opt("reason")) {
    print_result(call.app->void_entry(call.token, call.integer("entry"), call.text("reason"), call.args.request_id));
    return 0;
}

COMMAND("resubmit", pos("entry")) {
    print_result(call.app->resubmit_entry(call.token, call.integer("entry"), call.args.request_id));
    return 0;
}

COMMAND("entry", pos("entry")) {
    print_entry(call.app->get_entry(call.token, call.integer("entry")));
    return 0;
}

COMMAND("entries", pos("ledger"), opt("kind"), opt("status"), opt("category"), opt("member"), opt("from"), opt("to"), opt("min"), opt("max"), opt("page"), opt("month")) {
    ledger::EntryFilter filter;
    if (call.has("kind"))
        filter.kind = call.text("kind");
    if (call.has("status"))
        filter.status = call.text("status");
    if (call.has("category"))
        filter.category_id = call.integer("category");
    if (call.has("member"))
        filter.member_user_id = call.integer("member");
    if (call.has("from"))
        filter.occurred_from = call.text("from");
    if (call.has("to"))
        filter.occurred_to = call.text("to");
    if (call.has("min"))
        filter.amount_min = call.text("min");
    if (call.has("max"))
        filter.amount_max = call.text("max");
    if (call.has("page"))
        filter.page = std::stoi(call.text("page"));
    if (call.has("month") && !call.has("from")) {
        filter.occurred_from = call.text("month") + "-01";
        filter.occurred_to = call.text("month") + "-31";
    }
    auto page = call.app->search_entries(call.token, call.integer("ledger"), filter);
    std::cout << "total " << page.total << " page " << page.page << "\n";
    for (const auto &entry : page.items)
        print_entry(entry);
    return 0;
}

COMMAND("budget", pos("ledger"), opt("month"), opt("amount"), opt("category", "0")) {
    print_result(call.app->set_budget(call.token, call.integer("ledger"), call.text("month"), call.text("amount"), call.args.request_id, call.integer("category")));
    return 0;
}

COMMAND("budgets", pos("ledger"), opt("month")) {
    auto report = call.app->budget_report(call.token, call.integer("ledger"), call.text("month"));
    std::cout << report.total.name << " used " << yuan(report.total.used_cents);
    if (report.total.has_budget)
        std::cout << " budget " << yuan(report.total.budget_cents);
    if (report.total.overspent)
        std::cout << " overspent";
    std::cout << "\n";
    for (const auto &line : report.categories) {
        std::cout << line.category_id << " " << line.name << " used " << yuan(line.used_cents);
        if (line.has_budget)
            std::cout << " budget " << yuan(line.budget_cents);
        if (line.overspent)
            std::cout << " overspent";
        std::cout << "\n";
    }
    return 0;
}

// budgets 的另一个名字。
COMMAND_ALIAS("summary", "budgets");

COMMAND("stats", pos("ledger"), opt("from"), opt("to")) {
    auto report = call.app->stats(call.token, call.integer("ledger"), call.text("from"), call.text("to"));
    for (const auto &row : report.by_category) {
        std::cout << "category " << row.name << " " << row.kind << " " << yuan(row.total_cents) << "\n";
    }
    for (const auto &row : report.by_member) {
        std::cout << "member " << row.name << " " << row.kind << " " << yuan(row.total_cents) << "\n";
    }
    return 0;
}

COMMAND("settle", pos("ledger"), opt("from"), opt("to")) {
    print_result(call.app->settle(call.token, call.integer("ledger"), call.text("from"), call.text("to"), call.args.request_id));
    return 0;
}

COMMAND("settlements", pos("ledger")) {
    for (const auto &row : call.app->list_settlements(call.token, call.integer("ledger"))) {
        std::cout << row.id << " " << row.code << " " << row.start_date << " " << row.end_date << " " << yuan(row.snapshot_total_cents) << "\n";
    }
    return 0;
}

COMMAND("settlement", pos("settlement")) {
    auto row = call.app->get_settlement(call.token, call.integer("settlement"));
    std::cout << row.code << " " << row.start_date << " " << row.end_date << " " << yuan(row.snapshot_total_cents) << "\n";
    long long sum = 0;
    for (const auto &net : row.nets) {
        sum += net.net_cents;
        std::cout << net.display_name << " paid " << yuan(net.paid_cents) << " owed " << yuan(net.owed_cents) << " net " << yuan(net.net_cents) << "\n";
    }
    std::cout << "net " << yuan(sum) << "\n";
    return 0;
}

COMMAND("logs", pos("ledger"), opt("operator", "0"), opt("action"), opt("from"), opt("to")) {
    auto rows = call.app->search_logs(call.token, call.integer("ledger"), call.integer("operator"), call.text("action"), call.text("from"), call.text("to"));
    for (const auto &row : rows) {
        std::cout << row.id << " " << row.happened_at << " " << row.operator_username << " " << row.action << " " << row.object_type << " " << row.object_id << " " << (row.success ? "ok" : row.reason) << "\n";
    }
    return 0;
}

// 绑定参数后执行。需要数据库时先打开，并读登录令牌。
int run_command(const Command &command, const Args &args) {
    std::optional<ledger::App> opened;
    ledger::App *app = nullptr;
    std::string token;
    if (command.uses_app) {
        opened.emplace(args.db);
        app = &*opened;
        token = read_token();
    }
    Call call{args, app, std::move(token), bind_params(command.params, args)};
    return command.run(call);
}

#undef COMMAND_ALIAS_AT
#undef COMMAND_ALIAS
#undef COMMAND_OFFLINE_NONE
#undef COMMAND_OFFLINE
#undef COMMAND_NONE
#undef COMMAND
#undef COMMAND_DEFINE
#undef COMMAND_CAT
#undef COMMAND_CAT_IMPL

// 按名字查找并执行，找不到就打印用法。
int execute(const Args &args) {
    auto found = command_table.find(args.command);
    if (found == command_table.end()) {
        print_usage();
        return 2;
    }
    return run_command(found->second, args);
}

} // namespace

namespace ledger {

int run(int argc, char **argv) {
    try {
        Args args = parse_args(argc, argv);
        if (args.command.empty() || args.command == "help") {
            print_usage();
            return args.command.empty() ? 2 : 0;
        }
        return execute(args);
    } catch (const ledger::DomainError &error) {
        std::cerr << error.message << "\n";
        return 1;
    } catch (const std::exception &error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}

} // namespace ledger
