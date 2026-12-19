---
name: qmclient-cpp-conventions
description: 修改或调试 QmClient C++ 时使用；提供 DDNet 命名、热路径、资源与线程约定，以及按风险读取的专项参考。
---

# QmClient C++ 约定

先读当前实现、直接调用点和相关测试。授权与兼容性边界遵循根 `AGENTS.md`。

新增或修改测试时先读 `src/test/AGENTS.md` 的「测试规则」；测试按单元、集成、端到端、冒烟、静态合同分层，运行时行为用外部断言，不用源码字符串或实现镜像。

## 风格与配置

- 遵循所在模块的 DDNet 风格，`src/base` 等区域沿用自身约定；不因通用现代 C++ 偏好改写已有模式。
- 局部变量、方法和类名沿用大驼峰；前缀包括 `m_` 成员、`g_` 全局、`s_` 静态、`p` 指针、`a` 固定数组、`v` 向量、`C` 类、`I` 接口。
- 枚举类按附近模式使用 `E...` 名称及大写枚举值；所有权和错误传播方式与模块一致。
- Qm 配置用 `qm_` / `Qm`；新增可翻译文本或配置说明时读取 `qmclient-i18n-workflow`，维护源与运行时产物分开。
- 抽函数、模板或 RAII 只在能解决当前问题且保持局部风格时引入；不要隐藏所有权转移。

## 实时路径

识别每帧、tick、玩家、实体、snapshot 和文本布局路径。检查新增的分配、字符串构造、排序扫描、`TextWidth`、配置写入、序列化和网络成本是否必要。

性能敏感职责尽可能保持模块化和可 benchmark 化，直接测量生产实现；相关路径优先复用 Google Benchmark，具体命令与证据由 `qmclient-verification-gate` 的 [性能参考](../qmclient-verification-gate/references/performance.md) 维护。静态可确认的正确性问题可以先修复，缺少可比实测时不宣称性能提升。

## UI 与配置

- 涉及 UI、布局、动画、组件交互或改动 `src/game/client/QmUi/` 时，先读 [UI 全局术语与组件规范](../../../docs/规格/UI全局术语与组件规范.md)，严格使用表内唯一代码入口；DDNet 原生 `ui.*` / 上游 `menus*` 保持原样。
- 在 `src/game/client/QmUi/` 新增、重构或废弃通用组件、布局原语、行级模式或 `ui_token::` 时，在同一次提交内按「标题（英文名）/ 一句话定义 / 唯一实现 / 禁止的反面写法」更新 UI 规范；职责相近组件补横向对比表。
- 优先复用 `src/game/client/QmUi/` 既有组件：胶囊页签 `CMenus::DoSegmentedChoice` / `ui_widget::CapsuleTabBar`、按钮、输入框、滚动区、卡片骨架；同一视觉件跨页复用同一组件，确有缺失再自绘。
- 固定宽高、魔数坐标收敛到全局自适应布局、溢出兜底与设计 Token；动画时长、阻尼、缓动与过渡走全局动画 Token 与通用过渡；容器纳入全局卡片体系。
- 二级菜单、弹窗、下拉框等组件完整自管生命周期：打开、互斥切换、点击外部/Esc 关闭、销毁清理；改动前核查既有契约防回归。检查长译文、缩放、窄视口和无内容时的尺寸适应与兜底。
- 新增或调整颜色前读 [UI 视觉分组与自定义边界](../../../docs/规格/2026-11-14-UI视觉分组与自定义边界.md)：同一视觉层只保留一份配置，选中色与活动态描边不单设配置，组件角色色放组件 token 命名空间；预览可直接操作的交互不再补等价表单控件。
- 未发布前不做 `cl_config_version` 迁移；删改配置项、枚举或预设索引时直接更新默认值、取值范围与 UI 顺序。
- 移动端是完整客户端，默认按普通客户端运行；观战端由 `qm_mobile_spectator_mode` 运行期开关启用，不得再按“仅观战端”裁剪共享功能。涉及共享 UI、设置、输入与客户端逻辑时纳入移动端约束；Android/iOS 的 FFmpeg/视频录制可保持关闭，关闭时资源扫描不得接受无法解码或播放的格式。

多个短开关的分组与排版复用共享入口与测量路径。用生产状态转换约束回归，不为最小化 diff 分散同类策略或牺牲架构统一性。

## 模块化与解耦

- 核心算法、状态机与布局计算剥离渲染与 I/O，封装为独立模块并支持挂载 Google Benchmark。
- 大的 UI 改动优先考虑模块化、可一键切换及配置项开关的必要性。

## 资源与线程

- 校验外部输入、大小和索引；开发者不变量用断言，外部失败沿用运行时错误处理。
- 涉及缓存、纹理、`CUIElement`、text container、`string_view` 或跨帧引用时，核对 owner、失效和释放路径。
- 异步结果发布前验证对象与请求版本仍有效；GPU/UI 操作遵循实际后端的线程归属。
- 音频、图形、HTTP、存储或后台任务改动先识别共享状态；不靠临时加锁替代生命周期设计。

## 专项参考

仅在改动触及表中风险时读取，参考中的验收项只适用于实际改变的行为。

| 风险 | 本 skill 下的参考 |
| --- | --- |
| 性能实现、长帧或诊断链路 | [performance-workflow.md](references/advanced/performance-workflow.md) |
| 行为保持型重构 | [refactor-workflow.md](references/advanced/refactor-workflow.md) |
| 新功能或新配置 | [feature-introduction.md](references/advanced/feature-introduction.md) |
| 下载、文件、外部输入 | [safety-security.md](references/advanced/safety-security.md) |
| 缓存、纹理、对象生命周期 | [memory-lifetime.md](references/advanced/memory-lifetime.md) |
| 后台任务与结果发布 | [threading-jobs.md](references/advanced/threading-jobs.md) |
| 诊断与反馈包 | [observability-debugging.md](references/advanced/observability-debugging.md) |
| 回归场景设计 | [regression-prevention.md](references/advanced/regression-prevention.md) |

验证集合由 `qmclient-verification-gate` 统一选择；审查使用 `qmclient-code-review`，不因加载本 skill 自动触发全量审计。
