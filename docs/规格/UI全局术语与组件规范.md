# UI 全局术语与组件规范

状态：现行规格（2026-11-14 建立）。权威范围：`src/game/client/QmUi/`（291 个 .h/.cpp/.inc）、`src/game/client/components/qmclient/` 的 Qm 界面、`ui_token::`（`src/game/client/QmUi/UiTokens.h`）。

本文件是 UI 改动的唯一入口。出现下表任何中文规范名时，先查本文件；代码只允许走「唯一实现」一列，禁止走「禁止的反面写法」一列。本文件不推翻既有定稿：§9 的行级七词原样继承自 `docs/规格/2026-11-11-设置页Token与一致性改动报告.md` 第 9 节，口径一致。

命名约定：术语标题为「中文规范名（English name）」。定义句只写核心交互/布局语义，不写实现细节；「存在」与「变灰」是两类语义，不得混用。

DDNet 原生 UI（`src/game/client/ui.cpp`、`ui_listbox.cpp`、`menus*.cpp` 的上游部分）不在本文件改造范围。本文件只约束 Qm 自有 UI；`CListBox` 属共享组件，改动需同时遵守其既有交互契约。

## 零、分段索引

1. 全局边界隔离（§1）：哪些东西不允许越过 UI 层边界。
2. 底层基建（§2）：Token、布局、动画、浮层、滚动、卡片骨架。
3. 通用组件与行级模式（§3）：页签、选择、输入、列表、提示、行级七词与浮层。
4. 横向分工对比表随各分组末尾给出，涉及「职责相近但语义不同」的组件。
5. 维护协议（§4）。

## 一、全局边界隔离

### 1.1 UI 生命周期守卫（UI lifetime guard）

- 定义：一帧之内 UI 的初始化、绘制、销毁有明确先后；任何跨帧持有 UI 对象的行为必须挂守卫，避免销毁后仍被引用。
- 唯一实现：`CQmUiLifetime`（`src/game/client/QmUi/QmUiLifetime.h`），入口在 `src/game/client/ui.h`。
- 禁止的反面写法：静态缓存裸指针持有 `CUi` / `CTooltips` / 渲染后端；用 `static CListBox` 之外再自建全局实例；在 `~CUi` 之后清理资源。

### 1.2 UI 上下文契约（UI context contract）

- 定义：组件只通过 `IUiContext` 拿 UI、输入、客户端与存储，不直接摸全局单例；不同页面注入不同上下文。
- 唯一实现：`IUiContext`（`src/game/client/QmUi/UiContext.h`）；设置页用 `SettingsUiContext(MakeUiScopeHash("…"), UiScale)`，页签条用 `TabBarUiContext()`（`src/game/client/components/menus.h`），卡片内小组件用 `ui_widget::ControlContext(Ui())`。
- 禁止的反面写法：在组件里直接调 `GameClient()` 取 UI 或输入；同一个卡片里两种上下文混用；作用域哈希写成随机字符串。

### 1.3 UI 作用域哈希（UI scope hash）

- 定义：动画节点、缓存键按「页面 + 组件 + 实例」三段唯一化，同一组件出现两次不共享动画。
- 唯一实现：`MakeUiScopeHash("…")`（`UiContext.h`）+ `BuildUiAnimNodeKey / UiAnimNodeKey`（`src/game/client/QmUi/QmMotion.h`、`QmAnimResolve.h`）。
- 禁止的反面写法：用 `reinterpret_cast<uint64_t>(pThis)` 之外再混入随机数；两处组件复用同一个哈希；哈希里塞可变配置值（改配置就重置动画）。

### 1.4 弹层来源与所有权（popup source and ownership）

- 定义：弹层的打开者、持有者与关闭条件必须有唯一来源；外部点击、Esc、父容器销毁都走同一条收尾路径。
- 唯一实现：`CUi::DoPopupMenu` + `SPopupMenuProperties` + `SPopupMenuId`（`src/game/client/ui.h`、`src/game/client/ui_popups.cpp`）；来源刷新用 `QmRefreshPopupSource` + `CQmUiInteractionSource`（`src/game/client/QmUi/QmPopupSource.h`）；指针遮挡用 `src/game/client/QmUi/QmPopupPointer.h`。需要自绘整屏过渡浮层时用 `SPopupMenuProperties::m_TransparentShell` 保留弹层生命周期、焦点挂起与底层输入/滚动阻断，但不画背板、描边、模糊和居中遮罩（资源大图预览走这条）。
- 禁止的反面写法：自己用 `if(Hovered && Clicked)` 实现「点外面关闭」；一个弹层两个来源；关闭时不复位 `SPopupMenuId`，导致下次打开复用旧状态。

### 1.5 模块渲染边界（module render boundary）

- 定义：设置页的每个功能模块由「卡片定义 + 内容渲染钩子」组成，模块只在自己那段内容里排版，不直接碰页面壳层。
- 唯一实现：`EQmModuleId`（`src/game/client/QmUi/QmModuleTypes.h`）、`SSettingsCardDefinition` + `CSettingsCardDeck`（`src/game/client/QmUi/SettingsCardDeck.h`）、`qm_card_catalog::QmCardRenderHook`（`src/game/client/QmUi/cards/QmCardRenderBridge.cpp`）。
- 禁止的反面写法：卡片里去改页面外边距或卡片宽度；在模块内容里重新算 `SSettingsContentMetrics`；绕过 deck 直接画卡片外壳。

### 1.6 配置项与文案边界（config and copy boundary）

- 定义：玩家可调的视觉量必须是 `qm_ui_*` 配置；其余一律是 `ui_token::`；界面文案必须走 `Localize` / `Localizable`。
- 唯一实现：`src/engine/shared/config_variables_qmclient.h`（`qm_ui_color`、`qm_ui_control_color`、`qm_ui_layer_color`、`qm_ui_card_color`、`qm_ui_accent_color`、`qm_ui_text_color_mode`、`qm_ui_motion_level`）+ `ResolveConfigured*` 系列（`src/game/client/QmUi/UiTheme.h`）+ `Localizable` 标记。
- 禁止的反面写法：给单个控件加一条颜色配置；在 `.cpp` 里写裸 `ColorRGBA`；拼接中英混排字符串绕过 `Localize`。

## 二、底层基建

### 2.1 设计 Token（design token）

- 定义：所有尺寸、颜色、圆角、字号、动效参数只有一个来源；调用点选语义，不写数字。
- 唯一实现：`src/game/client/QmUi/UiTokens.h`，命名空间按职责分组：`ui_token::color`（60 项，含搜索命中的 `SEARCH_MATCH_ON_DARK/SEARCH_MATCH_ON_LIGHT`）、`ui_token::spacing`、`ui_token::radius`（`NONE/TIGHT/BASE/SMALL_MENU/MENU/CARD/PILL`）、`ui_token::font`（`HEADLINE_LG/HEADLINE/TITLE/BODY/SMALL/CAPTION/TIP`）、`ui_token::motion`（44 项）、`ui_token::elevation`、`ui_token::control`（`PadX/PadY/IconBox/IconTextGap/TEXT_WIDTH_SLACK/ResolveTextMaxWidth/ResolveIconTextRow/SUFFIX_RATIO/SwitchMinWidth/SwitchTrackAspect`）、`ui_token::global_search`（`HERO_*/DOCKED_*/RESULTS_GAP/HINT_*`）、`ui_token::list`、`ui_token::settings` + `ui_token::settings::row`、`ui_token::feedback`、`ui_token::glow`、`ui_token::tooltip`、`ui_token::secondary_panel`、`ui_token::server_filter`、`ui_token::status_bar`、`ui_token::server_info`（`TITLE_SIZE/BODY_SIZE/TITLE_GAP/ROW_HEIGHT_RATIO/LABEL_WIDTH/CARD_RADIUS/TAGS_*`，整页只认一套行制：行高 = `BODY_SIZE × ROW_HEIGHT_RATIO`、标签列 = `LABEL_WIDTH`，备注行与开关行不再自带 `NOTE_*` 度量）、`ui_token::motd`（`FONT_SIZE/BOX_CELL_MIN_RATIO`）、`ui_token::motd`（`DESIGN_WIDTH/DESIGN_HEIGHT/TITLE_HEIGHT_RATIO/TITLE_GAP/BOX_GLYPHS_PER_STEP/FONT_SIZE`）、`ui_token::page_title`（`FONT_SIZE/HEIGHT/ICON_SIZE/ICON_GAP/ICON_Y_OFFSET`）、`ui_token::panel`（`GAP/PADDING/MARGIN/SURFACE_COLOR_SCALE`）、`ui_token::chat`（滚动条 + 气泡圆角派生 + `input::RowHeight/ButtonBorderWidth` 聊天输入行行高与翻译按钮描边）、`ui_token::player_card`（玩家信息卡分区度量）、`ui_token::text_caret`（`THICKNESS_PX/RADIUS_PX/BLOCK_RADIUS_PX/WIDTH_RATIO/OUTLINE_PX`）、`ui_token::confirm_dialog`（`MIN_WIDTH/MAX_WIDTH/TITLE_HEIGHT/BUTTON_HEIGHT/COMPACT_PADDING/COMPACT_MESSAGE_GAP/COMPACT_LINE_SPACING/COMPACT_BUTTON_SPACING/COMPACT_BUTTON_HEIGHT`）、`ui_token::dropdown`、`ui_token::discrete_slider`、`ui_token::ime`、`ui_token::hud::font`、`ui_token::vote_hud`（`PANEL_*/MINI_*/PADDING/HEADER_*/REASON_*/BARS_*/BUTTON_*/TITLE_FONT_SIZE/REASON_FONT_SIZE/TIME_*/RADIUS/MINI_RADIUS`）、`ui_token::page_title`（`FONT_SIZE/HEIGHT/ICON_SIZE/ICON_GAP`）、`ui_token::chat`（`SCROLLBAR_*/BUBBLE_*`、`BubbleRadius`）、`ui_token::player_card`（`SIDE_BY_SIDE_MIN_WIDTH/CARD_MAX_WIDTH/CARD_WIDTH_RATIO/STACK_CARD_HEIGHT_RATIO/LIST_CARD_GAP/PADDING/RADIUS/SECTION_GAP/HEADER_*/ACTION_*/ICON_*/STATUS_*/DETAIL_*/LIST_*/SEARCH_HEIGHT/COPY_TOAST_SECONDS`）、`ui_token::search_bar`（无卡片全局悬浮搜索栏的宽高度量、内嵌圆钮内缩、推荐词微胶囊、柔和投影与结果摘要分隔线）。
- 禁止的反面写法：`Row.h - 2.0f` 这类就地魔数；为单个组件新开命名空间放通用色；用近似值复制已有 token（`PREVIEW_BACKDROP` 与 `SURFACE_OVERLAY` 二选一时必须复用）。
- 好友面板专用度量：`ui_token::server_browser` 的 `EMPTY_STATE_*`、`FRIENDS_CATEGORY_*`、`FRIENDS_ADD_*` 统一空态按钮、分类表头与添加好友表单的行高、间距和按钮宽度；调用点不再写对应像素值。

#### 调试 HUD 字体（debug HUD font）

- 定义：调试 HUD 的文字使用 HUD 小字档，字号随视口宽度和单行文字的可用宽度调整。
- 唯一实现：`ui_token::hud::font::DEBUG_PRESET` 选字体，`ui_token::hud::font::DebugSize` 按 HUD、菜单或像素视口换算小字档（`src/game/client/QmUi/UiTokens.h`）。引擎统计、游戏诊断和菜单控件信息都按可用行宽绘制。
- 禁止的反面写法：诊断字段各自写固定字号，或让图标字体状态泄漏到诊断字段。

#### 回放剪辑栏与导出中心（Replay cut bar and export center）

- 定义：播放器在进度条下方提供起点、终点、添加、清空、预览和导出。当前选区与已添加的片段分开管理，播放器和回放列表共用导出中心。
- 唯一实现：`QmUi/QmDemoCutBar.cpp` 绘制剪辑栏和进度条标记，`qm_demo_ui::CutControls` 分配按钮位置，`qm_demo_clips::CCutSelection` 管理选区。单行高度和间距沿用 `ui_token::settings`，控件使用 `DoButton_Menu` 和 `DoButton_QmIcon`。`QmUi/QmDemoExport.cpp` 使用 `CScrollRegion` 展示片段和导出选项。
- 禁止的反面写法：将尚未添加的选区混入已有片段列表，在回放列表批量导出时读取播放器选区，或在视频抓帧时渲染导出进度。

### 2.1a 组件角色色（component role colors）

- 定义：某块 UI 自己的身份色（不应随界面主题变化的部分）放在该组件自己的 `ui_token::` 命名空间；调用点只引用语义名，不写数字，也不把组件色塞进全局色表。
- 灵动岛组件在 `UiTokens.h` 定义各组件的角色色与度量。地图进度（island progress）由 `QmHudMapProgress::ResolveProgressColor` 插值 `ui_token::island_progress` 的五个色阶。歌词小窗（lyrics island）由 `SQmLyricsIslandVisibility` 和 `QmRenderLyricsIsland` 使用 `ui_token::lyrics_island` 的暂停收起时长、显隐缩放与滑动度量。挂机彩蛋（island idle）由 `CQmIslandIdleEasterEgg` 使用 `ui_token::island_idle` 的挂机阈值、气泡配色和液滴度量。绘制处禁止另设角色色或覆盖独立地图进度条配色。
- 唯一实现：`UiTokens.h` 中的 `ui_token::finish_summary::*`（完成摘要卡数字、本服最高金色横幅及差值角色色）、`ui_token::island_swap::*`（灵动岛换位最后 10 秒双方名色与链环回退色）、`ui_token::island_vote::*`（灵动岛融合投票面板的胶囊、键帽、分隔线与几何度量）、`ui_token::map_preview::*`（预览背板及占位图标）、`ui_token::assets_card::*`（资源卡片正文悬浮动作、底部单行排序栏与大图预览浮层度量）和 `ui_token::tag::MONET_PALETTE`（标签与取色器共用的固定预设）；通用色仍走 `ui_token::color`。
- 禁止的反面写法：在绘制代码里写 `ColorRGBA(...)` 数字字面量；把组件身份色放进 `ui_token::color` 变成全局色；同一组件两处各写一份近似色；用近似值复制已有 token。

#### 加速逆向提示角色色（speedup reverse hint roles）

- 定义：地图加速带标签与坐标旁 `Go!` 共用稳定通过、临界通过、速度不足、中性和不可直穿五种语义角色色。
- 唯一实现：`src/game/client/QmUi/UiTokens.h` 的 `ui_token::speedup_hint::{PASS, MARGINAL, FAIL, NEUTRAL, IMPOSSIBLE}`。世界标签的字号、边缘间距和缩远隐藏门槛取 `LABEL_SIZE`、`LABEL_GAP`、`MIN_TILE_PIXELS`，`Go!` 字号取坐标行，间距按 `GO_GAP` 乘坐标字号。
- 禁止的反面写法：在地图标签或名牌绘制时写角色色字面量，给每种状态单设颜色配置，或用 `Go!` 的颜色覆盖坐标本身。

#### 语音条（Voice HUD）

- 定义：对局内启用语音后，首行合并自己的麦克风、扬声器、昵称和发送电平。下方按发言顺序展示最近听到的玩家。
- 唯一实现：`ui_token::voice_hud` 提供尺寸和角色色，底板使用 `ResolveConfiguredHudIslandBackground()`。由 `CVoiceOverlayState` 记录实际音频峰值，`CVoiceComponent::RenderOverlay` 统一绘制对局与 HUD 编辑器预览。减少动效时减小振幅，关闭动效时只切换状态。
- 禁止的反面写法：按音量改变行宽、按渲染帧数采样、用未通过距离或静音过滤的网络包点亮扬声器，或在音频核心另画一套 HUD。

#### 世界歌词视觉 Token（World Lyrics visual tokens）

- 定义：统一世界歌词在地图投影下的文字、配色、退场排布、跟随和氛围点缀参数。
- 唯一实现：`UiTokens.h` 的 `ui_token::world_lyrics`。正文、译文和暗边分别使用 `TEXT`、`TRANSLATION`、`SHADOW`，经典冰蓝和四套双色渐变取 `PALETTES`，预设切换共用 `COLOR_SECONDS`，布局和动效使用同域尺寸、时长及阻尼参数。
- 世界歌词位置由「歌词」卡片的 `qm_world_lyrics_offset_x` 和 `qm_world_lyrics_offset_y` 控制，默认水平居中、向上 140。`qm_world_lyrics_player_gap` 默认 32，设为 0 关闭避让。`CWorldLyricStack::Update` 使用实际排版边界避开本地或正在观战的人物，保留每句的地图锚点。
- 禁止的反面写法：在卡片和渲染代理里分别维护世界歌词颜色、尺寸或过渡参数；在全局主题加世界歌词专属颜色开关。

### 2.1b TClient 页面 Token（TClient page token）

- 定义：TClient 专属页面（字体、档案、配置、战争列表、状态栏、视觉、绑轮盘）的尺寸、比例、透明度与动效节流值只放在 `ui_token::tclient::<页面>`；页面代码只写语义名，不写裸浮点。
- 唯一实现：`ui_token::tclient`（`src/game/client/QmUi/UiTokens.h`）：`font::*`（筛选框、卡片网格、预览行、状态列、字形板、应用节流）、`profiles::*`（预览缩放、占位十字、卡片高度、列表宽度）、`configs::*`、`warlist::*`（行内列宽占比、动作组宽度、双列阈值、文本计划字号量化）、`statusbar::*`、`visual::*`、`bindwheel::*`、`page::*`，以及跨页的 `HALF/DOUBLE/PERCENT/NONE`。静态门禁 `qmclient_scripts/gate/checks/qm_tclient_tokens.py` 扫描 `QmCardCatalogTClient*.*`（页面 `.cpp` 与公共头 `.h`）：先剥离注释/字符串，只放行 `0.0/1.0`；确属物理常量的行必须在注释中写 `// qm-token-allow: <原因>`（带冒号与非空原因）。
- 禁止的反面写法：在 TClient 卡片函数里写 `18.0f`、`* 0.28f`、`ColorRGBA(1.0f, 0.4f, 0.4f, 1.0f)`；把页面专属尺寸塞回 `ui_token::settings`；用近似值复制已有 token 而不复用。

### 2.1c 图标文字行布局（icon-text row layout）

- 定义：按钮/控件里的「图标 + 文字」是一个整体，按文字实测自然宽度居中；标签最大宽度取自然宽度加 1px 并向上取整，锁成单行。行宽真的不够时文字矩形收到可用宽度并省略，不能折成两行撑破控件。
- 唯一实现：`ui_token::control::TEXT_WIDTH_SLACK`、`ResolveTextMaxWidth`、`SIconTextRowLayout`、`ResolveIconTextRow`（`src/game/client/QmUi/UiTokens.h`）；菜单按钮接线 `MenuButtonIconTextLayout`、`MenuButtonLabelProps`（`src/game/client/components/menus.cpp`）。
- 禁止的反面写法：把 `TextWidth` 实测值原样塞给 `m_MaxWidth`（等宽边界会让空格处折行）；用 `(int)` 向下截断宽度；按钮标签允许自动换行；图标与文字各算一套矩形或用固定左边距凑对齐。

### 2.1d 服务器浏览器好友面板（server browser friends panel）

关注是单向的。右栏包含「关注玩家」「关注战队」「离线玩家」和自建分组。只有自建分组可拖拽重排，只有单独关注的玩家卡可通过 Tee 头像拖换分组。玩家分组保留置顶、备注、跨服跟随光环和左侧提示。好友卡、搜索结果卡与跟随光环共用 `FRIENDS_CARD_RADIUS`。

- **关注战队**只统计已关注标签及其在当前服务器列表中的在线成员。每个精确标签对应一个子分组，有成员在线的战队按在线人数降序，同人数按标签忽略大小写升序，零在线战队沉底保留。成员可以同时出现在玩家分组和战队子分组中，战队内显示「已单关」或悬浮的「单独关注此玩家」。战队子表头和战队预览卡提供取消关注整个战队的危险确认，单独关注的玩家仍留在关注名单。当前佩戴的标签只用于明确标注的快捷关注入口。
- **底部关注区**在输入行上方使用「玩家 / 战队」胶囊。输入行贴底，底部补距叠加 `ui_token::panel::PADDING` 后与状态栏地址输入框对齐。玩家模式在提交后先按输入名匹配本地名单和在线玩家，再补查官方 DDNet 积分。查询中、零分、未收录或请求失败时均可打开分组选择，新建分组后自动加入。在线卡显示实时皮肤及地图、模式和延迟。离线卡使用 DDStats 皮肤或 `default`，保留「离线 · 最近在线」与单向关注说明。玩家上线匹配沿用现有的「忽略战队标签」设置。
- **战队模式**按协议标签长度接收输入，使用本地服务器列表实时预览在线人数和成员名。未关注标签可以按回车或点加号关注。两种模式的已关注卡片均可点击定位到对应分组，取消关注需确认。输入提交消费回车，连接动作继续由服务器列表和状态栏处理。
- **展开与折叠**统一使用设置卡片的 chevron，顶层分类、战队子项和社区卡片的可见高度由 0.15s 缓动与裁剪驱动。只有交互趟推进缓动。社区卡片四行内容保留原行高，收起后保留标题行。服务器信息玩家行继续用悬浮爱心关注玩家，左列显示分数，观战者 `SPEC` 标签使用 `ui_token::color::SPECTATOR`。

实现入口为 `ui_token::server_browser`、`QmFriendsSearchHeight` / `QmFriendsSearchLayout`、`CQmBrowserFriendList::FollowedClans`、`CQmBrowserFollowSearch`、`QmFriendsCategoryCanReorder` / `QmFriendsCategoryIsPreset`、`CMenus::RenderServerbrowserFriends` / `CMenus::RenderServerbrowserFriendsSearch`、`CQmDdnetPlayerSearch`、`CQmFriendLastSeen::GetProfile` 与 `RenderSettingsCardCollapseButton`。

玩家模式仅在提交名字时请求 DDNet 档案，战队模式只扫描本地列表。整行点击用于选择服务器或定位，拖换分组从 Tee 头像开始，战队成员卡上的加号只作用于当前玩家。玩家和战队继续使用原有 `add_friend` 配置记录。

#### 材质编辑器画布角色色（assets editor canvas roles）

- 定义：双色棋盘格标识贴图透明区。槽位边框区分悬停、选中、染色和拖拽落点，拖动缩略图使用独立浮层表面。
- 唯一实现：`src/game/client/QmUi/UiTokens.h` 的 `ui_token::assets_editor` 提供棋盘、网格、槽位、落点与拖动浮层颜色。染色边框直接取部件当前颜色。色块、工作台、面板与拖动浮层的圆角描边宽度共用 `BORDER_WIDTH`。
- 禁止的反面写法：在画布绘制函数中写角色色字面量，或为每种边框新增玩家配置。

#### 材质编辑器工作台（assets editor workbench）

- 定义：标题和工具栏位于双画布上方，部件检查器和状态栏位于下方。检查器在折行时预留两行，首次选中部件时画布位置和尺寸保持不变。画布卡头容纳搜索与材质选择器，窄屏折行，矮屏滚动整个工作台。
- 唯一实现：`src/game/client/QmUi/AssetsEditorLayout.h` 的 `ResolveWorkbench` 依据可用尺寸和设置度量计算各区。双画布共用 `AssetsEditorInput.h` 的 `CCanvasGesture`，按移动距离起拖，右侧单击选中、双击取色。
- 禁止的反面写法：在左右画布底部重复预留搜索行，用按住时长判定拖动，或在模态层打开时继续处理画布按键。

| 编辑器 | 主空间 | 选择后的操作 |
| --- | --- | --- |
| 材质编辑器 | 两张等大的材质画布 | 在检查器中调整部件，画布间可拖动替换 |
| 音频包编辑器 | 槽位目录与候选文件列表 | 在工作区试听并替换选中变体 |

### 2.2 设置内容布局流（settings content flow）

- 定义：卡片内容按「行」声明：高度、行前间距、ID；同一段代码在声明趟、测量趟、输入趟、绘制趟各跑一次，输出必须一致。卡片默认行距由声明桥按页面 `LineSpacing` 注入，`Control` / `MeasuredControl` / `Text` / `TextColumns` 省略间距时自动取默认行距；显式传 `0` 才是紧凑行，显式间距只保证下限，不与已有尾距叠加。
- 唯一实现：`CSettingsContentLayoutFlow`（`src/game/client/QmUi/SettingsContentLayout.h`）：`Control(id, 高度, Rect, 行前间距 = AUTO_SPACING)`、`MeasuredControl(..., 行前间距 = AUTO_SPACING)`、`Text(id, 文本, 缩进, FontSize, 测量, 绘制, 最小高度 = 0, 行前间距 = AUTO_SPACING)`、`TextColumns(id, 主文本, 次文本, FontSize, 最小高度, 主列比例, 列间距, 测量, 绘制, 行前间距 = AUTO_SPACING)`、`EnsureSpacing(间距)`、`Space(间距)`、`AdvancedHeight()`、`PublishedText()`；默认行距由 `UseDeclaredContent(..., DefaultRowSpacing)`（`SettingsCardContentBridge.h`）写入 `CSettingsContentLayoutScope::m_DefaultRowSpacing`；趟次由 `ESettingsContentPass`（`SettingsCardContentBridge.h`）区分。
- 禁止的反面写法：行后再补 `Flow.Space`（双计行距）；在 `if` 里跳过声明（高度瞬跳）；声明趟与绘制趟用不同高度；`Control` 的 ID 重复；依赖上一行是否恰好出现来给条件行补间距。

### 2.2a 设置页行级组件（settings row components）

- 定义：把设置页一行的「声明行 + 自动行距 + 行内标签/控件切分 + 开关写回」收进统一入口；说明行自动声明行前距并把行尾交给下一行，开关行自动完成声明、绘制、输入趟写回与临时接管/禁用/自定义回调，输入行统一标签列与输入控件布局，条件说明行默认带淡入淡出与高度收放，消失时保留最后文本。
- 唯一实现：
  - 布局与说明/条件行：`qm_settings_row::CSettingsRow` / `NoteRow` / `TextNoteRow` / `SecondaryNoteRow` / `TextColumnsRow` / `DeclareSettingsInputRow` / `RevealGroup` / `RevealRow` / `RevealNoteRow` / `SFadeText`（`src/game/client/QmUi/SettingsRow.h`）；`CSettingsRow::Split` 复用 `SplitSettingsControlRow`，条件行复用 `SettingsDependentRows::Reveal`。
  - 输入行：`qm_settings_row::SettingsInputRow` / `SSettingsInputRowOptions` / `SSettingsInputRowResult`（`src/game/client/QmUi/SettingsRowInput.h`）。
  - 开关行：`CMenus::DoSettingsFlowToggleRow` / `DoSettingsFlowToggleRect` + `CMenus::SSettingsFlowToggleSpec`（`src/game/client/QmUi/SettingsMenuWidgets.cpp`，声明在 `src/game/client/components/menus.h`）。标准 0/1 用 `m_pFlipValue`，联动/非 0/1 值用 `m_pfnToggle` + `m_pUser`，禁用/临时灰化用 `m_Disabled`，禅模式/Gores 等临时接管按 `m_pOverrideValue`（缺省回退 `m_pFlipValue`）自动查询，提示用 `m_pTooltip` / `m_ImmediateTooltip`；行入口只在 `Flow.Input()` 且允许输入时提交。
