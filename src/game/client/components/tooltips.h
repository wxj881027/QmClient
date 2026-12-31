#ifndef GAME_CLIENT_COMPONENTS_TOOLTIPS_H
#define GAME_CLIENT_COMPONENTS_TOOLTIPS_H

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmAnimationBackend.h>
#include <game/client/QmUi/QmCardLabelHints.h>
#include <game/client/QmUi/UiConfigHintText.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/component.h>
#include <game/client/components/qm_tooltip_text_layout.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

struct SConfigVariable;

// 气泡相对锚点的首选展开方向；屏幕空间不足时回落为默认的上下居中布局。
enum class EQmTooltipPlacement
{
	AUTO = 0,
	LEFT,
};

// 入场收口时长与侧向弹出距离：缩放和位移共用同一条曲线，动画选项关闭时都直接落在终态。
inline constexpr float QM_TOOLTIP_ENTER_SECONDS = 0.18f;
inline constexpr float QM_TOOLTIP_SIDE_POP_DISTANCE = 8.0f;

// 正文每行至少按当前字号留出这么多字的位置。行宽窄到这个数以下时，文字引擎会走
// 「一个词里 3 个字都放不下就换下一行」的分支（text.cpp 的逐字裁剪 + 无进展 break），
// 整段正文一个字形都排不出去，绘制层却仍然会补一个省略号标记，气泡就只剩下一个 …。
inline constexpr float QM_TOOLTIP_MIN_GLYPHS_PER_LINE = 8.0f;

// 悬浮提示里的预览图由调用方提供纹理；Release 由调用方在确认提示不再引用后执行，
// 避免进程退出时静态缓存晚于图形后端析构而反向解引用陈旧的 IGraphics。
struct STooltipImage
{
	IGraphics *m_pGraphics = nullptr;
	IGraphics::CTextureHandle m_Texture;
	int m_Width = 0;
	int m_Height = 0;

	void Release();
};

std::shared_ptr<STooltipImage> QmCreateTooltipImage(IGraphics *pGraphics, const IGraphics::CTextureHandle &Texture, int Width, int Height);

// EASE_OUT_QUART 单调收口（0.88 → 1.0，无过冲回弹）：气泡常锚在控件/弹层
// 边缘，ease-out-back 的过冲会被读作「弹层展开在弹」（用户明确要求下拉
// 弹出优雅无弹跳），故入场只保留缩放渐入、去掉回弹段。
inline float QmTooltipEnterEase(float ElapsedSeconds, bool AnimationEnabled)
{
	if(!AnimationEnabled || ElapsedSeconds >= QM_TOOLTIP_ENTER_SECONDS)
		return 1.0f;
	const float T = std::clamp(ElapsedSeconds / QM_TOOLTIP_ENTER_SECONDS, 0.0f, 1.0f);
	const float Inv = 1.0f - T;
	return 1.0f - Inv * Inv * Inv * Inv;
}

inline float QmTooltipScale(float ElapsedSeconds, bool AnimationEnabled)
{
	return 0.88f + 0.12f * QmTooltipEnterEase(ElapsedSeconds, AnimationEnabled);
}

