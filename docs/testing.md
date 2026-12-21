# TexSolve 测试与验收规范

## 1. 测试原则

使用 CTest 统一调度，C++ 测试使用仓库已有 Boost.Test，不新增框架。测试必须确定性、离线运行，并从公开行为验证需求。浮点结果使用与请求精度相符的绝对/相对容差；不得对后端私有字符串做断言。

## 2. 测试层次

| 套件 | 主要内容 | 对应需求 |
|---|---|---|
| `parser_tests` | 每条白名单规则的合法/非法黄金用例、AST 源区间、UTF-8 | REQ-001 |
| `core_tests` | 精确数、复数、代入、定义、渲染 | REQ-002、REQ-003、REQ-010 |
| `calculus_tests` | 导数、积分、极限、有限 fold | REQ-004 |
| `linear_tests` | 矩阵运算、维数错误、谱结果 | REQ-005 |
| `equation_tests` | 多项式全部根、解析/数值方程、初值检查 | REQ-006 |
| `optimization_tests` | GENERAL/LEAST_SQUARES/AUTO 分派、Ceres/NLopt 能力、约束、未收敛 | REQ-007、REQ-009 |
| `ode_tests` | 一阶/高阶/系统 IVP、缺初值、DAE 拒绝 | REQ-008 |
| `abi_tests` | 结构大小、版本、空指针、生命周期、异常屏障 | REQ-010、REQ-012 |
| `cli_tests` | 参数/stdin/文件/REPL、帮助/版本、长短选项、退出码、`--debug`/`-d` stderr | REQ-011 |
| `mcp_protocol_tests` | MCP 初始化与版本协商、工具与 JSON Schema、resources、prompts、Context 隔离、连续请求、stdio 帧、错误与 EOF | REQ-010、REQ-011 |
| `mcp_dependency_check` | MCP EXE 的动态库依赖检查 | REQ-012、REQ-014 |
| `mcp_export_check` | 静态 MCP EXE 不得导出 TexSolve C ABI 符号 | REQ-012、REQ-014 |
| `repl_line_editor_tests` | 行编辑器历史导航、编辑状态与代理对处理 | REQ-011 |
| `limit_tests` | 输入、深度、节点、迭代、截止和精度上限 | REQ-013 |
| `build_consumers` | 安装树静态与动态消费者及 i18n 检查 | REQ-012、REQ-014 |

## 3. 关键场景

- 精确优先：`\frac{1}{3}+\frac{1}{6}` 返回 `\frac{1}{2}`，不返回 `0.5` 作为唯一结果。
- 根式幂：`(\sqrt{2})^2` 返回 `2`，`12(\sqrt{2})^2-8` 返回 `16`；不得把外层指数并成根指数。
- 指数积分：`\int e^x\,dx` 返回 `e^{x}`，`\int e^{2x}\,dx` 返回 `\frac{e^{2x}}{2}`；定积分使用同一原函数。
- 数值精度：请求 20 位时 ODE、优化和线代 metadata 报告 `precision_digits=20`，ODE 容差按精度收紧；数值后端仍受 double 有效位限制。
- 复数：`\sqrt{-1}` 在复数域返回 `i`；根集合顺序稳定。
- 事务定义：已有 `x:=1` 后提交非法 `f(x,x):=x`，context 仍只包含 `x`。
- 解析失败：未知命令和不完整分数返回精确字节区间，AST 不可用。
- 后端覆盖：显式 Ceres 处理一般不等式约束返回 `BACKEND_UNSUPPORTED`，不得转 NLopt。
- 方程：`x^4-1=0` 返回四个根；数值超越方程无初值返回 `INVALID_ARGUMENT`。
- ODE：`\frac{dy}{dt}=y,\;y(0)=1,\;t\in[0,1]` 的终点接近 `e`；缺区间和 DAE 均拒绝。
- 输出通道：成功结果只在 stdout；`--debug`/`-d` AST 和诊断只在 stderr。
- 生命周期：销毁 context 后 result 的所有 view 仍可读；销毁 result 后不再访问。
- 并发：多个 context 并行重复计算结果一致；不测试同一 context 并发，因为契约禁止。
- MCP 传输：stdout 的每一行都是合法 JSON-RPC 消息；客户端保持 stdin 打开时，服务器仍必须及时返回响应；关闭 stdin 后以 0 退出。
- MCP 隔离：同一 ID 的定义在一个 Context 可见、在另一个 Context 和无状态调用中不可见；`reset` 后定义消失；超过 16 个 Context 返回工具错误。
- MCP 自定义 Context：`create` 可指定 `fx` 等 ID 并立即复用，重复或非法 ID 返回工具错误。
- MCP 静态链接：`texsolve-mcp.exe` 不得依赖 `lib*`、`msys*`、`mingw*` 或 `texsolve*` DLL，只允许 Windows 系统 DLL 和 UCRT API set。