- 禁止的反面写法：在卡片里直接调用 `DoSettingsButton_Toggle`、旧 `DoSettingsButton_ToggleAutoVMarginAndSet` 或已移除的 `RenderQmFunctionToggle`；在开关行重复写 `Flow.Control` + 手写行距/行后 `Flow.Space`；在说明行前后各自手算行距；把配置写回逻辑复制到行组件外再拼一次间距；条件说明行用 `if` 直接增删导致凭空出现/消失。

#### 卡片段落行（card paragraph row）

- 定义：卡片内按整行宽度换行的正文，行距随段落一起测量。DDNet 贡献者名单使用这类段落。
- 唯一实现：`SettingsParagraph.h` 的 `DrawSettingsParagraphRow` 用 `CSettingsContentLayoutFlow::MeasuredControl` 声明行距和垂直余量，横向内缩为零，绘制时由 `DrawSettingsParagraph` 使用已发布的正文和行宽。
- 禁止的反面写法：只在 `Flow.Text` 的临时测量回调中传入行距，或在段尾补固定高度。

| 正文场景 | 布局入口 |
| --- | --- |
| 默认行距的卡片文字 | `CSettingsContentLayoutFlow::Text` |
| 指定换行间距的整行卡片正文 | `DrawSettingsParagraphRow` |
| 独立于卡片布局的段落 | `MeasureSettingsParagraph` 和 `DrawSettingsParagraph` |

### 2.3 内容度量（content metrics）

- 定义：字号、控件高、标签列宽由视口缩放推导，不由各卡片自算。
- 唯一实现：`SSettingsContentMetrics` + `CurrentSettingsContentMetrics()`（`src/game/client/QmUi/SettingsPageLayout.h`），派生函数 `ResolveSettingsControlHeight`、`ResolveSettingsControlFontSize`、`ResolveSettingsSmallFontSize`、`ResolveSettingsTextScale`、`ResolveSettingsCardLabelWidth`、`ResolveSettingsControlWidth`、`ResolveSettingsContentMetrics`；行切分用 `SplitSettingsControlRow`；控件列宽按 `ESettingsControlWidth::{NUMBER, SHORT_CHOICE, ACTION}` 统一由 `ResolveSettingsControlWidth` 给出，数值框列宽取 `ui_token::settings::NUMBER_CONTROL_*`（26% 比例、74 基准 + 34 单位预留、上限 128），短选择与动作下限取 `SHORT_CHOICE_MIN_WIDTH` / `ACTION_MIN_WIDTH`，调用点不再写像素或比例；设置卡片文字按钮用 `CMenus::DoSettingsButton_Menu(..., Metrics)`，字号取同一份 `m_BodySize`。
- 禁止的反面写法：`TextRender()->TextWidth(12.0f, …)` 里写死字号；用 `Row.h * ms_FontmodHeight` 反推控件字号；设置卡片文字按钮直接调用未指定字号的 `DoButton_Menu`；同一卡片里混用两套 metrics。

### 2.4 行距档位（row gap tiers）

- 定义：行距只有四档，由行自己声明：子行 0.5×、行间 1×、分区间 2×、卡尾 4×。一组行的高度按「N 行 + (N−1) 档行距」测量，末行之后不再补行距。行距默认由布局流自动补齐，显式覆盖走档位 token。
- 唯一实现：`ui_token::settings::RowGap(行距)` / `SubRowGap` / `SectionGap` / `ActionGap`（`UiTokens.h`，`ui_token::settings`）；行类型旁路 `ui_token::settings::row::Of(EType)`（`PRIMARY/GROUP_HEADER/SUB/DIVIDER/FOLD/NOTE`，未缩放，仅已迁移调用点使用）；自动行距走 `CSettingsContentLayoutFlow` 的默认行距与 `EnsureSpacing`。
- 禁止的反面写法：上一行尾部补间距；用 `Space(2.0f)` 代替档位；用 `settings::row` 的数值冒充派生链档位；按 N × `m_RowStep` 测量一组行（把末行行距也算进去，组间距会变成「行距 + 分区间」两倍以上——「变色速度」上方那道断层就是这么来的）；在条件 reveal 首行把行前距记到组标记上导致折叠时双倍空隙。

### 2.5 圆角与表面（rounded surface）

- 定义：圆角按尺寸与曲线档推导，表面统一走同一个绘制入口，描边与光晕只是参数。
- 唯一实现：`DrawRoundedSurface(...)`、`DrawRoundedSurfaceGlow(...)`、`ResolveRoundedSurfacePlan(...)`、`ResolveRoundedSurfaceCornerRadii(...)`、`QmCornerSmoothingForCurve` / `QmEffectiveCornerSmoothing`（`src/game/client/QmUi/UiSurface.h`、`UiSurface.cpp`）；无 SDF 回退轮廓的唯一入口是 `ResolveRoundedSurfaceOutline(...)`，每角固定 `ROUNDED_SURFACE_CORNER_SEGMENTS = 24` 段，填充扇、边框环带和外缘羽化都从这一条轮廓生成（`ResolveRoundedSurfaceBorderMesh(...)` 只是它的环带拼装）；圆角档 `ui_token::radius::*`、列表档 `ui_token::list::RowRadius(H)` 与 `ContainerRadius(W,H)`。
- 禁止的反面写法：用 `Row.Draw(Color, CORNER_ALL, 5.0f)` 写死圆角；自己按 `min(w,h)/2` 算胶囊；两套描边宽度并存；用「矩形放大 + 半径加宽」手拼光晕；回退路径另写正圆、`sqrt(R²-d²)` 或固定 32×16 网格；填充、边框、羽化各取一套几何。

### 2.6 动效运行时（animation runtime）

- 定义：所有过渡走同一套轨道解析器，按属性（值/颜色/透明度）补齐；本地时钟动画只在交互趟推进。
- 唯一实现：`CUiV2AnimationRuntime`（`src/game/client/QmUi/QmAnimationBackend.h`，`GameClient()->UiRuntimeV2()->AnimRuntime()` + `FrameDt()`）、`SUiSpringConfig` / `SUiBezier` / `SUiAnimRequest`；曲线 `src/game/client/QmUi/QmAnimCurves.h`；解析 `QmAnimResolve.h`；时长与弹簧档 `ui_token::motion::*`（`HOVER_FADE/PRESS_SCALE/PAGE_SLIDE/TAB_SWITCH/EXIT/POPUP_OPEN_SEC/POPUP_CLOSE_SEC/INTERACTIVE_REVEAL_SEC/TOGGLE_SPRING/SLIDER_SPRING/ASSETS_CARD_APPEAR_FADE` 等）。弹窗开合使用 `POPUP_OPEN_SPRING/POPUP_CLOSE_SPRING`，Tooltip 跨锚点移动使用 `TOOLTIP_MOVE_SPRING`，卡片宽度与列重排使用 `CARD_LAYOUT_SPRING`，从属行完整档使用 `ROW_REVEAL_OPEN_SPRING/ROW_REVEAL_CLOSE_SPRING`，减弱档使用 `ROW_REVEAL_REDUCED_SPRING`，关闭动效时直接就位，绑定轮盘使用 `BIND_WHEEL_OPEN_SPRING/BIND_WHEEL_CLOSE_SPRING`。离场/淡出动效统一走 `BeginUiMotionOut`（`src/game/client/QmUi/UiMotion.h`）：POS_X 值从 1 衰减到 0 即剩余强度，曲线取传入过渡（`ui_token::motion::EXIT` = ease-in 二次，0.14s LOGIC）；`BeginUiSwitchAnimation` 复用同一条衰减模型，中途续接不重跳 1。
- 禁止的反面写法：手写 `Lerp(Current, Target, 0.2f)`；写死 `0.15f` 时长；在绘制趟推进本地时钟（出图趟跑完动画，交互趟瞬变）；用 `g_Config.m_QmUiMotionLevel` 之外的第二套动效开关。

### 2.6a 列表换位（slot reflow）

- 定义：条目换到新槽位时，从当前显示位置接续移动；滚动范围保持使用最终布局。
- 唯一实现：`CQmSlotReflow` / `CQmSlotReflow::CItem`（`src/game/client/QmUi/QmSlotReflow.h`）；资源列表用字符串身份（`BuildLocalAssetCardKey` / `BuildWorkshopAssetCardKey`，同一工坊资产在「网络卡片」与安装后的「本地卡片」共用 `w:<id>` 身份，图文出场与状态标签过渡也沿该身份接续），皮肤列表将状态保存在 `CSettingsTeeSkinListState::SIds`，服务器列表用 `CQmBrowserRowReflow`（`src/game/client/components/qmclient/browser_row_reflow.h`）按稳定的 `m_ServerIndex` 记账。`CListBox::DoNextItem` 的 `Offset` 同步移动内容、反馈、裁剪和命中矩形。`BeginReflow` 每帧只推进一次，后台绘制读取 `DisplayedOffset`；关闭动效、离页重开、切集合、列数变化或滚动位置变化时直接对齐。
- 单列长列表（服务器列表）及资源合并网格用 `SetMaxOffsetPixels` / `CQmBrowserRowReflow` 的夹取模式：排序/跨分区一次可换几十行，不再按「跳太远就对齐」处理，而是保留方向、把起点夹到离目标最多 4 行（资源网格夹到可视高度）；行距变化时按 `RowStep` 换算。
- 禁止的反面写法：只移动文字和预览、点击仍留在旧格子；把动画偏移计入滚动高度；同帧多趟重复推进；给每款皮肤另写一套弹簧；服务器列表排序后整列瞬切，或为了「看起来动过」让每行从列表顶端飞下来；工坊缓存重载后不回填 `m_LocalName`，导致下载/删除后卡片身份、状态标签和挂起回迁永久对不上。
- 资源列表排序：本地永远在商店区前面，两区各自按字段独立排序；名称/作者排序与升/降序方向共用 `AssetsLibrarySortBefore`（`src/game/client/components/qmclient/assets_library_sort.h`），主字段相等时固定按名称升序兜底，排序变化后重建本地搜索视图并复位滚动。底部搜索、排序下拉与方向按钮、工具按钮永远单行排列：搜索框优先让出宽度，夹在 `ui_token::assets_card::FOOTER_SEARCH_MIN_WIDTH` / `FOOTER_SEARCH_MAX_WIDTH` 内；排序下拉用紧凑字段宽度（`FOOTER_SORT_FIELD_*`），把富余横向空间留给搜索框，禁止把搜索拉满整行或把按钮挤到第二行。下载量排序依赖服务端统计数据，当前接口未提供非零字段，不展示无数据选项。

| 动效 | 触发 | 布局范围 | 唯一实现 |
| --- | --- | --- | --- |
| 列表同步淡入 | 打开列表、页面/TAB 切换回到列表，或筛选条件/集合成员变化（服务器筛选文本与勾选、收藏/历史/存档增删与重载、历史筛选切换） | 最终布局原位淡入，不位移、不逐行错开 | `CQmListEntryAnimation` + `QmListEntryFade`；内容变化按 `QmListContentSignature*` 签名比对后再重放 |
| 列表换位 | 已有条目换槽位 | 最终布局，命中随显示位置移动 | `CQmSlotReflow` |
| 服务器列表排序/筛选换位 | 排序键变化、筛选后行号变化 | 最终布局，行级弹簧；超出 4 行从裁剪边缘滑入 | `CQmBrowserRowReflow` + `CQmSlotReflow`（夹取模式） |
| 收藏地图工作区页签切换 | 收藏/历史/存档/统计互切 | 页签条与面板底不动；旧正文按 EXIT 加速淡出并向新页签反方向滑走，结束后新正文按 TAB_SWITCH 横滑归位，列表叠整列淡入 | `DoMapWorkspaceTabs` + `CommitMapWorkspaceTab`（`m_MapWorkspacePendingTab`、`map_workspace_tab_exit`、`map_workspace_tab_switch`）；`ui_token::motion::EXIT` + `TAB_SWITCH` |
| 资源卡片内容入场 | 卡片文字首次绘制 / 预览纹理就绪 | 最终布局原位淡入（文字与贴图各按稳定卡片身份的时刻，只播一次） | `ResolveAssetsCardTextFadeScale` + `ResolveAssetsCardPreviewFade`（`SAssetsCardVisualState`，`menus_settings_assets.cpp`、`ui_token::motion::ASSETS_CARD_APPEAR_FADE`） |
| 资源卡片状态标签切换 | 下载完成（网络→已下载）或删除回迁（已下载→网络） | 胶囊右缘对齐槽位，宽度与底色按进度过渡；旧词上滚出、新词从下方滚入并在胶囊内裁剪 | `qm_text_swap` + `ui_tag::DrawSwapInRect`（`menus_settings_assets.cpp`、`UiTag.h/.cpp`、`ui_token::motion::TEXT_SWAP`） |
| 资源卡片跨分区让位 | 下载完成（商店→本地）、删除商店资源（本地→商店）、本地列表重扫/商店开关 | 同身份卡片从旧槽位滑到新槽位；其余卡片按槽位弹簧让位；重扫前用 `m_PendingLocalPromotion` / `m_PendingLocalRemoval` 保持同一张卡连续显示 | `CQmSlotReflow`（夹取模式）+ `SAssetsCardVisualState`（`menus_settings_assets.cpp`） |
| 资源卡片悬浮动作 | 卡片或动作按钮悬浮 | 卡片正文右上角出现/退出；图标宽度与透明度同轨过渡，隐藏态不占位、不接收点击；按钮 18 盒 / 图形 10，底色与页面按钮共用 `ResolveConfiguredControlSurface()`，外观与悬浮/按下反馈复用公共图标按钮 | `ui_widget::CIconActionStrip<2>` + `SAssetsCardVisualState::m_HoverActions` + `ui_widget::DoIconButton`（`menus_settings_assets.cpp`、`ui_token::assets_card::ACTION_*`） |
| 资源贴图大图预览 | 点击卡片放大镜图标（所有有贴图的资源卡片均可预览） | 从图标矩形共享元素展开到屏幕适配大图，外部遮罩渐入，底部信息条延迟上浮；退场原路缩回；SDF 图片 UV 按当前矩形反算；实体层材质的预览内容跟随「实体层预览」开关：开启在圆角底板上居中绘制 7×7 瓦片场景，关闭显示原始贴图，开关只决定内容形态而非能否预览 | `RenderAssetsPreviewOverlayPopup` + `DrawAssetsEntityTileArtifactQuads` + `AssetsPreviewTargetImageRect` / `AssetsPreviewInterpolateRect`（`assets_preview_layout.h`）+ `SPopupMenuProperties::m_TransparentShell`（`ui_token::assets_card::PREVIEW_*`） |
| 皮肤切换 | 预览皮肤或配色改变 | 预览区 | `RenderTeeWithSkinChangeTransition` |

### 2.7 交互趟推进守卫（interactive-pass advance）

- 定义：本地时钟动画只在「输入趟」推进，测量趟与只读趟只读，保证过渡不被后台绘制吃掉。
- 唯一实现：`QmSettingsRevealShouldAdvance()` 在输入趟放行，`QmSettingsRowProgress` 从卡片实例读取弹簧。声明、重复测量和绘制共用该进度。`QmInteractiveRevealSeconds(...)`、`QmInteractiveRevealProgress(...)`、`QmSettingsRevealCanMeasureContent(...)`（`src/game/client/QmUi/SettingsRowReveal.h`）。
- 禁止的反面写法：不分趟次直接 `Progress += Dt`；在 `MeasurementOnly` 趟写进度；用进度反推显隐判定。

### 2.7a UI 帧时钟（UI frame clock）

- 定义：每帧只生成一次时间快照：渲染 dt（已按 1/20 s 截断）、逻辑 dt（0 或 N × 1/120 s）与逻辑插值进度。UI 动画一律从这里取 dt，不再各自读 `RenderFrameTime()`。
- 唯一实现：`SQmUiFrameClock` + `QM_UI_LOGIC_STEP_SEC` / `QM_UI_LOGIC_MAX_CATCHUP_SEC`（`src/game/client/QmUi/QmUiPerf.h`），由 `CUiRuntimeV2::OnRender` 填充，经 `UiRuntimeV2()->FrameClock()` 读取；逻辑步推进用 `QmUiAdvanceLogicClockStep`。
- 禁止的反面写法：在菜单/HUD/TClient 的 UI 动画里直接调用 `Client()->RenderFrameTime()`；用逻辑 dt 做淡入/弹簧；对 dt 不截断导致长帧一次跳完动画。

### 2.7b 状态动画与视觉动画（state vs visual animation）

- 定义：状态类过渡（页面/页签切换、弹层开合、显隐生命周期）按固定 120 Hz 逻辑步推进；纯视觉插值（淡入淡出、缩放、hover、弹簧、滚动）按截断后的渲染帧推进。两条轨道互不拖累。
- 唯一实现：`SUiAnimTransition::m_Clock`（`EUiAnimClock::LOGIC/RENDER`，`src/game/client/QmUi/QmAnimationBackend.h`）；`ui_token::motion::PAGE_SLIDE/TAB_SWITCH/EXIT/MODAL_PRESENCE` 走 LOGIC，`HOVER_FADE/PRESS_SCALE/MODAL_FADE_SCALE/TOAST_SLIDE` 等走 RENDER；模态弹窗用 `CUiV2Tree::ResolvePresence(..., MODAL_IN, &MODAL_PRESENCE)` 把显隐与透明度拆到两条轨道。
- 禁止的反面写法：把 hover/弹簧/滚动改挂 LOGIC；用一条 LOGIC 轨道同时承载显隐与透明度；为分类而在调用点手写 `if(Logic) Dt = ...`。

### 2.7c 过渡命中稳定性（transition hit stability）

- 定义：过渡动画中的内容按临时偏移矩形绘制，但命中与按钮状态必须在目标矩形上结算；过渡期间的指针输入直接挂起，已按住的旧点击被释放，不在过渡结束后补发。
- 唯一实现：`CUiScopedPointerInputSuppression`（`src/game/client/ui.h`）+ `CUi::PointerInputSuppressed()`；`ApplyUiSwitchOffset` 及工作区页签/行偏移的每个调用点（菜单页切换、服务器浏览器筛选/工具箱/主导航、收藏地图工作区页签、Tee 子页签、触屏菜单）在内容趟内建立该作用域。
- 禁止的反面写法：把动画中的偏移矩形直接交给 `DoButtonLogic`；在过渡期间允许新按下；把导航栏等目标矩形不受影响的控件一起挂起。

### 2.8 滚动与让位（scroll and reserve）

- 定义：滚动容器与列表共用同一套滚动物理；覆盖式滚动条不占内容宽度，需要时按过渡让位。
- 唯一实现：`CQmScrollController` + `SQmScrollMetrics` / `SQmScrollConfig` / `SQmResolvedScrollPolicy`（`src/game/client/QmUi/QmScroll.h`）；列表侧 `CListBox`（`src/game/client/ui_listbox.h`）：`SetCapsuleRows`、`SetContainerPadding`、`SetVisibleRowRange`、`SetScrollbarOverlay`、`RowReserveWidth()`、`SetReserveRightWhenOverflowing(bool)`；让位宽 `ui_token::list::OverlayRailReserve()` = `SCROLLBAR_WIDTH + SCROLLBAR_MARGIN + SCROLLBAR_ROW_GAP`。多列胶囊网格溢出时也走 `StepRowReserveRight` 按 `INTERACTIVE_REVEAL_SEC` 收紧/放回整块行区，不直接横跳卡片宽度。
- 禁止的反面写法：调用点写 `View.w -= 12`；自己实心滚动条；在「内容刚好装满」时也恒定让位（能用真实内容高度时必须按溢出判断）。

### 2.9 卡片骨架与测量（card skeleton and measure）

- 定义：卡片外壳、标题、描边、展开高度由 deck 统一测量与绘制，卡片内容只填内容区；内容末行到卡片下边框的留白由一档 token 统一给出，卡高随内容自适应。
- 唯一实现：`CSettingsCardDeck`（`SettingsCardDeck.h`）、`SSettingsCardDefinition`、`ResolveSettingsCardDeckPointerInput`、`CSettingsCardDeckFrameRuntime`（`SettingsCardDeckLogic.h`）；外壳绘制 `ExecuteSettingsCardChromeDraw`、边框 `SettingsCardInteractionBorderVisible`、内容裁剪 `ResolveSettingsCardContentClipRect`（`SettingsCard.h`）；测量 `SettingsCardMeasure.h`；宽度 `SettingsCardWidth.h`；动效 `SettingsCardMotion.h`；卡片几何 `BuildSettingsCardFrame`（`SettingsCardGeometry.cpp`），底边留白 = `ui_token::settings::CARD_PADDING` + `ui_token::settings::CARD_CONTENT_BOTTOM_GAP`。
- 禁止的反面写法：卡片里自己画标题栏或描边；卡片内容高度与测量函数各写一份；卡片折叠状态不进 `SettingsCardCollapseState`；在卡片末尾用 `Flow.Space` 自行拼底距（会让同页卡片的末行到底边各不相同——统一走 `CARD_CONTENT_BOTTOM_GAP`）；测量函数按旧版行数多留空白（改版后没同步测量，卡片底部会凭空多出整行）。

### 2.10 标签与本地化缓存（label and localized cache）

- 定义：设置行标签只走统一入口，本地化后的文本与宽度进缓存，避免每帧重排。
- 唯一实现：`DoSettingsMenuLabel(...)`（`src/game/client/components/menus.cpp`）、`CQmLocalizedLabelCache`（`src/game/client/QmUi/QmLocalizedLabels.h`）、`SLabelProperties`（`m_MaxWidth`、`m_EllipsisAtEnd`、`m_vColorSplits`）、字体档 `ui_token::font::*`。
- 禁止的反面写法：`Ui()->DoLabel` 里写死字号与颜色；标签宽度自己量；同一行两种截断策略。

#### 设置文字绘制缓存（settings text draw cache）

- 定义：设置菜单的标签、数值、预览和弹层复用已排版的字形。文本、排版状态或投影像素比例变化时重新构建。
- 唯一实现：稳定标签由 `CMenus::DoSettingsMenuLabel` 持有。其余可见文字由 `ITextRender::CScopedDrawCache` 启用绘制缓存。`CSettingsTextScreenScope` 在预热和测量时切到菜单投影，退出时恢复原投影。
- 禁止的反面写法：使用上一帧性能图的像素坐标预热设置标签，或为设置页的同一段文字逐帧创建并释放一次性容器。

### 2.11 页面主标题（page title）

- 定义：页面级标题（设置页顶部「设置」、收藏地图工作区标题）共用一个字号与行高档，图标与文字作为一个整体对齐；标题不再借用正文标尺。
- 唯一实现：`ui_token::page_title` 定义字号、行高与图标间距。`ResolveTitleGroup` 按文字自然宽度将图标和文字整体居中。`CMenus::RenderSettings` 用稳定 ID 缓存标题，保持单行和标题字号。`ui_widget::PageTitle` 提供工作区标题。
- 设置页在菜单坐标下测量和预热文字。屏幕变窄时，居中的标题组可以向两侧延伸。
- 禁止的反面写法：标题字号写死 16 或 `font::HEADLINE_LG`（曾把「设置」压成正文观感）；标题前面自己 `DoLabel` 画图标导致换语言后错位；工作区标题用 `h * 0.72f` 按行高反推字号；**文字按整行 MC 单独居中、图标再挂到左边**（组重心偏左 (图标宽+缝)/2，实机看着就是没对齐）；**把实测宽度直接塞给标签当最大宽度，或用 `(int)` 向下截断**（中文无空格，宽度差半个像素就被 `text.cpp` 的 "word can't be fitted" 分支在字间断开——「设置」变成上下两行，且与窗口比例无关）；长语言标题把文字矩形裁到行宽以内（同一处断行的另一条路径）。

### 2.11a 返回按钮（back button）

- 定义：页面、工作区或全屏子页顶栏的「返回」是导航动作，优先使用纯图标按钮（左箭头 `EQmIcon::ARROW_LEFT`，字体回退 `FontIcons::FONT_ICON_CHEVRON_LEFT`），不占文字胶囊宽度；图标按钮必须带悬停气泡及「返回」文案。
- 唯一实现：返回图标按钮走统一图标按钮入口 `CUi::DoButton_QmIcon`（与 `ui_widget::DoIconButton` 同一绘制路径），方形按钮对齐顶栏行高，悬停/选中反馈由公共按钮表面负责；截图水印编辑器顶栏是当前接入点，其它页面新增或改造返回入口时复用同一图标、按钮入口与气泡文案。
- 禁止的反面写法：顶栏放带「返回」文字的大胶囊代替导航图标；同一行同时出现文字返回和图标返回；只画箭头但不挂 tooltip/可访问名称；用刷新、撤销、撤销箭头等语义不匹配的图标冒充返回；把返回图标写死为 16px 并随行高反推字号（应使用图标按钮自带墨迹尺寸，保持全局图标同观感）。

### 2.12 页面页签字号（page tab font）

- 定义：页签条文字只有一档字号，设置页页签与工作区页签并排看起来一样大。
- 唯一实现：`ui_token::settings::TAB_FONT_SIZE`（`UiTokens.h`）+ `ui_token::settings::TAB_HEIGHT`；`DoButton_MenuTab` / `DoMapWorkspaceTabs` 显式传该档值。资源页子页签按标签实测宽度分配槽位（等宽会让最长标签被裁半字），仅当整条物理放不下时按比例缩字号兜底，正常宽度保持固定档。
- 禁止的反面写法：`DoButton_MenuTab(..., -1.0f, ...)` 让行高反推字号（26 行高推到 15.4，与 13 档并排就露馅）；两个页面各写一个字号。

### 2.13 面板间距（panel spacing）