// 气泡跟随目标矩形；指针在目标内部移动不会改变气泡位置。
// LEFT 时气泡贴在锚点左外侧并垂直居中，屏幕左侧放不下则回落为默认布局。
inline CUIRect QmTooltipRect(const CUIRect &Anchor, const CUIRect &Screen, vec2 Size, float Margin, EQmTooltipPlacement Placement = EQmTooltipPlacement::AUTO)
{
	Margin = std::max(0.0f, std::min(Margin, std::min(Screen.w, Screen.h) * 0.5f));
	const float Width = std::clamp(Size.x, 0.0f, std::max(0.0f, Screen.w - 2.0f * Margin));
	const float Height = std::clamp(Size.y, 0.0f, std::max(0.0f, Screen.h - 2.0f * Margin));
	const float MinX = Screen.x + Margin;
	const float MinY = Screen.y + Margin;
	// 气泡刚好铺满可用宽高时，减法舍入可能让末端略小于起点。
	const float MaxX = std::max(MinX, Screen.x + Screen.w - Width - Margin);
	const float MaxY = std::max(MinY, Screen.y + Screen.h - Height - Margin);
	if(Placement == EQmTooltipPlacement::LEFT)
	{
		const float X = Anchor.x - Width - Margin;
		if(X >= Screen.x + Margin)
		{
			CUIRect Rect{X, Anchor.y + (Anchor.h - Height) * 0.5f, Width, Height};
			Rect.y = std::clamp(Rect.y, MinY, MaxY);
			return Rect;
		}
	}
	CUIRect Rect{Anchor.x + (Anchor.w - Width) * 0.5f, Anchor.y - Height - Margin, Width, Height};
	Rect.x = Anchor.x + (Anchor.w - Rect.w) * 0.5f;
	Rect.y = Anchor.y - Rect.h - Margin;
	if(Rect.y < Screen.y + Margin)
	{
		Rect.y = Anchor.y + Anchor.h + Margin;
		if(Rect.y + Rect.h > Screen.y + Screen.h - Margin)
		{
			Rect.x = Anchor.x + Anchor.w + Margin;
			if(Rect.x + Rect.w > Screen.x + Screen.w - Margin)
				Rect.x = Anchor.x - Rect.w - Margin;
			Rect.y = Anchor.y + (Anchor.h - Rect.h) * 0.5f;
		}
	}
	Rect.x = std::clamp(Rect.x, MinX, MaxX);
	Rect.y = std::clamp(Rect.y, MinY, MaxY);
	return Rect;
}

// 先确定避让后的完整矩形，再围绕支点缩放；屏幕边缘限制回弹幅度。
// 支点取 (1, 0.5) 时贴卡片的一边保持不动，缩放看起来从卡片边缘向外展开。
inline CUIRect QmTooltipAnimatedRect(const CUIRect &Rect, const CUIRect &Screen, float Scale, vec2 Pivot = vec2(0.5f, 0.5f))
{
	Pivot.x = std::clamp(Pivot.x, 0.0f, 1.0f);
	Pivot.y = std::clamp(Pivot.y, 0.0f, 1.0f);
	const float PivotX = Rect.x + Rect.w * Pivot.x;
	const float PivotY = Rect.y + Rect.h * Pivot.y;
	constexpr float UnlimitedScale = 1.0e9f;
	const float SpaceLeft = std::max(0.0f, PivotX - Screen.x);
	const float SpaceRight = std::max(0.0f, Screen.x + Screen.w - PivotX);
	const float SpaceTop = std::max(0.0f, PivotY - Screen.y);
	const float SpaceBottom = std::max(0.0f, Screen.y + Screen.h - PivotY);
	const float MaxScaleX = Rect.w > 0.0f ? std::min(Pivot.x > 0.0f ? SpaceLeft / (Rect.w * Pivot.x) : UnlimitedScale,
							Pivot.x < 1.0f ? SpaceRight / (Rect.w * (1.0f - Pivot.x)) : UnlimitedScale) :
						1.0f;
	const float MaxScaleY = Rect.h > 0.0f ? std::min(Pivot.y > 0.0f ? SpaceTop / (Rect.h * Pivot.y) : UnlimitedScale,
							Pivot.y < 1.0f ? SpaceBottom / (Rect.h * (1.0f - Pivot.y)) : UnlimitedScale) :
						1.0f;
	Scale = std::clamp(Scale, 0.0f, std::min(MaxScaleX, MaxScaleY));
	return {PivotX - Rect.w * Scale * Pivot.x, PivotY - Rect.h * Scale * Pivot.y, Rect.w * Scale, Rect.h * Scale};
}

// 侧向弹出从贴卡片的一侧开始，向离开卡片的方向收口；入场完成后位移归零。
inline float QmTooltipSidePopOffset(float ElapsedSeconds, bool AnimationEnabled, float Distance = QM_TOOLTIP_SIDE_POP_DISTANCE)
{
	if(!AnimationEnabled || Distance <= 0.0f)
		return 0.0f;
	return (1.0f - QmTooltipEnterEase(ElapsedSeconds, AnimationEnabled)) * Distance;
}

