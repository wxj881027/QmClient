// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_UITOKENS_H
#define GAME_CLIENT_QMUI_UITOKENS_H

#include "QmAnimCurves.h"

#include <base/color.h>

#include <engine/textrender.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

// QmUi 设计令牌（design token）的唯一来源：颜色、间距、圆角、字号、动效时长都从这里取，
// 调用点只选令牌，不再写字面量数值。令牌一律不含缩放，调用点按响应式 UiScale 再乘一档，
// 与 menus_qmclient.cpp 既有的 LG_* 约定一致；令牌自带缩放会造成双份缩放。

namespace ui_token::color
{
	// ── 表面（surface）──
	// 半透明前景解析无法采样场景时使用的背板参考色，不改变实际表面绘制。
	inline constexpr ColorRGBA SURFACE_BACKDROP{0.10f, 0.10f, 0.10f, 1.0f};
	// 通用玻璃底板：菜单页与悬浮面板的默认底，不透明度已写在 alpha 里（0.70）。
	inline constexpr ColorRGBA SURFACE_GLASS{0.08f, 0.09f, 0.12f, 0.70f};
	// 抬升一层的底板：压在玻璃之上的卡片与弹层，比 SURFACE_GLASS 更实一档（0.82）。
	inline constexpr ColorRGBA SURFACE_ELEVATED{0.10f, 0.11f, 0.14f, 0.82f};
	// 全屏遮罩：模态弹窗背后的压暗层。只压暗，不参与表面明暗推导。
	inline constexpr ColorRGBA SURFACE_OVERLAY{0.0f, 0.0f, 0.0f, 0.40f};
	// 白色 5% 提亮，是下面 TINT_* 三族的基准档；改这一档等于同时改三族的起点。
	inline constexpr ColorRGBA SURFACE_HIGHLIGHT{1.0f, 1.0f, 1.0f, 0.05f};
	// SURFACE_HIGHLIGHT 的语义档：数值等于原来的 WithMultipliedAlpha 结果，换名不改观感。
	// 按三族分开命名，调一档只改一处，也不会顺手带走别族的手感。
	// 一、面板/玻璃上的表面反馈（底本身已有 0.70–0.82 不透明度）
	// 控件悬停底；选中底比它再亮一档，两者的差就是「鼠标在上面」与「已选中」的区别。
	inline constexpr ColorRGBA TINT_CONTROL_HOVER{1.0f, 1.0f, 1.0f, 0.030f}; // 5% ×0.6
	inline constexpr ColorRGBA TINT_CONTROL_SELECTED{1.0f, 1.0f, 1.0f, 0.050f}; // 5%
	// 分区（zone）的悬停/选中：比控件档略亮，用来标记「这一整块可点」。
	inline constexpr ColorRGBA TINT_ZONE_HOVER{1.0f, 1.0f, 1.0f, 0.035f}; // 5% ×0.7
	inline constexpr ColorRGBA TINT_ZONE_SELECTED{1.0f, 1.0f, 1.0f, 0.060f}; // 5% ×1.2
	// 列表行悬停底：整行是热区，比控件悬停亮一档才看得出「点到的是这行」。
	inline constexpr ColorRGBA TINT_ROW_HOVER{1.0f, 1.0f, 1.0f, 0.060f}; // 5% ×1.2
	// 绑定设置页那种整行可点的大行：悬停时比卡片内小行更亮。数值与
	// LIST_ITEM_SELECTED 相同但语义不同（这里是悬停，那边是选中），不要合并。
	inline constexpr ColorRGBA TINT_ROW_ACTIVE{1.0f, 1.0f, 1.0f, 0.140f}; // 5% ×2.8
	// 二、可辨识的立体部件（滚轮底座、倾斜板）
	// 立体部件的常态底色与活动态底色：活动态再亮 1.5 倍，读作被按下去/被点亮。
	inline constexpr ColorRGBA TINT_PART{1.0f, 1.0f, 1.0f, 0.060f}; // 5% ×1.2
	inline constexpr ColorRGBA TINT_PART_ACTIVE{1.0f, 1.0f, 1.0f, 0.090f}; // 5% ×1.8
	// 三、游戏内叠层（直接压在画面上，5% 在亮地图几乎不可见）
	// HUD 条形底、HUD 卡片底、以及 HUD 卡片的活动态（活动态最亮，压得住地图细节）。
	inline constexpr ColorRGBA TINT_HUD_BAR{1.0f, 1.0f, 1.0f, 0.100f}; // 5% ×2
	inline constexpr ColorRGBA TINT_HUD_CARD{1.0f, 1.0f, 1.0f, 0.050f}; // 5%
	inline constexpr ColorRGBA TINT_HUD_CARD_ACTIVE{1.0f, 1.0f, 1.0f, 0.200f}; // 5% ×4
	// 卡片内预览区（皮肤/地图/激光演示）的浅色底板，比 PREVIEW_BACKDROP 亮一档。
	inline constexpr ColorRGBA PREVIEW_SURFACE{1.0f, 1.0f, 1.0f, 0.10f};
	// 表面投影：贴在外壳下沿的一条压暗，配合 ui_token::elevation 的偏移量使用。
	inline constexpr ColorRGBA SURFACE_SHADOW{0.0f, 0.0f, 0.0f, 0.12f};
	// 默认描边：卡片、容器、弹层普遍使用的 1px 白边（8%）。
	inline constexpr ColorRGBA BORDER_SUBTLE{1.0f, 1.0f, 1.0f, 0.08f};
	// 键盘/输入焦点的强调色描边，是「焦点在哪」的唯一固定反馈，不随鼠标悬停变化。
	inline constexpr ColorRGBA BORDER_FOCUS{0.4f, 0.753f, 0.957f, 0.85f};
	// 列表控件（ListBox）的整行悬停/选中：直接压在菜单底图上，比卡片内的
	// TINT_ROW_* 更亮，才压得住背板。两者不要互相替换。
	inline constexpr ColorRGBA LIST_ITEM_SELECTED{1.0f, 1.0f, 1.0f, 0.14f};
	inline constexpr ColorRGBA LIST_ITEM_HOVER{1.0f, 1.0f, 1.0f, 0.08f};

	// ── 强调色（accent）──
	// 强调色族的兜底值；用户配置了 qm_ui_accent_color 时由 UiTheme 覆盖，这里只做默认。
	// 主强调色：选中滑块、焦点环、主按钮描边、滑条填充都取这一档。
	inline constexpr ColorRGBA ACCENT_PRIMARY{0.4f, 0.753f, 0.957f, 1.0f};
	// 悬停档：比主色更亮，用于悬停反馈。
	inline constexpr ColorRGBA ACCENT_PRIMARY_HOVER{0.55f, 0.82f, 0.98f, 1.0f};
	// 按下档：比主色更暗，按下时压一档，避免与悬停混淆。
	inline constexpr ColorRGBA ACCENT_PRIMARY_PRESS{0.30f, 0.65f, 0.88f, 1.0f};
	// 弱化档（18%）：用于选中底、标签底、强调色的面填充。
	inline constexpr ColorRGBA ACCENT_PRIMARY_DIM{0.4f, 0.753f, 0.957f, 0.18f};
	// 离散滑块的空槽保持中性灰，填充色由档位样式单独决定。
	inline constexpr ColorRGBA SLIDER_TRACK{0.27f, 0.27f, 0.27f, 1.0f};

	// ── 文本（text）──
	// 正文主色：标题、正文、可读内容一律用它；纯白，不随界面透明度变淡。
	inline constexpr ColorRGBA TEXT_PRIMARY{1.0f, 1.0f, 1.0f, 1.0f};
	// 次级正文（说明、单位、辅助信息）：比正文暗一档，读得出主次。
	inline constexpr ColorRGBA TEXT_SECONDARY{1.0f, 1.0f, 1.0f, 0.72f};
	// 提示文本：气泡正文、脚注一类最弱但仍需可读的文字。
	inline constexpr ColorRGBA TEXT_TIP{1.0f, 1.0f, 1.0f, 0.65f};
	// 禁用态文本：控件不可交互时压到 38%，仍要能读出内容。
	inline constexpr ColorRGBA TEXT_DISABLED{1.0f, 1.0f, 1.0f, 0.38f};
	// 压在强调色填充上的文字：深色，保证浅强调色底上的对比度。
	inline constexpr ColorRGBA TEXT_ON_ACCENT{0.06f, 0.08f, 0.11f, 1.0f};
	// 卡片副标题（作者、来源、次级说明）：压在标题下面一行，比标题暗一档才读得出
	// 主次。数值当前与 TEXT_SECONDARY 同档，但语义独立——「正文的次级」和「卡片
	// 标题下的副标题」是两件事，以后调副标题只改这里，不会连带弱化别处次级正文。
	inline constexpr ColorRGBA TEXT_SUBTITLE{1.0f, 1.0f, 1.0f, 0.72f};

	// ── 语义色（semantic）──
	// 成功：保存成功、翻译完成一类的正向结果。
	inline constexpr ColorRGBA SUCCESS{0.42f, 0.85f, 0.52f, 1.0f};
	// 警告：可用但需注意，例如长度超限、配置冲突。
	inline constexpr ColorRGBA WARNING{0.98f, 0.78f, 0.30f, 1.0f};
	// 搜索命中：暗表面用亮金、亮表面用深琥珀，保留「黄色高亮」的识别性，
	// 同时避免白底浅黄字对比度不足。
	inline constexpr ColorRGBA SEARCH_MATCH_ON_DARK{1.0f, 0.86f, 0.20f, 1.0f};
	inline constexpr ColorRGBA SEARCH_MATCH_ON_LIGHT{0.55f, 0.38f, 0.00f, 1.0f};
	// 危险：删除、断连、错误一类的负向结果，与删除按钮同一档红。
	inline constexpr ColorRGBA DANGER{0.95f, 0.41f, 0.38f, 1.0f};
	// 角色色：好友与收藏在各列表里反复出现，集中一处避免各页各写一份金色/粉色。
	// 收藏用的金色同时承担"已标记"的软警告语义，不再单独复制一个 WARNING_SOFT。
	// 收藏星与好友名的颜色；两者不随主题强调色变，玩家靠颜色认人。
	inline constexpr ColorRGBA FAVORITE{1.0f, 0.85f, 0.0f, 1.0f};
	inline constexpr ColorRGBA FRIEND{0.95f, 0.45f, 0.62f, 1.0f};
	// 观战者（SPEC）标签：复用服务器列表延迟色带中段（约 150ms）的黄色，
	// 让「非玩家」在玩家行里与延迟数字共用同一档可读黄色。
	inline constexpr ColorRGBA SPECTATOR{1.0f, 0.90f, 0.0f, 1.0f};
	// 列表分组标题的底色层，比普通行更弱，只用来区分组与组。
	inline constexpr ColorRGBA SURFACE_SUBHEADER{0.0f, 0.0f, 0.0f, 0.15f};

	// 中性极值：只表达颜色本身，不承载角色；角色语义（正文/强调/危险）一律
	// 引用上面的 TEXT_*/ACCENT_*/DANGER token。顶点乘法直通（设白让纹理原色
	// 通过）与纯色基准、透明复位都引用这里，禁止再写裸 ColorRGBA 字面量。
	// 白：让纹理原色直通；黑：纯色基准；透明：复位与「不填充」的唯一写法。
	inline constexpr ColorRGBA NEUTRAL_WHITE{1.0f, 1.0f, 1.0f, 1.0f};
	inline constexpr ColorRGBA NEUTRAL_BLACK{0.0f, 0.0f, 0.0f, 1.0f};
	inline constexpr ColorRGBA COLOR_TRANSPARENT{0.0f, 0.0f, 0.0f, 0.0f};
	// 手动文本模式的强制前景（ResolveUiTextColor 的模式 1/2），与自动对比推导无关。
	// 浅色底上的「黑字」采用 GitHub Light 深墨色，而不是压死黑。
	inline constexpr ColorRGBA TEXT_FORCED_LIGHT = NEUTRAL_WHITE;
	// 拖动磁吸辅助线：淡蓝白半透明，压在深色预览或游戏画面上都能读清，
	// 又不盖住被拖的内容（名牌自由布局与 HUD 编辑器共用同一档）。
	inline constexpr ColorRGBA DRAG_GUIDE{0.62f, 0.82f, 1.0f, 0.45f};
	// 自适应对比双色：浅表面用深前景、深表面用浅前景（胶囊导航等明暗推导）。
	// 成对修改，保持两者的对比关系；透明度由调用点 WithAlpha 决定。
	inline constexpr ColorRGBA ADAPTIVE_ON_LIGHT{0.122f, 0.137f, 0.157f, 1.0f};
	inline constexpr ColorRGBA ADAPTIVE_ON_DARK{0.97f, 0.98f, 1.0f, 1.0f};
	inline constexpr ColorRGBA TEXT_FORCED_DARK = ADAPTIVE_ON_LIGHT;

	// SURFACE_HIGHLIGHT 的暗色对偶：亮表面上的悬停/按压反馈（压暗而非提亮）。
	inline constexpr ColorRGBA SURFACE_HIGHLIGHT_DARK{0.0f, 0.0f, 0.0f, 0.06f};

	// 卡片内预览区（皮肤/地图/激光演示等）的暗化背板；跨卡片共享同一档，
	// 与文件内更深的演示背板（0.3/0.5 档）区分，视觉统一时在此收敛。
	inline constexpr ColorRGBA PREVIEW_BACKDROP{0.0f, 0.0f, 0.0f, 0.25f};

	// 容器与滚动条的默认外观。与既有 token 的近似值（BORDER_SUBTLE 0.08 等）
	// 是当前视觉现状，统一视觉时改这里一处生效，不在调用点写死。
	// 容器填充：列表容器、分区容器的主底色（深蓝灰 0.72）。
	inline constexpr ColorRGBA CONTAINER_FILL{0.17f, 0.18f, 0.22f, 0.72f};
	// 容器顶部提亮：贴在容器上沿的一层浅光，让容器看起来有厚度。
	inline constexpr ColorRGBA CONTAINER_HIGHLIGHT{1.0f, 1.0f, 1.0f, 0.06f};
	// 容器描边：与 BORDER_SUBTLE 同档但语义独立，容器统一改视觉时只动这里。
	inline constexpr ColorRGBA CONTAINER_BORDER{1.0f, 1.0f, 1.0f, 0.10f};
	// 滚动条细轨：压在内容之下、不占内容宽度的那条浅槽。
	inline constexpr ColorRGBA SCROLLBAR_TRACK{1.0f, 1.0f, 1.0f, 0.12f};
	// 滚动条滑块：可拖动的那一段，比轨道亮一档才看得出可抓取。
	inline constexpr ColorRGBA SCROLLBAR_THUMB{1.0f, 1.0f, 1.0f, 0.42f};

	// 用户配置的界面表面色 → 实际表面色的唯一换算：ColorScale 调明暗、AlphaScale 调不透明。
	// 调用点需要「同一份配置色的不同明暗档」时用它，不要各自乘系数。
	inline ColorRGBA UiColorSurface(ColorRGBA UiColor, float AlphaScale, float ColorScale)
	{
		return ColorRGBA(
			std::clamp(UiColor.r * ColorScale, 0.0f, 1.0f),
			std::clamp(UiColor.g * ColorScale, 0.0f, 1.0f),
			std::clamp(UiColor.b * ColorScale, 0.0f, 1.0f),
			std::clamp(UiColor.a * AlphaScale, 0.0f, 1.0f));
	}

	// 只缩放透明度、不改 RGB：用于「同一色调的弱化档」（悬停底、选中底）。
	inline ColorRGBA UiColorAccent(ColorRGBA UiColor, float AlphaScale)
	{
		return UiColor.WithAlpha(std::clamp(UiColor.a * AlphaScale, 0.0f, 1.0f));
	}

	// 在两个颜色之间做受控色相/明度偏转，保留基色透明度。toast 这类
	// 「界面底色 + 语义指引」的表面统一走这里，不在调用点写 lerp 系数。
	inline ColorRGBA UiColorMix(ColorRGBA Base, ColorRGBA Tint, float Amount)
	{
		const float T = std::clamp(Amount, 0.0f, 1.0f);
		return ColorRGBA(
			Base.r + (Tint.r - Base.r) * T,
			Base.g + (Tint.g - Base.g) * T,
			Base.b + (Tint.b - Base.b) * T,
			Base.a);
	}
} // namespace ui_token::color

// 回放剪辑栏与导出中心共用设置页行高、控件主题和间距。
namespace ui_token::replay
{
	inline constexpr float CUT_MARKER_WIDTH = 2.0f;
	inline constexpr float CLIP_FILL_ALPHA = 0.38f;
	inline constexpr float CLIP_SELECTED_ALPHA = 0.70f;
	inline constexpr float EXPORT_WIDTH = 620.0f;
	inline constexpr float EXPORT_HEIGHT = 448.0f;
} // namespace ui_token::replay

// 完成摘要卡（结算分享图）的角色色：数字渐变与差值好坏属于成绩语义，
// 不随界面主题变化，避免同一张成绩图换个主题就读成两种结果。
namespace ui_token::finish_summary
{
	// 大字数字的深色描边；压在浅色渐变上仍然可读。
	inline constexpr ColorRGBA TEXT_OUTLINE{0.02f, 0.025f, 0.04f, 0.85f};
	// 数字渐变的浅色两端，与强调色插值出卡片主视觉。
	inline constexpr ColorRGBA GRADIENT_START{0.68f, 0.84f, 1.0f, 1.0f};
	inline constexpr ColorRGBA GRADIENT_END{0.94f, 0.98f, 1.0f, 1.0f};
	inline constexpr ColorRGBA NUMBER_ACCENT_DEEP{0.44f, 0.66f, 0.95f, 1.0f};
	// 差值好坏：改进用薄荷绿，退步用珊瑚红；与 SUCCESS/DANGER 区分，
	// 这一档需要压在金色徽章上仍保持柔和。
	inline constexpr ColorRGBA DIFFERENCE_IMPROVED{0.55f, 0.96f, 0.73f, 1.0f};
	inline constexpr ColorRGBA DIFFERENCE_REGRESSED{1.0f, 0.66f, 0.60f, 1.0f};
	// 收益徽章内的深色文字渐变两端。
	inline constexpr ColorRGBA GAIN_TEXT_DEEP{0.30f, 0.19f, 0.03f, 1.0f};
	inline constexpr ColorRGBA GAIN_TEXT_SOFT{0.18f, 0.15f, 0.06f, 1.0f};
	// 本服最高纪录金色横幅（Congratulations!）的三段渐变色。
	inline constexpr ColorRGBA SERVER_BEST_BANNER_START{1.0f, 0.96f, 0.77f, 1.0f};
	inline constexpr ColorRGBA SERVER_BEST_BANNER_MID{1.0f, 0.82f, 0.28f, 1.0f};
	inline constexpr ColorRGBA SERVER_BEST_BANNER_END{1.0f, 0.68f, 0.15f, 1.0f};
} // namespace ui_token::finish_summary

// 对应 developer_badge.svg 的设计坐标和分层配色，距离场和几何字形使用同一组颜色。
namespace ui_token::developer_badge
{
	inline constexpr float WIDTH = 65.0f;
	inline constexpr float HEIGHT = 24.0f;
	inline constexpr float NAMEPLATE_SCALE = 0.84f;
	inline constexpr float CHAT_GAP_EM = 0.22f;
	inline constexpr ColorRGBA BACKGROUND{0xFFF8EB};
	inline constexpr ColorRGBA BORDER{0xC8BDB9};
	inline constexpr ColorRGBA ICON{0x57415A};
	inline constexpr ColorRGBA WORDMARK{0x392D3F};
	inline constexpr double PERIOD = 6.0;
	inline constexpr double HOP_SECONDS = 0.65;
	inline constexpr float HOP_HEIGHT = 1.0f;
}

// 语音 HUD 的设备、音量与布局共用这组角色，底色沿用灵动岛。
namespace ui_token::voice_hud
{
	inline constexpr float SCREEN_HEIGHT = 300.0f;
	inline constexpr float LEFT = 6.0f;
	inline constexpr float TOP = 74.0f;
	inline constexpr float WIDTH = 78.0f;
	inline constexpr float HEIGHT = 12.0f;
	inline constexpr float GAP = 1.5f;
	inline constexpr float PADDING = 3.0f;
	inline constexpr float ICON = 9.0f;
	inline constexpr float NAME_SIZE = 5.6f;
	inline constexpr float BAR_WIDTH = 1.1f;
	inline constexpr float BAR_STEP = 1.85f;
	inline constexpr float BAR_HEIGHT = 7.0f;
	inline constexpr float IDLE_ALPHA = 0.32f;
	inline constexpr float READY_ALPHA = 0.82f;
	inline constexpr float REDUCED_RANGE = 0.55f;
	inline constexpr ColorRGBA TRANSMIT{0.35f, 0.96f, 0.77f, 1.0f};
	inline constexpr ColorRGBA RECEIVE{0.45f, 0.82f, 1.0f, 1.0f};
	inline constexpr ColorRGBA MUTED{1.0f, 0.51f, 0.53f, 1.0f};
	inline constexpr int MAX_ROWS = (int)((SCREEN_HEIGHT - TOP - LEFT + GAP) / (HEIGHT + GAP));

	struct SLayout
	{
		float m_Scale;
		CUIRect m_Panel;
	};

	inline SLayout Layout(float ScreenWidth, int Rows)
	{
		const float Scale = std::clamp(ScreenWidth / (WIDTH + LEFT * 2.0f), 0.0f, 1.0f);
		const int Count = std::clamp(Rows, 0, MAX_ROWS);
		return {Scale, {LEFT * Scale, TOP, WIDTH * Scale, (Count * HEIGHT + std::max(0, Count - 1) * GAP) * Scale}};
	}
}

// 灵动岛内部角色色与尺寸，跟随各自组件使用。
namespace ui_token::island_progress
{
	inline constexpr ColorRGBA STAGE_START{0.35f, 0.78f, 1.00f, 1.0f};
	inline constexpr ColorRGBA STAGE_EARLY{0.25f, 0.89f, 0.76f, 1.0f};
	inline constexpr ColorRGBA STAGE_MID{0.30f, 0.90f, 0.48f, 1.0f};
	inline constexpr ColorRGBA STAGE_LATE{1.00f, 0.76f, 0.24f, 1.0f};
	inline constexpr ColorRGBA STAGE_FINISH{1.00f, 0.88f, 0.44f, 1.0f};
}

namespace ui_token::island_logo
{
	inline constexpr float ICON_SIZE = 9.0f;
	inline constexpr float LABEL_GAP = 1.5f;
	inline constexpr float MAX_WIDTH = 52.0f;
	inline constexpr double BREATH_SECONDS = 3.8;
	inline constexpr float BREATH_SCALE = 0.035f;
	inline constexpr float OPACITY = 0.84f;
	inline constexpr float BREATH_OPACITY = 0.08f;
}

namespace ui_token::island_glow
{
	inline constexpr double TURN_SECONDS = 1.8;
	inline constexpr double IDLE_TURN_SECONDS = 6.0;
	inline constexpr double MESSAGE_SECONDS = 0.95;
	inline constexpr double FADE_IN_SECONDS = 0.12;
	inline constexpr double FADE_OUT_SECONDS = 0.52;
	inline constexpr float RIM_PIXELS = 1.35f;
	inline constexpr float HALO_PIXELS = 6.0f;
	inline constexpr float IDLE_ALPHA = 0.36f;
	inline constexpr float TRACK_ALPHA = 0.82f;
	inline constexpr float MESSAGE_ALPHA = 0.66f;
	inline constexpr float FINISH_ALPHA = 1.0f;
	inline constexpr ColorRGBA COLORS[] = {
		{0.05f, 0.60f, 1.00f, 1.0f},
		{0.79f, 0.35f, 0.87f, 1.0f},
		{1.00f, 0.22f, 0.36f, 1.0f},
		{1.00f, 0.60f, 0.07f, 1.0f},
	};
}

namespace ui_token::lyrics_island
{
	inline constexpr float PAUSE_AUTO_HIDE_SECONDS = 10.0f;
	inline constexpr float HIDDEN_SCALE = 0.86f;
	inline constexpr float SLIDE_HEIGHT_RATIO = 0.55f;
}

namespace ui_token::island_idle
{
	inline constexpr float IDLE_THRESHOLD_SECONDS = 45.0f;
	inline constexpr float DRIP_RADIUS_RATIO = 0.18f;
	inline constexpr float DRIP_TRAVEL_RATIO = 1.6f;
	inline constexpr ColorRGBA BUBBLE{0.50f, 0.58f, 0.80f, 0.64f};
	inline constexpr ColorRGBA SLEEP_INK{0.91f, 0.93f, 1.0f};
}

// 灵动岛换位最后 10 秒切片滚筒角色色：请求方冷粉白、目标方暖沙金与金属高光/回退钢色，
// 压在深色灵动岛表面上区分双方身份，不随界面主题变色。
namespace ui_token::island_swap
{
	inline constexpr ColorRGBA REQUESTER_NAME{1.0f, 0.925f, 0.953f, 0.95f};
	inline constexpr ColorRGBA TARGET_NAME{1.0f, 0.965f, 0.910f, 0.95f};
	inline constexpr ColorRGBA DOCK_PULSE_RING{0.957f, 0.973f, 1.0f, 0.55f};
	inline constexpr ColorRGBA FALLBACK_CHAIN_INK{0.051f, 0.063f, 0.086f, 1.0f};
	inline constexpr ColorRGBA FALLBACK_CHAIN_STEEL{0.68f, 0.72f, 0.78f, 1.0f};
	inline constexpr ColorRGBA FALLBACK_CHAIN_HIGHLIGHT{0.90f, 0.93f, 0.97f, 1.0f};
	inline constexpr ColorRGBA FALLBACK_HOLE_BG{0.043f, 0.055f, 0.078f, 1.0f};
} // namespace ui_token::island_swap

