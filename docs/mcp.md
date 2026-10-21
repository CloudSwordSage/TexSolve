# TexSolve MCP Server

## 1. 交付形态

`texsolve-mcp.exe` 是独立的 MCP stdio 服务器。它直接链接 `TexSolve::static`，不加载 `texsolve.dll`，也不通过子进程调用 `texsolve.exe`。MCP 实现位于 `src/mcp/`，只使用公开 C ABI，不进入解析器、求解器或数值后端内部。

构建默认生成该目标。需要关闭时使用：

```powershell
bash -c 'cmake -G Ninja -S . -B build_gcc -DCMAKE_BUILD_TYPE=Release -DTEXSOLVE_BUILD_MCP=OFF'
```

| CMake 目标 | 输出 | 说明 |
|---|---|---|
| `texsolve_mcp_core` | `libtexsolve_mcp_core.a` | 协议、JSON、工具和 Context 管理，不安装 |
| `texsolve_mcp` | `texsolve-mcp.exe` | MCP stdio 服务器，安装到 `bin/` |

GCC/UCRT64 下该目标使用 `-static -static-libgcc -static-libstdc++`，并静态解析 `libintl.a`、`libiconv.a`、`libgfortran.a` 与 `libstdc++.a`。最终 EXE 只依赖 Windows 系统 DLL 和 UCRT API set，不依赖 MSYS2/GCC 运行时 DLL。构建系统通过 `mcp_dependency_check` 测试检查这一点。

## 2. 传输与协议

- 协议版本：完整支持 MCP `2025-11-25`；`initialize` 使用版本表协商，不把版本字符串散落在分发逻辑中。
- `2026-07-28` 无状态协议尚未实现，也未在 `initialize` 中声明；版本表已预留扩展点。
- 传输：stdin/stdout，每条 UTF-8 JSON-RPC 2.0 消息以单个 `\n` 分隔。
- Windows 下 stdin/stdout 设置为二进制模式，避免 CRLF 转换。
- stdout 只包含协议消息；所有诊断和启动错误写入 stderr。
- 每条响应写完后立即 flush；EOF 时销毁全部 Context 并以 0 退出。
- 支持连续请求、Notification、字符串/数字 ID、非法 JSON、未知方法和工具级失败。
- 单条消息上限为 1 MiB；超限行被丢弃并返回 `-32600`，后续请求仍可继续。

协议方法：`initialize`、`notifications/initialized`、`ping`、`tools/list`、`tools/call`、`resources/list`、`resources/read`、`prompts/list`、`prompts/get`。未实现的方法返回 `-32601`。Capabilities 只声明 `tools`、`resources`、`prompts` 三个空对象，不虚报 `listChanged` 或 `subscribe`。

## 3. 工具

所有计算工具接受可选的 `precision`（1 到 1000）、`deadline_ms`（1 到 600000）、`max_iterations`（1 到 1000000）、`symbolic_backend` 和 `context_id`。LaTeX 使用普通 JSON 字符串传输，不包含 `$`、`\(`、`\)` 等文档定界符。

| 工具 | 引擎 operation | 说明 |
|---|---|---|
| `texsolve_evaluate` | `EVALUATE` | 求值，返回精确值与可用近似值 |
| `texsolve_simplify` | `SIMPLIFY` | 化简 |
| `texsolve_expand` | `EXPAND` | 展开 |
| `texsolve_factor` | `FACTOR` | 因式分解 |
| `texsolve_solve` | `SOLVE` | 方程、不等式和关系集；可用 `bindings` 提供数值求根初值 |
| `texsolve_differentiate` | `DIFFERENTIATE` | 导数与偏导 |
| `texsolve_integrate` | `INTEGRATE` | 不定/定/二重积分；支持 `integration_backend` |
| `texsolve_limit` | `LIMIT` | 极限 |
| `texsolve_sum` | `SUM` | 有限求和 |
| `texsolve_product` | `PRODUCT` | 有限乘积 |
| `texsolve_linear_algebra` | `LINEAR_ALGEBRA` | 矩阵、行列式、秩、逆、特征值/特征向量；支持 `linear_algebra_backend` |
| `texsolve_optimize` | `OPTIMIZE` | 一般优化与最小二乘；支持 `optimization_backend`、`optimization_kind`、`bindings` 和 `residuals` |
| `texsolve_ode` | `ODE_IVP` | ODE 初值问题 |
| `texsolve_define` | `DEFINE` | 在持久 Context 中定义变量或函数；必须提供 `context_id` |
| `texsolve_context` | 无 | 创建、列出、描述、重置和销毁 Context |

