#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_UI_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_UI_H

#include <base/system.h>

#include <game/client/QmUi/SettingsCardGeometry.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>

namespace qm_demo_ui
{
	// 回放显示分组：上下卡片内边距 + 标题行 + 标题间隔 + 三组段选 + 开关行。
	// 字号、行高、行距与正常设置卡片共用 SSettingsContentMetrics，高度随内容宽度计算。
	inline float DisplaySettingsHeight(float ContentWidth)
	{
		const auto Metrics = ResolveSettingsContentMetrics(std::max(0.0f, ContentWidth));
		return 2.0f * ui_token::settings::CARD_PADDING + ui_token::settings::CARD_HEADER_TITLE_HEIGHT +
		       ui_token::settings::CARD_HEADER_GAP + 3.0f * (Metrics.m_LineHeight + Metrics.m_LineSpacing) + Metrics.m_LineHeight;
	}
	// 镜头面板：上下内边距 + 标题/动作/选择/过渡/状态五行 + 四条行距。
	constexpr float CAMERA_HEIGHT = 2.0f * ui_token::settings::CARD_PADDING + 5.0f * ui_token::settings::ROW_HEIGHT + 4.0f * ui_token::settings::ROW_GAP;

	// 播放器控制卡：上下 8 边距、标题栏、进度条与控件行；时间和剪切片按钮已并入这两行。
	inline constexpr float PLAYER_MAX_WIDTH = 640.0f;
	inline constexpr float PLAYER_SCREEN_MARGIN = 24.0f;
	inline constexpr float PLAYER_BOTTOM_MARGIN = 12.0f;
	inline constexpr float SPEED_DROPDOWN_ENTRY_INSET = 16.0f;
	inline constexpr float SPEED_DROPDOWN_MIN_WIDTH = 44.0f;
	inline constexpr float SPEED_DROPDOWN_BORDER = 2.0f;
	inline constexpr float NAME_ACTION_GAP_RATIO = 0.03f;
	constexpr float PLAYER_MARGIN = ui_token::spacing::SM;
	constexpr float SEEK_BAR_HEIGHT = 12.0f;
	constexpr float PLAYER_PANEL_HEIGHT = 2.0f * PLAYER_MARGIN + ui_token::settings::ROW_HEIGHT + ui_token::settings::ROW_GAP +
					      SEEK_BAR_HEIGHT + ui_token::settings::ROW_GAP + ui_token::settings::ROW_HEIGHT;
	constexpr float CONTROL_MARGIN = ui_token::spacing::XS;
	// 播放、跳时、逐帧、标记、倍速五组之间留出明显间隔，组内只留 CONTROL_MARGIN。
	constexpr float TRANSPORT_GROUP_GAP = ui_token::spacing::MD;
	constexpr int TRANSPORT_GROUP_COUNT = 4;
	constexpr int TRANSPORT_ICON_COUNT = 11;
	// 传输按钮圆底与外部胶囊条之间至少留出的上下缝隙，避免圆形压到容器边线。
	constexpr float TRANSPORT_EDGE_GAP = 2.0f;
	// 时长下拉框要容纳 "0.1 秒"/本地化长文案；过窄会把弹层条目缩到最小字号。
	constexpr float SKIP_DURATION_WIDTH = 112.0f;
	// 倍速下拉框自适应文案宽度；默认值用于旧布局测试与窄屏兜底。
	constexpr float SPEED_METER_WIDTH = 52.0f;
	constexpr float SEEK_ROUNDING = 5.0f;
	constexpr float NAME_ACTION_GAP = 3.0f;
	constexpr float PLAYHEAD_RADIUS = 2.0f;
	constexpr float LIVE_ICON_SIZE = 24.0f;
	constexpr float DEMO_DISPLAY_BUTTON_WIDTH = 80.0f;
	constexpr float CAMERA_BUTTON_WIDTH = 90.0f;

	// 分辨率行：自定义时左侧两个等宽输入框，中间乘号，右侧保留下拉框。
	constexpr float RESOLUTION_DROPDOWN_MIN_WIDTH = 150.0f;
	constexpr float RESOLUTION_DROPDOWN_MAX_WIDTH = 176.0f;
	constexpr float RESOLUTION_INPUT_GAP = 6.0f;
	constexpr float RESOLUTION_SEPARATOR_WIDTH = 12.0f;

