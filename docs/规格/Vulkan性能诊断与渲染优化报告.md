Swapchain 物理分辨率: 3840×2160（GPU 口径测量一律显式锁定 `gfx_screen_width/height` 并以启动日志 `physical=3840x2160` 核验；早期 2048×1152 窗口口径已作废，见第 6 节）

# Vulkan 性能诊断与渲染优化报告（唯一现行报告）

状态：现行，持续增补。后续诊断/优化结论一律追加本文件章节，不再新开报告文件。

合并来源（本文档建立时已并入并删除旧文件，git 历史可回溯）：

- `2026-12-12-Vulkan性能诊断指南.md`（指南与实测附录）
- `2026-12-12-运行时诊断剩余规划.md`（P1–P5 规划与执行结果）
- `2026-12-12-渲染性能可视化报告.html`（图表数据与上游分析要点）
- `2026-12-13-GPU三步体检与归因报告.md`
- `2026-12-13-GPU子区下钻与ROI评估报告.md`
- `2026-12-13-GPU核验与精准定位报告.md`
- `2026-12-13-第一刀背景模糊单ROI包围盒报告.md`
- `2026-12-13-第二刀缺口与BgQuad审计及第三刀阶段0报告.md`

## 统一测量口径（硬约束）

- 不限帧（`qm_background_refresh_mode 2`）+ 同一固定回放（`pumpl_stress.demo`，play 后 10s 起录）+ P0 时钟同步核验（2730–2745MHz、88–121W）；每 GPU 区同时报单次均值与每帧摊销，汇总用 99% trim 均摊。
- 物理分辨率锁定 3840×2160 并核验启动日志 `physical=`；窗口化启动（`gfx_fullscreen 0`），测量期杀残留进程并避开 8086 TIME_WAIT。
- 硬约束：不降分辨率、不降画质（画质取舍即负优化）；背景 pacing（`qm_background_refresh_mode`）必须随每轮条件记录，引用帧数必须注明口径。FrameMark 计数为不限速主循环迭代（含忙等），不是呈现 FPS。
- 原始痕迹统一在 `tmp/`（`*.tracy`、`run-*`、`c1vis_*`、`c2vis_*` 等），提交索引见附录。

## 1. 诊断基建与工具选型

三条观察路径（按成本选）：

1. **轻量常驻**：`qm_perf 1` 帧日志（`dumps/QmClient_Perf/qm_perf_<ts>.log`）。阈值过滤的阶段统计，只能回答"哪类帧卡"，不能当帧时间分布（见第 2 节教训）。
2. **CPU 微基准**：`src/test/benchmark/` + `qmclient_scripts/benchmark/run.py`（默认重复 10 次、预热 0.2s）。回答纯 CPU 热路径量级；地图加载（`BM_MapLoadLayersCollision`）与物理碰撞（`BM_CharacterCoreTick`、`BM_CollisionIntersectLine`）已补齐。微基准不证明帧耗时与实机流畅度。
3. **抓帧/时间线**：RenderDoc（Windows/Linux GPU 抓帧；macOS 无 Vulkan 抓帧，用 Instruments/Metal）+ Tracy（CPU/GPU 时间线）。

平台工具矩阵与 RenderDoc 细则见 `.agents/skills/qmclient-runtime-diagnostics/`（SKILL.md + references/renderdoc.md）；平台原生工具：Windows 为 Nsight/PIX，Linux 以 RenderDoc 为主力。

运行记录要求：任一运行时结论必须记录操作路径、客户端版本、renderer、窗口模式与分辨率、刷新率、UI scale、采样时长与方式；只有同条件操作可互比。

### 1.1 运行时诊断脚本与夹具

- 脚本 `qmclient_scripts/runtime_diagnostics/run.py`：connect / demo 回放 / `--set` 配置 A/B / `--zoom-cycle` 相位采样 / `--inject-chat` / `--renderdoc` 抓帧。进程管理复用 integration 脚手架；测试构建必须用 `cmake-build-fast-process-tests`（isolated storage），普通构建目录会弹 Storage Error 对话框。
- 夹具 `qmclient_scripts/integration/fixtures/pumpl_stress.demo`：用户实录 demo 的字节级裁剪版（t+40s 起尾段，策略见同目录 README），多人同屏、约 20s。移动负载只认真实回放，不脚本捏造输入。
- RenderDoc 抓帧已验证路径：`renderdoccmd capture` 启动第二客户端 + SendInput 合成 F12（40 字节 INPUT 布局、按住约 0.5s）；`inject` 对已运行客户端在本机无效（仅日志无文件）。抓帧后杀 wrapper 会孤儿化子客户端，须按 PID 清理。缩略图固定 2048×1152，不可作分辨率证据。

### 1.2 Tracy 集成（构建开关 + 运行时门控 + GPU 区）

