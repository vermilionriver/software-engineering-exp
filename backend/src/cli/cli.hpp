#pragma once

namespace ledger {

// 定义一条命令：用行号生成函数并登记。
// 参数外包一层圆括号，避免逗号切开宏参数。
// COMMAND 会打开数据库。COMMAND_NONE 没有参数。
// COMMAND_OFFLINE 不打开数据库。COMMAND_ALIAS 复用已有命令。
#define COMMAND_CAT_IMPL(left, right) left##right
#define COMMAND_CAT(left, right) COMMAND_CAT_IMPL(left, right)
#define COMMAND_DEFINE(line, name, uses_app, params)                                                                                                                \
    static int COMMAND_CAT(command_line_, line)(const Call &);                                                                                                      \
    [[maybe_unused]] static const CommandRegistrar COMMAND_CAT(register_line_, line)(name, uses_app, std::vector<Param> params, &COMMAND_CAT(command_line_, line)); \
    static int COMMAND_CAT(command_line_, line)(const Call &call)
#define COMMAND(name, ...) COMMAND_DEFINE(__LINE__, name, true, ({__VA_ARGS__}))
#define COMMAND_NONE(name) COMMAND_DEFINE(__LINE__, name, true, ())
#define COMMAND_OFFLINE(name, ...) COMMAND_DEFINE(__LINE__, name, false, ({__VA_ARGS__}))
#define COMMAND_OFFLINE_NONE(name) COMMAND_DEFINE(__LINE__, name, false, ())
#define COMMAND_ALIAS(name, existing) COMMAND_ALIAS_AT(__LINE__, name, existing)
#define COMMAND_ALIAS_AT(line, name, existing) [[maybe_unused]] static const CommandRegistrar COMMAND_CAT(alias_line_, line)(name, command_table.at(existing))

// 按命令行参数执行对应命令。
int run(int argc, char **argv);

} // namespace ledger