## 4. 后端一致性

每组可替换后端维护一个共同能力数据集：

- SymEngine/GiNaC：基本化简、求导、可解析多项式。
- Eigen/Armadillo：实/复矩阵四则、逆、秩和特征值。
- GSL/Boost.Math：平滑有限定积分及误差范围。
- Ceres/NLopt：共同的无约束最小二乘问题。

共同数据集比较数学等价或数值容差，不比较表达式字符串。只属于单一后端的能力测试预期另一后端返回 `BACKEND_UNSUPPORTED`。

## 5. C ABI 与 CLI 验收

ABI 测试使用 C 编译单元包含公开头，另用 C++ 编译单元验证 `extern "C"`。必须覆盖较小 `struct_size`、较大结构尾部、旧/新 binding 大小与不同 `binding_stride`、binding/residual 数组乘法溢出、residual 空/非空指针与逐项 UTF-8、聚合输入字节预算、错误 ABI 版本、固定枚举数值、diagnostic 最小尺寸、含 NUL 的 view、空 output 和重复销毁约束。结果测试必须分别遍历数学 child 和 metadata accessor，按名称读取根重数/搜索种类、线代精度、优化终止信息及 ODE 步数/终止原因，并验证 context snapshot 的 variables/functions/config schema。重复销毁非空悬空指针不受支持；销毁 NULL 必须安全。

CLI 退出码固定为：0 成功、2 用法/参数、3 解析或语义、4 不支持/无解析解、5 后端未收敛、6 资源/截止、70 内部错误。`--help/-h` 与 `--version/-v` 返回 0；`--precision/-p` 和 `--max-iterations/-m` 必须覆盖有效值、零值、硬上限与缺失值，`--backend/-b` 必须覆盖四类后端、非法名称和缺失参数。文件与 stdin 冲突时返回 2。无输入源且 stdin 为终端时进入 REPL；`--repl/-r` 显式进入 REPL；管道空输入返回 2，不进入 REPL。REPL 的 `:help` 与 `:h` 输出同一命令摘要，`:help backend` 与 `:h backend` 输出完整后端清单，并验证 `:max-iterations` 会更新共享迭代预算。行编辑测试必须覆盖 `Ctrl+C` 取消、手工输入时忽略历史箭头、历史双向浏览，以及左右/Home/End/Delete/Backspace 编辑。

MCP 测试必须在协议层验证：`initialize` 协商 `2025-11-25` 且 capabilities 不虚报 `listChanged`/`subscribe`；`ping`、`tools/list`、`tools/call`、`resources/list`、`resources/read`、`prompts/list`、`prompts/get` 的成功与错误路径；工具结果与同一输入的 C ABI 结果一致；Notification 不产生响应；字符串、数字和大整数 ID 精确回显；非法 JSON、未知方法、未知工具、错误参数和数学失败分别映射到 JSON-RPC 错误或 `isError: true`。测试必须包含非 ASCII 参数、LaTeX 反斜杠转义、较长表达式，以及不关闭 stdin 的交互式响应。

## 6. 资源与性能

每项默认限额以及 [c-api.md](c-api.md) 的每项硬上限都必须有“等于边界成功”和“超过边界返回固定 status/code”用例。截止测试使用可控测试后端或阶段检查点，避免依赖机器速度；真实后端另做非阻塞集成测试。

性能基准在 Release、单线程、同一预热 context 上运行：准备一条不超过 1 KiB、含分数/幂/三角函数和变量代入的标量表达式，预热 5 次，再测 100 次。记录 p50/p95，验收 p95 ≤ 50 ms。优化和 ODE 不设固定求解时间，只验证默认 5 秒预算被传递并产生正确终止状态。

## 7. 文档追踪门禁

合并前执行一个只读检查，提取 [requirements.md](requirements.md) 中所有 `REQ-NNN`，并确认：

1. 每个编号出现在 [design.md](design.md) 的组件映射中；
2. 每个编号出现在 [tasks.md](tasks.md) 至少一个任务中；
3. 每个编号出现在本文至少一个测试套件或场景中；
4. 所有文档的相对链接目标存在；
5. 文档不包含任何未决占位符。

## 8. 完成命令

```powershell
bash -c 'cmake --preset gcc-release'
bash -c 'cmake --build --preset gcc-release --parallel "$(nproc)"'
bash -c 'ctest --preset gcc-release'
bash -c 'cmake --install build/gcc-release --prefix build/gcc-release/install'
```