- 构建开关 `QMCLIENT_ENABLE_TRACY`（默认关，CI 默认关）：FetchContent 拉 Tracy v0.15.0（`TRACY_ENABLE ON` 必须开，否则客户端库缺类型整编失败），链接 `engine-gfx` 与 `game-client`。运行时开关 `qm_tracy`（默认 0）：关时 ScopedZone 也不构造，近零开销。与 `qm_perf` 并存、职责不同（时间线定位 vs 阶段统计）。
- 版本纪律：客户端库与 `tracy-capture`/`tracy-csvexport`（scoop 0.15.0）必须同大版本，0.11×0.15 实测协议拒绝。
- CPU 区：主循环 FrameMark、`GraphicsSwap`、`GameClientUpdate`、`GameClientRender`、`VkPresent`。区名避开 Tracy `FrameMark` 宏冲突（本地叫 `MarkFrame` 转发）。
- GPU 区（`qm_tracy_gpu.h`）：`GpuFrame`（跨 PrepareFrame/Execute 的成员作用域）、`GpuSwapPass`（flush lambda 内 RAII）、`GpuGaussianBlur`、`GpuRenderTarget`（跨 Begin/End 成员作用域）、`GpuCaptureBackbuffer`、`GpuMemoryUpload`。关键坑：`VkCtx::Collect()` 把 reset 查询录进命令缓冲，必须在 `vkEndCommandBuffer` 前调用；事后在 QueueSubmit 处调用会产出空 GPU 区。VkCtx 用 pool-0 借来的 scratch buffer 一次性创建后释放。
- 命令流子区标记：`CMD_TRACY_GPU_MARKER` 生产端 `CGraphics_Threaded::TracyGpuMarker`（虚接口，OpenGL 空转），按渲染命令调度、由 `GetGraphicCommandBuffer` 落在当前执行缓冲、每调用点静态 `SourceLocationData`（实例成员会被按指针去重读到悬空数据，实测出 `???` 乱名）。测量期强制单线程录制（`qm_tracy_force_single_thread` 默认 1）与子区开关（`qm_tracy_gpu_zones`）：线程池复用会使区栈跨线程错配并写坏 trace（csvexport 崩溃）。
- 首轮实测（demo 回放 8s）：1765 帧/5346 区，GraphicsSwap 均值 7.4µs、GameClientUpdate 125µs（max 5.1ms）、VkPresent 218µs；同轮 qm_perf 215 行互证。2/1763 帧 >2ms，最大帧在启动后 3.49s，判定为加载尾巴，无稳态周期性 Update 卡顿证据。

## 2. 早期基线：P1–P4 与单帧结构计数（2026-12-12）

规划 P1（zoom 曲线）/P2（图层 A/B）/P3（帧结构）/P4（Tracy）已全部完成，P5（聊天压力放大）明确跳过。三条总判断：

- **qm_perf 阶段行答不出贵在哪**：zoom 0/5/10/15/20 五档中位分别为 0.004/0.004/0.002/0.005/0.004ms，p95 4.7/4.1/1.0/4.5/5.3ms，最大值 160–196ms 全为启动残余；zoom10 行数 479 vs 其余约 257 为单轮噪声。图层 A/B 行数：基线 283 / 关实体文字 316 / 关背景瓦片 306 / 关 HUD 261（数字行口径）——关层后无干净下降，判定为启动抖动 ±10%。教训沉淀：阶段行计数是阈值事件计数，不是帧时间；行数差不可归因层/zoom 成本。
- **单帧结构计数答不出层成本**：基线 vs `cl_text_entities=0` 两帧——DrawIndexed 734/735、BindPipeline 295/299、BindDescriptorSets 626/624、PushConstants 1423/1426、RenderPass 8/8，差异在 ±0.5% 噪声内。实体文字层对提交结构无可测贡献。
- 时间类问题必须用 Tracy 时间线（第 1.2 节），不要继续堆抓帧样本。抓帧统计只看计数类指标，不取时间数字当生产帧耗时。

上游对照（ddnet/ddnet，已合并 PR）：单帧 BindPipeline 295 次、BindDescriptorSets 626 次是 Vulkan 路径唯一可数结构成本（OpenGL 靠驱动状态机不可见）；上游 #12272 瓦片行合并单 draw 本地已含，#13072/#12542/#12397 为已落地项；#11519 仅改 Windows 构建期默认，运行时默认仍 Vulkan，与本地一致。QmUi 每帧重排（本地独有）经验证在 GameClientUpdate 内（中位约 90µs），不是 GPU 大头。

## 3. 帧率口径纠正与 1200→3000fps 归因（2026-12-12）

- 口径纠正：1765 帧/14.3s≈123fps 是后台窗口节拍上限（`qm_background_refresh_mode` 0=跟随显示器；上游 `cl_refresh_rate_inactive` 默认 120），非性能。改不限（mode 2）同场景 8s 录得 382735 次 FrameMark（约 2.9 万 loop/s）。引用帧数必须注明模式。
- 不限速回放归因（2048×1152 窗口时代，数字仅作排除法证据）：呈现速率约 1400/s 是 GPU 侧上限而非 CPU（GameClientUpdate 均值 15.9µs、GraphicsSwap 4.4µs、VkPresent 90µs 含队列等待）。已排除假杠杆：`cl_showhud 0`（无变化）、`gfx_asyncrender_old 0`（GraphicsSwap 反升至 769µs，负优化）、换 OpenGL 后端（无变化）。当时"有效杠杆只有降像素量"的结论受零画质损失约束作废，改为第 4 节起的实测归因路线。
- 呈现模式 A/B（`gfx_vulkan_present_mode` FIFO vs MAILBOX，trim 均值）：VkPresent 47.7µs vs 179µs，Update/Swap 无实质差；后台窗口无背压、输入延迟不可测，维持 auto 默认不改。

## 4. GPU 三步体检（2026-12-13，2048×1152/240Hz 时代口径，后被第 6 节 4K 口径取代）

前提：严禁降分辨率/降画质，本步只量测定位。

基础体检：压测期 P0 2730–2745MHz（88–99W），615MHz 采样为启动间隙——不是降频假象；swapchain fsaa selected=1、multisample=0——无 MSAA；格式 8 位 UNORM（swapchain B8G8R8A8 优先 SRGB_NONLINEAR，离屏 RT 经 `RenderTargetReadbackFormat()` 为 R8G8B8A8）。先前"288GB/s 带宽墙"与 5060/5090 升级估算作废：9MB 帧缓冲驻留 32MB L2，ROP 1 遍理论约 19µs（48 ROP≈121.7 GPixel/s）。