// 灵动岛融合投票面板角色色与几何度量（未缩放设计单位，调用点乘 QmHudMediaIslandDesignScale）。
namespace ui_token::island_vote
{
	inline constexpr float EXPANDED_HEIGHT = 26.5f;
	inline constexpr float COMPACT_HEIGHT = 9.2f;
	inline constexpr float EXPANDED_WIDTH = 138.0f;
	inline constexpr float COMPACT_WIDTH = 116.0f;
	inline constexpr float EXPANDED_RADIUS = 10.8f;
	inline constexpr float PAD_X = 6.5f;
	inline constexpr float TITLE_FONT = 5.0f;
	inline constexpr float SUB_FONT = 4.0f;
	inline constexpr float COMPACT_FONT = 4.5f;
	inline constexpr float BAR_HEIGHT = 3.2f;
	inline constexpr float COMPACT_BAR_HEIGHT = 2.1f;

	inline constexpr ColorRGBA DIVIDER{1.0f, 1.0f, 1.0f, 0.09f};
	inline constexpr ColorRGBA REASON_PILL_BG{1.0f, 1.0f, 1.0f, 0.08f};
	inline constexpr ColorRGBA REASON_TEXT{0.84f, 0.88f, 0.96f, 0.84f};
	inline constexpr ColorRGBA TIMER_PILL_BG{1.0f, 1.0f, 1.0f, 0.09f};
	inline constexpr ColorRGBA TIMER_PILL_URGENT_BG{0.96f, 0.34f, 0.34f, 0.24f};
	inline constexpr ColorRGBA TIMER_TEXT{0.92f, 0.95f, 1.0f, 0.92f};
	inline constexpr ColorRGBA TIMER_TEXT_URGENT{1.0f, 0.56f, 0.54f, 0.98f};
	inline constexpr ColorRGBA TRACK_BG{1.0f, 1.0f, 1.0f, 0.12f};
	inline constexpr ColorRGBA THRESHOLD_TICK{1.0f, 1.0f, 1.0f, 0.42f};
	inline constexpr ColorRGBA YES_PILL_BG{0.22f, 0.78f, 0.44f, 0.16f};
	inline constexpr ColorRGBA YES_PILL_BORDER{0.32f, 0.88f, 0.54f, 0.34f};
	inline constexpr ColorRGBA NO_PILL_BG{0.95f, 0.35f, 0.34f, 0.15f};
	inline constexpr ColorRGBA NO_PILL_BORDER{0.98f, 0.44f, 0.42f, 0.32f};
	inline constexpr ColorRGBA HINT_TEXT{0.78f, 0.83f, 0.92f, 0.76f};
	inline constexpr ColorRGBA COMPACT_TALLY_TEXT{0.85f, 0.89f, 0.96f, 0.84f};
	inline constexpr ColorRGBA TEXT_OUTLINE{0.0f, 0.0f, 0.0f, 0.42f};
} // namespace ui_token::island_vote

// 地图预览面板：预览框背板与未缓存占位图标始终压在固定深色底上，
// 不跟随界面主题（地图本身才是主体，背板只负责让地图边缘可读）。
namespace ui_token::map_preview
{
	inline constexpr ColorRGBA BACKDROP{0.055f, 0.065f, 0.085f, 1.0f};
	inline constexpr ColorRGBA PLACEHOLDER_ICON{0.55f, 0.58f, 0.62f, 1.0f};
	// 预览框右上角工具按钮：不占布局，只在悬浮/启用时提供轻量反馈。
	inline constexpr float TOOL_BUTTON_SIZE = 18.0f;
	inline constexpr float TOOL_BUTTON_ICON_SIZE = 10.0f;
	// 与 spacing::SM 同值；本命名空间位于 spacing 定义之前，不能直接引用。
	inline constexpr float TOOL_BUTTON_MARGIN = 8.0f;
	// 左下角操作提示压在地图上：低透明度底 + 地图模糊，避免整块挡图。
	inline constexpr float HINT_SURFACE_ALPHA = 0.42f;
	// 滚轮缩放的目标值按指数趋近，单格滚轮不再一帧跳 1.25 倍。
	inline constexpr float ZOOM_SMOOTH_SECONDS = 0.07f;
} // namespace ui_token::map_preview

// Tee 落水预览：背板内用实体层 tile 拼出底部地板墙与上方 freeze 区域。
// 比例都以预览框自身尺寸为基准，不在调用点写死像素。
namespace ui_token::tee_preview
{
	inline constexpr float HEIGHT_ROWS = 9.0f;
	// 与游戏内实体层一致的 32 单位 tile；按界面缩放只做整数倍。
	inline constexpr float TILE_SIZE = 32.0f;
	// 三层实体地板：Tee 站在墙顶，向下发射的冻结星星也有足够空间显示。
	inline constexpr int FLOOR_ROWS = 3;
	inline constexpr float TEE_HEIGHT_TILES = 2.0f;
} // namespace ui_token::tee_preview

namespace ui_token::tag
{
	inline constexpr int MONET_HUE_COUNT = 12;
	inline constexpr int MONET_VARIANTS_PER_HUE = 4;
	inline constexpr ColorRGBA MONET_PALETTE[] = {
		// 罂粟红
		ColorRGBA(0.630f, 0.449f, 0.421f, 1.0f),
		ColorRGBA(0.695f, 0.423f, 0.382f, 1.0f),
		ColorRGBA(0.542f, 0.372f, 0.346f, 1.0f),
		ColorRGBA(0.614f, 0.344f, 0.302f, 1.0f),
		// 赭橙
		ColorRGBA(0.577f, 0.486f, 0.369f, 1.0f),
		ColorRGBA(0.615f, 0.480f, 0.303f, 1.0f),
		ColorRGBA(0.484f, 0.409f, 0.310f, 1.0f),
		ColorRGBA(0.517f, 0.403f, 0.254f, 1.0f),
		// 麦黄
		ColorRGBA(0.529f, 0.517f, 0.338f, 1.0f),
		ColorRGBA(0.542f, 0.524f, 0.267f, 1.0f),
		ColorRGBA(0.445f, 0.434f, 0.284f, 1.0f),
		ColorRGBA(0.455f, 0.440f, 0.224f, 1.0f),
		// 橄榄
		ColorRGBA(0.467f, 0.546f, 0.349f, 1.0f),
		ColorRGBA(0.452f, 0.567f, 0.279f, 1.0f),
		ColorRGBA(0.392f, 0.459f, 0.293f, 1.0f),
		ColorRGBA(0.380f, 0.476f, 0.235f, 1.0f),
		// 苔绿
		ColorRGBA(0.381f, 0.585f, 0.374f, 1.0f),
		ColorRGBA(0.320f, 0.629f, 0.310f, 1.0f),
		ColorRGBA(0.320f, 0.491f, 0.314f, 1.0f),
		ColorRGBA(0.269f, 0.528f, 0.260f, 1.0f),
		// 灰绿
		ColorRGBA(0.367f, 0.574f, 0.470f, 1.0f),
		ColorRGBA(0.301f, 0.610f, 0.455f, 1.0f),
		ColorRGBA(0.308f, 0.482f, 0.395f, 1.0f),
		ColorRGBA(0.252f, 0.513f, 0.383f, 1.0f),
		// 雾青
		ColorRGBA(0.358f, 0.560f, 0.560f, 1.0f),
		ColorRGBA(0.290f, 0.589f, 0.589f, 1.0f),
		ColorRGBA(0.301f, 0.471f, 0.471f, 1.0f),
		ColorRGBA(0.244f, 0.495f, 0.495f, 1.0f),
		// 湖蓝
		ColorRGBA(0.394f, 0.532f, 0.612f, 1.0f),
		ColorRGBA(0.336f, 0.550f, 0.673f, 1.0f),
		ColorRGBA(0.330f, 0.447f, 0.516f, 1.0f),
		ColorRGBA(0.280f, 0.463f, 0.568f, 1.0f),
		// 群青
		ColorRGBA(0.442f, 0.502f, 0.643f, 1.0f),
		ColorRGBA(0.414f, 0.503f, 0.711f, 1.0f),
		ColorRGBA(0.361f, 0.422f, 0.565f, 1.0f),
		ColorRGBA(0.323f, 0.423f, 0.657f, 1.0f),
		// 紫罗兰
		ColorRGBA(0.505f, 0.467f, 0.659f, 1.0f),
		ColorRGBA(0.507f, 0.452f, 0.730f, 1.0f),
		ColorRGBA(0.426f, 0.382f, 0.598f, 1.0f),
		ColorRGBA(0.428f, 0.364f, 0.687f, 1.0f),
		// 丁香紫
		ColorRGBA(0.562f, 0.441f, 0.642f, 1.0f),
		ColorRGBA(0.591f, 0.413f, 0.711f, 1.0f),
		ColorRGBA(0.482f, 0.360f, 0.564f, 1.0f),
		ColorRGBA(0.522f, 0.323f, 0.655f, 1.0f),
		// 玫瑰粉
		ColorRGBA(0.628f, 0.418f, 0.586f, 1.0f),
		ColorRGBA(0.693f, 0.377f, 0.630f, 1.0f),
		ColorRGBA(0.538f, 0.344f, 0.500f, 1.0f),
		ColorRGBA(0.608f, 0.300f, 0.546f, 1.0f),
	};
	inline constexpr int MONET_PALETTE_SIZE = (int)(sizeof(MONET_PALETTE) / sizeof(MONET_PALETTE[0]));
}

namespace ui_token::world_lyrics
{
	inline constexpr ColorRGBA GLOW{0.40f, 0.75f, 1.0f, 0.38f};
	inline constexpr ColorRGBA TEXT{0.94f, 0.98f, 1.0f, 1.0f};
	inline constexpr ColorRGBA TRANSLATION{0.85f, 0.90f, 0.95f, 0.72f};
	inline constexpr ColorRGBA SHADOW{0.04f, 0.06f, 0.10f, 0.88f};
	struct SPalette
	{
		ColorRGBA m_Glow = GLOW;
		ColorRGBA m_Top = TEXT;
		ColorRGBA m_Bottom = TEXT;
		bool operator==(const SPalette &) const = default;
	};

	// 顺序对应设置项取值，正文由顶部亮色向底部饱和色渐变。
	inline constexpr SPalette PALETTES[] = {
		{},
		{{1.0f, 0.43f, 0.14f, GLOW.a}, {1.0f, 0.94f, 0.65f}, {1.0f, 0.52f, 0.20f}},
		{{0.99f, 0.31f, 0.54f, GLOW.a}, {1.0f, 0.89f, 0.94f}, {1.0f, 0.48f, 0.67f}},
		{{0.16f, 0.87f, 0.62f, GLOW.a}, {0.79f, 1.0f, 0.91f}, {0.23f, 0.87f, 0.70f}},
		{{0.58f, 0.38f, 1.0f, GLOW.a}, {0.94f, 0.87f, 1.0f}, {0.64f, 0.53f, 1.0f}},
	};
	inline constexpr float GLOW_GRADIENT_MIX = 0.45f;
	inline constexpr double COLOR_SECONDS = 0.60;
	inline constexpr float PREVIEW_ALPHA = 0.32f;
	inline constexpr float FEATHER_CHARACTERS = 1.6f;
	inline constexpr float WORD_LIFT = 1.8f;
	inline constexpr float SWEEP_WIDTH = 13.0f;
	inline constexpr float SWEEP_SLANT = 0.24f;
	inline constexpr float SWEEP_ALPHA = 0.36f;
	inline constexpr float REVEAL_SWEEP_ALPHA = 0.12f;
	inline constexpr float GLOW_OFFSET = 1.5f;
	inline constexpr float TRANSLATION_GLOW = 0.55f;
	inline constexpr float LINE_WIDTH = 420.0f;
	inline constexpr float MAIN_SIZE = 22.0f;
	inline constexpr float TRANSLATION_SIZE = 16.0f;
	inline constexpr float ROW_GAP = 6.0f;
	inline constexpr float STACK_GAP = 9.0f;
	inline constexpr float STAGGER = 8.0f;
	inline constexpr float CULL_PADDING = 16.0f;
	inline constexpr double ENTER_SECONDS = 0.32;
	inline constexpr double FADE_SECONDS = 1.2;
	inline constexpr float ENTER_LIFT = 12.0f;
	inline constexpr float EXIT_LIFT = 32.0f;
	inline constexpr float EXIT_DRIFT = 13.0f;
	inline constexpr float WIND_X = 2.8f;
	inline constexpr float WIND_Y = 3.4f;
	inline constexpr float WIND_SECONDARY = 0.32f;
	inline constexpr float WIND_SLOW = 1.35f;
	inline constexpr float WIND_FAST = 2.75f;
	inline constexpr float FOLLOW_RESPONSE = 0.85f;
	inline constexpr float STACK_RESPONSE = 0.38f;
	inline constexpr float SPRING_DAMPING = 1.0f;
	inline constexpr double TITLE_SECONDS = 3.0;
	inline constexpr double TITLE_FADE_SECONDS = 0.75;
	inline constexpr float TITLE_ALPHA = 0.62f;
	inline constexpr float TITLE_SIZE = 12.0f;
	inline constexpr float TITLE_GAP = 5.0f;
	// 设置页预览区左上角的歌曲名：比世界内题头小一档。
	inline constexpr float PREVIEW_TITLE_SIZE = 9.0f;
	inline constexpr float PREVIEW_TITLE_PADDING = 10.0f;
	inline constexpr float RULE_THICKNESS = 0.8f;
	inline constexpr float RULE_WIDTH = 0.68f;
	inline constexpr float RULE_ALPHA = 0.22f;
	inline constexpr float RULE_PREVIEW_ALPHA = 0.25f;
	inline constexpr size_t PARTICLE_COUNT = 16;
	inline constexpr double PARTICLE_INTERVAL = 0.12;
	inline constexpr double PARTICLE_LIFE = 0.65;
	inline constexpr float PARTICLE_SIZE = 2.6f;
	inline constexpr float PARTICLE_ALPHA = 0.20f;
	inline constexpr float PARTICLE_SPEED = 13.0f;
	inline constexpr float PARTICLE_WIND = 8.0f;
}

// 世界标签与坐标旁 Go! 共用的内部角色色。玩家只调整世界标签的整体不透明度。
namespace ui_token::speedup_hint
{
	inline constexpr ColorRGBA PASS = color::SUCCESS;
	inline constexpr ColorRGBA MARGINAL = color::WARNING;
	inline constexpr ColorRGBA FAIL = color::DANGER;
	inline constexpr ColorRGBA NEUTRAL{0.88f, 0.92f, 0.96f, 1.0f};
	inline constexpr ColorRGBA IMPOSSIBLE{0.68f, 0.70f, 0.74f, 1.0f};
	inline constexpr float LABEL_SIZE = 12.0f;
	inline constexpr float LABEL_GAP = 3.0f;
	inline constexpr float MIN_TILE_PIXELS = 20.0f;
	inline constexpr float GO_GAP = 0.35f; // 按坐标字号计算行内间距。
}

// 离散滑块档位色板与满档渐变：UiDiscreteSliderLogic.cpp
// 共享的唯一来源，禁止在调用文件复制。
namespace ui_token::discrete_slider
{
	// 四档色板，索引随档位升高：低档冷蓝 → 蓝紫 → 粉紫 → 高档亮粉。
	// 档位值就是数组下标，调用点直接取，不再按百分比插值。
	inline constexpr ColorRGBA TIER_COLORS[] = {
		ColorRGBA{0.48f, 0.67f, 0.91f, 1.0f}, // 第 1 档：冷蓝
		ColorRGBA{0.65f, 0.54f, 0.91f, 1.0f}, // 第 2 档：蓝紫
		ColorRGBA{0.84f, 0.48f, 0.78f, 1.0f}, // 第 3 档：粉紫
		ColorRGBA{0.92f, 0.45f, 0.69f, 1.0f}, // 第 4 档：亮粉
	};
	// 满档渐变的三段锚点：起点紫、中点亮紫、终点灰紫；三者顺序即渐变方向。
	inline constexpr ColorRGBA GRADIENT_START{0.51f, 0.16f, 0.52f, 1.0f};
	// 中点亮紫：满档时穿过这里，视觉上最亮的一段。
	inline constexpr ColorRGBA GRADIENT_MIDDLE{0.77f, 0.53f, 0.97f, 1.0f};
	// 终点灰紫：比中点亮紫收一档，避免满档边缘过曝。
	inline constexpr ColorRGBA GRADIENT_END{0.57f, 0.32f, 0.79f, 1.0f};
} // namespace ui_token::discrete_slider

// 图标按钮反馈统一强度；透明背景也保留可见的边界提示。
namespace ui_token::feedback
{
	// 悬停时压在按钮上的白色透明度。
	inline constexpr float ICON_HOVER_ALPHA = 0.16f;
	// 按下时再压深一档，与悬停区分得开。
	inline constexpr float ICON_PRESS_ALPHA = 0.30f;
	// 活动态描边的透明度（ACTIVE_BORDER 直接引用这里）。
	inline constexpr float ICON_BORDER_ALPHA = 0.70f;
	// 活动态描边宽度：固定 1 像素，不随 UiScale 变粗，否则悬停时会「胖一圈」。
	inline constexpr float ICON_BORDER_WIDTH = 1.0f;
	// 悬浮反馈描边：任何控件（按钮、开关、列表卡）在鼠标悬停时勾出的那一圈。
	// 颜色固定白，只表达「这里有反馈」，不参与强调色语义（强调色偏红时，若描边
	// 跟随强调色，每个按钮的悬停都会被读成错误态）；也不按底色自动取黑白——
	// 自动对比色会让同一个开关「关着白边、打开黑边」，与按钮的悬停白边割裂。
	inline constexpr ColorRGBA HOVER_BORDER{1.0f, 1.0f, 1.0f, ICON_BORDER_ALPHA};
	// 按下 / 选中沿用同一份白描边：三态是同一个「活动」语义，不另配颜色。
	inline constexpr ColorRGBA ACTIVE_BORDER = HOVER_BORDER;
	// 滚动条滑块悬浮时向四周扩张的距离：公共滑块绘制入口（ui_widget::DrawScrollbarHandle）
	// 的几何反馈档，悬浮比静止大一档。
	inline constexpr float HANDLE_HOVER_GROW = 1.0f;
	// 滚动条滑块按下/拖动时再扩张一档：与悬浮拉开差距，按下有「抓得更实」的观感。
	// 宿主（聊天滚动条）按这一档在轨道两端预留余量，放大后的滑块不会顶出轨道。
	inline constexpr float HANDLE_PRESS_GROW = 2.0f;
}

// 输入框聚焦光晕：从外壳边缘向外铺开的衰减光带，与输入框模式无关——
// 文本、搜索、多行三种模式共用这一份令牌，哪个框亮只由焦点决定。
// 宽度跟着控件高度走并夹在上下限内——同一个令牌在 20 高的服务器筛选框和 32 高的
// 设置页搜索卡上都不会顶着一团比例失调的光。内外两层的分工：内层窄而亮、
// 贴着外壳收口；外层宽而淡，负责氤氲。只叠一层会看到「硬边」，只叠外层又不够亮。
// 强度刻意压得很低：参考设计里真正抓住眼睛的是那条强调色描边，光晕只是描边外面
// 的一圈淡光；光晕抢戏就会变成霓虹灯，浅色表面上尤其明显（见 LIGHT_SURFACE_DIM）。
namespace ui_token::glow
{
	// 光晕宽度相对外壳高度的比例：外壳越高，光带越宽。
	inline constexpr float INPUT_FOCUS_SPREAD_RATIO = 0.20f;
	// 宽度下限：再小的输入框也要留得住一圈可见的光。
	inline constexpr float INPUT_FOCUS_SPREAD_MIN = 2.5f;
	// 宽度上限：高输入框不让光带继续涨，否则会盖住相邻控件。
	inline constexpr float INPUT_FOCUS_SPREAD_MAX = 5.0f;
	// 内层宽度相对外层的比例；两层共用同一个衰减带宽基准，叠起来才是连续的晕。
	inline constexpr float INPUT_FOCUS_INNER_RATIO = 0.50f;
	// 衰减指数：越小越像一片氤氲，越大越贴着边缘收成一道细光。
	inline constexpr float INPUT_FOCUS_OUTER_FALLOFF = 3.2f;
	inline constexpr float INPUT_FOCUS_INNER_FALLOFF = 1.6f;
	// 强度取「聚焦进度 × 令牌」：聚焦淡入时整团光跟着亮起，不额外开一条动画轨道。
	// 这组值已经是「看得出有光、但不会盖过描边」的档位；再往上加会先亮成霓虹，
	// 再往外扩成一圈雾。要更明显请先调描边，不要只加倍光晕。
	inline constexpr float INPUT_FOCUS_OUTER_ALPHA = 0.12f;
	inline constexpr float INPUT_FOCUS_INNER_ALPHA = 0.22f;
	// 表面亮度对光晕的压暗比例：同一份 alpha 压在白卡上比压在深色卡上亮一档，
	// 最亮表面压到 55%。深色主题几乎不受影响。
	inline constexpr float LIGHT_SURFACE_DIM = 0.45f;
	// 焦点安全裁剪要为光晕放行的最大距离：卡片内容区裁剪按它外扩，
	// 否则光晕会在卡片内被切成一条直边；外扩后仍与卡片矩形取交集，永远不出卡。
	inline constexpr float FOCUS_CLIP_ALLOWANCE = INPUT_FOCUS_SPREAD_MAX;

	// 光晕宽度：按外壳高度取比例后夹取，调用点不再自己算像素。
	constexpr float InputFocusSpread(const float ShellHeight)
	{
		return std::clamp(std::max(0.0f, ShellHeight) * INPUT_FOCUS_SPREAD_RATIO, INPUT_FOCUS_SPREAD_MIN, INPUT_FOCUS_SPREAD_MAX);
	}
} // namespace ui_token::glow

// 间距标尺：只放「与字号无关」的绝对间距档，供下面各命名空间派生。
// 需要跟字号走的间距请用 ui_token::control / ui_token::settings 的派生函数，
// 不要在这里新增绝对像素，也不要复制这几个数字。
namespace ui_token::spacing
{
	inline constexpr float XS = 4.0f; // 最小缝：图标与文字、行内元素之间
	inline constexpr float SM = 8.0f; // 常规间距：控件之间、行内左右留白
	inline constexpr float MD = 12.0f; // 分区内的中等间距
	inline constexpr float LG = 16.0f; // 分区之间、卡片内边距
	inline constexpr float XL = 24.0f; // 页面级留白、卡片之间
} // namespace ui_token::spacing

// 弹层条目（下拉框/选择弹窗）的排版事实：行背景占满整行，文字固定退还一段内边距，
// 否则文字会贴着胶囊圆角。随字号缩放，窄窗口不跟着一起挤。
namespace ui_token::dropdown
{
	// 条目文字横向内退的下限，防止小字号时内退小到贴住圆角。
	inline constexpr float ENTRY_INSET_X_MIN = spacing::SM;
	// 横向内退相对字号的比例（0.75 字号）；与下限取大者。
	inline constexpr float ENTRY_INSET_X_FONT_RATIO = 0.75f;

	// 只按字号算内退：字号未知行高时用它（例如弹层尚未排版）。
	inline float EntryInsetX(const float FontSize)
	{
		return std::max(ENTRY_INSET_X_MIN, FontSize * ENTRY_INSET_X_FONT_RATIO);
	}

	// 行高已知时按行高**夹取**：文字内退不该超过胶囊端帽半径（行高一半）。
	// 注意方向：这是上限，不是「行高越大内退越多」——早先这里写成 max(..., spacing::LG)，
	// 等于一路加到 16，再叠上轴向用错（见 EntryLabelRect），条目文字反而一直贴着胶囊左缘。
	inline float EntryInsetX(const float FontSize, const float RowHeight)
	{
		return std::min(EntryInsetX(FontSize), std::max(0.0f, RowHeight) * 0.5f);
	}

	// 条目文字矩形：行背景占满整行，文字只在**左右**方向退开。
	// CUIRect 的轴向名字反直觉，踩过一次：HMargin(Cut) == Margin(vec2(0, Cut)) 改的是 y/h
	// （上下），VMargin(Cut) == Margin(vec2(Cut, 0)) 才是左右。弹层条目曾写成 HMargin，
	// 于是横向零内退（文字贴着胶囊左缘）、纵向还被压掉两段行高。
	// 这里把轴向与档位一次算清，调用点（弹层条目、「发送给」弹层、二级面板提示条）共用。
	// InsetXOverride 用于调用点已有更准确的内退值（例如行内已排过图标）时覆盖默认值。
	inline CUIRect EntryLabelRect(const CUIRect &Row, const float Padding, const float FontSize, const float InsetXOverride = 0.0f)
	{
		const float InsetX = InsetXOverride > 0.0f ? InsetXOverride : EntryInsetX(FontSize, Row.h);
		CUIRect Label = Row;
		Label.Margin(Padding, &Label);
		Label.VMargin(InsetX, &Label);
		return Label;
	}
} // namespace ui_token::dropdown

