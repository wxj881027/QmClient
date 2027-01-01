#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_LAYOUT_H

#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/scoreboard_media_controls.h>
#include <game/client/components/scoreboard.h>
#include <game/client/ui_font_fit.h>

#include <algorithm>
#include <array>
#include <cmath>

inline constexpr float QmScoreboardSoundMuteButtonSize = 28.0f;
inline constexpr float QmScoreboardSoundMuteButtonGap = 4.0f;
inline constexpr float QmScoreboardSoundMutePanelGap = 6.0f;
inline constexpr float QmScoreboardSoundMuteScreenMargin = ui_token::spacing::SM;
inline constexpr float QmScoreboardSoundMuteActivationWidth = 70.0f;

// 左侧静音按钮列挂在计分板面板左缘之外：面板间隙 + 按钮宽度 + 屏幕留白。
inline float QmScoreboardSoundMuteReserveWidth()
{
	return QmScoreboardSoundMutePanelGap + QmScoreboardSoundMuteButtonSize + QmScoreboardSoundMuteScreenMargin;
}

// 面板居中时左侧按外挂静音列留出让位宽度，保证不贴边截断。
inline float QmScoreboardMaxPanelWidth(float ScreenWidth, bool ReserveSoundMuteBar)
{
	const float SideReserve = ReserveSoundMuteBar ? QmScoreboardSoundMuteReserveWidth() : 0.0f;
	if(SideReserve > 0.0f)
		return std::max(0.0f, ScreenWidth - 2.0f * SideReserve);
	return std::max(200.0f, ScreenWidth - 10.0f);
}

struct SQmScoreboardSoundMuteBarLayout
{
	float m_ColumnX = 0.0f;
	float m_ColumnY = 0.0f;
	float m_ActivationLeft = 0.0f;
	CUIRect m_ClipRect{};
	bool m_HasSpace = false;
};

// Panel 是计分板外面板矩形，不是按圆角内缩后的内容区：静音列与裁剪边界必须贴齐面板左缘。
inline SQmScoreboardSoundMuteBarLayout QmScoreboardResolveSoundMuteBarLayout(const CUIRect &Panel, const CUIRect &Screen, int NumButtons)
{
	SQmScoreboardSoundMuteBarLayout Layout;
	const float ColumnHeight = NumButtons > 0 ? NumButtons * QmScoreboardSoundMuteButtonSize + (NumButtons - 1) * QmScoreboardSoundMuteButtonGap : 0.0f;
	const float ClipWidth = std::max(0.0f, Panel.x - Screen.x);
	Layout.m_HasSpace = ClipWidth > 0.0f;
	Layout.m_ClipRect = {Screen.x, Screen.y, ClipWidth, Screen.h};
	Layout.m_ColumnX = std::max(Screen.x, Panel.x - QmScoreboardSoundMuteButtonSize - QmScoreboardSoundMutePanelGap);
	Layout.m_ColumnY = Panel.y + (Panel.h - ColumnHeight) * 0.5f;
	Layout.m_ActivationLeft = std::max(Screen.x, Panel.x - QmScoreboardSoundMuteActivationWidth);
	return Layout;
}

inline constexpr float QmScoreboardHeaderFontSize = ui_token::font::SMALL;
inline constexpr float QmScoreboardHeaderButtonHeight = QmScoreboardHeaderFontSize + 2.0f * ui_token::spacing::XS;

inline float QmScoreboardHeaderButtonWidth(float TextWidth)
{
	// 文字宽度、按钮内退和按钮间距同源，避免长标签被单独缩小。
	return std::ceil(TextWidth) + 2.0f * (ui_token::dropdown::EntryInsetX(QmScoreboardHeaderFontSize, QmScoreboardHeaderButtonHeight) + ui_token::spacing::XS) + 1.0f;
}