模糊链解剖：首个半透明面板每帧触发一次捕获背板到半分辨率源 + DualKawase 3 级（6 次 RT 往返），同帧后续面板复用（`m_GaussianBlurPreparedFrame` 去重）。240Hz 限速 6s 实测：GpuFrame 852µs、GpuSwapPass 387µs（660µs/帧摊销，部分帧双 flush）、RenderTarget 122µs/帧、Blur 101µs/帧、Capture 62µs/帧（仅模糊帧）。

SwapPass A/B（240Hz）：基线（模糊开）Frame 812/SwapPass 385µs；关模糊 650/650µs；关背景瓦片层 737/359µs（瓦片约 26µs）；关 HUD 781/369µs（约 16µs）；zoom 0 vs 20（关模糊）605 vs 618µs。

**本节三处算账错误（必须连同纠正一起读，第 5 节已订正）**：① 模糊触发率应为 70.5%（1714 捕获/2431 帧）而非 42%（误用 flush 总数作分母）；② 无 270µs 独立间隙——"关模糊总量守恒、时间转移"是误读，模糊帧把 SwapPass 劈成两段，关模糊后两段合一，整帧净省约 160–200µs；③ zoom 不敏感只排除顶点瓶颈，不排除 overdraw/fragment 固定成本。

## 5. 子区下钻与 ROI 评估（订正版，2026-12-13）

命令流标记五区（Background/TileLayers/Entities/TextUi/QmUiOther 按组件身份切换），关模糊、不限帧、强制单线程录制，8s 全帧完整五区：

| 区 | 单次均值 | 每帧摊销 | 占 SwapPass |
|---|---|---|---|
| GpuSwapPass 总 | 317µs | 317µs | 100% |
| GpuZoneTileLayers | 140.5µs | 280.8µs | 88.6% |
| GpuZoneEntities | 6.9µs | 7.0µs | 2.2% |
| GpuZoneTextUi | 1.3µs | 1.0µs | 0.3% |
| Background / QmUiOther | ~1µs | ~0 | ~0% |
| 五区覆盖率 | | | 92.4% ≥ 90% |

结论：瓦片层（背景+前景）占主通道 88.6%，与"关背景瓦片层只省 26µs"矛盾点已解——成本在两层瓦片绘制本身（填充+采样+混合），不在开关本身。Entities/TextUi/QmUi 合计 <3%。

注：317µs 一行后来查明为未锁窗口的口径漂移（实际约 2048×1152），不可与 4K 数字直接比，见第 6 节任务 1；占比结论不受影响。

ROI 评估（初版口径有误，已由第 6 节任务 3 取代）：当时测得面板并集仅占屏 0.02%、典型矩形 43×7px——这是把 QmUi 虚拟坐标（`QmUiVirtualScreenHeight=600/scale`，16:9 时 1067×600）误当物理像素。正确物理口径见第 6 节：并集包围盒 3.5–3.8%，单 ROI 包围盒仍成立但收益量级按第 7 节实测为准。

## 6. 4K 核验三项（2026-12-13，锁定 3840×2160）

任务 1（650→317µs 之谜）：**口径漂移（未锁窗口分辨率），不是多线程**。4K 锁定后基线约 648µs 与首轮同量级；同口径 A/B：多线程 SwapPass 均值 623.2µs vs 强制单线程 582.6µs（差约 7%），多线程二级缓冲拆分不吃翻倍开销。由此确立硬口径：启动日志打印 `physical=WxH`，测量一律显式锁尺寸；多线程+标记会写坏 trace，标记测量必须单线程。

任务 2（TileLayers 四分，4K 关模糊单线程）：

| 区 | 每帧摊销 | 占 TileLayers |
|---|---|---|
| GpuZoneTileLayers | 456.2µs | 100% |
| GpuZoneBgQuad | 252.9µs | 55.4% |
| GpuZoneFgTile | 204.0µs | 44.7% |
| GpuZoneBgTile | 0.2µs | ~0% |
| GpuZoneFgQuad | 0 事件 | — |

四子区覆盖 100%。RenderDoc 4K 游戏帧结构：164× DrawIndexed、9432 索引、49× BindPipeline、226× PushConstants（XML 无逐 draw GPU 时长，需 Python API，本机不可用，记为工具缺口）。

任务 3（模糊调用者与物理 ROI）：`qm_blur_roi_probe` 把 Rect 经屏幕映射换物理像素，调用者按返回地址 RVA + llvm-symbolizer 离线解析（进程内 DbgHelp 符号化多次失败，RVA 法为最终手段）。结论：Chat 气泡（`chat.cpp:4811`）占 88%（7009/7924），稳态 1.53 次/帧；关 HUD 仍触发是因为 Chat 不受 `cl_showhud` 控制（"漏网"点）。物理面积和 3.4–3.7%、并集包围盒 3.5–3.8%，面板聚集聊天区，单 ROI 包围盒成立。此前 0.02% 为虚拟坐标误算（第 5 节）。

## 7. 第一刀：背景模糊单 ROI 包围盒（已落地，提交 `865f230baf`）

硬约束回顾：零画质损失；预声明并集、核半径 padding + 对齐、Clamp 到屏幕、显式防黑边、>50% 全屏回退；接受标准为同帧前后截图 + 性能表 + 双构建门禁。

误触发排查：`chat.cpp:4811` 气泡绘制点前置条件完备（空文本不产生 `m_BackgroundRect`、上游 `AnimAlpha>0.001` 过滤、绘制处验 alpha>0），稳态 1.53 次/帧均为真实可见气泡，**无误触发可删**。