// 控件的内部排版事实：文字、图标、内边距三者只有一个真值来源。
// 约定：**图标字形 em = 控件文字字号**，图标盒子由 ICON_INK_RATIO 反推，
// 与 qm_icon.h 的 QmIconFontSize（盒 × 0.8）严格互逆，所以「盒子 → 字形」
// 走一圈回来正好等于文字字号，不会再出现图标比文字大/小一截。
// 入参一律是已经解析好的字号/行高（来自 SSettingsContentMetrics 或调用方自己的
// 面板字号），这里不重复定义任何绝对像素。
namespace ui_token::control
{
	// 图标字形占图标盒子的比例（0.8）；与 QmIconFontSize 互逆，改动需同步那边。
	inline constexpr float ICON_INK_RATIO = 0.8f;
	// 输入框尾部单位/后缀相对正文的比例，沿用既有观感，只留这一处。
	inline constexpr float SUFFIX_RATIO = 0.82f;
	// 控件左右内边距：至少一个 XS，随正文放大（0.5 字号）。
	constexpr float PadX(const float BodySize) { return std::max(spacing::XS, BodySize * 0.5f); }
	// 控件上下内边距：由「行高 - 正文字号」的一半得出，保证文字垂直居中。
	constexpr float PadY(const float LineHeight, const float BodySize) { return std::max(0.0f, (LineHeight - BodySize) * 0.5f); }
	// 图标与相邻文字的间距（0.33 字号，最小 XS）。
	inline constexpr float IconTextGap(const float BodySize) { return std::max(spacing::XS, BodySize * 0.33f); }
	// 标签渲染器按「最大宽度」断行，实测自然宽度原值不安全：绘制时的逐字推进
	// 可能比测量多出零点几个像素，于是按钮标签会在空格处折成两行并溢出按钮。
	// 给自然宽度留 1px 并向上取整，保证单行标签不会卡在等宽边界上。
	inline constexpr float TEXT_WIDTH_SLACK = 1.0f;
	inline float ResolveTextMaxWidth(const float TextWidth)
	{
		return std::ceil(std::max(0.0f, TextWidth) + TEXT_WIDTH_SLACK);
	}
	// 「图标 + 文字」的横向布局：整组居中，文字按自然宽度排版；
	// 行宽真的不够时文字矩形收到可用宽度，调用方配合单行省略号，避免折行撑破按钮。
	struct SIconTextRowLayout
	{
		CUIRect m_Icon;
		CUIRect m_Text;
	};
	inline SIconTextRowLayout ResolveIconTextRow(const CUIRect &Row, const float TextWidth, const float IconSide, const float Gap)
	{
		const float ResolvedIconSide = std::clamp(IconSide, 0.0f, std::max(0.0f, Row.w));
		const float ResolvedGap = std::clamp(Gap, 0.0f, std::max(0.0f, Row.w - ResolvedIconSide));
		const float Available = std::max(0.0f, Row.w - ResolvedIconSide - ResolvedGap);
		const float LabelWidth = Available <= 0.0f ? 0.0f : std::clamp(TextWidth, std::min(1.0f, Available), Available);
		const float GroupWidth = ResolvedIconSide + ResolvedGap + LabelWidth;
		const float StartX = Row.x + (Row.w - GroupWidth) * 0.5f;
		return {{StartX, Row.y, ResolvedIconSide, Row.h}, {StartX + ResolvedIconSide + ResolvedGap, Row.y, LabelWidth, Row.h}};
	}
	// 左侧标签与右侧控件之间的最小间距（0.5 字号，最小 SM）。
	constexpr float LabelControlGap(const float BodySize) { return std::max(spacing::SM, BodySize * 0.5f); }
	// 字形 → 盒子（与 QmIconFontSize 互逆）。
	constexpr float IconBox(const float GlyphSize) { return GlyphSize / ICON_INK_RATIO; }
	// 并排动作图标的墨迹高（em 占比）：方框类（SQUARE_PLUS / SQUARE_MINUS…）实测 0.75，
	// 星形 0.844。**同字号并排 ≠ 视觉等大**，所以并排的一组图标都先取这一档墨迹高，
	// 再各自按字形墨迹比反算字号（QmIconInkFontSize），盒与间距仍按盒统一。
	inline constexpr float ACTION_ICON_INK_HEIGHT = 0.75f;
	constexpr float ActionIconInkHeight(const float GlyphSize) { return GlyphSize * ACTION_ICON_INK_HEIGHT; }
	// 开关轨道最小宽度：2.75 倍正文，@12 得 33，等于原来 max(h*1.65, 30) 在 h=20 的结果。
	constexpr float SwitchMinWidth(const float BodySize) { return 2.75f * BodySize; }
	// 正文随视口缩放的唯一换算（与设置页度量同一条夹取）：控件拿不到
	// SSettingsContentMetrics 时用它，保证同一排控件不会一半缩放一半不缩放。
	// 上下限夹在 10~12：再小读不清，再大挤压行高。
	constexpr float BodySizeFromScale(const float UiScale)
	{
		return std::clamp(12.0f * (UiScale > 0.0f ? UiScale : 1.0f), 10.0f, 12.0f);
	}
	// 开关轨道的宽高比：按行高反推轨道宽度时用（宽 = 高 × 1.65）。
	constexpr float SwitchTrackAspect() { return 1.65f; }
	// 其余尺寸随实际轨道高度缩放，参考移动版开关的 32 高基准。
	inline constexpr float SWITCH_KNOB_OFF_RATIO = 16.0f / 32.0f;
	inline constexpr float SWITCH_KNOB_ON_RATIO = 24.0f / 32.0f;
	inline constexpr float SWITCH_KNOB_PRESS_RATIO = 28.0f / 32.0f;
	inline constexpr float SWITCH_HALO_RATIO = 40.0f / 32.0f;
	inline constexpr float SWITCH_HALO_PRESS_ALPHA = 0.12f;
	inline constexpr float SWITCH_OUTLINE_RATIO = 2.0f / 32.0f;
	// 按住滑块拖拽时，命中区向外扩一档，避免细轨道上的小圆点难以抓住；
	// 位移超过阈值才进入拖拽，未移动的点击仍走原来的二值切换。
	constexpr float SwitchKnobHitGrow(const float TrackHeight) { return std::max(1.0f, TrackHeight * 0.16f); }
	constexpr float SwitchDragThreshold(const float TrackHeight) { return std::max(1.0f, TrackHeight * 0.12f); }
	// 圆形多选指示器：直径按行高派生，外圈描边与选中实心圆都按直径取比例。
	inline constexpr float CIRCLE_CHECK_DIAMETER_RATIO = 0.62f;
	inline constexpr float CIRCLE_CHECK_BORDER_RATIO = 0.09f;
	inline constexpr float CIRCLE_CHECK_INNER_RATIO = 0.52f;
	// 未选中外圈的常驻透明度：保持可辨认，又不与行反馈抢视线。
	inline constexpr float CIRCLE_CHECK_RING_ALPHA = 0.55f;
} // namespace ui_token::control

// 圆角标尺集中保存既有用途的数值；调用点选择用途，不再写字面量半径。
// 需要按控件尺寸自动取圆角的场合（按钮、胶囊、列表容器）请调用各自的
// Resolve*Radius 派生函数，而不是在这里挑一个固定档。
namespace ui_token::radius
{
	inline constexpr float NONE = 0.0f; // 无圆角：方块、分隔条、贴边面板
	inline constexpr float TIGHT = 6.0f; // 紧圆角：小徽标、标签、输入框内的小块
	inline constexpr float BASE = 8.0f; // 基础圆角：按钮、输入框、行背景的默认档
	inline constexpr float SMALL_MENU = 5.0f; // 小菜单圆角：弹出菜单、下拉条目
	inline constexpr float MENU = 10.0f; // 菜单圆角：菜单页、面板、容器
	inline constexpr float CARD = 14.0f; // 卡片圆角：设置卡片、大面板
	inline constexpr float PILL = 999.0f; // 由绘制层按短边一半裁剪
} // namespace ui_token::radius

// 胶囊页签在浅色表面上的压暗叠层：与 SURFACE_HIGHLIGHT 白色系成对，
// 固定设计含义放在组件命名空间，绘制代码不再写裸黑色字面量。
namespace ui_token::tabbar
{
	inline constexpr ColorRGBA INACTIVE_DARK{0.0f, 0.0f, 0.0f, 0.07f};
	inline constexpr ColorRGBA HOVER_DARK{0.0f, 0.0f, 0.0f, 0.12f};
} // namespace ui_token::tabbar

// 设置页排版标尺：页面内边距、页签、卡片、行高与行距都在这里。
// 数值全部是「未缩放」的基准值，实际使用经过 SSettingsContentMetrics 换算。
namespace ui_token::settings
{
	// 内容区最大宽度：宽屏下设置卡片不再无限拉宽，保持可读行长。
	inline constexpr float MAX_CONTENT_WIDTH = 1000.0f;
	// 设置行控件列：同一用途跨卡片共用一套宽度口径，调用点不再写比例或像素。
	inline constexpr float NUMBER_CONTROL_WIDTH_RATIO = 0.26f;
	inline constexpr float NUMBER_CONTROL_BASE_WIDTH = 74.0f;
	inline constexpr float NUMBER_CONTROL_UNIT_RESERVE_WIDTH = 34.0f;
	inline constexpr float NUMBER_CONTROL_MAX_WIDTH = 128.0f;
	inline constexpr float SHORT_CHOICE_MIN_WIDTH = 160.0f;
	inline constexpr float ACTION_MIN_WIDTH = 72.0f;
	// 页面右侧给覆盖式滚动条让出的宽度槽。
	inline constexpr float OUTER_SCROLLBAR_SLOT = 20.0f;
	// 页面四周内边距：内容不贴着窗口边缘。
	inline constexpr float PAGE_INSET = 16.0f;
	// 一级页签高度。
	inline constexpr float TAB_HEIGHT = 26.0f;
	// 页签字号：设置页页签条与收藏地图工作区页签条共用同一档。
	// 早先工作区页签按行高反推（26-4）×0.7≈15.4，而设置页写 13，两处并排就能看出大小差别。
	// 现在两处都显式传本档值，行高反推只作为未指定时的兜底。
	// 一级页签之间的间距。
	inline constexpr float TAB_GAP = 10.0f;
	// 页签字号（未缩放）。
	inline constexpr float TAB_FONT_SIZE = 15.0f;
	// 区块标题档：导航、页签、卡片标题共用这一个字号，不再各自声明。
	inline constexpr float SECTION_TITLE = 15.0f;
	// 卡片内分区标题的统一字色：取正文次级色，标题用于分组而不是抢过正文内容。
	// DoSettingsSectionHeading 与各卡保留流式文本/搜索收集的自定义标题都引用这一档。
	inline constexpr ColorRGBA SECTION_HEADING_COLOR = ui_token::color::TEXT_SECONDARY;
	// ESC 顶部主导航与页面页签共用同一档：高度取胶囊行高，字号取标题档。
	// 单一入口的目的就是导航与页签不再一个高一个矮。
	inline constexpr float MENU_NAV_HEIGHT = TAB_HEIGHT;
	inline constexpr float MENU_NAV_FONT_SIZE = TAB_FONT_SIZE;
	// 子页签高度：与一级页签同档，切换时布局不跳动。
	inline constexpr float SUB_TAB_HEIGHT = TAB_HEIGHT;
	// 子页签间距：同上，与一级页签一致。
	inline constexpr float SUB_TAB_GAP = TAB_GAP;
	// 卡片之间的水平/垂直间距。
	inline constexpr float CARD_GAP = 16.0f;
	// 标准行高：一行标签+控件的高度。
	inline constexpr float ROW_HEIGHT = 20.0f;
	// 控件在行内上下各压的内边距。
	inline constexpr float CONTROL_PADDING_Y = 2.0f;
	// 行高下限：再密的行也不低于它，保证仍可点中。
	inline constexpr float MIN_ROW_HEIGHT = 16.0f;
	// 徽标（badge）高度：与行高同档，不额外占高。
	inline constexpr float BADGE_HEIGHT = 16.0f;
	// 相邻两行之间的默认行距（未乘 UiScale）。
	inline constexpr float ROW_GAP = 5.0f;
	// 双列卡片布局的最小内容宽度：窄于此改单列，避免控件被压扁。
	inline constexpr float TWO_COLUMN_MIN_WIDTH = 760.0f;
	// 卡片四周内边距。
	inline constexpr float CARD_PADDING = 14.0f;
	// 卡片内容末行到卡片下边框的额外留白：叠在 CARD_PADDING 之上。
	// 与行距同档（ROW_GAP）：末行文字/控件本身有下沉，纯靠 14 的内边距看起来比
	// 顶部紧一档。所有设置卡片共用这一个值，卡片高度随内容自适应（不写死卡高）。
	inline constexpr float CARD_CONTENT_BOTTOM_GAP = ROW_GAP;
	// 卡片标题行高度（标题字号的容器高度）。
	inline constexpr float CARD_HEADER_TITLE_HEIGHT = 18.0f;
	// 卡片副标题行高度（小字号的容器高度）。
	inline constexpr float CARD_HEADER_SUBTITLE_HEIGHT = 12.0f;
	// 卡片摘要与标题之间的间距。
	inline constexpr float CARD_SUMMARY_GAP = spacing::XS;
	// 卡片标题与副标题之间的间距。
	inline constexpr float CARD_HEADER_GAP = 6.0f;
	// 卡片摘要文本的透明度：比正文弱一档，只作快速浏览用。
	inline constexpr float CARD_SUMMARY_ALPHA = 0.72f;
	// 卡片拖拽手柄的边长（正方形热区）。
	inline constexpr float CARD_HANDLE_SIZE = 24.0f;
	// 卡片圆角：引用 radius::CARD，卡片统一改圆角只动 radius。
	inline constexpr float CARD_RADIUS = radius::CARD;

	// 间距语义三档。以前各卡自己乘 0.35/0.4/0.5/0.6/0.75/1.15，或者写 +2.0/+5.0，
	// 结果同一张卡里相邻两行的距离和「行距」没有关系。现在只允许选档位：
	//   SubRowGap  —— 缩进后的子行（第二层内容），与常规行距同档；
	//   RowGap     —— 相邻两行（= 页面行距本身）；
	//   SectionGap —— 卡片内两个分区之间（= 原来的 m_SectionGap，2 倍行距）。
	// 参数一律传已经算好的 LineSpacing（含 UiScale），这里不再引入新的绝对像素。
	// 从属行行距：与卡片主行完全同档。层级由左缩进表达，行距再压紧会让
	// 输入框/下拉框这类高控件在动画中互相挤压。
	constexpr float SubRowGap(const float LineSpacing) { return LineSpacing; }
	// 从属行左缩进：约两个字宽。CJK 两个字、拉丁字母约四个字母，视觉上落在同一档。
	// 由字号推导，不写死像素，跟随 UI 缩放。
	constexpr float SubRowIndent(const float FontSize) { return FontSize * 2.0f; }
	// 从属行收起到这个系数以下后不再提交绘制：行高已经压得很低，继续画只会
	// 让上下两行文字叠在一起；此时透明度也已接近 0，直接停画不会出现跳变。
	inline constexpr float SUB_ROW_DRAW_CUTOFF = 0.35f;
	// 从属行的完整样式：缩进（中文 2 字 / 拉丁约 4 字母）与行前距一起交给
	// SettingsDependentRows，调用点不再手写 SubRowIndent/SubRowGap 或改 CUIRect。
	struct SSubRowStyle
	{
		float m_Indent;
		float m_Gap;
		// 已由 Flow 取到整行、但内容需要自行排版时，用它统一套缩进。
		void Apply(CUIRect &Row) const
		{
			Row.x += m_Indent;
			Row.w = std::max(0.0f, Row.w - m_Indent);
		}
	};
	constexpr SSubRowStyle MakeSubRowStyle(const float FontSize, const float LineSpacing)
	{
		return {SubRowIndent(FontSize), SubRowGap(LineSpacing)};
	}
	constexpr float RowGap(const float LineSpacing) { return LineSpacing; }
	// 分区之间：两倍行距（没写进注释清单里的那一条，语义见上方说明）。
	constexpr float SectionGap(const float LineSpacing) { return LineSpacing * 2.0f; }
	// 卡片底部动作区：比分区再重一档（例如配色列表之后、整卡级「全部设为…」按钮之前）。
	// 这个档位只该出现在「卡尾动作」，不要拿来当行间或普通分区。
	constexpr float ActionGap(const float LineSpacing) { return LineSpacing * 4.0f; }
} // namespace ui_token::settings

// 资源贴图页：卡片正文悬浮工具按钮、底部分类排序栏与大图预览共用度量。
// 图标按钮与地图预览工具同档（18 盒 / 10 图形），不占布局、只在悬浮时给轻反馈。
namespace ui_token::assets_card
{
	inline constexpr float ACTION_BUTTON_SIZE = 18.0f;
	inline constexpr float ACTION_ICON_SIZE = 10.0f;
	inline constexpr float ACTION_INSET = spacing::SM;
	inline constexpr float ACTION_GAP = spacing::XS;
	// 悬浮动作按钮与其他图标按钮共用 ResolveConfiguredControlSurface()，
	// 不再给资源卡片另造一套深色哑光底。

	// 底部搜索 / 排序 / 按钮只能单行：搜索框让出空间但不低于最小宽度；
	// 排序下拉给紧凑宽度，把空间优先留给搜索框。
	inline constexpr float FOOTER_CONTROL_GAP = spacing::SM;
	inline constexpr float FOOTER_CONTROL_INSET_Y = 5.0f;
	inline constexpr float FOOTER_SEARCH_MIN_WIDTH = 140.0f;
	inline constexpr float FOOTER_SEARCH_MAX_WIDTH = 300.0f;
	inline constexpr float FOOTER_SORT_FIELD_PADDING = 34.0f;
	inline constexpr float FOOTER_SORT_FIELD_MIN_WIDTH = 96.0f;
	inline constexpr float FOOTER_SORT_FIELD_MAX_WIDTH = 148.0f;
	inline constexpr float FOOTER_SORT_DIRECTION_WIDTH = 25.0f;

	// 大图预览浮层：遮罩、圆角描边、关闭按钮与底部信息条。
	inline constexpr float PREVIEW_BACKDROP_ALPHA = 0.68f;
	inline constexpr float PREVIEW_BORDER_ALPHA = 0.18f;
	inline constexpr ColorRGBA PREVIEW_BACKDROP{0.0f, 0.0f, 0.0f, PREVIEW_BACKDROP_ALPHA};
	inline constexpr ColorRGBA PREVIEW_BORDER{1.0f, 1.0f, 1.0f, PREVIEW_BORDER_ALPHA};
	inline constexpr float PREVIEW_CLOSE_SIZE = 28.0f;
	inline constexpr float PREVIEW_INFO_HEIGHT = 50.0f;
	inline constexpr float PREVIEW_INFO_MIN_WIDTH = 280.0f;
	inline constexpr float PREVIEW_INFO_RISE = 8.0f;
} // namespace ui_token::assets_card

namespace ui_token::toast
{
	inline constexpr float HEIGHT = 36.0f;
	inline constexpr float PADDING_X = 16.0f;
	inline constexpr float GAP = 6.0f;
	inline constexpr float BOTTOM_MARGIN = 24.0f;
	inline constexpr float MAX_WIDTH = 460.0f;
	inline constexpr float ACTION_HEIGHT = 24.0f;
	inline constexpr float ICON_SIZE = 18.0f;
	inline constexpr float ICON_GAP = 8.0f;
	// Toast 只比界面底色深一小档：它仍是界面的一部分，不是独立黑色浮层。
	inline constexpr float SURFACE_DARKEN = 0.92f;
	inline constexpr float SURFACE_ALPHA = 0.94f;
	inline constexpr float KIND_TINT = 0.10f;
	inline constexpr float BORDER_TINT = 0.28f;
	inline constexpr float BORDER_ALPHA = 0.26f;
} // namespace ui_token::toast

// 全局搜索页的独立输入条：空查询时是居中的大号搜索条，提交后固定在结果区底部。
// 这里只放搜索页自身的尺寸与比例；颜色、表面和描边继续走全局控件/输入框主题。
namespace ui_token::global_search
{
	// 空态搜索条：居中、约占内容区七成宽，并用最大/最小宽度兜住宽屏与窄屏。
	inline constexpr float HERO_WIDTH_RATIO = 0.72f;
	inline constexpr float HERO_MIN_WIDTH = 360.0f;
	inline constexpr float HERO_MAX_WIDTH = 900.0f;
	inline constexpr float HERO_HEIGHT_RATIO = 3.0f; // × 正文字号
	inline constexpr float HERO_FONT_RATIO = 1.35f; // × 正文字号
	inline constexpr float HERO_MIN_HEIGHT = 44.0f;
	inline constexpr float HERO_MAX_HEIGHT = 92.0f;

	// 结果态搜索条：固定在底部，略窄于空态，让结果区保留更多纵向空间。
	inline constexpr float DOCKED_WIDTH_RATIO = 0.68f;
	inline constexpr float DOCKED_MIN_WIDTH = 320.0f;
	inline constexpr float DOCKED_MAX_WIDTH = 820.0f;
	inline constexpr float DOCKED_HEIGHT_RATIO = 1.95f;
	inline constexpr float DOCKED_FONT_RATIO = 1.18f; // × 正文字号
	inline constexpr float DOCKED_MIN_HEIGHT = 32.0f;
	inline constexpr float DOCKED_MAX_HEIGHT = 56.0f;
	// 页面 viewport 已含 PAGE_INSET，这里只再留一档常规缝，避免贴底输入条离底边过远。
	inline constexpr float DOCKED_BOTTOM_MARGIN = spacing::SM;

	// 结果区与底部输入条之间的缝；输入条移动时仍按目标位置裁结果区。
	inline constexpr float RESULTS_GAP = 14.0f;

	// 自动补全提示：「推荐词 + [Tab] 搜索」。键帽宽度由文字实测后夹取。
	inline constexpr float HINT_GAP = 8.0f;
	// 聚焦且为空时，推荐词右移留出光标位置；两种状态文字起点保持一致。
	inline constexpr float HINT_CARET_GUTTER = 3.0f;
	inline constexpr float HINT_KEY_PAD_X = 7.0f;
	inline constexpr float HINT_KEY_MIN_WIDTH = 38.0f;
	inline constexpr float HINT_KEY_HEIGHT_RATIO = 0.46f; // × 输入条高度
	inline constexpr float HINT_TEXT_SIZE_RATIO = 0.86f; // × 小字字号
	inline constexpr float SUGGESTION_ALPHA = 0.86f;
	inline constexpr float HINT_ALPHA = 0.64f;

	// 搜索页右下角吉祥物：尺寸按内容视口比例夹取，避免窄屏或超宽屏压过页面主体。
	inline constexpr float MASCOT_SIZE = 88.0f;
	inline constexpr float MASCOT_MARGIN = spacing::LG;
	inline constexpr float MASCOT_FIELD_GAP = spacing::MD;
	inline constexpr float MASCOT_MAX_VP_HEIGHT = 0.22f;
	inline constexpr float MASCOT_MAX_VP_WIDTH = 0.16f;
	inline constexpr float MASCOT_LOOK_RADIUS_RATIO = 2.2f; // × 吉祥物尺寸
	// 结果态：吉祥物缩一档并贴住右下角，和更矮的底部输入条并排。
	inline constexpr float MASCOT_DOCKED_SCALE = 0.78f;
	inline constexpr float MASCOT_DOCKED_MARGIN = spacing::SM;
	inline constexpr float MASCOT_FIELD_GAP_X = spacing::MD;
	// 空态聊天气泡：内容为随机 Tips，最多一行。
	inline constexpr float MASCOT_BUBBLE_GAP = spacing::XS;
	inline constexpr float MASCOT_BUBBLE_MAX_WIDTH = 240.0f;
} // namespace ui_token::global_search

namespace ui_token::tee_preview
{
	// 圆角目标为 50 屏幕像素，窄框仍在两端之间留出直边。
	constexpr float Radius(float ShortSide, float PixelSize) { return std::min(50.0f * PixelSize, ShortSide * 0.4f); }
	// 标题与旗帜至少留出卡片内边距，并避开圆弧的对角线交点。
	constexpr float HeadingInset(float UiScale, float Radius) { return std::max(settings::CARD_PADDING * UiScale, Radius * 0.3f); }
} // namespace ui_token::tee_preview

// 列表（CListBox）的整行外观与自适应高度：行高、行距、胶囊圆角、行内左右内边距、
// 可见行数上限、覆盖式滚动条尺寸都从这里取。数值全部由既有 settings/spacing 派生，
// 调用点不再各写一套字面量。
namespace ui_token::list
{
	// 行高：与设置页列表行同档（SSettingsContentMetrics::m_ListRowHeight 就是它）。
	inline constexpr float ROW_HEIGHT = settings::ROW_HEIGHT;
	// 行距只留半档：整行胶囊之间留一条读得出的缝，所有行列表统一这一档。
	inline constexpr float ROW_SPACING = settings::ROW_GAP * 0.5f;
	// 多列网格（截图画廊、资源贴图、皮肤卡片）的格间距：行胶囊只需半档就能读出行
	// 边界，卡片是独立视觉件，缝必须是一档真正的间距（12），否则整片网格看起来像
	// 贴在一起的一整块。卡片宽度由列数决定、间距从卡片外缘扣，所以调大间距会让
	// 卡片同时变窄——这也是「卡片要小一点」时该动的档位。
	inline constexpr float GRID_SPACING = spacing::MD;

	// 行右侧给覆盖式滚动条让出的缝：行胶囊不能压在滚动条下面（组件内部用）。
	inline constexpr float SCROLLBAR_ROW_GAP = spacing::XS;
	// 整行胶囊圆角：行高一半，超过卡片档才夹住。设置页列表行高 20~28 时正好是
	// 完整胶囊；更高的单列行（好友 36、国家旗 44 等旧列表）停在卡片档，
	// 不会被拉成体育场；绘制层仍按短边一半兜底。
	inline float RowRadius(const float RowHeight)
	{
		return std::min(std::max(0.0f, RowHeight) * 0.5f, radius::CARD);
	}

	// 可见行数：默认最多 3 行，显式放宽最多 8 行；皮肤队列单独 6 行，预设栏 2~3 行。
	// 默认上限：不给参数时的可见行数，菜单里的短列表都停在这档。
	inline constexpr int DEFAULT_MAX_VISIBLE_ROWS = 3;
	// 硬上限：任何列表都不该一次显示超过 8 行，再多应交给滚动。
	inline constexpr int MAX_VISIBLE_ROWS = 8;
	// 皮肤队列：队列通常有 5~6 项，一次显示 6 行省一次滚动。
	inline constexpr int SKIN_QUEUE_MAX_VISIBLE_ROWS = 6;
	// 预设栏下限：至少 2 行，避免只有 1 项时卡片塌成一条。
	inline constexpr int PRESET_MIN_VISIBLE_ROWS = 2;
	// 预设栏上限：5 行封顶；预设多时一次多看两条，仍由滚动条兜底。
	inline constexpr int PRESET_MAX_VISIBLE_ROWS = 5;
	// 行尾动作按钮：按钮边长按图标盒推导，图标墨迹与正文同字号。
	// Bind 轮盘预设、选项、皮肤队列与预设栏共用这一档，避免同一列表里
	// 一处图标大一档、一处小一档。
	inline float TrailingActionSize(const float BodySize) { return control::IconBox(BodySize); }
	inline float TrailingActionIconSize(const float BodySize) { return std::max(0.0f, BodySize); }
	// 主题（菜单中的背景图）列表：原来 DoStart 的 RowsPerScroll 是 3，内容区由外层卡片
	// 给多少吃多少，视图高度停不到整行上，最上/最下一行的胶囊会被切一半。现在最少 3 行
	// （沿用原 RowsPerScroll 的设计意图，主题至少 3 个内置项，卡片不会因此变矮）、最多 8 行；
	// 卡片测高与 CListBox 的自适应高度共用这两个数，视图正好停在整个行的边界。
	inline constexpr int THEME_MIN_VISIBLE_ROWS = 3;