	struct SResolutionPreset
	{
		int m_Width;
		int m_Height;
	};

	// 0 = 跟随窗口；中间四项为常用固定档位；最后一项是自定义。
	constexpr int RESOLUTION_PRESET_COUNT = 6;
	constexpr int RESOLUTION_PRESET_CUSTOM = RESOLUTION_PRESET_COUNT - 1;
	inline constexpr SResolutionPreset RESOLUTION_PRESETS[RESOLUTION_PRESET_COUNT] = {
		{0, 0},
		{1280, 720},
		{1920, 1080},
		{2560, 1440},
		{3840, 2160},
		{0, 0},
	};

	inline int MatchResolutionPreset(int Width, int Height)
	{
		// 宽高各自支持跟随窗口，两边都未指定才匹配该预设。
		if(Width <= 0 && Height <= 0)
			return 0;
		for(int i = 1; i < RESOLUTION_PRESET_CUSTOM; ++i)
		{
			if(RESOLUTION_PRESETS[i].m_Width == Width && RESOLUTION_PRESETS[i].m_Height == Height)
				return i;
		}
		return RESOLUTION_PRESET_CUSTOM;
	}

	// 导出预设的 GOP 取值：剪辑（3）与最高画质（5）要全帧内，其余预设回到默认 60。
	// 切预设时输入框必须显式写回，否则从「剪辑」切走的成片会残留 GOP=1。
	constexpr int EXPORT_PRESET_EDITING = 3;
	constexpr int EXPORT_PRESET_BEST_QUALITY = 5;
	constexpr int EXPORT_PRESET_FASTEST = 6;
	constexpr int PRESET_GOP_ALL_INTRA = 1;
	constexpr int PRESET_GOP_DEFAULT = 60;

	inline int PresetGop(int Preset)
	{
		return Preset == EXPORT_PRESET_EDITING || Preset == EXPORT_PRESET_BEST_QUALITY ? PRESET_GOP_ALL_INTRA : PRESET_GOP_DEFAULT;
	}

	// 剪辑与最高画质同时切到 4:4:4：完整色度是本项目提升导出画质最有效的一项（实测细线、
	// 彩色小字的色度保真比 4:2:0 高 13 dB 以上）。其余预设回到自动，保证兼容性。
	constexpr int PIXFMT_AUTO = 0;
	constexpr int PIXFMT_YUV444 = 3;

	inline int PresetPixelFormat(int Preset)
	{
		return Preset == EXPORT_PRESET_EDITING || Preset == EXPORT_PRESET_BEST_QUALITY ? PIXFMT_YUV444 : PIXFMT_AUTO;
	}

	// 预设的质量值（写回弹窗的画质输入框）：-1 表示清空（回到「留空 = 默认 CRF 18」）。
	// 最高画质在剪辑组合之上把质量压到 14（肉眼无损档）；最快速度用 23 换编码速度
	// （硬件编码器更快，软件回落时也能明显提速）。所有预设都显式写回，防止上一档残留。
	constexpr int PRESET_QUALITY_DEFAULT = -1;
	inline int PresetQuality(int Preset)
	{
		if(Preset == EXPORT_PRESET_BEST_QUALITY)
			return 14;
		if(Preset == EXPORT_PRESET_FASTEST)
			return 23;
		return PRESET_QUALITY_DEFAULT;
	}

	// 渲染弹窗的导出抗锯齿档位：-1 跟随全局 gfx_fsaa_samples，0 关，2/4/8 显式离屏多采样。
	// 只开到 8x：再高档位在导出场景纯属显存浪费（16/32/64 是窗口 FSAA 的老档位）。
	inline constexpr int VIDEO_FSAA_CHOICES[] = {-1, 0, 2, 4, 8};

	struct SResolutionControlLayout
	{
		CUIRect m_WidthInput{};
		CUIRect m_Separator{};
		CUIRect m_HeightInput{};
		CUIRect m_DropDown{};
	};