实现要点（含踩坑记录）：

- 预声明：聊天绘制循环按真实 `BubbleRect` 在绘制点累积本帧并集（`CUi::DeclareGaussianBlurRoi`，虚拟坐标），帧滚动时在声明时刻（UI 映射上下文仍有效）就地换算物理像素并冻结为下一帧预测区；边界单独换算会错位（实测落在屏幕中部）。
- 局部捕获：`CaptureBackbufferToRenderTarget` 新增源子矩形（物理像素），能力位 `IsRoiBackbufferCaptureSupported()` 仅 Vulkan 发布（`SupportsBackbufferCapture()`），线程层在无能力位时强制全屏，其他后端零行为变化。目标按 ROI 半分辨率创建、blit 逐像素对应——不存在"整图纹理+视口裁剪"，故任务书的 shader UV clamp 条款不适用，等价性由捕获范围证明；padding 保证模糊核支撑在目标内。
- Padding/对齐：非对称（左 64/右 1024/上 256/下 64，聊天左下锚定、新气泡向右上生长）后向外对齐 512px 粗分桶（偏差说明：16px 改 512px，尺寸稳定性优先）并 Clamp；ROI >50% 屏幕直接全屏。
- 安全兜底与缓存池：绘制点发现面板超出已备 ROI → 目标集退役进缓存（句柄转移）、本帧强制全屏重备，只切换不销毁。帧中销毁 RT 含 DeviceWaitIdle（实测卡帧 +350µs）且会写坏 Tracy 区——目标集按 (w,h,dest,mode) 缓存复用、上限 16。曾修复"缓存命中仍无条件新建临时目标致显存泄漏耗尽"bug。
- 范围边界：demo 无计分板等 HUD 面板，模糊源只有聊天气泡，ROI 按聊天区锚定成立；实机 HUD 面板不预声明，落在 ROI 外走全屏回退（画质正确、不加速），>50% 全屏逻辑与原版一致，菜单/控制台场景仍需实机人工复核。

4K 前后对比（不限帧，`pumpl_stress.demo`，play+10s 起录 8s，`qm_tracy_gpu_zones 0` 纯净通道，P0 核验）：

| 区 | 全屏 | ROI | 变化 |
|---|---|---|---|
| GpuFrame 中位 | 589.8µs | 474.1µs | −116µs |
| GpuFrame trim 均摊 | 696.9µs | 557.5µs | −139µs |
| GpuSwapPass trim | 532.9µs | 510.9µs | −22µs |
| GpuCaptureBackbuffer trim | 52.4µs | 6.6µs | −46µs |
| GpuGaussianBlur | 72.8µs | 19.0µs | −54µs |
| GpuRenderTarget | 76.0µs | 21.8µs | −54µs |

稳态回退 0 次、CPU 无回归。画质：RenderDoc 4K 抓帧开/关各一帧人工核验，无黑边/渗色/裁切；局限是两帧非同一时刻，像素级 diff 不可行。验证：Tracy ON/OFF 双路径编译通过（仅既有 C4805 警告），gate quick 通过；`qm_blur_roi`（默认 1）可关回全屏 A/B。遗留：GPU 子区开启时 ROI 抓帧仍会损毁 trace（`Frames: 2, Zones: 0`），根因已收窄到区内 RT 销毁触发中途提交，边界预备已规避，ROI A/B 暂用 zones-off 通道——列入后续。

## 8. 第二刀：缺口归因、BgQuad 审计与关混合（已落地，提交 `05b1cb9598`）

阶段 A（4K 关模糊基线）：GpuFrame/GpuSwapPass trim 619.4µs 分解——TileLayers 约 405µs（BgQuad 221–231 + FgTile 160–166 + BgTile 0.4）、Entities 约 13µs、TextUi 2.2µs、Hud 0µs（demo 无 HUD 面板，实测坐实）、未分区组件（诊断期临时兜底区）17.5µs、QmUiOther/Background ≈0；Clear 实验（主通道改 TON'T_CARE 对比）≈2µs、Store 实验（storeOp 改 DONT_CARE 对比）≈0µs——清屏/回写在 L2 内近乎免费，LOAD_OP_DONT_CARE 不做（需新增通道变体换约 2µs）。直接分区覆盖率 75%（464.5/619.4），未达 95% 目标；区外残差约 155µs 定性为 pass 内组件标记外间隙（pass 开始→首标记、组件间隙、末组件→pass 结束，含次级命令缓冲切换），PreUi/PostUi 实测≈0。逐项再分解需 per-draw GPU 计数（RenderDoc Python API 本机不可用），记为工具项，不阻塞区内可测的阶段 B。

BgQuad 逐层审计（背景通道，诊断日志测后移除）：

| group/layer | quad 数 | 顶点 Alpha | 位置包络 | 颜色包络 | 纹理 | 备注 |
|---|---|---|---|---|---|---|
| 0/0 | 1 | 255 | 无 | 无 | 无（image=-1） | bounds −800,−546..800,539 全屏 |
| 1/0 | 1 | 255 | 无 | 无 | 无（image=-1） | bounds −800,−531..781,538 全屏 |
| 2/0 | 1 | 255 | 无 | 无 | 无（image=1，视觉未纹理化） | 小 quad，远离本段视野 |
| 2/1、2/2 | 各 1 | 255 | 无 | 无 | 无（视觉未纹理化） | 同上 |
| 3/0 | 1 | 30 | 无 | 无 | 无（image=4） | 半透明覆盖层 |
| 4/0 | 209 | 255 | 103 个 | 无 | 无（image=0，视觉未纹理化） | bounds −551,−491..2748,−263 |