	// 行内左右内边距与弹层条目同一条公式（max(8, 字号 × 0.75)）：文字不再贴着
	// 胶囊左缘，窄窗口里也不会跟着一起挤没。
	inline float RowInsetX(const float FontSize) { return dropdown::EntryInsetX(FontSize); }

	// 列表容器底色：语言、主题、资源等列表共用同一份暗底，避免资源页另起一套。
	inline constexpr ColorRGBA CONTAINER_BACKGROUND{0.0f, 0.0f, 0.0f, 0.15f};
	// 带标题的列表（主题列表）在标题内容上方留出的内边距，避免右侧圆形操作按钮贴顶。
	inline constexpr float HEADER_TOP_PADDING = spacing::SM;

	// 容器内边距：行胶囊不能贴着容器圆角，选中/悬浮填充才不会从圆角外侧探出去
	// （实机反馈：网格里第一行的高亮压在容器圆角上，看起来「超出列表」）。
	// 三档全部由行高派生，行高越大档位越高；调用点不再各写像素，也不再新增 token。
	inline float ContainerPadding(const float RowHeight)
	{
		if(RowHeight <= 24.0f)
			return spacing::XS;
		if(RowHeight <= 40.0f)
			return spacing::SM;
		return spacing::MD;
	}

	// 容器内容高度 = 可见行内容 + 上下内边距，定义见本节末尾（PaddedRowsHeight）：
	// 调用点测高与组件收敛高度共用同一个函数，加内边距不会把最后一行挤掉
	// （「该 8 行还是 8 行」），也不会让卡片按旧公式少算两档内边距。

	// 容器圆角按容器长宽推导：上限是短边一半，档位随高度在 MENU→CARD 之间连续增长，
	// 所以 3 行以下偏菜单档、6 行以上完全到卡片档，列表增减一行也不会跳档。
	// 与文本按钮「按尺寸取圆角」是同一条思路，列表不再各自写死一个 5。
	inline float ContainerRadius(const float Width, const float Height)
	{
		const float ShortSide = std::max(0.0f, std::min(Width, Height));
		const float Growth = std::clamp(Height / (ROW_HEIGHT * 6.0f), 0.0f, 1.0f);
		const float Preferred = radius::MENU + (radius::CARD - radius::MENU) * Growth;
		return std::min(Preferred, ShortSide * 0.5f);
	}

	// 行高亮胶囊的上下内缩：胶囊比行高低两档，文字与胶囊边之间留出余量，
	// 整行才不是一条压满行距的色带（统计页表格悬浮行、概览行共用这一档）。
	inline constexpr float ROW_HIGHLIGHT_INSET_Y = ROW_SPACING;

	// 覆盖式滚动条：细轨压在内容上、不占内容宽度；出现/消失走同一档淡入 + 横向滑出。
	// 轨道厚度。
	inline constexpr float SCROLLBAR_WIDTH = spacing::SM;
	// 轨道与容器右缘的外边距。
	inline constexpr float SCROLLBAR_MARGIN = spacing::XS;
	// 滚动条出现/消失时横向滑出的距离。
	inline constexpr float SCROLLBAR_SLIDE = spacing::XS;

	// 覆盖式轨道的右侧让位：轨道厚度 + 外边距 + 一条缝。列表行、浏览器面板、弹层共用这一份，
	// 不要再在调用点写 8+4+4 或 12。
	constexpr float OverlayRailReserve() { return SCROLLBAR_WIDTH + SCROLLBAR_MARGIN + SCROLLBAR_ROW_GAP; }

	// 条目数与每行条目数决定可见行数：0 表示空列表不占高度。
	// MinRows 先夹到 [0, MaxRows]，再用它夹住实际所需行数，保证返回值不越界。
	inline int VisibleRows(const int ItemCount, const int ItemsPerRow, const int MinRows, const int MaxRows)
	{
		if(ItemCount <= 0 || MaxRows <= 0)
			return 0;
		const int PerRow = std::max(1, ItemsPerRow);
		const int RequiredRows = (ItemCount + PerRow - 1) / PerRow;
		return std::clamp(RequiredRows, std::clamp(MinRows, 0, MaxRows), MaxRows);
	}

	// 行数与行距决定的内容高度：首行之前、末行之后都不留行距。
	inline float RowsHeight(const int Rows, const float RowHeight, const float RowSpacing)
	{
		if(Rows <= 0)
			return 0.0f;
		return Rows * std::max(0.0f, RowHeight) + std::max(0, Rows - 1) * std::max(0.0f, RowSpacing);
	}

	// 容器内容高度 = 可见行内容 + 上下内边距（与上面的前向声明同一份定义）。
	inline float PaddedRowsHeight(const int Rows, const float RowHeight, const float RowSpacing, const float Padding)
	{
		return RowsHeight(Rows, RowHeight, RowSpacing) + 2.0f * std::max(0.0f, Padding);
	}
} // namespace ui_token::list

// 服务器浏览器好友页的固定度量：分类表头、空态按钮与添加好友表单共用一套，
// 不再让行高、按钮宽度和行距散落在 menus_browser.cpp 的布局代码里。
namespace ui_token::server_browser
{
	// 本地服务器空态：标题到按钮只留一条窄缝，按钮按常规控件高度绘制。
	inline constexpr float EMPTY_STATE_TITLE_HEIGHT = 16.0f;
	inline constexpr float EMPTY_STATE_TITLE_BUTTON_GAP = 8.0f;
	// 空态按钮是文本按钮：行高必须大于字号，才能形成可见的上下内边距。
	inline constexpr float EMPTY_STATE_BUTTON_HEIGHT = 28.0f;
	inline constexpr float EMPTY_STATE_BUTTON_FONT_SIZE = 14.0f;
	// 空态动作按钮不再占满整行；宽度只比常规对话框按钮略宽。
	inline constexpr float EMPTY_STATE_BUTTON_WIDTH = 280.0f;

	// 好友/战队卡片行内动作图标（置顶、跟随、复制、删除）的统一尺寸。
	inline constexpr float FRIENDS_ACTION_ICON_SIZE = 13.0f;
	inline constexpr float FRIENDS_ACTION_GAP = 2.0f;
	inline constexpr float FRIENDS_ACTION_HIT_HEIGHT = 20.0f;
	inline constexpr float FRIENDS_ACTION_ROW_HEIGHT = 16.0f;
	// 好友分类表头：动作图标与卡片置顶图标同档，高度 = 图标 + 上下内边距，
	// 不再单独取更粗的一档把表头撑高。
	inline constexpr float FRIENDS_CATEGORY_BUTTON_INSET = 3.0f;
	inline constexpr float FRIENDS_CATEGORY_HEIGHT = FRIENDS_ACTION_ICON_SIZE + 2.0f * FRIENDS_CATEGORY_BUTTON_INSET;
	inline constexpr float FRIENDS_CATEGORY_ROW_GAP = 2.0f;
	inline constexpr float FRIENDS_LIST_TOP_INSET = 5.0f;
	inline constexpr float FRIENDS_CLAN_GROUP_INDENT = 5.0f;
	inline constexpr float FRIENDS_CLAN_MEMBER_INDENT = 4.0f;
	inline constexpr float FRIENDS_CLAN_CHEVRON_INSET = 4.0f;
	inline constexpr float FRIENDS_CLAN_EMPTY_ROW_HEIGHT = 16.0f;
	inline constexpr float FRIENDS_CLAN_HEADER_ALPHA = 0.20f;
	inline constexpr float FRIENDS_CLAN_HEADER_OFFLINE_ALPHA = 0.10f;
	inline constexpr float FRIENDS_CLAN_HEADER_HOVER_ALPHA = 0.32f;
	inline constexpr float FRIENDS_TOOLTIP_WIDTH = 320.0f;
	inline constexpr float FRIENDS_MANAGE_MENU_WIDTH = 220.0f;
	inline constexpr float FRIENDS_MANAGE_MENU_PADDING = 5.0f;
	inline constexpr float FRIENDS_MANAGE_MENU_TITLE_HEIGHT = 12.0f;
	inline constexpr float FRIENDS_MANAGE_MENU_ROW_GAP = 3.0f;
	inline constexpr float FRIENDS_MANAGE_MENU_ROW_HEIGHT = 18.0f;
	// 好友卡（含搜索结果卡）圆角：比原来的小菜单档再软一档，跟随光环共用同一值。
	inline constexpr float FRIENDS_CARD_RADIUS = radius::BASE;
	inline constexpr float FRIENDS_CARD_PADDING = 2.0f;
	inline constexpr float FRIENDS_CARD_NAME_HEIGHT = 11.0f;
	inline constexpr float FRIENDS_CARD_NAME_MIN_WIDTH = 24.0f;
	inline constexpr float FRIENDS_CARD_DETAIL_HEIGHT = 10.0f;
	inline constexpr float FRIENDS_CARD_BODY_HEIGHT = FRIENDS_CARD_NAME_HEIGHT + FRIENDS_CARD_DETAIL_HEIGHT;
	inline constexpr float FRIENDS_CARD_BOTTOM_SPACE = 1.0f;
	inline constexpr float FRIENDS_CARD_BASE_HEIGHT = FRIENDS_CARD_BODY_HEIGHT + 2.0f * FRIENDS_CARD_PADDING + FRIENDS_CARD_BOTTOM_SPACE;
	inline constexpr float FRIENDS_CARD_ONLINE_HEIGHT = FRIENDS_CARD_BASE_HEIGHT + FRIENDS_CARD_DETAIL_HEIGHT;
	inline constexpr float FRIENDS_CARD_COMMUNITY_WIDTH = FRIENDS_CARD_BODY_HEIGHT;
	// 服务器信息玩家卡片右侧的好友爱心：与旗标同高，单独留一个方形按钮槽，
	// 不再把「点击整行加好友」藏在行点击里。
	inline constexpr float PLAYER_CARD_HEART_SLOT_WIDTH = 20.0f;
	inline constexpr float PLAYER_CARD_HEART_MARGIN_Y = 6.0f;
	// 服务器信息「复制服务器信息」按钮：图标 + 文本的次级胶囊，行高高于普通
	// 文本按钮，给上下留出明确内边距。
	inline constexpr float INFO_COPY_BUTTON_HEIGHT = 26.0f;
	inline constexpr float INFO_COPY_ICON_SIZE = 13.0f;
	inline constexpr float INFO_COPY_ICON_GAP = 6.0f;

	// 底部关注区：模式胶囊、输入行和不同结果卡共用好友卡的行高。
	inline constexpr float FRIENDS_ADD_ROW_HEIGHT = 22.0f;
	inline constexpr float FRIENDS_SEARCH_RESULT_CARD_HEIGHT = FRIENDS_CARD_ONLINE_HEIGHT;
	inline constexpr float FRIENDS_SEARCH_OFFLINE_CARD_HEIGHT = FRIENDS_SEARCH_RESULT_CARD_HEIGHT + FRIENDS_CARD_DETAIL_HEIGHT;
	inline constexpr float FRIENDS_SEARCH_QUICK_HEIGHT = FRIENDS_ACTION_HIT_HEIGHT;
	inline constexpr float FRIENDS_SEARCH_RESULT_GAP = 2.0f;
	inline constexpr float FRIENDS_SEARCH_MODE_HEIGHT = 18.0f;
	inline constexpr float FRIENDS_SEARCH_MODE_WIDTH = 108.0f;
	inline constexpr float FRIENDS_SEARCH_MODE_GAP = 3.0f;
	// 搜索行左右内缩与「好友列表 → 结果卡」的顶部缝。此前这两个方向与底部留白
	// 共用同一个 5，结果搜索框底边比状态栏地址输入框高出 3px。
	inline constexpr float FRIENDS_SEARCH_SIDE_INSET = 5.0f;
	inline constexpr float FRIENDS_SEARCH_TOP_GAP = 5.0f;
	// 搜索行底部补距：叠加面板 PADDING(10) 后为 12，与状态栏「服务器地址」
	// 输入框到面板底的留白同档（地址输入框下方另有 2px 内容余量）。
	inline constexpr float FRIENDS_SEARCH_BOTTOM_INSET = 2.0f;

	// 底部状态栏输入列（标签 + 输入框）的最大宽度：窗口再宽也不把搜索/地址
	// 拉成整行长条，右侧仍留给在线人数与刷新/连接按钮。
	inline constexpr float STATUS_FIELD_MAX_WIDTH = 380.0f;

	// 社区筛选卡：标题 + 四行胶囊网格；展开进度只缩放内容高度，行几何不变。
	inline constexpr float COMMUNITY_FILTER_ROW_HEIGHT = 13.0f;
	inline constexpr int COMMUNITY_FILTER_VISIBLE_ROWS = 4;
	inline constexpr float COMMUNITY_FILTER_TITLE_HEIGHT = 19.0f;
} // namespace ui_token::server_browser

// TClient 专属页面（字体/档案/配置/战争列表/状态栏/视觉/绑轮盘）的排版与动效事实。
// 这些数值只服务 TClient 页，不进入通用设置页基调；页面内不再出现裸浮点。
// 数值与迁移前逐一对应，不改公式，只把「这一个数是什么」写成名字。
namespace ui_token::tclient
{
	// 百分比换算：进度文本与百分比格式共用。
	inline constexpr float PERCENT = 100.0f;
	// 通用几何倍数：语义上确实是「一半 / 成对」的位置才用。
	inline constexpr float HALF = 0.5f;
	inline constexpr float DOUBLE = 2.0f;
	// 未指定 / 无值的哨兵，用于可选尺寸参数。
	inline constexpr float NONE = -1.0f;

	// —— 字体页 ——
	namespace font
	{
		// 顶部工具条：筛选框最大宽度与占宽比例。
		inline constexpr float FILTER_MAX_WIDTH = 150.0f;
		inline constexpr float FILTER_WIDTH_RATIO = 0.20f;
		inline constexpr float COUNT_WIDTH_RATIO = 0.18f;
		// 字体卡片：固定高度、4 列网格、最小/最大卡宽、卡片内边距。
		inline constexpr float CARD_HEIGHT = 108.0f;
		inline constexpr float CARD_COLUMNS = 4.0f;
		inline constexpr float CARD_GAP_SPANS = 3.0f;
		inline constexpr float CARD_MIN_WIDTH = 150.0f;
		inline constexpr float CARD_MAX_WIDTH = 320.0f;
		inline constexpr float CARD_MARGIN = 6.0f;
		// 滚轮一格 = 两张卡片的高度。
		inline constexpr float SCROLL_UNIT_CARDS = 2.0f;
		// 字体子集行高度与标签透明度。
		inline constexpr float SUBSETS_HEIGHT = 11.0f;
		inline constexpr float SUBSET_LABEL_ALPHA = 0.55f;
		// 字体预览：底板压暗、内容区高度（有/无提示行）、三行示例的纵向位置。
		inline constexpr ColorRGBA PREVIEW_SHADE{0.0f, 0.0f, 0.0f, 0.30f};
		inline constexpr float PREVIEW_MARGIN = 5.0f;
		inline constexpr float PREVIEW_HINT_HEIGHT = 55.0f;
		inline constexpr float PREVIEW_HEIGHT = 41.0f;
		inline constexpr float PREVIEW_LINE_1_Y = 16.0f;
		inline constexpr float PREVIEW_LINE_2_Y = 30.0f;
		inline constexpr float PREVIEW_LINE_3_Y = 44.0f;
		inline constexpr float PREVIEW_PENDING_ALPHA = 0.45f;
		// 右侧状态列宽度与文字透明度、错误色。
		inline constexpr float STATUS_COLUMN_WIDTH = 64.0f;
		inline constexpr float STATUS_TEXT_ALPHA = 0.6f;
		inline constexpr float STATUS_DONE_ALPHA = 0.8f;
		// 字形测试板：三行字形 + 两段行距 + 额外高度与内边距。
		inline constexpr float GLYPH_ROW_COUNT = 3.0f;
		inline constexpr float GLYPH_ROW_GAP_COUNT = 2.0f;
		inline constexpr float GLYPH_BOX_EXTRA = 6.0f;
		inline constexpr float GLYPH_BOX_PADDING = 2.0f;
		inline constexpr float GLYPH_SECOND_ROW = 2.0f;
		// 字体选择的应用节流：拖动中最小应用间隔与停手判定。
		inline constexpr float APPLY_INTERVAL_SEC = 0.10f;
		inline constexpr float SETTLE_DELAY_SEC = 0.15f;
		inline constexpr float LAST_APPLY_SENTINEL_SEC = -10.0f;
	} // namespace ui_token::tclient::font

	// —— 档案（Profiles）页 ——
	namespace profiles
	{
		// 身份工作台：上方当前身份、下方身份库与检查器；宽屏内联，窄屏纵向堆叠。
		inline constexpr float HERO_INLINE_MIN_WIDTH = 680.0f;
		inline constexpr float HERO_TEE_SCALE = 4.0f;
		inline constexpr float HERO_TEE_RATIO = 0.82f;
		inline constexpr float HERO_AVATAR_MAX_WIDTH_RATIO = 0.58f;
		inline constexpr float TEE_OFFSET_RATIO = 0.10f;
		inline constexpr float HERO_INFO_LINES = 3.0f;

		// 身份库与检查器：两栏阈值、列宽、行高与可见行数。
		inline constexpr float WORKSPACE_SPLIT_MIN_WIDTH = 760.0f;
		inline constexpr float GALLERY_COLUMN_RATIO = 0.50f;
		inline constexpr float GALLERY_COLUMN_MIN_WIDTH = 320.0f;
		inline constexpr float INSPECTOR_COLUMN_MIN_WIDTH = 320.0f;
		inline constexpr float GALLERY_FILE_BUTTON_MAX_RATIO = 0.42f;
		// 身份卡与 Hero 头像同族：同样的 Tee 缩放、比例和预览底板，读作同一套视觉。
		inline constexpr float GALLERY_TEE_SCALE = HERO_TEE_SCALE;
		inline constexpr float GALLERY_TEE_RATIO = HERO_TEE_RATIO;
		inline constexpr float GALLERY_ROW_LINES = 3.0f;
		inline constexpr float GALLERY_EMPTY_ROWS = 3.0f;
		// 双列网格：宽屏一行两张身份卡，窄到放不下两张卡时才退回单列。
		inline constexpr int GALLERY_COLUMNS = 2;
		inline constexpr float GALLERY_TWO_COLUMN_MIN_WIDTH = 360.0f;
		inline constexpr float GALLERY_AVATAR_MAX_WIDTH_RATIO = 0.48f;
		inline constexpr int GALLERY_VISIBLE_ROWS = 3;
		inline constexpr float INSPECTOR_TEE_SCALE = 3.4f;
		inline constexpr float INSPECTOR_TEE_RATIO = 0.78f;
		inline constexpr float INSPECTOR_PREVIEW_LINES = 3.0f;
		inline constexpr float INSPECTOR_LABEL_ROWS = 1.0f;
		inline constexpr float INSPECTOR_ACTION_ROWS = 2.0f;
		inline constexpr float INSPECTOR_STATUS_ROWS = 1.0f;
		inline constexpr float PROFILE_PANEL_PADDING = 1.0f;
		inline constexpr float PROFILE_HEADER_LINES = 1.0f;
		inline constexpr ColorRGBA PANEL_FILL{0.0f, 0.0f, 0.0f, 0.14f};
		inline constexpr ColorRGBA PANEL_BORDER = ui_token::color::BORDER_SUBTLE;
		inline constexpr ColorRGBA AVATAR_FILL = ui_token::color::PREVIEW_SURFACE;

		// 原子编辑器：一次展示的原子行数、左侧标签列宽、选择器弹层尺寸。
		inline constexpr int ATOM_COUNT = 5;
		inline constexpr float ATOM_LABEL_WIDTH_EM = 5.0f;
		inline constexpr float PICKER_POPUP_WIDTH_RATIO = 0.34f;
		inline constexpr float PICKER_POPUP_MIN_WIDTH = 320.0f;
		inline constexpr float PICKER_POPUP_MAX_WIDTH = 460.0f;
		inline constexpr float PICKER_POPUP_HEIGHT_RATIO = 0.55f;
		inline constexpr float PICKER_POPUP_MIN_HEIGHT = 320.0f;
		inline constexpr float PICKER_POPUP_MAX_HEIGHT = 560.0f;
		inline constexpr float PICKER_POPUP_HALF = 0.5f;
		inline constexpr float PICKER_POPUP_MARGIN_FACTOR = 2.0f;
		inline constexpr float PICKER_TEE_RATIO = 0.74f;

		// 条目装饰：字段覆盖圆点、国旗与右端跳转箭头。
		inline constexpr float FIELD_DOT_DIAMETER_RATIO = 0.26f;
		inline constexpr float FIELD_DOT_GAP_RATIO = 0.55f;
		inline constexpr int FIELD_DOT_COUNT = ATOM_COUNT;
		inline constexpr float FLAG_WIDTH_RATIO = 1.6f;
		inline constexpr float FLAG_ASPECT_RATIO = 2.0f;
	} // namespace ui_token::tclient::profiles

	// —— 配置（Configs）页 ——
	namespace configs
	{
		inline constexpr ColorRGBA MODIFIED_BG{1.0f, 0.8f, 0.0f, 0.15f};
		inline constexpr float NAME_WIDTH_RATIO = 0.46f;
		inline constexpr float NAME_MIN_WIDTH = 170.0f;
		inline constexpr float NAME_MAX_WIDTH = 320.0f;
		inline constexpr float RESET_MAX_WIDTH = 100.0f;
		inline constexpr float RESET_WIDTH_RATIO = 0.25f;
		inline constexpr float INPUT_WIDTH = 60.0f;
		inline constexpr float COLOR_PICKER_EXTRA_WIDTH = 60.0f;
		// 行内「标签 + 按钮」与标签缩进按行高/行距的倍数。
		inline constexpr float INLINE_BUTTON_SPAN = 2.0f;
		inline constexpr float LABEL_INDENT_SPANS = 2.0f;
		inline constexpr float PREVIEW_MIN_ROWS = 2.0f;
		inline constexpr float PREVIEW_WIDTH_RATIO = 0.52f;
	} // namespace ui_token::tclient::configs

	// —— 战争列表（War list）页 ——
	namespace warlist
	{
		inline constexpr float ACTION_BUTTON_WIDTH = 20.0f;
		inline constexpr float ACTION_BUTTON_HEIGHT = 20.0f;
		inline constexpr float WAR_TYPE_WIDTH_RATIO = 0.32f;
		inline constexpr float WAR_TYPE_TINT_ALPHA = 0.16f;
		inline constexpr float SWATCH_INSET_RATIO = 0.25f;
		inline constexpr float ICON_SIDE_SPAN = 4.0f;
		inline constexpr float BUTTON_GAP_SPANS = 3.0f;
		inline constexpr float TEE_PREVIEW_WIDTH = 25.0f;
		inline constexpr float NAME_ACTIVE_ALPHA = 0.75f;
		inline constexpr float NAME_HOVER_ALPHA = 0.33f;
		inline constexpr float DELETE_MARGIN = 2.0f;
		inline constexpr float BUTTON_SPAN = 2.0f;
		inline constexpr float LABEL_BUTTON_SPAN = 2.0f;
		inline constexpr float TWO_COLUMN_SPAN = 2.0f;
		inline constexpr float TEE_RENDER_OFFSET_X = -1.0f;
		inline constexpr float TEE_RENDER_OFFSET_Y = 2.5f;
		// 文本计划 hash 把字号折进身份：16 = 1/16 像素的量化刻度。
		inline constexpr float PLAN_TEXT_SIZE_SCALE = 16.0f;
		// 行内列宽占比：左标签、候选名、动作按钮组、组名/条目计数、组标签、备注。
		inline constexpr float LABEL_COLUMN_WIDTH_RATIO = 0.36f;
		inline constexpr float CANDIDATE_NAME_WIDTH_RATIO = 0.62f;
		inline constexpr float ACTION_CLUSTER_WIDTH_RATIO = 0.65f;
		inline constexpr float ENTRY_COUNT_WIDTH_RATIO = 0.66f;
		inline constexpr float GROUP_TAG_WIDTH_RATIO = 0.28f;
		inline constexpr float REASON_WIDTH_RATIO = 0.65f;
		// 双列最小宽度按行内图标按钮高度折算：4 个按钮位。
		inline constexpr float INLINE_ROW_ICON_SPANS = 4.0f;
	} // namespace ui_token::tclient::warlist

	// —— 状态栏（Status bar）页 ——
	namespace statusbar
	{
		inline constexpr float PREVIEW_ROW_GAP_COUNT = 2.0f;
		inline constexpr float PREVIEW_MARGIN = 10.0f;
		inline constexpr float WIDE_LAYOUT_MIN_WIDTH = 360.0f;
		inline constexpr float SCHEME_LABEL_MAX_RATIO = 0.28f;
		inline constexpr float SCHEME_LABEL_MIN_ROWS = 5.0f;
		inline constexpr float APPLY_MAX_RATIO = 0.30f;
		inline constexpr float APPLY_MIN_ROWS = 2.5f;
		inline constexpr float APPLY_MIN_RATIO = 0.18f;
		// 整列条目按钮的「撑满」高度（覆盖式背景层用）。
		inline constexpr float FULL_HEIGHT = 10000.0f;
		// 条目交换动画：时长与 ease-out 指数曲线。
		inline constexpr float ITEM_SWAP_SEC = 0.15f;
		inline constexpr float ITEM_SWAP_BASE = 2.0f;
		inline constexpr float ITEM_SWAP_STEEPNESS = 5.0f;
	} // namespace ui_token::tclient::statusbar

	// —— 视觉（Visual）页 ——
	namespace visual
	{
		inline constexpr float TYPE_ICON_SIZE = 18.0f;
		inline constexpr float GRADIENT_PREVIEW_VERTICAL_MARGIN_RATIO = 0.25f;
		inline constexpr float FADE_COMPLETE_EPSILON = 0.999f;
		// Tee 拖尾预览：约四行正文高度，夹在可用范围内。
		inline constexpr float TEE_TRAIL_PREVIEW_HEIGHT_ROWS = 4.0f;
		inline constexpr float TEE_TRAIL_PREVIEW_GAP_ROWS = 3.0f;
		inline constexpr float TEE_TRAIL_PREVIEW_MIN_HEIGHT = 72.0f;
		inline constexpr float TEE_TRAIL_PREVIEW_MAX_HEIGHT = 180.0f;
	} // namespace ui_token::tclient::visual

