#pragma once

// 条件为假时记下失败位置和表达式。
#define CHECK(cond) expect((cond), #cond, __LINE__)
