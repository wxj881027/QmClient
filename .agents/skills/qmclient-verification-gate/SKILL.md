---
name: qmclient-verification-gate
description: QmClient 代码交付或选择测试、Google Benchmark、构建与 gate 时使用；按风险复用证据，区分功能、性能和场景验证，并约束共享构建目录串行执行。
---
# QmClient 验证

测试或 benchmark 书写先按根 `AGENTS.md` 的路由读取对应目录 `AGENTS.md`；benchmark 设计与运行必须读取 [性能参考](references/performance.md)。quick/default/full 的测试库存检查扫描当前完整仓库，阻断混合声明、未注册文件、缺失源码与重复 ID；这项检查不执行测试或 benchmark，也不判断语义覆盖。

测试按单元、集成、端到端、冒烟、静态合同分层；端到端与冒烟脚本放 `qmclient_scripts/integration/`，根 `scripts/` 保持 DDNet 上游同步区。新增或修改任何层级的测试前先读 `src/test/AGENTS.md` 的「测试规则」。

选能覆盖本轮风险的最小检查集合。测试通过后继续交付；只有新改动、失败或未解决问题才扩大或重复验证。

## 检查范围

| 改动                                       | 验证                                                                                                                                    |
| ------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------- |
| 纯文档、skills、规则                       | 核对内容、引用、状态和命令；不跑代码 gate（免跑会话启动时的冗余状态检查，直接核对目标文件）                                             |
| 局部低风险代码                             | 相关行为测试或已有过滤测试，必要的目标构建，以及 `quick` 自查                                                                         |
| 共享接口、生命周期、线程、格式或跨模块行为 | 相关回归与对应语言全量入口；涉及消费者一并验证                                                                                          |
| 翻译或生成链                               | 按`qmclient-i18n-workflow` 选择生成与验证；脚本逻辑变化补相关测试                                                                     |
| 性能敏感路径、性能回退或优化               | 相关行为测试和目标构建，加 Google Benchmark 过滤 case 与可比基线；涉及帧、GPU、I/O 时补对应场景，见[性能参考](references/performance.md) |
| 性能采集、日志解析或报表代码               | 按[性能参考](references/performance.md) 验证实际改变的 C++/TypeScript 协作和统计行为                                                     |
| 代码提交前 / PR                            | 本地目标构建 + `default` gate（内含 C++/Rust 全量测试）；跨语言或改公共构建链时按 `default`/`full` 选择                           |
| 准发布或明确综合验证                       | full gate；CI 等价构建任务才选 build 模式                                                                                               |

修复可复现行为时默认先写能揭示回归的失败测试；小改动按实际价值补测试，不用源码字符串或实现镜像代替行为测试。无适用单测的视觉小改用目标构建与实际场景验证。

UI 布局、动画和交互改动补行为模拟测试：外部点击关闭、动画中途打断、极端分辨率无越界、快速连点无残留。静态合同只用于缺少稳定运行时观察点的构建或架构边界。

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
- PR 交付或影响范围较大时至少跑 `default`；`quick` 只用于开发期快速自查，不能替代全量测试。
- 测试数量、测试通过、代码覆盖率是不同证据；没有 line/function/branch 报告时不称覆盖率，构建成功也不等于运行时、端到端、视觉或跨平台行为通过。
- PR 开完后不主动轮询 CI；CI 状态和日志只在用户明确要求时查看。
- 选一次能覆盖需求的入口；计划跑 default 时不先单独重跑 quick 和两套全量测试。
- 同一代码状态、环境和范围下已有成功证据可复用。检查之后有相关改动才重跑受影响部分；不靠重复运行证明认真。
- 必要检查失败时查明原因；不要削弱测试、刷 allowlist 或隐藏失败来放行；确认测试本身错误或需求已变化时，可以修正并说明依据。
- 过滤测试作为低风险局部修改的验收证据时，汇报中写明过滤套件名与通过数（如 `qm-practice-predict-tests 通过 31/31 项`），不写免责声明。

## 构建与测试入口

Windows 使用封装入口，避免依赖会话已加载 MSVC 环境。示例使用无配置时的单个重构建默认值 -j 8；有匹配机器配置时按其中的并行数和总预算调整，配置读取与预算校验遵循 [.agents/README.md](../../README.md)。每个工作区复用自己的默认构建目录。Windows 命令按当前 Harness 的默认 shell 调整路径：PowerShell/cmd 用 `cmd /c .\qmclient_scripts\...`，Git Bash 用 `cmd //c ".\qmclient_scripts\..."` 或 `./qmclient_scripts/...`：

```text
cmd /c .\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
cmd /c .\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_cxx_tests -j 8
cmd /c .\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_rust_tests -j 8
```

```text
cmd //c ".\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8"
cmd //c ".\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_cxx_tests -j 8"
cmd //c ".\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_rust_tests -j 8"
```

Git Bash 也可直接运行 `./qmclient_scripts/cmake-windows.cmd ...`。

Linux/macOS 使用 `cmake --build cmake-build-fast --target <目标> -j 8`。首次配置与 WSL 目录选择见 [build-platforms.md](references/build-platforms.md)。已有 build 目录只在需要时重新配置。

同一 build 目录的 `game-client`、`testrunner`、`run_cxx_tests`、`run_rust_tests`、`qm-benchmarks`、`run_cxx_benchmarks`、`package_default` 及会调用它们的 gate 必须串行；并行需独立 build 目录。Windows 封装入口会按构建目录获取系统文件锁；遇到占用时自动等待，最长 10 分钟后报告失败。不要绕过封装直接调用 CMake/Ninja。

过滤测试先确保 `testrunner` 已针对当前源码构建，再从 build 目录运行：PowerShell/cmd 用 `.\testrunner.exe --gtest_filter=<suite.test>`，Git Bash 用 `./testrunner.exe --gtest_filter=<suite.test>`，Linux/macOS 用 `./testrunner --gtest_filter=<suite.test>`。测试临时产物使用 build 下 `tmp/tests/`；源码合同测试不能依赖当前工作目录查找源码。

构建、测试与 gate 的输出处理（agent 上下文友好，违反会显著污染会话）：

- 完整输出先落盘（建议 `tmp/<名称>.log`），再生成摘要进对话；需要细节时按摘要给出的路径回读原文，不把原始日志整段贴回上下文。gate 的 runner 已内置：控制台与返回值统一截断（默认 12000 字符，`QM_GATE_OUTPUT_LIMIT` 可覆盖），超限原文写入 `tmp/gate-output/`，汇总清单里保留 `完整输出已保存至: <路径>` 指针行。
- 手动构建/测试用 `python qmclient_scripts/build_summary.py --log tmp/<log>` 出摘要（错误/警告原行、例行进度折叠、末尾带原文路径）；CTest 的 `Testing/Temporary/LastTest.log` 同样适用。
- 不要用 `tail -n` 判断构建或测试是否通过——报错行经常不在输出末尾，会误判。用退出码 + 摘要里的错误行判定。

## 视觉与证据

常规烟测与截图使用窗口化（`gfx_fullscreen 0`）；纯启动烟测尽量后台最小化，性能烟测使用窗口化全屏保证全分辨率（如 4K）。前台交互、截图或渲染检查不能用最小化结果替代。仅操作当前工作区开发目录下由本次脚本启动的实例；脚本使用初始默认 cfg（跳过 Welcome，名字 `Nameless Tee`，国家 `CHN`），清理前核对进程归属。可自动化截图时直接附截图；交互或最终视觉交人工验收并等待反馈。交付时写明实际执行的验证、结果和未覆盖场景；人工验证命令使用实际工作区与构建目录的 PowerShell 路径。
