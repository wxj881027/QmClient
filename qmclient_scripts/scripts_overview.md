> 请抬头享受阳光｜日子很好 我很我---------致咩子
# scripts_overview

这个文档统一说明 `qmclient_scripts/` 的脚本分层、推荐入口，以及 `check_gate.py` 相关工作流语义。

目标：

- 给 agent 一个单一脚本说明入口
- 不再把“脚本总览”和“gate 工作流说明”拆成两份重复文档

进程冒烟入口通过 `integration/process_build.py` 统一准备 Windows 隔离构建；传入普通构建目录会复用匹配测试缓存或创建独立 `-process-tests` 缓存，并增量构建当前源码。详细规则见 [进程级测试](integration/README.md)。

## 脚本分层

### `scripts/` 与 `qmclient_scripts/` 边界

根目录 `scripts/` 视为 DDNet 上游同步目录。QmClient 自有逻辑、gate 入口、生成脚本和检查脚本都放在 `qmclient_scripts/`，不要在 gate 或 GitHub workflow 中直接调用 QmClient 修改过的 `scripts/` 文件。

需要复用上游脚本时，先把脚本复制到 `qmclient_scripts/`，在复制件上做 QmClient 适配；不要让 `qmclient_scripts/` 里的脚本反向依赖根目录 `scripts/` 的 QmClient 特化行为。允许引用明确保持上游原样的通用辅助文件，例如 `scripts/compile_libs/_build_common.sh`。Android 平台构建入口使用 `qmclient_scripts/android/cmake_android.sh`，Java 绑定从 `ddnet-libs/sdl/java` 同步；SDL3 预编译库由 `qmclient_scripts/build_sdl3_prebuilt.sh` 生成。

### 1. `gate/`

这是仓库级门禁与脚本治理层。

当前规范入口：

| 入口 | 说明 |
|------|------|
| `qmclient_scripts/gate/check_gate.py` | Python 版仓库级门禁总入口 |
| `checks/strict_build` | 严格构建与静态分析（`check_gate.py` 调度模块） |
| `qmclient_scripts/gate/check_settings_ui_migration.py` | P5 标准设置页统一 UI 迁移结构清单（按页面或全量） |
| `qmclient_scripts/gate/baseline_debt_allowlist.json` | 基线白名单数据 |
| `checks/rust_deps.py` | Rust 依赖审计：运行 `cargo deny check`（缺失时回退 `cargo audit`）；本地缺少工具时 WARN 跳过，GitHub Actions 缺少工具时 FAIL。`style.yml` 通过 `taiki-e/install-action` 安装 `cargo-deny` 并在 `quick` gate 执行。仅审计根 `Cargo.lock`；`src/masterping`、`src/mastersrv` 是上游独立 workspace，当前 CMake 不构建也不随客户端发布，未纳入审计（启用前需先升级其旧依赖） |

适用：

- 跑仓库级 `quick/default/full` 门禁
- 跑严格构建、`/analyze`、clang-tidy、ASan
- 维护 baseline debt allowlist

### 2. 构建与平台辅助

这类脚本负责让构建或平台行为成立，不是门禁总入口。

当前主要脚本：

- `qmclient_scripts/cmake-windows.cmd` — Windows 构建统一入口，加载 MSVC 环境后调用 `cmake_windows.py`。
- `qmclient_scripts/build_sdl3_prebuilt_windows.cmd <SDL3 源码目录>` — 重建 Windows SDL3 预编译库之前应用 `cmake/PatchSDL3WindowsAudio.cmake`，使设备名称、格式与 GUID 的读取先校验属性类型和指针。源码补丁实现在 `qmclient_scripts/sdl3/SDL_qm_immdevice_info.h`，由 SDL 构建和行为测试共用；更新补丁后仍须重建并更新 `ddnet-libs/sdl/windows/` 的 DLL，再重新打包客户端，现有 DLL 不会自动获得修复。
- `qmclient_scripts/cmake_windows.py` — 按规范化后的构建目录持有系统文件锁，覆盖 configure、build、测试目标、打包目标及 install；同目录任务自动等待，最长 10 分钟后明确失败，不同目录可以并行。锁内统一执行 MSVC 前缀检查、旧依赖恢复和规则重生成后的补构建，日志与锁文件保留在 `tmp/`。直接运行 CMake/Ninja 不会获取这把锁，日常操作继续使用 `.cmd` 入口。
- `qmclient_scripts/darwin_fix_install_names.py`
- `qmclient_scripts/make_lib_openssl.sh`
- `qmclient_scripts/cmake-windows-filter.py` — 过滤 Windows/MSVC 构建日志噪音（如"注意: 包含文件:"前缀）
- `qmclient_scripts/zip_pack.py` — 把已收集好的便携目录打成 ZIP 的写入器，供 CMake 的 `package_zip`/`package_default` 调用。归档名固定按 UTF-8 写入并置位 UTF-8 标志，写完后再核对归档名与大小同磁盘逐项一致；不用 `cmake -E tar --format=zip` 是因为它按宿主代码页写名字，Windows 上会把 `霞鹜新致宋.ttf` 这类文件名写成 `?`，既让客户端找不到字体，也让发布校验看到重复条目。
- `qmclient_scripts/repair_ninja_msvc_prefix.py` — 按编译器原始输出字节修复 Ninja + MSVC 依赖前缀；Windows 封装入口在构建前执行，构建中重新生成规则后会修复并补一轮构建。前缀变化时，将已有的有效零依赖对象标为待重编，恢复头文件依赖；日志保留在 `tmp/`。
- `qmclient_scripts/preview-crash-dialog.cmd [build-dir] [graphics|assertion|fatal|hang]` — 不启动完整客户端、不制造真实崩溃，预览 Windows 喜庆崩溃窗口；默认使用 `cmake-build-fast` 和 `graphics`。窗口内的“放烟花”按钮只在预览窗口中播放 GDI 烟花动画，不改变报告结果。
- `qmclient_scripts/preview_first_launch.py [--build-dir DIR] [--width W] [--height H] [--language FILE] [--capture]` — 用隔离存档启动客户端并自动通过语言确认，直接停在首次启动欢迎页，便于人工验收；`--capture` 自动截图到 `tmp/first-launch-preview/first_launch_<W>x<H>.png` 后退出，不改动真实用户存档。