// 气泡文本排版事实的唯一来源：字号缩放、可读行宽、内边距、外边距、正文行数上限
// 和省略号标记在这一处算完。测量与绘制读同一份事实，不再由绘制侧从 m_VisibleLines
// 二次推导行数——那正是「测量说能放、绘制说放不下」这类气泡 bug 的来源。
// WidthHint <= 0 表示「默认可读宽度」（随字号缩放的阅读行宽），绝不退化成悬浮矩形宽度。
struct SQmTooltipTextFacts
{
	SQmTooltipTextLayout m_Layout;
	float m_FontSize = 0.0f;
	float m_UiScale = 1.0f;
	float m_Padding = 0.0f;
	float m_Margin = 0.0f;
	float m_WrapWidth = 1.0f;
	float m_LineSpacing = 0.0f;
	int m_BodyMaxLines = 0; // 0 = 不限制行数
	bool m_DrawEllipsis = false;
};

inline SQmTooltipTextFacts QmResolveTooltipText(ITextRender &TextRender, const char *pText, float FontSize, float WidthHint, const CUIRect &Screen, float ReservedHeight = 0.0f)
{
	SQmTooltipTextFacts Facts;
	Facts.m_FontSize = std::max(1.0f, FontSize);
	Facts.m_UiScale = Facts.m_FontSize / ui_token::tooltip::FONT_SIZE;
	Facts.m_Margin = ui_token::tooltip::MARGIN * Facts.m_UiScale;
	Facts.m_Padding = ui_token::tooltip::PADDING * Facts.m_UiScale;
	const vec2 Available(std::max(0.0f, Screen.w - 2.0f * Facts.m_Margin),
		std::max(0.0f, Screen.h - 2.0f * Facts.m_Margin - std::max(0.0f, ReservedHeight)));
	const float ReadableWidth = ui_token::tooltip::MAX_WIDTH * Facts.m_UiScale;
	const float RequestedWidth = WidthHint > 0.0f ? WidthHint : ReadableWidth;
	// 窄视口也不把正文压到「一个词里连 3 个字都放不下」：留一个按字号折算的下限，
	// 同时不超过真实可用宽度（屏幕更窄时仍按屏幕收缩并正常截断）。
	const float MinimumWidth = std::min(Available.x, Facts.m_FontSize * QM_TOOLTIP_MIN_GLYPHS_PER_LINE);
	Facts.m_LineSpacing = ui_token::tooltip::LINE_SPACING * Facts.m_UiScale;
	Facts.m_Layout = QmTooltipMeasureText(TextRender, pText, Facts.m_FontSize, std::max(RequestedWidth, MinimumWidth), Available,
		Facts.m_Padding, Facts.m_LineSpacing);
	Facts.m_WrapWidth = std::max(1.0f, Facts.m_Layout.m_LineWidth);
	if(Facts.m_Layout.m_VisibleLines <= 0)
		return Facts;
	// 截断的最后一行留给省略号标记；但只有「还能画出一整行正文」时才真的截断。
	// 旧实现把这一条拆成两处：绘制游标取 max(1, VisibleLines-1)，正文绘制条件却要求
	// VisibleLines > 1。两者在 VisibleLines == 1 时自相矛盾——正文一行不画，省略号照画，
	// 气泡里就只剩下一个 …（长说明文本在窄可用高度下的实测现象）。
	if(Facts.m_Layout.m_Truncated && Facts.m_Layout.m_VisibleLines > 1)
	{
		Facts.m_BodyMaxLines = Facts.m_Layout.m_VisibleLines - 1;
		Facts.m_DrawEllipsis = true;
	}
	else if(Facts.m_Layout.m_Truncated)
	{
		// 只够一行：这一行画正文，不画省略号标记。宁可少一行说明，
		// 也不能用 … 顶掉全部正文。
		Facts.m_BodyMaxLines = 1;
	}
	return Facts;
}

// 省略号标记只在正文真的派生出字形时才画：气泡不允许只剩一个 …。
inline bool QmTooltipDrawEllipsis(const SQmTooltipTextFacts &Facts, const int BodyGlyphCount)
{
	return Facts.m_DrawEllipsis && BodyGlyphCount > 0;
}