	// —— 绑定轮盘（Bind wheel）页 ——
	namespace bindwheel
	{
		inline constexpr float TEXT_ROW_HEIGHT_RATIO = 1.5f;
		// 旧版迁移弹窗：左侧来源列表、右侧迁移后预览。
		inline constexpr float MIGRATION_LIST_WIDTH_RATIO = 0.38f;
		inline constexpr float MIGRATION_LIST_MIN_WIDTH_ROWS = 10.0f;
		inline constexpr float MIGRATION_LIST_MAX_WIDTH_RATIO = 0.52f;
		inline constexpr float MIGRATION_HEADER_HEIGHT_ROWS = 3.2f;
		inline constexpr float MIGRATION_TITLE_HEIGHT_ROWS = 1.25f;
		inline constexpr float MIGRATION_INFO_HEIGHT_ROWS = 3.0f;
		inline constexpr float MIGRATION_PREVIEW_RESERVED_ROWS = 3.0f;
		inline constexpr float MIGRATION_EMPTY_TITLE_HEIGHT_ROWS = 2.0f;
		inline constexpr float MIGRATION_BUTTON_WIDTH = 140.0f;
		inline constexpr float MIGRATION_BUTTON_MAX_WIDTH_RATIO = 0.45f;
		inline constexpr float MIGRATION_POPUP_MIN_WIDTH = 760.0f;
		inline constexpr float MIGRATION_POPUP_MIN_HEIGHT = 460.0f;
		inline constexpr float MIGRATION_POPUP_WIDTH_RATIO = 0.62f;
		inline constexpr float MIGRATION_POPUP_HEIGHT_RATIO = 0.68f;
		inline constexpr float MIGRATION_SCREEN_MARGIN = 16.0f;
		// 身份/资源条目的二级选择弹层：宽度按屏幕比例夹在固定区间内。
		inline constexpr float CHOICE_POPUP_WIDTH_RATIO = 0.42f;
		inline constexpr float CHOICE_POPUP_MIN_WIDTH = 420.0f;
		inline constexpr float CHOICE_POPUP_MAX_WIDTH = 620.0f;
		inline constexpr float CHOICE_POPUP_HEIGHT_RATIO = 0.62f;
		inline constexpr float CHOICE_POPUP_MIN_HEIGHT = 360.0f;
		inline constexpr float CHOICE_POPUP_MAX_HEIGHT = 620.0f;
		inline constexpr float CHOICE_POPUP_HALF = 0.5f;
		inline constexpr float CHOICE_POPUP_MARGIN_FACTOR = 2.0f;
		inline constexpr float PROFILE_ROW_HEIGHT_ROWS = 2.2f;
		inline constexpr float ASSET_ROW_HEIGHT_ROWS = 1.8f;
		// 资源二级选择器只保留整高列表，预览改由延迟悬浮提示承担。
		inline constexpr float ASSET_LIST_PADDING_FACTOR = 2.0f;
		// 悬停稳定后再发解码作业；快速扫过列表时不逐行排队。
		inline constexpr float ASSET_PREVIEW_HOVER_DELAY_SECONDS = 0.08f;
		// 无文件可读的 default/blank 资源使用程序化棋盘格占位，避免悬浮预览空一块。
		inline constexpr ColorRGBA ASSET_PLACEHOLDER_DEFAULT_DARK{0.22f, 0.27f, 0.34f, 1.0f};
		inline constexpr ColorRGBA ASSET_PLACEHOLDER_DEFAULT_LIGHT{0.32f, 0.39f, 0.48f, 1.0f};
		inline constexpr ColorRGBA ASSET_PLACEHOLDER_BLANK_DARK{0.20f, 0.21f, 0.24f, 1.0f};
		inline constexpr ColorRGBA ASSET_PLACEHOLDER_BLANK_LIGHT{0.29f, 0.30f, 0.34f, 1.0f};
		inline constexpr float PROFILE_AVATAR_HEIGHT_RATIO = 0.78f;
		inline constexpr float PROFILE_AVATAR_WIDTH_RATIO = 0.28f;
		inline constexpr float PROFILE_AVATAR_Y_OFFSET_RATIO = 0.08f;
		inline constexpr float PROFILE_NAME_HEIGHT_RATIO = 0.56f;
	} // namespace ui_token::tclient::bindwheel

	// —— TClient 容器公共排版 ——
	namespace page
	{
		// 文本包围盒到下一行的基线余量（0.25 字号）。
		inline constexpr float TEXT_BASELINE_DESCENT_RATIO = 0.25f;
		// 卡片内容四周的统一留白。
		inline constexpr float MARGIN = 10.0f;
		// 长标签压缩时的最小字号。
		inline constexpr float MIN_LABEL_FONT_SIZE = 6.0f;
	} // namespace ui_token::tclient::page
} // namespace ui_token::tclient

// 绑定菜单（轮盘 / 计分板式面板）的游戏内叠层几何。面板固定在屏幕正中，
// 并以最大高度约束条目数；轮盘卡片为
// 本体/分身两行资料留出高度，超过单环容量后改用内外双环，而不是无限缩卡。
namespace ui_token::bind_menu
{
	inline constexpr float PANEL_WIDTH_RATIO = 0.56f;
	inline constexpr float PANEL_MIN_WIDTH = 360.0f;
	inline constexpr float PANEL_MAX_WIDTH = 640.0f;
	inline constexpr float PANEL_MAX_HEIGHT = 415.0f;
	inline constexpr float PRACTICE_PANEL_MAX_HEIGHT = 520.0f;
	inline constexpr int PANEL_MAX_VISIBLE_ROWS = 6;
	inline constexpr int PREVIEW_MAX_VISIBLE_ROWS = 5;
	inline constexpr float PREVIEW_HEIGHT_RATIO = 0.68f;
	inline constexpr float PREVIEW_MIN_HEIGHT = 360.0f;
	inline constexpr float PRACTICE_PREVIEW_MIN_HEIGHT = 520.0f;
	inline constexpr float PREVIEW_MAX_HEIGHT = 560.0f;

	inline constexpr float WHEEL_RADIUS_RATIO = 0.42f;
	inline constexpr float WHEEL_SCREEN_RADIUS_RATIO = 0.29f;
	inline constexpr float WHEEL_CARD_WIDTH_RADIUS_RATIO = 0.86f;
	inline constexpr float WHEEL_CARD_WIDTH_ARC_RATIO = 0.84f;
	inline constexpr float WHEEL_CARD_WIDTH_MIN = 92.0f;
	inline constexpr float WHEEL_CARD_WIDTH_MAX = 176.0f;
	inline constexpr float WHEEL_CARD_HEIGHT_ROWS = 2.8f;
	// “选项”列表只放单行标题/基本信息，行高就是列表标准行高；
	// 旧值 2.0 会把单行条目撑成两倍高，选中胶囊上下留白也跟着翻倍。
	inline constexpr float OPTION_ROW_HEIGHT_ROWS = 1.0f;
	// 语录条目在标题下再带一行正文；正文超出由悬浮提示补全。
	inline constexpr float CHAT_OPTION_ROW_HEIGHT_ROWS = 2.0f;
	inline constexpr float PANEL_ROW_HEIGHT_ROWS = 3.0f;
	// 练习菜单条目多，面板改成紧凑多列网格；每格只放单行名称，命令交给悬浮提示。
	inline constexpr float PRACTICE_PANEL_ROW_HEIGHT_ROWS = 1.55f;
	inline constexpr float PRACTICE_PANEL_HEADER_HEIGHT_ROWS = 0.95f;
	inline constexpr float PRACTICE_PANEL_WIDTH_RATIO = 0.92f;
	inline constexpr float PRACTICE_PANEL_WIDE_WIDTH = 420.0f;
	inline constexpr int PRACTICE_PANEL_COLUMNS = 3;
	inline constexpr int PRACTICE_PANEL_WIDE_COLUMNS = 4;
	inline constexpr float ASSET_WHEEL_CARD_HEIGHT_ROWS = 3.2f;
	inline constexpr float ASSET_PANEL_ROW_HEIGHT_ROWS = 3.8f;
	// 资源卡片标题下的分类摘要：最多四行，剩余信息交给悬浮提示。
	inline constexpr float ASSET_SUMMARY_LINE_SPACING_RATIO = 1.18f;
	inline constexpr int ASSET_SUMMARY_MAX_LINES = 4;
	inline constexpr int WHEEL_SINGLE_RING_MAX = 12;
	inline constexpr float WHEEL_INNER_RADIUS_RATIO = 0.60f;
	inline constexpr float WHEEL_INNER_CARD_SCALE = 0.88f;
	inline constexpr float WHEEL_HUB_RADIUS_RATIO = 0.30f;
	inline constexpr float WHEEL_HUB_WIDTH_RADIUS_RATIO = 0.76f;
	inline constexpr float WHEEL_HUB_MIN_WIDTH = 80.0f;
	inline constexpr float WHEEL_ENTER_SCALE = 0.84f;
	inline constexpr float PANEL_ENTER_SCALE = 0.94f;
	inline constexpr int PANEL_SCROLL_ROWS_PER_STEP = 3;
	inline constexpr float IDENTITY_COLUMN_MIN_WIDTH = 220.0f;
	inline constexpr float IDENTITY_AVATAR_WIDTH_RATIO = 0.24f;
	inline constexpr float IDENTITY_AVATAR_HEIGHT_RATIO = 0.86f;
	inline constexpr float IDENTITY_NAME_HEIGHT_RATIO = 0.56f;
	inline constexpr float IDENTITY_COMPACT_AVATAR_HEIGHT_RATIO = 0.46f;
	inline constexpr float IDENTITY_COMPACT_NAME_HEIGHT_RATIO = 0.55f;
} // namespace ui_token::bind_menu

// 游戏内聊天框（滚动条 + 消息气泡）的尺寸。注意单位：聊天视口由
// Graphics()->MapScreen(0, 0, W, 300) 映射，这里的长度都是"聊天逻辑单位"
// （1 单位 ≈ 屏幕高度 / 300），不是 UI 像素。列表滚动条的
// ui_token::list::SCROLLBAR_WIDTH 是 UI 像素，同一个视觉量在两个坐标空间里
// 数值本来就不同，不要互相抄数字；需要跨空间换算时由绘制点按聊天像素尺寸折算。
namespace ui_token::chat
{
	// 聊天行菜单沿用 HUD 配色：面板底取 `ResolveConfiguredHudIslandBackground()` 的动态岛颜色与
	// 不透明度，正文/弱化/选中文字复用 `ui_token::chat::completion`，这里只保留菜单角色派生。
	namespace line_menu
	{
		// 标题栏中性提亮，叠在灵动岛底板上，不另起一套深色底板。
		inline constexpr ColorRGBA HEADER = color::TINT_HUD_CARD;
		// 悬停底沿用 / 命令补全 HUD 的强调色选中底（22% 强调色，悬停档再弱到 65%）。
		inline ColorRGBA Hover(ColorRGBA Accent)
		{
			return Accent.WithAlpha(0.22f).WithMultipliedAlpha(0.65f);
		}
	}

	inline constexpr ColorRGBA TRANSLATION_BUBBLE_TINT{0.78f, 0.86f, 1.0f, 1.0f};
	// 滚动条轨道宽度：旧实现写死 3 单位，这里比它略宽一档，窄屏与高缩放下也抓得住。
	inline constexpr float SCROLLBAR_WIDTH = spacing::XS;
	// 轨道离聊天区边缘的外边距（与旧实现同值）；沿长度方向两端也各让出这一档，
	// 滑块端头不会顶到聊天区上下边缘，整条轨道也不会顶满历史区那么高。
	inline constexpr float SCROLLBAR_MARGIN = spacing::XS * 0.5f;
	// 滑块最短长度：再短就抓不住，与旧实现同一档。
	inline constexpr float SCROLLBAR_MIN_THUMB = spacing::MD;
	// 滑块最长占轨道的比例：内容刚超过一屏时，滑块仍要留出可见行程，
	// 不能几乎铺满整条轨道而看起来没有滚动空间。
	inline constexpr float SCROLLBAR_MAX_THUMB_RATIO = 0.82f;
	// 一档滚轮的基础行数：聊天偏移单位是行，用户调 qm_ui_scroll_step 时
	// 以这里为基准等比缩放。视口上限与最大行数由公共行数解析器兜底。
	inline constexpr int WHEEL_LINES_PER_STEP = 3;
	// 滑块最长占轨道的比例：内容只比一屏多一点时，按「可见/内容」比例算出来的滑块
	// 轨道与滑块的圆角：胶囊端头，和列表覆盖式滚动条同一档（绘制层按短边一半兜底）。
	inline constexpr float SCROLLBAR_RADIUS = radius::PILL;
	// 滑块悬浮/按下放大的预留比例上限：轨道长度方向两端各最多让出这一比例，
	// 加上 ui_token::feedback::HANDLE_PRESS_GROW 的放大后仍完整落在轨道内；

	// 消息气泡单行判定的容差：行高不超过「一行行高」的 1.25 倍就算单行，
	// 留出行距与装饰的余量；超过即按多行处理。
	inline constexpr float BUBBLE_SINGLE_LINE_TOLERANCE = 0.25f;
	// 多行气泡圆角相对「一行行高」的比例：旧实现按字号一半算（≈行高的 0.43），
	// 提一档到 0.6 后比旧观感略圆，又随字号/行高一起缩放——固定像素会让大字号
	// 聊天反而显得更方。
	inline constexpr float BUBBLE_MULTI_LINE_RADIUS_RATIO = 0.6f;

	// 单行气泡圆角 = 行高一半（完整胶囊），不再另外夹取：绘制层本来就把半径
	// 夹在短边一半以内，夹在这里会让单行看起来仍是圆角矩形而不是胶囊。
	inline float BubbleSingleLineRadius(const float LineHeight)
	{
		return std::max(0.0f, LineHeight) * 0.5f;
	}

	// 多行气泡圆角 = 一行行高 × 比例；绘制层仍按短边一半兜底，所以再矮的多行行也不会自交。
	inline float BubbleMultiLineRadius(const float RowHeight)
	{
		return std::max(0.0f, RowHeight) * BUBBLE_MULTI_LINE_RADIUS_RATIO;
	}

	// 单行判定：调用点只回答「行高是多少」，判定阈值只有这一处。
	inline bool BubbleIsSingleLine(const float LineHeight, const float RowHeight)
	{
		return LineHeight <= std::max(0.0f, RowHeight) * (1.0f + BUBBLE_SINGLE_LINE_TOLERANCE);
	}

	// 消息气泡圆角的唯一入口：单行胶囊、多行圆角矩形。
	// LineHeight 是这一行实际占用的高度，RowHeight 是「一行文字」的高度。
	inline float BubbleRadius(const bool SingleLine, const float LineHeight, const float RowHeight)
	{
		return SingleLine ? BubbleSingleLineRadius(LineHeight) : BubbleMultiLineRadius(RowHeight);
	}

	// 聊天输入行：翻译按钮与「全体」前缀块共用同一份行高。单位同样是聊天逻辑单位
	// （1 单位 ≈ 屏幕高度 / 300），不要拿 ui_token::control 的控件高度当参照物。
	// 两条边必须同源：按钮与前缀块各算一次行高，换字号后就会一大一小，又回到
	// 「按钮比文字高半截」的老问题。
	namespace input
	{
		// 行高相对字号多出的一档：相当于上下各半个内边距，让按钮读作「一行控件」
		// 而不是贴着文字的圆点。取值与旧前缀块的「字号 + 4」一致，不改变既有手感。
		inline constexpr float ROW_HEIGHT_EXTRA = 4.0f;
		// 行高下限：小字号时不再跟着缩，保证按钮仍是可点、可辨认的一块。
		inline constexpr float ROW_HEIGHT_MIN = 16.0f;
		// 按钮与右侧文字之间的缝。
		inline constexpr float BUTTON_GAP = 4.0f;
		inline constexpr float ButtonSlotWidth(float Diameter) { return Diameter + BUTTON_GAP; }
		// 按钮描边宽度占直径的比例：圆形图标按钮只需要一圈勾边。
		// 固定 1 单位在 8 单位直径的小圆上就是八分之一，读起来是「粗框」而不是「描边」。
		inline constexpr float BUTTON_BORDER_RATIO = 0.05f;
		// 图标相对内径的内缩比例：图标与圆边之间必须有边距，
		// 否则大图标顶到描边上，看起来像「图标和圆一样高」。
		inline constexpr float ICON_INSET_RATIO = 0.14f;
		// 翻译按钮直径相对输入行行高的比例：外圈比行高小一档，文字行不被按钮撑高。
		inline constexpr float BUTTON_ROW_RATIO = 0.82f;

		// 输入行行高：按钮直径与「全体」前缀块高度都只从这里取。
		inline float RowHeight(const float FontSize)
		{
			return std::max(std::max(0.0f, FontSize) + ROW_HEIGHT_EXTRA, ROW_HEIGHT_MIN);
		}

		// 按钮描边宽度：按直径比例给出，圆变大时描边仍是一圈细边，不会跟着变粗。
		inline float ButtonBorderWidth(const float Diameter)
		{
			return std::max(0.0f, Diameter) * BUTTON_BORDER_RATIO;
		}
	} // namespace input

	// 聊天命令补全单列浮层（聊天逻辑单位；设置页预览按正文字号等比换算）。
	// 面板、行背景与底栏提示共用这一套内边距和圆角，避免调用点各写一份像素值。
	namespace command_hud
	{
		// 面板内容到面板边缘的内边距：左右给行背景留出外圈，上下给标题与底栏留白。
		inline constexpr float PANEL_PADDING_X = spacing::SM;
		inline constexpr float PANEL_PADDING_Y = spacing::SM * 0.75f;
		// 整个浮层面板的圆角：大面板档，与设置卡片同一档，四角在实机上有明确弧度。
		inline constexpr float PANEL_RADIUS = radius::CARD;
		// 标题与首行、末行与底栏之间的缝。
		inline constexpr float HEADER_GAP = spacing::XS;
		inline constexpr float FOOTER_GAP = spacing::XS;
		// 行背景铺满内容区（与聊天行菜单同宽），文字只靠 ROW_TEXT_INSET_X 内缩；
		// 不再在面板内边距之外再叠一层行边距，否则内容整体比右键菜单多缩进一档。
		inline constexpr float ROW_MARGIN_X = 0.0f;
		inline constexpr float ROW_MARGIN_Y = spacing::XS * 0.5f;
		// 行内文字相对行背景边缘的额外内退：与左侧背景内缩叠加，文字不贴胶囊。
		inline constexpr float ROW_TEXT_INSET_X = spacing::SM;
		// 选中行是胶囊：绘制层按短边一半兜底。
		inline constexpr float ROW_RADIUS = radius::PILL;
		// 标题右侧计数占宽与底栏提示字号比例。
		inline constexpr float HEADER_COUNT_WIDTH = 44.0f;
		inline constexpr float FOOTER_FONT_RATIO = 0.68f;
		// 命令使用次数徽标：字号、透明度与命令名之间的间距。
		inline constexpr float USAGE_FONT_RATIO = 0.7f;
		inline constexpr float USAGE_TEXT_ALPHA = 0.85f;
		inline constexpr float USAGE_GAP_EM = 0.5f;
	} // namespace command_hud

	// 聊天补全浮层的文字色令牌。设置卡片与五项独立配色配置都已移除，颜色不再读取
	// qm_console_* 运行期方案；这里冻结旧控制台默认方案（自定义 0x00002C / 0x0000CC /
	// 0x26DFCF）的实际输出值，作为补全浮层唯一的文字配色支点。
	// 面板底统一取动态岛背景色/不透明度，与聊天行菜单保持一致；
	// 选中底仍在 QmChatCompletionAppearance 里取全局强调色，不在本组里重复定义。
	namespace completion
	{
		// 面板描边：背景向正文色混合 18%。
		inline constexpr ColorRGBA PANEL_BORDER{73.0f / 255.0f, 73.0f / 255.0f, 73.0f / 255.0f, 0.80f};
		// 面板投影：面板底色的 40% 透明度。
		inline constexpr ColorRGBA PANEL_SHADOW{44.0f / 255.0f, 44.0f / 255.0f, 44.0f / 255.0f, 0.32f};
		// 正文：旧控制台自定义默认色 0x0000CC。
		inline constexpr ColorRGBA TEXT{204.0f / 255.0f, 204.0f / 255.0f, 204.0f / 255.0f, 1.0f};
		// 弱化正文：正文向背景混合 25%。
		inline constexpr ColorRGBA TEXT_MUTED{164.0f / 255.0f, 164.0f / 255.0f, 164.0f / 255.0f, 1.0f};
		// 选中行文字：旧控制台自定义命令色 0x26DFCF。
		inline constexpr ColorRGBA TEXT_SELECTED{249.0f / 255.0f, 240.0f / 255.0f, 165.0f / 255.0f, 1.0f};
	} // namespace completion

	// 光标上方的单条表情建议。尺寸随输入字号变化，颜色复用聊天补全浮层。
	namespace inline_emoji
	{
		inline constexpr float INITIAL_ALPHA = 0.16f;
		inline constexpr float WORD_SCALE = 0.82f;
		inline constexpr float KEY_SCALE = 0.70f;
		inline constexpr float GAP_EM = 0.45f;
		inline constexpr float PADDING_EM = 0.60f;
		inline constexpr float HEIGHT_EM = 1.85f;
		inline constexpr float KEY_HEIGHT_EM = 1.25f;
	} // namespace inline_emoji

	// 聊天表情补全宫格浮层（聊天逻辑单位，300 虚拟屏高）。
	// 与单列文字型的命令补全分离：按大图宫格呈现表情贴图与短码，不复用窄行高度。
	namespace emoji_hud
	{
		// 默认每行最多列数：16 个内置表情刚好排成 8×2 两满行，宽度贴合默认聊天框、高度停在屏幕下三分之一。
		inline constexpr int MAX_COLUMNS = 8;
		// 视口允许时最多同时展示的行数；超出时启用纵向行滚动并显示右侧细滚动条。
		inline constexpr int MAX_VISIBLE_ROWS = 3;
		// 单个表情图标尺寸范围（聊天逻辑单位）：对齐聊天正文中的表情观感，避免缩成文字行高。
		inline constexpr float EMOJI_SIZE_FONT_RATIO = 2.5f;
		inline constexpr float EMOJI_SIZE_MIN = 18.0f;
		inline constexpr float EMOJI_SIZE_MAX = 24.0f;
		// 表情下方短码标签（如 :ax）字号范围。
		inline constexpr float CODE_FONT_RATIO = 0.56f;
		inline constexpr float CODE_FONT_MIN = 4.2f;
		inline constexpr float CODE_FONT_MAX = 5.8f;
		// 面板标题与计数文字字号。
		inline constexpr float HEADER_FONT_RATIO = 0.68f;
		inline constexpr float HEADER_FONT_MIN = 5.0f;
		inline constexpr float HEADER_FONT_MAX = 6.8f;
		inline constexpr float COUNT_FONT_RATIO = 0.82f;
		// 面板与格子内边距、格间缝隙。
		inline constexpr float PANEL_PADDING_X = 5.0f;
		inline constexpr float PANEL_PADDING_Y = 4.5f;
		inline constexpr float HEADER_PADDING_Y = 3.0f;
		inline constexpr float HEADER_COUNT_WIDTH = 34.0f;
		inline constexpr float DIVIDER_HEIGHT = 0.35f;
		inline constexpr float CELL_PADDING_X = 3.5f;
		inline constexpr float CELL_PADDING_TOP = 3.0f;
		inline constexpr float CELL_PADDING_BOTTOM = 2.0f;
		inline constexpr float CELL_EMOJI_CODE_GAP = 1.5f;
		inline constexpr float CELL_GAP = 2.5f;
		inline constexpr float CELL_RADIUS = 3.2f;
		inline constexpr float CELL_HOVER_GROW = 0.8f;
		inline constexpr float MIN_PANEL_WIDTH = 84.0f;
		// 滚动溢出时右侧细滚动条占位。
		inline constexpr float SCROLLBAR_WIDTH = 2.0f;
		inline constexpr float SCROLLBAR_GAP = 2.5f;
		inline constexpr float SCROLLBAR_MIN_THUMB = 8.0f;
		// 高亮、占位与投影透明度（面板本身颜色仍由 QmChatCompletionAppearance 决定）。
		inline constexpr float HOVER_BG_ALPHA = 0.65f;
		inline constexpr float SELECTED_BORDER_ALPHA = 0.45f;
		inline constexpr float HOVER_BORDER_ALPHA = 0.25f;
		inline constexpr float PLACEHOLDER_BG_ALPHA = 0.14f;
		inline constexpr float PLACEHOLDER_BORDER_ALPHA = 0.22f;
		inline constexpr float SHADOW_NEAR_ALPHA = 0.46f;
		inline constexpr float SHADOW_FAR_ALPHA = 0.28f;
		inline constexpr float SHADOW_NEAR_Y_SCALE = 0.65f;
		inline constexpr float SHADOW_FAR_Y_SCALE = 1.7f;
		// 面板底边与聊天输入行光标之间的纵向间距。
		inline constexpr float ANCHOR_GAP = 2.4f;
		// 面板外观沿用 IME 主题圆角与阴影时的缩放基数。
		inline constexpr float CHROME_SCALE = 0.6f;

		inline float EmojiSize(const float FontSize)
		{
			return std::clamp(FontSize * EMOJI_SIZE_FONT_RATIO, EMOJI_SIZE_MIN, EMOJI_SIZE_MAX);
		}

		inline float CodeFontSize(const float FontSize)
		{
			return std::clamp(FontSize * CODE_FONT_RATIO, CODE_FONT_MIN, CODE_FONT_MAX);
		}

		inline float HeaderFontSize(const float FontSize)
		{
			return std::clamp(FontSize * HEADER_FONT_RATIO, HEADER_FONT_MIN, HEADER_FONT_MAX);
		}
	} // namespace emoji_hud
} // namespace ui_token::chat