inline CUIRect QmScoreboardHeaderButtonRect(CUIRect Slot)
{
	Slot.VMargin(ui_token::spacing::XS, &Slot);
	const float Height = std::min(Slot.h, QmScoreboardHeaderButtonHeight);
	Slot.y += (Slot.h - Height) * 0.5f;
	Slot.h = Height;
	return Slot;
}

inline float QmScoreboardPlayerCountWidth(float TextWidth)
{
	return ui_token::control::ResolveTextMaxWidth(TextWidth) + ui_token::control::IconBox(QmScoreboardHeaderFontSize) +
	       ui_token::control::IconTextGap(QmScoreboardHeaderFontSize) +
	       2.0f * (ui_token::control::PadX(QmScoreboardHeaderFontSize) + ui_token::spacing::XS);
}

inline ui_token::control::SIconTextRowLayout QmScoreboardPlayerCountLayout(CUIRect Panel, float TextWidth)
{
	Panel.VMargin(std::min(Panel.w * 0.5f, ui_token::control::PadX(QmScoreboardHeaderFontSize)), &Panel);
	auto Layout = ui_token::control::ResolveIconTextRow(Panel, TextWidth,
		std::min(Panel.h, ui_token::control::IconBox(QmScoreboardHeaderFontSize)), ui_token::control::IconTextGap(QmScoreboardHeaderFontSize));
	// VMargin 改变左右边距。图标需在行内垂直居中，保持原有的横向占位。
	Layout.m_Icon.HMargin((Panel.h - Layout.m_Icon.w) * 0.5f, &Layout.m_Icon);
	return Layout;
}

inline float QmScoreboardTeamBottomPadding(int LastTeam)
{
	return LastTeam > TEAM_FLOCK ? ui_token::spacing::SM : 0.0f;
}

// 行内容与行左右缘的内边距：左侧品牌、右侧延迟都从这里退让。
// 选中胶囊不得侵入这段留白，否则延迟数字会压进胶囊半圆弧。
inline constexpr float QmScoreboardRowInsetX = 10.0f;

inline float QmScoreboardTimeColumnWidth(float HoursWidth, float MinutesWidth, float FractionWidth, bool TrueMilliseconds)
{
	// CUi::RenderTime 只在不足一小时时绘制小数，重叠量按小数点宽度计算。
	constexpr float FractionKern = 0.35f;
	const float DotWidth = FractionWidth / (TrueMilliseconds ? 4.0f : 3.0f);
	const float MinutesWithFractionWidth = MinutesWidth + (FractionWidth - DotWidth * FractionKern);
	return std::max(HoursWidth, MinutesWithFractionWidth);
}

inline constexpr float QmScoreboardTitleFontSize = 20.0f;
inline constexpr float QmScoreboardTitleGap = 5.0f;

struct SQmScoreboardBestTime
{
	float m_Width = 0.0f;
	float m_FontSize = QmScoreboardTitleFontSize;
};

template<typename TMeasure>
inline SQmScoreboardBestTime QmScoreboardFitBestTime(int Seconds, int Millis, bool TrueMilliseconds, float AvailableWidth, TMeasure Measure)
{
	SQmScoreboardBestTime Time;
	if(Seconds == FinishTime::UNSET || Seconds == FinishTime::NOT_FINISHED_MILLIS || AvailableWidth <= 0.0f)
		return Time;

	// 与 CUi::RenderTime 一致，小时位数不封顶，不足一小时才有小字号的小数部分。
	char aSeconds[32];
	str_time(absolute(static_cast<int64_t>(Seconds)) * 100, TIME_HOURS, aSeconds, sizeof(aSeconds));
	char aFraction[5]{};
	if(Millis >= 0 && Seconds < 3600)
	{
		Millis %= 1000;
		str_format(aFraction, sizeof(aFraction), TrueMilliseconds ? ".%03d" : ".%02d", TrueMilliseconds ? Millis : Millis / 10);
	}

	const auto MeasureTime = [&](float Size) {
		const float SecondsWidth = Measure(Size, aSeconds);
		const float FractionWidth = aFraction[0] ? Measure(Size * 0.7f, aFraction) : 0.0f;
		return QmScoreboardTimeColumnWidth(0.0f, SecondsWidth, FractionWidth, TrueMilliseconds);
	};
	Time.m_Width = MeasureTime(Time.m_FontSize);
	// 只有整行也放不下时才缩小时间。像素对齐后宽度不一定与字号成正比。
	if(Time.m_Width > AvailableWidth)
	{
		constexpr float MinSize = 1.0f;
		Time.m_FontSize = MeasureTime(MinSize) <= AvailableWidth ?
					  ResolveFittedFontSize(Time.m_FontSize, MinSize, AvailableWidth, 1.0f, MeasureTime) :
					  MinSize;
		Time.m_Width = MeasureTime(Time.m_FontSize);
	}
	return Time;
}