struct CTooltip
{
	const void *m_pId = nullptr;
	CUIRect m_Rect{};
	std::string m_Text;
	float m_WidthHint = -1.0f;
	bool m_OnScreen = false; // 登记时的悬浮资格，保留内容裁剪与弹层屏蔽结果。
	// 登记发生在弹窗渲染过程中：弹窗接管指针时只有这类来源允许继续悬浮，
	// 被弹窗盖住的下层控件即使矩形重合也不会透出提示。
	// 弹层关闭后也不能凭旧矩形继续判定悬浮。
	bool m_FromPopup = false;
	bool m_ForcedHover = false;
	float m_FadeTime = 0.75f;
	float m_FontSize = ui_token::tooltip::FONT_SIZE;
	bool m_SmallInstant = false;
	bool m_HoverByRect = false;
	bool m_Immediate = false;
	bool m_Fallback = false;
	EQmTooltipPlacement m_Placement = EQmTooltipPlacement::AUTO;
	uint64_t m_RegisteredFrame = 0;
	std::array<int, 9> m_RegisteredContext{};
	CUIRect m_Anchor{};
	bool m_HasTextAnchor = false;
	uint64_t m_SourceFrame = 0;
	bool m_SourceAvailable = true;
	// 放在末尾，保持既有聚合初始化的字段顺序不变。
	std::shared_ptr<const STooltipImage> m_pImage;
};

// 只记录实际提交的来源证据；没有登记不能证明来源被隐藏或销毁。
inline void QmTooltipRecordSource(CTooltip &Tooltip, uint64_t Frame, const CUIRect &Rect, const CUIRect *pClip, vec2 Pointer, bool HasText = true)
{
	Tooltip.m_SourceFrame = Frame;
	Tooltip.m_SourceAvailable = HasText && Rect.w > 0.0f && Rect.h > 0.0f;
	if(pClip != nullptr)
	{
		const bool Visible = pClip->w > 0.0f && pClip->h > 0.0f &&
				     Rect.x < pClip->x + pClip->w && Rect.x + Rect.w > pClip->x &&
				     Rect.y < pClip->y + pClip->h && Rect.y + Rect.h > pClip->y;
		// 指针仍在来源矩形内、却落在被裁掉的部分，不属于控件之间的间隙。
		Tooltip.m_SourceAvailable &= Visible && (!Rect.Inside(Pointer) || pClip->Inside(Pointer));
	}
}

inline bool QmTooltipSourceInvalidated(const CTooltip &Tooltip, uint64_t Frame)
{
	return Tooltip.m_SourceFrame == Frame && !Tooltip.m_SourceAvailable;
}

inline float QmTooltipDelay(const CTooltip &Tooltip)
{
	return Tooltip.m_SmallInstant || Tooltip.m_Immediate ? 0.0f : Tooltip.m_FadeTime;
}

// 首次悬浮等待后再显示；已显示的气泡允许短暂跨过控件间隙。
class CQmTooltipHoverState
{
	const void *m_pTarget = nullptr;
	double m_VisibleAt = 0.0;
	double m_LastHoveredAt = 0.0;
	bool m_Visible = false;

public:
	static constexpr float FADE_IN_SECONDS = 0.25f;
	static constexpr double SWITCH_GRACE_SECONDS = 0.25;

	float Update(const CTooltip &Tooltip, double Now)
	{
		const void *pTarget = Tooltip.m_pId != nullptr ? Tooltip.m_pId : &Tooltip;
		if(m_pTarget != pTarget)
		{
			if(m_Visible && Now - m_LastHoveredAt > SWITCH_GRACE_SECONDS)
				Clear();
			m_pTarget = pTarget;
			m_VisibleAt = Now + (m_Visible ? -FADE_IN_SECONDS : QmTooltipDelay(Tooltip));
		}
		m_LastHoveredAt = Now;
		const float Seconds = VisibleSeconds(Now);
		m_Visible = Seconds >= 0.0f;
		return Seconds;
	}

	float VisibleSeconds(double Now) const { return static_cast<float>(Now - m_VisibleAt); }

	float RetainAlpha(double Now, bool Animate) const
	{
		if(!m_Visible)
			return 0.0f;
		const double UnhoveredSeconds = Now - m_LastHoveredAt;
		if(!Animate || UnhoveredSeconds <= 0.0)
			return 1.0f;
		// 前 50ms 保持满不透明度以支持跨控件无缝切换；随后平滑淡出，消除 250ms 到期瞬间的硬切闪退。
		constexpr double GRACE_HOLD_SECONDS = 0.05;
		if(UnhoveredSeconds <= GRACE_HOLD_SECONDS)
			return 1.0f;
		const float FadeProgress = std::clamp(static_cast<float>((UnhoveredSeconds - GRACE_HOLD_SECONDS) / (SWITCH_GRACE_SECONDS - GRACE_HOLD_SECONDS)), 0.0f, 1.0f);
		return 1.0f - FadeProgress * FadeProgress;
	}