优化工具要求每个变量通过 `bindings` 给出初值。binding 可以写成字符串，也可以写成带 `value`、`lower`、`upper` 的对象。最小二乘使用 `optimization_kind: "least_squares"` 并至少提供一个 `residuals` 条目。

工具参数在进入 C ABI 前完成类型、范围和未知字段校验。参数缺失、类型错误或超限返回 `isError: true` 的工具结果，并在文本中给出可读原因；非法 JSON、未知方法、未知工具和无效 `params` 使用标准 JSON-RPC 错误对象。

## 4. 结果结构

成功调用同时返回文本和 `structuredContent`，并为每个工具声明 `outputSchema`。结构化字段包括：

- `status`：固定为 `ok`。
- `kind`：稳定结果类型，如 `rational`、`root_set`、`matrix`、`optimum`、`trajectory`。
- `exactLatex`、`approximation`、`backend`。
- `children`：按引擎顺序排列的子节点；根集合、矩阵、优化和轨迹都使用嵌套结构。
- `metadata`：`precision_digits`，以及可用的 `error_estimate`、`iterations`、`converged`、`termination_reason`、`domain`、`steps`。
- `diagnostics`：非致命诊断。
- `truncated`：服务端裁剪子树时为 `true`。

`outputSchema` 使用 JSON Schema 2020-12 和递归 `$defs/node`，与返回的 `structuredContent` 一一对应。工具失败时不返回 `structuredContent`，只返回 `isError: true` 与诊断文本。

## 5. Context 生命周期

- 不带 `context_id` 的调用每次创建独立临时 Context，执行后立即销毁。调用之间不共享任何变量、函数、精度或后端状态。
- `texsolve_context` 的 `create` 可以带自定义 `context_id`（例如 `fx`），省略时返回形如 `ctx-1` 的 ID；重复或非法 ID 返回工具错误。
- ID 必须匹配 `[A-Za-z0-9_-]{1,64}`；不存在或非法 ID 返回工具错误。
- 不同 Context 完全隔离；`reset` 只清空定义并保留配置，`destroy` 释放资源。
- 最多 16 个活动 Context，超过上限返回可读错误。
- 服务器退出时销毁全部 Context，不依赖进程退出清理。
- MCP 连接与数学 Context 生命周期解耦：销毁 Context 不结束会话，结束会话会释放全部 Context。

## 6. Resources 与 Prompts

Resources 是内嵌的静态文档，不读取任意文件：

| URI | 内容 |
|---|---|
| `texsolve://docs/overview` | 服务器能力、传输和协议版本 |
| `texsolve://docs/latex-syntax` | 支持的 LaTeX 子集 |
| `texsolve://docs/operations` | operation 与工具映射、示例 |
| `texsolve://docs/results` | 结果树、metadata 和诊断 |
| `texsolve://docs/contexts` | 无状态与持久 Context |
| `texsolve://docs/limits` | 限额、安全和超时边界 |

Prompts：`texsolve_simplify_expression`、`texsolve_solve_equation`、`texsolve_verify_calculation`。`prompts/get` 校验必填参数并替换模板，返回标准 `user` 文本消息。

## 7. 限制与安全