struct SQmScoreboardHeader
{
	CUIRect m_Title;
	CUIRect m_Score;
	CUIRect m_Players;
	CUIRect m_Scroll;
	CUIRect m_Statistics;
	CUIRect m_Sort;
	CUIRect m_Body;
};

// 玩家区只做等宽分栏。保持原布局的权重乘法和逐栏累加顺序，避免三栏末列出现像素偏移。
template<size_t Count>
inline std::array<CUIRect, Count> QmScoreboardColumns(CUIRect Area, float Gap = 0.0f)
{
	static_assert(Count == 2 || Count == 3);
	Area.w = std::max(0.0f, Area.w - Gap * (Count - 1)) * (1.0f / Count);
	Area.h = std::max(0.0f, Area.h);
	std::array<CUIRect, Count> aColumns;
	for(auto &Column : aColumns)
	{
		Column = Area;
		Area.x += Area.w + Gap;
	}
	return aColumns;
}

// 红蓝队标题各有一个弹性区。固定宽度的成绩和按钮在窄屏上保持原尺寸和点击区。
inline SQmScoreboardHeader QmScoreboardTeamTitle(CUIRect Area, float ScoreWidth, bool ScoreFirst)
{
	SQmScoreboardHeader Result{};
	const float Width = std::max(0.0f, Area.w - ScoreWidth - QmScoreboardTitleGap);
	const float Height = std::max(0.0f, Area.h);
	Result.m_Title = {Area.x, Area.y, Width, Height};
	Result.m_Score = {Area.x, Area.y, ScoreWidth, Height};
	if(ScoreFirst)
		Result.m_Title.x += ScoreWidth + QmScoreboardTitleGap;
	else
		Result.m_Score.x += Width + QmScoreboardTitleGap;
	return Result;
}

inline SQmScoreboardHeader QmScoreboardTeamControls(CUIRect Area, float PlayersWidth, float SortWidth)
{
	SQmScoreboardHeader Result{};
	const float Width = std::max(0.0f, Area.w - (PlayersWidth + SortWidth));
	const float Height = std::max(0.0f, Area.h);
	Result.m_Title = {Area.x, Area.y, Width, Height};
	Result.m_Players = {Area.x + Width, Area.y, PlayersWidth, Height};
	Result.m_Sort = {Result.m_Players.x + PlayersWidth, Area.y, SortWidth, Height};
	return Result;
}