### 3. 代码卫生与内容生成辅助

这类脚本是具体检查项或生成项，不负责仓库级编排。

当前主要脚本：

- `qmclient_scripts/check_config_variables.py`
- `qmclient_scripts/check_header_guards.py`
- `qmclient_scripts/check_ci_deps.py` — CI Linux 依赖单一来源守卫：所有 Linux 构建作业的 apt 依赖统一走 `.github/actions/linux-deps` 复合 action；残留 apt 步骤的包、各 workflow 的 `extra` 包、可选特性（MYSQL/WEBSOCKETS/UPNP）与对应系统包的对应关系都在其注册表核对，curl share API 编译探针也在守卫范围内。已在 gate `quick/default/full` 注册为「CI 依赖单一来源守卫」。
- `qmclient_scripts/check_card_search_index.py` — 设置搜索索引缺口报告：解析 `QmUi/cards/QmCardSearch/*.inc` 的声明式搜索表与 `QM_CARD_SEARCH_REGISTER` 注册（以及 `QmCardCatalogSearch.cpp` 的旧集中表），按 `Add`/`MakeModuleCard`、`pStableId` 分支、`AddCard` 规格与卡片源文件多级映射收集 `Localize` 文案，报告未入索引的卡片文案、失效索引标签和无静态文案可核对的卡片，并校验声明数组注册、聚合器 include 与默认卡登记；默认只报告，`--strict` 才在索引漂移/结构不一致时失败。CI style 作业以非阻断步骤运行并写入 step summary。
- `qmclient_scripts/check_config_exposure.py` — 配置暴露审计：解析 `config_variables*.h` 的 `MACRO_CONFIG_*`，与设置页实现代码（`QmUi`、`menus*`、`qmclient`/`tclient` 菜单、HUD 编辑器与地图编辑器弹层）求差集。`qm_` 自有配置未接线时必须登记在 `config_exposure_baseline.json`（`internal` 代码内部状态 / `pending-ui` 待补入口）；基线里已接线或指向已删除配置的条目判为过期。`--list` 输出待补入口清单，`--write-baseline` 维护基线。已在 gate `quick/default/full` 注册为「配置暴露审计」。
- `qmclient_scripts/bump_version.py`
- `qmclient_scripts/fix_style.py`
- `qmclient_scripts/export_settings_commands_table.py`
- `qmclient_scripts/generate_release_notes.py`
- `qmclient_scripts/generate_title_logo_sdf.cjs` — 从 `data/qmclient/title_badges/logo.svg` 离线生成 `logo_sdf.png`。需要 Node.js 和 `sharp` 模块，运行 `node qmclient_scripts/generate_title_logo_sdf.cjs`；客户端和正常构建只读取已生成的纹理。生成器回归测试入口为 `node --test qmclient_scripts/test_generate_title_logo_sdf.cjs`。
- `qmclient_scripts/generate_developer_badge_sdf.cjs` — 从 `developer_badge.svg` 标记的原始路径生成 `developer_wordmark_sdf.png` 和 `developer_icon_sdf.png`；共用 Logo 距离场编码，需要同样的 Node.js / `sharp` 环境。正常构建只打包生成的纹理。对应测试入口为 `node --test qmclient_scripts/test_generate_developer_badge_sdf.cjs`。
- `qmclient_scripts/sync_bind_workshop_cards.py` — 从站点公开 API `/api/community/v1/bind-cards` 拉取指令工坊卡片的标题与说明，按客户端预设映射生成 `src/game/client/components/qmclient/bind_workshop_site_text.inc`；支持 `--input` 读取已保存的 JSON 快照。站点说明里的 `【方案N】` 与换行由客户端按当前选中方案筛选展示。