阶段 B：底部两层（group0/1）为全屏单 quad 纯色不透明层，混合恒等替换，关混合画质零损。实现：`CRenderLayerQuads::AllQuadsOpaqueNoTexture()` 懒计算一次（`m_Image<0` 且视觉未纹理化、全部 quad 顶点 Alpha==255、无颜色包络含分组簇），渲染时仅常规背景/前景通道、`Alpha==1`、非预览才 `BlendNone` 包裹并恢复 `BlendNormal`；开关 `qm_quad_blend_off`（默认 1，console-only）。

同构建 A/B（trim 均摊 µs/帧）：GpuSwapPass 604.8（OFF）→560.0（ON），−44.8（−7.4%）；BgQuad 区 224.6→202.1。小测量通道（`qm_tracy_gpu_zones 0`，多线程录制）与单线程通道差约 7%（第 6 节任务 1），跨通道比较须注明。画质：RenderDoc 4K 抓帧开/关各一帧，背景纯色区一致无色差。诊断临时标记（Components/PreUi/PostUi/Other 测量区、逐层审计日志、Clear/Store 实验）已全部移除；永久保留诊断区 Hud 与 Other 兜底。

## 9. 第三刀阶段 0 审计：FgTile 分桶判定（数据留档，未实施）

方法：离线解析 demo 内嵌地图（datafile 小端格式解析一次性脚本，`tmp/audit_map2.py`，未入库）+ 客户端图层审计日志（测后移除）。

图层构成：拆分事件 2.02/帧来自 group3 瓦片层 3–8（前景通道渲染全部美术瓦片层）；背景通道仅层 0/1（非空瓦片合计 113），故 BgTile≈0。全部图层走缓冲路径；即时路径（NoTileBuffer）已按地图 `TILEFLAG_OPAQUE` 分 Opaque（BlendNone）/Transparent 两遍，缓冲路径单遍不分桶。

Tileset 分类（64px 格，Alpha 全 0=空/全 255=不透明/其余=半透明）：grass_ravie_white 不透明 2/225、半透明 25、空 198；amazing_freeze 不透明 1/256。图层实际用量：grass 层（162547 非空瓦片）半透明 154019（94.7%）、空类 8528（5.2%，Alpha 全 0 但索引非零）、不透明类 **0**；freeze 主层（124898）不透明类 123964（99.2%）但图层颜色 Alpha=130<255，整层必须半透明。

判定：

- **3A（Alpha 分桶）延期**：缓冲路径分桶需重构瓦片视觉构建（双索引缓冲+双绘制范围，含边框/叠加层），而参考图上可关混合覆盖≈0（grass 无不透明瓦片、freeze 层级 Alpha<255），空瓦片跳过上限约 grass 部分 5%（个位数 µs），收益 <10µs 与风险不成比例；留作独立重构任务，需带像素回归夹具。
- **3B（16 位 Early-Z 反向遮挡）跳过**：残余不透明屏幕覆盖实测≈0%（grass 不透明类为 0、freeze 层级 Alpha<255 不计入），未达 ≥25% 前置条件，按规则不做实验。

## 10. 关键数字时间线（汇总，全部注明口径）

| 时期 | 口径 | GpuFrame | SwapPass | 关键分区 |
|---|---|---|---|---|
| 2026-12-12 | 不限速回放 2048 窗口 | 798µs 均值 | 385µs | Blur 4%、RT 18%（含间隙误读，见第 4 节纠偏） |
| 2026-12-13 三步 | 240Hz 限速 6s | 852µs | 387µs（660 摊销） | Capture 62/帧；关模糊总帧 650µs |
| 2026-12-13 五区 | 不限帧未锁窗口 | — | 317µs（实 2048 级） | TileLayers 88.6%（占比有效） |
| 2026-12-13 4K 核验 | 4K 关模糊单线程 | 648.4µs | 648.4µs | BgQuad 252.9 + FgTile 204.0 |
| 2026-12-13 第二刀基线 | 4K 关模糊 | 619.4µs trim | 619.4µs trim | 残差 155µs；Clear≈2、Store≈0 |
| 第一刀后 | 4K 开模糊 ROI | 557.5µs trim | 510.9µs trim | Capture 6.6、Blur 19.0 |
| 第二刀后 | 4K 关模糊 blend-off | 559.9µs trim | 560.0µs trim | BgQuad 202.1（vs OFF 224.6 同构建） |
| 多框 ROI 后（旁观） | 4K 开模糊真旁观 | 833.8µs trim | 632.8µs trim | Capture 96.4、Blur 25.5（§13） |
| ov100 纯实体（demo） | 4K 关模糊 | ~446µs | ~446µs | 分区仅 28%，残差待工具（§14） |

跨口径数字不可直接相减（分辨率/限速/通道不同），表中 317µs 等为漂移口径已标注。

## 11. 复现方法与已踩坑清单

复现一轮 GPU 口径测量：

1. 构建：`cmake-build-fast-process-tests`（`QMCLIENT_ENABLE_TRACY=ON`），目标 `game-client`，经 `cmake-windows.cmd`；先杀残留 DDNet/tracy-capture 并睡 2s 避 8086 TIME_WAIT。
2. 客户端参数：`gfx_backend Vulkan`、`gfx_fullscreen 0`、`gfx_screen_width 3840`、`gfx_screen_height 2160`、`qm_tracy 1`、`qm_background_refresh_mode 2`、`qm_gaussian_blur 0|1`、`cl_download_skins 0`、关模糊对照时加 `qm_quad_blend_off`。`play "demos/pumpl_stress.demo"`（夹具拷入隔离 tmp 工作区 `demos/`），等 10s 后 `tracy-capture -s 8`，`tracy-csvexport -g` 聚合（999 分位 trim、除以帧数得每帧摊销）。
3. 核验：启动日志 `physical=3840x2160`、`nvidia-smi` P0 2730MHz 同步采样；抓帧超时先查构建缓存 `QMCLIENT_ENABLE_TRACY` 是否 OFF（客户端不监听 8086 时不要怀疑新区代码）。