- 定义：页面级面板的留白只有三档——面板之间的缝（8）、内容到面板边缘的内边距（10）、面板外缘到窗口边缘的外距（8）。
- 唯一实现：`ui_token::panel::{GAP, PADDING, MARGIN}`（`UiTokens.h`）；消费点 `QmBrowserPanelLayout` / `QmResolveBrowserBottomInset`（`browser_status_layout.h`）、`ResolveSettingsShellLayout` 的 `SETTINGS_SHELL_GAP` / `SETTINGS_PANEL_MARGIN`（`SettingsPageLayout.h`，内容区内缩仍取 `PADDING`）、`CMenus::RenderDemoBrowser`（`menus_demo.cpp`）、菜单壳层全局安全区 `Screen.Margin(MARGIN)`（`menus.cpp`）。
- **外距只算一次**：壳层已对 `Screen` 应用过 `MARGIN` 的四边安全区，页面再无条件切一次 `MARGIN` 会变成 16。页面必须用 `QmResolveBrowserBottomInset(*Ui()->Screen(), MainView)` 按「整屏底 − 页面底」算出已内缩量，只补足差值；回放/幽灵视角下安全区不生效时自动补满 8。最终「面板底 → 窗口底」恒等于 `MARGIN`，与窗口缩放无关。
- 禁止的反面写法：调用点写 `HSplitBottom(10.0f, ...)` / `Margin(12.0f, ...)`；三个页面各用一套 8/10/12；面板间隙、内边距与外距互相顶替——底边留白拿 `GAP` 当外距、或把设置页内容区内缩改成 `MARGIN`（8）让整页缩水 2px，都属于这一条；**只改常量名字却不去算实际叠加量**（改 `GAP`→`MARGIN` 两者同为 8，视觉不变，安全区仍被重复叠加）。

### 2.9b 列表卡片（list card）

- 定义：网格或列表里的一张卡，两种形态共用同一条几何路径：`STACK`（头部标题/副标题/尾部区 + 内容 + 可选底栏）与 `ROW`（前置区 + 主体 + 可选尾部槽）。组件只定「一张卡占多大、各部分从哪切、外壳怎么画」。
- 唯一实现：`qm_list_card::ResolveLayout` / `EAxis` / `SMetrics` / `SOptions` / `SLayout` / `DrawShell` / `DrawStaticShell`（`src/game/client/QmUi/QmListCard.h`）；圆角 `ui_token::radius::CARD`（资源卡片这一档传 `MENU`）、内边距 `ui_token::settings::CARD_PADDING`、描边 `ui_token::feedback::HOVER_BORDER`。接入点：`CMenus::RenderSettingsBindWorkshop`（`bind_workshop_ui.cpp`，STACK + DrawShell）、`RenderAssetsCardShell`（`menus_settings_assets.cpp`，STACK + DrawStaticShell）、`CMenus::RenderSettingsTeeSkinList`（`QmCardCatalogTee.cpp`，ROW，内边距 0 保持原观感）。
- 禁止的反面写法：卡片里自己写内边距与圆角再调 `DrawRoundedSurface`；在命中已由 `CListBox` 登记时再调 `DrawShell`（会抢命中，静态壳用 `DrawStaticShell`）；把数据加载、缩略图任务、预览缓存、入场动画塞进组件（资源页与皮肤页各有一套独一份的预算与调度）；把列表卡片当设置卡片用（折叠、卡间阴影、deck 测量不属于它）；**卡片头部文字四边用同一个 `Margin` 内缩**——纵向只能留 6（头部高度固定 30/40，标题行 + 作者行要靠这段空间），横向同档 6（`ui_token::spacing` 的固定档），直接调大到 8 以上会把作者行压成 6px 高。
- 列表容器（`CListBox`、语言/主题/资源列表）底色统一取 `ui_token::list::CONTAINER_BACKGROUND` 并经 `ScaleBackgroundAlpha` 缩放；带标题列表的标题内容上方留 `ui_token::list::HEADER_TOP_PADDING`，圆形操作按钮不贴顶。资源页卡片静态壳取 `ResolveConfiguredControlSurface()`，不再自带深蓝色。

### 2.9b-1 Tee 落水预览（Tee drowning preview）

- 定义：在 Tee 外观卡片里用实体层 tile 拼出底部整排实心地板墙与上方 freeze 区域，Tee 站在地板上完整显示；模式只切换这个预览框，不影响上方的玩家预览。
- 唯一实现：`ResolveSettingsTeeDrownPreviewLayout`（`QmCardCatalogSkinMetrics.h`）负责内框、地板、freeze 区域、Tee 基点和固定 tile 尺寸；`CMenus::RenderSettingsTeeDrownPreview`（`QmCardCatalogTee.cpp`）只用 `RenderTile`/实体层小图绘制 `TILE_SOLID` 与 `TILE_FREEZE`，再用游戏 `RenderTee` 画 Tee；度量取 `ui_token::tee_preview`。
- 禁止的反面写法：在设置页启动地图渲染或加载完整实体层；为预览另写一套 Tee 皮肤解析（应走 `FindUnprefixed`，与皮肤列表一致）；用程序化水色、波浪或气泡冒充 freeze 实体层；把墙体放在左侧、让 Tee 被预览框裁掉；把模式状态接到上方玩家预览；预览里套用 `cl_skin_prefix` 让玩家看到的皮肤与正在编辑的条目不一致。

### 2.9c 标签（tag）

- 定义：一颗**尺寸固定**的胶囊，承载「本地 / 网络 / 跟随 / 地图标签」这类状态词或分类词。它不是按钮：可点语义（命中、动画、禁用）留在调用点，组件只管外形与配色。
- 唯一实现：`ui_tag::{HEIGHT, PADDING_X, RADIUS, FONT_SIZE, EColorMode, SColors, Resolve, MeasureWidth, FitRect, Draw, DrawInRect, DrawSwapInRect}`（`src/game/client/QmUi/UiTag.h/.cpp`）。高度 16、水平内边距 6、圆角 8、字号 `ui_token::font::SMALL`，全部是常量——同一排标签永远等高、等圆，只有文本长度影响宽度。`UiScale` 只给「整个面板按可用空间缩放」的场景（服务器信息面板）用，同一次绘制传同一个值。
- 标签切换（tag swap）
  - 定义：同一颗胶囊的状态词变化时，旧词上滚退场、新词从下方归位，胶囊宽度与底色随进度一起过渡；不是简单透明度淡入淡出。
  - 唯一实现：`ui_tag::DrawSwapInRect` + `qm_text_swap`（`ui_token::motion::TEXT_SWAP`）；胶囊右缘钉在槽位右缘、宽度从旧词宽插值到新词宽、底色按进度混合，两者都在胶囊矩形内裁剪，父层透明度仍只乘一次 `ScaleControlAlpha`。资源卡片在下载完成/删除回迁时让「网络 ↔ 已下载」走这条过渡。
  - 禁止的反面写法：状态词变化时直接 `DrawInRect` 换文字；用整颗胶囊的淡入淡出让旧状态直接消失；把新旧标签叠在槽位外面或不做胶囊裁剪导致越界；给过渡另写一套时长/曲线而不是复用 `qm_text_swap` + `TEXT_SWAP`。
- **三种颜色来源，调用点不许自己写 fill**：
  1. `RANDOM_FIXED`：由标签文本哈希出**莫奈色板的下标**（`ui_token::tag::MONET_PALETTE`，12 色相 × 4 变体 = 48 色：罂粟红 / 赭橙 / 麦黄 / 橄榄 / 苔绿 / 灰绿 / 雾青 / 湖蓝 / 群青 / 紫罗兰 / 丁香紫 / 玫瑰粉，每个色相有浅灰 / 浅艳 / 深灰 / 深艳四档）。同一个词永远同一色，跨会话、跨机器稳定——「随机」只发生一次，之后由哈希钉死，所以不需要存颜色配置，也不会换会话变色（地图标签、用户自建标签）。**为什么是固定色板而不是 HSL 等距生成**：莫奈的关键在「低饱和 + 相近明度」，按色相均分会跑出高饱和青绿与紫红；48 色里每个色相的明度是**按感知亮度反解**的（两档 0.50 / 0.42），所以黄不会亮到发白、紫不会暗到发黑。**取色要打散**（`ui_tag::MonetPaletteIndex`）：数组按色相分组写，索引换算是「变体在外、色相在内」，相邻种子不会落在同一色相的深浅变体上。**索引不按添加顺序轮转**：顺序是玩家拖动排的，按位置取色会让一次拖动把整排颜色全换一遍。
  2. `FIXED`：调用点给语义色（本地 = 绿、网络 = 蓝灰），整颗胶囊用它。
  3. `DERIVED`：调用点给基色，按固定公式加深一档（`× 0.72`）（跟随标签跟好友卡片同色系，但比卡片更实）。
- 取色器（`CUi::ShowPopupColorPicker`）里的「预设 · 莫奈」组**直接引用同一张色表**（`ui_token::tag::MONET_PALETTE`，48 格按色相分组、8 列布局一行两个色相），不在取色器里再抄一份 RGB：改了色板，标签与预设一起变。该组只读、点击直接应用，名字按色相重复四次（连续四格就是同一色相的四档，格宽只够 3~4 个汉字）。
- 胶囊**不描边**，文字**不按填充亮度自动翻色**：文字统一取 `ResolveConfiguredTextColor()`（用户「文本颜色模式」那一档）。1px 亮边会让标签读成一张小卡片，抢列表卡片的层级；自动翻色会让同一屏出现两套文字色。
- 接入点：资源卡片状态徽章（`AssetsCardStatusReadyColor` / `NetworkColor`，FIXED）、好友列表「跟随」药丸（accent 色，DERIVED）、地图标签面板的已审核标签与「当前标签」行（RANDOM_FIXED，同一词在两处同色）；用户自建标签存 `QmMapTags::CLocalTags`（`qm_local_map_tags.txt`，仅本地、不上传）。
- 地图标签面板的版式（自上而下）：标题 + 右上角两颗图标按钮（**上传本地标签供审核** + 刷新，说明只在悬浮提示里） → **`本地标签：`（第一行）**：自己给这张图打的词，空时只有一颗 `+` → **`云端标签：`**：已审核标签（点击 = 赞同，可换行往下长；空态就写在这一行「当前暂无标签」，不再单独占一整块列表区）→ **`标签示例：`（钉在面板底边）**。中间整块空间归云端标签，`本地标签` 不再被底部留白推到面板下半部分。
- 标签行的**行内输入框**：点 `+` 后输入框长在 `+` 原来的位置，与胶囊同高（`ui_tag::HEIGHT`）、同一行，底栏行数与高度都不变——不允许另起一行把上面的内容顶上去，也不允许输入框比同一行的胶囊更高。点 `+` 即把焦点交给输入框（不用再点一次）；点行外或输入框失焦 = 放弃这次添加，清空并收起、把 `+` 还回去（点示例不算放弃）。
- 行内小动作按钮（`+` 加标签、`×` 删标签）边长统一取 `ui_token::server_info::TAGS_ACTION_SIZE`（= 胶囊高 16），两颗粒按钮视觉等大；不允许一颗写 14 一颗写 12。**两颗都走 `DoButton_QmIcon`**（圆底、悬浮反馈、图标墨迹居中由同一件提供），不要自绘圆底再调 `DrawQmIcon`——自绘版取的是通用 `TINT_PART`，与 ICON role 不是同一色阶，并排能看出不是一套件。
- 本地标签的两种交互**必须共用一颗胶囊**（`MapTagsPanel.cpp`）：**单击 = 展开/收起它自己右侧的 `×`**（`×` 的宽度与透明度按进度从 0 生长，收起动画播完才清「正在绘制」的那颗，换一颗则从 0 重新长）；**按住移动超过 `ui_token::spacing::XS` = 池内拖动排序**（复用选项池的 `SQmPieOptionPoolDrag` 骨架 + `QmResolveChipDropSlot`，落点画插入竖线、拖动中画幽灵胶囊；松手写 `QmMapTags::CLocalTags::Move`，顺序落盘 `qm_local_map_tags.txt`）。拖动中的 `DoButtonLogic` 返回值一律忽略，否则松手会被当成一次「点击展开」。云端标签显示的文本带「×N +1」后缀，取色 key 必须传词本身（否则赞同数一变整颗胶囊就换色，同一个词在本地/云端也不同色）。未展开的标签**不占 `×` 的位置**；行末恒留一个动作位（收起时 `+`、输入时输入框），标签再多也不把它挤掉。
- 面板里的图标按钮即使当前无事可做也画成**正常亮度**：禁用外观会压暗图标再加一条红斜线，玩家看不出它是什么。可用时机由点击处理决定，原因写进悬浮提示；提示必须走 `DoToolTipForRect`（矩形悬浮）——禁用按钮不会登记热项，普通 `DoToolTip` 的「热项 == 自己」判定会让整条提示消失。
- 服务器信息页的行制（同一页四张卡共用一个读法）：一行 = 「标签列 + 值列」，行高 `BODY_SIZE × ROW_HEIGHT_RATIO`、标签列宽 `LABEL_WIDTH`，两列都以**同一个基线**绘制——标签走 `DoMenuLabelStreamed`，值走 `RenderIngameServerInfoValueCached`，两者必须都经 `RenderLabelTextContainerAligned` 出图（在矩形左上角裸画 `RenderTextContainer` 会让值比标签高半个字高）。备注行、收藏开关行与上面的字段行同高同列同间距，不再各自带 `NOTE_*` 度量或额外空行。
- 布尔开关全站只有一颗件：`ui_widget::Toggle` + `ResolveBooleanControlLayout`（轨道宽 = `max(SwitchMinWidth(正文), 行高 × SwitchTrackAspect)`）。服务器信息页的收藏开关也用这颗件，但尺寸取**绝对档**（`settings::ROW_HEIGHT` 20 × `SwitchTrackAspect` 1.65 = 33），不跟本页行高（22.5）走——跟行高走会比设置页大一圈，两处并排读作两个控件。行内垂直居中，标签列与值列的基线不受影响。
- 行内输入框（地图备注等）的**文字比同行标签小一档**（`FontSizeBody × 0.85`）：正文 15 号塞进 22 高的胶囊会顶满上下边距，读起来比左侧标签还重。
- 禁止的反面写法：自绘胶囊再调 `DrawRoundedSurface`；字号/内边距/高度跟着所在行高或卡片宽度变；每次进游戏重新随机一次颜色（必须由标签文本决定）；给标签加描边；把「提交到服务器」和「加到我自己的标签」混成同一个动作；把审核规则写成面板正文（应进上传按钮的 tooltip）；把行内输入框塞进第二行、或让它比同行胶囊高；给图标按钮配可能为假的 `Enabled` 再指望普通 `DoToolTip` 出提示；常驻一排 `×`（删除钮只在点击后出现）；另写一套拖动排序状态（池内排序与选项池换池共用同一骨架，只有落点计算不同）。

### 2.13b 绑定菜单叠层（bind menu overlay）

- 定义：玩家可以建立多个互相独立的绑定轮盘；每个轮盘拥有自己的名称、条目、触发键、预览样式（身份、语录、资源、自定义）和呈现布局（轮盘或面板）。内置四个样式轮盘只是默认实例，不是条目分组上限。轮盘与面板共用同一份条目数据、输入状态和视觉预览。**按下触发键打开，松开触发键必定关闭并应用当前悬停项；点击条目也应用并关闭。** 两种布局共用虚拟光标。打开期间由菜单处理鼠标移动、按下和滚轮，键盘操作继续传给游戏，触发键松开仍交由绑定系统处理。
- 唯一实现：`qm_bind_menu_preview::BuildLayout` / `BuildIdentityLayout` / `WheelItemRect` / `HitTest`（`src/game/client/components/qmclient/bind_menu_layout.h`）、`Render` / `RenderOption`（`src/game/client/components/qmclient/bind_menu_preview.cpp`）、`CQmBindWheelState`（`src/game/client/components/qmclient/bindwheel_state.h`）、`CBindWheel`（`src/game/client/components/tclient/bindwheel.cpp`）、`ui_token::bind_menu::*`（`src/game/client/QmUi/UiTokens.h`）。
- 身份条目必须把本体、分身各自的名字和战队画在独立资料行里；窄轮盘卡片改为头像行 + 姓名行 + 战队行，不能把两行资料硬塞进左右分栏。轮盘按可用面积取半径，条目互不覆盖且四角完全落在外圈背景内；超过单环容量时走内外双环，内环半径和卡片都小于外环。设置页预览保留完整视觉尺寸，游戏内轮盘使用更小的屏幕占比。**面板在屏幕正中定位**，不沿用计分板或设置页的顶部锚点。
- 资源条目一次表达实体、游戏、表情、粒子、HUD、额外、箭头、界面光标、强弱图九类贴图；宽卡片用三列类别格展示完整组合，窄轮盘卡片只展示前两类并用 `+N` 收尾。资源菜单的行高取 `ASSET_PANEL_ROW_HEIGHT_ROWS` / `ASSET_WHEEL_CARD_HEIGHT_ROWS`，不得复用身份卡高度把九行文字压到不可读。
- 触发命令使用稳定轮盘 id：`+bindmenu <id>`；默认 id 为 `identity/chat/assets/custom`，新建轮盘由客户端生成唯一 id。旧 `+bindwheel` 继续打开全部旧版公共条目，旧 `delete_all_bindwheel_binds` 只清理旧公共条目，不得清空按轮盘持久化的新条目。
- 旧版迁移只能读取 `exec <cfg>; +bindwheel` 指向的配置文件并在弹窗中预览；应用后为每个旧按键建立独立轮盘并复用原触发键，源 cfg 不移动、不删除、不改写。迁移弹窗必须显示源文件、目标轮盘名、样式和条目预览。
- 轮盘和面板都走同一套淡入 + 缩放入场/退场；面板与轮盘都必须先切到屏幕映射再绘制，不能只在轮盘分支切映射。
- 面板和轮盘只画一层表面：`ResolveConfiguredInterfaceSurface(Alpha, ui_token::panel::SURFACE_COLOR_SCALE)`，与计分板同源；不得再叠加内圈、中心 Hub、条目卡片底色、描边、阴影或强调色块。文字取 `ResolveConfiguredSecondaryPanelTheme()` 的文本角色，悬停只提高文本亮度，完整内容通过条目外侧的 tooltip 浮层显示。
- 语录与资源以绑定名作短标题：常规只画标题，悬停时在条目外侧显示完整语录或九类资源组合，不得在条目内部撑开第二段布局。设置页选中已有语录后回填标题、内容和队伍聊天；选中已有资源后回填标题并原位保存当前九类贴图，新增成功后清空输入与选中项。设置页列表的选中/悬浮反馈必须延后到 `Item.m_ContentRect` 绘制，不能铺满更宽的 `m_Rect`。
- 禁止的反面写法：把四个样式当成全局唯一条目分组、导致一个按键的旧轮盘只能在 Custom 中看到；给面板单独再做一套列表或身份预览；用 `Esc` 打开/关闭/应用；菜单打开时清空键盘输入，或把菜单内的鼠标按下传给游戏绑定；面板松开触发键后仍留在屏幕上；在面板或轮盘底部补操作提示；给轮盘画内圈/中心底色或给条目加卡片背景；把 `exec` 脚本原文当身份条目的主视觉；在设置页用固定十行高度撑出空白预览；迁移时改写或删除旧 cfg。

横向对比：

| 组件 | 触发 | 光标与输入 | 结束方式 |
| --- | --- | --- | --- |
| 表情轮盘 | `+emote` 按下 | 游戏内虚拟光标，不显示系统鼠标 | 松开触发键提交悬停项 |
| 计分板 | 计分板键 | 系统鼠标光标，显示期间屏蔽游戏操作 | 再次按下或按释放语义关闭 |
| 绑定菜单·轮盘 | `+bindmenu <id>` 按下 | 游戏内虚拟光标接管鼠标，键盘继续控制角色 | 松开触发键或点击条目应用并关闭 |
| 绑定菜单·面板 | `+bindmenu <id>` 按下 | 面板固定居中，共用虚拟光标和鼠标处理，键盘继续控制角色 | 松开触发键或点击条目应用并关闭 |

### 2.14 对比表：三类动效机制

| 机制 | 何时用 | 布局占位 | 唯一实现 | 禁止混用 |
| --- | --- | --- | --- | --- |
| 卡片入场/高度过渡 | 卡片出现、内容高变化 | 由 deck 测量，过渡期高度连续 | `SettingsCardMotion.h` + `CUiV2AnimationRuntime` | 用它做单行显隐 |
| 从属行展开 | 一组行随主控值出现或消失 | 收起时立即停止命中，退场结束后释放全部占高 | `SettingsDependentRows::Reveal` | 用固定高度留白冒充 |
| 互斥分支切换 | 同一槽位二选一/三选一 | 槽高恒定 | `CSettingsExclusiveReveal` + `CSettingsExclusiveBranchScope` + `SlotPadding()` | 用它写从属行（白占一档槽高） |

### 2.8b 控制台日志滚动（console log scroll）

- 定义：控制台日志的滚轮、翻页、滑块与触控拖动共用全站滚动物理；偏移以像素推进、读取时折回「整行 + 亚行余量」，贴底时新日志自动跟随。滚轮每档以 5 行为基准，按全站倍率缩放，最多 8 行，并按可见行数兜底。
- 唯一实现：`CQmConsoleScrollRuntime`（`src/game/client/QmUi/QmConsoleScroll.h`）+ `CQmScrollState` / `QmNativeWheelScrollConfig`，行数解析走 `QmConsoleWheelLines`（`console_scroll.h`）与 `QmResolveWheelLineCount`（`QmUi/QmScroll.h`）；调用点 `CGameConsole::CInstance::OnInput`、`CGameConsole::OnRender`（`src/game/client/components/console.cpp`）。
- 禁止的反面写法：在控制台里自己写 `m_BacklogCurLine += 行数` 直跳滚轮；拖动滑块走弹簧（应跟手）；新日志到达时搬整型行锚而不是按内容增长量抬高偏移；另写一套平滑时长或阻尼；把 `qm_ui_scroll_step` 当像素步长除以行高来求行数。

### 2.8c 覆盖式滚动条（overlay scrollbar）

- 定义：铺在内容上层、不占内容宽度的滚动条。轨道长度等于宿主视口，两端各内缩一档；常规滚动面滑块长度按「视口高 / 内容总高 × 轨道」求，夹在最小滑块与轨道之间；目录型网格（`SETTINGS_GRID` / `GRID`）用平方根压缩长度比例，使 1k 与 7k 项仍产生可见的滑块长度差，而不是一起坍缩到最小值；位置由进度决定（0 = 顶部/最旧）。内容装得下时不出现。
- 唯一实现：滑块长度统一走 `QmResolveScrollThumbSize`（`src/game/client/QmUi/QmScroll.h`），实机 `CScrollRegion::DoSlider` 与预览/覆盖式滚动条 `CQmScrollController::PreviewFrame` 都不得另写比例；`ui_widget::ResolveOverlayScrollbarFrame`（`src/game/client/QmUi/UiForms.h`）委托后者，绘制走 `ui_widget::DrawScrollbarHandle`；滑块悬浮/按下放大的热项必须由 `CUi::DoButtonLogic` 登记，控件才会画大。
- 禁止的反面写法：各页面自己算轨道与滑块；目录网格继续套固定 36px 最小高度或另写一套线性比例；用固定像素上限截断滑块长度；只画滑块、不登记热项导致悬浮不变大；另写一套放大像素。

### 2.8d 控制台顶栏按钮（console toolbar button）

- 定义：控制台筛选与动作按钮的出现、消失都走同一条存在度；同一按钮换文案时复用槽位并平滑过渡宽度，按钮宽度、透明度和命中一起收放，任意两颗实际可见的按钮之间保留同一档固定间距，目标集合决定是否折成两行，选中底色取全局强调色的派生档。分类筛选为多选：点亮表示保留该类日志，熄灭并显示禁用图标表示排除；「全部」只在四类都保留时点亮，点击后恢复全部；四类可以全部熄灭，此时日志区为空，顶栏按钮仍保留，任一点亮的分类或「全部」都能恢复。
- 唯一实现：`QmConsoleUi::CToolbarPresenceMotion`、`QmConsoleUi::LayoutToolbarAnimated`、`QmConsoleUi::ToolbarFlowGap`、`QmConsoleUi::ToolbarFlowWidth`、`QmConsoleUi::ResolveToolbarWidth`、`QmConsoleUi::ResolveConsoleButtonFill`、`QmConsoleUi::Button`（`src/game/client/QmUi/QmConsoleUi.h`）；筛选语义 `QmToggleConsoleLogFilterCategory` / `QmConsoleLogFilterButtonActive` / `QmNormalizeConsoleLogFilterMask`（`src/game/client/components/qm_console_log_filter.h`）；显隐动效取 `ui_token::motion::NAVIGATION_APPEAR`、文案宽度取 `ui_token::motion::TAB_SWITCH`，调用点 `CGameConsole::OnRender`（`src/game/client/components/console.cpp`）。
- 禁止的反面写法：动作集合变化时瞬切按钮或只淡文字不缩宽度；把搜索/取消、展开/收起拆成两颗按钮同时一缩一长；用当前动画宽度决定折行；隐藏槽位吞掉左右按钮之间的间距或让间距随存在度缩到 0；选中底色取控制台命令语法色或在调用点写裸 `ColorRGBA`；显隐和选中共用同一条 `ALPHA` 轨道；把分类筛选退回单选、去掉排除图标，或把空掩码强行回退成全部。

### 2.8e 控制台类型切换与远程头部（console type switch）

- 定义：本地/远程控制台是同一面板的两种内容；切换时背景、边框、阴影和顶部栏按同一条 0→1 混合轨道过渡，远程头部文本单独走存在度入场/出场；类型混合轨道从当前值续接，F1/F2 切换时头部重新入场。远程与本地共用同一档 `qm_console_font_size` 字号，日志、头部、页脚不再各用一套字号。
- 唯一实现：`QmConsoleUi::ResolveConsoleTypeBlend`、`QmConsoleUi::MixColor`（`src/game/client/QmUi/QmConsoleUi.h`）；远程头部存在度 `QmConsoleUi::CToolbarPresenceMotion<1>`（`CGameConsole::m_HeaderPresenceMotion`）；调用点 `CGameConsole::OnRender`、`CGameConsole::Toggle`（`src/game/client/components/console.cpp`）。类型混合取 `ui_token::motion::TAB_SWITCH`，头部取 `ui_token::motion::NAVIGATION_APPEAR`。
- 远程角色色：`ui_token::console_remote`（`src/game/client/QmUi/UiTokens.h`）只放远程背板、边框、投影三档灰紫/玫红，属于远程状态的角色色，不是玩家逐项配置项。
- 禁止的反面写法：本地/远程整块硬切；一个 `ALPHA` 轨道同时承担类型混合和头部显隐；远程顶部用裸 `TextRender()->Text` 直接瞬移；切换时把两份日志同时画出做交叉淡化；远程与本地各写一套顶栏行高、文字基线或字号；远程固定写死 `10` 或另抄一套 `ColorRGBA(0.4f, 0.2f, 0.2f, ...)` 暗红；顶栏/页脚固定高度不跟 `ConsoleHeight` 收缩（主体已收起，横条还留在屏幕上）。

