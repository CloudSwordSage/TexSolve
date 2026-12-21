# 缺陷修复历史

本文件记录代码审查中发现并修复的缺陷。条目按主题排列，只读参考。

## 已修复

### 拆分后文件私有辅助函数失去内部链接

- 位置：`src/core/expansion.cpp`、`src/core/bindings.cpp`、`src/cli/console.cpp`、`src/evaluator/symbolic_integral.cpp`、`src/solver/polynomial.cpp`、`src/mcp/json/codec.cpp` 等实现文件及其内部头文件
- 根因：拆分时把原匿名命名空间中的单文件辅助函数直接移入具名模块命名空间，未在内部头声明，导致这些函数获得外部链接并进入对象库符号表；`mcp/json/codec.cpp` 中的 JSON 写入辅助函数存在同类残留。
- 修复方式：仅在单文件使用的函数、类型和别名恢复为匿名命名空间，并将内部头中不再跨翻译单元使用的声明移除；跨文件接口保留内部头声明与单一定义；将 JSON 写入辅助函数、`valid_context_id` 与 `lookup_name` 收回到各自实现文件的匿名命名空间。
- 验证手段：Release 构建、17 项 CTest、4 项安装树消费者测试；覆盖全部项目对象文件的符号审计确认剩余外部符号均为公开 C ABI、内部头声明的跨文件接口、类成员或编译器生成的特殊成员。
- 原始严重程度：Important
