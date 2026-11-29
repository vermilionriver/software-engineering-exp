#pragma once

#include <optional>
#include <string>
#include <vector>

namespace ledger {

struct User {
    long long id = 0;         // 用户编号
    std::string username;     // 登录名
    std::string display_name; // 显示名
};

struct Session {
    std::string token;        // 登录令牌
    long long user_id = 0;    // 用户编号
    std::string username;     // 登录名
    std::string display_name; // 显示名
    std::string expires_at;   // 失效时间
};

struct Result {
    std::string message;      // 结果说明
    std::string object_id;    // 产生或指向的对象编号
    bool replayed = false;    // 同一请求号的再次提交
    long long withdrawn = 0;  // 顺带撤回的待审核记录数
    long long ledger_id = -1; // 相关账本，-1 表示没有
};

struct LedgerInfo {
    long long id = 0;         // 账本编号
    std::string name;         // 账本名称
    std::string status;       // active 或 archived
    std::string role;         // 当前用户的角色
    std::string display_name; // 当前用户在账本中的显示名
};

struct Category {
    long long id = 0; // 分类编号
    std::string name; // 分类名
    std::string kind; // income 或 expense
};

struct Member {
    long long id = 0;         // 成员关系编号
    long long user_id = 0;    // 用户编号
    std::string username;     // 登录名
    std::string display_name; // 账本内显示名
    std::string role;         // owner、reviewer 或 member
    bool active = false;      // 尚未退出
};

struct EntryDraft {
    std::string kind;                     // income 或 expense
    long long category_id = 0;            // 分类编号
    std::string amount;                   // 金额原文，单位是元
    std::string occurred_at;              // 发生时间
    long long member_user_id = 0;         // 所属成员的用户编号
    std::string note;                     // 备注
    std::optional<bool> shared;           // 是否分摊，未设置则按类型取默认
    std::optional<long long> corrects_id; // 被更正的记录编号
};

struct EntryPatch {
    std::optional<std::string> kind;         // 要改成的类型
    std::optional<long long> category_id;    // 要改成的分类
    std::optional<std::string> amount;       // 要改成的金额，单位是元
    std::optional<std::string> occurred_at;  // 要改成的发生时间
    std::optional<long long> member_user_id; // 要改成的所属成员
    std::optional<std::string> note;         // 要改成的备注
    std::optional<bool> shared;              // 要改成的分摊标记
};

struct Entry {
    long long id = 0;             // 记录编号
    long long ledger_id = 0;      // 所属账本
    std::string kind;             // income 或 expense
    long long category_id = 0;    // 分类编号
    std::string category_name;    // 分类名
    long long amount_cents = 0;   // 金额，单位是分
    std::string occurred_at;      // 发生时间
    long long membership_id = 0;  // 所属成员关系
    long long member_user_id = 0; // 所属成员的用户编号
    std::string member_name;      // 所属成员的显示名
    long long author_id = 0;      // 填写人的用户编号
    std::string author_username;  // 填写人的登录名
    std::string note;             // 备注
    bool shared = false;          // 是否参与分摊
    std::string status;           // 记录状态
    std::string rejection_reason; // 驳回原因
    std::string void_reason;      // 作废原因
    long long corrects_id = 0;    // 被更正的记录编号，0 表示不是更正
};

struct EntryFilter {
    std::optional<long long> category_id;     // 分类，未设置则不限
    std::optional<long long> member_user_id;  // 成员，未设置则不限
    std::optional<std::string> occurred_from; // 发生时间下限，含当天
    std::optional<std::string> occurred_to;   // 发生时间上限，含当天
    std::optional<std::string> amount_min;    // 金额下限，单位是元
    std::optional<std::string> amount_max;    // 金额上限，单位是元
    std::optional<std::string> status;        // 状态，未设置则不限
    std::optional<std::string> kind;          // 类型，未设置则不限
    int page = 1;                             // 页码，从 1 开始
};

struct QueryPage {
    std::vector<Entry> items; // 本页记录
    long long total = 0;      // 符合条件的总条数
    int page = 1;             // 当前页码
    int page_size = 20;       // 每页条数
};

struct BudgetLine {
    long long category_id = 0;  // 分类编号，0 表示整本账本
    std::string name;           // 分类名或「合计」
    bool has_budget = false;    // 是否设置了预算
    long long budget_cents = 0; // 预算金额，单位是分
    long long used_cents = 0;   // 已通过支出，单位是分
    bool overspent = false;     // 已用金额超过预算
};

struct BudgetReport {
    std::string year_month;             // 月份，形如 2026-11
    BudgetLine total;                   // 整本账本
    std::vector<BudgetLine> categories; // 各分类
};

struct StatRow {
    long long id = 0;            // 分类编号；按成员汇总时为 0
    std::string name;            // 分类名或成员显示名
    std::string kind;            // income 或 expense
    long long total_cents = 0;   // 已通过金额合计，单位是分
    long long user_id = 0;       // 成员用户编号；按分类汇总时为 0
    long long membership_id = 0; // 成员关系编号；按分类汇总时为 0
};

struct StatsReport {
    std::vector<StatRow> by_category; // 按分类
    std::vector<StatRow> by_member;   // 按成员
};

struct NetLine {
    long long membership_id = 0; // 成员关系编号
    long long user_id = 0;       // 用户编号
    std::string display_name;    // 结算时的显示名
    std::string role;            // 结算时的角色
    long long paid_cents = 0;    // 垫付的分摊支出，单位是分
    long long owed_cents = 0;    // 应承担的份额，单位是分
    long long net_cents = 0;     // 垫付减去应承担
};

struct Settlement {
    long long id = 0;                   // 结算单编号
    long long ledger_id = 0;            // 所属账本
    std::string code;                   // 结算单号
    std::string start_date;             // 起始日期，含当天
    std::string end_date;               // 结束日期，含当天
    long long stored_total_cents = 0;   // 结算时记下的合计，单位是分
    long long snapshot_total_cents = 0; // 快照金额合计，单位是分
    long long snapshot_count = 0;       // 纳入快照的记录条数
    std::vector<NetLine> nets;          // 各成员的分摊结果
};

struct LogRow {
    long long id = 0;              // 日志编号
    std::string happened_at;       // 发生时间
    long long operator_id = 0;     // 操作人用户编号
    std::string operator_username; // 操作人登录名
    std::string action;            // 动作
    std::string object_type;       // 对象种类
    std::string object_id;         // 对象编号
    bool success = false;          // 是否成功
    std::string reason;            // 失败原因，成功时为空
};

struct LedgerCounts {
    long long entries = 0;      // 收支条数
    long long amount_cents = 0; // 收支金额合计，单位是分
    long long settlements = 0;  // 结算单数
};

struct InvitationView {
    long long id = 0;             // 邀请编号
    long long ledger_id = 0;      // 账本编号
    std::string ledger_name;      // 账本名称
    std::string ledger_status;    // 账本状态
    long long inviter_id = 0;     // 邀请人用户编号
    std::string inviter_name;     // 邀请人显示名
    std::string inviter_username; // 邀请人登录名
    long long invitee_id = 0;     // 被邀请人用户编号
    std::string invitee_username; // 被邀请人登录名
    std::string role;             // 邀请加入的角色
    std::string status;           // pending、accepted、declined 或 expired
    std::string created_at;       // 发出时间
    std::string expires_at;       // 失效时间
};

} // namespace ledger