已踩坑（按排查成本排序）：

- Tracy GPU 区为空：`Collect()` 必须在 `vkEndCommandBuffer` 前；单线程录制强制开关防区栈错配写坏 trace；多线程+标记时 csvexport 崩溃（rc 3221226505）。
- 帧中销毁渲染目标触发 DeviceWaitIdle/中途提交：卡帧 +350µs 且损毁 trace；一切切换只退役进缓存。
- 窗口未锁分辨率导致 2× 数字漂移（317µs 之谜）；启动日志打印 `physical=` 后杜绝。
- 虚拟坐标当物理像素：QmUi 的 `CUIRect` 是 1067×600 虚拟空间，物理换算必须在声明时刻经当前屏幕映射做。
- RenderDoc：`inject` 对运行中客户端无效；F12 必须是真实异步键态（SendInput 40 字节 INPUT、按住约 0.5s，PostMessage 只入队无效）；缩略图恒为 2048×1152 非证据；XML 无逐 draw GPU 时长。
- 阶段行计数（qm_perf）不是帧时间；单帧计数答结构不答时间；微基准不证明帧耗时。
- 构建缓存陷阱：目标名是 `game-client/game-server`（非 DDNet-Server）；Tracy 版本必须同大版本；`TRACY_ENABLE` 关时整编失败。
- JSON 解析：gtest 输出 `time` 为 `"0.065s"` 字符串、`classname` 为 suite 名（测试耗时通道已按此实现）；llvm-cov 导出须读 `entry["summary"]`。

## 12. 未决项与后续

- 区外残差约 155µs/帧的逐项分解：需 per-draw GPU 计数（RenderDoc Python API 或 Nsight，本机 renderdoccmd 无 python 子命令）——工具项。
- 第一刀实机复核：菜单/控制台全屏模糊面板、屏幕边缘气泡（demo 无 HUD 面板，走全屏回退路径需人工验收）；GPU 子区开启时的 ROI 抓帧损毁问题（区内 RT 销毁触发中途提交，通道层待根治）。
- 缓冲路径瓦片 Alpha 分桶重构（3A 延期项）：需双索引缓冲 + 像素回归夹具，参考图预期收益 <10µs，优先级低于残差工具链。
- 呈现模式输入延迟、QmUi 重排预算深挖：维持现状（无证据不改默认）。
- CI 首跑验证（`coverage.yml`、`build.yml` 分片任务）仍待真实跑一轮确认产物布局（与本报告无关的历史事项）。

## 13. 多小框 ROI 升级：多角落 HUD 不再打穿单 ROI（2026-12-13，提交 `8a5d241bc1`）

本节口径：4K（启动日志 physical=3840x2160）+ 不限帧 + P0 2730MHz 同步核验 + 固定回放/真实服务器旁观段；模糊开启场景走纯净通道（`qm_tracy_gpu_zones 0`，理由见本节末尾遗留项）。

### 13.1 `RenderGaussianBlur` 调用方审计（游戏内 + 旁观）

常驻/半常驻（会触发捕获链）：聊天气泡（`chat.cpp:4813`，稳态第一大头）、旁观 Free-View 条（`hud.cpp` RenderSpectatorHud）、旁观面板（`spectator.cpp:735`）、MOTD 面板（`motd.cpp:94`，加入服务器时显示）、计分/队伍框（`hud.cpp:1530/1711`）、冻结计数 HUD（`hud.cpp:2395`）、按键状态（`hud.cpp:6276`）、本地时间（`hud.cpp:7041`）、Gores 进度/棋盘类面板（`hud.cpp:7755/8003`）、监控调试图表（本次新增，见 §13.3）。瞬态：控制台（`console.cpp:1803`，顶栏）、表情轮盘（`emoticon.cpp:442`）、各级弹窗/菜单卡片（`ui_popups.cpp`、`ui_rect.cpp`、`QmUi/*`、`bind_settings`、`cfg_editor_ui`、`mobile_spectator`、IME 候选窗）。另发现帧率监控面板此前只画纯色表面、完全没走毛玻璃（评审指出后本次补上）。

### 13.2 双重计算证据（改造前）

真旁观场景（左下聊天 + 右下自由视角条 + 正中 MOTD 面板），旧单 ROI 代码 4K 不限帧：GpuFrame trim 1535.7µs（中位 1868.8µs，约 535fps —— 与实机"静止掉数百帧"一致）；CaptureBackbuffer 1.96 次/帧、每帧摊销 351.7µs；GaussianBlur 11.7 次/帧、117.1µs。即每帧先按聊天小 ROI 捕获模糊一遍，画到框外面板时整集退役回退全屏再捕获模糊一遍（2 套金字塔/帧）。

### 13.3 实现要点

