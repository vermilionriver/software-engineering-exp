#pragma once

// 用行号生成处理函数并登记。
// existing 是已登记的键，例如 "GET /api/ledgers/:ledger/budgets"。
#define ROUTE_CAT_IMPL(left, right) left##right
#define ROUTE_CAT(left, right) ROUTE_CAT_IMPL(left, right)
#define ROUTE_DEFINE(line, method, pattern)                                                                                   \
    static void ROUTE_CAT(route_line_, line)(RouteCall &);                                                                    \
    [[maybe_unused]] static const RouteRegistrar ROUTE_CAT(route_reg_, line)(method, pattern, &ROUTE_CAT(route_line_, line)); \
    static void ROUTE_CAT(route_line_, line)(RouteCall & call)
#define ROUTE(method, pattern) ROUTE_DEFINE(__LINE__, method, pattern)
#define ROUTE_ALIAS(method, pattern, existing) [[maybe_unused]] static const RouteRegistrar ROUTE_CAT(route_alias_, __LINE__)(method, pattern, existing)