	inline SResolutionControlLayout ResolutionControlLayout(const CUIRect &Control, bool Custom)
	{
		SResolutionControlLayout Layout;
		if(!Custom)
		{
			Layout.m_DropDown = Control;
			return Layout;
		}

		const float Width = std::max(0.0f, Control.w);
		constexpr float Spacing = 3.0f * RESOLUTION_INPUT_GAP + RESOLUTION_SEPARATOR_WIDTH;
		const float SpacingScale = std::min(1.0f, Width / (2.0f * Spacing));
		const float Gap = RESOLUTION_INPUT_GAP * SpacingScale;
		const float SeparatorWidth = RESOLUTION_SEPARATOR_WIDTH * SpacingScale;
		const float FieldWidth = Width - Spacing * SpacingScale;
		// 给数字和输入框内边距留出空间，窄行先缩短下拉框。
		const float InputsReserve = std::min(4.0f * Control.h, FieldWidth * 0.5f);
		const float PreferredDropDownWidth = std::clamp(Width * 0.38f, RESOLUTION_DROPDOWN_MIN_WIDTH, RESOLUTION_DROPDOWN_MAX_WIDTH);
		const float DropDownWidth = std::min(PreferredDropDownWidth, FieldWidth - InputsReserve);
		const float InputWidth = (FieldWidth - DropDownWidth) * 0.5f;
		Layout.m_WidthInput = {Control.x, Control.y, InputWidth, Control.h};
		Layout.m_Separator = {Control.x + InputWidth + Gap, Control.y, SeparatorWidth, Control.h};
		Layout.m_HeightInput = {Layout.m_Separator.x + SeparatorWidth + Gap, Control.y, InputWidth, Control.h};
		Layout.m_DropDown = {Control.x + Width - DropDownWidth, Control.y, DropDownWidth, Control.h};
		return Layout;
	}

	// 导出弹窗里的分组卡与真正设置卡走同一份 BuildSettingsCardFrame 几何：
	// 内边距、标题行高、标题间距和底部留白全部乘 UiScale，避免弹窗窄宽度下
	// 标题离上边过远、右上角图标尺寸与设置卡不一致。
	inline float SettingsCardChromeHeight(const SSettingsContentMetrics &Metrics)
	{
		const float Scale = std::max(0.01f, Metrics.m_UiScale);
		return (2.0f * ui_token::settings::CARD_PADDING + ui_token::settings::CARD_HEADER_TITLE_HEIGHT +
			       ui_token::settings::CARD_HEADER_GAP + ui_token::settings::CARD_CONTENT_BOTTOM_GAP) *
		       Scale;
	}
	inline float SettingsGroupHeight(const SSettingsContentMetrics &Metrics, const int Rows)
	{
		return SettingsCardChromeHeight(Metrics) + static_cast<float>(Rows) * Metrics.m_LineHeight +
		       static_cast<float>(std::max(0, Rows - 1)) * Metrics.m_LineSpacing;
	}
	inline SSettingsCardFrame BuildSettingsGroupFrame(const CUIRect &Card, const SSettingsContentMetrics &Metrics, const int Rows, const char *pTitle, const char *pStableId = nullptr)
	{
		const float ContentHeight = static_cast<float>(Rows) * Metrics.m_LineHeight + static_cast<float>(std::max(0, Rows - 1)) * Metrics.m_LineSpacing;
		SSettingsCardSpec Spec;
		Spec.m_pStableId = pStableId;
		Spec.m_pTitle = pTitle;
		return BuildSettingsCardFrame(Card, Spec, ContentHeight, Metrics.m_UiScale);
	}
	inline float DisplayGroupHeight(const SSettingsContentMetrics &Metrics) { return SettingsGroupHeight(Metrics, 3); }
	inline float VideoFormatCommonHeight(const SSettingsContentMetrics &Metrics) { return SettingsGroupHeight(Metrics, 2); }
	inline float VideoFormatAdvancedHeight(const SSettingsContentMetrics &Metrics) { return SettingsGroupHeight(Metrics, 6); }
	inline float PlaybackGroupHeight(const SSettingsContentMetrics &Metrics) { return SettingsGroupHeight(Metrics, 3); }
	inline float EncodeGroupHeight(const SSettingsContentMetrics &Metrics) { return SettingsGroupHeight(Metrics, 7); }