// 设置页行类型：每种行只描述「上间距 + 左缩进」两个尺寸事实，全部由既有 spacing
// token 派生。这里只增不删，调用点按类型逐步迁移，未迁移的行保持原样。
namespace ui_token::settings::row
{
	// 一种行的两个尺寸事实：上方间距与左侧缩进；两者都由 spacing 档位派生。
	struct SRowMetrics
	{
		float m_Spacing; // 行上方间距
		float m_Indent; // 左侧缩进
	};

	// 主行：标签 + 控件，行上方一个 SM，不缩进。
	inline constexpr SRowMetrics PRIMARY{spacing::SM, 0.0f};
	// 分组标题行：上方留 LG，与上一组拉开一段，不缩进。
	inline constexpr SRowMetrics GROUP_HEADER{spacing::LG, 0.0f};
	// 子行（第二层内容）：上方只留 XS。整组从属行的左缩进由
	// ui_token::settings::SubRowIndent(BodySize) 按字号推导（2 个 CJK / 约 4 个拉丁字母），
	// 不取这里的固定 spacing 档，避免换字号后缩进看起来忽宽忽窄。
	inline constexpr SRowMetrics SUB{spacing::XS, spacing::MD};
	// 分隔行：上下对称留 SM，画一条细分隔线。
	inline constexpr SRowMetrics DIVIDER{spacing::SM, 0.0f};
	// 折叠行（可展开分区标题）：与主行同档间距，不缩进。
	inline constexpr SRowMetrics FOLD{spacing::SM, 0.0f};
	// 注释行（说明、脚注）：上方 XS、左侧缩进 MD，紧贴它所说明的那一行。
	inline constexpr SRowMetrics NOTE{spacing::XS, spacing::MD};

	// 行的类型枚举：调用点用类型名表达意图，不直接挑尺寸，避免同一行在不同卡片里数值漂移。
	enum class EType
	{
		PRIMARY,
		GROUP_HEADER,
		SUB,
		DIVIDER,
		FOLD,
		NOTE,
	};

	// 按行类型取尺寸事实的唯一入口；未知类型退回 PRIMARY，调用点不用再判空。
	constexpr SRowMetrics Of(const EType Type)
	{
		switch(Type)
		{
		case EType::PRIMARY: return PRIMARY;
		case EType::GROUP_HEADER: return GROUP_HEADER;
		case EType::SUB: return SUB;
		case EType::DIVIDER: return DIVIDER;
		case EType::FOLD: return FOLD;
		case EType::NOTE: return NOTE;
		}
		return PRIMARY;
	}
} // namespace ui_token::settings::row

// 沿用既有二级面板数值，集中管理不同内容用途，接入组件时不重新定尺寸。
// 二级面板是浮在设置页之上的一层小面板（滚动条、库面板、新闻、更新提示），
// 尺寸比设置页更紧凑：字号 7.5、边距 3，全部按二级面板自己的比例走，不跟页面对齐。
namespace ui_token::secondary_panel
{
	// 正文字号：二级面板的基准字，其余尺寸由它派生。
	inline constexpr float BODY_SIZE = 7.5f;
	// 面板四周内边距。
	inline constexpr float MARGIN = 3.0f;
	// 标题行高度。
	inline constexpr float TITLE_HEIGHT = 16.0f;
	// 普通行高度：标签 + 控件的容器高度。
	inline constexpr float ROW_HEIGHT = 16.0f;
	// 纯标签行高度：只有一行字、没有控件时用它。
	inline constexpr float LABEL_HEIGHT = 11.0f;
	// 下拉框高度：与行高同档，视觉上不凸出。
	inline constexpr float DROPDOWN_HEIGHT = 18.0f;
	// 相邻元素之间的通用间距。
	inline constexpr float GAP = 4.0f;
	// 开关轨道宽度（二级面板的紧凑档）。
	inline constexpr float SWITCH_WIDTH = 30.0f;
	// 开关轨道高度。
	inline constexpr float SWITCH_HEIGHT = 16.0f;
	// 库面板默认宽度。
	inline constexpr float LIBRARY_WIDTH = 780.0f;
	// 库面板默认高度。
	inline constexpr float LIBRARY_HEIGHT = 470.0f;
	// 库面板高度占视口的比例：小窗口下按比例收缩，不顶满屏幕。
	inline constexpr float LIBRARY_VIEWPORT_FRACTION = 0.74f;
	// 新闻面板宽度。
	inline constexpr float NEWS_WIDTH = 820.0f;
	// 新闻面板底部动作按钮高度。
	inline constexpr float NEWS_ACTION_HEIGHT = 26.0f;
	inline constexpr float UPDATE_WIDTH = 600.0f;
	// 更新提示动作行的行高系数：行高 = 正文 × 2.4，两行文字加按钮刚好放下。
	inline constexpr float UPDATE_ACTION_LINE_FACTOR = 2.4f;
} // namespace ui_token::secondary_panel

// 首次启动欢迎页：引导卡片比二级面板字号大一档，尺寸仍按未缩放 UI 单位声明，
// 颜色、圆角、通用间距与控件底座复用全局 token。
namespace ui_token::first_launch
{
	inline constexpr float CARD_MAX_WIDTH = 660.0f;
	inline constexpr float BASE_VIEWPORT_HEIGHT = 560.0f;
	inline constexpr float MIN_UI_SCALE = 0.25f;
	inline constexpr float VIEWPORT_MARGIN = spacing::MD;
	inline constexpr float CARD_PADDING = spacing::XL + 2.0f;
	inline constexpr float TITLE_FONT_SIZE = 25.0f;
	inline constexpr float BODY_FONT_SIZE = 15.0f;
	inline constexpr float SMALL_FONT_SIZE = 13.0f;
	inline constexpr float LABEL_FONT_SIZE = 14.0f;
	inline constexpr float CONTROL_HEIGHT = 36.0f;
	inline constexpr float BUTTON_HEIGHT = 32.0f;
	inline constexpr float BUTTON_MIN_WIDTH = 150.0f;
	inline constexpr float BUTTON_GAP = spacing::SM;
	inline constexpr float TITLE_GAP = spacing::LG;
	inline constexpr float BLOCK_GAP = spacing::MD;
	inline constexpr float SECTION_GAP = spacing::LG;
	inline constexpr float FOOTER_GAP = spacing::LG + spacing::XS;
	inline constexpr float HINT_PADDING = spacing::MD;
	inline constexpr float TIP_ACCENT_WIDTH = 3.0f;
	inline constexpr float TIP_ACCENT_INSET = 2.0f;
	inline constexpr float LABEL_COLUMN_WIDTH = 96.0f;
	inline constexpr float LABEL_GAP = spacing::MD;
	inline constexpr float NAME_FIELD_MIN_WIDTH = 190.0f;
	inline constexpr float TOGGLE_GAP = spacing::MD;
	inline constexpr float TOGGLE_HEIGHT = 24.0f;
	inline constexpr float LINE_HEIGHT_RATIO = 1.3f;
	inline constexpr float LINE_SPACING_RATIO = 0.45f;
} // namespace ui_token::first_launch

// 新手引导遮罩：聚光目标周围压暗，说明卡片按目标空间自动避让；尺寸按未缩放 UI 单位声明。
namespace ui_token::onboarding
{
	inline constexpr float CARD_MAX_WIDTH = 400.0f;
	inline constexpr float BASE_VIEWPORT_HEIGHT = 560.0f;
	inline constexpr float MIN_UI_SCALE = 0.35f;
	inline constexpr float VIEWPORT_MARGIN = spacing::MD;
	inline constexpr float CARD_PADDING = spacing::LG;
	inline constexpr float TITLE_FONT_SIZE = 20.0f;
	inline constexpr float BODY_FONT_SIZE = 14.0f;
	inline constexpr float SMALL_FONT_SIZE = 12.0f;
	inline constexpr float BUTTON_HEIGHT = 32.0f;
	inline constexpr float BUTTON_GAP = spacing::SM;
	inline constexpr float HEADER_GAP = spacing::XS;
	inline constexpr float TITLE_GAP = spacing::SM;
	inline constexpr float BODY_GAP = spacing::MD;
	inline constexpr float CARD_GAP = spacing::MD;
	inline constexpr float TARGET_PADDING = spacing::SM;
	inline constexpr float HIGHLIGHT_BORDER_WIDTH = 2.0f;
	inline constexpr float CLOSE_BUTTON_SIZE = 24.0f;
	inline constexpr float LINE_HEIGHT_RATIO = 1.3f;
	inline constexpr float LINE_SPACING_RATIO = 0.45f;
} // namespace ui_token::onboarding

// 服务器信息页的键值行：三行信息（版本 / 游戏模式 / 延迟）与收藏 / 暴露 IP
// 开关行共用同一套行高与行距，步长只在这里定义，调用点不再各写 15 / 18 / 2。
// 右侧服务器筛选面板：行高、组间距与胶囊网格的度量集中在这里，
// 底部快捷条与筛选面板共用同一套密度，避免两处各写 18 / 24 / 26。
namespace ui_token::server_filter
{
	// 一行键值的高度（标签 + 值）。
	inline constexpr float LINE_HEIGHT = 16.0f;
	// 相邻键值行之间的间距。
	inline constexpr float LINE_SPACING = 3.0f;
	// 面板正文字号。
	inline constexpr float BODY_FONT_SIZE = 12.0f;
	// 两个筛选分区之间的间距。
	inline constexpr float SECTION_GAP = 6.0f;
	// 分区标题不再比正文大一档：面板里的层级由「主/次文本色 + 分区间距」承担，
	// 字号只保留正文一档（实机反馈：分区标题明显大于正文，看起来不像同一套排版）。
	// 需要更大号的场合请用 ui_token::font::TITLE（卡片标题），不要在这里造放大系数。
	inline constexpr float SECTION_TITLE_SCALE = 1.0f;
	// 胶囊最小宽度按内容分档：星标档位短，模式名长。给错成 6 会让一行塞满 10 个胶囊，
	// 每个都只剩省略号。
	// 星标一类短标签的最小宽度。
	inline constexpr float CHIP_STAR_MIN_WIDTH = 40.0f;
	// 模式名一类长标签的最小宽度（仅在未指定每行个数时参与反推）。
	inline constexpr float CHIP_LABEL_MIN_WIDTH = 68.0f;
	// 模式分组固定每行四格：两列时格子太宽、文字与胶囊两端之间留出一大片空，
	// 扫读时反而看不出这是一组可多选的标签。四格正好铺满右侧面板的宽度。
	inline constexpr int CHIP_LABEL_PER_ROW = 4;
	// 胶囊内文字左右内边距相对字号的比例：格子变窄后文字不再顶到胶囊端头，
	// 但比例压得比按钮小，四格一行时中文短标签仍能完整显示。
	inline constexpr float CHIP_TEXT_INSET_RATIO = 0.45f;
	// 筛选面板单行控件高度：地址过滤输入框与筛选胶囊共用这一档，
	// 输入框不再比按钮矮一截。
	inline constexpr float CONTROL_HEIGHT = 20.0f;
	// 相邻胶囊之间的间距。
	inline constexpr float CHIP_GAP = 4.0f;
	// FilterChip 是筛选胶囊与设置页二选一胶囊的唯一绘制入口，字号随该组统一。
	inline constexpr float CHIP_FONT_SIZE = 11.0f;
	// 胶囊字号下限：窄窗口压缩时不再继续变小，否则胶囊里只剩省略号。
	inline constexpr float CHIP_MIN_FONT_SIZE = 9.0f;
	// 分区之间分隔条所占的高度。
	inline constexpr float DIVIDER_HEIGHT = 2.0f;
	// 分隔线本身的粗细。
	inline constexpr float DIVIDER_THICKNESS = 1.0f;
	// 分隔线左右内缩相对宽度的比例（10%）。
	inline constexpr float DIVIDER_INSET_RATIO = 0.1f;
	// 分隔线左右内缩的上限，宽面板下不再继续内缩。
	inline constexpr float DIVIDER_INSET_MAX = 16.0f;
} // namespace ui_token::server_filter

// 状态栏（TClient 状态栏卡片与其预览）的角色色：底轨、条目底、条目标签的常态与选中态。
// 这是一组「同一组件内部的角色」，不是给用户逐项自定义的配色；改外观只改这一处，
// 卡片与实机状态栏共用同一份值。数值保持既有观感，仅从卡片里的裸字面量搬进来。
namespace ui_token::status_bar
{
	// 底轨：状态条底板，压在卡片表面上的一层暗色。
	inline constexpr ColorRGBA TRACK{0.0f, 0.0f, 0.0f, 0.5f};
	// 条目底：每个状态项自己的浅色胶囊，比底轨亮一档才分得出来。
	inline constexpr ColorRGBA ITEM_FILL{1.0f, 1.0f, 1.0f, 0.15f};
	// 条目标签的常态色。
	inline constexpr ColorRGBA ITEM_LABEL{1.0f, 1.0f, 1.0f, 0.5f};
	// 条目标签的选中态：唯一一处红色，表示「这一项正在被拖动/选中」。
	inline constexpr ColorRGBA ITEM_LABEL_SELECTED{1.0f, 0.35f, 0.35f, 0.75f};
	// 底轨与条目共用的圆角：小菜单档，和列表行/胶囊同一族。
	inline constexpr float RADIUS = radius::SMALL_MENU;
} // namespace ui_token::status_bar

// 远程控制台的组件角色色：与本地控制台区分的是“远程”这一状态，
// 不是另一套可配置主题。取莫奈式的灰紫/玫红，保持低饱和、偏画布的观感；
// 文字仍走全局文字色，保证日志在深色底上的可读性。
namespace ui_token::console_remote
{
	// 远程背板：灰调玫紫，压在模糊后的底层画面上。
	inline constexpr ColorRGBA BACKGROUND{0.42f, 0.25f, 0.33f, 0.92f};
	// 顶栏/页脚背板与描边：比背板深一档的茄紫。
	inline constexpr ColorRGBA BORDER{0.23f, 0.12f, 0.19f, 0.95f};
	// 面板投影：带一点紫的极暗色，不直接用纯黑。
	inline constexpr ColorRGBA SHADOW{0.05f, 0.02f, 0.06f, 0.45f};
} // namespace ui_token::console_remote

// 服务器信息页的字号曾经被删过一次（当时走设置页派生链），结果是标题 32、正文 20
// 又变成硬编码在渲染函数里，实机又大又密。现在恢复为「只放字号与列宽」的命名空间：
// 行距、段落缝仍来自设置页派生链，本命名空间只负责这一页自己的字号标尺。

// 确认弹窗（删除、覆盖、退出确认）的尺寸档：宽度按内容在上下限之间自适应，
// 标题与按钮各自固定高度，保证不同长度的提示文案排版一致。
namespace ui_token::assets_editor
{
	inline constexpr float BORDER_WIDTH = 1.0f;
	// 画布内部角色色，随贴图表达透明度与槽位状态。
	inline constexpr ColorRGBA CHECKER_DARK{0.12f, 0.13f, 0.15f, 1.0f};
	inline constexpr ColorRGBA CHECKER_LIGHT{0.18f, 0.19f, 0.21f, 1.0f};
	inline constexpr ColorRGBA SLOT{1.0f, 1.0f, 1.0f, 0.24f};
	inline constexpr ColorRGBA GRID{1.0f, 1.0f, 1.0f, 0.14f};
	inline constexpr auto HOVER = feedback::ACTIVE_BORDER;
	inline constexpr auto SELECTED = color::BORDER_FOCUS;
	inline constexpr auto DROP_VALID = color::SUCCESS;
	inline constexpr auto DROP_INVALID = color::DANGER;
	inline constexpr auto GHOST = color::SURFACE_ELEVATED;
}

// 投影偏移标尺：三档高度对应三种「离页面多远」。
// 页面主标题：设置页顶部的「设置」与工作区标题（收藏地图 / 地图游玩历史 / 本地存档）
// 共用一档。字号单独成档，不再借用 ui_token::font 的正文/大标题档，
// 否则标题会随正文标尺一起被改小（曾经确实被改成 16 的「大标题」）。
namespace ui_token::page_title
{
	// 标题字号（未缩放）：比正文大一档以上，与卡片标题区分开。
	inline constexpr float FONT_SIZE = 20.0f;
	// 标题行高：标题条的高度，图标与文字都在这一行里居中。
	inline constexpr float HEIGHT = 38.0f;
	// 前置图标尺寸与图标到文字的间距。
	inline constexpr float ICON_SIZE = 20.0f;
	inline constexpr float ICON_GAP = 6.0f;
	// 图标的视觉下沉量：字形有内部留白，纯按矩形居中时图标会显得偏高，
	// 标题「图标 + 文字」的重心因此不稳。按字号比例给一点点下沉。
	inline constexpr float ICON_Y_OFFSET = 1.5f;

	// 「图标 + 文字」是一个整体：文字若单独按整行居中、图标再挂到它左边，
	// 组的重心会偏左 (图标宽 + 缝)/2。这里一次算出两个矩形，保证组中心 == 行中心。
	//
	// 文字矩形按**测量到的自然宽度**给，不裁到「行宽 - 图标 - 缝」：裁窄等于让
	// 渲染器在字间断行。行宽真的不够时整组居中溢出到两侧空白，字号与单行都不变——
	// 这是硬要求，宁可溢出也不要折行。
	struct STitleGroupLayout
	{
		CUIRect m_Icon;
		CUIRect m_Text;
	};
	inline STitleGroupLayout ResolveTitleGroup(const CUIRect &Row, const float TextWidth)
	{
		const float Width = std::max(0.0f, TextWidth);
		const float GroupWidth = ICON_SIZE + ICON_GAP + Width;
		const float GroupX = Row.x + (Row.w - GroupWidth) * 0.5f;
		STitleGroupLayout Layout{};
		Layout.m_Icon = CUIRect{GroupX, Row.y + (Row.h - ICON_SIZE) * 0.5f + ICON_Y_OFFSET, ICON_SIZE, ICON_SIZE};
		Layout.m_Text = CUIRect{GroupX + ICON_SIZE + ICON_GAP, Row.y, Width, Row.h};
		return Layout;
	}

} // namespace ui_token::page_title

// 面板间距：页面级面板之间、面板与内容之间只用这两档。
// 服务器列表是基准（面板间距 8、面板内边距 10），回放/截图浏览器与设置页壳层跟它对齐。
namespace ui_token::panel
{
	// 两个面板之间的缝：列表与工具箱、内容与底部操作条、设置页左右两栏。
	inline constexpr float GAP = 8.0f;
	// 面板内边距：内容到面板四边。
	inline constexpr float PADDING = 10.0f;
	// 面板外距：面板外缘到窗口/内容区边缘（四边同一档，含底部）。
	// 与 GAP / PADDING 分开命名：数值可以相同（都是 8），语义不同——GAP 是两块
	// 面板之间的缝，PADDING 是内容到壳，MARGIN 是壳到窗口。分开后任一档单独调整
	// 都不会牵动另外两处。
	inline constexpr float MARGIN = 8.0f;
	// 游戏内大面板的表面压暗比例：计分板、投票 HUD 与绑定菜单都从界面表面色乘这一档，
	// 保证两块半透明面板叠在画面上时是同一深度，而不是一个实色、一个玻璃色。
	inline constexpr float SURFACE_COLOR_SCALE = 0.16f;
} // namespace ui_token::panel

// 服务器信息页（游戏内「服务器信息」页）的排版档：标题、字段正文、标签列宽与行高。
// 原先标题 32、正文 20 全是硬编码并乘卡片缩放，实机上又大又密；收成一组后
// 「服务器信息」「游戏信息」两张卡与下方地图标签、公告共用同一套字号。
namespace ui_token::server_info
{
	// 卡片大标题。
	inline constexpr float TITLE_SIZE = 26.0f;
	// 字段正文（标签与值同一档）。
	inline constexpr float BODY_SIZE = 15.0f;
	// 标题与副标题之间的留白。
	inline constexpr float TITLE_GAP = 4.0f;
	// 副标题（服务器名）与第一条字段之间的留白：只留一档行距，不再额外空出一整行。
	inline constexpr float NAME_GAP = 6.0f;
	// 字段行高 = 正文字号 × 该比例：字号缩小后仍要留出行间呼吸，避免密排。
	inline constexpr float ROW_HEIGHT_RATIO = 1.5f;
	// 标签列宽（地址 / 延迟 / 版本 / 密码 / 社区 / 地图备注 / 收藏开关）。
	// 整页只认这一档：备注行与开关行不再各自带一套列宽、行高或额外间隔，
	// 否则同一张卡里会出现「上面三行紧、下面三行松」。
	inline constexpr float LABEL_WIDTH = 104.0f;
	// 卡片圆角：与设置卡片同一族。
	inline constexpr float CARD_RADIUS = radius::MENU;
	// 地图标签面板：标题行高、刷新图标边长、标题与列表的缝、底部分区高度、
	// 列表与底部之间的一档缝、建议标签说明文字占宽。
	inline constexpr float TAGS_HEADER_HEIGHT = 26.0f;
	inline constexpr float TAGS_ICON_SIZE = 22.0f;
	inline constexpr float TAGS_HEADER_GAP = 8.0f;
	inline constexpr float TAGS_FOOTER_HEIGHT = 90.0f;
	inline constexpr float TAGS_LIST_GAP = 5.0f;
	inline constexpr float TAGS_PRESET_LABEL_WIDTH = 78.0f;
	inline constexpr float TAGS_PRESET_ROW_HEIGHT = 22.0f;
	// 预置标签按钮宽与提交按钮宽（两者都是「短文字胶囊」，按内容上限给固定宽）。
	inline constexpr float TAGS_PRESET_BUTTON_WIDTH = 60.0f;
	inline constexpr float TAGS_SUBMIT_WIDTH = 70.0f;
	// 标签行里的微型动作按钮（+ 加标签、× 删标签）：边长与标签胶囊同高（ui_tag::HEIGHT），
	// 两颗按钮因此视觉等大。以前 + 写 14、× 写 12，同一行里一个大一个小。
	inline constexpr float TAGS_ACTION_SIZE = 16.0f;
} // namespace ui_token::server_info

// 服务器信息页公告（MOTD）的排版档：公告里常用 Unicode 框线字符画方框，
// 按普通文本排版时字距会把横线切成一节一节（实机看起来像竹子有节），
// 框线行因此改走「一格一字形、字间距为 0」的等宽推进。这些档位就是那条路径
// 的全部数值来源，格宽与行高由字体实测（见 QmMotdLayout.h），不在此写死。
namespace ui_token::motd
{
	// 排版设计基准尺寸：公告块按这个宽高比算缩放，尺寸改这里而不是散在渲染函数里。
	inline constexpr float DESIGN_WIDTH = 180.0f;
	inline constexpr float DESIGN_HEIGHT = 53.0f;
	// 段标题行高相对正文字号的倍率，以及标题与正文之间的一档缝。
	inline constexpr float TITLE_HEIGHT_RATIO = 2.0f;
	inline constexpr float TITLE_GAP = 5.0f;
	// 框线行每个排版 token 最多发多少个字形：整行一次发完会在长公告下形成单帧尖刺，
	// 这里给一个上限，剩余字形留到下一帧继续。
	inline constexpr int BOX_GLYPHS_PER_STEP = 12;
	// 公告正文字号（未缩放）：与「服务器信息 / 游戏信息」正文同一档，
	// 公告不再比上面两张卡更大。公告栏绘制时再乘卡片缩放。
	inline constexpr float FONT_SIZE = server_info::BODY_SIZE;
	// 行距相对行高的比例：公告是多行长文，行与行之间要留出比单行标签更松的空。
	inline constexpr float LINE_SPACING_RATIO = 1.28f;
	// 超宽框线行的推进压缩下限：低于该比例笔画会互相吞掉，宁可截断可见字数。
	inline constexpr float BOX_CELL_MIN_RATIO = 0.5f;
} // namespace ui_token::motd

// 只给偏移量，颜色用 color::SURFACE_SHADOW，绘制层按偏移方向铺一层模糊底。
namespace ui_token::elevation
{
	// 低层：贴合页面的卡片、行，几乎只有一道下沿阴影。
	inline constexpr float SHADOW_X_LOW = 1.0f;
	inline constexpr float SHADOW_Y_LOW = 1.0f;
	// 中层：悬浮菜单、下拉列表，阴影稍远一点。
	inline constexpr float SHADOW_X_MED = 1.5f;
	inline constexpr float SHADOW_Y_MED = 2.0f;
	// 高层：模态弹窗、拖拽中的卡片，阴影最远，读作浮在最上面。
	inline constexpr float SHADOW_X_HIGH = 3.0f;
	inline constexpr float SHADOW_Y_HIGH = 6.0f;
} // namespace ui_token::elevation

// 界面字号标尺（未缩放）。层级只有标题、正文、小字三段，其余都是派生档。
// 需要跟视口缩放的场合请用 ui_token::control::BodySizeFromScale 或
// SSettingsContentMetrics，不要在这里乘系数。
namespace ui_token::font
{
	// 大标题：页面主标题、空状态引导语。
	inline constexpr float HEADLINE_LG = 16.0f;
	// 标题：分区标题、卡片标题（设置卡片统一用这一档）。
	inline constexpr float HEADLINE = 14.0f;
	// 大号标题：卡片主标题、弹窗标题的放大档。
	inline constexpr float TITLE = 18.0f;
	// 正文：设置项标签、说明文字、输入内容。
	inline constexpr float BODY = 12.0f;
	// 小字：副标题、辅助信息、气泡正文。
	inline constexpr float SMALL = 10.0f;
	// 注脚：极短的状态提示，与 SMALL 同数值但语义独立，便于以后单独调整。
	inline constexpr float CAPTION = 10.0f;
	// 最小提示字：角标、单位、极次要信息。
	inline constexpr float TIP = 9.0f;
} // namespace ui_token::font

