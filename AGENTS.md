
# AGENTS.md

QmClient（栖梦客户端）基于 DDNet / TaterClient，主要使用 C++，辅以 Rust、Python；使用 CMake 构建，依赖 `ddnet-libs/` 子模块（预编译优先）。

## 全局边界

- **并发改动保护**：遇到非本次任务产生的文件改动，视为用户或其他 Agent 的进行中工作，保持原样且不纳入本次提交。
- **Shell 跟随 Harness**：使用当前会话的默认 shell，不要无理由覆盖（本 Codex 环境默认 PowerShell/pwsh；Claude Code 等若默认 Git Bash，则按其默认）。Windows 命令按目标 shell 写成等价形式，不要把 `bash` 或 `powershell` 硬编码进通用规则。
- **范围与上游隔离**：紧扣当前任务并遵循附近 DDNet 模式；引擎核心、协议、snapshot/输入/时序、物理/碰撞/预测、地图/回放、rank 可达性、demo/skin/配置/存档格式、服务端玩法、地图编辑器、第三方库、根 `CMakeLists.txt` 及 Release CI 仅在明确授权时修改。
- **目录与编码约定**：
  - QmClient 功能落在 `src/game/client/components/qmclient/`、`src/game/client/QmUi/`、Qm 配置头与 `qmclient_scripts/`；根 `scripts/` 保持为 DDNet 上游同步区。
  - 配置前缀用 `qm_` / `Qm`；代码注释用中文；UTF-8 编码并保留原 BOM、换行与缩进；文档路径统一用 `/`。
  - 临时产物、日志与一次性脚本统一放 `tmp/`（由人工清理）；`qmclient_scripts/` 仅放可复用项目脚本。
- **配置与平台默认策略**：
  - 未发布前不做 `cl_config_version` 配置迁移，删改配置或枚举时直接更新默认值与范围。
  - 移动端（`CONF_PLATFORM_ANDROID` / `CONF_PLATFORM_IOS` / `CONF_PLATFORM_HARMONYOS`）是完整客户端，默认按普通客户端运行；观战端仅由 `qm_mobile_spectator_mode` 运行期开关启用，不再按纯观战端裁剪共享功能。涉及共享菜单、设置、输入与客户端逻辑的改动需把移动端纳入影响评估与验收。移动端 FFmpeg/视频录制可保持关闭，关闭时不得列出无法解码或播放的背景资源。

## 构建与运行入口

- Windows 构建统一调用 `.\qmclient_scripts\cmake-windows.cmd`（自动加载 VS/MSVC 环境并修复 Ninja 依赖前缀）。
- PowerShell 中运行：`cmd /c ".\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8"`。
- `cmd.exe` 中直接运行：`.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8`。
- 首次配置：`cmd /c ".\qmclient_scripts\cmake-windows.cmd -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF"`；测试目标 `run_cxx_tests`、`run_rust_tests`。
- 同一目录下的构建、测试、benchmark、打包与 gate 串行运行；本地偏好仅读取 `.agents/machine.local.json`。
- **命令输出精简（agent 上下文友好）**：构建、测试与 gate 的完整输出先落盘到 `tmp/<名称>.log`，再用摘要进入对话，不得把原始日志整段贴回上下文。gate 的 runner 对控制台与返回值统一截断（默认 12000 字符），超限原文落 `tmp/gate-output/`，摘要里保留 `完整输出已保存至: <路径>` 指针，需要细节时按路径回读原文。手动构建/测试日志用 `python qmclient_scripts/build_summary.py --log tmp/<log>` 生成摘要（错误/警告原行、例行进度折叠、末尾原文指针）。不要用 `tail` 猜测通过与否：报错可能不在最后几行。细则见 `qmclient_scripts/scripts_overview.md` 的输出精简口径与 verification skill。

### 迭代验证流程（默认按此执行）

每个任务都必须完成最终验证；迭代期允许缩小测试范围来提速，最终 gate 只在任务完成后提交前才需要跑。

1. **开发迭代（每个改动批次）**：只构建受影响的目标，先跑聚焦测试。
   - 逻辑/搜索/设置索引：`--target testrunner`，再按套件过滤，例如
     `.\cmake-build-fast\testrunner.exe --gtest_filter=QmCatalogSearch.*:QmSearchHeader.*:QmGlobalSearch.*:QmSearchAnswers.*:QmBindOverview.*`。
   - 弹层/卡片生命周期：`--target qm-ui-popup-tests` 或 `--target qm-prediction-tests`，再按套件过滤。
   - 迭代期不反复构建 `game-client`，也不反复执行 `run_cxx_tests`；这两项留给最终验证。
