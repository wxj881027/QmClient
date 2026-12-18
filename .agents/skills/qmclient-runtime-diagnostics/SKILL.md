---
name: qmclient-runtime-diagnostics
description: QmClient 客户端运行时性能诊断：按症状在 qm_perf 帧日志、CPU 微基准、RenderDoc 抓帧三条路径间选路并记录可比条件。用户报告帧率低、卡顿、Vulkan 优化或要求运行时实测时使用。
---

# QmClient 运行时诊断

定位"进游戏后帧率/卡顿/Vulkan 开销"类问题。先选路径再采集：路径选错时数字再密也没有归因价值。

## 路径选路

| 症状 | 路径 | 工具 |
|---|---|---|
| 帧率整体低、周期性卡顿、想看分布 | 轻量常驻数据 | `qm_perf` 帧日志（客户端内 `qm_perf 1`，产出后按 `perf_logging.h` 格式解析） |
| 怀疑某段纯 CPU 热路径变慢 | CPU 微基准 | `qmclient_scripts/benchmark/run.py`（默认重复 10 次、预热 0.2s），口径见 verification skill 性能参考 |
| 怀疑 GPU 提交、Vulkan 管线切换、命令缓冲录制贵 | 抓帧 | RenderDoc（Windows/Linux）或 Xcode Instruments（macOS）；本机无工具时按 `references/renderdoc.md` 安装与注册 layer |

三条路径互补：微基准证明不了整帧体验，抓帧证明不了稳态帧率分布，`qm_perf` 看不到 GPU 内部。结论必须注明在哪条路径上测得。

## 记录条件（缺一不可，写进交付说明）

操作路径、客户端版本（commit）、renderer（`gfx_backend`）、窗口模式与分辨率、刷新率、UI scale、采样时长与方式。只有同条件操作能互比；`qm_perf` 自动选取上一份日志时只作趋势参考。

## 实测脚本

`qmclient_scripts/runtime_diagnostics/run.py` 封装本机一轮完整流程（独立 tmp 工作区）：

```text
python qmclient_scripts/runtime_diagnostics/run.py --build-dir cmake-build-fast-process-tests --duration 20
python qmclient_scripts/runtime_diagnostics/run.py --build-dir cmake-build-fast-process-tests --renderdoc --duration 20
```

- `--build-dir` 必须指向隔离存储构建（`QMCLIENT_TEST_STORAGE=ON`，本机是 `cmake-build-fast-process-tests`）：普通 `cmake-build-fast` 客户端会在隔离工作区启动时卡 Storage Error（2026-12-12 实测），样本轮次全部作废。
- 跑前核对（任一不过先修工具链）：`renderdoccmd vulkanlayer --explain` 显示已注册；`--renderdoc` 还需要 `qm_tracy` 未开启也无妨（抓帧与 Tracy 互不依赖）。

- `--duration` 必填（秒），没有静默默认；
- `--renderdoc` 在连接后注入 RenderDoc 并触发一次抓帧，抓帧文件与帧日志一起落 `tmp/runtime-diagnostics/run-<id>/`；抓帧失败不吞错误，退出码非零且报告里写明原因。

## 依赖关系

- 复用 `qmclient_scripts/integration/ddnet_integration.py` 的进程脚手架（TestEnvironment / Client / Server），不另写进程管理。
- 判定口径仍以根 `AGENTS.md` 与 verification skill 为准：没有同条件基线只报告测量值，微基准不等于帧耗时，gate 通过不代表运行时通过。
- 需要改后端或埋 Tracy 时先按根 `AGENTS.md` 的授权边界确认（引擎核心/图形后端不默认可改）。

## Tracy 时间线（构建期开关，2026-12-12 已集成）

