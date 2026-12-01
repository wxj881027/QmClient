---
name: qmclient-verification-gate
description: QmClient 代码交付或选择测试、Google Benchmark、构建与 gate 时使用；按风险复用证据，区分功能、性能和场景验证，并约束共享构建目录串行执行。
---
# QmClient 验证

测试或 benchmark 书写先按根 `AGENTS.md` 的路由读取对应目录 `AGENTS.md`；benchmark 设计与运行必须读取 [性能参考](references/performance.md)。quick/default/full 的测试库存检查扫描当前完整仓库，阻断混合声明、未注册文件、缺失源码与重复 ID；这项检查不执行测试或 benchmark，也不判断语义覆盖。

选能覆盖本轮风险的最小检查集合。测试通过后继续交付；只有新改动、失败或未解决问题才扩大或重复验证。

## 检查范围

| 改动                                       | 验证                                                                                                                                    |
| ------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------- |
| 纯文档、skills、规则                       | 核对内容、引用、状态和命令；不跑代码 gate（免跑会话启动时的冗余状态检查，直接核对目标文件）                                             |
| 局部低风险代码                             | 相关行为测试或已有过滤测试，必要的目标构建，以及 quick gate                                                                             |
| 共享接口、生命周期、线程、格式或跨模块行为 | 相关回归与对应语言全量入口；涉及消费者一并验证                                                                                          |
| 翻译或生成链                               | 按`qmclient-i18n-workflow` 选择生成与验证；脚本逻辑变化补相关测试                                                                     |
| 性能敏感路径、性能回退或优化               | 相关行为测试和目标构建，加 Google Benchmark 过滤 case 与可比基线；涉及帧、GPU、I/O 时补对应场景，见[性能参考](references/performance.md) |
| 性能采集、日志解析或报表代码               | 按[性能参考](references/performance.md) 验证实际改变的 C++/TypeScript 协作和统计行为                                                     |
| 代码提交前                                 | 优先跑改动涉及语言的对应全量测试 + quick gate（跨语言或改公共构建链时跑 default gate）                                                  |
| 准发布或明确综合验证                       | full gate；CI 等价构建任务才选 build 模式                                                                                               |

可复现 bug 优先写能揭示回归的失败测试；不用源码字符串或实现镜像代替行为测试。无适用单测的视觉小改用目标构建与实际场景验证。

## Gate 与证据复用

在仓库根运行，Windows 用 `py -3` 或 `python`，Linux/macOS 用 `python3`：

```text
python qmclient_scripts/gate/check_gate.py --mode quick
python qmclient_scripts/gate/check_gate.py --mode default
python qmclient_scripts/gate/check_gate.py --mode full
```

- quick 做源码卫生检查，不构建、不跑真实测试。
- default 包含 quick 层检查、适用的 Python 脚本测试及 C++、Rust 全量测试；full 在其上增加重检查。具体启用项和按范围判断以 gate 报告为准。
- gate 当前不运行 Google Benchmark；`quick/default/full` 通过不能称性能通过。端到端/进程冒烟也只在对应入口实际执行后报告。
- 选一次能覆盖需求的入口；计划跑 default 时不先单独重跑 quick 和两套全量测试。
- 同一代码状态、环境和范围下已有成功证据可复用。检查之后有相关改动才重跑受影响部分；不靠重复运行证明认真。
- 必要检查失败时查明原因；不要削弱测试、刷 allowlist 或隐藏失败来放行；确认测试本身错误或需求已变化时，可以修正并说明依据。
- 过滤测试作为低风险局部修改的验收证据时，汇报中写明过滤套件名与通过数（如 `qm-practice-predict-tests 通过 31/31 项`），不写免责声明。

## 构建与测试入口

Windows 使用封装入口，避免依赖会话已加载 MSVC 环境。示例使用无配置时的单个重构建默认值 -j 8；有匹配机器配置时按其中的并行数和总预算调整，配置读取与预算校验遵循 [.agents/README.md](../../README.md)。每个工作区复用自己的默认构建目录。Windows 命令按当前 Harness 的默认 shell 调整路径：PowerShell/cmd 用 `.\qmclient_scripts\...`，Git Bash 用 `./qmclient_scripts/...`：

```text
.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_cxx_tests -j 8
.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_rust_tests -j 8
```

```text
./qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
./qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_cxx_tests -j 8
./qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_rust_tests -j 8
```

Git Bash 也可用 `cmd //c ".\qmclient_scripts\cmake-windows.cmd ..."` 保留 `cmd.exe` 语义。

Linux/macOS 使用 `cmake --build cmake-build-fast --target <目标> -j 8`。首次配置与 WSL 目录选择见 [build-platforms.md](references/build-platforms.md)。已有 build 目录只在需要时重新配置。

同一 build 目录的 `game-client`、`testrunner`、`run_cxx_tests`、`run_rust_tests`、`qm-benchmarks`、`run_cxx_benchmarks`、`package_default` 及会调用它们的 gate 必须串行；并行需独立 build 目录。Windows 封装入口会按构建目录获取系统文件锁；遇到占用时自动等待，最长 10 分钟后报告失败。不要绕过封装直接调用 CMake/Ninja。

过滤测试先确保 `testrunner` 已针对当前源码构建，再从 build 目录运行：PowerShell/cmd 用 `.\testrunner.exe --gtest_filter=<suite.test>`，Git Bash 用 `./testrunner.exe --gtest_filter=<suite.test>`，Linux/macOS 用 `./testrunner --gtest_filter=<suite.test>`。测试临时产物使用 build 下 `tmp/tests/`；源码合同测试不能依赖当前工作目录查找源码。

## 视觉与证据

普通进程烟测使用窗口化（`gfx_fullscreen 0`）后台最小化启动；前台交互、截图或渲染检查不能用最小化结果替代。交付时写明实际执行的验证、结果和未覆盖场景；启动命令使用当前工作区实际构建目录的路径。