### 2.8f 控制台页脚状态行与输入提示区（console footer / hint block）

- **定义**　本地与远程控制台共用底部页脚，左侧显示 `行 x - y（当前/已锁定）`，右侧显示快捷键。输入行下方最多显示 3 行提示。空输入占 0 行，搜索匹配占 1 行。候选条、按键占用警告和语法诊断各占 1 行，余下空间优先显示用法，无候选时帮助最多占 2 行。
- **按键占用**　在本地控制台编辑顶层 `bind` 时，按光标所在语句的完整组合键显示已有命令。输入子命令时仍提示外层按键。警告不阻止回车执行。
- **唯一实现**　`QmConsoleUi::ResolveCommandHintRows` 分配行数，`QmConsoleUi::ResolveConsoleHintReserve` 计算占位（`src/game/client/QmUi/QmConsoleUi.h`）。`QmConsoleSyntaxUi::FormatBindWarning` 读取当前绑定，`CGameConsole::OnRender` 绘制提示和页脚。
- **禁止的反面写法**　远程与本地各写一套页脚或高度，空输入固定预留提示行，把帮助与用法挤到同一行，提示换行后越过页脚，为提示区另写一套行高或留白常量，把按键占用标成语法错误。

### 2.8f.1 命令输入装饰（command input decoration）

- 定义：F1、F2 与 Bind Studio CFG 共享控制台语法、诊断和补全上下文。嵌套命令按层着色，每层颜色覆盖该层的引号、空白、分号和 token。错误文字覆盖对应字节，未闭合引号只标记开引号，下划线沿实际排版绘制。控制台的 Ghost Text 从输入光标接续绘制，使用行末剩余宽度。
- 唯一实现：`QmConsoleSyntax::Analyze` 产生 UTF-8 字节区间，`QmConsoleSyntaxUi` 负责错误色叠加，`QmConsoleUi::DrawDiagnosticUnderlines` 消费换算后的选区字形范围。
- 禁止的反面写法：把 Ghost Text 写进真实输入缓冲区，或用未换行的文本宽度定位错误下划线。

### 2.8g 终端按钮折返手势（start menu console toggle）

- 定义：主页右下角终端按钮在控制台打开/关闭动画期间仍可点按；主页每帧把按钮的真实命中矩形登记给控制台，控制台在自己的输入趟按「按钮内按下、按钮内释放」判定一次开关，因此动画中每次释放都能折返，且不会把打开动画首帧的同一次点击立刻又关掉。
- 唯一实现：`QmConsoleUi::CStartMenuTogglePress`（`src/game/client/QmUi/QmConsoleUi.h`）、`CGameConsole::RegisterStartMenuToggle` / `CGameConsole::UpdateStartMenuToggle`（`src/game/client/components/console.cpp`）；登记点 `CMenusStart::RenderStartMenuImpl`（`src/game/client/components/menus_start.cpp`）。
- 禁止的反面写法：动画期间直接让主页跳过输入（按钮永远点不到）；在主页背景渲染趟直接处理点击（同一次点击被控制台和主页各算一次）；按下发生在控制台激活之前也算作折返；按钮矩形跨帧复用导致切页后误点。

### 2.19b 地图预览面板（map preview panel）

- 定义：服务器列表与投票页的地图预览是同一个二级面板：标题与右侧说明、实体层开关、离屏地图画布、拖拽平移与滚轮缩放共用一份实现和一份 LRU 缓存；调用点只提供地图名、说明文字和缺图时是否允许自动下载。
- 唯一实现：`CQmMapPreviewPanel`（`src/game/client/components/qmclient/map_preview_panel.h`，缓存与离屏渲染在 `.cpp`）、`CQmBrowserMapPreviewView` + `QmBrowserMapPreviewInput`（同目录 `browser_map_preview.h`）、`CQmBrowserMapPreviewLoadJob`（`browser_map_preview_loader.h`）；入口 `DoIconButton` 只用 `EQmIcon::EYE`。
- 禁止的反面写法：投票页另画封面缩略图或整图适配作为“预览”；两处各建一份地图缓存；在调用点复制拖拽/缩放/实体层开关；把地图画布塞进事实行排版（预览必须以地图为主体）。

### 2.19 圆角与胶囊（radius / capsule）

- 定义：表面形状只由「半径」决定。半径取控件短边的一半即胶囊端头，取短边一半且宽高相等即正圆；宽度明显大于高度（≥1.8 倍）时按半高取端头。
- 唯一实现：`ui_widget::DrawRoundedSurface`（`src/game/client/QmUi/UiSurface.h`）+ `ResolveRoundedSurfaceCorners`。给了非零半径又传 `IGraphics::CORNER_NONE` 的调用点一律按四角全圆处理。
- 胶囊端头档位（capsule seam）：配置项 `qm_ui_capsule_style` 与 `qm_ui_capsule_apple_strength` 只允许经 `QmEffectiveCapsuleSeam()` 换算成 `m_CornerSeam`（0 = 普通端头，0.5 = 丝滑直边，1.0+强度 = 苹果三段式端帽）。该函数与 `QmEffectiveCornerSmoothing()` 并列，任何要画胶囊端头或复制面板圆角掩码的调用点（`DrawRoundedSurface` 内部、模糊掩码、HUD 小地图、作者名牌、地图预览）都取这一个入口。
- 禁止的反面写法：同时传半径与 `CORNER_NONE` 期望方块（要方块应把半径给 0）；在调用点自行判断走引擎四角接口还是 SDF；把贴图内容裁成胶囊（贴图只做内收缩进圆头）；在调用点重写 `qm_ui_capsule_style == 2 ? 1.0f + ... : (== 1 ? 0.5f : 0.0f)` 这类三元式（分档容易写反，投票页地图预览就曾写成 `== 1 ? 0.0f : 1.0f`，与同屏其余五处端头相反）。

### 2.15 玩家信息卡（player card）

- 定义：玩家页一名玩家一行，整行一张卡，与服务器浏览器「好友」页同一种读法：左边角色头像、中间名字与战队两行、右侧一排动作图标（好友 / 静音 / 屏蔽表情 / 跟随 / 复制皮肤）。没有选中态，也没有右侧展示页。
- 唯一实现：`QmPlayersUi::PlayerRowLayout` / `QmPlayersUi::PlayerIconRow`（`src/game/client/QmUi/QmPlayerCard.h`），列表为单列 `CListBox`（`src/game/client/QmUi/QmPlayersMenu.cpp`）。
- 禁止的反面写法：点选后另开右栏展示页；把动作按钮放在展示页里；跟随用眼睛图标（应复用好友列表的播放/停止）；复制动作拆成「复制战队」之类的臆造项。

### 2.16 聊天气泡与聊天滚动条（chat bubble / chat scrollbar）

- 定义：游戏内聊天框是独立的 300 高虚拟屏，尺寸单位是「聊天逻辑单位」（1 单位 ≈ 屏幕高度/300），不是 UI 像素；消息气泡单行画成完整胶囊、多行画成圆角矩形，聊天滚动条与列表滚动条共用同一套滑块绘制入口。历史滚轮以 3 行为基准，按全站倍率缩放，最多 8 行，并按可见行数兜底。输入框激活时始终展开历史；`cl_showchat=0` 只控制常驻聊天 HUD，不能隐藏正在输入时的历史。
- 唯一实现：`ui_token::chat`（`SCROLLBAR_WIDTH/SCROLLBAR_MARGIN/SCROLLBAR_MIN_THUMB/SCROLLBAR_MAX_THUMB_RATIO/SCROLLBAR_RADIUS/SCROLLBAR_FEEDBACK_INSET_MAX_RATIO/BUBBLE_*`、`BubbleIsSingleLine`、`BubbleRadius`）+ `ui_token::feedback::HANDLE_{HOVER,PRESS}_GROW`（滑块悬浮/按下放大，与 `ui_widget::DrawScrollbarHandle` 同源）+ `src/game/client/components/qmclient/chat_scrollbar.h`（`QmChatHistoryScrollMetrics/ScrollConfig/ScrollLine/Wheel/DragToLine` 为历史滚动推进唯一入口；`QmResolveChatScrollbarFrame/QmChatScrollbarThumbHeight/QmChatScrollbarProgressFromPointer` 为滑块几何，几何本体委托 `CQmScrollController::PreviewFrame`，与列表覆盖式轨道同一条算法）（`QmChatScrollbarRail`、`QmChatScrollbarHandleHeight`、`QmDrawChatScrollbar`）；滑块绘制走 `ui_widget::DrawScrollbarHandle`（与 `CListBox`/`CScrollRegion` 同一入口），气泡圆角走 `DrawRoundedSurface`（`ResolveRoundedSurfacePlan` + `QmEffectiveCornerSmoothing` 曲线链）。
- 禁止的反面写法：在 chat.cpp 里写 `FontSize() * 0.5f` 之类的半径、给气泡另起一套 `CreateRectQuadContainer` 直绘几何（只认圆弧，和气泡自己的背景模糊会错位）、把列表滚动条的 UI 像素值直接当聊天单位用、聊天滚动条自己画强调色与卡片描边。

## 三、通用组件与行级模式

### 2.16b 聊天输入行（chat input row）

- 定义：游戏内聊天输入行最左侧的翻译、表情按钮、桌面「全体:」文字与手机「全体」前缀块共用一条行高；按钮直径、描边粗细、图标盒子与字形都从这条行高按比例派生，三者永远等高。
- 唯一实现：`ui_token::chat::input`（`ROW_HEIGHT_EXTRA/ROW_HEIGHT_MIN/BUTTON_GAP/BUTTON_BORDER_RATIO`）+ `QmChatInputRowHeight`、`QmChatTranslateButtonSize`、`QmChatTranslateButtonBorderWidth`、`QmChatTranslateButtonInnerSize`、`QmChatTranslateIconBoxSize`、`QmChatTranslateIconGlyphSize`（`src/game/client/components/qmclient/chat_input_layout.h`）；槽位步长由 `ButtonSlotWidth` 统一计算。调用点 `CChat::RenderInputButton`（`chat.cpp`）。
- 禁止的反面写法：按钮直径直接取字号（行高与前缀块各算一次就一大一小）；在小圆上画 1 单位的固定描边；把图标盒子与字形尺寸混为一谈（`DoLabel_QmIcon` 收盒子，绘制层再乘墨迹比例）；图标在盒子内再内缩一圈。

### 2.16c 聊天表情补全宫格（chat emoji completion HUD）

- 定义：点击表情按钮可浏览全部表情并在光标处插入短码。聊天输入框键入半角 `:` 或全角 `：` 时浮于光标上方的独立大图表情宫格，按可用宽度自适应列数（默认最多 8 列，16 个内置表情呈 8×2 满格展示），每格上方显示大尺寸表情图、下方居中显示短码，超出可见行数时支持滚轮与方向键行滚动，并支持进入键盘选中后的四方向导航。视觉配色继续共享 `QmChatCompletionAppearance`，不单开颜色配置。
- 唯一实现：`ui_token::chat::emoji_hud`（`src/game/client/QmUi/UiTokens.h`）+ `CQmChatEmojiHud`（`src/game/client/components/qmclient/chat_emoji_hud.h`）+ `QmRenderChatEmojiHud` / `QmRenderChatEmojiHudWithDrawer`（`src/game/client/components/qmclient/chat_emoji_hud_render.h`）；调用点 `CChat`（`src/game/client/components/chat.cpp`）。
- 禁止的反面写法：把表情补全塞回命令补全的单列文字列表（`CQmChatCommandHud`）并按文字行高压缩表情图；按聊天框宽度乘 `0.6` 强行裁窄表情面板；未进入键盘选中前拦截左右方向键抢占输入光标移动；为表情补全单独新增一套颜色配置项。

### 2.16d 聊天命令补全列表（chat command completion HUD）

- 定义：聊天输入框行首首个 token 以 `/` 开头时浮于光标上方的单列候选列表，每行两段文字（命令 + 参数 / 说明）；整个浮层使用菜单档 UI Token 圆角，面板四周、行背景与文字之间保留统一内边距，选中行取全局强调色派生底并呈胶囊，底栏常驻 `Tab`/`Enter` 应用与上下键选择的快捷键提示。面板底色取 `ResolveConfiguredHudIslandBackground()`，与聊天行菜单共用动态岛背景色/不透明度；标题与底栏分隔线使用渐隐细线，静态描边随 `qm_ui_border_mode` 显隐。
- 唯一实现：`ui_token::chat::command_hud`（`src/game/client/QmUi/UiTokens.h`）+ `CQmChatCommandHud`（`src/game/client/components/qmclient/chat_command_hud.h`）+ `QmRenderChatCommandHud`（`src/game/client/components/qmclient/chat_command_hud_render.h`）；面板/描边/文字取 `QmChatCompletionAppearance`，选中色取其中由 `ResolveConfiguredAccentColor()` 派生的 `m_SelectedBg`；调用点 `CChat`（`src/game/client/components/chat.cpp`）。
- 禁止的反面写法：在绘制点写死行内缩、圆角或底栏高度；整个浮层留下直角；选中行画成圆角矩形而不是胶囊；选中底继续取控制台命令语法色；底栏占用候选行命中区；新增一套命令补全专用颜色配置；提示文本与实际按键（`Tab`/`Enter` 应用、上下键选择）不一致；为分隔线单独画高对比实线，导致与聊天行菜单样式不一致。

命令行尾次数使用 `ui_token::chat::command_hud` 的字号、间距和透明度，空间不足时隐藏次数。

### 2.16e 聊天行内表情建议（inline emoji suggestion）

- **定义**　光标前的中文词按最长后缀匹配。多个词可以对应同一表情，同词的多个候选按本机实际采纳次数、最近采纳顺序和词表顺序排列。Shift+Tab 切换候选，Tab 替换当前词。继续输入、切换候选和直接发送均不计入次数。
- **唯一实现**　`CQmChatInlineEmoji` 负责匹配、选词、替换和淡入，复用 `CQmChatUsage` 在本地保存词与表情的对应次数。预览由 `QmRenderChatInlineEmoji` 绘制，尺寸和初始透明度取 `ui_token::chat::inline_emoji`。独立开关 `qm_chat_inline_emoji` 默认开启。
- **禁止的反面写法**　把预览写入草稿、保存整句聊天、为提示挪动正文、每帧重播淡入，或在输入法组字选词、存在选区、命令、表情宫格和玩家名循环补全时抢占 Tab。

| 补全浮层 | 触发条件 | 布局与导航 | 唯一实现 |
| --- | --- | --- | --- |
| 聊天命令补全 | 行首首个 token 以 `/` 开头 | 单列两行（命令 + 参数 / 说明），四周内边距、强调色选中底与底栏快捷键提示，上下选择 | `CQmChatCommandHud` + `QmRenderChatCommandHud` |
| 聊天表情补全 | 点击表情按钮或当前 token 以 `:` 或 `：` 开头（非命令首个 token） | 自适应大图宫格（贴图 + 短码），上下进入后支持四方向导航，溢出可按行滚动 | `CQmChatEmojiHud` + `QmRenderChatEmojiHud` |
| 行内表情建议 | 普通聊天中光标前命中中文词根 | 单条 Unicode 表情预览，多候选时 Shift+Tab 切换，Tab 采纳 | `CQmChatInlineEmoji` + `QmRenderChatInlineEmoji` |

### 2.16f 聊天行右键菜单（Chat line menu）

- **定义**　服务器消息里出现唯一在线玩家的完整昵称时，可直接向对方打招呼、私聊或观战，无需等对方先发言。入服、离服、改名和切队提示按句式识别主语，玩家离服后，玩家操作中仅保留复制名字。回复、私信、观战和静音每帧核对在线目标，弹层打开期间也会更新。私信原文的回复和复读也需要可用的私信目标。
- **唯一实现**　`qm_chat_line_target` 提取完整昵称并解析在线编号，`CChat::PopupChatLineMenu` 每帧校验操作可用性。`qm_chat_line_menu::PopupProperties` 通过 `SPopupMenuProperties` 指定大圆角外壳，静态描边随 `qm_ui_border_mode` 显隐，开合期间沿用同一轮廓。面板底色取 `ResolveConfiguredHudIslandBackground()`（动态岛背景色与不透明度），与聊天命令补全 HUD 共用同一份底板；正文、弱化文字和悬停态沿用 `ui_token::chat::completion` 的 HUD 配色；`ui_token::chat::line_menu` 只负责标题栏提亮与悬停底派生。`LayoutContent` 排列两组操作，`DrawEntryHighlight` 只在指针悬浮于可用项时绘制整行底色。
- **禁止的反面写法**　按昵称子串猜测目标、把任意引号内容当玩家、用失效编号操作新玩家，或把私信回退到公共频道。不得为压缩间距缩小点击行高，或给空闲、禁用行常驻底色；不得给聊天行菜单另起硬编码底色或脱离动态岛 / 命令补全 HUD 配色。

#### 渐隐分隔线（Fading divider）

- **定义**　分隔线从中间向左右淡出，收尖样式同时向两端变细。
- **唯一实现**　`ui_widget::DrawFadeDivider`（`src/game/client/QmUi/UiForms.h`、`UiForms.cpp`），形状由 `ui_widget::EDividerShape` 指定。
- **禁止的反面写法**　用弹层边框色画贯穿菜单的实线，或在各个菜单里分别实现渐隐几何。

| 形状 | 线宽 | 使用场景 |
| --- | --- | --- |
| `STRAIGHT`（默认） | 等宽 | 搜索结果摘要、面板分组 |
| `TAPERED` | 中间宽、两端收尖 | 聊天行菜单的消息预览下方和操作组之间、命令补全标题与底栏 |

### 2.16g 开发者徽章（Dev badge）

- **定义**　暖白色圆角底板只放深色兔子和 Dev 字标，比例为 65∶24。名牌保留原行高，徽章在行内缩小并向上留出昵称间距。标准动效中兔子偶尔轻跳，减少或关闭动效时保持静止。
- **唯一实现**　聊天、名牌和设置预览共用 `CQmDeveloperBadge` 与 `data/qmclient/developer_badge.svg` 生成的图标及文字距离场，旧后端使用同源几何。图标位移由 `QmDeveloperBadgeIconOffset` 采样，颜色和时长取 `ui_token::developer_badge`。
- **禁止的反面写法**　不同入口分别绘制徽章、让动效改变占位宽度或让徽章贴住昵称。

### 2.18 图标按钮（icon button）

- 定义：只表达一个动作、不带文字的方形/圆形按钮。刷新、重载、重试、复制这类「动词即全部语义」的动作一律用它；文字按钮只留给需要完整句子才能说清的动作（如「导入并重启」）。
- 唯一实现：`ui_widget::DoIconButton`（`src/game/client/QmUi/UiButtons.cpp`），卡头在预布局处理输入，绘制走同组件的 `ui_widget::DrawIconButton`，以 `m_TransparentInactive` 指定常态透明。悬浮时显示圆形底和描边，折叠箭头通过图标回调绘制。普通调用点走 `CUi::DoButton_QmIcon` / `DoButton_Menu_QmIcon`；图标语义固定：刷新与重试 `EQmIcon::ARROW_ROTATE_RIGHT` + `FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT`，复制 `EQmIcon::COPY`，好友与收藏 `EQmIcon::HEART`，静音 `EQmIcon::BAN`，观战与跟随 `EQmIcon::EYE`，屏蔽表情 `EQmIcon::HEART_CRACK`。禁用走 `Enabled` 形参（外观与命中一起关闭），不要用 `Flags = 0` 绕过。
- 禁止的反面写法：在卡头另画圆角矩形底，或在绘制回调里重复处理点击。用文字按钮承担刷新/复制/重试；同一语义换用别的字形（`ARROWS_ROTATE` 与 `ARROW_ROTATE_RIGHT` 混用、直接写 `"\\xEE\\x80\\xB6"` 转义）；图标按钮不给悬停气泡；禁用态直接跳过绘制（按钮数量随状态横跳，玩家看不到「为什么没有这个动作」）；边长各写一个魔数而不是随行高派生。

### 2.17 输入光标（text caret）

- 定义：所有输入框共用的光标形态与闪烁相位，样式可配（竖线 / 下划线 / 方块），相位只由绝对时间推导。
- 光标和选区共用文本排版给出的插入点。字符推进量从排版起点计算，字形左侧留白只影响笔画位置。CFG 编辑器通过 `CLineInput::SetCaretBarCenterOffsetY` 提供文字起点到高亮行中心的距离，`qm_text_caret::ResolveShape` 将竖线连同描边限制在一个字框高度内。
- 唯一实现：`qm_text_caret::ResolveShape` / `BlinkVisible` / `Render`（`src/game/client/QmUi/UiTextCaret.h`、`UiTextCaret.cpp`）；调用点 `CLineInput::RenderCaret`（`src/game/client/lineinput.cpp`）、`QmConsoleUi::DrawCaret`（`QmConsoleUi.h`）；相位与闪烁门控由 `qm_text_caret::NowSeconds` / `ShouldBlink` 统一给出；token `ui_token::text_caret::*`、`ui_token::motion::CARET_BLINK_*`；配置 `qm_text_caret_style`。
- 控制台日志定位：`QmConsoleUi::LogTextLayout`（`QmConsoleUi.h`）给日志测量、正文绘制和字符命中提供相同的左内边距与换行宽度。点击和拖选沿用正文的滚动与筛选位移，避免鼠标尖指向的字符和光标落点错开。
- 禁止的反面写法：调用点自己画光标方块（`Graphics()->QuadsDrawTL`）；保存「本框闪烁起点」导致两个输入框相位不同；把时间缓存成静态值或写死 `m_Blink = false` 让光标常亮；写死 0.5 秒闪烁或 2 像素线宽。

### 3.1 行级七词（继承自 2026-11-11 报告 §9.1，口径不变）

同一处文字在代码里有多种写法，口头沟通时「说明」「提示」「小字」「副标题」常指向不同东西。这一节只定「设置页里一行字该叫什么、该走哪个入口」。

| 术语 | 是什么 | 何时用 | 代码里唯一正确入口 | 禁止的做法 |
|---|---|---|---|---|
| **主控行** | 承载可交互控件的普通行；它的存在与父项无关 | 设置项的默认形态 | `CSettingsContentLayoutFlow::Control(id, 高度, Rect, 行前间距)`（`src/game/client/QmUi/SettingsContentLayout.h`），间距取 `ui_token::settings::RowGap / SubRowGap / SectionGap / ActionGap` | 行后再补 `Flow.Space`（双计）；把间距写在上一行的尾部 |
| **从属行** | 只有主控行**当前值**成立时才存在的行；父项关闭时立即停止指针交互，退场结束后释放占高 | 开关打开后才出现的参数行 | `SettingsDependentRows::Reveal(区块 ID, 菜单, Flow, 条件)`（`src/game/client/QmUi/SettingsRowReveal.h`） | 用禁用态/置灰冒充隐藏；用固定高度留白；在 `if` 里直接不声明（高度瞬跳、无过渡）；自己算显隐进度 |
| **行尾说明** | 同一行内、控件右侧或紧随控件的**常显**短提示 | 单位、当前值、一行内放得下的补充约束 | `DoSettingsInlineHint(CUi*, id, Row, RightReserve, 文本, m_SmallSize)`（`SettingsRowReveal.h`，内部 `TEXT_SECONDARY` + 右对齐 + 省略 + 不占行高）；控件内后缀走 `ui_widget::SInputFieldOptions::m_pTrailingText` + `ResolveInlineTrailingTextLayout`（`src/game/client/QmUi/UiForms.h`） | 写成长句或换行；为它单开一行高度；用 tooltip 代替常显提示；自己 `DoLabel` 且字号/颜色各写一份 |
| **说明行** | 独立一行、自己占行高的解释文字 | 一句话说不完、需要换行的补充说明 | `CSettingsContentLayoutFlow::Text(id, 文本, 缩进, FontSize, 行后间距, 测量, 绘制)`，字号用 `SSettingsContentMetrics::m_SmallSize` | 把它塞进行尾说明（挤爆同行）；再补 `Flow.Space`（`Text` 第 5 参本身就是行后间距） |
| **折叠行** | 「个性调整」这类「小字 + chevron」、整行可点的行，控制一段内容的展开 | 把低频高级项收进一段 | `SettingsFoldRow(...)` + `ResolveSettingsFoldRowStyle(...)`（`src/game/client/QmUi/SettingsPersonalization.h`）；展开态进 `qm_expanded_sections` | 再画分割线（已取消）；用标题字号冒充；展开态不持久化 |
| **分区标题** | 卡片内一段内容的标题 | 一张卡里有两段以上内容 | `DoSettingsSectionHeading(CUi*, Flow, id, 文本, Metrics, 行前间距)`（`SettingsRowReveal.h`） | 各卡用 `Flow.Text` 自己写一份；字号与行前间距各写一份；与分区间距叠加 |
| **卡尾动作区** | 卡片末尾的整卡级动作（「全部设为…」） | 一次性作用于整卡或整列表的操作 | 主控行 + `ui_token::settings::ActionGap(行距)`（4×） | 用分区档（2×）当卡尾；动作区前后再补 `Flow.Space` |

词汇边界：主控行/从属行讲的是**存不存在**；行尾说明/说明行讲的是**文字放在哪**；折叠行讲的是**一段内容怎么收**；分区标题/卡尾动作区讲的是**这一段是什么**。

### 3.2 从属行（Dependent row）与禁用行（Disabled row）