- 构建：`-DQMCLIENT_ENABLE_TRACY=ON`（默认关；关时零依赖、宏为空转，2026-12-12 双路径均编译验证）。依赖经 FetchContent 拉 v0.15.0（`cmake/Download_Tracy_CMakeLists.txt.in`，与 benchmark 同模式）；客户端与抓帧工具版本必须一致（0.11 客户端连 0.15 工具会协议拒绝）。
- 运行：配置 `qm_tracy 1`（默认 0），与 `qm_perf` 并存（职责不同：Tracy 给逐帧时间线，`qm_perf` 给阶段阈值统计）。埋点：主循环 FrameMark（`CClient::Run` 每迭代）、`GraphicsSwap`、`GameClientUpdate`、`GameClientRender`、`VkPresent`（Vulkan 呈现调用）。条件构造保证 `qm_tracy=0` 时近零开销；源位置必须是每调用点静态常量（实例成员会被 Tracy 按指针去重读到悬空数据，已实测踩坑）。
- 抓取：`tracy-capture -o out.tracy -f -s <秒>` 连本机 8086；统计：`tracy-csvexport out.tracy`（`--frames` 看帧集、截尾均值 `-t=99` 避启动尖峰、`-u -f <区名>` 逐事件落点找尖峰帧）。实测一轮（回放 8s）：Frames 1765、Zones 5346；GraphicsSwap 均值 7.4µs、VkPresent 均值 218µs、GameClientUpdate 中位 90µs。
- 尖峰定位（2026-12-12）：逐事件落点显示 GameClientUpdate 全程仅 2 帧 >2ms，最大 5.13ms 出现在启动后 3.49s——是加载尾巴不是持续卡顿；不要拿单帧最大值当“明显瓶颈”引用，先看时间戳位置。
- 呈现模式 A/B（`gfx_vulkan_present_mode` 2=mailbox / 3=fifo，2026-12-12）：两轮 8s 的 VkPresent 截尾均值 FIFO 47.7µs / MAILBOX 179µs，GraphicsSwap 与 Update 无实质差；后台窗口下呈现不形成背压，**输入延迟差异测不出来**（需 input→photon 量测，不在现有工装内），不要据此选模式定论。
- Vulkan GPU 区（已集成）：`GpuFrame`（整帧跨 Prepare/Execute 配对）/`GpuSwapPass`/`GpuGaussianBlur`/`GpuRenderTarget` 四区，`tracy-csvexport -g` 导出逐事件、按名聚合。关键坑：`VkCtx::Collect` 会把查询池重置**录进命令缓冲**，必须在 `vkEndCommandBuffer` 之前调用（放提交点会录进已结束缓冲）；上下文在 Init 期创建（借池 0 scratch 缓冲提交重置），仅启动时 `qm_tracy=1` 才创建，中途改配置不中途建/毁。per-pass 实测：SwapPass 385µs 占 48%、RT+Blur 合计 ~143µs（模糊仅 4%，非大头）、区外间隙 ~270µs。
- 协作者口径：**CI 不开**——`.github/workflows/*` 均不传 `QMCLIENT_ENABLE_TRACY`，保持默认关（不引入构建期网络拉取与版本耦合）。协作者本地开启需：装 Tracy 0.15.x 抓帧工具（`scoop install tracy`）、配置时允许 FetchContent 拉源码（或预置 `tracy-src`）；工具大版本与客户端库不一致会协议拒绝连接，按报错对齐版本即可。

## 压力负载：demo 回放与配置 A/B

- `--demo-fixture` 回放仓内夹具 `qmclient_scripts/integration/fixtures/pumpl_stress.demo`（实录对局在 t+40s 关键帧处字节裁剪的尾段约 20s，服务端 50Hz 快照流，播放即真实帧负载；溯源见同目录 README）。裁剪验证法：按 chunk 格式数到目标 tick 的关键帧、截字节、更新头部长度字段（BE），已实测可播。该段视野内 3+ Tee 同屏（45s 处抓帧确认）；仍非满员对局，要更重负载另录同样方法裁首段入夹具。
- `--set KEY=VALUE` 可重复，用于逐项 A/B：`cl_default_zoom`（zoom 档位，0–20）、`cl_smooth_zoom_time`、`cl_text_entities`（实体文字层）、`cl_background_show_tiles_layers`（背景瓦片）、`cl_showhud*`、`cl_antiping*` 预测族。"实体层自渲染"无现成总开关，属渲染路径属性，用 RenderDoc 帧结构判定而非配置 A/B。
- demo 回放自带内嵌地图快照，不依赖服务器地图；录像里的 HUD/键盘叠加层（录制方客户端设置）也会进画面，A/B 时注意别把录制方残留当被测变量。
- `--zoom-cycle` 在采样期 1/3、2/3 处发 `zoom 0`/`zoom 20`（已抓帧确认回放内生效），`--set cl_smooth_zoom_time=<ms>` 控制平滑时长；报告 `frames_by_phase` 按当前生效 zoom 状态分桶（起始桶 `zoom 10 (initial)`），秒级时间戳容差 1s，相位太短（<5s）切分不可靠。
- `--inject-chat N`（仅 connect 模式）采样期内经服务端 `say`/`broadcast` 交替注入 N 条（含中文长句），触发文本冷渲染；demo 模式无服务端聊天链路，该参数会被跳过（报告 `phases` 里没有 `chat_*` 标注即可判定未注入）。