### 4. 其他专用脚本

与门禁主链无直接关系，按各自职责独立存在：

- `qmclient_scripts/tests/test_netease_frontend.cjs`：使用 Node.js 隔离执行 helper 的同源注入脚本，检查网易云原文、翻译轨及刷新状态转换。运行 `node --test qmclient_scripts/tests/test_netease_frontend.cjs`；不连接实际播放器。

- `qmclient_scripts/integration/`：QmClient 自有客户端/服务端进程级集成与冒烟测试；不得把 QmClient 特化场景加入根目录上游 `scripts/`
- `qmclient_scripts/coverage/`：使用独立 clang/Ninja 构建采集 C++ LLVM line/function/region/branch coverage
- `qmclient_scripts/benchmark/`：Google Benchmark 构建/运行编排、结果校验与重复统计；见 [README](benchmark/README.md)
- `qmclient_scripts/runtime_diagnostics/`：运行时诊断一轮执行（`qm_perf` 帧日志回收 + 可选 RenderDoc 抓帧）与 zoom 曲线聚合（`zoom_curve.py`），选路口径见 `.agents/skills/qmclient-runtime-diagnostics/SKILL.md`

- `qmclient_scripts/languages_qmclient/`
- `qmclient_scripts/qmclient_center_server/`
- `qmclient_scripts/diff_update.py`
- `qmclient_scripts/tw_api.py`
- `qmclient_scripts/update.zsh`：旧增量更新服务部署脚本；必须显式设置 `QM_UPDATE_SCRIPTS_DIR` 与 `QM_UPDATE_OUTPUT_DIR`，可用 `QM_UPDATE_RELEASE_REPOSITORY` 覆盖发布仓库

### 性能验证入口

代码性能优先使用 `src/test/benchmark/` 下调用生产实现的 Google Benchmark；[统一运行入口](benchmark/README.md) `python qmclient_scripts/benchmark/run.py --filter <正则>` 负责串行构建、枚举、重复测量与原始结果校验。构建目标为 `qm-benchmarks`，原生全量目标 `run_cxx_benchmarks` 仍保留。配置条件、过滤运行、JSON 留存与基线要求统一见 [性能验证参考](../.agents/skills/qmclient-verification-gate/references/performance.md)。现有 gate 不运行 benchmark，常规验证不要求 HTML 报表；真实帧、GPU、I/O 和交互卡顿仍使用对应场景诊断。

### 5. 独立开源的服务仓库

`qmclient_scripts/` 下另有独立服务源码目录（已被根 `.gitignore` 排除，不并入主仓库）。中心服与其他服务采用各自更新流程，统一见 `qmclient_scripts/SERVICES.md`：