	inline CUIRect PlayerRect(const CUIRect &Screen, float ExtraContentHeight, float CameraExpandProgress = 0.0f)
	{
		const float Width = std::min(PLAYER_MAX_WIDTH, std::max(0.0f, Screen.w - PLAYER_SCREEN_MARGIN));
		const float CameraProgress = std::clamp(CameraExpandProgress, 0.0f, 1.0f);
		const float Height = PLAYER_PANEL_HEIGHT + std::max(0.0f, ExtraContentHeight) +
				     (CAMERA_HEIGHT + ui_token::settings::ROW_GAP) * CameraProgress;
		return {Screen.x + (Screen.w - Width) * 0.5f, Screen.y + Screen.h - Height - PLAYER_BOTTOM_MARGIN, Width, Height};
	}

	inline float TransportWidth(float ButtonSize, bool ShowSkipDuration, float SpeedWidth = SPEED_METER_WIDTH, float TimeWidth = 0.0f)
	{
		// 11 个播放/标记图标、倍速下拉框、可选时长下拉框与间距；时间并入控件行时预留 TimeWidth。
		const int ItemCount = TRANSPORT_ICON_COUNT + 1 + (ShowSkipDuration ? 1 : 0);
		const int InnerGapCount = std::max(0, ItemCount - 1 - TRANSPORT_GROUP_COUNT);
		float Width = TRANSPORT_ICON_COUNT * ButtonSize + SpeedWidth + (ShowSkipDuration ? SKIP_DURATION_WIDTH : 0.0f) +
			      InnerGapCount * CONTROL_MARGIN + TRANSPORT_GROUP_COUNT * TRANSPORT_GROUP_GAP;
		if(TimeWidth > 0.0f)
			Width += TimeWidth + ui_token::spacing::SM;
		return Width;
	}

	inline float TransportButtonSize(float PanelWidth, bool ShowSkipDuration, float SpeedWidth = SPEED_METER_WIDTH, float TimeWidth = 0.0f)
	{
		return std::clamp((PanelWidth - 16.0f - TransportWidth(0.0f, ShowSkipDuration, SpeedWidth, TimeWidth)) / TRANSPORT_ICON_COUNT, 0.0f,
			ui_token::settings::ROW_HEIGHT - 2.0f * TRANSPORT_EDGE_GAP);
	}

	struct SCutControls
	{
		CUIRect m_Start;
		CUIRect m_End;
		CUIRect m_Add;
		CUIRect m_Clear;
		CUIRect m_Preview;
		CUIRect m_Export;
	};

	inline SCutControls CutControls(CUIRect Bar, float ButtonSize)
	{
		// 保留两块时间读数，窄屏等比压缩其余按钮与间距。
		const float SmallGap = NAME_ACTION_GAP;
		const float GroupGap = ui_token::spacing::SM;
		const float Size = std::clamp(ButtonSize, Bar.h * 0.5f, Bar.h);
		const float FixedWidth = 2.0f * (Bar.h + Size + GroupGap) + 3.0f * SmallGap;
		const float Scale = std::min(1.0f, Bar.w * 0.6f / FixedWidth);
		SCutControls Controls;
		Bar.VSplitRight(Bar.h * Scale, &Bar, &Controls.m_Export);
		Bar.VSplitRight(SmallGap * Scale, &Bar, nullptr);
		Bar.VSplitRight(Bar.h * Scale, &Bar, &Controls.m_Preview);
		Bar.VSplitRight(GroupGap * Scale, &Bar, nullptr);
		Bar.VSplitRight(Size * Scale, &Bar, &Controls.m_Clear);
		Bar.VSplitRight(SmallGap * Scale, &Bar, nullptr);
		Bar.VSplitRight(Size * Scale, &Bar, &Controls.m_Add);
		Bar.VSplitRight(GroupGap * Scale, &Bar, nullptr);
		Bar.VSplitMid(&Controls.m_Start, &Controls.m_End, SmallGap * Scale);
		return Controls;
	}