- **声明内置**：`RenderGaussianBlur` 入口在通过绘制守卫后就地声明自身矩形（换物理像素入列表，超 32 个折叠为并集保界）；帧滚动冻结为上帧列表。聊天处原显式声明删除（等价，由内置覆盖）。所有调用方（含监控面板新增调用）自动参与预判，不再逐点接线。
- **多框解析**：上帧每个声明矩形按第一刀规则成框（非对称 padding 左64/右1024/上256/下64 + 512 分桶 + 钳位屏幕），重叠合并，超 3 框按最近间隙合并；任一框或总面积 >50% 屏 → 整帧统一全屏单集路径。
- **边界一次备齐**：捕获必须在任何面板画上背板前完成，故边界/首面板时把全部框目标集一次性捕获+模糊好（复用缓存池按尺寸命中、只退役不销毁；上限 16 集淘汰最旧）；绘制时按物理矩形包含关系选框，用框相对 UV。面板落所有框外（未预声明路径的首现帧）仍走全屏回退；稳态声明覆盖后回退计数为 0（诊断日志核验：稳态 2 框、回退日志 0 条，已移除诊断代码）。
- **监控面板补模糊**：`CQmMonitoring::RenderHud` 在面板底绘制前调用 `RenderGaussianBlur`（同矩形/圆角），自动声明进入聚类；模糊关闭时内部空转，行为不变。
- 过渡帧说明：面板出现首帧、气泡堆生长冲出上帧框 padding、MOTD 显隐切换的当帧仍可能触发一次全屏回退（捕获均值被这些帧拉高），稳态零回退；消除同帧重复计算在稳态成立。

### 13.4 前后对比（真旁观 + 聊天注入，4K 不限帧，blur on，P0）

| 区（trim 每帧摊销 µs） | 改造前（单 ROI） | 多框 ROI | 变化 |
|---|---|---|---|
| GpuFrame | 1535.7（中位 1868.8） | 833.8（中位 370.7） | −702（−46%） |
| GpuSwapPass | 725.6 | 632.8 | −93 |
| GpuCaptureBackbuffer | 351.7（1.96 次/帧） | 96.4（0.29 次/帧*） | −255 |
| GpuGaussianBlur | 117.1（11.7 次/帧） | 25.5（1.7 次/帧） | −92 |
| GpuRenderTarget | 181.2 | 57.3 | −124 |

*捕获次数为含无面板帧的均摊（气泡间歇），每事件成本含过渡帧全屏捕获。时钟两侧均 2730MHz P0、91–98W。

测量纠正记录：初版旁观场景用服务器控制台 `spec <名>` 切换无效（`ConToggleSpec` 以调用方 ClientId 为目标，控制台为 -1 直接返回），实为游玩视角+MOTD 场景（该场景前后对照：Frame 764.2→578.4µs，1.93→0.62 捕获/帧，作为多面板副证）；改客户端 `say "/spec"` 后重测真旁观，前值经 stash 回退旧码同条件补测。

### 13.5 画质核验

RenderDoc 4K 抓帧缩略图人工核验：demo 聊天气泡模糊底色正常、无黑边/渗色/裁切；监控面板（top-right）毛玻璃底正常；ov50 实体层场景（§14）无实心穿帮。局限：控制台开关截图未取得（按键合成实验已按用户要求停止，不再发送输入；控制台走原全屏单集路径，逻辑未改动）、菜单/全屏面板 >50% 回退逻辑与第一刀一致未做同帧像素 diff、旁观条本帧截图未取得（其矩形经框包含关系与诊断日志确认覆盖）。Tracy ON/OFF 双编译、gate quick 通过；popup 测试全套 1117 通过、1 失败（`MusicWorldLyricsRenderer.PreviewFollowsTheCardAndRestoresTheMenuProjection`，经 stash 回退旧 ui 代码对照同为失败，系既存失败非本次引入）；模糊套件 36/36 通过。顺带修复第一刀改 `CaptureBackbufferToRenderTarget` 五参签名后测试替身（`icon_benchmark_graphics.h`、popup 模糊测试 mock）未同步的编译破损。

**后续订正（2026-12-14，提交 `0aa3d0102b`）**：用户实机指出右上监控面板仍无模糊。定位为多框绘制路径的纹理坐标约定错误：取样子窗口用了第一刀单 ROI 的 `1-v` 翻转公式，但子矩形捕获目标在 blit 时顶部翻转存入（dstOffsets），约定与全屏路径一致（不翻转），多框路径多翻了一次，取到框内上下镜像位置——监控面板框上部为纯色天空区时即全平无内容；聊天/旁观条框恰因背景多为纯色而未被察觉。已改为不翻转（与全屏路径一致），同条件 A/B 对照（面板透明度 0、近景、连抓两帧）：开模糊帧面板内为真实模糊内容（冰面边缘 smeared、随画面运动实时变化），模糊关闭为锐利原图。探针已移除，gate 与模糊套件 36/36 复检通过。

遗留：子区标记开启 + 模糊开启的旁观场景 trace 仍会损毁（`Frames: 2`/区均值荒谬，第一刀已记录），根因在区内目标创建/提交扰动区栈；模糊开启测量继续用纯净通道。

## 14. 实体层实战盲区补测与 3A 重评（2026-12-13，只测不改）

口径同 §13。矩阵：demo 场景 ov50/ov100 × 模糊开/关 × blend_off 开/关（纯净通道）+ 关模糊子区通道；真旁观场景（客户端 `say "/spec"` + 聊天注入，改造后代码）ov0/ov100 各测模糊开/关。原始 trace 在 `tmp/t2m-*.tracy`，汇总 `tmp/t2m-agg-all.json`。旁观场景相机位置在脚手架中不完全确定，运行间方差可达 ±100µs 级，下表旁观行仅作量级参考。

### 14.1 场景数据（trim 每帧摊销 µs）

demo 回放（Pumpl 同段，游玩视角）：