| 目录 | 仓库 | 语言 |
|------|------|------|
| `qmclient_scripts/qmclient_center_server/` | [wxj881027/qmclient-center-server](https://github.com/wxj881027/qmclient-center-server) | Node.js |
| `qmclient_scripts/qmclient_voice_server/` | [wxj881027/qmclient-voicesrv](https://github.com/wxj881027/qmclient-voicesrv) | Rust |
| `qmclient_scripts/qmclient_titles/` | [wxj881027/qmclient-titles](https://github.com/wxj881027/qmclient-titles) | Node.js |

分工、端口与部署约定见 `qmclient_scripts/SERVICES.md`。这些目录只做源码与部署配置，**不含运行期数据**（游玩时长、新闻内容、称号兑换码等），密钥一律通过 `EnvironmentFile` 注入。

`qmclient_scripts/languages_qmclient/` 语言脚本入口：

测试层级与高债务测试统计：

```text
python qmclient_scripts/test_inventory.py
python qmclient_scripts/test_inventory.py --json > tmp/test-inventory.json
```

其中 `python_unit_files` / `python_unit_cases` 只统计单元脚本，`python_integration_files` / `python_integration_cases` 单独统计 `qmclient_scripts/integration/test*.py`；`process_smoke_runners` 表示真实进程 runner 数量，`process_smoke_scenarios` 表示 runner 注册的场景数量；`e2e_scenarios` 只统计独立的完整端到端场景，不能用 smoke 数量替代。该统计按文件命名和测试目录划分层级，源码合同引用与运行时行为必须结合人工审查；统计结果不能替代覆盖率报告。单个测试文件行数上限与单 suite 用例上限在同一库存中以 `oversized_cpp_files` / `suite_violations` 报告，并由 gate 的测试结构检查以 FAIL 拦截（阈值常量见 `test_inventory.py`）。

C++ 覆盖率报告（Clang 源级插桩，CI 入口 `.github/workflows/coverage.yml`）：

```text
python3 qmclient_scripts/coverage_report.py --build-dir <build> --profile-dir <build>/coverage --output-dir tmp/coverage-report
```

该报告只统计仓库 `src/`（排除 `src/test/`）下被测试二进制编译过的实现文件，给出 line/function 与 region（近似 branch）比例及未覆盖行最多的文件；不含 Rust 与未运行二进制，不设阈值拦截。

命令输出精简口径（agent 上下文友好）：gate 的 `runner.run` 对返回值与控制台都设统一上限（默认 12000 字符，`QM_GATE_OUTPUT_LIMIT` 可覆盖），超出时完整原文写入 `tmp/gate-output/`（或 `QM_GATE_OUTPUT_DIR`），控制台与汇总清单里只保留首尾片段加 `完整输出已保存至: <路径>` 指针；`ResultCollector.write_summary` 的清单预览据此保留指针行。手动编译/测试时把完整输出重定向到 `tmp/` 下日志，再用 `python qmclient_scripts/build_summary.py --log tmp/<log>` 生成摘要（错误/警告原行保留、例行进度折叠、编译器包含文件提示丢弃、末尾给出原文路径），需要细节时按路径回读原文，不要把整份日志贴回上下文。

QmClient 真实进程 smoke/E2E（需要已构建的 `DDNet` 与 `DDNet-Server`）可按场景运行：

```text
python qmclient_scripts/integration/qmclient_smoke.py <build-dir> [plain_connection|focus_configuration|gores_configuration|connection_shutdown]
python qmclient_scripts/integration/e2e_qmclient.py <build-dir> [connection_failure_recovery|demo_recording|invalid_statistics_preserved|perf_log_persistence|qm_lifecycle_persistence|recording_without_connection|startup_saved_favorites]
```

Windows QPI 多人回归默认启动两个独立客户端，一人钩住静止的冻结玩家、拉近并锤醒。需要在同一工作树配置 `QMCLIENT_TEST_STORAGE=ON`、`QMCLIENT_PORTABLE=OFF` 的开发构建。网络参数单位为毫秒，上行和下行各加一次。可用 `--preinput 0` 或 `--qpi 0` 作对照。每轮将输入记录、服务器物理轨迹、画面采样和 `measured.json` 写入独立的 `tmp/` 子目录。

```text
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode rescue --delay 40 --jitter 6
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode dummy
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode duel --delay 20
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode duel --delay 20 --sync-ticks --predict-players 2 --client-preinput 0
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode duel --delay 40 --jitter 6 --phase-seed 525775
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode rescue --delay 8 --peer-delay 55 --peer-jitter 6 --sync-ticks --resume-ticks 12
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode duel --delay 20 --jitter 3 --link-profile step --cycles 10 --sync-ticks
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode approach --sync-ticks
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode chase --sync-ticks
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode aerial --sync-ticks --delay 20
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode tension --sync-ticks --delay 40 --jitter 6
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode tether --sync-ticks --delay 40 --jitter 6
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode tether --one-tick --sync-ticks --delay 40 --jitter 6
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode rescue --sync-ticks --delay 8 --peer-delay 58 --peer-jitter 3 --bystander wall
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode collision --sync-ticks
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode solo
python qmclient_scripts/integration/e2e_qpi_interactions.py --mode solo --one-tick --sync-ticks --delay 40 --jitter 6
```

- `--mode duel --sync-ticks --dodge-ticks 4 --delay 60 --rate 240` 在每轮互勾前让乙先起跳，甲隔四拍出横钩。服务器应记录乙避开横钩。`jump_revisions` 按起跳预输入到达前后的相邻提交帧记录是否撤销原本显示的命中、双方采样进度及目标实际位移。预告早到时可能没显示过命中。只有 `cancelled` 与 `same_tick` 都为真的记录才能验证同拍撤销。
- `tension` 要求按拍执行。双方先在墙边停稳，随后只有一人出钩。用此前同位置、同速度的空等区间排除方向键和碰撞的贡献。`trials` 保存服务器各拍水平接近速度 `closing` 和距离缩短量 `distance`。
- `tether` 让双方在同一次持续牵引中多次改向，随后短暂松钩再挂。`holds` 按服务器实际接触记录挂住、松开、持续拍数、重挂空档和改向次数。
- 用 `--half-width 2` 到 `--half-width 6` 改变 `tension` 两侧墙壁到场地中心的格数。每轮以服务器在命中前一拍测得的间距 `distance_start` 分组，同一组中不应有不同起点。
- `rescue` 和 `dummy` 可用 `--release-ticks` 调整挥锤到松钩的间隔。默认六拍，至少两拍，`--wake-tick` 与此间隔之和最多六十。只由救援者出钩并挥锤一次。独立双端的 `--resume-ticks` 从本次实际松钩起算。
- 被救者起步时，查 `resume` 的 `skipped_release`、`attached` 和 `release_known`。它们分别表示首个起步帧有没有直接跨过松钩拍、自己在画面上是否仍被勾住，以及这个帧渲染前是否已有对应松钩预输入或快照。`preinput_after_key_ms` 为正说明匹配的预输入晚于起步按键到达，缺失则保留空值。
- 起步位移拆成三项。`motion_step` 按上一帧的显示偏移量沿服务器轨迹前进，`clock_step` 在同一条轨迹上换到本帧的偏移量，`correction_step` 为两帧相对于各自采样点的误差矢量之差。这三项报告位移长度，方向不同时长度不能直接相加。
- `--one-tick` 让双人牵引和单人反向挂墙只松一拍。`rehooks` 分开记录服务器是否执行、两次按键之间的帧数、是否确实显示挂钩、松开和重挂，以及三个键各自生效的物理拍内是否都有可用提交帧。逐拍检查要求按下之后、下一次按键之前在指定拍看到对应状态。低帧率下即使两次输入之间没有任何提交也会报告检查失败。
- `--sync-ticks` 默认在每次常规更新时采样。`--after-send` 可把按键安排在上一拍发包之后、同一轮读取下一拍预演输入之前。两种方式都通过正常按键命令进入控制器，各自记录采样与发包时刻。发包后对照用于区分采样机会和预测重演，不能用来推算真实鼠标延迟。
- `--bystander idle` 与 `--bystander wall` 在双端救援中加入一个直连进程。第三人分别静止、向外勾墙两次，均不参与救援。需启用 PreInput 并按拍执行。`bystander` 单列第三人的服务器动作、挂墙画面和被救者收到的出钩拍，物理轨迹摘要仍只覆盖救援双方。

延迟队列在测试进程请求 1 ms 计时周期。收包和到期转发分别等待，默认路径用 Python 高精度休眠，`--link-timer system` 保留系统周期并用条件变量定时等待。`link0.csv`、`link1.csv` 保存每个方向进队、到期和实际转发的单调时刻。`measured.json` 中各端的 `link` 分别汇总双向排队时间和超过计划的等待。两端共用同一段统计时间，从首次有效按键采样与服务器首次动作中较早的时刻起，直到服务器最后一次动作。按入队时间筛选包，避免漏掉首个动作改期前的等待。直连不经过队列。`--link-seed` 控制抖动序列。

回环服在 `qm_server_inputs.csv` 增加同机单调钟 `at_ns`。每份输入核对原目标拍、服务器实际选取的环形槽和角色动作。旧包改期后即使与同拍新包的动作相同，也不把新包配成已执行。可唯一配对的按键另外统计从发送到入队、入队到派发、派发到角色量化后物理端点的毫秒数。旧记录缺少时间戳时，这三项为空。

网络突变压力测试需要至少六轮互勾。`--link-profile step` 从预定开始后 3.2 秒到 8 秒分别给两端每个方向再加 20、15 ms，`route` 仅第二端双向各加 40 ms，`uplink` 和 `downlink` 仅给第二端上行或下行加 40 ms，`burst` 每 1.29 秒的前 120 ms 分别加 10、16 ms。目标拍发生改期时，脚本先写实测结果，再按严格条件报告失败。

持续牵引时，`pull_present_error` 对照画面相隔的实际时间和两人间距的变化。从上一帧主控的采样点沿服务器轨迹前进，只比较同一人持续挂住对方、双方同步且没有额外滤波的相邻帧。要求间隔 1～20 ms，画面时钟推进不超过一拍。两帧都知道双方输入且预期接近速度达到每拍 2 个单位、接近量至少为 0.25 时，`pull_known_closing_ratio` 为画面缩短量除以预期缩短量。`closing_slow` 和 `closing_fast` 分别统计比值低于 0.95 和高于 1.05 的帧数。提交时刻不包含显示器扫描。

画面记录的 `local_phase` 和 `other_phase` 对应角色核心、钩态和速度。远端 `other_filter` 为 0 时没有额外的 AntiPing 坐标滤波。为 1 时，经典平滑的横纵坐标各自在 `pred_tick - 1 + other_phase_x/y` 取样。历史缺失的轴记为实际使用的常规预测进度。为 2 时，这两列给出 Improved AntiPing 的滤波区间进度，端点是多份记录的加权结果，无法还原成单一物理时刻。两个滤波路径都记录原坐标 `other_unfiltered_x/y`。比较 `filter_before_error`、`filter_after_error` 时使用相同的姿势时刻，`filter_history_error` 仅按经典平滑的两个真实时刻查服务器轨迹。

按 `--preinput` 和 `--client-preinput` 区分服务器是否发送和本地是否使用。`--predict-players 2/3` 通过起止快照拍和插值进度核对切换前后的画面，默认全程预测仍要求连续的预测样本。`source_rewind` 和 `source_advance` 记录切换时对方采样时刻倒退、前进的拍数。`to_snapshot_step` 和 `to_prediction_step` 分别记录切换到快照或预测那一帧的实际位移。

用 `--sync-ticks` 比较相同目标拍下的轨迹。先核对 `plan.json`、两端发包和服务器实际执行的变化，再比较 `physical_sha256` 与画面误差。`displaced` 记录服务器实际选中迟到旧包而放弃该拍不同动作的情况。接近、追钩、对撞、斜向挂人和互勾均不开火。`aerial` 要求服务器逐轮确认钩住仍在上升的队友，两人高度差至少 64 个世界单位。独立救援可用 `--resume-ticks` 在服务端松钩后测试被救者起步。高延迟下只等一两拍可能在被救者看见解冻前就已按键。用 `swing_vs_wake_ms` 和 `swing_rewinds` 检查挥锤姿势与解冻的显示间隔和重播次数。按墙钟测试互勾时，`--phase-seed` 让每个按键独立错开 0～19 ms，与指定拍模式互斥。

Windows 双人锤飞回归使用同一工作树内开启 QMCLIENT_TEST_STORAGE 的客户端和服务器。在独立桌面连接本轮回环服，退出后按服务端实际物理拍对齐双人画面。输出目录中的 request.json、measured.json 和两端记录保留采样条件、命中、挂钩、动作生效拍和位置误差。--upper 0 控制主号，--upper 1 控制分身。--strafe 增加左右短按反打，--qpi 0 单独测关闭状态。

```text
python qmclient_scripts/integration/e2e_qpi_pair_flight.py --build cmake-build-engine --upper 1
python qmclient_scripts/integration/e2e_qpi_pair_flight.py --build cmake-build-engine --upper 0 --strafe --delay 20 --jitter 3
```

gate 使用 `--run-qm-smoke` 时会在同一进程测试 check 中顺序执行 smoke 与 E2E。

Demo 视频导出的画质/速度基准（手动入口，不计入 gate 与测试库存；阈值来自 2026-10-24 实测基线，见 `docs/归档/2026-10-16-Demo视频导出现代化实施方案.md` 补充 26/27）：

```text
python qmclient_scripts/integration/perf_video_export.py <build-dir> [speed_hd|quality_codec|quality_aa]
```

- `speed_hd`：1080p/4K 两档预设的真实客户端导出吞吐（帧/秒，只报告并校验成片帧数）。
- `quality_codec`：同一批无损帧重编码的确定性画质门（PSNR-Y/VMAF 阈值断言，跨机器稳定）。
- `quality_aa`：导出 FSAA 生效性门（机制断言：采样数声明 + 无窗口路径回退；像素 Δ 因跨运行特效随机地板 ±1.5dB 仅作参考输出）。

- `source_keys.py`：共享源码 key 提取器，支持全量扫描与 Git diff 增量合并，提取 `Localize` / `Localizable`、`Register` help 和 QmClient 间接 key
- `extract_strings.py`：默认按 Git diff 增量更新完整 `extracted_strings.txt`、`extracted_records_cache.json` 和 `extracted_audit_report.json`；传 `--full` 时重扫源码并重建缓存；active key 清单继续只承载 i18n 主链 source key，审计报告另外输出 `must_i18n`、`business_data`、`test_only`、`needs_review`、`violation`
- `translations/i18n/*.toml`：按代码模块拆分的翻译维护源；单条记录可同时维护多语言翻译，不要求全量语言留空
- `generate_all.py`：从当前源码 key 和模块化 TOML 维护源生成 `generate_all.GENERATED_LANGUAGES` 中登记的 `data/languages/*.txt`，缺失时回退英文 key
- `review_duplicate_entries.py`：只读审查重复、相似、空译文和疑似未使用项；unused 直接按最终 active source key 集合判断，避免 context 漂移误报
- `audit_translation_drift.py`：只读对比当前 `translations/i18n/*.toml` 与 Git 历史里的 `data/languages/simplified_chinese.txt`，用于审查历史译法是否被新维护源改偏；默认基线为 `HEAD`
- `translate_with_local_http.py`：通过 OpenAI-compatible HTTP 接口生成翻译 draft；所有语言默认只写 `translations_draft/<language>/*.toml`，审核通过后才允许显式 `--write-back` 回填主 TOML 维护源；回填必须按审核通过的条目做 patch，不重写整份模块 TOML
- `validate.py`：默认重扫源码校验提取文件与审计报告新鲜度、生成产物覆盖、模块化 i18n store 可读性和 legacy overlay 删除状态；传 `--incremental` 时使用增量缓存做本地快速校验；`violation` 会返回失败，`needs_review` 只作为人工清理 backlog 提示

推荐 i18n 工作流：

1. 修改源码中的英文 key 或新增 `Localize` / `Localizable` / `Register` help 调用
2. 运行 `python3 qmclient_scripts/languages_qmclient/extract_strings.py`（默认增量；需要重建缓存时加 `--full`）
3. 按需更新 `qmclient_scripts/languages_qmclient/translations/i18n/*.toml`
4. 运行 `python3 qmclient_scripts/languages_qmclient/generate_all.py`
5. 运行 `python3 qmclient_scripts/languages_qmclient/validate.py` 与 `python3 qmclient_scripts/languages_qmclient/review_duplicate_entries.py --show-groups 0 --show-unused 0`

说明：

- `data/languages/simplified_chinese.txt` 是运行时生成产物，不再作为手工维护的长期真相源。
- `translations/i18n/*.toml` 才是翻译维护源；按代码模块拆分，单条记录可带多语言翻译，未填写的语言在生成时回退英文 key。
- `translations_draft/<language>/*.toml` 是 HTTP 模型生成的草稿维护源，用于人工审阅或后续回填，不参与运行时生成链；所有语言都先走 draft，回填必须显式使用 `--write-back`，且只 patch 审核通过的目标条目。
- 新增英文 source key 后，推荐流程是：`extract_strings.py` 提取 key -> `translate_with_local_http.py --languages ...` 生成多语言 draft -> 人工审核 draft -> `--write-back` 回填主 TOML -> `generate_all.py` 生成运行时语言文件 -> `validate.py` 验证。
- 生成 draft 补缺时不要传 `--rewrite`；它会把已有译文也纳入任务，导致接近全量重翻。`--timeout` 只控制单个 HTTP 请求，不控制整条命令总时长；远端大批量翻译应按语言或模块分段运行，避免被外层任务超时直接杀掉。
- 字符串分类按职责判断，不再按“是不是中文”判断是否漏翻译：客户端自有展示文案进入 i18n；兼容匹配/解析字面量留在业务层；测试样本文本只留测试。
- 当需要核对“当前 TOML 是否偏离项目原有简中口径”时，运行 `audit_translation_drift.py`。它是历史译法审计工具，不参与运行时生成链，也不阻断 `validate.py`。

## 推荐入口

macOS/Linux 使用 `python3`；Windows 使用 `py -3` 或已配置的 `python`。

### 仓库级门禁

```bash
python3 qmclient_scripts/gate/check_gate.py --mode quick
python3 qmclient_scripts/gate/check_gate.py --mode default
python3 qmclient_scripts/gate/check_gate.py --mode full
```

本地 gate 默认最多使用 6 个构建 job。按已核对的机器预算或同时进行的独立构建分配资源时，可设置 `QM_GATE_BUILD_JOBS` 为正整数；该值最多使用当前机器的 CPU 数量。CI 未指定该变量时使用运行器全部 CPU。

### P5 设置页迁移结构清单

```bash
python3 qmclient_scripts/gate/check_settings_ui_migration.py --page general
python3 qmclient_scripts/gate/check_settings_ui_migration.py --all
```

该清单只核对 P5 的页面结构契约：统一 layout/card/deck/scroll/input 路径、旧路径删除，以及 card registry 和搜索导航目标。页面尚未迁移时 `--all` 预期失败；每个页面切片完成后先跑对应 `--page`，P5 收口时再跑 `--all`。

### GitHub Release 说明

```bash
python3 qmclient_scripts/generate_release_notes.py --current-tag vX.Y --commit <短哈希> --output tmp/release-notes.md
```

### 版本号收口

```bash
python3 qmclient_scripts/bump_version.py --tag vX.Y
python3 qmclient_scripts/bump_version.py --ci-preview-tag 812
python3 qmclient_scripts/bump_version.py --describe
```

源码固定为「开发中基础版本 + 预览批次 0」，预览批次由发布 CI 按构建序号注入，不手写进仓库。

格式和发布通道以 [版本号与发布通道](../docs/归档/版本号与发布通道.md) 为准。

### baseline allowlist

```bash
python3 qmclient_scripts/gate/check_gate.py --mode quick --report-json-path tmp/check-gate-report.json
python3 qmclient_scripts/gate/tools/refresh_allowlist.py --report tmp/check-gate-report.json --output qmclient_scripts/gate/baseline_debt_allowlist.json
```

说明：

- `refresh_allowlist.py` 是人工确认后的维护工具，不会被 gate 自动调用
- 先看 JSON 报告，再决定是否增量合并或 `--rewrite` 全量重写

## `check_gate.py` 工作流语义

### 角色

`qmclient_scripts/gate/check_gate.py` 是仓库级总入口。

它负责：

- 把源码卫生检查、严格调试检查、测试、allowlist 与 JSON 报告收口成统一工作流
- 通过声明式检查注册表统一 mode、skip、scope 和特殊参数，避免在主流程按检查名分支
- 区分“已知历史债务”和“当前新增阻断”

### 模式

#### `quick`

- 开发期快速自查
- 不跑真实构建
- 不跑测试

默认内容：

- 配置变量使用检查
- 头文件 guard 检查
- 标准头文件检查
- `fix_style.py -n`
- 改动触及统一设置页文件时，运行 P5 设置页迁移结构清单
- 构建或测试前检查递归 Git 子模块是否已经初始化

#### `default`

- 日常提交前严格门
- 跑 quick 层源码卫生检查、C++ 全量测试和 Rust 全量测试

默认内容：

- `quick` 全部
- `run_cxx_tests`（会构建 `testrunner`，并在 build 目录下执行测试二进制；源码结构测试通过测试源码根读取 `src/...` / `data/...`）
- `run_rust_tests`

#### `full`

- 集中收口 / 准发布门
- 在 `default` 基础上增加更重检查，不作为“全量测试”的默认入口

默认内容：

- `default` 全部
- `checks/strict_build`（严格构建与静态分析只属于 full gate）
- `checks/dilate`
- 标识符命名检查
- clang-tidy warn 等附加检查（按当前 gate 开关和 mode 配置）

### 默认构建口径

- 运行/测试目录默认是 `cmake-build-fast`，Windows MSVC Release 构建默认生成 PDB 符号文件用于崩溃符号化
- 严格调试检查目录默认是 `cmake-build-debug` / `cmake-build-analyze`
- Windows 默认通过 `qmclient_scripts/cmake-windows.cmd` 进入 CMake
- 在 Windows 宿主上验证 Linux 构建时，推荐通过 WSL Ubuntu + GCC/G++ + CMake + Ninja 走原生 Linux 口径，并使用独立目录（例如 `cmake-build-linux-release`），不要复用 Windows 的 `cmake-build-fast`
- 同一 build 目录里的 `game-client`、`testrunner`、`run_cxx_tests`、`run_rust_tests`、`package_default` 必须串行执行，不要并行调度；例外仅限测试内部并行：`run_cxx_tests_parallel` 用逐二进制注册的 CTest 集并行调度 6 个测试二进制，`run_cxx_tests` 支持通过 `GTEST_SHARD_INDEX`/`GTEST_TOTAL_SHARDS` 环境变量分片透传、通过 `QM_GTEST_DURATION_DIR` 开启逐用例 JSON 时长输出；并行验证只能通过拆分到不同 build 目录实现

测试运行时优化入口（与源码卫生串行约束的边界）：

```text
- CTest 并行：cmake --build <build> --target run_cxx_tests_parallel（QM_CXX_TEST_JOBS 覆盖并行度，默认 6）
- 分片：GTEST_SHARD_INDEX=0 GTEST_TOTAL_SHARDS=4 的环境下任一测试二进制只跑自己负责的子集（轮询分发）；Release CI 的 `build.yml` 已按「构建一次上传工件 → 4 分片并行下载运行 → 任一分片失败时独立 runner 串行复核（verify-serial）」拆分，本地仍用 `run_cxx_tests` 串行入口或 `run_cxx_tests_parallel`
- 时长报告：QM_GTEST_DURATION_DIR=<dir> 下运行 run_cxx_tests 收集逐二进制 JSON，python qmclient_scripts/test_durations.py --duration-dir <dir> 汇总最慢用例/suite
```

### 结果分类

`check_gate.py` 的失败应至少能区分为：

- `环境/工具`
- `仓库基线债务`
- `当前改动/构建阻断`

JSON 与控制台报告同时区分 `RUN`、显式 `SKIP` 和按范围 `NOT_APPLICABLE`。必需检查被显式跳过时，结果标记为 `DEGRADED`，不能表述为完整 mode 通过；`--dry-run` 标记为 `DRY_RUN`。报告写入失败属于 gate 失败，必须返回非零退出码。

scope 同时保留全部改动路径和首方 C/C++ 子集：前者用于按路径触发翻译、文档、设置页等专项检查，后者继续用于格式、命名和 clang-tidy 等 C/C++ 检查。

### 常用命令

```bash
python3 qmclient_scripts/gate/check_gate.py --mode default --explain-scope --report-json-path tmp/check-gate-report.json
```

## 不要这样用

- 不要把 `check_config_variables.py`、`fix_style.py`、`check_header_guards.py` 误当成仓库级总入口
- 不要绕开 `qmclient_scripts/gate/check_gate.py` 自己临时拼一套等价门禁
- 不要把 `qmclient_scripts/` 根目录当成完全平级；门禁相关内容统一以 `gate/` 为准
- 不要在 QmClient gate 或 workflow 中直接调用根目录 `scripts/` 下的 QmClient 特化脚本；改用 `qmclient_scripts/` 复制件

本地 Windows 三种发布产物统一入口：`cmd /c .\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target package_windows_release -j 8`。普通版完整工具包为 7z，专用便携版在同一目录的 `portable-build` 中生成 7z，Setup 使用普通版载荷；校验后自动汇总到 `QmClient_Release` 并生成 `SHA256SUMS.txt`。执行 `game-client` 不触发打包；发布入口不签名、不上传或公开 Release。