## 4K 核验结论（2026-12-13，见统一报告 docs/规格/Vulkan性能诊断与渲染优化报告.md 第 6 节）

- SwapPass 650→317µs 是分辨率漂移假象，不是多线程；4K 锁定后基线 648µs，多线程 vs 单线程差 ~7%。测量必须显式锁 `gfx_screen_width/height` 并以启动日志 `physical=` 为准；报告首行打印物理分辨率。
- TileLayers 四分（4K）：BgQuad 252.9µs（55.4%）+ FgTile 204.0µs（44.7%）覆盖 100%；第一刀是背景 Quad 层 overdraw。
- 模糊调用者实测：Chat 气泡（chat.cpp:4811）占 88%，不受 cl_showhud 控制；稳态 1.53 次/帧；物理面积和 3.4–3.7%、并集包围盒 3.5–3.8%，面板聚集聊天区，单 ROI 包围盒成立。此前 0.02% 是虚拟坐标误算。
- 探针：`qm_blur_roi_probe`（默认关）在 RenderGaussianBlur 入口统计物理像素与调用者 RVA；多线程录制会写坏标记 trace，A/B 用 `qm_tracy_force_single_thread` / `qm_tracy_gpu_zones`。

## 统一口径与纠偏（2026-12-13，覆盖此前各节口径）

- 所有 GPU 测量必须【不限帧 + 同一段固定回放 + 固定录制时长 + 同步 P0 频率核验】；限帧（240Hz）数据作废（GPU 占空比 ~20%，区均值虚高 50–66%）。每区同时报单次均值与每帧摊销。
- 模糊触发率 70.5%（非 42%）；SwapPass 被模糊劈成两段时摊销才是真实占用；关模糊整帧净省 ~160–200µs，无独立区外间隙。zoom 不敏感只排除顶点瓶颈。
- SwapPass 子区（命令流标记 `CMD_TRACY_GPU_MARKER`，五区覆盖 92.4%）：TileLayers 140.5µs/次、摊销 281µs 占 88.6% 是第一刀候选；Entities/TextUi/QmUi <3%。标记必须按渲染命令调度且测量期强制单线程录制（线程池复用错配区栈会写坏 trace）；`qm_background_refresh_mode 2` 是所有不限帧测量的前置条件。
- ROI：模糊链固定全屏半分辨率，但面板并集仅占屏 0.02%；按外接矩形局部化预计整帧均摊省 85–125µs，画质一致。
- 第一刀已落地（单 ROI 包围盒，`qm_blur_roi` 开关）：4K 实测 GpuFrame trim 均摊 696.9→557.5µs，捕获 52.4→6.6µs；目标集不得帧中销毁（DeviceWaitIdle 卡帧），改缓存池复用。详见统一报告第 7 节。
- 第二刀已落地（无纹理全不透明 Quad 层关混合，`qm_quad_blend_off` 开关）：同构建 A/B SwapPass 604.8→560.0µs。Clear≈2µs、Store≈0µs 故 LOAD_OP_DONT_CARE 不做；SwapPass 区外残差约 155µs（pass 内组件标记外间隙）待 per-draw 计数工具。第三刀阶段 0 审计结论：即时路径已按 TILEFLAG_OPAQUE 分桶，缓冲路径分桶收益在参考图 <10µs 且需视觉构建重构，3B 前置条件（不透明覆盖≥25%）不满足，均记录未实施。详见统一报告第 8、9 节。
- 多小框 ROI 已落地（`qm_blur_roi`，最多 3 框）：真旁观场景（聊天+自由视角条+MOTD）GpuFrame trim 1536→834µs；模糊开启测量仍须用纯净通道（子区开+模糊在旁观场景会损毁 trace）；旁观切换须客户端 `say "/spec"`，服务器控制台 `spec` 无效（ClientId=-1）。监控调试图表已补毛玻璃。实体层补测：ov50 时 blend_off 因 Alpha=0.5 自动失效（正确）；ov100 纯实体 Frame ~446µs、分区仅 28%；entities tileset 不透明覆盖 0%，3A/3B 在实体模式下同样无收益。详见统一报告第 13、14 节。