- 定义：从属行表示「这一行不存在」；禁用行表示「这一行存在，但当前不能改」。两者语义互斥，判定只看一条：把父项关掉，看这一行还剩什么。
- 唯一实现：`SettingsDependentRows::Reveal(区块 ID, 菜单, Flow, 条件)`（`SettingsRowReveal.h`）。区块 ID 在卡片内稳定，普通页面和搜索页的布局缓存各自持有弹簧。首次显示读取当前配置。之后仅在输入趟推进，反向切换保留当前速度。
- 占高与绘制：以墙体轮廓的类型参数为基准。`CSettingsContentLayoutFlow` 先按从属缩进和可用宽度测量完整子行，再以进度计算整个区块的占高。开关、文本、双列说明和多行输入保留自然高度。输入与绘制复用已发布的区块矩形，过渡期间与父层裁切取交集，透明度随进度变化。从属组与上下相邻行、组内相邻控件各留一份 `ui_token::settings::SubRowGap(Metrics.m_LineSpacing)`，由布局流合并已有行距，组前间距随展开进度变化，卡尾无需补空白；整组左缩进取 `ui_token::settings::SubRowIndent(Metrics.m_BodySize)`（2 个 CJK / 约 4 个拉丁字母，随字号与 UI 缩放）。
- 从属行由 `SettingsDependentRows::Reveal` 统一计算行首缩进。第一、第二层各增加一档 `SubRowIndent`，第三层起沿用第二层的左边缘。`CSettingsExclusiveBranchScope` 的分支自身缩进为 0，也不占用从属缩进层级。调用方直接嵌套从属组，由组件处理缩进上限。
- 交互：主控值关闭时立即挂起子控件的指针输入。弹簧到达收起终点后，区块退出布局。禁用行继续占高，只限制编辑。
- 禁止的反面写法：用配置条件直接跳过行声明，在卡片内静态保存从属行进度，按进度缩短滑杆或文字矩形，给单行手工恢复高度，或用固定留白代替退场。互斥内容按 §3.3 切换，手动折叠区沿用 §3.4 的折叠行。


### 3.3 互斥分支（Exclusive branch）

- 定义：同一槽位二选一/三选一，切换时槽高恒定。
- 唯一实现：`CSettingsExclusiveReveal` + `CSettingsExclusiveBranchScope` + `SlotPadding()`（`SettingsRowReveal.h`）。
- 禁止的反面写法：拿它写从属行（平白占一档槽高，正是「固定高度留白」）；两个分支同时声明两份控件 ID。

### 3.4 个性调整（Personalization reveal）

- 定义：整卡「个性调整」开关控制一整段内容的露头，不是单行从属关系。
- 唯一实现：`CMenus::PersonalizationReveal`（`src/game/client/QmUi/cards/QmCardCatalog.h`）、渲染钩子版 `QmCardRenderHook::PersonalizationReveal`（`cards/QmCardCatalog.cpp`）。需要业务名称的折叠行可传入本地化标签，仍使用同一展开状态和显隐进度。
- 禁止的反面写法：用它代替 `SettingsDependentRows` 写单行；展开状态不进 `qm_expanded_sections`。

### 3.4b 页面主标题组件（page title widget）

- 定义：页面标题的唯一绘制入口，可选前置图标；图标与文字作为一个整体按左/中/右对齐，超宽省略。
- 唯一实现：`ui_widget::PageTitle(Ctx, Rect, pLabel, Icon, pFallbackIcon, Align)`（`src/game/client/QmUi/UiOverlays.h`）；尺寸走 `ui_token::page_title`；图标字形取 `FontIcons::FONT_ICON_*`。
- 禁止的反面写法：自己算图标矩形再调 `DoLabel`（居中对齐时算错）；标题不设 `m_MaxWidth` / `m_EllipsisAtEnd`（长语言串撑出面板）；图标尺寸写死 16/18。

### 3.5 胶囊页签（Capsule tab bar）

- 定义：选中项由胶囊指示条表达，页签高度与字号走设置页档位。槽位默认等分，外观页译名超出等分宽度且总宽足够时按标签宽度分配槽位。
- 唯一实现：`ui_widget::CapsuleTabBar` / `CapsuleTabBarChrome` / `CapsuleTabBarSlotAtPoint`（`src/game/client/QmUi/UiNavigation.h`）；样式 `ui_widget::SCapsuleTabBarStyle`、`CapsuleTabBarStyleFor(表面色)`、`CapsuleTabBarStyleForSurface(表面色)`、`SettingsCapsuleTabBarStyle()`；上下文 `TabBarUiContext()`；标签按钮 `DoButton_MenuTab`（`src/game/client/components/menus.h`）；尺寸 `ui_token::settings::TAB_HEIGHT` / `TAB_FONT_SIZE` / `TAB_GAP` / `SUB_TAB_HEIGHT`。容器轨道取 `ResolveConfiguredControlSurface()`（控件底配置），滑块胶囊取 `ResolveConfiguredAccentColor()`。标签文字色统一走 `CapsuleTabBarLabelColor` / `CapsuleTabBarLabelCoverage`，只按滑块当前绘制几何与槽位的实际接触权重混合选中/未选中色并平滑过渡，不按选中下标提前变色。
- 禁止的反面写法：手写一排按钮 + 自绘滑块；页签高度按窗口高度浮出 22~28；页签字号按行高反推（与设置页不一致）。

### 3.6 分段选择（Segmented choice）

- 定义：行内多选一，值绑定配置；窄窗口默认退化下拉，调用点可传 `AllowDropdown=false` 强制保留胶囊。
- 唯一实现：`CMenus::DoSegmentedChoice` / `DoSegmentedChoiceInternal` / `DoNavigationTabs`（`menus.cpp`）、`PrepareSettingsChoice`（`src/game/client/QmUi/SettingsChoice.h`）、`SSettingsChoiceLayout`（`SettingsPageLayout.h`）。
- 禁止的反面写法：一排单选按钮；自己算等分宽度；导航型选择用 `DoSegmentedChoice`（应走 `DoNavigationTabs`）。

### 3.7 筛选胶囊（Filter chip）

- 定义：可多选/可切换的短标签胶囊，等宽网格排布，文字带左右内边距。
- 唯一实现：`ui_widget::FilterChip`（单态）与 `ui_widget::TriStateFilterChip`（三态：左键包含/未选，右键排除/未选）共用（`src/game/client/QmUi/UiForms.cpp`）+ `QmBrowserChipGrid` / `SQmBrowserChipGrid`（`src/game/client/components/qmclient/browser_status_layout.h`）；网格 `ui_token::server_filter::CHIP_*`（`CHIP_LABEL_PER_ROW`、`CHIP_TEXT_INSET_RATIO`、`CHIP_MIN_FONT_SIZE`）。
- 服务器筛选面板的常用筛选、人数统计、地图进度与难度、模式共用本组件：纯文本居中，开启态只表达为常亮底 + 描边，不再额外绘制圆形指示与对勾；三态胶囊的排除态取危险色填充/描边并在文字前加 `×`，与包含态明确区分。地址过滤输入框与胶囊共用 `ui_token::server_filter::CONTROL_HEIGHT`；DDmaX 子系列标题显示为 `古典 · DDmaX`（左侧中文族名 + 右侧规范英文族名），子系列 Easy/Next/Pro/Nut 不翻译。常用筛选中的「仅显示收藏地图」胶囊与地图列头收藏星标共用 `m_QmMapBrowserFavoriteOnly`，两处同启同关。
- 筛选预设（`QmServerFilter::SServerBrowserFilterPreset`，`src/game/client/components/qmclient/browser_filter_presets.h`）位于筛选页滚动容器顶部，随整体内容滚动；标题行左侧放折叠按钮，右侧用图标按钮放置保存修改、重置筛选与创建预设，行列表沿用 `qm_entry_list_editor`（固定可见行内嵌滚动、行尾垃圾桶删除图标常显）。唯一内置的默认预设不可删除但可用当前筛选保存修改；用户预设可创建、保存修改与删除；预设快照同时包含筛选面板配置、底部搜索/排除/地址过滤文本框内容、国家与未完成地图筛选、地图完成标记开关以及「仅显示收藏地图」开关，应用预设后对应输入框文本同步刷新。
- 禁止的反面写法：给三态胶囊只画两种颜色让排除与未选难分；把预设列表挂到社区卡片或其它工具箱页签；应用预设时逐字段刷新列表。
- 服务器列表底部不再提供独立的难度滑条或空服快捷条；筛选状态只由右侧「服务器筛选」页维护，底部状态区只保留搜索、排除、服务器地址与刷新/连接，输入列由 `ui_token::server_browser::STATUS_FIELD_MAX_WIDTH` 封顶。
- 服务器列表的难度列按官方地图分数全局排序：娱乐图为 0 分并参与正常顺序，缺失分数的旧条目排在已知分数之后，未收录地图始终最后。
- 禁止的反面写法：手写胶囊底与描边；按固定像素决定一行几个；把字号写死 11。

### 3.8 选项池（Option pool）

- 定义：把一组选项分到「启用池 / 关闭池」两个集合，拖动或单击在池间迁移即切换配置项；颜色等属性在预览上改，不在池里改。
- 唯一实现：`QmResolvePieOptionPool` / `QmPieOptionChipWidth` / `SQmPieOptionPoolLayout` / `SQmPieOptionPoolDrag` / `QmResolveChipDropSlot` / `QmDrawPieOptionChip`（`src/game/client/QmUi/QmPieOptionPool.h`）；池容器圆角 `ui_token::radius::MENU`、胶囊 `ui_token::radius::PILL`、内边距 `ui_token::list::ContainerPadding`。
- 两种用法共用同一骨架：**换池**（选项池：`SQmPieOptionPoolDrag` + 落点池判定）与**池内排序**（地图标签：同一拖动结构 + `QmResolveChipDropSlot` 算插入槽位，落点画一条竖线）。区别只在落点怎么解释，阈值、幽灵、抓取偏移、状态跨帧规则全部相同。
- 说明文本（「饼菜单包含 / 饼菜单排除」）与池容器之间的间距**取常规行距 `LineSpacing`**，与池到下一条说明的间距同档；写 0 会让标题贴住池的上边框，两块读成黏在一起的一整块。
- 禁止的反面写法：每个选项旁再挂一个色块控件（同一件事两个入口）；拖动不设阈值（轻点即误触）；空池不保留一行高度（最后一个选项离开时卡片高度跳）；拖动状态在绘制趟推进；说明文本与池之间传 0 间距。

### 3.9 输入框（Input field）

- 定义：单行输入是胶囊、多行保持方角；聚焦光晕由 token 推导，开关 `qm_ui_focus_glow` 只关光晕、不关焦点描边与文本焦点。开启 `m_FullPill` 时单行外壳取完整半高圆角并将右端动作槽收为同心内嵌正圆。输入框内部文本默认在占位符 ↔ 输入值切换时淡入淡出，密码框显隐切换时掩码 ↔ 明文按同一换字过渡双向切换；同一非空状态逐字编辑原地更新，不逐键闪烁。
- 唯一实现：`ui_widget::InputField` / `ReadOnlyTextField` / `PasswordField` / `IntegerField`（`src/game/client/QmUi/UiForms.h`）、`ResolveInputFieldLayout`、`ResolveInputCapsuleRadius`、`ResolveInputInlineActionRect`、`ResolveInputFocusGlowLayers`、`ResolveInlineTrailingTextLayout`；`SInputFieldOptions::m_FullPill` 取完整半高圆角，`m_ShellRadius` 给出显式圆角上限；默认文本过渡复用 `qm_text_swap` 与 `CLineInput::TextSwapState()`，调用方自定义换字时以 `m_DefaultTextTransition = false` 关闭；密码显隐通过 `SInputFieldOptions::m_TextSwapVariant` 切换掩码/明文并回显旧文本；光晕 `ui_token::glow::*`。
- 禁止的反面写法：直接用 `CLineInput` 自绘外壳；单行输入写成方角；聚焦描边跟随强调色之外的第四种颜色；给光晕再开一条颜色配置；用强调色不透明度冒充光晕开关；逐键触发文本切换动画；清空输入值时让旧文本瞬间消失。

### 3.9a 输入框同行动作（input actions row）

- 定义：输入框填充余宽，右侧动作共用行高和间距；窄行保留输入空间，动作等宽收缩。输入框自身的清除叉与尾部动作共存时，两个命中槽直接相接形成一条内部动作带：清除叉是矩形中段，尾部动作只在外壳右端保留胶囊曲率，不再各自画成独立圆形图标按钮。
- 唯一实现：`ResolveInputFieldLayout` + `ui_widget::InputField` 负责清除叉与尾部动作槽的接合；`SInputFieldOptions::m_Clearable` 默认关闭，仅在需要一键清空的输入框显式开启；短输入框、纯数值框不放清除叉，整块可替换的多行词表/文本列表是例外（可保留清除叉），不可交互（只读或弹层禁用）时槽位也不保留；与尾部动作共存由 `m_AllowClearWithTrailingAction` 显式打开，开启后清除叉让到动作左侧。共用表面 `ui_widget::SButtonSurfaceOptions::m_UseCallerRadius` 决定是否保留调用方圆角。设置页同行动作走 `ResolveSettingsInputActionsLayout` + `SSettingsInputActionsLayout`（`src/game/client/QmUi/SettingsPageLayout.h`），图标走 `CUi::DoButton_QmIcon`。关键词规则的单个输入框在右端用尾部动作切换正则模式，关闭时透明底、悬浮时描边，开启时通过 `m_TrailingActionSelected` 常驻主题选中底色和描边，并按合成底色解析图标对比度；保留模式 tooltip；删除动作属于列表行尾，不进入输入框动作带。
- 清除与撤销：可清除的输入框单击 X 即清空。`ui_widget::InputField` 在同一槽位将叉的笔画变形为撤销箭头（8 秒内有效，强调色），撤销后反向变形。动画遵循全局动效等级，按钮动作即时生效。点击撤销或按 `Ctrl+Z` 恢复清空前的正文、光标与选区。密码框失去焦点且处于隐藏态时丢弃其文字历史。输入框内的 `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` 优先撤销该框自己的文字历史；字段没有历史时，才交给当前菜单/设置页的页面级撤销，且只在菜单活动时生效，切页或离开菜单即清空。实际删除列表条目或清空已保存的规则仍须先确认。
- 禁止的反面写法：调用点用固定像素逐个切右侧按钮；按钮与输入框紧贴；为同行图标另设行高；图标开关缺少选中态或 tooltip；输入框内共存的清除叉与尾部动作之间保留 gap，或让两颗图标各自显示圆形 hover 底。

### 3.9b 全局悬浮搜索栏（Global search bar）

- 定义：设置页「搜索」页签的无卡片悬浮主搜索入口。空态居中呈饱满全胶囊，上方承接随机 Logo 与每日一言、下方轻排最多 4 颗快捷推荐词微胶囊；输入查询后平滑上浮并展开与结果卡组等宽，下方衔接 `ui_tag` 命中摘要与 `DrawFadeDivider` 渐隐分隔线；零结果时给出无卡片居中空态与推荐词引导。空态右端内嵌同心圆形提交箭头，非空态切为同位清空叉，不出现双放大镜。
- 唯一实现：`ui_token::search_bar::*`（`src/game/client/QmUi/UiTokens.h`）、`qm_search_header::{CSession, Layout, ResolveSearchBarLayout, ResolveSuggestionRowLayout, Render, RenderBarShadow}`（`src/game/client/QmUi/QmSearchHeader.h` / `.cpp`）、`ui_widget::InputField`（`m_Mode = SEARCH` + `m_FullPill = true` + `m_TrailingActionFill`）、`ui_widget::DrawFadeDivider`、`ui_tag::Draw`；调用点 `CMenus::RenderSettingsGlobalSearchContent`（`src/game/client/components/qmclient/menus_qmclient_search.cpp`）。
- 禁止的反面写法：用 `SettingsCard` 卡片外壳与折叠箭头包裹全局搜索栏；在自带前导放大镜的搜索框旁再摆一颗外部放大镜按钮；在搜索栏正下方叠实心黑块投影污染毛玻璃底色（投影必须走 `DrawRoundedSurfaceGlow` 纯外扩环带）；在过渡期逐帧缩放搜索正文字号触发字形重栅格化；为推荐词胶囊或搜索栏底色新增独立颜色配置。

| 形态 | 外壳与宽度 | 右侧动作 | 唯一实现 |
| --- | --- | --- | --- |
| 普通设置输入框 | 行内控件列，圆角上限 `radius::CARD` | 框内清空叉或显隐眼 | `ui_widget::InputField` |
| 输入框同行动作 | 填充余宽 + 外部等高按钮组 | 多个外部状态/动作图标按钮 | `ResolveSettingsInputActionsLayout` + `ui_widget::InputField` |
| 全局悬浮搜索栏 | 无卡片，空态居中限宽 / 结果态置顶全宽，完整半高全胶囊 + 纯外扩投影 | 框内同心正圆（空态提交箭头 / 非空态清空叉） | `qm_search_header::ResolveSearchBarLayout` + `ui_widget::InputField`（`m_FullPill`） |

| 布局 | 主区域 | 右侧区域 | 唯一实现 |
| --- | --- | --- | --- |
| 标签与控件 | 设置标签 | 配置控件 | `SplitSettingsControlRow` |
| 输入与动作 | 可编辑输入框 | 等高动作按钮 | `ResolveSettingsInputActionsLayout` |
| 纯动作行 | 等分按钮 | 同组按钮 | `ResolveSettingsActionGroupLayout` |

### 3.9b 全局搜索输入条（global search composer）

- 定义：设置页「搜索」拥有的唯一大号输入条。空查询时居中显示随机推荐词、紧随其后的 `Tab` 键帽和「搜索」动作提示；Tab 接受当前推荐词并立即发布查询。有查询后栖梦图标消失，输入条固定到底部，结果卡组只占输入条上方空间。输入条不套设置卡片壳，不另设搜索按钮。进入页面时一次性自动聚焦输入条并显示焦点环；空查询的推荐词提示在聚焦态继续显示，推荐词与光标之间留固定左槽，聚焦/非聚焦共用同一自绘路径、字号与基线，避免提示文本抖动。
- 唯一实现：`qm_search_header::ResolveGlobalSearchLayout` / `GlobalSearchFieldWidth` / `GlobalSearchFieldHeight` / `ResolveSearchHintLayout`（`src/game/client/QmUi/QmSearchHeader.h`）；尺寸 `ui_token::global_search::*`；输入仍走 `ui_widget::InputField`，通过 `SInputFieldOptions::m_ShellRadius = ui_token::radius::PILL` 扩成大号胶囊；页面入口 `CMenus::RenderSettingsGlobalSearchContent`（`src/game/client/components/qmclient/menus_qmclient_search.cpp`）。
- 禁止的反面写法：给搜索条再套一层设置卡片或卡片标题；保留独立搜索按钮；空态和结果态各维护一套输入框；Tab 只在鼠标聚焦时生效；推荐词与 `Tab` 提示分居输入框两端；结果区仍从页面顶端开始并被底部输入条盖住；小屏或大字号下让输入条越出内容视口。

| 输入条 | 空态 | 结果态 | 提交方式 | 唯一实现 |
| --- | --- | --- | --- | --- |
| 全局搜索输入条 | 页面中部大号胶囊，推荐词 + Tab 键帽提示 | 固定在底部，结果区向上裁切 | Tab 接受推荐词；输入实时检索；Enter 结束编辑 | `qm_search_header::ResolveGlobalSearchLayout` + `ui_widget::InputField` |
| 普通搜索输入框 | 位于控件行内 | 不移动 | Enter / 尾部动作 | `ui_widget::InputField` |
| 输入框 + 同行动作 | 位于控件行内 | 不移动 | 右侧动作按钮 | `ResolveSettingsInputActionsLayout` |

### 3.9c 搜索页吉祥物（search mascot）

- 定义：搜索页右下角的一只玩家皮肤 Tee。它靠程序化呼吸、上下浮动、看向鼠标和「戳一戳」弹跳获得 Live2D 式的活感，不使用 Live2D 运行时、骨骼或额外贴图。空态时头顶挂一条 Tips 聊天气泡；结果态缩一档贴在底部输入条右端并与其底边对齐，避开右侧滚动条，放不下时自动隐藏。戳一戳按阶段切换表情：开心→惊讶→眨眼三段固定顺序，但每段随机持续 1~3 次点击（所以可以连着点出好几次开心），三段结束后进入随机池；连续 2 分钟没有点击则自动回到开心阶段。移动端不显示。
- 唯一实现：`qm_search_mascot::ResolveLayout` / `ResolveDockedLayout` / `ResolveBubbleAnchor` / `NextPokeEmote` / `Advance` / `ResolvePose`（`src/game/client/QmUi/QmSearchMascot.h`）+ `qm_search_mascot::Render`（`QmSearchMascot.cpp`）；尺寸、边距与气泡间距取 `ui_token::global_search::MASCOT_*`；气泡几何与文字复用 `qm_chat_bubble`；皮肤复用 `CSkins` 当前玩家皮肤，Tee 本体仍走 `CRenderTools::RenderTee`。戳一戳音效是 Qm 自有 Opus 资源 `audio/qm_mascot_poke-01..03.opus`（`datasrc/content.py` 中 `qm_mascot_poke`，包含轻啵、duang 回弹、双音提示，由 `CSounds` 随机择一），`CSounds` 按扩展名选择 Opus/WV 解码器。页面接入 `CMenus::RenderSettingsGlobalSearchContent`，状态存 `CMenus::m_GlobalSearchMascot` 与 `m_GlobalSearchTipIndex`。
- 禁止的反面写法：为一只角落挂件引入 Live2D/Cubism 运行时或逐帧序列图；新增独立贴图或 GIF；用固定像素尺寸导致窄屏压住搜索条；点击命中区随弹跳上下抖动；把吉祥物钉在视口最右端压住滚动条；结果态直接复用全尺寸吉祥物压住输入条或结果卡；气泡自己再写一套尾巴与描边；复用游戏内音效充当挂件反馈；每次点击都固定同一表情。

### 3.10 开关（Toggle）

- 定义：二值开关，轨道尺寸按字号派生，标签列由行级布局决定。圆形滑块关闭时较小、开启时较大，按下时沿圆心放大并出现一层随滑块移动的光晕。轨道填充随位移混合，关闭态内描边随开启进度淡出，关闭态悬停沿用按钮的白色描边。按住滑块横向拖动时滑块直接跟手，轨道颜色按拖动进度混合；松开后越过中点才提交新值，未移动的点击仍按二值切换。
- 唯一实现：`ui_widget::ToggleInput` / `DrawToggle` / `ResolveToggleLayout` / `ResolveToggleDragProgress` / `ResolveToggleKnobHitRect` / `ResolveBooleanControlLayout` / `ResolveSwitchRowLabelColumn`（`UiForms.h`）、设置页包装 `DoSettingsButton_Toggle`；尺寸与拖动阈值取 `ui_token::control::SwitchMinWidth` / `SwitchTrackAspect` / `SwitchKnobHitGrow` / `SwitchDragThreshold`；悬停描边走 `ResolveUiSecondaryButtonStyle` → `ui_token::feedback::HOVER_BORDER`。
- 禁止的反面写法：自绘轨道与滑块；开关行自己算右侧宽度（标签会压到开关）；为光晕扩大点击区域或用轨道轮廓裁光晕；描边取轨道的自动对比色；整行任意位置按下都进入拖拽；拖拽中让二值目标继续驱动弹簧而滑块不跟手。

### 3.10a 加载环（progress ring）

- 定义：统一承载不定进度旋转环与确定进度环形条；旋转使用墙钟周期，纯测量趟不绘制；形状由程序化环形 SDF 绘制，旧渲染后端回退到同一组件内的扇区几何。
- 唯一实现：`ui_widget::DrawProgressRing` / `ResolveProgressRingArc`（`src/game/client/QmUi/UiProgressRing.h`）；形状与周期参数分别位于 `ui_token::progress_ring::*`、`ui_token::motion::PROGRESS_RING_PERIOD_NS`。
- 禁止的反面写法：调用点自绘加载点阵/多段环；将渲染器帧时间作为环动画时钟；绕开组件直接接入渲染器环形管线。

### 3.10b 圆形多选指示器（circle check）

- 定义：列表行内的圆形多选标记，外圈描边常驻、选中时内圈实心并带弹簧放大过渡；只表达“这一行是否被勾选”，不承担整行点击。
- 唯一实现：`ui_widget::DrawCircleCheck` / `ResolveCircleCheckLayout`（`src/game/client/QmUi/UiForms.h`）；尺寸与描边比例 `ui_token::control::CIRCLE_CHECK_DIAMETER_RATIO` / `CIRCLE_CHECK_BORDER_RATIO` / `CIRCLE_CHECK_INNER_RATIO`，常驻外圈透明度 `CIRCLE_CHECK_RING_ALPHA`，过渡沿用 `ui_token::motion::TOGGLE`。
- 禁止的反面写法：用 `[x]` / `[ ]` 文本或字形冒充勾选；自绘内外圆；把整行点击热区塞进指示器；为选中态再叠一层描边或另开颜色配置。

| 控件 | 语义 | 形态 | 唯一实现 |
| --- | --- | --- | --- |
| 开关 | 二值设置项 | 胶囊轨道 + 滑块 | `ui_widget::DrawToggle` |
| 圆形多选指示器 | 列表条目的多选标记 | 圆环 + 内实心圆 | `ui_widget::DrawCircleCheck` |

### 3.11 按钮（Button）

- 定义：按钮底色、描边、按压反馈由同一套样式解析，禁用态只衰减不换色。文字按钮需要行内图标时，图标与文字作为一个整体居中（`SButtonTrailingIcon`），不把图标绝对定位叠在按钮右侧。
- 唯一实现：`ui_widget::ResolveUiButtonStyle` / `ResolveUiSecondaryButtonStyle` / `SUiButtonState` / `BlendUiButtonSurface` / `ResolveUiSurfaceRadius` / `ResolveUiTextButtonRadius`（`src/game/client/QmUi/UiButtonStyle.h`）、`DrawButtonSurface`、`DoButton_Menu`、`DoButton_QmIcon`、`PrimaryButton` / `SecondaryButton` / `SButtonTrailingIcon`；反馈 `ui_token::feedback::*`。
- 禁止的反面写法：自绘胶囊底 + 手工描边；禁用态换一个灰；按压反馈自己写 alpha 系数；文字按钮自己算图标坐标或让图标与文字分别居中。

### 3.11a 键帽与操作提示（key cap and key hint pill）

- 定义：单个「按哪个键」提示统一为圆角键帽；操作提示条是外层半高胶囊，内部每个按键独立成键帽并附带动作文案，方向键等图标键与字母键共用同一外形。键帽底默认跟随全局控件表面，文字默认跟随配置文字色，描边颜色与物理像素宽度同时受全局边框模式控制。
- 唯一实现：`ui_widget::DrawKeyCap` / `SKeyCapStyle` / `KeyHintHeight` / `MeasureKeyHintPill` / `DrawKeyHintPill` / `SKeyHintItem`（`src/game/client/QmUi/UiKeyHints.h`）；默认表面走 `ResolveConfiguredControlSurface`，默认文字走 `ResolveConfiguredTextColor`，描边走 `ResolveUiStaticBorder` + `ResolveUiStaticBorderWidth`；特殊面板（聊天补全等）通过 `SKeyCapStyle` 显式关闭配置表面/文字并传入自有颜色。
- 禁止的反面写法：调用点自绘圆角键帽或把按键名拼进说明文本；键帽写死 `TEXT_PRIMARY` 导致浅色主题白字压白底；传了描边色却不传描边宽度；无描边写 `ColorRGBA()`（应使用 `ui_token::color::COLOR_TRANSPARENT`）。