inline SQmScoreboardHeader QmScoreboardResolveHeader(CUIRect Content, float RowHeight, float TitleWidth, float ScoreWidth,
	float PlayersWidth, float ScrollWidth, float StatisticsWidth, float SortWidth, bool ScrollBestTime = false)
{
	SQmScoreboardHeader Result{};
	CUIRect Row;
	Content.HSplitTop(RowHeight, &Row, &Result.m_Body);
	const float ButtonsWidth = PlayersWidth + ScrollWidth + StatisticsWidth + SortWidth;
	const std::array<float, 4> aWidths{PlayersWidth, ScrollWidth, StatisticsWidth, SortWidth};
	const std::array<CUIRect *, 4> apSlots{&Result.m_Players, &Result.m_Scroll, &Result.m_Statistics, &Result.m_Sort};
	size_t First = 0;
	const auto PlaceButtons = [&](CUIRect &Line, float ReservedWidth, size_t Limit) {
		const bool OwnRow = ReservedWidth == 0.0f;
		size_t End = First;
		float Width = 0.0f;
		while(End < Limit && ReservedWidth + (Width + aWidths[End]) <= Line.w)
			Width += aWidths[End++];
		// 单个超长译文独占一行，沿用按钮自身的文字溢出处理。
		if(OwnRow && First == End)
		{
			Width = Line.w;
			++End;
		}
		CUIRect Buttons = Line;
		if(OwnRow)
			Buttons.x += (Line.w - Width) * 0.5f;
		else
			Line.VSplitRight(Width, &Line, &Buttons);
		for(; First < End; ++First)
			Buttons.VSplitLeft(std::min(Buttons.w, aWidths[First]), apSlots[First], &Buttons);
	};

	const float Insets = 2.0f * QmScoreboardRowInsetX;
	const float FullTitle = TitleWidth + QmScoreboardTitleFitMargin;
	const bool StackTime = ScrollBestTime && ScoreWidth > 0.0f &&
			       Row.w < Insets + FullTitle + QmScoreboardTitleGap + ScoreWidth + ButtonsWidth;
	if(StackTime)
	{
		// 地图名与完整时间左缘对齐，两行右侧的空位按原顺序容纳人数和按钮。
		CUIRect TimeRow;
		Result.m_Body.HSplitTop(RowHeight, &TimeRow, &Result.m_Body);
		// 按钮需要分行时，优先把人数和滚动开关、统计和排序各排成一组。
		const bool PairButtons = Insets + FullTitle + ButtonsWidth > Row.w &&
					 Insets + FullTitle + PlayersWidth + ScrollWidth <= Row.w &&
					 Insets + ScoreWidth + StatisticsWidth + SortWidth <= TimeRow.w;
		PlaceButtons(Row, Insets + FullTitle, PairButtons ? 2 : aWidths.size());
		PlaceButtons(TimeRow, Insets + ScoreWidth, aWidths.size());
		Row.VMargin(std::min(Row.w * 0.5f, QmScoreboardRowInsetX), &Result.m_Title);
		TimeRow.VMargin(std::min(TimeRow.w * 0.5f, QmScoreboardRowInsetX), &TimeRow);
		TimeRow.VSplitLeft(std::min(ScoreWidth, TimeRow.w), &Result.m_Score, nullptr);
	}
	else
	{
		const float MinTitle = std::ceil(TitleWidth * (QmScoreboardMinTitleFontSize / QmScoreboardTitleFontSize)) + QmScoreboardTitleFitMargin;
		const float Gap = ScrollBestTime && ScoreWidth == 0.0f ? 0.0f : QmScoreboardTitleGap;
		const float Required = Insets + MinTitle + Gap + ScoreWidth;
		if(Row.w >= Required + ButtonsWidth)
			PlaceButtons(Row, Required, aWidths.size());
		Row.VMargin(std::min(Row.w * 0.5f, QmScoreboardRowInsetX), &Row);
		Row.VSplitRight(std::min(Row.w, ScoreWidth), &Result.m_Title, &Result.m_Score);
		Result.m_Title.w = std::max(0.0f, Result.m_Title.w - Gap);
	}
	while(First < aWidths.size())
	{
		CUIRect Buttons;
		Result.m_Body.HSplitTop(RowHeight, &Buttons, &Result.m_Body);
		PlaceButtons(Buttons, 0.0f, aWidths.size());
	}
	return Result;
}

struct SQmScoreboardMiddleColumns
{
	float m_NameLength;
	float m_ClanOffsetDelta;
	float m_ClanLength;
};