## 帧结构计数：开关效应在噪声内（P3 实测，2026-12-12）

- 基线 vs `cl_text_entities=0` 两张回放帧（`convert` XML 数 chunk）：DrawIndexed 734/735、BindPipeline 295/299、BindDescriptorSets 626/624、PushConstants 1423/1426、RenderPass 8/8——差异 ±0.5% 即帧间噪声，实体文字层对提交结构无可测贡献。
- 能数出结构、答不了时间：定位“哪一帧变慢”走上方 Tracy 时间线章节。两帧 XML 原件与 `.rdc` 在 `tmp/p3/`（临时区，可清理后重抓）。

## 图层 A/B：阶段行口径测不出层开销（P2 实测，2026-12-12）

- 四轮同负载对比（基线 283 行 / 关实体文字 316 行 / 关背景瓦片 306 行 / 关 HUD 261 行）：关掉图层后行数没有干净下降，关实体文字反而多——阈值过滤的事件计数受轮间启动抖动主导，±10% 是噪声不是效应。
- 结论：层开销要用**结构计数**比（RenderDoc 的 draw call 数/管线切换），不能用阶段行数差。要点见 `references/renderdoc.md` 读帧清单第 1、2 条。

## zoom 基线曲线（P1 实测，2026-12-12）

- 五档（0/5/10/15/20）各一轮 20s 回放：阶段行中位均在 0.002–0.005ms，最大值每档都有 160–196ms 的启动残余（`loop_total`/`connected_total` 等，非 zoom 本身）；剔除 `video_modes_prewarm` 后仍有启动段污染，比较 zoom 时只看中位与行数，不看最大值。
- 行数异常：zoom 10 为 479 行，其余各档约 257 行——单轮样本下这更像“该档录到的阶段事件更多”而非性能差异，未经重复验证不要引用为结论。
- `qm_perf` 记的是**阶段耗时**不是帧时间；“某 zoom 档帧率”这类问题要用帧间隔数据（RenderDoc 帧号差或 Tracy），阶段行分布答不了。聚合脚本：`qmclient_scripts/runtime_diagnostics/zoom_curve.py`（回读 perf 日志逐行重算，剔除启动段）。

## 后台窗口帧率天花板（2026-12-12 实测，极易误读）

- 脚手架窗口在后台（无焦点）：主循环走非激活节拍——本地代码 `qm_background_refresh_mode` 默认 0=跟随显示器刷新率（`client.cpp:5991` 的 `QmResolveBackgroundRefreshRate`），上游对应 `cl_refresh_rate_inactive` 默认 120。实测同场景（回放、8s 抓取窗）：默认模式 1773 帧≈127fps；改 `qm_background_refresh_mode 2`（不限）382735 帧≈28700 loop/s。**1700 多帧是节拍上限不是性能**；拿它跟前台专注窗口（不限速）的 3000fps 比是口径错误。
- 要测真实帧率上限：后台跑批必须显式 `qm_background_refresh_mode 2`（并在报告条件里注明）；或前台窗口人工测。FrameMark 数的是主循环迭代次数，不限速时含忙等迭代，与呈现帧率不是一回事，引用时注明口径。
- 1200→3000fps 归因（不限速回放）：呈现速率 ~1400/s 由 GPU 填充卡住（Update 15.9µs / Swap 4.4µs / VkPresent 等待 90µs）；关 HUD、`gfx_asyncrender_old 0`、换 OpenGL 均无效（实测排除）；降分辨率 640×360 速率 ×3.1。翻倍需砍约一半像素工作量（分辨率/后处理 pass），微优化（管线绑定去重）天花板不够；先用 Tracy Vulkan GPU 区量 per-pass 再定点。

## 常见误读

- 以为 `renderdoccmd inject` 能注入已运行的客户端：2026-12-12 本机实测该路径未挂上钩子（无 `.rdc` 产出），脚本改走 capture 启动路径；细节与实测结论见 `references/renderdoc.md`。

- 把微基准的某个 case 变快说成“帧率提升了”——没有帧级证据不能这么说。
- 用单张 RenderDoc 抓帧推断稳态帧率——只能证明那一帧的提交结构。
- 把自动选取的上一份 `qm_perf` 日志当严格对比——那只是趋势参考，必须同条件重采。