### 3.11b 主题预设与自定义快照（theme preset and custom snapshot）

- 定义：内置预设用少量语义色与透明度写回现有 `qm_ui_*` / 灵动岛配置，不引入第二套运行时颜色源；下拉始终包含「预设」与「自定义」，手动修改配色后切到自定义，切回预设前把自定义配色序列化到 `qm_ui_theme_custom`，重新选择自定义时校验整份快照后再原子恢复。
- 唯一实现：`qm_theme_preset::{SQmUiThemePreset, PRESETS, ApplyPreset, MatchesPreset, CaptureCustomFields, ValidateCustomFields, ApplyCustomFields, SaveCustomSnapshot, LoadCustomSnapshot, Selection, SyncSelection, SelectOption}`（`src/game/client/QmUi/UiThemePreset.h`）；字段定义、范围校验、预设应用与匹配共用一张 `SThemeFieldSpec` 字段表，配置项为 `qm_ui_theme_preset` / `qm_ui_theme_custom`（`src/engine/shared/config_variables_qmclient.h`），设置卡片接入 `QmCardCatalogGraphics.cpp`。
- 禁止的反面写法：在声明、测量、绘制等只读趟调用会修改配置的同步函数（`Selection()` 只查询，`SyncSelection()` 只允许在 `Flow.Input()` 调用）；快照只检查数字格式不检查枚举/透明度范围就逐字段写入；恢复失败时留下半应用配置；把字段清单在保存、恢复、预设、校验里各维护一份。

### 3.12 列表（List）

#### 列表行尾动作（trailing row action）

- 定义：胶囊行内的单个行尾图标动作（删除、移除等）独立接收点击，整行仍保留选中反馈；默认只在当前行被选中或指针悬浮在该行时出现，静止态不画按钮也不抢宽度。不可执行的保护行（内置预设、固定兜底组等）连动作槽都不保留，行文本直接吃满可用宽度。
- 唯一实现：给 `CListBox::DoNextItem` 传入动作边长，用同一边长调用 `CListboxItem::TrailingAction` 排版；点击与外观统一走 `ui_widget::DoListRowAction`（`src/game/client/QmUi/UiButtons.cpp`，内部复用 `DoIconButton` 的透明底、悬浮描边与圆形反馈）；边长与图标墨迹取 `ui_token::list::TrailingActionSize(BodySize)` / `TrailingActionIconSize(BodySize)`（`src/game/client/QmUi/UiTokens.h`，`ui_token::list`），调用点不再各传一套 `IconSize`。`SelectionHitRect` 将行选择与双击限制在按钮左侧。
- **列表删除按钮（List Row Delete）**：可删除条目默认在整行悬浮或选中时显示垃圾桶，并过渡显隐；隐藏时不接受输入。只有明确需要常显的列表才传 `AlwaysVisible = true`。统一用 `ui_widget::DoListRowDelete`，整行与按钮命中矩形分别传入；图标与悬浮描边按行实际底色选择高对比前景，常态保持透明；点击先弹锚定在垃圾桶旁的 `QmPopconfirm` 二次确认，确认后才返回 `true`。内置和只读条目省略删除动作。
- 禁止的反面写法：在整行双击热区上叠放试听按钮，依赖绘制顺序决定是否执行替换；同一列表里一处走 `DoButton_QmIcon`、一处走 `DoIconButton` 并各写一个图标字号；调用方自行开关垃圾桶绘制，导致退出时动画中断；给内置或不可删行留删除动作槽。

#### 条目列表编辑器（Entry List Editor）

- 定义：设置卡内「标题 + 右上角添加 + 可选条目列表 + 行尾垃圾桶」的完整列表段。默认没有选中行；添加条目后由调用点创建数据、选中新条目并请求滚动到该行，详情表单由调用点紧跟在列表下方绘制并按需聚焦对应输入框。
- 唯一实现：`qm_entry_list_editor::{SMetrics, SOptions, SItem, FRowRenderer, SLayout, SResult, SState, ResolveLayout, ResolveHeight, Do}`（`src/game/client/QmUi/QmEntryListEditor.h/.cpp`）。列表本体走 `CListBox`，行尾删除走 `ui_widget::DoListRowDelete`（默认仅选中或悬浮时显示，透明底，点击后二次确认），右上角动作走 `ui_widget::DoIconButton`；行高、可见行数、容器内边距与行距全部取 `ui_token::list::*` 或调用点传入的 `SMetrics`。`SItem::m_CanDelete` 声明逐行删除权限，可保护内置项并允许自定义项删除；`SOptions::m_AlwaysShowDelete` 仅用于有明确需求的常显列表。`SOptions::m_RowRenderer` 提供自定义行内容（图标、多列、预览），不设时组件绘制标题/副标题两行；`SOptions::m_ShowHeader` 允许宿主在独立工具栏承载标题和动作；`SOptions::m_HasSecondaryAction` 可提供迁移等次要动作。`SOptions::m_pDeleteConfirmMessage` 覆盖确认文案。`SState::ScrollToSelected` 供添加后滚动到新选中项。列表不负责数据持久化，也不替业务输入框决定焦点目标。
- 接入点：关键词回复的关键词规则列表（`QmCardCatalogKeywordReply.cpp`）；TClient 绑定菜单的预设列表与选项列表（`QmCardCatalogTClientBindWheel.cpp`）。绑定菜单预设里身份、聊天、资源为不可删除项，自定义预设可删除。
- 禁止的反面写法：为同一段列表分别写一份标题行、添加按钮与删除按钮；把删除做成行内减号或铅笔；在列表行里塞可编辑输入框；详情表单自己再画一份标题栏；空列表不留空态行高；调用点自行拼 `CListBox` 的可见行数与 `PaddedRowsHeight` 导致测量/绘制不一致；初始化时擅自选中首项；将所有行统一设为可删或不可删而忽略 `SItem::m_CanDelete`。

#### 文本切换过渡（Text Swap Transition）

- 定义：同一位置的内容从一个文本换到另一个文本时，旧文本淡出上移、新文本自下方淡入。只有**内容身份**变化才启动过渡；同一身份下逐字编辑是原地更新，不逐键闪烁。测量/只读趟只读进度不推进，一帧多趟出图读到同一进度；动效等级 0 直接落位。
- 唯一实现：`qm_text_swap::{SState, SBinding, Resolve, SlideDistance, FromOffsetY, ToOffsetY, DrawInputEcho}`（`src/game/client/QmUi/QmTextSwap.h/.cpp`）；时长与曲线取 `ui_token::motion::TEXT_SWAP`，位移取 `ui_token::text_swap::SLIDE` / `SLIDE_REDUCED`。输入框接入时由 `ui_widget::SInputFieldOptions::m_TextAlpha` / `m_TextOffsetY` 透传到 `CUi::SEditBoxRenderOptions`，`ui_widget::InputField` 通过 `SInputFieldLayout` 输出同趟实际布局，旧文本统一由 `DrawInputEcho` 按该内容矩形叠画；调用点不得重算布局，清空叉、尾部动作与窄框让位必须同源。旧文本透明度走 `CUiScopedControlAlphaScale`，与从属行显隐同一条退场路径，禁止在调用点手写正文/描边两套 alpha。普通标签可直接读取 `SBinding` 的进度与偏移。
- 接入点：关键词回复的规则详情关键词/回复输入框（`QmCardCatalogKeywordReply.cpp`，选中规则变化时交叉过渡）；TClient 绑定菜单详情输入框（`QmCardCatalogTClientBindWheel.cpp`，选中不同选项时交叉过渡）。列表行自定义渲染通过 `qm_entry_list_editor::SOptions::m_RowRenderer` 接入。
- 禁止的反面写法：用 `CLineInput::Set` 直接瞬切并假装有过渡；按文本哈希而不是内容身份启动动画（逐字输入会整行闪烁）；在测量趟推进轨道导致同一帧两层读到不同进度；只淡入新文本而不淡出旧文本（中间会出现空白帧）；为每个列表行各写一份计时器而不复用组件。

- 定义：行式或网格式可滚动集合，行反馈（选中/悬浮）由主题派生，容器内边距与「悬浮是否带描边」都是显式能力。
- 唯一实现：`CListBox`（`src/game/client/ui_listbox.h`）：`SetCapsuleRows`、`SetContainerPadding`、`SetItemSelectionInset`、`SetRowFeedbackBorder`、`SetDeferredItemFeedback` + `DrawItemFeedback`、`SetFillViewportHeight`、`SetWheelStepScale`、`SetVisibleRowRange`、`SetScrollbarOverlay`、`DoAutoSpacing`；入场动画为整列同步淡入 `CQmListEntryAnimation` + `QmListEntryFade` + `QmListBoxShouldStartEntryAnimation`（`src/game/client/QmUi/QmListEntryAnimation.h`）；反馈色 `Ui()->QmControlTheme().m_Selected`；悬浮描边 `ui_token::feedback::HOVER_BORDER`；行档 `ui_token::list::RowRadius/RowInsetX/ContainerPadding/PaddedRowsHeight/ROW_SPACING/GRID_SPACING`。`SetWheelStepScale` 只缩放该列表的滚轮位移，不改键盘 PageUp/Down 翻页行数、不改全局 `qm_ui_scroll_step`——高行网格（皮肤列表）用来把「每格两行」降为「每格一行」。`SetDeferredItemFeedback` 让调用方在 `DoNextItem` 之后用**卡片矩形**调 `DrawItemFeedback`（多列网格的格子矩形里含行距与行内退，按格子画反馈会比卡片大一圈）；`SetFillViewportHeight` 让容器**始终占满调用方给的矩形**：条目不足一屏、或最后一行只剩半行，都不收高度（收高度会让面板底部留一条没画到的空档，截图画廊两种情形都撞上过）。**卡片尺寸只由列宽决定**：`QmResolveGalleryRowHeight(CellWidth, CaptionHeight, PreviewAspect)` 按「预览图固定宽高比 + 说明行固定高」算行高，窗口变宽卡片等比变大；面板高度只决定这一屏放得下几行，**末行可以只露一截**（滚动列表的正常形态），超出的内容交给滚动条。禁止按可用高度反推或均分行高去「铺满面板」——那会把卡片拉伸变形，一屏反而只放得下两行（实机反馈「为啥面板只允许两行」）。多列网格的**格间距取 `GRID_SPACING`（12，一档真正的间距）**，不要沿用行胶囊那半档 `ROW_SPACING`（2.5）——卡片是独立视觉件，半档缝会让整片网格贴成一整块；卡片内的文件夹图标先定**墨迹高**（预览区高度的 34%，夹在 18~64）再按 `QmIconInkFontSize` 反算字号，不能拿字号上限当尺寸（旧实现卡 26，大卡片里图标又小又空）。
- 禁止的反面写法：自绘行背景；给选中态再加一圈描边；把行距折进行高后 `DoAutoSpacing(0)`（组件已按行推行距）；容器内边距与 `PaddedRowsHeight` 不成对（组件会把留白兜底缩回 0）；行列表打开 `SetRowFeedbackBorder`（整行大的白框会把列表读成一排按钮，只有卡片形态才开）；行内并排动作图标自己写 `VSplitRight` 固定槽——走 `ui_widget::CIconActionStrip`（`UiIconActionStrip.h`），文字可用宽度取 `ReserveWidth()`（跟着图标缓动，配合细档缩字号才是连续的悬浮收缩；只有排版确实不能逐帧变宽时才用 `ReserveWidthTarget`），图标条按反馈矩形内缘排版（按整格右缘排会溢出悬浮背景）；并排图标同字号却不按墨迹归一（见 §3.12b）；多列卡片网格把选中/悬浮反馈画在**格子**上而不是卡片上（格子里含行距与行内退，底衬比卡片大一圈，实机看着就是"没对齐"）；卡片内部再套一层暗底板 + 第二层内边距（缩略图像被塞进小框里，卡片最多「卡面 + 内容 + 一行说明」三层）；多列网格沿用 `ROW_SPACING` 当格间距（2.5px 的缝让卡片贴成一整块）；卡片内图标写死字号或字号上限（应按墨迹高反算，否则大卡片里图标明显偏小）。

#### 列表同步淡入（Synchronized list entry）

- **定义**　整列共用一条透明度轨道，在最终位置同步淡入；不逐行错开、不位移。方向感由页面/TAB 级横滑承担，不在行级重造。服务器浏览器三层 TAB（主导航、右栏工具箱、筛选子页签）切页签时横滑内容区，服务器列表自身按通用淡入重放。
- **唯一实现**　`CQmListEntryAnimation`（`src/game/client/QmUi/QmListEntryAnimation.h`）只承载生命周期（离页间隙启发或调用方 `RestartEntryAnimation()` 序号重放），整列透明度由无状态的 `QmListEntryFade` 按 `ui_token::motion::LIST_ENTRY_FADE`（完整档 0.20 秒）/ `LIST_ENTRY_FADE_REDUCED`（减弱档 0.10 秒，均为 ease-out）算出；关闭档立即落位。`CListBox` 在 `DoStart` 统一按此淡入，位置、裁剪、命中保持最终布局。浏览器主 TAB 横滑走 `browser_page_switch`（`PAGE_SLIDE`）、右栏走 `browser_toolbox_tab_switch`、筛选子页签走 `browser_filter_tab_switch`（均为 `TAB_SWITCH`），偏移按目标页/页签视觉顺序取向，过渡期在内容趟内挂起指针输入。设置页分类切换不做整页横滑（半透明卡片会露出壳层底色），卡片入场与内层列表序号重放淡入保持原样。好友列表不参与入场动画。
- **禁止的反面写法**　按行号逐行错峰淡入或上浮（长列表底部迟到、刷新筛选后反复重播）；给单个列表另起一套入场计时；把淡入进度用于移动内容（横滑只能发生在页面/TAB 内容区一级）；TAB 切换瞬间替换无过渡，也不得在过渡期放行新按下。

### 3.12a 玩家皮肤预览与共享列表（tee preview and shared catalog）

- 定义：本体和分身共用筛选条件、皮肤目录及浏览位置，预览卡可切换正常与冻结外观。
- 唯一实现：`RenderSettingsTeeEditor` / `RenderSettingsTeeSkinList`（`QmUi/cards/QmCardCatalogTee.cpp`）；预览几何为 `ResolveSettingsTeePreviewLayout`（`QmCardCatalogTeeMetrics.h`），圆角与标题内边距来自 `ui_token::tee_preview::{Radius, HeadingInset}`，标题和皮肤名共用 `Metrics.m_BodySize`。圆角目标为 50 屏幕像素，按短边限制以保留直边；选中反馈复用 `DrawButtonSurface`，不画底部绿条。
- 共享列表：`CSkins::SkinList()` 合并两边队列的配色条目，同一配色去重；`BuildSettingsSkinListPlan` 保持收藏与排序顺序，`SettingsTeeSkinSwapFirst` 只交换当前皮肤和首格，最近集合保持最近使用顺序。切换编辑角色不重建目录，不改变数量或滚动位置；数量显示计划总数，不显示索引物化进度。
- 冻结预览：预览状态默认正常，不写入玩家配置；“显示忍者皮肤”绑定已有 `cl_show_ninja`（默认 1），同时控制游戏内冻结和持刀外观。关闭时冻结预览保留原皮。黑蛋配色由 `CTeeRenderInfo::ApplyNinjaSkin` 与玩家绘制共用，读取现有冻结颜色、脚色和深浅配置。预览卡和列表基础条目的配色变化复用 `RenderTeeWithSkinChangeTransition`；固定配色条目保持自身外观。
- 禁止的反面写法：切换本体、分身时清空皮肤目录；按当前角色生成两套来源筛选；底层排序与首格映射同时置顶；用小字档显示皮肤名；给黑蛋预览新增与 `cl_show_ninja` 重复的配置。

### 3.12b 标签缩字号与并排图标（font fitting / action icon strip）

- 定义：标签宽度不足时**缩字号是连续的**，档位由标签自己声明：默认 `m_FontSizeStep = 1`（历史整数档，逐值兼容），悬浮收缩这类可用宽度逐帧变化的场合设 `0.5`。档位只是精度，不是循环步数。并排动作图标按**字形墨迹高**归一，不是按 em 字号归一。
- 唯一实现：缩字号算法 `ResolveFittedFontSize`（`src/game/client/ui_font_fit.h`），唯一调用点 `CalcFontSizeCursorHeightAndBoundingBox`（`ui.cpp`）；档位字段 `SLabelProperties::m_FontSizeStep`（`ui.h`）；墨迹档 `ui_token::control::ActionIconInkHeight`（`UiTokens.h`），字形墨迹比与反算 `QmIconInkHeightRatio` / `QmIconInkFontSize`（`qm_icon.h`，数值为随包 Phosphor TTF 的 fontTools 实测：方框类 0.750、星形 0.844）；图标盒与格间距仍由 `ui_token::control::IconBox` 统一。接入点 `RenderSettingsTeeSkinList`（`QmCardCatalogTee.cpp`）、`CMenus::DoButton_Favorite`（`menus.cpp`，可选 `IconFontSize`）。
- 禁止的反面写法：把 `Size--` 或逐档线性递减写回 `DoLabel`；用「禁用缩字号」代替连续化（那是把动画删掉，不是修抖动）；用 `ReserveWidthTarget` 掐掉宽度缓动却不提供别的连续反馈；同字号并排方框与星形（墨迹差 12.5%，肉眼就是一高一矮）；给收藏星写死 `12.0f` 而不跟正文字号派生；让细档位变成线性试探（必须走二分，否则每帧每标签的测量次数翻倍）；**二分中间档用任意浮点字号**（每个都是一次性物理字号，会反复光栅化该标签的全部字形，候选必须先量化到档位网格）；把只占第一行的图标占位从第二行元数据宽度里再减一次（悬浮时队列按钮出现，作者名就会在右侧还空着的时候被截掉）；给元数据行也开缩字号（辅助小字缩过头会糊，且它本就不参与悬浮收缩）。

### 3.12d 列表虚拟化步进（virtual list traversal）

- 定义：只构造视口附近的条目；屏外条目仍参与内容高度和选中项定位。
- 唯一实现：`CListBox::SkipItems`（`src/game/client/ui_listbox.cpp`），按整行批量步进并保留部分行的列位置。
- 禁止的反面写法：为跳过屏外条目逐个调用 `DoNextItem`，或在页面内另算行距和选中项滚动位置。

### 3.12c 滚动步长与速度（wheel step）

- 定义：用户只有 `qm_ui_scroll_step` 一个滚轮距离入口（设置页「界面动画 → 滚动步长」，默认 10，范围 2–100）。它是全站倍率，不是某个面的绝对像素；每个滚动面按自己的语义单位（行、格、面板区）声明基准与上限，再乘 `StepScale = QmWheelStepScale()`。内部解耦不会新增用户可调的逐面速度项。
- 唯一实现：`QmWheelStepScale` + `QmResolveWheelLineCount` + `QmResolveScrollPolicy`（`QmUi/QmScroll.cpp`）产出 `SQmScrollConfig::m_WheelScale`，`QmScrollRegionParamsFromPolicy` / `QmScrollRegionParamsForSize`（`ui_scrollregion.h`）写入 `m_ScrollUnit`；行型面（控制台、聊天历史）只通过 `QmResolveWheelLineCount` 取每档行数。
- 档位表（`RowExtent = 行高 + 行距`，`RowsPerStep` 由 `CListBox::DoStart` 传入，皮肤/资源网格是 2）：

  | 滚动面 | 档位 | 每格位移 |
  |---|---|---|
  | 面板级（设置主区、wiki/统计/控制台整页容器） | `SETTINGS_PAGE/OUTER`、`QmScrollRegionParamsForSize` | `10 × StepScale × QmPanelWheelStepMultiplier()`（默认 10×1×12 = 120） |
  | 行列表 / 卡片内列表 | `MENU_LIST`、`SETTINGS_INNER` | `RowExtent × RowsPerStep × StepScale` |
  | 网格（皮肤、资源、筛选） | `SETTINGS_GRID`、`GRID`、`FILTER_GRID` | `RowExtent × RowsPerStep × StepScale` |
  | 弹层列表 | `POPUP_LIST` | `RowExtent × 3 × StepScale` |
  | 控制台日志 | 行型面 | `QmResolveWheelLineCount(5, StepScale, 可见行数, 8) × 行高` |
  | 聊天历史 | 行型面 | `QmResolveWheelLineCount(3, StepScale, 可见行数, 8)` 行 |

  `CListBox::SetWheelStepScale` 是**单列表**倍率，只乘该列表的 `m_WheelScale`（皮肤列表行高含预览图，取 0.7）。按住 Alt 滚轮额外 `× QmScrollAltMultiplier()`(3)。
- 手感参数与距离无关：`qm_ui_scroll_feel`（原版 / 平滑 / 弹簧）、`qm_ui_scroll_spring_response`、`qm_ui_scroll_spring_damping`、`qm_ui_scroll_bounce` 只改动画曲线与回弹，不改每格位移。默认档以配置默认值为准（当前弹簧）；原版与平滑保留为可切回的兜底档。
- 禁止的反面写法：调用点直接写绝对滚动像素；用单列表倍率去补全局配置该改的值（会让不同页面失去等比关系）；改 `DoStart` 的 `RowsPerScroll` 来调滚轮速度（它会连带把键盘 PageUp/Down 的 `RowsPerScroll×4` 一起改掉）；面板级再乘一次 `QmPanelWheelStepMultiplier`（`QmSettingsScrollConfig` 已乘过）；给控制台或聊天新增逐面速度配置，或继续用 `qm_ui_scroll_step / 行高` 求行数。

### 3.12d 游戏内 HUD 背景模糊接入（in-game blur scope）

- 定义：菜单壳层会在 `CMenus::OnRender` 里开 `CUiScopedGaussianBlur`，菜单内所有半透明 `CUIRect::Draw` 因此自动模糊；**游戏内组件不在该作用域内，必须自己开**。计分板、提示、IME、投票框都这么做。
- 唯一实现：`CUiScopedGaussianBlur`（`ui.h` / `ui.cpp`）→ `CUi::BeginGaussianBlurScope`；`CUIRect::Draw`（`ui_rect.cpp`）在 `Color.a ∈ (0,1)` 时调 `DrawRectBackdrop` → `RenderGaussianBlur`。HUD 组件只负责开作用域 + 画半透明面板，不手写模糊调用。
- 禁止的反面写法：组件里直接 `Ui()->RenderGaussianBlur(...)` 再配 `Graphics()->DrawRect(...)`（绕过统一表面链，`DrawRectBackdrop` 不会因为作用域而触发）；把「背景不透明度配置」当模糊强度传进 `RenderGaussianBlur`（透明度应由 `Color.a` 决定，模糊层保持全强度）；游戏内组件依赖菜单壳层的作用域（它根本不存在）。TClient 状态栏曾三条全占。

### 3.12d-b 投票 HUD（vote panel）

- 定义：投票 HUD 分为完整面板和旧版紧凑状态条两档。完整面板在非计分板与计分板上方使用同一行序；旧版紧凑状态条保留「描述、理由、时间/进度、票数条、F3/F4」密度和同一套颜色/表面 token，只缩小尺寸与信息密度；`qm_mini_vote_hud` 只影响非计分板场景，不增加第二个用户入口。
- 唯一实现：`EVoteHudMode` / `QmVoteHudMode` / `QmVoteHudCoordScale` / `QmVoteHudDefaultRect` / `QmVoteHudLayoutFromRect` / `QmMiniVoteHudLayoutFromRect` / `QmScoreboardVoteLayout`（`components/qmclient/voting_hud.h`）+ `CVoting::RenderVoteHudPanel` / `CVoting::RenderMiniVoteHudPanel`（`components/voting.cpp`）+ `ui_token::vote_hud::*`（`QmUi/UiTokens.h`）。
- 坐标与尺寸：非计分板完整面板处于游戏世界屏幕坐标，计分板处于 UI 坐标；`QmVoteHudCoordScale` 按两套坐标宽度折算，完整面板因此与计分板上方投票面板保持同一物理宽高。旧版紧凑状态条固定为 70×35，只缩小尺寸，不另起配色。计分板内始终使用完整面板，不受 `qm_mini_vote_hud` 开关影响。
- 可见性：投票进行中且尚未选择时，按开关显示紧凑条或完整面板；投票后默认消失，只有 `cl_show_votes_after_voting=1` 才继续显示。计分板打开时普通 HUD 隐藏，由计分板内完整投票面板接管。
- 底色与圆角取计分板同一份：完整面板、计分板内投票和旧版紧凑状态条都走同一个 `ResolveConfiguredInterfaceSurface()` 表面解析（`QmUi/UiTheme.h`，压暗比例取 `ui_token::panel::SURFACE_COLOR_SCALE`）；完整面板的圆角取 `ui_token::vote_hud::RADIUS`（与计分板主面板同为 `radius::CARD`），紧凑条只有 35 高，取 `MINI_RADIUS`（`radius::BASE`）保持同一角高比，不再沿用整卡 14 读成胶囊。完整面板按钮仍走 `ui_widget::DrawButtonSurface`。
- 禁止的反面写法：把完整面板的 `320×60` 直接塞进游戏世界坐标导致实机放大；投票进行中且尚未选择时返回“完全不画”；给非计分板投票框重新写 `SURFACE_GLASS` 或裸 `ColorRGBA`；新增第二个小 HUD 开关；用 `Ui()->RenderGaussianBlur(...)` 绕开 `CUiScopedGaussianBlur`。

### 3.12e 媒体封面（唱片自转 / cover spin）

- 定义：圆形专辑封面在**播放时**匀速自转、**暂停时定格在当前角度**（不回正、不跳变）；动效等级 0 不转。HUD 媒体岛与计分板媒体卡折叠态的圆形封面是同一套外观，必须是同一套转速；计分板媒体卡悬停展开成大圆角卡片后改用静态圆角方图，不再自转（见下方计分板媒体卡）。
- 唯一实现：`SQmMediaCoverSpin` + `QM_MEDIA_COVER_SPIN_PERIOD_SECONDS`（`components/qmclient/media_cover_spin.h`）。时间以秒传入（调用方用 `time_get()/time_freq()` 折算成 double 再转 float），单帧增量上限 0.1s——界面隐藏后第一帧不会突然补上几十度。绘制用 `Graphics()->QuadsSetRotation(angle)` 绕 quad 中心旋转，画完立即归零。
- 禁止的反面写法：用帧数递增角度（帧率一变转速就变）；暂停时把角度归零（复播会从 0 重新起步）；给无封面的占位音符也加旋转；HUD 与计分板各写一份速率（两处封面会明显不同步）。