	bool Retain(double Now, const CTooltip *pSource = nullptr, uint64_t Frame = 0)
	{
		const bool SourceInvalidated = pSource != nullptr && QmTooltipSourceInvalidated(*pSource, Frame);
		if(!SourceInvalidated && m_Visible && Now - m_LastHoveredAt <= SWITCH_GRACE_SECONDS)
			return true;
		Clear();
		return false;
	}

	void Clear()
	{
		m_pTarget = nullptr;
		m_VisibleAt = 0.0;
		m_LastHoveredAt = 0.0;
		m_Visible = false;
	}
};

// 切换锚点时，四条弹簧轨道从可见矩形的位置、尺寸和当前速度继续运动。
class CQmTooltipMotionState
{
	CQmAnimationBackend m_Anim;
	CUIRect m_Target{};
	double m_LastUpdateAt = 0.0;
	bool m_Initialized = false;

	static uint64_t MotionNodeKey()
	{
		return BuildUiAnimNodeKey(static_cast<uint64_t>(str_quickhash("tooltip_motion")), 0);
	}

	void SnapTo(const CUIRect &Target)
	{
		m_Anim.Reset();
		m_Anim.SetValue(MotionNodeKey(), EUiAnimProperty::POS_X, Target.x);
		m_Anim.SetValue(MotionNodeKey(), EUiAnimProperty::POS_Y, Target.y);
		m_Anim.SetValue(MotionNodeKey(), EUiAnimProperty::WIDTH, Target.w);
		m_Anim.SetValue(MotionNodeKey(), EUiAnimProperty::HEIGHT, Target.h);
	}

	CUIRect Sample() const
	{
		const uint64_t NodeKey = MotionNodeKey();
		CUIRect Out = m_Target;
		Out.x = m_Anim.GetValue(NodeKey, EUiAnimProperty::POS_X, m_Target.x);
		Out.y = m_Anim.GetValue(NodeKey, EUiAnimProperty::POS_Y, m_Target.y);
		Out.w = m_Anim.GetValue(NodeKey, EUiAnimProperty::WIDTH, m_Target.w);
		Out.h = m_Anim.GetValue(NodeKey, EUiAnimProperty::HEIGHT, m_Target.h);
		return Out;
	}

public:
	// 保留旧时长供调用方引用，实际移动由 TOOLTIP_MOVE_SPRING 驱动。
	static constexpr double MOVE_SECONDS = 0.16;

	CUIRect Update(const CUIRect &Target, double Now, bool Enabled)
	{
		if(!m_Initialized || !Enabled)
		{
			m_Target = Target;
			m_Initialized = true;
			m_LastUpdateAt = Now;
			SnapTo(Target);
			return Target;
		}
		// 目标变化的那一帧从当前位置启动新轨道（dt=0 不先积分），保证同帧
		// 返回值连续；后续帧按真实时间推进弹簧。
		const bool TargetChanged = m_Target.x != Target.x || m_Target.y != Target.y || m_Target.w != Target.w || m_Target.h != Target.h;
		const float Dt = TargetChanged ? 0.0f : static_cast<float>(std::max(0.0, Now - m_LastUpdateAt));
		m_LastUpdateAt = Now;
		m_Anim.Advance(Dt);
		m_Target = Target;
		const uint64_t NodeKey = MotionNodeKey();
		(void)ResolveUiAnimSpringValue(m_Anim, NodeKey, EUiAnimProperty::POS_X, Target.x, ui_token::motion::TOOLTIP_MOVE_SPRING, 2);
		(void)ResolveUiAnimSpringValue(m_Anim, NodeKey, EUiAnimProperty::POS_Y, Target.y, ui_token::motion::TOOLTIP_MOVE_SPRING, 2);
		(void)ResolveUiAnimSpringValue(m_Anim, NodeKey, EUiAnimProperty::WIDTH, Target.w, ui_token::motion::TOOLTIP_MOVE_SPRING, 2);
		(void)ResolveUiAnimSpringValue(m_Anim, NodeKey, EUiAnimProperty::HEIGHT, Target.h, ui_token::motion::TOOLTIP_MOVE_SPRING, 2);
		return Sample();
	}

