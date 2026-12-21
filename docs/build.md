# TexSolve 构建与安装

## 1. 环境要求

- Windows x64
- MSYS2 UCRT64（GCC、C++20、Ninja、CMake >= 3.25）
- UCRT64 的 GetText / libintl
- 所有 GCC 构建、测试、格式化和静态分析命令通过 MSYS2 UCRT64 的 `bash -c '...'` 执行

第三方依赖只从仓库 `third_party/` 读取，CMake 不下载任何依赖。首次准备依赖时执行：

```bash
./scripts/fetch_all.sh
./scripts/windows_build.sh
```

依赖的构建脚本与版本信息见 `scripts/build_librarys/` 和 `third_party.info.md`。

## 2. 目录结构

```text
include/
  common/            公共发布头（仅 texsolve.h），安装到 include/texsolve/
  texsolve/          内部头文件（不安装）
src/                 按模块子目录组织的实现文件（core、parser、evaluator、solver、mcp、cli、i18n）
tests/               CTest 测试与安装树消费者测试
cmake/               依赖导入与 CMake package 配置
docs/                需求、设计、构建、测试与接口文档
po/                  GetText 翻译源文件
scripts/             第三方依赖获取与构建脚本
third_party/         离线第三方依赖产物（不提交）
```

内部源代码引用项目头文件时使用完整路径，例如 `#include "texsolve/core/ast.hpp"` 和
`#include "common/texsolve.h"`。安装后的消费者使用 `#include <texsolve/texsolve.h>`。

## 3. 使用 Preset 构建

`CMakePresets.json` 提供 `gcc-debug` 和 `gcc-release` 两个 Preset，分别使用
`build/gcc-debug` 与 `build/gcc-release` 作为独立构建目录，并启用
`CMAKE_EXPORT_COMPILE_COMMANDS`。

```bash
cmake --preset gcc-release
cmake --build --preset gcc-release --parallel "$(nproc)"
ctest --preset gcc-release
```

Debug 构建：

```bash
cmake --preset gcc-debug
cmake --build --preset gcc-debug --parallel "$(nproc)"
ctest --preset gcc-debug
```

也可以继续使用自定义构建目录，例如 `build_gcc`：

```bash
cmake -G Ninja -S . -B build_gcc -DCMAKE_BUILD_TYPE=Release
cmake --build build_gcc --parallel "$(nproc)"
ctest --test-dir build_gcc --output-on-failure
```

## 4. 构建选项

| 选项 | 默认值 | 说明 |
|---|---:|---|
| `TEXSOLVE_BUILD_TESTS` | 顶层项目为 `ON` | 构建并注册 CTest 测试 |
| `TEXSOLVE_BUILD_CLI` | `ON` | 构建动态链接 `texsolve.dll` 的 `texsolve.exe` |
| `TEXSOLVE_BUILD_MCP` | `ON` | 构建静态链接的 `texsolve-mcp.exe` |
| `TEXSOLVE_ENABLE_INSTALL` | `ON` | 生成安装规则与 CMake package |

关闭 MCP 的示例：

```bash
cmake --preset gcc-release -DTEXSOLVE_BUILD_MCP=OFF
```

## 5. 安装与消费者验证

```bash
cmake --install build/gcc-release --prefix build/gcc-release/install
```

安装布局：

- `bin/`：`texsolve.exe`、`texsolve-mcp.exe`、`texsolve.dll` 及 UCRT64 运行时 DLL
- `lib/`：`libtexsolve_static.a`、`libtexsolve.dll.a` 与第三方归档
- `include/texsolve/texsolve.h`：唯一公开头文件
- `lib/cmake/TexSolve/`：`TexSolveConfig.cmake`、版本文件和导出目标
- `share/locale/`：翻译文件

验证安装树外的共享库与静态库消费者：

```bash
cmake -G Ninja -S tests/consumer -B build_consumer \
  -DCMAKE_PREFIX_PATH="$PWD/build/gcc-release/install"
cmake --build build_consumer
ctest --test-dir build_consumer --output-on-failure
```

## 6. 格式化与静态分析

项目根目录的 `.clang-format` 是唯一格式配置。修改 C/C++ 文件后通过 MSYS2 UCRT64 的
`clang-format` 格式化受影响文件，再提交：

```bash
clang-format -i src/core/result.cpp include/common/texsolve.h
```

`.clangd` 使用 `build/gcc-release/compile_commands.json`，以 `clang++` 和 C++20
解析源码，并显式列出 UCRT64 与 GCC 系统头路径，不依赖 `INCLUDE`、`CPATH` 等环境变量。
修改工具链版本后同步更新 `.clangd` 中的系统头路径。

## 7. 验证清单

```bash
cmake --preset gcc-release
cmake --build --preset gcc-release --parallel "$(nproc)"
ctest --preset gcc-release
cmake --install build/gcc-release --prefix build/gcc-release/install
```

`ctest` 覆盖解析、核心计算、微积分、线性代数、方程、优化、ODE、资源限制、C ABI、
CLI/REPL、MCP 协议与依赖检查以及文档追踪。完整测试说明见 [testing.md](testing.md)。