// 两种弹窗的尺寸使用未缩放的 UI 单位。
namespace ui_token::confirm_dialog
{
	inline constexpr float MIN_WIDTH = 300.0f;
	inline constexpr float MAX_WIDTH = 400.0f;
	inline constexpr float FONT_SIZE = font::BODY;
	inline constexpr float LINE_SPACING = spacing::XS;
	inline constexpr float LINE_SPACING_RATIO = LINE_SPACING / FONT_SIZE;
	inline constexpr float PADDING = spacing::LG;
	inline constexpr float VIEWPORT_MARGIN = spacing::LG;
	inline constexpr float TITLE_FONT_SIZE = font::HEADLINE_LG;
	inline constexpr float TITLE_HEIGHT = 24.0f;
	inline constexpr float TITLE_GAP = spacing::MD;
	inline constexpr float LABEL_GAP = spacing::XL;
	inline constexpr float BUTTON_HEIGHT = 28.0f;
	inline constexpr float BUTTON_SPACING = spacing::SM;
	inline constexpr float BUTTON_PADDING = spacing::SM;
	inline constexpr float BUTTON_MIN_FONT_SIZE = font::SMALL;
	inline constexpr float BUTTON_TEXT_CONTRAST = 4.5f;
} // namespace ui_token::confirm_dialog

namespace ui_token::popconfirm
{
	inline constexpr float MIN_WIDTH = 128.0f;
	inline constexpr float MAX_WIDTH = 240.0f;
	inline constexpr float FONT_SIZE = font::BODY;
	inline constexpr float LINE_SPACING = FONT_SIZE * confirm_dialog::LINE_SPACING_RATIO;
	inline constexpr float PADDING = spacing::SM;
	inline constexpr float LABEL_GAP = spacing::XS;
	inline constexpr float BUTTON_HEIGHT = 22.0f;
	inline constexpr float BUTTON_SPACING = spacing::SM;
	inline constexpr float BUTTON_PADDING = spacing::XS;
	inline constexpr float BUTTON_MIN_FONT_SIZE = font::SMALL;
	inline constexpr float ANCHOR_GAP = 6.0f;
	inline constexpr float VIEWPORT_MARGIN = spacing::XS;
} // namespace ui_token::popconfirm

// 玩家页（ESC 菜单「玩家」== PAGE_PLAYERS）的左右两栏与右侧玩家信息卡。
// 卡内分区固定为「头部（皮肤/名字/国家）→ 操作胶囊 → 图标复制 → 状态 → 玩家信息细节」，
// 分区高度、分区之间的缝、图标按钮边长与列表行度量都在这里；调用点只选档位。
// 这是一组「同一张卡片内部的分区尺寸」，不新增玩家可配置项。
namespace ui_token::player_card
{
	// 左右两栏的最小宽度：窄于它就把信息卡堆到列表下方，避免两栏都挤成细条。
	inline constexpr float SIDE_BY_SIDE_MIN_WIDTH = 640.0f;
	// 右栏（信息卡）的宽度上限与占宽比例：卡片再宽也只是「一排操作」，不横向铺满整页。
	inline constexpr float CARD_MAX_WIDTH = 340.0f;
	inline constexpr float CARD_WIDTH_RATIO = 0.46f;
	// 堆叠布局时信息卡占内容区的高度比例。
	inline constexpr float STACK_CARD_HEIGHT_RATIO = 0.52f;
	// 列表与信息卡之间的缝：直接用页面级面板间距，两栏与其它页面读起来是同一条缝。
	inline constexpr float LIST_CARD_GAP = panel::GAP;
	// 玩家列表是网格卡片（与皮肤列表同一种读法）：每格最小宽度、格高、格间缝与格内头像边长。
	// 玩家瓦片按皮肤列表那种小卡：头像 + 两行文字 + 右侧/右上动作图标，
	// 因此比纯文字格宽一档，高度容纳两行文字。
	inline constexpr float TILE_MIN_WIDTH = 260.0f;
	inline constexpr float TILE_HEIGHT = 64.0f;
	// 瓦片内动作图标边长：比整行卡的小一档，五枚才排得下。
	inline constexpr float TILE_ICON_SIZE = 18.0f;
	inline constexpr float TILE_GAP = spacing::SM;
	inline constexpr float TILE_AVATAR_SIZE = 36.0f;
	// 顶部一行：搜索框与在线人数占的固定宽度。
	inline constexpr float SEARCH_WIDTH = 260.0f;
	inline constexpr float COUNT_WIDTH = 96.0f;

	// 信息卡四周内边距与圆角。
	inline constexpr float PADDING = spacing::SM;
	inline constexpr float RADIUS = radius::BASE;
	// 卡内两个分区之间的缝（头部、操作区、图标行、状态区、细节区之间）。
	inline constexpr float SECTION_GAP = spacing::SM;
	// 头部：头像方形、名字/战队两行的行高、右侧国家旗高度（宽度按 2:1 反推）。
	inline constexpr float HEADER_HEIGHT = 44.0f;
	inline constexpr float HEADER_AVATAR_SIZE = 36.0f;
	inline constexpr float HEADER_NAME_HEIGHT = 18.0f;
	inline constexpr float HEADER_FLAG_HEIGHT = 13.0f;
	inline constexpr float HEADER_FLAG_ASPECT = 2.0f;
	// 操作区：胶囊按钮两列网格，行高与行内缝隙。
	inline constexpr int ACTION_COLUMNS = 2;
	inline constexpr int ACTION_COUNT = 5;
	inline constexpr float ACTION_HEIGHT = 22.0f;
	inline constexpr float ACTION_GAP = spacing::XS;
	// 图标复制区：正方形图标按钮的边长、缝隙与个数。
	inline constexpr int ICON_COUNT = 3;
	inline constexpr float ICON_BUTTON_SIZE = 22.0f;
	inline constexpr float ICON_BUTTON_GAP = spacing::XS;
	// 卡片右上角动作图标行的行高：与图标边长同一档（好友列表卡片的动作图标也是这个尺寸）。
	inline constexpr float SHOWCASE_ICON_SIZE = ICON_BUTTON_SIZE;
	// 状态区（在线 / 旁观 / 加入）：行高与状态之间留出的空。
	inline constexpr float STATUS_HEIGHT = 16.0f;
	inline constexpr float STATUS_GAP = spacing::MD;
	// 细节区（玩家信息）：标签列宽、行高与字号。
	inline constexpr float DETAIL_LABEL_WIDTH = 56.0f;
	inline constexpr float DETAIL_ROW_HEIGHT = 16.0f;
	inline constexpr float DETAIL_FONT_SIZE = font::SMALL;
	// 次级文字相对表面前景的透明度：与 color::TEXT_SECONDARY 同档，
	// 但用于「由表面推导出的前景色」，所以只能乘在 Ink 上，不能直接换成固定白色。
	inline constexpr float TEXT_MUTED_ALPHA = 0.72f;
	// 国家旗相对表面前景的透明度：略淡一档，不抢名字的注意力。
	inline constexpr float FLAG_ALPHA = 0.8f;
	// 列表行：行高、头像方形边长、行尾好友标记占宽、名字行高。
	inline constexpr float LIST_ROW_HEIGHT = 36.0f;
	inline constexpr float LIST_AVATAR_SIZE = 32.0f;
	inline constexpr float LIST_BADGE_WIDTH = 22.0f;
	inline constexpr float LIST_NAME_HEIGHT = 19.0f;
	// 页面搜索框高度：与筛选胶囊同高，两条并排读作一行。
	inline constexpr float SEARCH_HEIGHT = 24.0f;
	// 复制成功的轻提示停留时长（秒）：足够读完「已复制」，又不挡下一步操作。
	inline constexpr float COPY_TOAST_SECONDS = 1.4f;
} // namespace ui_token::player_card

// 气泡（tooltip）的唯一尺寸来源。设置页的紧凑小字气泡就是全局标准，服务器列表、
// 好友列表等普通气泡不再各用一套更大的字号/内边距；行距由文字引擎按同一字号
// 推导，并额外留一档轻薄行距，避免多行资源详情挤成一整块。
namespace ui_token::tooltip
{
	// 阅读字号，与设置页小字同一档。
	inline constexpr float FONT_SIZE = font::SMALL;
	// 相对于 FONT_SIZE 的比例：内边距 0.3 字高、外边距 0.4 字高、圆角 0.3 字高。
	inline constexpr float PADDING = 3.0f;
	// 气泡与锚点/屏幕边缘的外边距：一个气泡离目标多远。
	inline constexpr float MARGIN = 4.0f;
	// 气泡圆角：小圆角，读作贴在目标旁边而不是浮窗。
	inline constexpr float RADIUS = 3.0f;
	// 多行正文的额外行距：只拉大行与行之间的缝，不改变字号与单行高度。
	inline constexpr float LINE_SPACING = 1.0f;
	// 默认阅读宽度上限；设置页与普通页面共用同一档，窄视口按比例收窄。
	inline constexpr float MAX_WIDTH = 300.0f;

	// 气泡内预览图：按自然比例缩放到阅读宽度附近，小图允许适度放大但设下限，
	// 同时限制屏幕占比，避免大图把提示推出可视区域。
	inline constexpr float PREVIEW_MAX_WIDTH = 300.0f;
	inline constexpr float PREVIEW_MIN_WIDTH = 64.0f;
	inline constexpr float PREVIEW_MAX_SCREEN_WIDTH_RATIO = 0.42f;
	inline constexpr float PREVIEW_MAX_SCREEN_HEIGHT_RATIO = 0.42f;
	inline constexpr float PREVIEW_GAP = 4.0f;
	// 气泡实际最多画到阅读宽度，1024 已足够且能避免把 4K 素材整张留在显存。
	inline constexpr int PREVIEW_TEXTURE_MAX_SIZE = 1024;
} // namespace ui_token::tooltip

// HUD 基础字号按 300 逻辑高度定义：辅助信息、正文、重点数值、关键提示。
namespace ui_token::hud::font
{
	// 辅助信息：坐标、FPS 一类角标，最小一档。
	inline constexpr float CAPTION = 6.0f;
	inline constexpr EFontPreset DEBUG_PRESET = EFontPreset::DEFAULT_FONT;
	inline constexpr float DEBUG_TEXT_REFERENCE_WIDTH = 400.0f;

	// 以 HUD 的 300 单位高度为基准，像素图表和菜单也使用同一档实际字号。
	inline float DebugSize(float Width, float Height)
	{
		const float Scale = Height / 300.0f;
		return CAPTION * std::clamp(Width / DEBUG_TEXT_REFERENCE_WIDTH, 0.65f * Scale, Scale);
	}
	// 正文：HUD 面板里成行的说明与数值标签。
	inline constexpr float BODY = 8.0f;
	// 标题：HUD 面板标题、区域名。
	inline constexpr float TITLE = 10.0f;
	// 重点数值：需要一眼读到的数字（速度、时间、计数）。
	inline constexpr float EMPHASIS = 12.0f;
} // namespace ui_token::hud::font

namespace ui_token::hud::debug_graph
{
	inline constexpr float WIDTH = 256.0f;
	inline constexpr float PADDING = spacing::SM;
	inline constexpr float SUMMARY_HEIGHT = ui_token::font::TITLE + spacing::XS;
	inline constexpr float NETWORK_HEIGHT = ui_token::font::BODY + spacing::XS;
	inline constexpr float GRAPH_HEIGHT = 32.0f;
	inline constexpr float HEIGHT = 2.0f * PADDING + SUMMARY_HEIGHT + NETWORK_HEIGHT + spacing::XS + GRAPH_HEIGHT;
	inline constexpr int BAR_COUNT = 96;
	inline constexpr float FRAME_BUDGET_MS = 1000.0f / 60.0f;
	inline constexpr float GRAPH_MAX_MS = 2.0f * FRAME_BUDGET_MS;
	inline constexpr float GUIDE_HEIGHT = 1.0f;
	inline constexpr float GUIDE_ALPHA = 0.30f;
} // namespace ui_token::hud::debug_graph

// 计分板右侧的音量刻度共用面板前景色，亮度区分已调音量、剩余刻度和当前位置。
namespace ui_token::scoreboard_volume
{
	inline constexpr float LABEL_HEIGHT = spacing::LG;
	inline constexpr float LABEL_SIZE = font::SMALL;
	inline constexpr int TICK_COUNT = 23;
	inline constexpr float TICK_WIDTH = 8.0f;
	inline constexpr float TICK_HEIGHT = 2.0f;
	inline constexpr float MARKER_WIDTH = 15.0f;
	inline constexpr float MARKER_HEIGHT = 3.0f;
	inline constexpr float DRAG_EXTENSION = 7.0f;
	inline constexpr float HOVER_LIFT = 0.35f;
	inline constexpr float WAVE_RADIUS = 5.0f; // 以刻度间距为单位。
	inline constexpr float LIT_ALPHA = 0.84f;
	inline constexpr float REST_ALPHA = 0.30f;
} // namespace ui_token::scoreboard_volume

// 投票 HUD 与计分板内投票共用同一套排版：常规与计分板内只改变锚点，不改变行序、
// 字号、圆角或底色来源；旧版小 HUD 只缩小面板和信息密度，不改变配色族。底色统一
// 由 ResolveConfiguredInterfaceSurface() 从界面表面配置解析，与计分板保持同一份。
namespace ui_token::vote_hud
{
	// 常规面板宽度。计分板内投票始终使用这一档，不受 qm_mini_vote_hud 影响。
	inline constexpr float PANEL_WIDTH = 320.0f;
	inline constexpr float PANEL_HEIGHT = 60.0f;
	// 旧小投票 HUD 的紧凑几何：保留原来的信息密度，不再套用完整面板的 320×60。
	inline constexpr float MINI_PANEL_WIDTH = 70.0f;
	inline constexpr float MINI_PANEL_HEIGHT = 35.0f;
	inline constexpr float MINI_PADDING = 3.0f;
	inline constexpr float MINI_DESCRIPTION_HEIGHT = 6.0f;
	inline constexpr float MINI_DESCRIPTION_GAP = 2.0f;
	inline constexpr float MINI_REASON_HEIGHT = 5.0f;
	inline constexpr float MINI_REASON_GAP = 2.0f;
	inline constexpr float MINI_TIME_HEIGHT = 4.0f;
	inline constexpr float MINI_TIME_GAP = 2.0f;
	inline constexpr float MINI_SPINNER_SIZE = 3.0f;
	inline constexpr float MINI_SPINNER_GAP = 1.0f;
	inline constexpr float MINI_BARS_HEIGHT = 2.0f;
	inline constexpr float MINI_BARS_GAP = 1.0f;
	inline constexpr float MINI_ACTION_GAP = 4.0f;
	inline constexpr float MINI_DESCRIPTION_FONT_SIZE = 6.0f;
	inline constexpr float MINI_REASON_FONT_SIZE = 4.5f;
	inline constexpr float MINI_TIME_FONT_SIZE = 3.5f;
	inline constexpr float MINI_ACTION_FONT_SIZE = 4.5f;
	// 面板与屏幕边缘、计分板之间的安全距离。
	inline constexpr float SCREEN_MARGIN = 6.0f;
	inline constexpr float PANEL_GAP = 6.0f;
	// 面板内边距与四行内容的高度。剩余高度全部留给两颗投票按钮。
	inline constexpr float PADDING = 5.0f;
	inline constexpr float HEADER_HEIGHT = 10.0f;
	inline constexpr float HEADER_GAP = 2.0f;
	inline constexpr float REASON_HEIGHT = 9.0f;
	inline constexpr float REASON_GAP = 3.0f;
	inline constexpr float BARS_HEIGHT = 4.0f;
	inline constexpr float BARS_GAP = 3.0f;
	inline constexpr float BUTTON_GAP = 5.0f;
	// 标题（投票内容）与说明行的字号；按钮沿用标题字号。
	inline constexpr float TITLE_FONT_SIZE = 9.0f;
	inline constexpr float REASON_FONT_SIZE = 8.0f;
	inline constexpr float TIME_WIDTH_RATIO = 0.4f;
	inline constexpr float TIME_GAP = 5.0f;
	inline constexpr float BUTTON_TEXT_INSET = 3.0f;
	// 与计分板主面板同一档圆角。
	inline constexpr float RADIUS = radius::CARD;
	// 紧凑面板只有 35 高，沿用 14 会读成胶囊；按同一「圆角 / 面板高 ≈ 23%」
	// 比例取 BASE，和完整面板的视觉圆角一致。
	inline constexpr float MINI_RADIUS = radius::BASE;
} // namespace ui_token::vote_hud

// 输入法（IME）候选面板：跟随系统输入法浮在光标下方的小面板。
// 全部尺寸都是「基准值 × SCALE」，改整体大小只动 SCALE，不要逐项改数字。
// 面板有明暗两套配色：跟随界面（浅色界面用 LIGHT 族），无 _LIGHT/_DARK 后缀的别名
// 是当前的默认档，接入主题时改成另一族即可，调用点不用分支。
namespace ui_token::ime
{
	// 全局缩放：面板所有尺寸都乘它，改这一处等于整体放大/缩小。
	inline constexpr float SCALE = 0.68f;
	// 面板底（浅色界面）：接近不透明的白。
	inline constexpr ColorRGBA PANEL_BG_LIGHT{1.0f, 1.0f, 1.0f, 0.96f};
	// 面板底（深色界面）：接近不透明的深灰。
	inline constexpr ColorRGBA PANEL_BG_DARK{0.110f, 0.110f, 0.118f, 0.96f};
	// 面板描边（浅色）：极淡的黑边，只勾出边界。
	inline constexpr ColorRGBA PANEL_BORDER_LIGHT{0.0f, 0.0f, 0.0f, 0.08f};
	// 面板描边（深色）：淡白边。
	inline constexpr ColorRGBA PANEL_BORDER_DARK{1.0f, 1.0f, 1.0f, 0.10f};
	// 面板投影（浅色）：浅色面板需要阴影才离得开页面。
	inline constexpr ColorRGBA PANEL_SHADOW_LIGHT{0.0f, 0.0f, 0.0f, 0.16f};
	// 面板投影（深色）：深色面板本身够沉，不再加阴影。
	inline constexpr ColorRGBA PANEL_SHADOW_DARK{0.0f, 0.0f, 0.0f, 0.0f};
	// 编码中（未上屏）文字的背景（浅色）。
	inline constexpr ColorRGBA COMPOSITION_BG_LIGHT{1.0f, 1.0f, 1.0f, 0.18f};
	// 编码中文字的背景（深色）。
	inline constexpr ColorRGBA COMPOSITION_BG_DARK{1.0f, 1.0f, 1.0f, 0.03f};
	// 编码中文字里被选区的底色：系统蓝，两套主题共用。
	inline constexpr ColorRGBA COMPOSITION_SELECTION{0.0f, 0.478f, 1.0f, 0.18f};
	// 编码中文字的下划线（浅色）。
	inline constexpr ColorRGBA COMPOSITION_UNDERLINE_LIGHT{0.05f, 0.06f, 0.08f, 0.18f};
	// 编码中文字的下划线（深色）。
	inline constexpr ColorRGBA COMPOSITION_UNDERLINE_DARK{1.0f, 1.0f, 1.0f, 0.16f};
	// 候选词选中项的背景（浅色）：系统蓝压淡。
	inline constexpr ColorRGBA SELECTED_BG_LIGHT{0.0f, 0.478f, 1.0f, 0.22f};
	// 候选词选中项的背景（深色）：稍亮一档，避免在深底上糊掉。
	inline constexpr ColorRGBA SELECTED_BG_DARK{0.26f, 0.55f, 1.0f, 0.28f};
	// 正文文字（浅色界面）：近黑。
	inline constexpr ColorRGBA TEXT_LIGHT{0.055f, 0.065f, 0.08f, 0.98f};
	// 正文文字（深色界面）：近白。
	inline constexpr ColorRGBA TEXT_DARK{1.0f, 1.0f, 1.0f, 0.96f};
	// 弱化文字（浅色）：候选序号、页码一类。
	inline constexpr ColorRGBA TEXT_MUTED_LIGHT{0.08f, 0.09f, 0.11f, 0.52f};
	// 弱化文字（深色）。
	inline constexpr ColorRGBA TEXT_MUTED_DARK{0.557f, 0.557f, 0.580f, 0.56f};
	// 选中候选词的文字（浅色）。
	inline constexpr ColorRGBA TEXT_SELECTED_LIGHT{0.0f, 0.32f, 0.74f, 1.0f};
	// 选中候选词的文字（深色）。
	inline constexpr ColorRGBA TEXT_SELECTED_DARK{0.184f, 0.502f, 0.929f, 1.0f};
	// 当前默认档（浅色）：换成另一族时只改下面九个别名，调用点无需分支。
	inline constexpr ColorRGBA PANEL_BG = PANEL_BG_LIGHT;
	// 以下十二个别名成组切换明暗族，逐条含义见上面同名的 _LIGHT/_DARK 项。
	inline constexpr ColorRGBA PANEL_BORDER = PANEL_BORDER_LIGHT;
	inline constexpr ColorRGBA PANEL_SHADOW = PANEL_SHADOW_LIGHT;
	inline constexpr ColorRGBA COMPOSITION_BG = COMPOSITION_BG_LIGHT;
	inline constexpr ColorRGBA COMPOSITION_UNDERLINE = COMPOSITION_UNDERLINE_LIGHT;
	inline constexpr ColorRGBA SELECTED_BG = SELECTED_BG_LIGHT;
	inline constexpr ColorRGBA TEXT = TEXT_LIGHT;
	inline constexpr ColorRGBA TEXT_MUTED = TEXT_MUTED_LIGHT;
	inline constexpr ColorRGBA TEXT_SELECTED = TEXT_SELECTED_LIGHT;
	// 编码中（拼音串）的字号，比候选词小一档。
	inline constexpr float FONT_COMPOSITION = 7.2f * SCALE;
	// 候选词字号：面板里最大的一档字。
	inline constexpr float FONT_CANDIDATE = 8.1f * SCALE;
	// 面板左右内边距。
	inline constexpr float PADDING_X = 4.6f * SCALE;
	// 面板上下内边距。
	inline constexpr float PADDING_Y = 2.6f * SCALE;
	// 编码行与候选行之间的间距。
	inline constexpr float ROW_GAP = 1.4f * SCALE;
	// 候选行高度：一行候选词的容器高度。
	inline constexpr float ROW_HEIGHT = 14.0f * SCALE;
	// 编码行高度：比候选行矮一档。
	inline constexpr float COMPOSITION_ROW_HEIGHT = 11.8f * SCALE;
	// 候选序号占用的宽度。
	inline constexpr float NUM_WIDTH = 5.5f * SCALE;
	// 面板最小宽度：只有一两个单字候选时不缩成一小块。
	inline constexpr float MIN_WIDTH = 72.0f * SCALE;
	// 面板最大宽度：候选再多也不横向铺满屏幕，超出走换行。
	inline constexpr float MAX_WIDTH = 360.0f * SCALE;
	// 面板圆角。
	inline constexpr float RADIUS = 8.2f * SCALE;
	// 基准屏高：面板纵向定位按它算比例，不随实际窗口高变化。
	inline constexpr float SCREEN_HEIGHT = 300.0f;
	// 面板与光标/屏幕边缘的安全外边距。
	inline constexpr float SCREEN_MARGIN = 4.0f;
	// 投影横向偏移：IME 阴影只往下投，横向不偏。
	inline constexpr float SHADOW_X = 0.0f;
	// 投影纵向偏移：往下露一道，读作浮在文字之上。
	inline constexpr float SHADOW_Y = 2.0f * SCALE;
	// 描边宽度（内缩）：描边画在面板内侧，不额外撑大面积；加粗到约 2 物理像素档才看得出边框。
	inline constexpr float BORDER_INSET = 0.9f * SCALE;
	// 编码行文字的左右内边距。
	inline constexpr float COMPOSITION_TEXT_PADDING_X = 4.6f * SCALE;
	// 候选序号与候选词之间的间距。
	inline constexpr float CANDIDATE_NUM_PADDING_X = 3.6f * SCALE;
	// 候选词之间的间距。
	inline constexpr float CANDIDATE_GAP = 7.0f * SCALE;
	// 单个候选词的左右内边距。
	inline constexpr float CANDIDATE_PADDING_X = 5.6f * SCALE;
	// 选中候选词比未选中再宽出的一档内边距：选中块看起来更「饱满」。
	inline constexpr float SELECTED_PADDING_X = 6.2f * SCALE;
	// 文字安全区的左右内缩：给描边与圆角让位，文字不会压到边上。
	inline constexpr float TEXT_SAFE_PADDING_X = 1.8f * SCALE;
	// 文字安全区的上下内缩。
	inline constexpr float TEXT_SAFE_PADDING_Y = 2.4f * SCALE;
	// 候选行尾部（翻页箭头、剩余标记）占用的宽度。
	inline constexpr float TRAILING_WIDTH = 20.0f * SCALE;
	// 单条候选词允许的最大文字宽度：超长候选词截断，避免一条撑满整行。
	inline constexpr float MAX_CANDIDATE_TEXT_WIDTH = 1000.0f;
} // namespace ui_token::ime

// 输入光标（caret）组件内部角色：竖线/下划线的线宽、方块宽度兜底比例与圆角。
// 这里是同一组件内部的形态档位，不是给玩家逐项自定义的配色：颜色取当前文字色与描边色。
// 线宽按物理像素给出，调用点只提供「一个物理像素对应多少世界单位」，换分辨率不改变粗细。
namespace ui_token::text_caret
{
	// 竖线与下划线的线宽（物理像素）：两像素，与既有光标观感一致。
	inline constexpr float THICKNESS_PX = 2.0f;
	// 竖线与下划线的圆角（物理像素）：半个线宽，端头读作胶囊。
	inline constexpr float RADIUS_PX = 1.0f;
	// 方块圆角（物理像素）：方形光标也保留一点圆角，压在深色底上不显生硬。
	inline constexpr float BLOCK_RADIUS_PX = 1.5f;
	// 方块与下划线在没有字符格宽时的兜底宽度：按字号的比例给出，三种样式都有确定宽度。
	inline constexpr float WIDTH_RATIO = 0.6f;
	// 光标外描边宽度（物理像素）：让光标压在任意底色和字形上都读得清。
	inline constexpr float OUTLINE_PX = 1.0f;
	// 描边相对笔画的最小比例：笔画细时光标仍是「一圈边」，不会只剩一条实心线。
	inline constexpr float OUTLINE_RATIO = 0.35f;
} // namespace ui_token::text_caret