	void Clear()
	{
		m_Initialized = false;
		m_Anim.Reset();
	}
};

// 同一气泡持有一个文本容器；位移只改变绘制偏移，内容或排版改变时原地更新。
class CQmTooltipTextCache
{
	STextContainerIndex m_Index;
	std::string m_Text;
	float m_FontSize = 0.0f;
	float m_WrapWidth = 0.0f;
	int m_MaxLines = 0;
	STextContainerLayout m_TextLayout;
	// 保存真实生成的字形范围与断行结果；缓存命中时不重复排版。
	CTextCursor m_Cursor;

public:
	const STextContainerIndex &Index() const { return m_Index; }
	const CTextCursor &LayoutCursor() const { return m_Cursor; }

	template<typename TTextRender>
	void Update(TTextRender &TextRender, CTextCursor Cursor, const std::string &Text)
	{
		const auto Layout = TextRender.GetTextContainerLayout();
		if(m_Index.Valid() && m_TextLayout == Layout && m_Text == Text && m_FontSize == Cursor.m_FontSize && m_WrapWidth == Cursor.m_LineWidth && m_MaxLines == Cursor.m_MaxLines)
			return;

		Cursor.SetPosition(vec2(0, 0));
		try
		{
			// Soft 只换字形，沿用原容器的对齐与上传标志。
			if(m_TextLayout == Layout)
				TextRender.RecreateTextContainerSoft(m_Index, &Cursor, Text.c_str());
			else
				TextRender.RecreateTextContainer(m_Index, &Cursor, Text.c_str());
			if(m_Index.Valid())
				TextRender.PublishTextContainer(m_Index);
			m_Text = Text;
		}
		catch(const std::bad_alloc &)
		{
			// 原地重排会先清掉旧字形，失败后必须作废容器，允许下一帧重新创建。
			TextRender.ReleaseTemporaryTextContainer(m_Index);
			m_Cursor = {};
			return;
		}
		m_FontSize = Cursor.m_FontSize;
		m_WrapWidth = Cursor.m_LineWidth;
		m_MaxLines = Cursor.m_MaxLines;
		m_TextLayout = Layout;
		m_Cursor = std::move(Cursor);
	}

	template<typename TTextRender>
	void Clear(TTextRender &TextRender)
	{
		TextRender.DeleteTextContainer(m_Index);
		m_Index.Reset();
		m_Text.clear();
		m_Cursor = {};
	}
};

// 字形顶点使用不透明白色，最终颜色由气泡渲染传入；不继承前一个控件的透明度或图标字体。
template<typename TTextRender>
class CQmTooltipTextScope
{
	TTextRender &m_TextRender;
	ColorRGBA m_PreviousColor;
	EFontPreset m_PreviousPreset;
	unsigned m_PreviousFlags;

public:
	explicit CQmTooltipTextScope(TTextRender &TextRender, bool Subpixel) :
		m_TextRender(TextRender),
		m_PreviousColor(TextRender.GetTextColor()),
		m_PreviousPreset(TextRender.GetFontPreset()),
		m_PreviousFlags(TextRender.GetRenderFlags())
	{
		m_TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
		m_TextRender.TextColor(ColorRGBA(1, 1, 1, 1));
		m_TextRender.SetRenderFlags(Subpixel ? TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT : 0);
	}

	~CQmTooltipTextScope()
	{
		m_TextRender.SetRenderFlags(m_PreviousFlags);
		m_TextRender.SetFontPreset(m_PreviousPreset);
		m_TextRender.TextColor(m_PreviousColor);
	}

	CQmTooltipTextScope(const CQmTooltipTextScope &) = delete;
	CQmTooltipTextScope &operator=(const CQmTooltipTextScope &) = delete;
};

inline bool QmTooltipAnimate(const CTooltip &Tooltip, bool AnimationEnabled)
{
	return !Tooltip.m_SmallInstant && AnimationEnabled;
}

// 左侧布局放不下时会回落为默认位置；只有真的落在卡片左侧才按侧向弹出处理。
inline bool QmTooltipSidePlaced(const CTooltip &Tooltip, const CUIRect &Rect)
{
	return Tooltip.m_Placement == EQmTooltipPlacement::LEFT && Rect.x + Rect.w <= Tooltip.m_Anchor.x;
}