	// 控制卡标题只显示 demo 名 + .demo 后缀，不再带 Demofile 前缀。
	inline void DemoDisplayFilename(const char *pName, char *pBuffer, size_t BufferSize)
	{
		if(pName == nullptr)
			pName = "";
		if(str_endswith(pName, ".demo") != nullptr)
			str_copy(pBuffer, pName, BufferSize);
		else
			str_format(pBuffer, BufferSize, "%s.demo", pName);
	}

	inline CUIRect PanelDragRect(const CUIRect &Panel, CUIRect Title, bool DirectTouch)
	{
		if(!DirectTouch)
			return Panel;
		// 触屏仅用标题左侧挪动面板，内容控件保留自己的拖动归属。
		Title.w = std::clamp(Title.w, 0.0f, 120.0f);
		return Title;
	}

	inline CUIRect DraggedPlayerRect(const CUIRect &Screen, const CUIRect &Base, float OffsetX, float OffsetY)
	{
		return {
			std::clamp(Base.x + OffsetX, Screen.x, Screen.x + Screen.w - Base.w),
			std::clamp(Base.y + OffsetY, Screen.y, std::max(Screen.y, Screen.y + Screen.h - Base.h)),
			Base.w,
			Base.h};
	}

	inline CUIRect PopupRect(const CUIRect &Screen, float ContentHeight, float Width = 560.0f)
	{
		const float PopupWidth = std::min(Width, std::max(0.0f, Screen.w - 24.0f));
		const float PopupHeight = std::min(ContentHeight, std::max(0.0f, Screen.h - 24.0f));
		return {Screen.x + (Screen.w - PopupWidth) * 0.5f, Screen.y + (Screen.h - PopupHeight) * 0.5f, PopupWidth, PopupHeight};
	}

	// 公共弹窗外壳固定占位：上下各 12 内边距、标题 22、标题后 6 间隔、
	// 底部 26 按钮行 + 8 间隔。内容高度只需要算自己的部分。
	constexpr float POPUP_CHROME_HEIGHT = 86.0f;

	// 合影地图选择弹窗沿用渲染回放弹窗的行节奏（20 高、4 间距、6 分组间隔），
	// 列表高度按可见地图条数收缩：只有一两张地图时不留整片空白，超过上限后不再长高。
	constexpr float POSE_MAP_HINT_HEIGHT = 16.0f;
	constexpr float POSE_MAP_ROW_HEIGHT = ui_token::settings::ROW_HEIGHT;
	constexpr float POSE_MAP_ERROR_HEIGHT = 14.0f;
	constexpr float POSE_MAP_GAP = ui_token::settings::ROW_GAP;
	constexpr float POSE_MAP_LIST_GAP = 6.0f;
	// 文件夹选择器本质是列表：一次至少给 8 行，地图多时给到 12 行，避免只有几行还要滚动。
	constexpr int POSE_MAP_MIN_ROWS = 8;
	constexpr int POSE_MAP_MAX_ROWS = 12;

	inline int PoseMapVisibleRows(int MapCount)
	{
		return std::clamp(MapCount, POSE_MAP_MIN_ROWS, POSE_MAP_MAX_ROWS);
	}

	// 渲染模式在输入行下方多画四行（输出格式 / 分辨率倍数 / 锐化 / 像素预算），
	// 列表下移，高度必须一起算。
	constexpr int POSE_MAP_RENDER_ROWS = 4;

	inline float PoseMapRenderRowsHeight(int RenderRows)
	{
		return RenderRows > 0 ? RenderRows * (POSE_MAP_ROW_HEIGHT + POSE_MAP_GAP) : 0.0f;
	}

	inline float PoseMapContentHeight(int MapCount, int RenderRows = 0)
	{
		return POSE_MAP_HINT_HEIGHT + POSE_MAP_GAP + POSE_MAP_ROW_HEIGHT + PoseMapRenderRowsHeight(RenderRows) + POSE_MAP_LIST_GAP +
		       PoseMapVisibleRows(MapCount) * POSE_MAP_ROW_HEIGHT + POSE_MAP_GAP + POSE_MAP_ERROR_HEIGHT;
	}
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_UI_H