### 3.12f 媒体源选择（session picking）

- 定义：同时存在多个媒体会话时，按「正在播放 > 暂停 > 未知 > 停止/关闭」选源，同档保留系统当前会话（不要为了「换而换」来回跳）。状态自称在播、但时间轴超过 5 秒没有更新且时长明确（>1s）的会话，按暂停参与选源——浏览器视频停了以后常见这种「假播放」。该判定**只影响选源**，不改写实际播放状态。
- 唯一实现：`SystemMediaControls::PickMediaSession` / `MediaTimelineLooksStale` / `ESessionActivity`（`system_media_controls.h`）；Windows SMTC 后端在 `ThreadMain` 里枚举 `GetSessions()` 后调用，MPRIS 后端本来就是同一套优先级。
- 禁止的反面写法：只信 `Manager.GetCurrentSession()`（浏览器的会话在视频停下后仍会占着「当前」，要等下一次媒体事件、典型是切歌，才让位）；按会话列表顺序取第一个（顺序不保证）；把「时间轴停住」直接当成暂停画出来（会误伤不上报时间轴的播放器）。

#### 计分板媒体卡（Scoreboard media card）

- 定义：计分板底栏的媒体卡默认是内容自适应的折叠胶囊（圆形封面、曲名/歌手/歌词、右侧波形条、底部细进度线）；只有计分板光标解锁且指针悬停在卡片上时才平滑展开为大圆角卡片（大封面、曲名/歌手/歌词、右上语言按钮、时间与进度条、播放控制与音量滑条）。指针离开且没有拖动交互时平滑折叠；动效关闭时瞬时切换；移动端没有悬浮光标，打开计分板时保持展开以保留完整控制。底栏高度按展开态预留，折叠时下方旁观者/提示块紧随卡片，展开时整体下移但不越出屏幕。
- 唯一实现：`QmScoreboardMediaCardCollapsedLayout` / `QmScoreboardMediaCardExpandedLayout` / `QmScoreboardMediaCardLayout` / `QmScoreboardMediaCardWantsExpanded` / `QmScoreboardMediaCardCollapsedWidth` / `QmScoreboardMediaCardMixCard`（`components/qmclient/scoreboard_media_controls.h`）+ `CQmScoreboardMediaControls::UpdateCardState` / `RenderCard`（`components/qmclient/scoreboard_media_controls.cpp`）+ `QmScoreboardFooterHeight`（`components/qmclient/scoreboard_footer.h`）+ `ui_token::scoreboard_media::*` 与 `ui_token::motion::MEDIA_CARD_EXPAND`（`QmUi/UiTokens.h`）。折叠态的圆形封面自转继续复用 `SQmMediaCoverSpin`（见 §3.12e）；展开态的圆角封面走 `DrawRoundedImage`，不支持纹理圆角 SDF 时回退到圆形贴图；语言按钮复用 `ui_widget::DoIconButton`，播放/暂停复用 `QmIconSwap` 绑定。
- 禁止的反面写法：始终显示完整双排控制卡而失去悬停展开层；在折叠态画控制按钮或让不可见展开区域也能触发悬停；用固定整屏宽度的矩形覆盖折叠胶囊；只用 `height * 0.5` 画展开后的圆角（会变成胶囊而不是圆角卡片）；把展开高度排除在 `QmScoreboardFooterHeight` 之外导致展开时推出屏幕；在组件里手写 `Lerp` 展开进度而绕过 `ui_token::motion::MEDIA_CARD_EXPAND` 与 `ResolveUiAnimValue`；下拉/拖动中途因指针短暂离开卡片就折叠。

### 3.12g 行列表行与文件树（list row / tree row）

- 定义：`CListBox` 之外**自带行反馈的独立行组件**，一行 = 行胶囊底 + 可选前导图标 + 主文本 + 可选行尾文字；同一条目可多层嵌套，形成「根目录 → 子目录 → 文件」的树。层级缩进、主文本省略号、行尾列宽都由组件自己负责，调用点只给语义（层级、图标、行尾串）。
- 唯一实现：`ui_widget::ListItem` + `ui_widget::SListItemProps`（`src/game/client/QmUi/UiNavigation.h` / `.cpp`）：`m_pLeadingIcon` / `m_pTrailingText` / `m_Selected` / `m_Disabled` / `m_Depth`；反馈色取 `Ctx.m_pTheme->m_Selected` 与 `ui_token::color::SURFACE_HIGHLIGHT`（悬浮淡入用 `ui_token::motion::HOVER_FADE`）；缩进 = `min(Rect.h * 0.5 * m_Depth, Content.w * 0.4)`；主文本固定走 `SLabelProperties::m_MaxWidth` + `m_EllipsisAtEnd`。落地调用点：CFG 编辑器左侧文件树与右侧 exec 引用栏（`src/game/client/components/qmclient/cfg_editor_ui.cpp`）。
- 禁止的反面写法：在调用点用 `VSplitLeft(像素)` 自己写缩进（层级宽度必须由 `m_Depth` 统一，否则每层各写一个魔数，改行高就全线错位）；把「相对路径 / 文件名」直接塞进 `DoLabel`（窄栏里文字会越过行胶囊边缘压到相邻栏，行尾数字与标题都会被叠住）；把行尾数字并进主文本（长名字先被裁掉的就成了最有信息量的行号）；`m_Depth` 大于 2 还继续往右缩（超过 40% 宽度时组件会收到 0，多层树要在调用点做折叠而不是继续缩）；同一个 `pId` 用栈上临时变量（每帧地址都变，hover 会闪烁，必须用跨帧稳定的静态 id 或状态里的成员）；**用 `Rect.VMargin(spacing::SM)` 收内容框**（26 高的行会被压成 10 高，而正文 12 号，图标与文字都会溢出自己的框、彼此对不上）；**图标格宽取整行高**（整行高含外退留白，图标会比文字高出一截）；**尾列写死 64px**（窄栏里吃掉半个文件名宽度）。

### 3.12h 就地可编辑标题（inline editable label）

- 定义：**空闲态就是一段文字**（无外框、无常驻光标、宽度只包住文字），双击进入编辑态后变成输入框，且输入框宽度跟着内容增长（有最小值与占比上限），Enter / 点外部提交，Esc 恢复原值。用于文档标题、文件名、预设名等「命名」场景，替代常驻 `InputField`。
- 唯一实现：`ui_widget::InlineEditableLabel` + `ui_widget::SInlineEditState` + `ui_widget::SInlineEditOptions` + `ui_widget::BeginInlineEdit`（`src/game/client/QmUi/UiInlineEdit.h` / `.cpp`）；双击判定 `CUi::DoDoubleClickLogic`；编辑态输入走 `CUi::DoEditBox`（`m_ReleaseFocusOnEnter = false`，回车与 Esc 都由组件自己判定，否则「提交」与「失焦」会走两条不同路径），**`DoEditBox` 自身只做纵向留白，水平内边距必须由调用方在矩形上退一次**（`Options.m_Padding`），否则第一个字符直接贴边框；编辑态外壳取 `ResolveConfiguredInputSurface()` + `Ctx.m_pTheme->m_FocusRing` 且**编辑期间常驻**（只在悬停时画会得到「裸文本框」）。落地调用点：CFG 编辑器顶部标题与文件树行内改名（`src/game/client/components/qmclient/cfg_editor_ui.cpp`）。
- 禁止的反面写法：用常驻 `InputField` 当标题（占满一整条工具条宽度，而且只读路径与可编辑名字长得一样）；把命中区做成整行（双击空白就能改名，和 VSCode 手感相反）；编辑态宽度写死成整行或按比例铺满（长名字会盖住右侧动作）；让 `DoEditBox` 自己吃回车（Esc 取消与外部点击提交就再也对不上）；提交后不比较原值就落盘（等于每次失焦都写一次磁盘）。

### 3.13 下拉框（Dropdown）

- 定义：触发器 + 浮层列表，浮层底色属于「弹层」层（默认与控件底一致），触发器底色属于「控件」层，搜索与分页由组件内部完成。
- 唯一实现：`CQmDropdownState` / `CQmDropdownSearch` / `SQmDropdownVisualStyle` / `SQmDropdownPopupPolicy` / `QmDropdownFixedHeight`（`src/game/client/QmUi/QmDropdown.h`）、`QmSettingsDropdownVisualStyle`、`CUi::DoSettingsDropDown`、`ui_token::dropdown::EntryInsetX`。
- 锚点下拉沿触发器接缝展开和收起，表面、描边和选项共用弹层动画进度。触发器靠接缝的两个圆角也随该进度连续变化，由 `SRoundedSurfaceParams::m_CornerRadiusScale` 统一传给着色器和几何回退，填充与描边共用同一形状。退场只回绘弹层持有的选项快照，不继续执行内容回调。
- 禁止的反面写法：自绘展开列表；复制一份弹层配色；触发器与浮层各用一份透明度。

### 3.13b 下拉触发器（Dropdown trigger）

- 定义：**一枚胶囊**，左端是当前选中文案（为空时显示占位），右端是同一条胶囊里的内联 chevron，展开态翻面。用于「点开一个列表」但列表由调用方自己弹（自绘 picker / 二级面板 / 就地候选）的入口。
- 唯一实现：`ui_widget::DropdownTrigger` + `ui_widget::SDropdownTriggerOptions` + `ui_widget::ResolveDropdownTriggerLayout` / `SDropdownTriggerLayout`（`src/game/client/QmUi/UiButtons.h` / `.cpp`）。底色走 `DrawButtonSurface` 的 `EUiButtonRole::SECONDARY`（即 `ResolveConfiguredControlSurface()`，与输入框、按钮同一份配置）；圆角取 `ui_token::list::RowRadius(Rect.h)`；文案与 chevron 共用 `ui_token::dropdown::EntryInsetX(FontSize, Rect.h)` 这一条内退；几何只在 `ResolveDropdownTriggerLayout` 里算一次（纯函数、头内内联，单测 `qm_dropdown_trigger_layout_test.cpp` 直接验它）。高度由调用方给 `SSettingsContentMetrics::m_LineHeight`。落地调用点：Bind 工作室「添加功能」（`QmCardCatalogBind.cpp` 的 `RenderQmBindCommandEditor`）。
- 禁止的反面写法：**拆成「一个按钮 + 旁边一个独立圆箭头」**（两种底色、两个高度，箭头还比文字大一圈）；chevron 单独走 `DoButton_QmIcon` / `DoButton_Menu`；触发器自己算一套左右内退或圆角；触发器高度不等于同一列输入框的高度；展开态不给 `m_Open`（箭头不翻面，玩家看不出列表已经开了）。

### 3.13c 背景模糊来源（blur source）

- 定义：`CUIRect::Draw` 在 `Color.a ∈ (0,1)` 时采样当前模糊源。菜单壳层使用背景边界的快照。公共弹层栈在主菜单绘制后、遮罩绘制前刷新一次快照，二级面板和提示共用。无法读取交换链时沿用已解析的离屏背景层。
- 唯一实现由 `CUi::PrepareGaussianBlurFromTarget` 接收已解析的离屏目标，或由 `CUi::RefreshGaussianBlurFromCurrentBackbuffer` 在场景绘制后更新屏幕快照。按键绑定编辑器先合成键盘和景深，再更新快照并调用 `CUi::RenderGaussianBlur` 绘制浮窗底面。
- 禁止在面板内逐个控件捕获背景，或在文字和指示线绘制后才采样。


### 3.14 提示（Tooltip）

- 定义：悬停后的补充说明，默认不常显、不占布局；配置项默认使用配置描述。带文字的布尔开关由 `ui_switch_tip::Fallback`（`src/game/client/QmUi/UiSwitchTipPolicy.h`）过滤只复述标签或卡片标题的兜底说明；普通页不弹空提示，功能搜索仍显示命令名。机制说明仅在当前译文与标签逐字相同时省略。逐行开关优先显示临时接管原因，其次是提供额外信息的条目说明，最后取配置说明。筛选胶囊在输入趟绑定命令与标签。图标按钮保留动作提示。
- 唯一实现：`ui_widget::Tooltip`（`src/game/client/QmUi/UiOverlays.h`）、`GameClient()->m_Tooltips.DoToolTip(...)` / `DoToolTipForRect(...)` / `DoToolTipForRectForced(...)` / `DoSmallToolTip(...)` / `DoSettingsToolTipForConfig(...)`（`CTooltips`，`src/game/client/ui.h`）；设置页按系统鼠标命中，游戏内虚拟光标由调用方完成命中后用 `DoToolTipForRectForced`。尺寸与颜色使用 `ui_token::tooltip::*`，淡入淡出使用 `ui_token::motion::TOOLTIP_FADE`，跨锚点的位置和尺寸由 `CQmTooltipMotionState` 使用 `TOOLTIP_MOVE_SPRING` 推进。
- 禁止的反面写法：用 tooltip 承载必须常显的信息（应当用行尾说明）；给悬浮提示单设背景色（背景复用 `ResolveConfiguredSecondaryPanelTheme().m_Surface`）；自己画矩形加文字；把长句塞进 tooltip 而不给 `m_MaxWidth`。

### 3.15 浮层骨架（Secondary panel）

- 定义：二级菜单/信息面板的外壳：标题栏、滚动内容区、行（开关/下拉/说明），生命周期由外壳统一管理。
- 唯一实现：`CSecondaryPanel` / `ui_widget::DrawSecondaryPanelShell` / `SecondaryPanelProperties` / `ResolveSecondaryPanelMetrics`（`src/game/client/QmUi/SecondaryPanel.h`）、`CUi::DoPopupMenu` + `SPopupMenuProperties`（`ui.h`）；尺寸与颜色 `ui_token::secondary_panel::*`。
- 禁止的反面写法：自己搭标题栏与滚动区；面板内行间距各写一份；打开时不登记 `SPopupMenuId`。

### 3.16 模态与轻提示（Modal / Toast）

- 定义：模态需要用户确认，轻提示不需要；两者都走统一的出现/消失过渡与层级。
- 唯一实现：模态走 `CUi::DoPopupMenu` + `ui_widget::SecondaryPanelProperties` / `CSecondaryPanel`（`SecondaryPanel.h`）或既有 `CUi::ShowPopupConfirm` / `CUi::ShowPopupMessage` 链路（`src/game/client/ui_popups.cpp`）；轻提示只走 `qm_ui::Toast` / `qm_ui::RenderToasts`（`QmToast.h`、`QmToastRender.cpp`），由 `CToastQueue` 按条目年龄计算透明度、位移和缩放，`qm_ui::RenderToasts` 围绕每条通知的中心缩放，堆叠间距固定。胶囊宽度由 `qm_ui::ToastWidth` 按正文、动作与图标宽度自适应（只受 `ui_token::toast::MAX_WIDTH` 与屏幕宽度约束，不设固定最小宽度）；`EQmToastKind::SUCCESS` 统一由 `qm_ui::ToastShowsCheck` 判定并在左侧绘制绿色勾选图标（`ui_token::toast::ICON_SIZE/ICON_GAP`），其余类型保持纯文本。尺寸取 `ui_token::confirm_dialog::*` / `ui_token::toast::*`；动效取 `ui_token::motion::MODAL_FADE_SCALE` 与 `QmToast.cpp` 的位移参数。整屏自绘模态（如资源大图预览）必须用 `m_CenterInViewport + m_BlockUnderlyingPointerInput + m_TransparentShell` 注册 `DoPopupMenu`，以阻断底层指针、滚动、悬停外观与提示气泡，再在回调内自绘遮罩和共享元素。模态与 Toast 不绘制投影，层次只由表面色与静态描边表达；调用点不得再补阴影（本客户端 UI 无阴影风格）。
- 禁止的反面写法：用 toast 承载需要确认的破坏性操作；模态自己写淡入；确认框宽度写死；toast 宽度写死或成功提示省略左侧勾选图标；按页签或「实体层预览」开关隐藏资源放大预览入口（开关只决定实体层材质的预览内容），或把实体层图集直接当整张场景拉伸而不走 7×7 瓦片布局。

### 3.16a 气泡确认（Popconfirm）

- **定义**　锚定当前控件的轻确认，跟随滚动，锚点离开视口时取消。
- **唯一实现**　`QmShowPopconfirm` 与 `qm_popconfirm_layout::ResolveRect` 使用 `ui_token::popconfirm`。正文和按钮由 `QmDialogLayout.h` 按同一内容宽度测量和绘制，危险操作使用 `ui_token::color::DANGER`。
- **禁止的反面写法**　按正文宽度忽略按钮和内边距，脱离列表裁剪区摆放，添加全屏遮罩或绑定回车确认。

### 3.16b 模态确认（ConfirmDialog）

- **定义**　需要玩家决定是否继续的弹窗，标题可选，回车不触发动作。
- **唯一实现**　`CUi::ShowPopupConfirm` 使用 `ui_token::confirm_dialog` 与 `QmDialogLayout.h`。外宽为正文、标题和按钮组留出空间，并受视口限制。多动作确认可沿用同一排版，例如资源编辑器退出确认。
- **禁止的反面写法**　给无标题模式另设紧凑字号，把危险操作画成普通按钮，或按固定单行高度裁切正文。

### 3.16c 消息提示弹窗（Alert）

- **定义**　居中展示需要玩家阅读的消息，回车和 Esc 可关闭。
- **唯一实现**　`CUi::ShowPopupMessage` 使用同一套 `ui_token::confirm_dialog` 正文档、行间距与自适应宽度。错误正文取 `ui_token::color::DANGER`。
- **禁止的反面写法**　测量时另算一套内容内边距，或用消息提示弹窗承载需要玩家决定的操作。

上述 Token 均为未缩放的 UI 单位。资源编辑器按其 `UiScale` 换算一遍后供测量和绘制共用。

### 3.17 状态栏角色色（Status bar roles）

- 定义：状态栏底轨、条目底、条目标签常态与选中态是「组件内部角色」，不是玩家配置项。
- 唯一实现：`ui_token::status_bar::{TRACK, ITEM_FILL, ITEM_LABEL, ITEM_LABEL_SELECTED, RADIUS}`（`UiTokens.h`）。
- 禁止的反面写法：卡片里写 `ColorRGBA(0,0,0,0.5f)` / `ColorRGBA()`；给状态栏加一条玩家颜色配置。

### 3.18 对比表：各类提示

| 组件 | 出现时机 | 布局占位 | 交互与生命周期 | 唯一实现 |
| --- | --- | --- | --- | --- |
| 行尾说明 | 常量显示 | 同行内、不占行高 | 无交互，随行存在 | `DoSettingsInlineHint` |
| 说明行 | 常量显示 | 独占一行（`Flow.Text`） | 无交互 | `CSettingsContentLayoutFlow::Text` |
| 控件内后缀 | 常量显示 | 控件内部右侧 | 随控件值变化 | `ResolveInlineTrailingTextLayout` |
| Tooltip | 悬停/聚焦 | 浮层，不占布局 | 移开即消失；配置项自动取描述 | `CTooltips::DoToolTip` / `ui_widget::Tooltip` |
| Toast | 事件触发 | 浮层，不占布局 | 计时自动消失 | `qm_ui::Toast` / `qm_ui::RenderToasts` |
| 气泡确认 | 单条操作前 | 锚定浮层 | 点确认或取消，Esc、点外部和锚点移出视口时取消 | `QmShowPopconfirm` |
| 模态确认 | 破坏性操作前 | 居中浮层 | 点确认或取消，Esc 按取消处理 | `CUi::ShowPopupConfirm` |
| 消息提示弹窗 | 需要阅读消息时 | 居中浮层 | 回车或 Esc 关闭 | `CUi::ShowPopupMessage` |
| 加速带速度标签 | 逆向提示开启且入口在可读视口内 | 地图世界空间，不占 HUD 布局 | 近距逆向接近或穿行时按速度变色 | `CQmSpeedupReverseHint`（`src/game/client/components/qmclient/speedup_reverse_hint.cpp`） |
| 坐标旁 `Go!` | 角色命中逆向加速段，且坐标可见或达到唤出条件 | 坐标行尾部 | 每个角色仅展示一个目标段的状态，复用坐标行显隐与字号 | `CNamePlatePartSpeedupReverseGo`（`src/game/client/components/nameplates.cpp`） |

### 3.19 对比表：各类浮层与菜单

| 组件 | 打开方式 | 布局占位 | 关闭条件 | 唯一实现 |
| --- | --- | --- | --- | --- |
| 下拉浮层 | 点触发器 | 覆盖在内容上，不撑开布局 | 选中、点外部、Esc、触发器失焦 | `CQmDropdownState` + `CUi::DoSettingsDropDown` |
| 自绘 picker 的下拉触发器 | 点触发器 | 内容列里占一行，与输入框同高 | 弹层展开由调用方管，Esc/选中/点外部同一套 | `ui_widget::DropdownTrigger` |
| 二级菜单 | 点父项 | 覆盖，带 `m_BlockUnderlyingPointerInput` 语义 | 点外部、Esc、父项切换、父容器销毁 | `CSecondaryPanel` + `SPopupMenuProperties` |
| 气泡确认 | 点条目动作 | 锚定在容器内 | 确认、取消、Esc、点外部或锚点移出视口 | `QmShowPopconfirm` |
| 模态确认 | 操作请求 | 居中遮罩 | 确认/取消/Esc | `CUi::ShowPopupConfirm` + `SConfirmPopupContext` |
| 消息提示弹窗 | 消息到达 | 居中遮罩 | 回车/Esc | `CUi::ShowPopupMessage` |
| 轻提示 | 事件 | 角落浮层 | 计时结束 | `qm_ui::Toast` / `qm_ui::RenderToasts` |
| 颜色选择器 | 点色块 | 浮层，锚定指针 | 选中、点外部、Esc | `SettingsColorPicker.h` + `CUi::ShowPopupColorPicker` |

### 3.19a 取色器通道轨道（color picker channel track）

- 定义：取色器与皮肤 HSL 滑条的轨道，应显示「当前其它通道已生效」的真实颜色轴；OKLCH 的 H 轨与色环共用固定参考色，C 轨在 L 过低时按可见下限预览，保证当前色为纯黑时 H/C 仍是可读标尺。颜色值仍以 sRGB 的 `ColorRGBA` 输出，OKLCH 只作为取色器工作空间，不改变配置或皮肤存储格式。
- 唯一实现：`qm_picker_color::ResolveChannelTrack` / `ToRgba` / `FromRgba`（`src/game/client/QmUi/ColorPickerColor.h`）；取色器接入 `CUi::PopupColorPicker`（`src/game/client/ui_popups.cpp`），皮肤接入 `CMenus::RenderHslaScrollbars`（`src/game/client/components/menus_settings.cpp`）。OKLCH 彩度上限与色域映射走 `OKLCH_MAX_CHROMA`；超出 sRGB 时保持 L/H 降低 C；H/C 可见性走 `OKLCH_HUE_REFERENCE_*` 与 `OKLCH_CHROMA_TRACK_MIN_LIGHTNESS`。
- 禁止的反面写法：HSL 的 L 轨直接用黑→白线性插值（漏掉中点的饱和色）；HSL 的 S 轨固定用中亮度灰→纯色（无视当前 L）；HSV 的 S/V 轨固定用 V=1 或 S=1 的纯色（无视当前另一通道）；RGB 的 R/G/B 轨从黑→纯通道色（丢掉另外两个通道）；让 L/C/H 等通道轨道继承当前颜色的 alpha（轨道固定不透明，透明度只由 A 轨表达）；把 OKLCH 的 H/C 轨直接绑在当前 L/C 上（当前色为黑时整条轨道变黑）；通道轨道只靠渐变描边而没有固定外描边（纯黑轨道会失去边界）；把 OKLCH 的 C 直接裁到 0..1 或直接裁 RGB；在绘制代码里另写一份 OKLCH 换算。

### 3.19b 渐变调色板行（Gradient palette row）

- 定义：一行内从左到右显示色标，点击色块打开取色器，右侧的「＋」复制末尾色标，「－」移除末尾色标。数量上下限由配置可用的色标数量决定，至少保留一色。发言配置有多个色标时，在同一行的色块和加减按钮之间显示渐变预览，窄行优先留出操作空间。发言文字和该预览都用 15° 线性渐变，范围 110%，水平和垂直中心均为 50%。
- 唯一实现：`CMenus::DoColorGradientPaletteRow`（`src/game/client/QmUi/cards/QmColorGradientEditor.cpp`）。`ResolveQmGradientPaletteRow` 计算色块、同行预览和按钮的位置，`SQmGradientPaletteStops` 直接绑定各卡片的颜色与数量。
- 与单色行的区别：单色行用 `ResolveSettingsColorRowLayout` 在主行放置一个色块和重置按钮。渐变调色板行用色块的左右顺序表达渐变顺序，重置仍由卡片主行负责。
- 禁止的反面写法：为同一组色标再提供数量滑条，或在各卡片中分别计算色块与加减按钮的位置。

### 3.20 公告行级排版（MOTD line layout）

- 定义：服务端公告按行分类，整行都是框线/制表字符的行按统一格子推进（一格一字形、字间距为 0，相邻横线首尾相接），其余行沿用普通文本排版；格宽与行高由字体实测，不写死像素。
- 唯一实现：`QmMotdLayout::Build` / `QmMotdLayout::IsBoxDrawingLine` / `QmMotdLayout::IsBoxDrawingCodepoint`（`src/game/client/QmUi/QmMotdLayout.h`）；接入点 `CMenus::DrainIngameMotdParagraphCache` 与 `CMenus::RenderIngameMotdParagraph`（`src/game/client/components/menus_ingame.cpp`，正文逐段排版，页面可见时每帧推进一段。首次显示或正文变化时可以绘制已完成的部分）；字号与压缩下限走 `ui_token::motd::FONT_SIZE`、`ui_token::motd::BOX_CELL_MIN_RATIO`。
- 禁止的反面写法：把框线行交给普通文本排版（字距把横线切成一节一节）；用固定像素当格宽或行高（换字号就错位）；超宽时继续压缩到笔画互相吞掉而不是截断可见字数；在渲染趟逐字形即时绘制（每帧重建文本容器）。

### 3.21 回放控制卡（Replay transport card）