inline SQmScoreboardMiddleColumns QmScoreboardResolveMiddleColumns(float AvailableMiddle, float FontSize, float ClanHeaderWidth, bool ShowClan, float MiddleGap = 5.0f)
{
	const float Available = std::max(0.0f, AvailableMiddle);
	if(!ShowClan)
		return {Available, Available, 0.0f};

	const float Gap = std::clamp(MiddleGap, 0.0f, Available);
	const float Usable = Available - Gap;
	// 战队名缓冲区只有 MAX_CLAN_LENGTH 字节，宽列按表头和常见战队名的宽度封顶。
	const float MaxClan = std::max(ClanHeaderWidth, FontSize * 7.5f);
	const float PreferredMinClan = std::max(ClanHeaderWidth, FontSize * 4.5f);
	const float MinClan = std::min(Usable * 0.42f, PreferredMinClan);
	const float PreferredClan = std::clamp(Usable * 0.36f, std::min(MinClan, MaxClan), MaxClan);
	const float ClanLength = std::clamp(PreferredClan, 0.0f, Usable);
	const float NameLength = std::max(0.0f, Usable - ClanLength);
	// 战队区两侧各留半档间距。
	return {NameLength, NameLength + Gap * 0.5f, ClanLength};
}

enum class EQmScoreboardStatsColumn
{
	NONE,
	POINTS,
	PLAYTIME,
	AXIOM,
};

inline EQmScoreboardStatsColumn QmScoreboardResolveStatsColumn(bool ShowPlaytime, bool HasAxiomScoreMode, bool ShowPoints)
{
	if(ShowPlaytime)
		return EQmScoreboardStatsColumn::PLAYTIME;
	if(HasAxiomScoreMode)
		return EQmScoreboardStatsColumn::AXIOM;
	return ShowPoints ? EQmScoreboardStatsColumn::POINTS : EQmScoreboardStatsColumn::NONE;
}

inline float QmScoreboardPanelBaseWidth(int ScoreboardColumns, float ClientBrandExtraWidth, float StatsExtraWidth)
{
	const float BaseWidth = ScoreboardColumns == 1 ? 450.0f : 850.0f;
	return BaseWidth + ScoreboardColumns * (ClientBrandExtraWidth + StatsExtraWidth);
}

inline SRoundedSurfaceParams QmScoreboardTeamBandSurface(int PreviousTeam, int NextTeam, float LineHeight)
{
	SRoundedSurfaceParams Surface;
	Surface.m_Corners = IGraphics::CORNER_NONE;
	if(PreviousTeam == TEAM_FLOCK)
		Surface.m_Corners |= IGraphics::CORNER_T;
	if(NextTeam == TEAM_FLOCK)
		Surface.m_Corners |= IGraphics::CORNER_B;
	Surface.m_Radius = Surface.m_Corners == IGraphics::CORNER_NONE ? 0.0f : ui_token::list::RowRadius(LineHeight);
	return Surface;
}

inline bool QmScoreboardTeamBandVisible(const CUIRect &Viewport, float BandTop, float BandBottom, float PixelSize)
{
	// 裁剪框和圆角表面各自对齐像素，另给外缘抗锯齿保留两个像素。
	const float Margin = 4.0f * PixelSize;
	return BandBottom >= Viewport.y - Margin && BandTop <= Viewport.y + Viewport.h + Margin;
}

inline CUIRect QmScoreboardSelectedRowRect(CUIRect Row, bool HasTeamBand)
{
	if(HasTeamBand)
	{
		// 队伍底色两端本来就是 RowRadius 圆角，选中胶囊同半径即可贴合；
		// 只退半档行距留一条缝，不能按圆角半径整体内收——行右缘到延迟数字
		// 只有 QmScoreboardRowInsetX 的内边距，内收一多数字就落到半圆弧外。
		Row.VMargin(std::min(Row.w * 0.5f, ui_token::list::ROW_SPACING * 0.5f), &Row);
	}
	return Row;
}

struct SQmScoreboardRowMetrics
{
	float m_LineHeight = 20.0f;
	float m_FontSize = 12.0f;
	float m_TeeSizeMod = 0.4f;
	float m_Spacing = 0.0f;
	float m_RoundRadius = 2.5f;
};