2. **头文件批处理**：`UiTokens.h`、`menus.h`、`bind_overview.h` 及共享 QmUi 头会触发数百个对象重编。同类头文件改动尽量合并到一批，改完再构建一次。
3. **交付前最终验证（每个任务至少一次）**：
   - `--target game-client`；
   - `--target run_cxx_tests`；
   - 涉及 Rust 时 `--target run_rust_tests`；
   - `python qmclient_scripts/gate/check_gate.py --mode quick`；发布风险改动使用 `--mode default`；
   - `git diff --check` 与格式检查。
4. **测试拆分原则**：优先新增/使用按领域拆分的测试可执行文件，避免为了一个搜索/设置用例重链 15k 用例的 `testrunner`；`run_cxx_tests` 会运行全部测试二进制，其中约 1k 个弹层测试每个约 190ms，不适合迭代期反复执行。

## 上游同步工作流（仅在同步/调研/吸收上游时生效）

本工作流只对上游同步、上游 PR/提交调研与吸收任务生效，不约束普通客户端功能开发。

1. 先读 `docs/架构/上游同步与基线跟踪.md`、其中指向的活跃决策表/台账以及相关合并/吸收记录，再核对当前源码与行为；`git rev-list` 缺失数量或上游提交标题不是未吸收证据，禁止仅凭 git ancestry 重复摘取已存在、等价或已回退的实现。
2. 开始前刷新并记录上游基线（上游 SHA、日期、本地 HEAD、merge-base）；任务结束或完成一批吸收后更新该文档的基线快照、已吸收/等价实现摘要及日期。
3. 只做客户端可独立验证的改动，不要求服务端配合，不改协议/快照/兼容边界；每项结论给出源码证据与验证方式，并按 `docs/AGENTS.md` 与相关测试规范落盘。

## 按需读取路由（先读再动手）

执行具体任务前，仅加载命中的子规范或 skill，不递归加载无关文件：

| 触发场景 / 涉及目录                              | 必读入口                                                            |
| ------------------------------------------------ | ------------------------------------------------------------------- |
| UI、布局、动画、配色或 `src/game/client/QmUi/` | `src/game/client/QmUi/AGENTS.md`                                  |
| 新增或修改测试、fixture、benchmark               | `src/test/AGENTS.md`（性能另读 `src/test/benchmark/AGENTS.md`） |
| C++ 实现、调试、模块化与重构                     | `.agents/skills/qmclient-cpp-conventions/SKILL.md`                |
| 烟测、窗口策略、视觉验收、Benchmark 与 gate      | `.agents/skills/qmclient-verification-gate/SKILL.md`              |
| 代码审查、深度质量审计、发布风险审查             | `.agents/skills/qmclient-code-review/SKILL.md`                    |
| `Localize` 文案、翻译链与术语同步              | `.agents/skills/qmclient-i18n-workflow/SKILL.md`                  |
| 提交、PR、版本号与发布通道                       | `.agents/skills/qmclient-git-commit/SKILL.md`                     |
| 运行时帧率、卡顿、Vulkan 抓帧诊断               | `.agents/skills/qmclient-runtime-diagnostics/SKILL.md`            |
| 新建、更新或归档文档 / HTML 汇报                 | `docs/AGENTS.md`                                                  |
| 上游同步、调研或吸收上游提交/PR                  | `docs/架构/上游同步与基线跟踪.md` + 其中列出的决策表/台账；仅此类任务按下方“上游同步工作流”执行 |
|维护规则或调用项目脚本|`.agents/README.md` / `qmclient_scripts/scripts_overview.md`|
|派发/并行处理 PR 任务、Orca 临时 worktree 编排|`.agents/skills/qmclient-pr-workflow/SKILL.md`|

## 自动化规则与执行

|规则|执行方式|
|---|---|
|合并进 `master` 的远程分支自动删除|GitHub 已开启 `delete_branch_on_merge`；`.github/workflows/cleanup-merged-branches.yml` 在 `master` push 后调用 `qmclient_scripts/cleanup_merged_branches.py` 清理已并入分支，跳过目标/受保护分支、`serverlist-snapshot` 和仍有打开 PR 的分支|
|本地 fetch 自动清理已删除的远端跟踪引用|当前工作区已配置 `git config --local fetch.prune true`；新 clone 执行同一命令|
|远程分支删除状态以远端查询为准|`cleanup_merged_branches.py` 删除失败时重新查询分支是否存在；`git push --delete` 报错只说明本次请求失败，需用 `git ls-remote --heads` 核实后再陈述远端状态|