- 定义：demo 播放与 Rank 1 / 练习组查看模式共用的底部回放控制卡，包含名称栏、进度条、传输按钮、切片行与显示选项；强调色跟随用户界面强调色，表面、投影、描边、进度槽与 Live 指示来自组件内部角色色。
- 唯一实现：颜色 `ui_token::replay::{CARD_*, TRANSPORT_BAR, CONTROL_FILL, CONTROL_FILL_SUBTLE, DISPLAY_BASE, SEEK_TRACK, PLAYHEAD, MARKER_SHADOW, LIVE_*, POPUP_BACKDROP}`（`src/game/client/QmUi/UiTokens.h`）与强调色 `Ui()->QmControlTheme().m_Accent`；尺寸 `qm_demo_ui::{CARD_*, PLAYER_PANEL_HEIGHT, PLAYER_MARGIN, NAME_BAR_HEIGHT, NAME_LABEL_FONT_SIZE, SEEK_BAR_HEIGHT, SEEK_ROUNDING, PLAYHEAD_RADIUS, TIME_BAR_HEIGHT, BUTTON_BAR_HEIGHT, CONTROL_RADIUS, CONTROL_FONT_SIZE, LIVE_ICON_SIZE, CUT_BAR_GAP, CUT_BAR_HEIGHT, CUT_SECTION_HEIGHT, CONTROL_MARGIN, POPUP_RADIUS}`（`src/game/client/components/qmclient/demo_ui.h`）；绘制入口 `CMenus::RenderDemoCard` / `CMenus::RenderDemoPlayer`（`src/game/client/components/menus_demo.cpp`）；Esc/隐藏状态 `COnlineReplayUiState`（`src/game/client/components/qmclient/online_replay_player.h`）。
- 禁止的反面写法：在 `menus_demo.cpp` 写 `ColorRGBA(...)` 字面量或第二份回放强调色（`DEMO_ACCENT`）；把控制卡高度、按钮上限、进度条圆角各写一份；查看模式仍显示切片/导出等 demo 专属入口；Esc 面板与点击外部关闭各维护一套状态。

### 3.21a 控制页多键绑定行（Controls multi-key binding row）

- 定义　每个动作使用一块暗色行背景和一个加号，逐行列出可单独更换、删除的按键。悬浮动作名显示预设命令，悬浮键位显示该键的完整命令。
- 唯一实现　控制页与全局搜索共用 `CMenusSettingsControls::RenderSettingsBinds`。`qm_bind_overview::FindKnownAction` 负责归类。底栏由 `ResolveControlsFooterLayout` 排布，`qm_controls_history::CEdit` 将换键、增删和整次重置交给 `qm_ui_undo`。
- 禁止的反面写法　为常用组合单独维护一套单键控件，换键时用预设覆盖附加表情或提示，或把一次覆盖拆成两个撤销步骤。

| 入口 | 操作对象 | 加号的作用 |
| --- | --- | --- |
| 控制页多键绑定行 | 一个动作对应的多个按键 | 给同一动作另绑一个键 |
| 按键绑定编辑器 | 一个键上的命令列表 | 为选中的键追加命令 |

### 3.22 按键绑定编辑器（Bind Studio）

- 在同一张画布上查看键盘和鼠标绑定。锁定键位后，用一条跟随当前界面强调色的直线从键帽连到绑定浮窗最近的直边。指示线只绘制线条和两端的圆点，绑定命令在浮窗的「已绑定功能」列表中显示。
- 顶栏保留返回、六种配列和 CFG 入口。`qm_bind_studio_2d_model` 默认为 2（104 键）。CFG 返回键盘后沿用选键和撤销记录。从键盘返回则回到原页面。
- 键帽使用 Kenney Input Prompts 1.5A（CC0）图集。空键底与字色由控件表面/文字色派生，已绑定键使用配置文字色，当前键填充主题强调色；不再保留 bind_studio 专属深蓝硬编码色板。
- 悬停键帽或鼠标键时立即更新选中。点击或按实体键锁定。实体键在当前配列中缺席时，临时键帽出现在画布空处，原配列不变。
- 锁定后划过其他键仍保留特写和指示线。点击其他键可以改选。进入浮窗再回到键帽时恢复悬停跟随，收起连线和临时键。录入命令、捕获按键和操作弹窗时暂停选键。
- 绑定浮窗常驻，默认在右侧。拖动顶端短横条可移动浮窗，位置按可移动范围的比例保留到工作区关闭。全景按默认浮窗左侧的空间排键。放大后键盘可以延伸到浮窗下方，浮窗挡住的键不参与拾取。模糊不可用时加深底色。
- 浮窗使用 `INSPECTOR_HEIGHT_2D` 限制高度，底色取 `ResolveConfiguredInterfaceSurface()` 并跟随 `qm_ui_border_mode`。锁定图标与指示线跟随当前界面强调色。按键捕获、撤销、修饰键和页签固定在顶部，只有下方内容超出时才显示滚动条。
- 已绑定命令共用一个圆角列表，行间用细线分隔。点击正文编辑，右端删除按钮独立命中。添加区的命令输入框与添加按钮并排，空间不足时按钮换行。绑定一览把标记放在命令下方，保留命令列宽。
- `LayoutInspector`、`SplitCommandRow` 和 `LayoutOverviewRow` 统一计算浮窗内部布局。标题、输入框、列表行和修饰键分别使用 `ui_token::bind_studio` 下的 `ROW_HEIGHT`、`INPUT_HEIGHT`、`LIST_ROW_HEIGHT` 和 `BUTTON_HEIGHT`。普通设置卡片沿用设置页布局。
- 悬停镜头在指针落点拉近并倾斜整块键盘。相邻键之间只换焦点，移得更远再平移镜头。未锁定时移出键盘和鼠标区恢复全景。
- `SKeyboard2DPointer::Track` 在拾取前更新 `CKeyboard2DMotion`。镜头推拉、平移、焦点移动分别使用 `CAMERA_ZOOM_2D`、`CAMERA_PAN_2D`、`FOCUS_MOVE_2D`，三者均为临界阻尼，反向时不越过新目标。按下到松开期间固定视角，绘制和拾取共用同一帧 `SKeyboard2DCamera` 的 `Project` / `Unproject`。
- 键帽主题色和浮窗立即响应。选中框中心和宽高随焦点平滑移动，远距离切换时淡去途中的描边。清晰区按完整键帽外扩一个键距，`SKeyboard2DFocus` 提供边界和羽化宽度。转场跟随全局动效等级。
- `ForEachKeycapSlice` 在图块外沿保留透明采样区，长键的内部切片保持相接。斜视下选中框内外缘都用像素覆盖率过渡。`CKeyboard2DBlur` 在画布上用两倍宽高绘制清晰层，缩小后再做高斯模糊。高分辨率目标不可用时退回单倍绘制，无法使用离屏模糊时由 `CKeyboard2DRenderer` 对焦外键帽多点采样。
- 唯一实现由 `bind_keyboard_layouts.cpp` 提供配列，`LayoutWorkspace2D` 和 `SInspectorPosition` 管理画布和浮窗。`LayoutKeyGuide` 按键面投影和浮窗位置选取端点，`RenderKeyGuide` 在景深合成后绘制。尺寸与镜头动效取自 `ui_token::bind_studio`，颜色统一取 `ResolveConfiguredInterfaceSurface` / `ResolveConfiguredControlSurface` / `ResolveConfiguredAccentColor` / `ResolveConfiguredTextColor`。
- 禁止用全景矩形拾取倾斜的键，或将指示线、顶栏和面板文字画进景深层。移动浮窗不能改变键位或保存的配列。

### 3.23 CFG 文本编辑器（cfg text editor）

- 定义：Bind 工作室的文稿工作区，也是设置-控制页的「CFG」页签：编辑 `qm_bind/` 下的 cfg 脚本并落盘。三栏包含可折叠的多层文件树、正文与 exec 引用栏。工具条包含撤销、重做、查找、绑定按键、还原、保存与独立的应用动作。`Ctrl+Z`、`Ctrl+Shift+Z`/`Ctrl+Y`、`Ctrl+F`、`Ctrl+H`、`Ctrl+G`、`Ctrl+/`、`Ctrl+S` 分别负责撤销、重做、查找、替换、跳行、切换注释和保存。保存只写盘，应用先校验、必要时保存，再执行当前 cfg。切换文档、新建或还原前确认是否放弃未保存修改；切回磁盘内容未变的文件时恢复光标、选区、滚动位置和撤销历史。

- 唯一实现：尺寸令牌 `ui_token::cfg_editor::*`；控件高度与字号 `ResolveSettingsContentMetrics`；纯逻辑 `qm_cfg_editor::{CEditHistory, SplitLines, CollectBindRequests, Validate, IssueMessage, ParseKeySlot, CountLines, CaretLineColumn, BuildDocument, SanitizeCfgFileName, BuildCfgPath, IsOwnedCfgPath, ScanCfgTree, ExecRefCfgPath, ExecCommandForPath, RowStepFor, LineHeightFor, RowContentInsetFor, RowTopFor, ApplyQuotePair, CollectExecRefs, ExecsItself, AnalyzeLine, CompletionAt}`；落盘复用 `qm_bind_workshop::SaveCfgFile`；编辑入口 `qm_cfg_editor_ui::HandleInput` 与 `CMenus::RenderSettingsBindCfgEditor`；正文、行号与光标共用 `TextRender` 实测字高、同一条字框排版原点，字框在行步进内居中（`DoEditBoxMultiLine` 的纵向内边距走 `HMargin`，`VMargin` 切的是左右）；双引号自动补对，引号内自由文本沿用命令补全语义；正文滚动走 `CScrollRegion` 覆盖式滚动条，滚轮由该容器独占，多行输入关闭内部滚轮；读文件保留 UTF-8 BOM，写回时原样恢复；保存前比较磁盘正文与 BOM，外部修改时要求先还原；应用通过 `QmConsoleSyntax` 校验后执行 `ExecCommandForPath`。

- 禁止的反面写法：把保存与应用合并成一个动作；在保存失败、磁盘正文已变化或配置仍有诊断时继续执行；丢弃 BOM、撤销历史或已保存文档的编辑现场；为编辑器另写命令解析、补全、语法着色或字节/字形坐标换算；切换文档时静默丢弃未保存正文；给根目录加折叠箭头；无条件为文件行动作列预留宽度；在 UI 层直接写绑定表而绕过 `pApplyBind`；用名义字号推算行步进或让行号槽自行计算滚动；把包含行距的行步进当成光标字框高度；用 `VMargin` 给多行输入加纵向留白（它只切左右），或按带降部字形的墨迹中心反算整行内退导致数字与中文偏上；再给行号套一层独立垂直居中，导致数字、正文和光标基线分离；让正文与多行输入同时消费同一滚轮或反转滚动方向；引号内命令完成后仍按自由文本跳过自动空格；在 CFG 绘制期间临时关闭全局动效等级。

### 灵动岛左侧标识（Dynamic island logo）

- 定义：计时器或右侧状态仍在显示且左栏已空时，用轻微呼吸的 Qm 图标补位，宽度足够再显示 QmClient 字样。
- 唯一实现：`QmHudMediaIslandLogoWidth` 统一计算避让和绘制所需的左栏宽度，`QmHudMediaIslandLogoLayout` 按当前可用宽度排版，使用 `ui_token::island_logo` 和 `CQmTitleBadge::RenderLogo`。
- 禁止的反面写法：挤占已有信息、移动计时器，或单独为标识显示一个空岛。

### 灵动岛边缘流光（Dynamic island edge glow）

- 定义：主岛切歌、替换通知或展开通关结算时，沿液态外轮廓短暂亮起渐变细边。常驻模式空闲时缓慢转动，减少动效时只改变亮度。
- 唯一实现：`CHudIslandGlow` 接收当前事件，使用 `UiTokens.h` 的 `ui_token::island_glow` 周期、色标与物理像素尺寸，主岛和结算卡共用同一帧参数。
- 禁止的反面写法：逐帧按歌词、播放进度或封面加载重播流光，覆盖倒计时颜色，或让结算卡自行重启动画。

### 3.24 灵动岛换位切片与融合投票（Dynamic island swap slice and vote panel）

- 定义：灵动岛在入站换位最后 10 秒以主缓冲纵向切片滚筒展示双方 Tee 与游戏资源钩爪贴图桥接（贴图缺失时回退程序化链环），并在桌面在线对局中接管投票三行展开与投后单行紧凑条。
- 唯一实现：换位切片时序与合并裁剪段 `qm_island_swap::{SSwapWallClock, BuildMergedSliceSpans, RenderSliceRoll}`（`src/game/client/QmUi/QmIslandSwapSlice.h`、`src/game/client/QmUi/QmIslandSwapSlice.cpp`），角色色 `ui_token::island_swap::*`；融合投票面板 `qm_island_vote::Render`（`src/game/client/QmUi/QmIslandVotePanel.h`、`src/game/client/QmUi/QmIslandVotePanel.cpp`），角色色与尺寸 `ui_token::island_vote::*`；接入与布局策略 `QmHudMediaIslandPlanLeftWing`、`QmHudIslandVoteRows`（`src/game/client/components/hud_media_island_logic.h`）及 `CHud::RenderMediaIsland`（`src/game/client/components/hud.cpp`）。
- 禁止的反面写法：在 `CHud::RenderMediaIsland` 中开启离屏 `BeginRenderTarget` 二次重采样文字或打断交换链多采样通道；直接用 50Hz 整数 `GameTick` 驱动切片动画造成高刷阶梯卡顿；在 `QmIslandSwapSlice.cpp` 或 `QmIslandVotePanel.cpp` 中书写裸 `ColorRGBA(...)` 字面量。

### 3.24a 灵动岛消息副岛（Island message panel）

- **定义**　存读档、高光、Gores 最后一人和 QQ 通知共用一条消息副岛。从主岛向下分离，底部空间不足时向上分离，到期前沿原路收回。连续通知替换内容并延长显示，减少动效时原位淡入淡出，关闭动效时直接切换。
- **唯一实现**　`SQmIslandMessageMotion` 复用主岛的液滴弹簧与形变。涉及融合的轮廓交给 `CHud::RenderMediaIsland`，`QmRenderIslandMessage` 负责图标、正文和独立背景回退。
- **禁止的反面写法**　每个消息源各做一套滑入动画、重复绘制融合轮廓，或让动画状态保存已撤销的消息正文。

### 3.25 身份工作台（Profiles identity workbench）

- **身份卡快捷操作**　左键单击选中身份。双击同一张身份卡时，左键应用到本体，右键应用到分身，同时选中该身份。右键单击不改变选择。左右键混点、跨卡片点击和行尾删除区域均不触发应用。回车仍应用到当前操控的角色。
- **定义**：个人身份不是一份整包配置，而是可组合的原子集合：名字、战队、皮肤（含是否使用自定义颜色与配色）、国旗、表情。每份身份自己记录「包含哪些原子」，未包含的原子在应用时完全不动当前 Tee；名字留空永不覆盖名字，清空战队必须显式选择「清空战队」。页面由「当前 Tee 主卡 + 身份库 + 身份组合器」组成：主卡同时呈现本体与分身的当前身份，国旗在各自身份块内垂直居中；捕获与新建是身份库标题栏右侧的两个幽灵图标按钮（相机/加号），捕获对象固定为玩家正在操控的 Tee（`g_Config.m_ClDummy`），不再提供本体/分身切换；组合器逐原子提供包含开关与值选择；身份可直接应用到本体/分身，或作为条目绑定进对应身份菜单。
- **唯一实现**：字段位 `EProfileField` 与 `CProfile`（`src/game/client/components/tclient/skinprofiles.h`），应用语义 `CSkinProfiles::ApplyProfile`、持久化 `add_profile_atomic`（`skinprofiles.cpp`）；布局 `qm_profiles_layout::ResolveProfilesPageLayout`（`src/game/client/QmUi/cards/QmProfilesLayout.h`）决定宽屏内联、两栏比例、身份库列数（宽屏双列卡片，窄屏单列）、可见行数与组合器基础高度；页面 `CMenus::RunTClientProfilesCard`（`src/game/client/QmUi/cards/QmCardCatalogTClientProfiles.cpp`）复用 `ui_widget::{DoIconButton, DropdownTrigger, Toggle, InputField, PrimaryButton, SecondaryButton}`、`ui_widget::CSecondaryPanel` 选择器与 `CUi::ShowPopupConfirm`；身份库标题为「Personal identities · N」，计数不再有独立胶囊底；Hero 与身份库/检查器使用同一份 `PANEL_FILL` 面板底，身份卡底色取 `SURFACE_HIGHLIGHT`，选中/悬浮取 `LIST_ITEM_SELECTED`/`LIST_ITEM_HOVER`，不得再新增页内蓝色或强调色卡片底；身份卡与 Hero 头像共用 `GALLERY_TEE_*`/`AVATAR_FILL` 的 Tee 缩放、比例与预览底板，不得再用左侧竖直选中条，身份引用的皮肤要显式 `FindContainerOrNullptr` 请求加载并把皮肤列表 revision 纳入卡片 revision；国旗选择直接复用 Tee 设置页的 `PopupSettingsCountrySelection`，不得再维护第二套国旗列表；皮肤原子重新打开时保留身份已保存的皮肤与配色，不得回填当前 Tee；组合器预览展示身份自身保存的外观，原子开关只决定应用时是否写入；战队与皮肤行使用「可编辑输入框 + 尾部下拉动作」的组合框形态，输入即时写回身份，尾部动作打开二级选择器，不得再拆成独立预览块或第二套下拉；表情行必须复用 `qm_tee_emote_slider::Do`（Tee 设置页同一份滑块胶囊实现）与 `LocalizedName`，不得复制每个表情按钮的绘制和点击逻辑；尺寸和角色色取 `ui_token::tclient::profiles::*`；身份菜单联动只有 `qm_wheel_presets::{ApplyProfileToIdentity, MatchProfile}`（`src/game/client/components/qmclient/wheel_presets.{h,cpp}`）。
- **禁止的反面写法**：再用 `qm_profile_name/clan/skin/colors/emote/flag` 这类全局「保存/加载」开关决定整份身份的字段（字段归属必须写在身份自身）；把名字、战队留空当成「覆盖为空」（只有显式清空战队才允许写空）；把自定义颜色拆成独立原子（颜色属于皮肤原子，选皮肤/捕获皮肤时整体写入 `m_UseCustomColors` 与配色）；把战队、国旗做成自由文本输入而不提供从既有身份复用的选择器；为身份库或选择器另写一套滚动容器；用「Enable Deleting」这类模式开关代替单次删除确认；把「加入身份菜单」继续写进旧版公共轮盘而不写进 `identity` 轮盘；用固定像素写死两栏宽度、Tee 尺寸或原子行高；把删除按钮做成与主操作同色的普通按钮。

### 3.26 首次启动欢迎页（First launch welcome）

- **定义**：首次启动在语言选择之后展示的阻断式引导卡片：标题与说明文案、昵称输入、服务器浏览器完成标记开关（含常显说明）与「跳过教学 / 进入教学服务器」动作。卡片按视口高度缩放并居中，内容超出可视高度时正文区域滚动、页脚按钮固定；窄视口下昵称标签与页脚按钮转为纵向堆叠。
- **唯一实现**：`qm_first_launch::ResolveMetrics` / `ContentWidth` / `ToggleTextWidth` / `TextLineSpacing` / `BuildLayout`（`src/game/client/components/qmclient/first_launch_ui.h`）负责全部几何与测量；欢迎页专用尺寸集中在 `ui_token::first_launch`（`UiTokens.h`），通用间距取 `ui_token::spacing` / `ui_token::settings`。页面入口 `CMenus::RenderQmFirstLaunchPopup`（`src/game/client/components/qmclient/menus_qmclient_first_launch.cpp`）：外壳用 `ui_widget::DrawSecondaryPanelChrome` 与二级面板共享遮罩、模糊、主题表面和静态边框；上下文用 `CMenus::SettingsUiContext` 并统一挂 `PanelTheme`；段落测量与绘制用 `MeasureSettingsParagraph` / `DrawSettingsParagraph`；控件复用 `ui_widget::{InputField, ToggleInput, DrawToggle, PrimaryButton, SecondaryButton}` 与 `CScrollRegion`；次级文字取 `ui_token::color::TEXT_SECONDARY.a`，控件底取 `ResolveConfiguredControlSurface`。
- **禁止的反面写法**：在 `RenderPopupFullscreen` 里用 `DoButton_Menu` / `DoButton_CheckBox` 和硬编码 `VSplitLeft(60)` / `VMargin(80)` 拼页面；给欢迎页卡片使用任何投影阴影（本客户端 UI 无阴影风格）；在标题下加装饰横条；多行文字不设行距或测量与绘制用两套行距；用配置 tooltip 承载昵称传输说明（它会盖住昵称输入框，应改用开关下方的常显说明）；把说明文案写成不可换行的固定高度；输入框或开关挤到卡片外；窄视口下按钮互相重叠或被卡片裁掉。

### 3.27 新手引导遮罩（Onboarding tour）

- **定义**：首次启动新用户完成欢迎页后展示的分步新手导览，以及新用户首次进入设置页时的设置导览：全屏压暗并把当前目标控件留在圆角聚光孔内，说明卡片按目标空间自动避让（右侧/左侧/下方/上方优先，空间不足时停靠可视区），卡片含步骤序号、关闭（跳过）、上一步/下一步/完成与进度步骤表；切换步骤时卡片按缓动曲线从上一位置平滑移到新位置，聚光孔在相邻目标间插值平移，内容短暂淡入。主引导 7 步跨开始页与服务器浏览器，设置导览 5 步依次介绍分类侧栏、独立搜索页的搜索框（按 Tab/下一步填入推荐关键词）、结果「定位」（点击后真实跳转到对应分类并高亮设置项）与定位完成收尾；完成或跳过分别写回 `qm_onboarding_done` / `qm_settings_onboarding_done`，已有用户保持 `-1` 不自动弹出，可从设置通用卡重看对应导览。
- **唯一实现**：纯布局与锚点 `qm_onboarding::ResolveMetrics` / `ContentWidth` / `BuildLayout`（`src/game/client/components/qmclient/onboarding_ui.h`）；导览表 `qm_onboarding::TOURS[{TOUR_MAIN, TOUR_SETTINGS}]`、页面锚点 `SAnchors` 与过渡状态 `SAnimState` / `InterpolateRect` / `BuildDimRects` / `BuildRoundedCutoutCornerTriangles` 同文件；尺寸集中在 `ui_token::onboarding`（`UiTokens.h`），切换平移复用 `ui_token::motion::PAGE_SLIDE`；状态机与渲染入口 `CMenus::StartQmOnboarding` / `UpdateQmOnboarding` / `SubmitQmOnboardingOverlay` / `RenderQmOnboardingOverlay`（`src/game/client/components/qmclient/menus_qmclient_onboarding.cpp`），走透明壳弹层 `m_TransparentShell` 阻断底层指针与滚动，卡片复用 `ui_widget::{IconButton, SecondaryButton, PrimaryButton}` 与 `DrawSettingsParagraph`，页面锚点由 `RenderStartMenuImpl` / `RenderServerbrowser` / `RenderServerbrowserStatusBox` / `RenderSettings` / `RenderSettingsGlobalSearchContent` 写入；设置页等底层列表在弹层阻断期间不消费键盘热键。
- **禁止的反面写法**：把引导内容写成公告弹窗里的 Markdown 静态页面；在 `RenderPopupFullscreen` 里用一屏文本替代聚光与锚点；在引导激活时仍让底层页面消费 Esc/Enter/方向键或连接服务器；把目标矩形、卡片宽高、间距硬编码在渲染函数里而不进纯布局与 `ui_token::onboarding`；无法定位目标时把卡片画到屏幕外；把升级前已有用户默认设为会自动弹出（应保持 `qm_onboarding_done` / `qm_settings_onboarding_done = -1`）。

## 四、后续更新维护协议

1. **新增或重构组件/Token 时必须同轮更新本文件。** 每次在 `src/game/client/QmUi/` 新增、重构或废弃通用组件、布局原语、行级模式或 `ui_token::` 命名空间，必须在同一次 Git 提交内按「标题（英文名） / 一句话定义 / 唯一实现 / 禁止的反面写法」四项格式增删改对应条目，缺一项视为未完成。
2. **条目格式不可裁剪。** 四项缺一不可；职责相近、易混淆的组件必须补横向对比表（时机 / 布局占位 / 交互与生命周期 / 唯一实现）。
3. **名称必须来自代码。** 条目里的类名、函数名、文件名、Token 名必须能在仓库内检索到；不得凭记忆写近似名。新增条目后至少执行一次 `grep` 校验唯一实现路径存在。
4. **既有定稿不得推翻。** §3.1 的七词与 `docs/规格/2026-11-11-设置页Token与一致性改动报告.md` 第 9 节同源；语义调整走「修订 + 记录」而不是重写。实现指针可以随代码迁移更新（例如 `DoSettingsInlineHint` 从「待补」变为已落地）。
5. **删除组件时同步删条目。** 同时检索 `src/game/client/` 与 `src/test/` 的调用点，删除只为该组件存在的测试与 helper。
6. **人工核对优先于自动检查。** 本文件没有自动校验脚本；提交前逐条对照代码，并在交付说明里写明本轮是否改动本文件。
7. **与原则文档分工。** 本文件定「叫什么、走哪个入口、禁止怎么写」；视觉分组与配置边界见 `docs/规格/2026-11-14-UI视觉分组与自定义边界.md`。两者冲突时以本文件的具体入口为准，原则层以分组文档为准。

## 五、与既有文档的关系

| 文档 | 关系 |
| --- | --- |
| `docs/规格/2026-11-11-设置页Token与一致性改动报告.md` §9 | §3.1~§3.4 的来源，术语与判定标准原样继承；实现指针按当前代码更新 |
| `docs/规格/2026-11-14-UI视觉分组与自定义边界.md` | 上游原则：配色按视觉层分组、组件内部角色色、拖拽池模式 |
| `docs/归档/2026-10-13-UI颜色token迁移总览.md` | Token 迁移账本与防回潮审计；本文件是它的规则入口 |
| `docs/归档/2026-10-10-共享UI布局与交互统一执行方案.md` | 布局与交互组件化方案；本文件补充「术语 ↔ 入口 ↔ 反面写法」三层结构 |
| `docs/规格/2026-10-21-弹窗与二级菜单交互规范.md` | 浮层交互细节；本文件 §3.15/§3.19 只定归口与对比 |
| `AGENTS.md` | 「按需读取」与「提交同步」两条引用本文件，作为 UI 改动的强制入口 |