| 场景 | GpuFrame | SwapPass | Capture | Blur | 备注 |
|---|---|---|---|---|---|
| ov50 b1q1 | 885.3 | 831.8 | 7.2 | 18.8 | |
| ov50 b1q0 | 766.0 | 712.9 | 6.9 | 19.3 | blend 差为方差（见 §14.2） |
| ov50 b0q1 | 859.3 | 859.3 | — | — | |
| ov50 b0q0 | 802.3 | 802.3 | — | — | |
| ov100 b1q1 | 407.5 | 361.3 | 6.8 | 19.1 | |
| ov100 b1q0 | 408.9 | 368.7 | 6.5 | 18.6 | |
| ov100 b0q1 | 437.9 | 437.9 | — | — | 子区通道 445.6 |
| ov100 b0q0 | 371.6 | 371.6 | — | — | 子区通道 446.6 |

子区分布（关模糊 + 子区开启通道）：

| 场景 | Frame | TileLayers | BgQuad | FgTile | Entities | Hud | Other |
|---|---|---|---|---|---|---|---|
| ov50 | 817.0 | 615.1 | 342.4 | 253.7 | 12.8 | 0.0 | 19.6 |
| ov100 | 445.6 | 86.9 | 0.4 | 85.1 | 15.7 | 0.0 | 17.8 |
| 真旁观 ov0（改造后） | 1161.0 | 805.0 | 386.5 | 292.7 | 0.0 | 79.3 | 14.5 |
| 真旁观 ov100（改造后） | 927.6 | 180.0 | 8.6 | 180.2 | 0.0 | 117.5 | 14.1 |

（TileLayers 为容器区，与 FgTile/BgTile/BgQuad 子区嵌套，不可相加去重。）

真旁观头部数（改造后）：ov0 blur on Frame 833.8（§13）；ov100 blur on 813.9（Capture 61.8 / Blur 23.9）、blur off 800.0。

### 14.2 blend_off 透明度感知正确性

代码路径：Quad 层 Alpha = `Force ? 1 : (100 − EntityOverlayVal)/100`，关混合条件要求 `Alpha==1 && !Force && !PreviewOnly`。ov50 时 Alpha=0.5 自动回退正常混合；ov100 时 Alpha=0（且 DoRender 跳过非强制通道）；客户端调地图/图层透明度若经 EntityOverlayVal 同样生效。实测：ov50 两组 blend 开/关差在场景方差内（859.3 vs 802.3 关模糊、885.3 vs 766.0 开模糊，方向甚至不一致）；ov100 子区双通道 445.6 vs 446.6（差 0.2%，惰性确认）。画质：ov50 抓帧（blend_off 开）美术层半透明混合正确，无死实心穿帮/色差。结论：感知正确，自动回退成立。

### 14.3 纯实体层（ov100）瓶颈摸底

GpuFrame ~446µs（demo、关模糊）反而低于 ov0 基线 619µs——美术层 overdraw 大部分被跳过。已分区合计仅 ~125µs（28%）：最大单项 FgTile/TileLayers ~86µs（游戏图层瓦片绘制本身）、Entities 15.7µs、Other 17.8µs。剩余 ~320µs 在已分区外（pass 固定开销、ov100 下仍以 Alpha=0 绘制的缓冲瓦片层碎片、组件区外间隙，与第 8 节残差同源），逐项分解仍需 per-draw GPU 计数工具（缺口不变）。

### 14.4 Tileset 统计与 3A/3B 重评

离线解析（demo 内嵌地图 + `data/mapres/entities.png`）：entities tileset 256 格（64px）中纯不透明 0、半透明 141、纯透明空 115。游戏图层（实体模式唯一有内容图层，125965 非空瓦片）：半透明类 100%、不透明类 0、空类（索引非零但纹理全透明）0；地图内 `TILEFLAG_OPAQUE` 标记数亦为 0。Front/Switch/Tele 逻辑层非空瓦片为 0。屏幕面积占比（全图层口径）：不透明 0%、空块 0%、半透明 100%。

重评结论：3A 在纯实体层下同样无收益（可关混合的不透明覆盖为 0%，空块跳过为 0 块），延期维持；3B 前置条件（不透明覆盖 ≥25%）在实体层下亦为 0%，维持跳过。两刀在实体模式下的潜在收益均已排除，剩余大头是 ov100 区外残差与 FgTile 固定绘制成本，均需 per-draw 工具链或缓冲路径重构，不在本轮范围。

## 附录：提交与痕迹索引

本报告建立前相关提交（本地 `dyl_dev`，未推送）：运行时诊断 `39b683608e`、`f02a18cca9`、`e9ffcef1e8`、`281f7b4207`、`fe4682ceb8`；P1–P4 `29fe0d9268`、`4294193dcf`、`d42b761d6c`、`8aa0054d59`、`e148d3052f`；可视化/归因 `60a84175f0`、`6d9f8fceaa`、`a0a0885fe5`、`e2359214ff`、`51e55efb18`、`0bbc3f6a3b`；五区与订正 `eda0ade731`；4K 核验 `c7ef9b5d62`；第一刀 `865f230baf`；第二刀+第三刀审计 `05b1cb9598`；统一报告合并 `7ae4943f0e`；Zen 旁观条止血 `5ff99eb0c7`；多小框 ROI `8a5d241bc1`。

原始痕迹（tmp/，人工清理）：`c1l-{roi,full}.tracy`、`c1vis_{roi,full}/`、`c2*.tracy`、`c2-stageB*.tracy`、`c2vis_{on,off}/`、`subzones.tracy`、`t2-sub4k.tracy`、`p4-trace3.tracy`、`gpu-zones*.tracy`、`long60.tracy`；一次性离线解析脚本 `tmp/audit_map2.py`（未入库，逻辑已记入第 9 节）。

维护规则：新一轮诊断/优化的结论追加为新章节（顺延编号），并在本文件内标注口径、提交与痕迹路径；被后续数据推翻的旧结论保留原文并就地标注"已作废/订正见第 X 节"。