inline bool QmTooltipRegistered(const CTooltip &Tooltip, uint64_t Frame)
{
	return Tooltip.m_RegisteredFrame == Frame;
}

// 自动配置描述只作兜底，不覆盖本帧已提供的专属说明。
inline bool QmTooltipMayReplace(const CTooltip &Candidate, const CTooltip &Current, uint64_t Frame, bool CurrentHovered)
{
	return !CurrentHovered || !QmTooltipRegistered(Current, Frame) || !Candidate.m_Fallback || Current.m_Fallback;
}

// 标题锚点可补全自动登记的配置提示；内部控件兜底不缩小整行命中区，也不覆盖专属说明。
inline bool QmTooltipMayUpdate(const CTooltip &Current, uint64_t Frame, bool Fallback, bool CurrentHovered, bool HasTextAnchor = false)
{
	return !Fallback || !CurrentHovered || !QmTooltipRegistered(Current, Frame) || (Current.m_Fallback && HasTextAnchor && !Current.m_HasTextAnchor);
}

// 注册与最终绘制共享同一悬浮资格，弹层屏蔽和裁剪变化立即使矩形提示失效。
// 真实 CUi 走 TooltipSourceHovered：弹窗接管指针时，落在弹窗内的来源仍然可悬浮，
// 否则弹窗里的按钮提示永远显示不出来。测试假 UI 没有该方法时退回 MouseHovered。
template<typename TUi>
inline bool QmTooltipHovered(const CTooltip &Tooltip, TUi &Ui)
{
	if(Tooltip.m_ForcedHover)
	{
		// 强制悬浮只跳过“指针必须落在矩形内”这一层，弹层遮挡仍要生效；
		// 否则设置页预览卡的提示会在二级弹层打开后继续浮在最上层。
		if constexpr(requires { Ui.TooltipSourceHoveredForced(&Tooltip.m_Rect, Tooltip.m_FromPopup); })
			return Ui.TooltipSourceHoveredForced(&Tooltip.m_Rect, Tooltip.m_FromPopup);
		return true;
	}
	bool Hovered;
	if constexpr(requires { Ui.TooltipSourceHovered(&Tooltip.m_Rect, Tooltip.m_FromPopup); })
		Hovered = Ui.TooltipSourceHovered(&Tooltip.m_Rect, Tooltip.m_FromPopup);
	else
		Hovered = Ui.MouseHovered(&Tooltip.m_Rect);
	return Hovered && (Tooltip.m_HoverByRect || Ui.HotItem() == Tooltip.m_pId);
}

// 最终绘制核对登记时的页面与悬浮资格；同帧关闭页面或离开裁剪区后不能重新激活。
template<typename TUi>
inline bool QmTooltipActive(const CTooltip &Tooltip, uint64_t Frame, const std::array<int, 9> &Context, TUi &Ui)
{
	return Tooltip.m_OnScreen && QmTooltipRegistered(Tooltip, Frame) && Tooltip.m_RegisteredContext == Context && !QmTooltipSourceInvalidated(Tooltip, Frame) && QmTooltipHovered(Tooltip, Ui);
}

/**
 * A component that manages and renders UI tooltips.
 *
 * Should be among the last components to render.
 */
class CTooltips : public CComponent
{
	CUi *m_pUi = nullptr;
	std::unordered_map<uintptr_t, CTooltip> m_Tooltips;
	std::unordered_map<uintptr_t, CUiConfigHintText> m_ConfigHints;
	std::optional<std::reference_wrapper<CTooltip>> m_ActiveTooltip;
	CQmTooltipHoverState m_HoverState;
	CQmTooltipMotionState m_MotionState;
	CQmTooltipTextCache m_TextCache;
	CTooltip m_DisplayTooltip;
	CTooltip m_CardLabelHint;
	CQmCardLabelHintCache m_CardLabelTexts;
	std::optional<std::array<int, 9>> m_Context;
	uint64_t m_Frame = 1;
	bool m_ConfigHelpInitialized = false;
	std::unordered_map<const void *, const SConfigVariable *> m_ConfigHelp;