// 高 UI 缩放时先借用面板上方的空白，仍不够才压缩标题行距。底栏锚点不动。
inline void QmScoreboardReserveScrollBody(CUIRect &Panel, SQmScoreboardHeader &Header, float HeadlineHeight)
{
	const float MinBodyHeight = HeadlineHeight + SQmScoreboardRowMetrics{}.m_LineHeight + QmScoreboardRowsBottomMargin;
	const float Missing = MinBodyHeight - Header.m_Body.h;
	if(Missing <= 0.0f)
		return;

	const float OldTop = Header.m_Title.y;
	const float HeaderHeight = Header.m_Body.y - OldTop;
	const float Grow = std::min(Missing, std::max(0.0f, Panel.y - ui_token::spacing::SM));
	const float Scale = HeaderHeight > 0.0f ? std::max(0.0f, 1.0f - (Missing - Grow) / HeaderHeight) : 1.0f;
	Panel.y -= Grow;
	Panel.h += Grow;
	for(CUIRect *pSlot : {&Header.m_Title, &Header.m_Score, &Header.m_Players, &Header.m_Scroll, &Header.m_Statistics, &Header.m_Sort})
	{
		pSlot->y = OldTop - Grow + (pSlot->y - OldTop) * Scale;
		pSlot->h *= Scale;
	}
	Header.m_Body.y -= Missing;
	Header.m_Body.h += Missing;
}

inline SQmScoreboardRowMetrics QmScoreboardPreferredRowMetrics(int NumRows, bool Scroll)
{
	SQmScoreboardRowMetrics Metrics;
	if(!Scroll && NumRows <= 8)
		Metrics = {30.0f, 12.0f, 0.5f, 8.0f, 5.0f};
	else if(!Scroll && NumRows <= 12)
		Metrics = {25.0f, 12.0f, 0.45f, 2.5f, 5.0f};
	else if(!Scroll && NumRows > 16)
		Metrics = {16.0f, 12.0f, 0.25f, 0.0f, 2.5f};
	return Metrics;
}

inline SQmScoreboardRowMetrics QmScoreboardRowMetrics(float AvailableHeight, int NumRows, int NumTeamLabels, int NumTeamModeLabels, bool Scroll)
{
	SQmScoreboardRowMetrics Metrics = QmScoreboardPreferredRowMetrics(NumRows, Scroll);
	const float RequiredHeight = ScoreboardRowsHeight(NumRows, NumTeamLabels, NumTeamModeLabels, Metrics.m_LineHeight, Metrics.m_Spacing, Metrics.m_FontSize / 1.5f, std::min(SCOREBOARD_TEAM_MODE_ICON_SIZE, Metrics.m_FontSize));
	const float FitScale = RequiredHeight > 0.0f ? std::max(0.0f, AvailableHeight) / RequiredHeight : 1.0f;
	const float Scale = Scroll ? 1.0f : std::min(NumRows > 16 ? 1.25f : 1.0f, FitScale);
	Metrics.m_LineHeight *= Scale;
	Metrics.m_FontSize *= Scale;
	Metrics.m_TeeSizeMod *= Scale;
	Metrics.m_Spacing *= Scale;
	Metrics.m_RoundRadius *= Scale;
	// 多人列利用新增纵向空间；字号适度放大后将剩余高度均匀分配给玩家行。
	if(!Scroll && NumRows > 16)
	{
		const float UsedHeight = ScoreboardRowsHeight(NumRows, NumTeamLabels, NumTeamModeLabels, Metrics.m_LineHeight, Metrics.m_Spacing, Metrics.m_FontSize / 1.5f, std::min(SCOREBOARD_TEAM_MODE_ICON_SIZE, Metrics.m_FontSize));
		Metrics.m_LineHeight += std::max(0.0f, AvailableHeight - UsedHeight) / NumRows;
	}
	return Metrics;
}

#endif