| 项目 | 限制 |
|---|---|
| 单条 JSON-RPC 消息 | 1 MiB |
| LaTeX 表达式 | 65536 UTF-8 字节 |
| 精度 | 1 到 1000 位 |
| 截止时间 | 1 到 600000 ms |
| 迭代次数 | 1 到 1000000 |
| bindings | 最多 32 个，每个值最多 8192 字节 |
| residuals | 1 到 32 个 |
| 文本结果 | 最多 256 KiB |
| 结构化节点 | 最多 20000 个，深度最多 32 |
| 活动 Context | 最多 16 个 |
| JSON 嵌套 | 最多 64 层；拒绝重复对象键 |
| JSON 对象成员 | 最多 1024 个 |

截止时间是协作式检查：引擎在安全点比较已用时间，不会强制终止线程。无法中断的后端调用可能超过截止时间；服务器不通过强制终止伪装超时。服务器不提供文件读取、Shell 执行、网络访问或动态工具加载。

数值后端（GSL、Boost.Math、SUNDIALS、NLopt、Ceres）使用 double 计算，`metadata.precision_digits` 报告请求精度，但有效数字受 double 约 15 到 17 位限制。ODE 的相对/绝对容差由请求精度推导，优化器使用与精度相关的 `xtol_rel`。优化结果是局部数值最优解，不提供符号精确值；如需精确根，应使用 `texsolve_solve` 对照。

## 8. 客户端配置

通用 stdio 客户端（Claude Desktop、Cursor、Cline 等）使用 `mcpServers` 格式：

```json
{
  "mcpServers": {
    "texsolve": {
      "command": "C:\\Program Files\\TexSolve\\bin\\texsolve-mcp.exe",
      "args": []
    }
  }
}
```

OpenCode 使用 `mcp` 配置：

```json
{
  "$schema": "https://opencode.ai/config.json",
  "mcp": {
    "texsolve": {
      "type": "local",
      "command": ["C:\\Program Files\\TexSolve\\bin\\texsolve-mcp.exe"],
      "enabled": true
    }
  }
}
```

构建树中可直接指向 `build_gcc/texsolve-mcp.exe`。服务器不需要参数或环境变量；可选设置 `TEXSOLVE_LOCALE_DIR` 可让引擎诊断使用安装前缀下的翻译文件。

## 9. 验证

```powershell
bash -c 'ctest --test-dir build_gcc -R mcp --output-on-failure'
```

`mcp_protocol_tests` 覆盖初始化、ping、工具清单与 Schema、数学结果与 C ABI 一致、resources、prompts、连续请求、Context 隔离、Notification、ID 匹配、非法 JSON、未知方法、错误参数、非 ASCII 与 LaTeX 转义、stdout 纯净、交互式响应（不关闭 stdin）和 EOF 退出。`mcp_dependency_check` 使用 `objdump` 检查 EXE 不含 `lib*`、`msys*`、`mingw*` 或 `texsolve*` DLL 依赖。

使用真实客户端验证：

```powershell
npx -y @modelcontextprotocol/inspector --cli "G:\TexSolve\build_gcc\texsolve-mcp.exe" --method tools/list
npx -y @modelcontextprotocol/inspector --cli "G:\TexSolve\build_gcc\texsolve-mcp.exe" --method tools/call --tool-name texsolve_evaluate --tool-arg expression="\frac{1}{3}+\frac{1}{6}"
```

更完整的构建说明见 [build.md](build.md)，C ABI 契约见 [c-api.md](c-api.md)，LaTeX 语法见 [latex-syntax.md](latex-syntax.md)。

## 10. 参考

- MCP 2025-11-25 规范：https://modelcontextprotocol.io/specification/2025-11-25
- MCP 传输（stdio）：https://modelcontextprotocol.io/specification/2025-11-25/basic/transports
- OpenCode MCP 配置：https://opencode.ai/docs/mcp-servers/