	/**
	 * @param Tooltip A reference to the tooltip that should be active.
	 */
	void SetActiveTooltip(CTooltip &Tooltip);
	void DoToolTip(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint, float FontSize, bool SmallInstant, bool HoverByRect, bool Immediate = false, bool Fallback = false, const CUIRect *pAnchor = nullptr, EQmTooltipPlacement Placement = EQmTooltipPlacement::AUTO, bool ForceHover = false, const std::shared_ptr<const STooltipImage> &pImage = {});

	void RecordSource(const void *pId, const CUIRect &Rect);
	void ClearActiveTooltip();
	void ResetPresentation();
	CUi *Ui() const { return m_pUi; }
	ITextRender *TextRender() const;
	IGraphics *Graphics() const;
	bool SettingsPageActive() const;
	std::array<int, 9> TooltipContext() const;

public:
	CTooltips();
	void Init(CUi *pUi, CGameClient *pClient);
	int Sizeof() const override { return sizeof(*this); }

	/**
	 * Adds the tooltip to a cache and renders it when active.
	 *
	 * On the first call to this function, the data passed is cached, afterwards the calls are used to detect if the tooltip should be activated.
	 * 重叠时后登记的专属说明优先，自动配置描述只作兜底。
	 *
	 * @param pId The ID of the tooltip. Usually a reference to some g_Config value.
	 * @param pNearRect Place the tooltip near this rect.
	 * @param pText The text to display in the tooltip.
	 * @param WidthHint 提示最大宽度，-1.0f 表示默认阅读宽度。
	 */
	void DoToolTip(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint = -1.0f);
	// 说明标签不抢占控件的 HotItem，通过可见悬浮区域触发提示。
	void DoToolTipForRect(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint = -1.0f);
	// Bind 面板等需要“先停留再出现”的提示：不使用设置页的即时小字路径，
	// 仍按普通气泡的停留与淡入节奏显示。
	void DoToolTipDelayed(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint = -1.0f);
	void DoToolTipForRectDelayed(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint = -1.0f);
	// 游戏内虚拟光标不跟随系统鼠标位置；调用方已判定悬浮时跳过矩形命中检查。
	void DoToolTipForRectForced(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint = -1.0f);
	// 延迟气泡内追加一张预览图；纹理未就绪时传空指针，等后台任务完成后下一帧补上。
	void DoToolTipWithImage(const void *pId, const CUIRect *pNearRect, const char *pText, const std::shared_ptr<const STooltipImage> &pImage, float WidthHint = -1.0f);
	// 指定气泡首选展开方向：屏幕空间足够时从控件该侧向外弹出，不足则回落默认布局。
	void DoToolTipFromSide(const void *pId, const CUIRect *pNearRect, const char *pText, EQmTooltipPlacement Placement, float WidthHint = -1.0f);
	// 控件显式提供配置绑定；后续普通提示会追加同一命令，保留原说明。
	void DoConfigToolTip(const void *pId, const CUIRect *pNearRect, const void *pValue, const void *pSecondValue = nullptr);

	// 设置页内统一使用即时的小字气泡，独立说明保留自动换行。
	void DoInfoToolTipForRect(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint, float FontSize);

	// 设置内为紧凑深色小字提示，页面外使用普通气泡；均立即显示在控件附近。
	void DoSmallToolTip(const void *pId, const CUIRect *pNearRect, const char *pText, float FontSize, float WidthHint = -1.0f);

	// 从已有配置描述取得选项帮助；命中整行时仍可锚定到标题文本。
	void DoSettingsToolTipForConfig(const void *pId, const CUIRect *pRect, const void *pConfigValue, const CUIRect *pAnchor = nullptr, const void *pSecondConfigValue = nullptr, const char *pSwitchLabel = nullptr);

	// AllowHintSplit=false 是显式退出括号拆分的通道：标签保持整句，不拆成「主标签 + 悬浮注解」。
	// 通用拆分能力默认开启（很多长标签靠它缩略），只有同一张卡里两行会拆成同名时才关掉。
	const char *PrepareCardLabel(const CUIRect *pRect, const char *pText, bool Render, bool AllowHintSplit = true);

	void OnReset() override;
	void OnRender() override;
	void OnShutdown() override { ClearActiveTooltip(); }
	void OnWindowResize() override { ClearActiveTooltip(); }

	// TClient
	void SetFadeTime(const void *pId, float Time);
};

#endif