// 动效令牌：界面所有过渡的时长、曲线与弹簧参数。按「节奏分级」组织——
// 同一档交互用同一套时长，跨页面拖动感受一致；不要为单个控件新造一条时长。
// 每个 SUiAnimTransition 同时带 duration 与 easing，需要弹簧时带 m_Spring（ζ 决定回弹）。
namespace ui_token::progress_ring
{
	inline constexpr float BUSY_FRACTION = 0.75f;
	inline constexpr float TRACK_ALPHA = 0.35f;
	inline constexpr float OUTER_RADIUS = 0.5f;
	inline constexpr float INNER_RATIO = 0.75f;
}

namespace ui_token::motion
{
	inline constexpr int64_t PROGRESS_RING_PERIOD_NS = 666'666'667;
	// 菜单反馈使用独立的语义时长，避免通用预设改变交互节奏。
	// 悬停淡入/淡出：最短的一档，鼠标扫过时不做拖尾。
	inline constexpr SUiAnimTransition HOVER_FADE{.m_DurationSec = 0.12f, .m_Easing = EEasing::EASE_OUT_QUART};
	// 按下缩放：比悬停更短，按下要「立刻」有反馈。
	inline constexpr SUiAnimTransition PRESS_SCALE{.m_DurationSec = 0.08f, .m_Easing = EEasing::EASE_OUT_QUART};
	// 模态弹窗的淡入轨道：只负责透明度，走渲染帧（已按 1/20 s 截断）。
	// 弹簧带一点回弹（ζ 由 m_Spring 决定），缩放从同一条轨道取参数。
	// 开合/生命周期另由 MODAL_PRESENCE 走逻辑步，两条轨道互不影响。
	inline constexpr SUiAnimTransition MODAL_FADE_SCALE{
		.m_DurationSec = 0.20f,
		.m_Easing = EEasing::EASE_OUT_QUART,
		.m_Spring = {1.0f, 400.0f, 40.0f, 0.001f, 0.01f},
	};
	// 模态弹窗开合状态：在场/退场窗口按 UI 逻辑步推进（120 Hz），
	// 长帧只影响视觉淡入，不会让开合判定跳步。
	inline constexpr SUiAnimTransition MODAL_PRESENCE{
		.m_DurationSec = 0.20f,
		.m_Easing = EEasing::EASE_OUT_QUART,
		.m_Clock = EUiAnimClock::LOGIC,
	};
	// 页面切换横向滑入：整页位移，比局部反馈长一档才看得出方向。
	inline constexpr SUiAnimTransition PAGE_SLIDE{.m_DurationSec = 0.22f, .m_Easing = EEasing::EASE_OUT_QUART, .m_Clock = EUiAnimClock::LOGIC};
	// 页签内容切换：只淡入内容区，不位移整页。
	inline constexpr SUiAnimTransition TAB_SWITCH{.m_DurationSec = 0.16f, .m_Easing = EEasing::EASE_OUT_QUART, .m_Clock = EUiAnimClock::LOGIC};
	// 内容离场：加速离开（ease-in 二次曲线），与入场的缓出互补；
	// 同属逻辑步，和下一次 TAB_SWITCH 入场衔接不跳拍。
	inline constexpr SUiAnimTransition EXIT{.m_DurationSec = 0.14f, .m_Easing = EEasing::EASE_IN, .m_Clock = EUiAnimClock::LOGIC};
	// 导航滑块出现／消失：比普通悬停反馈长一档，配合由小到大的缩放才读得出「长出来」，
	// 0.12 秒的纯淡入在整页切换的同一帧里几乎看不见。
	inline constexpr SUiAnimTransition NAVIGATION_APPEAR{.m_DurationSec = 0.26f, .m_Easing = EEasing::EASE_OUT_QUART};
	// 输入框焦点环：与悬停同一档，焦点进出不做更慢的动画。
	inline constexpr const SUiAnimTransition &INPUT_FOCUS_RING = HOVER_FADE;
	// 提示条（toast）滑入：位移 + 淡入，弹簧沿用模态弹窗那一套。
	inline constexpr SUiAnimTransition TOAST_SLIDE{
		.m_DurationSec = 0.22f,
		.m_Easing = EEasing::EASE_OUT_QUART,
		.m_Spring = MODAL_FADE_SCALE.m_Spring,
	};
	// 气泡（tooltip）淡入淡出：与悬停同档，鼠标停住即出现。
	inline constexpr SUiAnimTransition TOOLTIP_FADE{.m_DurationSec = 0.12f, .m_Easing = EEasing::EASE_OUT_QUART};
	// 导航滑块专用：切换 Tab / 分段时带速度续接地滑过去（ζ≈0.93）。
	inline constexpr SUiSpringConfig NAVIGATION_SPRING{1.0f, 500.0f, 42.0f, 0.05f, 0.4f};
	// 开关拨动保留轻微过冲；按压形变与光晕走独立的短补间。
	inline constexpr SUiSpringConfig TOGGLE_SPRING{1.0f, 600.0f, 39.0f, 0.01f, 0.05f};
	inline constexpr SUiAnimTransition TOGGLE_PRESS{.m_DurationSec = 0.15f, .m_Easing = EEasing::EASE_OUT_QUART};
	// 卡片重排：拖拽落位后卡片互相让位，刚度高一点让整列同时归位。
	inline constexpr SUiSpringConfig CARD_REORDER{1.0f, 900.0f, 48.0f, 0.01f, 0.05f};
	// 离散滑条专用：档位切换时旋钮与填充带阻尼滑过去（ζ≈0.70），悬停/拖动只放大旋钮不改色。
	inline constexpr SUiSpringConfig SLIDER_SPRING{1.0f, 340.0f, 26.0f, 0.01f, 0.05f};
	// 滑条旋钮自身的跟手弹簧：刚度比 SLIDER_SPRING 高，拖动时不掉队。
	inline constexpr SUiSpringConfig SLIDER_KNOB_SPRING{1.0f, 520.0f, 26.0f, 0.01f, 0.05f};

	// 弹窗与下拉菜单展开时保留轻微回弹，透明度轨道由后端强制临界阻尼。
	inline constexpr SUiSpringConfig POPUP_OPEN_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.24f, 0.86f);
		Spring.m_RestEpsilon = 0.002f;
		Spring.m_RestVelocity = 0.01f;
		return Spring;
	}();
	inline constexpr SUiSpringConfig POPUP_CLOSE_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.18f, 1.0f);
		Spring.m_RestEpsilon = 0.002f;
		Spring.m_RestVelocity = 0.01f;
		return Spring;
	}();
	// Tooltip 跨锚点移动时，位置和尺寸继承当前速度。
	inline constexpr SUiSpringConfig TOOLTIP_MOVE_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.18f, 0.90f);
		Spring.m_RestEpsilon = 0.25f;
		Spring.m_RestVelocity = 1.5f;
		return Spring;
	}();
	// 设置卡片宽窄切换和列重排共用布局弹簧。
	inline constexpr SUiSpringConfig CARD_LAYOUT_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.24f, 0.90f);
		Spring.m_RestEpsilon = 0.25f;
		Spring.m_RestVelocity = 1.5f;
		return Spring;
	}();
	// 开关从属行展开时保留轻微弹性，收起时使用临界阻尼。
	inline constexpr SUiSpringConfig ROW_REVEAL_OPEN_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.22f, 0.92f);
		Spring.m_RestEpsilon = 0.002f;
		Spring.m_RestVelocity = 0.01f;
		return Spring;
	}();
	inline constexpr SUiSpringConfig ROW_REVEAL_REDUCED_SPRING = [] {
		auto Spring = SUiSpringConfig::FromResponse(0.14f, 1.0f);
		Spring.m_RestEpsilon = 0.002f;
		Spring.m_RestVelocity = 0.01f;
		return Spring;
	}();
	inline constexpr SUiSpringConfig ROW_REVEAL_CLOSE_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.16f, 1.0f);
		Spring.m_RestEpsilon = 0.002f;
		Spring.m_RestVelocity = 0.01f;
		return Spring;
	}();
	// 绑定轮盘快速开合时沿用当前径向缩放速度。
	inline constexpr SUiSpringConfig BIND_WHEEL_OPEN_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.24f, 0.80f);
		Spring.m_RestEpsilon = 0.003f;
		Spring.m_RestVelocity = 0.02f;
		return Spring;
	}();
	inline constexpr SUiSpringConfig BIND_WHEEL_CLOSE_SPRING = [] {
		SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.15f, 1.0f);
		Spring.m_RestEpsilon = 0.003f;
		Spring.m_RestVelocity = 0.02f;
		return Spring;
	}();

	// 保留旧弹窗时长令牌供固定时长过渡使用。
	inline constexpr float POPUP_OPEN_SEC = 0.18f;
	inline constexpr float POPUP_CLOSE_SEC = 0.16f;

	// 语义化动静节奏标尺（onetake 呼吸感与分级规约）：
	// 1. 竞技快击（Combat/Twitch）：≤80ms，临界阻尼，0 过冲，无拖泥带水
	inline constexpr SUiAnimTransition TWITCH_SNAP{.m_DurationSec = 0.06f, .m_Easing = EEasing::EASE_OUT_QUART};
	inline constexpr SUiSpringConfig TWITCH_SPRING{1.0f, 1000.0f, 63.0f, 0.01f, 0.05f}; // ζ≈1.0 临界阻尼

	// 2. 交互级（Interactive）：120ms~180ms，高响应轻微回弹
	inline constexpr SUiAnimTransition INTERACTION_POP{.m_DurationSec = 0.14f, .m_Easing = EEasing::EASE_OUT_QUART};

	// 3. 通告/展示级（Presentation）：~0.20s 入场 → 2.5s 静止定格 → 0.10s 快速收折
	inline constexpr float PRESENTATION_HOLD_TIME = 2.5f;
	inline constexpr SUiAnimTransition PRESENTATION_COLLAPSE{.m_DurationSec = 0.10f, .m_Easing = EEasing::EASE_OUT_QUART};

	// 4. 保留 Tooltip 的旧补间预设，跨锚点移动使用 TOOLTIP_MOVE_SPRING。
	inline constexpr SUiAnimTransition TOOLTIP_MOVE{.m_DurationSec = 0.16f, .m_Easing = EEasing::EASE_OUT_QUART};

	// 5. 列表同步入场：整列共用一条淡入轨道，不逐行错开、不位移。
	// 逐行波浪（14ms 行距 + 上浮）会让长列表底部迟到且刷新/筛选后反复重播显得拖沓，
	// 通用列表统一收敛为同步淡入（见 QmListEntryFade），方向感由页面/TAB 横滑承担。
	// 求值器保持无状态流逝时间模型——虚拟化行随滚动进出视口不单独计时。
	// 交互控件驱动的显隐（折叠区展开、开关多出来的参数行）不能沿用列表入场的
	// smoothstep：那条曲线前后都慢，前两帧几乎不动，读作「点了没反应」。这里用
	// 更短时长 + ease-out（起步立刻见效、收尾平滑），手感才跟手。
	// 折叠区展开时长。
	inline constexpr float INTERACTIVE_REVEAL_SEC = 0.14f;
	// 同上，动效等级为「减弱」时用的一档。
	inline constexpr float INTERACTIVE_REVEAL_SEC_REDUCED = 0.09f;

	// 列表整列淡入：ease-out 起步立刻见效、收尾平滑，「整列一起出现」。
	inline constexpr SUiAnimTransition LIST_ENTRY_FADE{.m_DurationSec = 0.20f, .m_Easing = EEasing::EASE_OUT};
	// 列表整列淡入（减弱动效档）。
	inline constexpr SUiAnimTransition LIST_ENTRY_FADE_REDUCED{.m_DurationSec = 0.10f, .m_Easing = EEasing::EASE_OUT};
	// 资源卡片预览贴图就绪后的淡入（smoothstep）：与文字淡入同为「内容就绪才出场」。
	inline constexpr SUiAnimTransition ASSETS_CARD_APPEAR_FADE{.m_DurationSec = 0.25f, .m_Easing = EEasing::EASE_IN_OUT};
	inline constexpr SUiAnimTransition ASSETS_CARD_APPEAR_FADE_REDUCED{.m_DurationSec = 0.15f, .m_Easing = EEasing::EASE_IN_OUT};

	// 输入光标闪烁：所有输入框共用同一条周期与占空比。相位只由绝对时间推导，
	// 组件不保存跨帧起点，所以并排的两个输入框不会各闪各的。
	inline constexpr float CARET_BLINK_PERIOD_SEC = 1.0f;
	// 一个周期内可见的比例：0.5 表示亮半周期、灭半周期。
	inline constexpr float CARET_BLINK_DUTY = 0.5f;
	// 文本切换过渡：同一位置从旧文本换到新文本时的交叉淡化 + 轻微上浮。
	// 用于规则详情、选项预览等「选中项换了，文字也跟着换」的场合。
	inline constexpr SUiAnimTransition TEXT_SWAP{.m_DurationSec = 0.18f, .m_Easing = EEasing::EASE_OUT_QUART};

	// 语义别名：调用点按「哪个控件」取，不必记具体是哪条时长。
	// 按钮悬停：与 HOVER_FADE 同一条曲线，按控件命名方便调用点取用。
	inline constexpr const SUiAnimTransition &BTN_HOVER = HOVER_FADE;
	// 按钮按下：与 PRESS_SCALE 同一条曲线。
	inline constexpr const SUiAnimTransition &BTN_PRESS = PRESS_SCALE;
	// 模态弹窗入场：与 MODAL_FADE_SCALE 同一条曲线。
	inline constexpr const SUiAnimTransition &MODAL_IN = MODAL_FADE_SCALE;
	// 开关拨动：与 TOGGLE_SPRING 同一条弹簧。
	inline constexpr const SUiSpringConfig &TOGGLE = TOGGLE_SPRING;
} // namespace ui_token::motion

namespace ui_token::text_swap
{
	// 旧文本向上退场、新文本从下方归位的距离；减弱动效档减半。
	inline constexpr float SLIDE = 6.0f;
	inline constexpr float SLIDE_REDUCED = 3.0f;
} // namespace ui_token::text_swap

// 覆盖式滚动条的出现/消失复用菜单悬停反馈的时长与曲线：同一档节奏，不再新开一套。
// 放在 motion 之后是因为 token 引用声明顺序，语义仍属于列表。
namespace ui_token::list
{
	// 滚动条淡入/淡出的过渡：直接引用悬停反馈，滚动条与按钮同一档节奏。
	inline constexpr const SUiAnimTransition &SCROLLBAR_FADE = motion::HOVER_FADE;
} // namespace ui_token::list

// 按键绑定编辑器的键盘、悬浮面板和连线。
// 独立于设置页卡片的桌面级紧凑字阶与玻璃态表面令牌，不与设置页共用大号控件尺度。
namespace ui_token::bind_studio
{
	// 紧凑工作室字阶（面向 ~600 虚拟屏高：显著小于设置页的 12/14/16 档）。
	inline constexpr float FONT_TITLE = 10.0f;
	inline constexpr float FONT_BODY = 9.0f;
	inline constexpr float FONT_SMALL = 8.0f;

	inline constexpr float PANEL_GAP = 6.0f;
	inline constexpr float CHIP_GAP = 3.0f;
	inline constexpr float ROW_GAP = 5.0f;

	// 空键用暗灰描边，已绑定键用灰白实心，选中键使用主题色。
	inline constexpr float CONTROL_SCALE_2D = 1.18f;
	inline constexpr float MARGIN_2D = 12.0f;
	inline constexpr float HEADER_HEIGHT_2D = 24.0f;
	inline constexpr float MODEL_WIDTH_2D = 312.0f;
	inline constexpr float CFG_WIDTH = 60.0f;
	inline constexpr float INSPECTOR_WIDTH_2D = 264.0f;
	inline constexpr float INSPECTOR_HEIGHT_2D = 288.0f;
	inline constexpr float GRIP_HEIGHT = 15.0f;
	inline constexpr float GRIP_WIDTH = 32.0f;
	inline constexpr float PANEL_FALLBACK_ALPHA = 0.96f;
	// 键面/底板颜色由 ResolveConfiguredTextColor / ResolveConfiguredControlSurface 派生，
	// 不再在 bind_studio 里保留一套硬编码深蓝配色。
	inline constexpr float KEYCAP_IDLE_STROKE_PX = 1.2f;

	// 以键距为景深单位，换配列或缩放窗口后仍看得清当前键和相邻的一圈。
	inline constexpr float FOCUS_ZOOM_2D = 1.62f;
	inline constexpr float FOCUS_PITCH_2D = 0.56f;
	inline constexpr float FOCUS_ROLL_2D = 0.12f;
	inline constexpr float FOCUS_CLEAR_2D = 1.10f;
	inline constexpr float FOCUS_FEATHER_2D = 3.1f;
	// 三条轨道都用临界阻尼。相比整块键盘的推拉，平移和清晰区更快跟上指针。
	inline constexpr SUiSpringConfig CAMERA_ZOOM_2D = SUiSpringConfig::FromResponse(0.24f, 1.0f);
	inline constexpr SUiSpringConfig CAMERA_PAN_2D = SUiSpringConfig::FromResponse(0.12f, 1.0f);
	inline constexpr SUiSpringConfig FOCUS_MOVE_2D = SUiSpringConfig::FromResponse(0.10f, 1.0f);

	inline constexpr float TEMPORARY_KEY_SIZE = 38.0f;
	inline constexpr float TAB_HEIGHT = 22.0f;
	inline constexpr float ROW_HEIGHT = 16.0f;
	inline constexpr float INPUT_HEIGHT = 22.0f;
	inline constexpr float LIST_ROW_HEIGHT = 24.0f;
	inline constexpr float BUTTON_HEIGHT = 20.0f;
	inline constexpr float BADGE_HEIGHT = 13.0f;
	inline constexpr float COMPACT_TOOLBAR_BREAKPOINT = 310.0f;

	// 胶囊与圆角卡片统一引用全局 radius::PILL / radius::CARD，表面底色遵循 ResolveConfiguredInterfaceSurface。
	inline constexpr float RADIUS_PILL = radius::PILL;
	inline constexpr float RADIUS_CARD = radius::CARD;
	inline constexpr float BORDER_WIDTH = 1.0f;
	// 悬停反馈边框；静止态描边统一取 ui_token::color::BORDER_SUBTLE 并跟随边框模式。
	inline constexpr ColorRGBA BORDER_GLASS_HOVER{1.0f, 1.0f, 1.0f, 0.24f};
	inline constexpr float TOOLTIP_DELAY_SECONDS = 0.24f;
} // namespace ui_token::bind_studio

// CFG 文本编辑器（按键绑定编辑器的文稿工作区）
// 只放「尺寸」——字号、行高、行号槽与工具条高度。颜色一律取当前界面主题
// （ResolveConfiguredInterfaceSurface / ResolveConfiguredAccentColor / SUiTheme），
// 编辑器不得自带一套硬编码深色皮肤。
namespace ui_token::cfg_editor
{
	// 代码正文与行号共用同一档字号；行距按字号倍数给，保证行号与正文逐行对齐。
	inline constexpr float FONT_CODE = 10.0f;
	inline constexpr float FONT_UI = 9.0f;
	inline constexpr float LINE_SPACING_RATIO = 0.45f;
	// 行号槽宽度按「4 位数字 + 两侧内边距」给，超出时按实测宽度收。
	inline constexpr float GUTTER_MIN_WIDTH = 28.0f;
	inline constexpr float GUTTER_PADDING = 6.0f;
	// 正文内边距、顶部工具条与底部状态栏高度。
	inline constexpr float CODE_PADDING_X = 8.0f;
	inline constexpr float CODE_PADDING_Y = 6.0f;
	// 正文首行的上内边距。必须明显大于圆角半径，否则第一行字会贴着编辑区
	// 顶部的圆角起排（实机反馈「最上边一行的边距呢」）。
	inline constexpr float CODE_TOP_INSET = 12.0f;
	// 单行输入的左右内边距。DoEditBox 自身只做 VMargin，不含水平留白；
	// 不给这一档，第一个字符会直接贴在胶囊边框上（实机反馈「输入框左侧边距呢」）。
	inline constexpr float INPUT_TEXT_PADDING_X = 9.0f;
	inline constexpr float TOOLBAR_HEIGHT = 26.0f;
	inline constexpr float STATUS_HEIGHT = 18.0f;
	inline constexpr float TOOLBAR_GAP = 5.0f;
	inline constexpr float TOOLBAR_BUTTON_WIDTH = 76.0f;
	// 左侧 cfg 文件栏：与工作室抽屉同一档宽度语义，窄窗口按比例收。
	// 宽度要够放下「两级缩进 + 文件图标 + 文件名 + 两个行内动作」：上一版 168
	// 在选中行会让出两格动作位，文件名被压成「...」（实机反馈「左边显示不出来」）。
	inline constexpr float FILE_RAIL_WIDTH = 208.0f;
	inline constexpr float FILE_RAIL_RATIO = 0.26f;
	inline constexpr float FILE_ROW_HEIGHT = 20.0f;
	// 补全浮层：最多几行、每行高度与宽度上限。
	inline constexpr int MAX_COMPLETION_ROWS = 8;
	inline constexpr float COMPLETION_ROW_HEIGHT = 16.0f;
	inline constexpr float COMPLETION_MAX_WIDTH = 260.0f;
	// 右侧 exec 引用栏：列出正文里 exec 到的其它 cfg（嵌套关系），点击直接打开。
	inline constexpr float EXEC_RAIL_WIDTH = 152.0f;
	inline constexpr float EXEC_RAIL_RATIO = 0.22f;
	inline constexpr float EXEC_ROW_HEIGHT = 18.0f;
	// 当前行高亮与语法着色的透明度档（叠在主题表面上，不定义颜色）。
	inline constexpr float CURRENT_LINE_ALPHA = 0.06f;
	inline constexpr float GUTTER_ALPHA = 0.55f;
	// 注释与字符串的字面压暗：注释最淡，字符串保留可读强度。
	inline constexpr float COMMENT_ALPHA = 0.58f;
	inline constexpr float STRING_ALPHA = 0.92f;
	// DoEditBoxMultiLine 内部给正文加的上下内边距。行号槽与当前行高亮必须
	// 叠加同一值，否则行号和正文整体错开一行的高度（上一版就是这样错位的）。
	inline constexpr float EDITBOX_V_SPACING = 2.0f;
	// 面板内容四周的内边距：内容贴到圆角上会读成「没有边距」（实机反馈
	// 「最上边一行的边距呢」）。工具条、三栏与状态栏都从这一圈之内起排。
	inline constexpr float PANEL_PADDING = 12.0f;
	// 文件树的箭头列宽：文件行让出这一列后，文件图标才会与父目录图标对齐，
	// 否则整棵树看起来是平的（实机反馈「都没有缩进呢」）。
	inline constexpr float TREE_CHEVRON_WIDTH = 16.0f;
	// 树行胶囊的左右内边距：图标与文件名不能贴着胶囊边缘起排。
	inline constexpr float TREE_ROW_PADDING = 6.0f;
	// 当前打开文件在树里的标记条宽度（贴在行胶囊左缘）。
	inline constexpr float TREE_ACTIVE_BAR = 2.0f;
} // namespace ui_token::cfg_editor

// 设置页全局无卡片悬浮搜索栏的尺寸、比例与弱投影档位。
// 表面色、强调色与文字色继续走全局配置入口（ResolveConfiguredInputSurface /
// ResolveConfiguredControlSurface / SUiTheme::m_FocusRing / ResolveConfiguredTextColor），
// 这里只放几何度量与透明度档，不新增独立颜色配置。
namespace ui_token::search_bar
{
	// 空态居中胶囊的黄金宽度档：宽屏居中不过长，窄于阈值自动贴满视口。
	inline constexpr float HERO_MAX_WIDTH = 620.0f;
	inline constexpr float HERO_WIDTH_RATIO = 0.72f;
	inline constexpr float HERO_MIN_CENTER_WIDTH = 440.0f;
	// 空态与结果置顶两档高度：空态饱满居中，结果态紧凑让位。
	inline constexpr float HERO_HEIGHT = 42.0f;
	inline constexpr float COMPACT_HEIGHT = 36.0f;
	// 搜索正文相对设置页正文（Metrics.m_BodySize）的字号倍率；两态共用同一档，过渡期不触发字形重栅格化。
	inline constexpr float FONT_SCALE = 1.25f;
	// 全胶囊输入框右端内嵌圆形按钮相对槽位的同心内缩量（R_inner = R_outer - INSET）。
	inline constexpr float INLINE_BUTTON_INSET = spacing::XS;
	inline constexpr float INLINE_BUTTON_MAX_INSET_RATIO = 0.18f;
	// 空态快捷推荐词单行微胶囊的间距、高度与数量上限。
	inline constexpr float BAR_TO_CHIPS_GAP = 14.0f;
	inline constexpr float CHIP_HEIGHT = 22.0f;
	inline constexpr float CHIP_GAP = spacing::SM;
	inline constexpr float CHIP_PAD_X = 11.0f;
	inline constexpr float CHIP_SURFACE_ALPHA = 0.55f;
	inline constexpr float CHIP_TEXT_ALPHA = 0.84f;
	inline constexpr int MAX_SUGGESTION_CHIPS = 4;
	inline constexpr int SUGGESTION_MAX_CODEPOINTS = 7;
	// 悬浮胶囊外部柔和投影（走 DrawRoundedSurfaceGlow 距离场纯外扩，内部挖空不污染毛玻璃）。
	inline constexpr float SHADOW_SPREAD = 8.0f;
	inline constexpr float SHADOW_FALLOFF = 2.4f;
	inline constexpr float SHADOW_ALPHA = 0.22f;
	// 结果态顶部统计摘要与渐隐分隔线度量。
	inline constexpr float SUMMARY_GAP = spacing::SM;
	inline constexpr float SUMMARY_HEIGHT = 20.0f;
	inline constexpr float SUMMARY_TAG_GAP = 6.0f;
	inline constexpr float DIVIDER_HEIGHT = 2.0f;
	inline constexpr float DIVIDER_GAP = spacing::SM;
	// 无匹配结果时的无卡片居中提示区度量。
	inline constexpr float EMPTY_STATE_TOP_GAP = 28.0f;
	inline constexpr float EMPTY_ICON_SIZE = 28.0f;
	inline constexpr float EMPTY_TEXT_GAP = 10.0f;
} // namespace ui_token::search_bar

#endif
