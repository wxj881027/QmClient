/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_UI_H
#define GAME_CLIENT_UI_H

#include "QmUi/ColorPickerColor.h"
#include "QmUi/ColorPickerPalette.h"
#include "QmUi/QmAnimationBackend.h"
#include "QmUi/QmCardLabelHints.h"
#include "QmUi/QmDropdown.h"
#include "QmUi/QmPopupPointer.h"
#include "QmUi/QmPopupSource.h"
#include "QmUi/QmUiFormFactor.h"
#include "QmUi/QmUiLifetime.h"
#include "QmUi/UiTokens.h"
#include "components/tooltips.h"
#include "lineinput.h"
#include "ui_rect.h"

#include <base/borrowed_allocator.h>

#include <engine/input.h>
#include <engine/textrender.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class CScrollRegion;
class CTooltips;
class CGameClient;
enum class EQmIcon;
class IClient;
class IGraphics;
class IKernel;
class IOptionalBackdrop;
class CUiScopedQuadBatch;
class CUiScopedGaussianBlur;
class CUiScopedGaussianBlurSuppression;

namespace ui_widget
{
	struct SIconButtonIconDraw;
}

inline float QmUiScaleFactor(int ScalePercent)
{
	return std::clamp(ScalePercent, 50, 200) / 100.0f * QmUiMobileScaleBoost();
}

inline float QmUiVirtualScreenHeight(int ScalePercent)
{
	return 600.0f / QmUiScaleFactor(ScalePercent);
}

inline float QmUiCenteredMargin(const CUIRect &Rect, float PreferredMargin, float MinimumWidth, float MinimumHeight)
{
	const float WidthMargin = (Rect.w - MinimumWidth) * 0.5f;
	const float HeightMargin = (Rect.h - MinimumHeight) * 0.5f;
	return std::clamp(std::min(WidthMargin, HeightMargin), 0.0f, PreferredMargin);
}

inline int QmUiVisibleRows(float AvailableHeight, float ReservedHeight, float RowHeight, int ItemCount, int MaxRows)
{
	if(RowHeight <= 0.0f || ItemCount <= 0 || MaxRows <= 0)
		return 0;
	const int RowsByHeight = std::max(0, (int)((AvailableHeight - ReservedHeight) / RowHeight));
	return std::min({RowsByHeight, ItemCount, MaxRows});
}

// 输入框只能在当前帧于命中区内按下左键时接管，避免拖动其他控件时跨入输入框抢占焦点。
inline bool QmEditBoxShouldStartActivation(bool Inside, bool MouseButtonClicked)
{
	return Inside && MouseButtonClicked;
}

// 纯图标按钮共用正方形绘制和命中区域，保留调用方分配区域的中心。
inline CUIRect QmUiSquareIconButtonRect(const CUIRect &Rect)
{
	const float Side = std::max(0.0f, std::min(Rect.w, Rect.h));
	return CUIRect{Rect.x + (Rect.w - Side) * 0.5f, Rect.y + (Rect.h - Side) * 0.5f, Side, Side};
}

constexpr int UiGaussianBlurTargetDimension(int ScreenDimension)
{
	return ScreenDimension > 0 ? ScreenDimension / 2 + ScreenDimension % 2 : 0;
}

// 多 ROI 局部模糊的声明矩形（物理像素，声明时就地换算）。
struct SBlurPhysRect
{
	int m_X = 0;
	int m_Y = 0;
	int m_W = 0;
	int m_H = 0;
};

// 长边不超过 2560 时，噪点按原生像素生成，避免放大磨砂颗粒。
// 其余情况与模糊源同尺寸，宽高均为屏幕的一半。
constexpr ivec2 UiBlurDestinationSize(int ScreenWidth, int ScreenHeight, IGraphics::EBlurMode Mode)
{
	if(ScreenWidth <= 0 || ScreenHeight <= 0)
		return ivec2(0, 0);
	if(Mode == IGraphics::EBlurMode::NOISE && ScreenWidth <= 2560 && ScreenHeight <= 2560)
		return ivec2(ScreenWidth, ScreenHeight);
	return ivec2(UiGaussianBlurTargetDimension(ScreenWidth), UiGaussianBlurTargetDimension(ScreenHeight));
}

enum class EEditState
{
	NONE,
	START,
	EDITING,
	END,
	ONE_GO
};

template<typename T>
struct SEditResult
{
	EEditState m_State;
	T m_Value;
};

struct SUIAnimator
{
	bool m_Active;
	bool m_ScaleLabel;
	bool m_RepositionLabel;

	std::chrono::nanoseconds m_Time;
	float m_Value;

	float m_XOffset;
	float m_YOffset;
	float m_WOffset;
	float m_HOffset;
};

class IScrollbarScale
{
public:
	virtual ~IScrollbarScale() = default;
	virtual float ToRelative(int AbsoluteValue, int Min, int Max) const = 0;
	virtual int ToAbsolute(float RelativeValue, int Min, int Max) const = 0;
};
class CLinearScrollbarScale : public IScrollbarScale
{
public:
	float ToRelative(int AbsoluteValue, int Min, int Max) const override
	{
		return (AbsoluteValue - Min) / (float)(Max - Min);
	}
	int ToAbsolute(float RelativeValue, int Min, int Max) const override
	{
		return round_to_int(RelativeValue * (Max - Min) + Min + 0.1f);
	}
};
class CLogarithmicScrollbarScale : public IScrollbarScale
{
private:
	int m_MinAdjustment;

public:
	CLogarithmicScrollbarScale(int MinAdjustment)
	{
		m_MinAdjustment = maximum(MinAdjustment, 1); // must be at least 1 to support Min == 0 with logarithm
	}
	float ToRelative(int AbsoluteValue, int Min, int Max) const override
	{
		if(Min < m_MinAdjustment)
		{
			AbsoluteValue += m_MinAdjustment;
			Min += m_MinAdjustment;
			Max += m_MinAdjustment;
		}
		return (std::log(AbsoluteValue) - std::log(Min)) / (float)(std::log(Max) - std::log(Min));
	}
	int ToAbsolute(float RelativeValue, int Min, int Max) const override
	{
		int ResultAdjustment = 0;
		if(Min < m_MinAdjustment)
		{
			Min += m_MinAdjustment;
			Max += m_MinAdjustment;
			ResultAdjustment = -m_MinAdjustment;
		}
		return round_to_int(std::exp(RelativeValue * (std::log(Max) - std::log(Min)) + std::log(Min))) + ResultAdjustment;
	}
};

class IButtonColorFunction
{
public:
	virtual ~IButtonColorFunction() = default;
	virtual ColorRGBA GetColor(bool Active, bool Hovered) const = 0;
};
class CDarkButtonColorFunction : public IButtonColorFunction
{
public:
	ColorRGBA GetColor(bool Active, bool Hovered) const override
	{
		if(Active)
			return ColorRGBA(0.15f, 0.15f, 0.15f, 0.25f);
		else if(Hovered)
			return ColorRGBA(0.5f, 0.5f, 0.5f, 0.25f);
		return ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f);
	}
};
class CLightButtonColorFunction : public IButtonColorFunction
{
public:
	ColorRGBA GetColor(bool Active, bool Hovered) const override
	{
		if(Active)
			return ColorRGBA(1.0f, 1.0f, 1.0f, 0.4f);
		else if(Hovered)
			return ColorRGBA(1.0f, 1.0f, 1.0f, 0.6f);
		return ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f);
	}
};
class CScrollBarColorFunction : public IButtonColorFunction
{
public:
	ColorRGBA GetColor(bool Active, bool Hovered) const override
	{
		if(Active)
			return ColorRGBA(0.9f, 0.9f, 0.9f, 1.0f);
		else if(Hovered)
			return ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		return ColorRGBA(0.8f, 0.8f, 0.8f, 1.0f);
	}
};

class CUi;

// 临时绘制完整界面，结束后恢复调用方的全部嵌套裁剪。
class CUiScopedClipSuspend
{
public:
	explicit CUiScopedClipSuspend(CUi *pUi);
	~CUiScopedClipSuspend();

	CUiScopedClipSuspend(const CUiScopedClipSuspend &) = delete;
	CUiScopedClipSuspend &operator=(const CUiScopedClipSuspend &) = delete;

private:
	CUi *m_pUi;
	std::vector<CUIRect, CBorrowedAllocator<CUIRect>> m_vSavedClips;
};

class CUiScopedQuadBatch
{
public:
	explicit CUiScopedQuadBatch(CUi *pUi);
	~CUiScopedQuadBatch();

	CUiScopedQuadBatch(const CUiScopedQuadBatch &) = delete;
	CUiScopedQuadBatch &operator=(const CUiScopedQuadBatch &) = delete;

private:
	CUi *m_pUi;
};

class CUiScopedGaussianBlur
{
public:
	explicit CUiScopedGaussianBlur(CUi *pUi);
	CUiScopedGaussianBlur(CUi *pUi, float Alpha);
	~CUiScopedGaussianBlur();

	CUiScopedGaussianBlur(const CUiScopedGaussianBlur &) = delete;
	CUiScopedGaussianBlur &operator=(const CUiScopedGaussianBlur &) = delete;

private:
	CUi *m_pUi;
};

class CUiScopedGaussianBlurSuppression
{
public:
	explicit CUiScopedGaussianBlurSuppression(CUi *pUi);
	CUiScopedGaussianBlurSuppression(CUi *pUi, bool Active);
	~CUiScopedGaussianBlurSuppression();

	CUiScopedGaussianBlurSuppression(const CUiScopedGaussianBlurSuppression &) = delete;
	CUiScopedGaussianBlurSuppression &operator=(const CUiScopedGaussianBlurSuppression &) = delete;

private:
	CUi *m_pUi;
	bool m_Active;
};

// 过渡动画期间内容区按动画中的临时矩形出图；命中必须回到目标位置，
// 否则点击会落在正在滑动的控件上。挂起指针输入的作用域只覆盖内容渲染趟，
// 导航栏等目标矩形不受影响的控件仍在同一帧正常响应。
class CUiScopedPointerInputSuppression
{
public:
	explicit CUiScopedPointerInputSuppression(CUi *pUi);
	CUiScopedPointerInputSuppression(CUi *pUi, bool Active);
	~CUiScopedPointerInputSuppression();

	CUiScopedPointerInputSuppression(const CUiScopedPointerInputSuppression &) = delete;
	CUiScopedPointerInputSuppression &operator=(const CUiScopedPointerInputSuppression &) = delete;

private:
	CUi *m_pUi;
	bool m_Active;
};

inline bool UiBatchableRectHasPositiveSize(float Width, float Height)
{
	return Width > 0.0f && Height > 0.0f;
}

inline bool UiQuadBatchHasPendingSubmission(int QuadContainerIndex, size_t SpriteCount)
{
	return QuadContainerIndex >= 0 && SpriteCount > 0;
}

struct SUiQuadBatchSubmissionPlan
{
	bool m_RenderImmediately = false;
	bool m_FlushBeforeQueue = false;
	bool m_QueueSprite = false;
	bool m_LeavesBatchUntouched = false;
};

inline SUiQuadBatchSubmissionPlan UiPlanQuadBatchSubmission(bool BatchActive, int CurrentQuadContainerIndex, const ColorRGBA &CurrentColor, int NextQuadContainerIndex, const ColorRGBA &NextColor)
{
	SUiQuadBatchSubmissionPlan Plan;
	if(NextQuadContainerIndex < 0)
	{
		Plan.m_LeavesBatchUntouched = true;
		return Plan;
	}

	if(!BatchActive)
	{
		Plan.m_RenderImmediately = true;
		return Plan;
	}

	if(CurrentQuadContainerIndex != -1 && (CurrentQuadContainerIndex != NextQuadContainerIndex || CurrentColor != NextColor))
		Plan.m_FlushBeforeQueue = true;

	Plan.m_QueueSprite = true;
	return Plan;
}

// 逐字色段是否逐项相同：条数、起点、长度与两端色全部一致才算相同。
// 只比较 hash 会在碰撞时静默沿用旧颜色，所以重建判定必须精确比较。
inline bool QmColorSplitsEqual(const std::vector<STextColorSplit> &Left, const std::vector<STextColorSplit> &Right)
{
	return Left == Right;
}

// 单条「从首字符到末尾」的色段覆盖全文，此时容器底色不会被任何字符看到。
// 多段色段是否拼满全文依赖文本长度，缓存判定不为此引入逐帧文本扫描。
inline bool QmColorSplitsCoverAllText(const std::vector<STextColorSplit> &Splits)
{
	return !Splits.empty() && Splits.front().m_CharIndex == 0 && Splits.front().m_Length == -1;
}

class CUIElement
{
	friend class CUi;

	CUi *m_pUI = nullptr;
	CQmUiLifetime m_Lifetime;

	CUIElement(CUi *pUI, int RequestedRectCount) { Init(pUI, RequestedRectCount); }

public:
	struct SUIElementRect
	{
		CUIElement *m_pParent;

	public:
		int m_UIRectQuadContainer;
		STextContainerIndex m_UITextContainer;

		float m_X;
		float m_Y;
		float m_Width;
		float m_Height;
		float m_Rounding;
		int m_Corners;
		float m_BackgroundAlphaScale;

		std::string m_Text;
		int m_ReadCursorGlyphCount;
		std::array<EQmIcon, 8> m_aQmIcons;
		int m_NumQmIcons;
		STextContainerLayout m_TextLayout;
		float m_FontSize;
		int m_TextAlign;
		float m_LabelMaxWidth;
		int m_LabelFlags;
		int m_LineCount;
		float m_BiggestCharacterHeight;

		CTextCursor m_Cursor;

		ColorRGBA m_TextColor;
		ColorRGBA m_TextOutlineColor;

		// 容器顶点里已经烘入逐字色段（SLabelProperties::m_vColorSplits）。
		// 色段指纹直接取 m_Cursor.m_vColorSplits：它和建容器用的是同一份光标数据，
		// 精确可比较，也不必再复制一份色段。
		bool m_TextColorBaked;
		// 建容器时烘入的调用方文字颜色：色段没覆盖到的字符用它，绘制时不再乘色。
		ColorRGBA m_TextColorBakedBase;

		SUIElementRect();

		ColorRGBA m_QuadColor;

		// 容器烘入的颜色是否仍与本次请求一致。色段要逐项相同（含「有 → 无」）；
		// 色段没覆盖全文时，未被覆盖字符用的底色也参与比较；覆盖全文时底色看不见，
		// 调用方换色不需要重建。缓存判定与重建判定都只走这一处，避免两边失配。
		bool BakedColorMatches(const std::vector<STextColorSplit> &Splits, const ColorRGBA &CurrentTextColor) const
		{
			if(m_TextColorBaked != !Splits.empty() || !QmColorSplitsEqual(m_Cursor.m_vColorSplits, Splits))
				return false;
			return !m_TextColorBaked || QmColorSplitsCoverAllText(Splits) || m_TextColorBakedBase == CurrentTextColor;
		}

		// 绘制容器时乘在顶点上的底色。色段已经烘进顶点，烘色后再乘调用方颜色
		// 会二次染色，所以烘色容器固定用白色，只保留淡入淡出系数。
		ColorRGBA TextContainerTint() const
		{
			return m_TextColorBaked ? ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f) : m_TextColor;
		}

		void Reset();
		void Draw(const CUIRect *pRect, ColorRGBA Color, int Corners, float Rounding);
	};

protected:
	CUi *Ui() const { return m_pUI; }
	std::vector<SUIElementRect> m_vUIRects;

public:
	CUIElement() = default;
	CUIElement(const CUIElement &) = delete;
	CUIElement &operator=(const CUIElement &) = delete;
	CUIElement(CUIElement &&) = delete;
	CUIElement &operator=(CUIElement &&) = delete;
	~CUIElement();

	void Init(CUi *pUI, int RequestedRectCount);
	// 仅将资源分配失败转换为 false；其它异常与 Init 的前置条件保持。
	bool TryInit(CUi *pUI, int RequestedRectCount);

	SUIElementRect *Rect(size_t Index)
	{
		return &m_vUIRects[Index];
	}

	bool AreRectsInit()
	{
		return !m_vUIRects.empty();
	}

	bool IsRegistered() const { return m_pUI != nullptr; }
	CQmUiLifetime::CWeakRef WeakRef() { return m_Lifetime.WeakRef(); }

	void InitRects(int RequestedRectCount);
};

struct SLabelProperties
{
	float m_MaxWidth = -1;
	// 行间额外留白（像素）。0 表示沿用渲染器默认行距（等于字号），
	// 多行正文需要呼吸感时由调用方按字号比例给出。
	float m_LineSpacing = 0.0f;
	bool m_DisallowNewline = false;
	bool m_StopAtEnd = false;
	bool m_EllipsisAtEnd = false;
	bool m_EnableWidthCheck = true;
	float m_MinimumFontSize = 5.0f;
	// 缩字号的档位（UI 单位）。1 = 逐档整数，与历史行为一致；0.5 = 半档，
	// 悬浮收缩这类「可用宽度逐帧变化」的场合看起来是连续缩放而不是一格一格跳。
	// 档位只决定精度，不影响测量次数上限：内部用二分夹逼，细档反而比逐档递减更少调用。
	float m_FontSizeStep = 1.0f;
	std::vector<STextColorSplit> m_vColorSplits;
	// 文本被裁剪时自动登记完整内容提示；pTooltipText 供分段绘制（搜索高亮）
	// 用完整字符串覆盖当前分段的文本。
	const void *m_pTooltipId = nullptr;
	const char *m_pTooltipText = nullptr;

	void SetColor(const ColorRGBA &Color);
};

class CLabelResult
{
public:
	bool m_Truncated;
};

enum EButtonFlags : unsigned
{
	BUTTONFLAG_NONE = 0,
	BUTTONFLAG_LEFT = 1 << 0,
	BUTTONFLAG_RIGHT = 1 << 1,
	BUTTONFLAG_MIDDLE = 1 << 2,

	BUTTONFLAG_ALL = BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT | BUTTONFLAG_MIDDLE,
	// 新按下按当前命中位置处理，不依赖上一帧的 HotItem。
	BUTTONFLAG_CURRENT_HIT = 1 << 3,
};

struct SMenuButtonProperties
{
	vec4 m_CornerRadiusScale{1.0f, 1.0f, 1.0f, 1.0f};
	int m_Checked = 0;
	bool m_Enabled = true;
	bool m_HintRequiresStringCheck = false;
	bool m_HintCanChangePositionOrSize = false;
	bool m_UseIconFont = false;
	bool m_ShowDropDownIcon = false;
	int m_Corners = IGraphics::CORNER_ALL;
	float m_Rounding = ui_token::radius::BASE;
	float m_FontFactor = 0.0f;
	float m_FontSize = -1.0f;
	std::optional<ColorRGBA> m_Color;
	unsigned m_Flags = BUTTONFLAG_LEFT;
};

class CUIElementBase
{
private:
	static CUi *ms_pUi;

public:
	static void Init(CUi *pUI) { ms_pUi = pUI; }

	IClient *Client() const;
	IGraphics *Graphics() const;
	IInput *Input() const;
	ITextRender *TextRender() const;
	CUi *Ui() const { return ms_pUi; }
};

class CButtonContainer
{
};

struct SValueSelectorProperties
{
	typedef void (*FValueSelectorFormatCallback)(int64_t Value, char *pBuf, int BufSize, int Base, int HexPrefix);
	typedef bool (*FValueSelectorParseCallback)(const char *pText, int64_t &Value, int Base);

	bool m_UseScroll = true;
	int64_t m_Step = 1;
	float m_Scale = 1.0f;
	bool m_IsHex = false;
	int m_HexPrefix = 6;
	ColorRGBA m_Color = ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f);
	int m_TextAlign = TEXTALIGN_ML;
	bool m_SelectAllOnActivate = true;
	FValueSelectorFormatCallback m_pfnFormatValue = nullptr;
	FValueSelectorParseCallback m_pfnParseValue = nullptr;
};

inline float QmFitSingleLineFontSize(float PreferredSize, float MinimumSize, float TextWidth, float AvailableWidth)
{
	if(PreferredSize <= 0.0f || MinimumSize <= 0.0f || TextWidth <= 0.0f || AvailableWidth <= 0.0f || TextWidth <= AvailableWidth)
		return PreferredSize;
	return std::clamp(PreferredSize * AvailableWidth / TextWidth, MinimumSize, PreferredSize);
}

/**
 * Type safe UI ID for popup menus.
 */
struct SPopupMenuId
{
};

/**
 * 跨帧保留文本容器、仅在文本或布局变化时重建的文本，用于每帧渲染的文本。
 * 颜色在渲染时应用，因此修改颜色不会重建容器。
 *
 * 容器必须在文本渲染丢弃其容器前用 @link Reset @endlink 释放，
 * 这发生在窗口大小变化与语言切换时。
 */
class CCachedText
{
	STextContainerIndex m_TextContainerIndex;
	std::string m_Text;
	float m_FontSize = -1.0f;
	float m_LineWidth = -1.0f;
	int m_CursorFlags = 0;
	STextContainerLayout m_TextLayout;
	STextBoundingBox m_BoundingBox = {0.0f, 0.0f, 0.0f, 0.0f};
	float m_MaxCharacterHeight = 0.0f;
	float m_AlignedFontSize = 0.0f;
	// 记录创建容器的渲染器，析构时才能归还容器；仅 Update 成功创建后非空。
	ITextRender *m_pTextContainerOwner = nullptr;

public:
	CCachedText() = default;
	// 复制会导致两个所有者共享同一个文本容器。
	CCachedText(const CCachedText &) = delete;
	CCachedText &operator=(const CCachedText &) = delete;
	// 析构必须归还容器：CUi::RenderTime 等便捷重载会在栈上创建临时对象，
	// 漏归还的容器会一直留在文本渲染器的容器表里（use_count 归 1），
	// 下次窗口尺寸/UI 缩放变化时触发 text.cpp 的“container was forgotten”断言。
	~CCachedText();

	void Update(ITextRender *pTextRender, const char *pText, float FontSize, float LineWidth = -1.0f, int CursorFlags = TEXTFLAG_RENDER);
	void Render(ITextRender *pTextRender, vec2 Pos, ColorRGBA Color) const;
	void Reset(ITextRender *pTextRender);

	float Width() const { return m_BoundingBox.m_W; }
	float MaxCharacterHeight() const { return m_MaxCharacterHeight; }
	float AlignedFontSize() const { return m_AlignedFontSize; }
};

struct SPopupMenuProperties
{
	int m_Corners = IGraphics::CORNER_ALL;
	ColorRGBA m_BorderColor = ColorRGBA(0.5f, 0.5f, 0.5f, 0.75f);
	ColorRGBA m_BackgroundColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.75f);
	bool m_AutoReposition = true;
	// 二级界面大弹窗：打开时在当前视口内居中显示，不锚定触发元素；
	// 搭配 m_BlockUnderlyingScroll / m_BlockUnderlyingPointerInput 锁定下层页面的滚动与指针交互。
	bool m_CenterInViewport = false;
	// 开关缩放动画：入场从锚点方向展开（锚点对齐弹窗）或中心缩放 92%→100%
	//（无锚点弹窗），模态面板上滑 8px；出场对称收缩渐隐后移除。
	// 默认启用——转场连续性是全局设计语言，特殊场景（如纯逻辑占位弹窗）
	// 显式置 false 退出，不允许新增静默硬切弹窗。
	bool m_Animate = true;
	bool m_ClipToViewport = false;
	bool m_BlockUnderlyingScroll = false;
	bool m_BlockUnderlyingPointerInput = false;
	bool m_RequireSourceRefresh = false;
	// 二级面板关闭后仅在来源控件重新参与渲染时恢复焦点。
	bool m_ReturnFocus = false;
	bool m_IgnoreOpeningClick = false;
	// 非阻断弹层内部按下不抢 capture：气泡确认这类带按钮的弹层需要，
	// 否则第一次点击会被外层吞掉，表现为「按钮要点两下」。
	bool m_PressInsideGoesToContent = false;
	float m_ContentInset = -1.0f;
	std::function<void()> m_OnClosed;
	// 使用 CUi::PopupSourceFrame()，主循环 PerfFrame 不代表实际 UI 更新次数。
	uint64_t m_SourceFrame = 0;
	CUIRect m_Viewport{};
	// 有效时弹窗外框同时包裹该锚点矩形（如下拉框的触发按钮），边框把按钮
	// 与列表画成一个整体；仅当锚点与弹窗水平对齐时才实际包裹。
	bool m_HasAnchorSurface = false;
	CUIRect m_AnchorSurface{};
};

enum class EUiWheelOwnerPriority
{
	PAGE = 0,
	COMPOSITE_CONTROL = 1,
	POPUP = 2,
};

constexpr bool QmHotScrollRegionPriorityWins(EUiWheelOwnerPriority Current, EUiWheelOwnerPriority Candidate)
{
	return static_cast<int>(Candidate) >= static_cast<int>(Current);
}

class CScrollWheelOwnership
{
public:
	bool BeginFrame(uint64_t FrameId, float RawDelta, bool AltPressed)
	{
		if(FrameStarted(FrameId))
			return false;
		m_vOwners.clear();
		m_FrameId = FrameId;
		m_RawDelta = RawDelta * (AltPressed ? 3.0f : 1.0f);
		m_NextOrder = 0;
		m_HasFrame = true;
		m_Consumed = false;
		return true;
	}

	bool FrameStarted(uint64_t FrameId) const { return m_HasFrame && m_FrameId == FrameId; }

	void Register(const void *pOwnerId, EUiWheelOwnerPriority Priority, bool Eligible)
	{
		if(pOwnerId == nullptr)
			return;
		const auto It = std::find_if(m_vOwners.begin(), m_vOwners.end(), [pOwnerId](const SOwner &Owner) { return Owner.m_pId == pOwnerId; });
		if(It != m_vOwners.end())
		{
			It->m_Priority = Priority;
			It->m_Eligible = Eligible;
			It->m_Order = ++m_NextOrder;
			return;
		}
		m_vOwners.push_back({pOwnerId, Priority, ++m_NextOrder, Eligible});
	}

	bool TryConsume(const void *pOwnerId, float *pDelta)
	{
		if(pOwnerId == nullptr || pDelta == nullptr || m_Consumed || m_RawDelta == 0.0f)
			return false;
		const SOwner *pWinner = nullptr;
		for(const SOwner &Owner : m_vOwners)
		{
			if(!Owner.m_Eligible)
				continue;
			if(pWinner == nullptr || static_cast<int>(Owner.m_Priority) > static_cast<int>(pWinner->m_Priority) ||
				(Owner.m_Priority == pWinner->m_Priority && Owner.m_Order > pWinner->m_Order))
				pWinner = &Owner;
		}
		if(pWinner == nullptr || pWinner->m_pId != pOwnerId)
			return false;
		*pDelta = m_RawDelta;
		m_Consumed = true;
		return true;
	}

private:
	struct SOwner
	{
		const void *m_pId = nullptr;
		EUiWheelOwnerPriority m_Priority = EUiWheelOwnerPriority::PAGE;
		uint64_t m_Order = 0;
		bool m_Eligible = false;
	};

	std::vector<SOwner> m_vOwners;
	uint64_t m_FrameId = 0;
	float m_RawDelta = 0.0f;
	uint64_t m_NextOrder = 0;
	bool m_HasFrame = false;
	bool m_Consumed = false;
};

struct SQmWheelOwnerCandidate
{
	const void *m_pOwnerId = nullptr;
	EUiWheelOwnerPriority m_Priority = EUiWheelOwnerPriority::PAGE;
	CUIRect m_HotRect{};
	bool m_Eligible = false;
};

inline void QmRegisterWheelOwnerCandidate(CScrollWheelOwnership &Ownership, const SQmWheelOwnerCandidate &Candidate, const vec2 &PointerPosition, bool UiEnabled)
{
	const bool PointerInside =
		PointerPosition.x >= Candidate.m_HotRect.x &&
		PointerPosition.x <= Candidate.m_HotRect.x + Candidate.m_HotRect.w &&
		PointerPosition.y >= Candidate.m_HotRect.y &&
		PointerPosition.y <= Candidate.m_HotRect.y + Candidate.m_HotRect.h;
	Ownership.Register(Candidate.m_pOwnerId, Candidate.m_Priority, Candidate.m_Eligible && UiEnabled && PointerInside);
}

inline bool QmTryConsumeWheel(CScrollWheelOwnership &Ownership, const void *pOwnerId, float *pDelta)
{
	return Ownership.TryConsume(pOwnerId, pDelta);
}
class CUiDoubleClickState
{
	const void *m_pLastId = nullptr;
	float m_LastTime = -1.0f;
	vec2 m_LastPos = vec2(-1.0f, -1.0f);

public:
	void Reset() { m_pLastId = nullptr; }
	bool Click(const void *pId, float Time, vec2 Pos, float MaxDistance)
	{
		if(m_pLastId == pId && Time - m_LastTime < 0.5f && distance(m_LastPos, Pos) <= MaxDistance)
		{
			Reset();
			return true;
		}
		m_pLastId = pId;
		m_LastTime = Time;
		m_LastPos = Pos;
		return false;
	}
};

class CUi
{
public:
	/**
	 * These enum values are returned by popup menu functions to specify the behavior.
	 */
	enum EPopupMenuFunctionResult
	{
		/**
		 * The current popup menu will be kept open.
		 */
		POPUP_KEEP_OPEN = 0,

		/**
		 * The current popup menu will be closed.
		 */
		POPUP_CLOSE_CURRENT = 1,

		/**
		 * The current popup menu and all popup menus above it will be closed.
		 */
		POPUP_CLOSE_CURRENT_AND_DESCENDANTS = 2,
	};

	/**
	 * Callback that draws a popup menu.
	 *
	 * @param pContext The context object of the popup menu.
	 * @param View The UI rect where the popup menu's contents should be drawn.
	 * @param Active Whether this popup is active (the top-most popup).
	 * Only the active popup should handle key and mouse events.
	 *
	 * @return Value from the @link EPopupMenuFunctionResult @endlink enum.
	 */
	typedef EPopupMenuFunctionResult (*FPopupMenuFunction)(void *pContext, CUIRect View, bool Active);

	/**
	 * Callback that is called when one or more popups are closed.
	 */
	typedef std::function<void()> FPopupMenuClosedCallback;

	/**
	 * Represents the aggregated state of current touch events to control a user interface.
	 */
	class CTouchState
	{
		friend class CUi;

		bool m_SecondaryPressedNext = false;
		float m_SecondaryActivationTime = 0.0f;
		vec2 m_SecondaryActivationDelta = vec2(0.0f, 0.0f);
		bool m_DirectTracking = false;
		bool m_DirectBlocked = false;
		bool m_DirectStarted = false;
		bool m_DirectCancelled = false;
		bool m_DirectMoved = false;
		bool m_DirectLongPress = false;
		bool m_DirectDragging = false;
		bool m_DirectScrolling = false;
		IInput::CTouchFinger m_DirectFinger{};
		std::chrono::nanoseconds m_DirectPressTime{};
		vec2 m_DirectStartPosition = vec2(0.0f, 0.0f);
		vec2 m_DirectWindowSize = vec2(0.0f, 0.0f);

	public:
		bool m_AnyPressed = false;
		bool m_PrimaryPressed = false;
		bool m_SecondaryPressed = false;
		bool m_TapReleased = false;
		vec2 m_PrimaryPosition = vec2(-1.0f, -1.0f);
		vec2 m_PrimaryDelta = vec2(0.0f, 0.0f);
		vec2 m_ScrollAmount = vec2(0.0f, 0.0f);
	};

private:
	struct SQuadBatchRectContainer
	{
		float m_Width = 0.0f;
		float m_Height = 0.0f;
		float m_Rounding = 0.0f;
		int m_Corners = 0;
		int m_QuadContainerIndex = -1;
	};

	bool m_Enabled;
	int m_RenderOnlyDepth = 0;
	int m_BackgroundRenderDepth = 0;
	int m_PointerInputSuppressDepth = 0;
	int m_ContentDrawDepth = 0;
	int m_PreLayoutInputDepth = 0;
	float m_DropDownFontSize = -1.0f;
	// 仅客户端绑定；地图编辑器保留自己的控件样式。
	CUiV2AnimationRuntime *m_pQmAnimationRuntime = nullptr;
	// 气泡由 CUi 持有，生命周期与 UI 一致；配置页、服务器列表与通用控件共用同一实例。
	mutable CTooltips m_Tooltips;
	bool m_TooltipsInitialized = false;
	bool m_CardLabelHintsEnabled = false;
	SUiTheme m_QmControlTheme{};
	std::array<unsigned, 6> m_aQmControlThemeConfig{};
	bool m_HasQmControlTheme = false;
	mutable int m_QuadBatchDepth = 0;
	mutable int m_QuadBatchContainerIndex = -1;
	mutable ColorRGBA m_QuadBatchColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	mutable std::vector<IGraphics::SRenderSpriteInfo> m_vQuadBatchSprites;
	mutable std::vector<SQuadBatchRectContainer> m_vQuadBatchRectContainers;
	std::vector<float> m_vGaussianBlurScopeAlphas;
	int m_GaussianBlurSuppressionDepth = 0;
	IGraphics::CRenderTargetHandle m_GaussianBlurSource;
	std::array<IGraphics::CRenderTargetHandle, IGraphics::DUAL_KAWASE_PYRAMID_LEVELS> m_aGaussianBlurTemporary;
	IGraphics::CRenderTargetHandle m_GaussianBlurTarget;
	// ROI 尺寸随聊天内容变化时目标集按尺寸缓存复用，避免逐帧销毁重建（销毁走 DeviceWaitIdle）。
	struct SBlurTargetSet
	{
		int m_Width = 0;
		int m_Height = 0;
		int m_TargetWidth = 0;
		int m_TargetHeight = 0;
		int m_Mode = -1;
		IGraphics::CRenderTargetHandle m_Source;
		std::array<IGraphics::CRenderTargetHandle, IGraphics::DUAL_KAWASE_PYRAMID_LEVELS> m_aTemporary;
		IGraphics::CRenderTargetHandle m_Destination;
	};
	std::vector<SBlurTargetSet> m_vGaussianBlurTargetCache;
	std::vector<SBlurTargetSet> m_vGaussianBlurPendingDestroy;
	uint64_t m_GaussianBlurForceFullFrame = 0;
	void RetireCurrentBlurTargetSetToCache();
	void AddBlurTargetSetToCache(SBlurTargetSet &&Set);
	SBlurTargetSet AcquireBlurTargetSet(int BlurWidth, int BlurHeight, int DestinationWidth, int DestinationHeight, int BlurMode, bool DualKawase);
	// 多 ROI 局部模糊（第二刀任务 1）：最多 3 个独立小框各自备一套目标集；
	// 面板按包含关系选框绘制，总面积过半时统一回退全屏单集（仍走下方单集路径）。
	struct SPreparedBlurBox
	{
		int m_X = 0;
		int m_Y = 0;
		int m_W = 0;
		int m_H = 0;
		SBlurTargetSet m_Set;
	};
	std::vector<SPreparedBlurBox> m_vPreparedBlurBoxes;
	uint64_t m_BlurBoxesFrame = 0;
	void RetirePreparedBlurBoxesToCache();
	// 世界/菜单背景离屏层：多采样附件在 End 时 resolve，模糊只采样 resolve 图。
	IGraphics::CRenderTargetHandle m_BackgroundLayerTarget;
	int m_BackgroundLayerWidth = 0;
	int m_BackgroundLayerHeight = 0;
	int m_BackgroundLayerSamples = 0;
	bool m_BackgroundLayerActive = false;
	uint64_t m_BackgroundFrame = 0;
	// 背景边界和前景叠层各准备一次快照。
	uint64_t m_BackgroundBlurFrame = 0;
	uint64_t m_OverlayBlurFrame = 0;
	int m_GaussianBlurWidth = 0;
	int m_GaussianBlurHeight = 0;
	int m_GaussianBlurTargetWidth = 0;
	int m_GaussianBlurTargetHeight = 0;
	int m_GaussianBlurMode = -1;
	// 多 ROI 局部模糊：本帧各面板在绘制时就地声明的物理像素矩形列表（声明时刻屏幕映射仍是 UI 坐标，
	// 边界时刻可能是游戏坐标，故必须在声明时换算）；帧滚动后冻结为上一帧列表供边界预判。
	std::vector<SBlurPhysRect> m_vGaussianBlurDeclared;
	uint64_t m_GaussianBlurDeclaredFrame = 0;
	std::vector<SBlurPhysRect> m_vGaussianBlurPrevDeclared;
	// 本次准备实际采用的 ROI 物理矩形（全屏时即整屏）；最终绘制的 UV 与兜底判断都看它。
	int m_GaussianBlurRoiX = 0;
	int m_GaussianBlurRoiY = 0;
	int m_GaussianBlurRoiW = 0;
	int m_GaussianBlurRoiH = 0;
	bool m_GaussianBlurPrepared = false;
	uint64_t m_GaussianBlurPreparedFrame = 0;
	// 记录显式指定的离屏目标。同一帧切换来源后要重新生成模糊。
	IGraphics::CRenderTargetHandle m_GaussianBlurSourceTarget;
	// 同帧失败闩：捕获/模糊在某一帧失败后，同帧后续矩形直接跳过重试，
	// 避免对同一帧反复 FlushQuadBatch + 背板捕获 + 模糊提交（失败风暴）。
	uint64_t m_GaussianBlurFailedFrame = 0;

	const void *m_pHotItem = nullptr;
	const void *m_pActiveItem = nullptr;
	const void *m_pLastActiveItem = nullptr; // only used internally to track active CLineInput
	const void *m_pInteractionContext = nullptr;
	const char *m_pInteractionCardId = nullptr;
	const SPopupMenuId *m_pRenderingPopupId = nullptr;
	CLineInput *m_pTrackedTextInput = nullptr;
	const SPopupMenuId *m_pTrackedTextPopupId = nullptr;
	CQmUiInteractionSource m_TextInputSource;
	struct SPopupFocus
	{
		const void *m_pItem = nullptr;
		CLineInput *m_pTextInput = nullptr;
		const SPopupMenuId *m_pPopupId = nullptr;
		CQmUiInteractionSource m_Source;
		uint64_t m_Frame = 0;
		// 只有 Tab/方向键导航设置的焦点才画焦点环；鼠标点击与弹层关闭的焦点恢复不画。
		bool m_FromKeyboard = false;
	};
	SPopupFocus m_KeyboardFocus;
	SPopupFocus m_PendingPopupFocus;
	void RestorePopupFocus(const void *pId, CLineInput *pLineInput = nullptr);
	void UpdateEditBoxFocus(CLineInput *pLineInput, const CUIRect &HitRect);
	void QueuePopupFocusRestore(const SPopupFocus &Focus);
	void TrackActiveTextInput(CLineInput *pLineInput);
	void ReleaseTrackedTextInput();
	void PruneInteractionSources(bool AllowPreviousFrame);
	friend class CUiScopedInteractionOwner;
	const void *m_pBecomingHotItem = nullptr;
	CScrollRegion *m_pHotScrollRegion = nullptr;
	CScrollRegion *m_pBecomingHotScrollRegion = nullptr;
	EUiWheelOwnerPriority m_BecomingHotScrollRegionPriority = EUiWheelOwnerPriority::PAGE;
	bool m_UnderlyingScrollBlocked = false;
	bool m_RenderingPopupMenus = false;
	bool m_MenuUiFirstWheelPerf = false;
	CScrollWheelOwnership m_WheelOwnership;
	bool m_ActiveItemValid = false;

	int m_ActiveButtonLogicButton = -1;
	int m_ActiveDraggableButtonLogicButton = -1;
	CUiDoubleClickState m_DoubleClickState;
	const void *m_pLastEditingItem = nullptr;
	const void *m_pLastActiveScrollbar = nullptr;
	int m_ScrollbarValue = 0;
	float m_ActiveScrollbarOffset = 0.0f;
	class CValueSelectorState
	{
	public:
		int m_Button = -1;
		bool m_DidScroll = false;
		float m_ScrollValue = 0.0f;
		CLineInputNumber m_NumberInput;
		const void *m_pLastTextId = nullptr;
	};
	CValueSelectorState m_ActiveValueSelectorState;

	vec2 m_UpdatedMousePos = vec2(0.0f, 0.0f); // in window screen space
	vec2 m_UpdatedMouseDelta = vec2(0.0f, 0.0f); // in window screen space
	vec2 m_MousePos = vec2(0.0f, 0.0f); // in gui space
	vec2 m_MouseDelta = vec2(0.0f, 0.0f); // in gui space
	unsigned m_UpdatedMouseButtons = 0;
	unsigned m_MouseButtons = 0;
	unsigned m_LastMouseButtons = 0;
	// 异步渲染期间 UI 更新可能跨过多个主循环。鼠标按下/抬起若只靠 Update
	// 轮询，完整点击可能落在两次可见帧之间而丢失；在 OnInput 里锁存边沿，
	// 下一次 Update 至少输出一个按下脉冲，再在下一可见帧释放。
	unsigned m_LatchedMouseButtons = 0;
	unsigned m_MouseEventButtons = 0;
	unsigned m_MouseButtonsBlockedUntilRelease = 0;
	unsigned m_PendingMousePresses = 0;
	// 每帧最多激活一个按钮：触摸按下导致页面切换后，原位置的另一个按钮
	// 会在同一帧读到同一次按下/抬起，产生双重点击。
	bool m_ButtonActivatedThisFrame = false;
	CTouchState m_TouchState;
	bool m_DirectTouchInput = false;
	const void *m_pTouchDragId = nullptr;
	CScrollRegion *m_pTouchScrollRegion = nullptr;
	EUiWheelOwnerPriority m_TouchScrollPriority = EUiWheelOwnerPriority::PAGE;
	bool m_TouchScrollHorizontal = false;
	bool m_TouchScrollRegionSeen = false;
	vec2 m_TouchScrollDelta = vec2(0.0f, 0.0f);
	void UpdateDirectTouchState(CTouchState &State) const;
	void CancelTouchItem();
	bool m_MouseSlow = false;
	bool m_MouseLock = false;
	const void *m_pMouseLockId = nullptr;

	unsigned m_HotkeysPressed = 0;

	enum class EBackButtonOp
	{
		NONE,
		CLICKED,
		DRAGGING,
	};
	EBackButtonOp m_BackButtonOp = EBackButtonOp::NONE;
	vec2 m_BackButtonDragOffset = vec2(0.0f, 0.0f);
	vec2 m_BackButtonInitialMouse = vec2(0.0f, 0.0f);
	CUIRect m_BackButtonRect = {0.0f, 0.0f, 0.0f, 0.0f};
	const char m_BackButtonId = 0;

	std::function<void(const IInput::CEvent &Event)> m_DispatchInputFunction;
	std::function<void()> m_OnBackButtonPressedFunction;

	CUIRect m_Screen;
	int m_LastUiScale = -1;

	friend class CUiScopedClipSuspend;
	friend class CUiScopedPointerInputSuppression;
	std::vector<CUIRect, CBorrowedAllocator<CUIRect>> m_vClips;
	void UpdateClipping();

	struct SPopupMenu
	{
		static constexpr float POPUP_BORDER = 1.0f;
		// 二级菜单内容四周留白。原 4 在视觉上几乎贴边，统一改为 spacing::SM（8），
		// 弹窗内容与圆角外框之间才有可读的呼吸感。
		static constexpr float POPUP_MARGIN = 8.0f;

		const SPopupMenuId *m_pId;
		SPopupMenuProperties m_Props;
		std::shared_ptr<FPopupMenuClosedCallback> m_pOnClosed;
		CQmUiInteractionSource m_Source;
		SPopupFocus m_ReturnFocus;
		uint64_t m_OpenedFrame = 0;
		CUIRect m_Rect;
		void *m_pContext;
		FPopupMenuFunction m_pfnFunc;
		struct SExitLabel
		{
			CUIRect m_Rect;
			std::string m_Text;
			float m_FontSize;
			float m_MinimumFontSize;
			float m_Padding;
			std::optional<ColorRGBA> m_Color;
		};
		std::vector<SExitLabel> m_vExitLabels;
		CUIRect m_ExitListViewport{};
		// 转场动画由引擎 ALPHA 轨道驱动（键 = PopupAnimKey(m_pId)，见
		// ui_popups.cpp）：开场目标 1、出场目标 0，MERGE_TARGET 打断带速度
		// 续接。m_Closing 表示逻辑已关闭、正在播放出场动画（期间不参与任何
		// 输入判定），轨道值归零后由渲染循环移除。
		bool m_Closing = false;
	};
	std::vector<SPopupMenu> m_vPopupMenus;
	// 打开时为活动弹层和正在通知的批次预留空间，关闭只移动回调句柄。
	std::vector<std::shared_ptr<FPopupMenuClosedCallback>, CBorrowedAllocator<std::shared_ptr<FPopupMenuClosedCallback>>> m_vPopupCloseCallbacks;
	void ReservePopupCloseCallbacks(size_t PopupCount);
	size_t QueuePopupCloseCallbacks(size_t FirstPopup) noexcept;
	void InvokePopupCloseCallbacks(size_t FirstCallback) noexcept;
	std::vector<std::weak_ptr<SQmUiSelectionCommit>> m_vPendingSelections;
	bool RegisterSelectionCommit(std::shared_ptr<SQmUiSelectionCommit> &pCommit);
	CQmPopupSourceClock m_PopupSourceClock;
	std::shared_ptr<FPopupMenuClosedCallback> m_pPopupMenuClosedCallback;
	int m_PopupInputDepth = 0;
	bool UnderlyingPointerInputBlocked() const;
	bool CenteredModalPopupOpen() const
	{
		return std::any_of(m_vPopupMenus.begin(), m_vPopupMenus.end(), [](const SPopupMenu &Popup) {
			return !Popup.m_Closing && Popup.m_Props.m_CenterInViewport && Popup.m_Props.m_BlockUnderlyingPointerInput;
		});
	}
	bool WheelInputBlocked(const void *pOwnerId) const;

	static CUi::EPopupMenuFunctionResult PopupMessage(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupConfirm(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSelection(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupColorPicker(void *pContext, CUIRect View, bool Active);

	IClient *m_pClient;
	IGraphics *m_pGraphics;
	IOptionalBackdrop *m_pOptionalBackdrop = nullptr;
	IInput *m_pInput;
	ITextRender *m_pTextRender;
	float m_BackgroundAlphaScale = 1.0f;
	float m_ControlAlphaScale = 1.0f;
	struct SQmCachedIconLabel
	{
		std::string m_Text;
		float m_FontSize;
		float m_PixelScale;
		float m_PixelScaleX;
		int m_Weight;
		EFontPreset m_Preset;
		unsigned m_Flags;
		STextContainerIndex m_Container;
		vec2 m_Size;
		float m_BiggestCharacterHeight;
	};
	mutable std::vector<SQmCachedIconLabel> m_vQmCachedIconLabels;
	bool DrawCachedQmIconLabel(const CUIRect &Rect, const char *pText, float Size, int Align, int Count) const;

	std::vector<CUIElement *> m_vpOwnUIElements; // ui elements maintained by CUi class
	std::vector<CUIElement *> m_vpUIElements;

	int QuadBatchRectContainer(float Width, float Height, float Rounding, int Corners) const;
	void RenderQuadContainerBatchable(int QuadContainerIndex, float X, float Y, const ColorRGBA &Color) const;
	void DestroyGaussianBlurTargets();
	void DestroyBackgroundLayerTarget();
	bool PrepareGaussianBlur(bool RefreshFromBackbuffer);

public:
	// 背景层：世界/菜单背景单独写入多采样离屏目标并 resolve，供模糊采样。
	// 必须在任何前景文字之前调用；失败时返回 false，调用方回退到直接渲染交换链。
	bool BeginBackgroundLayer(ColorRGBA ClearColor);
	void EndBackgroundLayer();
	bool BackgroundLayerActive() const { return m_BackgroundLayerActive; }
	// 标记“背景已结束、前景尚未开始”的帧边界，并准备本帧模糊源。
	// 同一帧重复调用无副作用；未调用时 PrepareGaussianBlur 不会读取交换链。
	void BeginBackgroundFrame(bool AllowUnusedBackdrop = false);
	bool BackgroundFrameBegun() const;

	static const CLinearScrollbarScale ms_LinearScrollbarScale;
	static const CLogarithmicScrollbarScale ms_LogarithmicScrollbarScale;
	static const CDarkButtonColorFunction ms_DarkButtonColorFunction;
	static const CLightButtonColorFunction ms_LightButtonColorFunction;
	static const CScrollBarColorFunction ms_ScrollBarColorFunction;

	static const float ms_FontmodHeight;

	void Init(IKernel *pKernel);
	IClient *Client() const { return m_pClient; }
	uint64_t PopupSourceFrame() const { return m_PopupSourceClock.Frame(); }
	void RefreshInteractionSource(const void *pContext, const char *pCardId);
	void CloseInteractionSource(const void *pContext, const char *pCardId);
	bool HasPendingInteractionSelection() const;
	bool ConsumeMenuUiFirstWheelPerf()
	{
		const bool Result = m_MenuUiFirstWheelPerf;
		m_MenuUiFirstWheelPerf = false;
		return Result;
	}
	IGraphics *Graphics() const { return m_pGraphics; }
	IInput *Input() const { return m_pInput; }
	ITextRender *TextRender() const { return m_pTextRender; }
	// 背景透明度只作用于页面及轨道；控件自身颜色只乘父层显隐系数。
	float ControlAlphaScale() const { return m_ControlAlphaScale; }
	void SetControlAlphaScale(float AlphaScale) { m_ControlAlphaScale = std::clamp(AlphaScale, 0.0f, 1.0f); }
	ColorRGBA ScaleControlAlpha(ColorRGBA Color) const
	{
		Color.a *= m_ControlAlphaScale;
		return Color;
	}
	float BackgroundAlphaScale() const { return m_BackgroundAlphaScale; }
	void SetBackgroundAlphaScale(float AlphaScale) { m_BackgroundAlphaScale = std::clamp(AlphaScale, 0.0f, 1.0f); }
	ColorRGBA ScaleBackgroundAlpha(ColorRGBA Color) const
	{
		Color.a *= m_BackgroundAlphaScale;
		return Color;
	}

	CUi();
	// 内存域仅借用，须存活到CUi及关闭回调存储销毁。
	explicit CUi(IAllocationResource *pPopupCallbackMemory);
	// 两个内存域分别管理关闭回调与裁剪栈，均须覆盖CUi的完整寿命。
	CUi(IAllocationResource *pPopupCallbackMemory, IAllocationResource *pClipMemory);
	~CUi();

	enum EHotkey : unsigned
	{
		HOTKEY_ENTER = 1 << 0,
		HOTKEY_ESCAPE = 1 << 1,
		HOTKEY_UP = 1 << 2,
		HOTKEY_DOWN = 1 << 3,
		HOTKEY_LEFT = 1 << 4,
		HOTKEY_RIGHT = 1 << 5,
		HOTKEY_DELETE = 1 << 6,
		HOTKEY_TAB = 1 << 7,
		HOTKEY_SCROLL_UP = 1 << 8,
		HOTKEY_SCROLL_DOWN = 1 << 9,
		HOTKEY_PAGE_UP = 1 << 10,
		HOTKEY_PAGE_DOWN = 1 << 11,
		HOTKEY_HOME = 1 << 12,
		HOTKEY_END = 1 << 13,
	};

	void ResetUIElement(CUIElement &UIElement) const;

	CUIElement *GetNewUIElement(int RequestedRectCount);

	void AddUIElement(CUIElement *pElement);
	void RemoveUIElement(CUIElement *pElement);
	void OnReset();
	void OnRenderTooltip();
	void OnShutdown();
	void OnElementsReset();
	void OnWindowResize();
	void OnCursorMove(float X, float Y);
	void BeginGaussianBlurScope(float Alpha = 1.0f);
	void EndGaussianBlurScope();
	void BeginGaussianBlurSuppression() { ++m_GaussianBlurSuppressionDepth; }
	void EndGaussianBlurSuppression();
	bool GaussianBlurScopeActive() const { return !m_vGaussianBlurScopeAlphas.empty() && m_GaussianBlurSuppressionDepth == 0; }
	float GaussianBlurScopeAlpha() const { return GaussianBlurScopeActive() ? m_vGaussianBlurScopeAlphas.back() : 0.0f; }
	void RenderGaussianBlur(const CUIRect &Rect, float Alpha = 1.0f, int Corners = IGraphics::CORNER_NONE, float Rounding = 0.0f);
	// 批量绘制入口（如聊天块）在首个模糊面板前预声明本帧并集，令单 ROI 局部模糊一次覆盖全部面板。
	// Rect 为 QmUi 虚拟坐标；未预声明或超出已备 ROI 的面板在绘制时自动回退全屏重备。
	void DeclareGaussianBlurRoi(const CUIRect &Rect);

	// 供 HUD Dynamic Island 等外部消费者复用同一份模糊结果。准备按 PerfFrame 缓存，
	// 目标内容在两次准备之间保持不变；句柄随窗口尺寸/开关销毁重建，消费方须每帧重新取用。
	// 从已绘制的离屏目标准备本帧的模糊源。
	// 必须在该目标本帧内容已写入之后、任何玻璃面板绘制之前调用。
	bool PrepareGaussianBlurFromTarget(IGraphics::CRenderTargetHandle SourceTarget);
	// 在页面绘制完成后、弹层遮罩之前调用。显式离屏来源仍有优先权。
	bool RefreshGaussianBlurFromCurrentBackbuffer();
	bool PrepareGaussianBlur();
	bool GaussianBlurTargetReady() const { return m_GaussianBlurPrepared && m_GaussianBlurTarget.IsValid(); }
	IGraphics::CRenderTargetHandle GaussianBlurTarget() const;
	// 显式来源只服务当前绘制片段；用完立即失效，避免同帧后续 tooltip/玻璃面板
	// 把地图预览的模糊源当成自己的背景。
	void ResetGaussianBlurFromTarget()
	{
		m_GaussianBlurSourceTarget = {};
		m_GaussianBlurPrepared = false;
		m_GaussianBlurPreparedFrame = 0;
		m_BackgroundBlurFrame = 0;
	}

	void SetEnabled(bool Enabled)
	{
		if(m_Enabled && !Enabled)
		{
			CancelTouchInput();
			m_LatchedMouseButtons = 0;
			m_MouseEventButtons = 0;
			m_PendingMousePresses = 0;
		}
		m_Enabled = Enabled;
	}
	bool Enabled() const { return m_Enabled; }
	void BeginPointerInputSuppression() { ++m_PointerInputSuppressDepth; }
	void EndPointerInputSuppression()
	{
		if(m_PointerInputSuppressDepth > 0)
			--m_PointerInputSuppressDepth;
	}
	// 内容过渡趟内为真：绘制仍继续，但指针命中与按钮状态一律按「未按下」处理。
	bool PointerInputSuppressed() const { return m_PointerInputSuppressDepth > 0; }
	void BeginRenderOnly();
	void EndRenderOnly();
	void BeginBackgroundRender(bool ContentDraw = false)
	{
		++m_BackgroundRenderDepth;
		if(ContentDraw)
			++m_ContentDrawDepth;
	}
	void EndBackgroundRender(bool ContentDraw = false)
	{
		if(m_BackgroundRenderDepth > 0)
			--m_BackgroundRenderDepth;
		if(ContentDraw && m_ContentDrawDepth > 0)
			--m_ContentDrawDepth;
	}
	// 文本预热不绘制外观；后台绘制保留外观，但同样禁止交互。
	bool MeasurementOnly() const { return m_RenderOnlyDepth > 0; }
	bool BackgroundRender() const { return m_BackgroundRenderDepth > 0; }
	// 预布局允许输入和测量，但不能重复提交半透明控件。
	bool DrawingSuppressed() const { return m_RenderOnlyDepth > 0 || PreLayoutInput(); }
	bool RenderOnly() const { return m_RenderOnlyDepth > 0 || m_BackgroundRenderDepth > 0; }
	// 动画推进门：只有真正的测量/文字计划趟（BeginRenderOnly）才冻结动画轨道——
	// 否则预热帧会把弹簧直接推到目标，下一帧切换就看不到过渡。
	// 动画推进门：只有「真实出图」状态推进轨道——测量趟（RenderOnlyDepth）
	// 与纯背景趟（console 背景快照等，ContentDrawDepth < BackgroundRenderDepth）
	// 冻结，否则预热帧把弹簧直接推到目标、背景帧凭空创建轨道；声明式卡片桥
	// 的 DRAW 回放（内容出图，两 depth 相等）是最终出图趟，必须推进。
	bool AnimationsBlocked() const { return m_RenderOnlyDepth > 0 || m_ContentDrawDepth != m_BackgroundRenderDepth; }
	// 控件外观的悬浮判定：这是「这个控件现在看起来该不该亮」的唯一入口。
	// 只按渲染层判断——内容 DRAW 回放与最终出图趟有效，测量趟与纯背景趟无效；
	// 不看指针输入是否被上层弹层遮挡，否则同一控件在回放趟与前景趟会给出两种外观。
	bool VisualSurfaceHovered(const CUIRect *pRect) const
	{
		if(m_RenderOnlyDepth != 0 || m_ContentDrawDepth != m_BackgroundRenderDepth)
			return false;
		// 居中模态二级面板覆盖整个视口：页面内容先于弹层绘制，
		// 此时还没有 m_pRenderingPopupId，必须在这里熄灭底层外观悬浮。
		if(m_pRenderingPopupId == nullptr && CenteredModalPopupOpen())
			return false;
		return MouseInside(pRect) && MouseInsideClip();
	}
	// 严格档：在控件外观之外再要求指针没有被上层弹层遮挡（弹层下方不出现悬浮反馈）。
	// 需要这条额外规则时用它，其余外观一律用 VisualSurfaceHovered，避免两套判定漂移。
	bool VisualMouseHovered(const CUIRect *pRect) const
	{
		return VisualSurfaceHovered(pRect) && !UnderlyingPointerInputBlocked();
	}
	// 热控件判定与 VisualMouseHovered 同一可见性语义：测量趟与纯背景趟不可见，
	// 内容 DRAW 回放有效（热控件由同一帧先行的 INPUT 回放趟设置）。
	bool VisualHotItem(const void *pId) const
	{
		if(m_RenderOnlyDepth != 0 || m_ContentDrawDepth != m_BackgroundRenderDepth)
			return false;
		if(m_pRenderingPopupId == nullptr && CenteredModalPopupOpen())
			return false;
		return HotItem() == pId;
	}
	void BeginPreLayoutInput() { ++m_PreLayoutInputDepth; }
	void EndPreLayoutInput()
	{
		if(m_PreLayoutInputDepth > 0)
			--m_PreLayoutInputDepth;
	}
	bool PreLayoutInput() const { return m_PreLayoutInputDepth > 0; }
	void SetDropDownFontSize(float FontSize) { m_DropDownFontSize = FontSize; }
	void SetQmAnimationRuntime(CUiV2AnimationRuntime *pRuntime) { m_pQmAnimationRuntime = pRuntime; }
	CUiV2AnimationRuntime *QmAnimationRuntime() const { return m_pQmAnimationRuntime; }
	void InitTooltips(CGameClient *pClient = nullptr)
	{
		m_Tooltips.Init(this, pClient);
		m_TooltipsInitialized = true;
	}
	CTooltips &Tooltips() { return m_Tooltips; }
	const CTooltips &Tooltips() const { return m_Tooltips; }
	bool CardLabelHintsEnabled() const { return m_CardLabelHintsEnabled; }
	void SetCardLabelHintsEnabled(bool Enabled) { m_CardLabelHintsEnabled = Enabled; }
	const char *PrepareCardLabel(const CUIRect *pRect, const char *pText, bool Render = true, bool AllowHintSplit = true) const;
	void DoConfigTooltip(const void *pId, const CUIRect *pRect, const void *pValue, const void *pSecondValue = nullptr);
	void DoButtonTooltip(const void *pId, const CUIRect *pRect, const char *pText) const;
	void SetKeyboardFocus(const void *pId);
	const void *KeyboardFocusItem() const { return m_KeyboardFocus.m_pItem; }
	bool KeyboardFocusFromKeyboard() const { return m_KeyboardFocus.m_FromKeyboard; }
	int DoButtonGroupKeyboard(const void *const *ppIds, const bool *pEnabled, int Count);
	void DoTooltip(const void *pId, const CUIRect *pNearRect, const char *pText, float WidthHint = -1.0f);
	// FontSize <= 0 表示按提示令牌取字号：设置页用紧凑小字，页面外用 tooltip 令牌，
	// 与普通气泡同源，避免调用点自带一个和全局不一致的魔数。
	void DoSmallTooltip(const void *pId, const CUIRect *pNearRect, const char *pText, float FontSize = -1.0f, float WidthHint = -1.0f);
	CTooltips *QmTooltips() const { return m_TooltipsInitialized ? const_cast<CTooltips *>(&m_Tooltips) : nullptr; }
	const SUiTheme &QmControlTheme();
	float DropDownFontSize() const { return m_DropDownFontSize; }
	void Update();
	void DebugRender(float X, float Y);

	vec2 MousePos() const { return m_MousePos; }
	float MouseX() const { return m_MousePos.x; }
	float MouseY() const { return m_MousePos.y; }
	vec2 MouseDelta() const { return m_MouseDelta; }
	float MouseDeltaX() const { return m_MouseDelta.x; }
	float MouseDeltaY() const { return m_MouseDelta.y; }
	vec2 UpdatedMousePos() const { return m_UpdatedMousePos; }
	vec2 UpdatedMouseDelta() const { return m_UpdatedMouseDelta; }
	bool PointerInputBlocked() const { return UnderlyingPointerInputBlocked(); }
	// 弹窗打开时会接管指针，但弹窗自己的控件仍应有悬浮反馈与提示气泡。
	// 提示组件用这两个入口区分“来源在弹窗内”和“来源被弹窗挡住”。
	bool MouseInsideOpenPopupMenu() const;
	// FromPopup：提示来源登记于弹窗渲染过程。弹窗接管指针时只有这类来源还算悬浮。
	bool TooltipSourceHovered(const CUIRect *pRect, bool FromPopup) const;
	// 强制悬浮用于虚拟屏幕等没有真实指针的场景；弹层接管指针时仍必须被遮挡，
	// 不能因为 ForceHover 绕过弹层判定。
	bool TooltipSourceHoveredForced(const CUIRect *pRect, bool FromPopup) const;
	int LastMouseButton(int Index) const { return QmResolvePointerButtons(m_MouseButtons, m_LastMouseButtons, UnderlyingPointerInputBlocked()).Previous(Index); }
	int MouseButton(int Index) const { return QmResolvePointerButtons(m_MouseButtons, m_LastMouseButtons, UnderlyingPointerInputBlocked()).Held(Index); }
	int MouseButtonClicked(int Index) const { return QmResolvePointerButtons(m_MouseButtons, m_LastMouseButtons, UnderlyingPointerInputBlocked()).Pressed(Index); }
	bool CheckMouseLock()
	{
		if(m_MouseLock && ActiveItem() != m_pMouseLockId)
			DisableMouseLock();
		return m_MouseLock;
	}
	void EnableMouseLock(const void *pId)
	{
		m_MouseLock = true;
		m_pMouseLockId = pId;
	}
	void DisableMouseLock() { m_MouseLock = false; }

	void SetHotItem(const void *pId)
	{
		if(RenderOnly())
			return;
		m_pBecomingHotItem = pId;
	}
	void SetActiveItem(const void *pId)
	{
		if(RenderOnly())
			return;
		m_ActiveItemValid = true;
		m_pActiveItem = pId;
		if(pId)
			m_pLastActiveItem = pId;
	}
	bool FocusTextInput(CLineInput *pLineInput);
	void ReleaseActiveTextInput(CLineInput *pLineInput)
	{
		m_ActiveItemValid = true;
		if(m_pActiveItem == pLineInput)
			m_pActiveItem = nullptr;
		if(m_pLastActiveItem == pLineInput)
			m_pLastActiveItem = nullptr;
		pLineInput->Deactivate();
		if(m_pTrackedTextInput == pLineInput)
		{
			m_pTrackedTextInput = nullptr;
			m_pTrackedTextPopupId = nullptr;
			m_TextInputSource = {};
		}
	}
	bool CheckActiveItem(const void *pId)
	{
		if(UnderlyingPointerInputBlocked())
			return false;
		if(m_pActiveItem == pId)
		{
			m_ActiveItemValid = true;
			return true;
		}
		return false;
	}
	bool IsActiveItem(const void *pId) const { return m_pActiveItem == pId; }
	void SetHotScrollRegion(CScrollRegion *pId, EUiWheelOwnerPriority Priority = EUiWheelOwnerPriority::PAGE)
	{
		if(RenderOnly())
			return;
		if(pId == nullptr)
		{
			m_pBecomingHotScrollRegion = nullptr;
			m_BecomingHotScrollRegionPriority = EUiWheelOwnerPriority::PAGE;
		}
		else if(m_pBecomingHotScrollRegion == nullptr || QmHotScrollRegionPriorityWins(m_BecomingHotScrollRegionPriority, Priority))
		{
			m_pBecomingHotScrollRegion = pId;
			m_BecomingHotScrollRegionPriority = Priority;
		}
	}
	const void *HotItem() const { return m_pHotItem; }
	const void *NextHotItem() const { return m_pBecomingHotItem; }
	const void *ActiveItem() const { return m_pActiveItem; }
	const CScrollRegion *HotScrollRegion() const { return m_pHotScrollRegion; }
	const CScrollRegion *NextHotScrollRegion() const { return m_pBecomingHotScrollRegion; }
	bool UnderlyingScrollBlocked() const { return m_UnderlyingScrollBlocked; }
	bool RenderingPopupMenus() const { return m_RenderingPopupMenus; }
	void BeginWheelOwnershipFrame();
	// 原始输入入口与客户端采集共用帧初始化，允许隔离设备后驱动跨帧 UI 行为。
	bool BeginWheelOwnershipFrame(uint64_t FrameId, float RawDelta, bool AltPressed)
	{
		return m_WheelOwnership.BeginFrame(FrameId, RawDelta, AltPressed);
	}
	void RegisterWheelOwner(const void *pOwnerId, EUiWheelOwnerPriority Priority, const CUIRect &HotRect, bool Eligible);
	bool TryConsumeWheel(const void *pOwnerId, float *pDelta);

	void StartCheck() { m_ActiveItemValid = false; }
	void FinishCheck()
	{
		if(!m_ActiveItemValid && m_pActiveItem != nullptr)
		{
			SetActiveItem(nullptr);
			m_pHotItem = nullptr;
			m_pBecomingHotItem = nullptr;
		}
	}

	bool MouseInside(const CUIRect *pRect) const;
	bool MouseInsideClip() const { return !IsClipped() || MouseInside(ClipArea()); }
	bool MouseHovered(const CUIRect *pRect) const;
	void RegisterPassiveHotItem(const void *pId, const CUIRect *pRect);
	void ConvertMouseMove(float *pX, float *pY, IInput::ECursorType CursorType) const;
	void UpdateTouchState(CTouchState &State, bool AllowDirectTouch = true) const;
	void SetDirectTouchInput(bool Enabled);
	bool DirectTouchInput() const { return m_DirectTouchInput; }
	bool TouchInputActive() const { return m_DirectTouchInput && m_TouchState.m_AnyPressed; }
	// 拖动控件在处理新按下前认领；同一手指离开矩形后仍归原控件，直到松手或中断。
	bool CaptureTouchDrag(const void *pId, const CUIRect *pRect);
	void CancelTouchInput();
	void ResetPointerInputForHandoff();
	void RegisterTouchScrollRegion(CScrollRegion *pRegion, const CUIRect *pRect, bool Horizontal, EUiWheelOwnerPriority Priority, bool Eligible);
	vec2 ConsumeTouchScroll(CScrollRegion *pRegion);
	void SetMouseSlow(bool MouseSlow) { m_MouseSlow = MouseSlow; }

	bool ConsumeHotkey(EHotkey Hotkey);
	// 只查看已路由且尚未消费的热键，供控件报告提交结果，保留外层处理权。
	bool HotkeyPressed(EHotkey Hotkey) const { return !RenderOnly() && (m_HotkeysPressed & Hotkey) != 0; }
	void ClearHotkeys() { m_HotkeysPressed = 0; }
	bool OnInput(const IInput::CEvent &Event);

	constexpr float ButtonColorMulActive() const { return 0.5f; }
	constexpr float ButtonColorMulHot() const { return 1.5f; }
	constexpr float ButtonColorMulDefault() const { return 1.0f; }
	float ButtonColorMul(const void *pId);

	const CUIRect *Screen();
	void MapScreen();
	float PixelSize();

	void ClipEnable(const CUIRect *pRect);
	void ClipDisable();
	// 清掉帧边界可能残留的 CUi 裁剪栈与后端裁剪状态；不要求当前有裁剪。
	void ResetClipState();
	const CUIRect *ClipArea() const;
	const CUIRect *OutermostClipArea() const;
	bool IsClipped() const { return !m_vClips.empty(); }
	void BeginQuadBatch() const;
	void FlushQuadBatch() const;
	void EndQuadBatch() const;
	bool IsQuadBatchActive() const { return m_QuadBatchDepth > 0; }
	void RenderBatchableRect(const CUIRect *pRect, ColorRGBA Color, int Corners, float Rounding) const;

	int DoButtonLogic(const void *pId, int Checked, const CUIRect *pRect, unsigned Flags);
	int DoDraggableButtonLogic(const void *pId, int Checked, const CUIRect *pRect, bool *pClicked, bool *pAbrupted);
	bool DoDoubleClickLogic(const void *pId);
	CUiDoubleClickState &DoubleClickState() { return m_DoubleClickState; }
	EEditState DoPickerLogic(const void *pId, const CUIRect *pRect, float *pX, float *pY);
	void DoSmoothScrollLogic(float *pScrollOffset, float *pScrollOffsetChange, float ViewPortSize, float TotalSize, bool SmoothClamp = false, float ScrollSpeed = 10.0f) const;
	static vec2 CalcAlignedCursorPos(const CUIRect *pRect, vec2 TextSize, int Align, const float *pBiggestCharHeight = nullptr);

	// 定位文字与控件共用绘制隔离；保留后台预览的原始坐标。
	void DoText(float X, float Y, float Size, const char *pText, float LineWidth = -1.0f) const;
	CLabelResult DoLabel(const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}) const;
	CLabelResult DoLabel_AutoLineSize(const char *pText, float FontSize, int Align, CUIRect *pRect, float LineSize, const SLabelProperties &LabelProps = {}) const;
	int GetLabelFlagsForProperties(const SLabelProperties &LabelProps, const CTextCursor *pReadCursor = nullptr) const;

	struct SEditBoxRenderOptions
	{
		SEditBoxRenderOptions() :
			m_DrawBackground(true),
			m_pHitRect(nullptr),
			m_pKeepFocusRect(nullptr),
			m_ReleaseFocusOnEnter(true),
			m_ProcessInput(true),
			m_CenterVerticallyByInk(false),
			m_HandleMultilineWheel(true),
			m_pColorSplits(nullptr),
			m_TextAlpha(1.0f),
			m_TextOffsetY(0.0f)
		{
		}

		bool m_DrawBackground;
		const CUIRect *m_pHitRect;
		const CUIRect *m_pKeepFocusRect;
		// 编辑器等调用者需要保留焦点与确认热键，供外层执行数值／命令提交。
		bool m_ReleaseFocusOnEnter;
		// 输入权限与文字排版分离，禁用编辑仍使用相同内边距和滚动偏移。
		bool m_ProcessInput;
		// 数值输入等稳定单行文本按最大字形（墨迹）居中；普通文本框仍按整行框
		// 居中，避免 ca→ch 这类字形高度变化让整行文字上下跳。
		bool m_CenterVerticallyByInk;
		// 多行输入默认自管滚轮；外层滚动容器接管时关闭，避免同帧双重消费。
		bool m_HandleMultilineWheel;
		// 多行正文的语法着色：与单行 DoEditBox 同一套 STextColorSplit 语义
		// （字符序号与长度都按字形计），生命周期由调用方持有到本次绘制结束。
		const std::vector<STextColorSplit> *m_pColorSplits;
		// 文本切换过渡用：只淡化正文/光标，不动外壳与边框；淡出到 0 时看起来
		// 就是「旧文字退场」，调用点可在同一位置叠画旧文本。
		float m_TextAlpha;
		// 与 m_TextAlpha 配套的纵向偏移；正值向下、负值向上。
		float m_TextOffsetY;
	};

	void DoLabel(CUIElement::SUIElementRect &RectEl, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}, int StrLen = -1, const CTextCursor *pReadCursor = nullptr) const;
	void RenderLabelTextContainerAligned(const CUIElement::SUIElementRect &RectEl, const CUIRect *pRect, int Align) const;
	bool LabelStreamedNeedsBuild(const CUIElement::SUIElementRect &RectEl, const CUIRect &Rect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps, int StrLen, const CTextCursor *pReadCursor) const;
	void DoLabelStreamed(CUIElement::SUIElementRect &RectEl, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}, int StrLen = -1, const CTextCursor *pReadCursor = nullptr, bool Render = true, bool *pTextContainerRecreated = nullptr) const;

	/**
	 * Creates an input field.
	 *
	 * @see DoClearableEditBox
	 *
	 * @param pLineInput This pointer will be stored and written to on next user input.
	 *                   So you can not pass in a pointer that goes out of scope such as a local variable.
	 *                   Pass in either a member variable of the current class or a static variable.
	 *                   For example ```static CLineInputBuffered<IO_MAX_PATH_LENGTH> s_MyInput;```
	 * @param pRect the UI rect it will attach to with a 2.0f margin
	 * @param FontSize Size of the font (`10.0f`, `12.0f` and `14.0f` are commonly used here)
	 * @param Corners Number of corners (default: `IGraphics::CORNER_ALL`)
	 * @param vColorSplits Sets color splits of the `CTextCursor` to allow multicolored text
	 *
	 * @return true if the value of the input field changed since the last call.
	 */
	bool DoEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners = IGraphics::CORNER_ALL, const std::vector<STextColorSplit> &vColorSplits = {}, int Align = TEXTALIGN_ML);
	bool DoEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const std::vector<STextColorSplit> &vColorSplits, int Align, const SEditBoxRenderOptions &RenderOptions);
	bool DoEditBoxMultiLine(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, float LineSpacing, int TextAlign = TEXTALIGN_TL, const SEditBoxRenderOptions &RenderOptions = {});

	/**
	 * Creates an input field with a clear [x] button attached to it.
	 *
	 * @see DoEditBox
	 *
	 * @param pLineInput This pointer will be stored and written to on next user input.
	 *                   So you can not pass in a pointer that goes out of scope such as a local variable.
	 *                   Pass in either a member variable of the current class or a static variable.
	 *                   For example ```static CLineInputBuffered<IO_MAX_PATH_LENGTH> s_MyInput;```
	 * @param pRect the UI rect it will attach to
	 * @param FontSize Size of the font (`10.0f`, `12.0f` and `14.0f` are commonly used here)
	 * @param Corners Number of corners (default: `IGraphics::CORNER_ALL`)
	 * @param vColorSplits Sets color splits of the `CTextCursor` to allow multicolored text
	 *
	 * @return true if the value of the input field changed since the last call.
	 */
	bool DoClearableEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners = IGraphics::CORNER_ALL, const std::vector<STextColorSplit> &vColorSplits = {});
	bool DoClearableEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const std::vector<STextColorSplit> &vColorSplits, const SEditBoxRenderOptions &RenderOptions);

	int DoButton_Menu(CUIElement &UIElement, const CButtonContainer *pId, const std::function<const char *()> &GetTextLambda, const CUIRect *pRect, const SMenuButtonProperties &Props = {});
	void DrawButton_FontIcon(const char *pText, const CUIRect *pRect, ColorRGBA Color, int Corners = IGraphics::CORNER_ALL, bool Enabled = true);
	int DoButton_FontIcon(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, unsigned Flags, int Corners = IGraphics::CORNER_ALL, bool Enabled = true, std::optional<ColorRGBA> ButtonColor = std::nullopt);
	// 图集优先、字形回退的图标绘制：pFallbackIcon 为 FontIcons::FONT_ICON_* 字形。
	// ForceOutlineStyle 强制描边字面（忽略实心态配置）——图标交换的 A 端静止态必须
	// 与帧条第 0 帧同形，实心配置开着时也要画描边星。
	bool DrawQmIcon(const CUIRect &Rect, EQmIcon Icon, const char *pFallbackIcon, const ColorRGBA &Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), bool ForceOutlineStyle = false) const;
	bool DrawQmIconAt(float x, float y, float Size, EQmIcon Icon, const char *pFallbackIcon, const ColorRGBA &Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f)) const
	{
		CUIRect Rect;
		Rect.x = x;
		Rect.y = y;
		Rect.w = Size;
		Rect.h = Size;
		return DrawQmIcon(Rect, Icon, pFallbackIcon, Color);
	}
	CLabelResult DoLabel_QmIcon(const CUIRect *pRect, EQmIcon Icon, const char *pFallbackIcon, float Size, int Align, const SLabelProperties &LabelProps = {}) const;
	int DoButton_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, unsigned Flags, int Corners = IGraphics::CORNER_ALL, bool Enabled = true, std::optional<ColorRGBA> ButtonColor = std::nullopt, bool TransparentInactive = false, const ui_widget::SIconButtonIconDraw *pIconDraw = nullptr, float Radius = -1.0f, float IconSize = -1.0f);
	// only used for popup menus
	int DoButton_PopupMenu(CButtonContainer *pButtonContainer, const char *pText, const CUIRect *pRect, float Size, int Align, float Padding = 0.0f, bool TransparentInactive = false, bool Enabled = true, std::optional<ColorRGBA> ButtonColor = std::nullopt, float MinimumFontSize = -1.0f, float TextInsetX = 0.0f, bool CenterTextInk = false, float MinimumTextContrast = 0.0f);

	// value selector
	SEditResult<int64_t> DoValueSelectorWithState(const void *pId, const CUIRect *pRect, const char *pLabel, int64_t Current, int64_t Min, int64_t Max, const SValueSelectorProperties &Props = {});
	int64_t DoValueSelector(const void *pId, const CUIRect *pRect, const char *pLabel, int64_t Current, int64_t Min, int64_t Max, const SValueSelectorProperties &Props = {});

	// scrollbars
	enum
	{
		SCROLLBAR_OPTION_INFINITE = 1 << 0,
		SCROLLBAR_OPTION_NOCLAMPVALUE = 1 << 1,
		SCROLLBAR_OPTION_MULTILINE = 1 << 2,
		SCROLLBAR_OPTION_DELAYUPDATE = 1 << 3,
	};
	void RenderScrollbarH(const void *pId, const CUIRect *pRect, float Current, const ColorRGBA *pColorInner = nullptr);
	// 只处理滚动条交互与命中，不绘制。供需要自定义轨道的调用点（如取色器通道滑条）
	// 复用同一套滑块行程、拖拽与热项语义。
	float DoScrollbarHLogic(const void *pId, const CUIRect *pRect, float Current);
	float DoScrollbarH(const void *pId, const CUIRect *pRect, float Current, const ColorRGBA *pColorInner = nullptr);
	bool DoScrollbarOption(const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, const IScrollbarScale *pScale = &ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "", const char *pMaxText = nullptr);

	// progress bar
	void RenderProgressBar(CUIRect ProgressBar, float Progress);

	// render time with hundredths or thousands aligned to the right of the UIRect
	void RenderTime(CUIRect TimeRect, float FontSize, int Seconds, bool NotFinished, int Millis, bool TrueMilliseconds, CCachedText &SecondsText, CCachedText &MillisText, ColorRGBA Color) const;
	void RenderTime(CUIRect TimeRect, float FontSize, int Seconds, bool NotFinished, int Millis, bool TrueMilliseconds, ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f)) const
	{
		CCachedText SecondsText;
		CCachedText MillisText;
		RenderTime(TimeRect, FontSize, Seconds, NotFinished, Millis, TrueMilliseconds, SecondsText, MillisText, Color);
	}

	// virtual back button
	void DoBackButton();
	void RenderBackButton();
	void SetDispatchInputCallback(std::function<void(const IInput::CEvent &Event)> pfnCallback) { m_DispatchInputFunction = std::move(pfnCallback); }
	// Fired the moment the back button transitions to active (mouse-down inside it).
	void SetOnBackButtonPressedCallback(std::function<void()> pfnCallback) { m_OnBackButtonPressedFunction = std::move(pfnCallback); }

	// 弹窗实现位于 ui_popups.cpp
	static constexpr float PopupMenuContentInset() { return (SPopupMenu::POPUP_BORDER + SPopupMenu::POPUP_MARGIN) * 2.0f; }
	static SPopupMenuProperties SecondaryPanelProperties();
	void DoPopupMenu(const SPopupMenuId *pId, float X, float Y, float Width, float Height, void *pContext, FPopupMenuFunction pfnFunc, const SPopupMenuProperties &Props = {});
	void RenderPopupMenus();
	void ClosePopupMenu(const SPopupMenuId *pId, bool IncludeDescendants = false, bool RestoreFocus = true);
	void RefreshPopupMenuSource(const SPopupMenuId *pId, bool RequireRefresh, uint64_t Frame);
	// 输入阶段关闭最上层，避免所属组件延迟绘制前 Escape 泄漏给菜单。
	bool CloseTopPopupMenu();
	void ClosePopupMenus(bool RestoreFocus = true, bool Animate = false);
	bool IsPopupOpen() const;
	bool IsPopupOpen(const SPopupMenuId *pId) const;
	// 包含退场中的弹层，供独立绘制入口延续公共动画生命周期。
	bool IsPopupVisible(const SPopupMenuId *pId) const;
	// 返回指定弹窗的当前矩形（UI 屏幕坐标）；弹窗未打开时返回 nullptr。
	const CUIRect *GetPopupMenuRect(const SPopupMenuId *pId) const;
	void ResizePopupMenuDown(const SPopupMenuId *pId, float Height);
	bool IsPopupHovered() const;
	void SetPopupMenuClosedCallback(FPopupMenuClosedCallback pfnCallback);

	struct SMessagePopupContext : public SPopupMenuId
	{
		CUi *m_pUI; // set by CUi when popup is shown
		char m_aMessage[1024];
		ColorRGBA m_TextColor;

		void DefaultColor(class ITextRender *pTextRender);
		void ErrorColor();
	};
	void ShowPopupMessage(float X, float Y, SMessagePopupContext *pContext);

	struct SConfirmPopupContext : public SPopupMenuId
	{
		enum EConfirmationResult
		{
			UNSET = 0,
			CONFIRMED,
			CANCELED,
		};
		// 危险色用于将丢弃、覆盖等操作与其它动作区分开。
		enum class ETone
		{
			NEUTRAL = 0,
			DANGER,
		};
		CUi *m_pUI; // set by CUi when popup is shown
		char m_aPositiveButtonLabel[128];
		char m_aNegativeButtonLabel[128];
		char m_aMessage[1024];
		// 非空时在正文上方显示标题。
		char m_aTitle[128] = {};
		EConfirmationResult m_Result;
		ETone m_Tone = ETone::NEUTRAL;
		ETone m_CancelTone = ETone::NEUTRAL;

		CButtonContainer m_CancelButton;
		CButtonContainer m_ConfirmButton;

		SConfirmPopupContext();
		void Reset();
		void YesNoButtons();
		// 语义化按钮：Cancel / OK。新调用点优先用它，避免 Yes/No 在中文语境里指代不明。
		void DefaultButtons();
	};
	void ShowPopupConfirm(float X, float Y, SConfirmPopupContext *pContext, bool CenterInViewport = true);

	struct SSelectionPopupContext : public SPopupMenuId
	{
		std::shared_ptr<SQmUiSelectionCommit> m_pCommit;
		CUi *m_pUI; // set by CUi when popup is shown
		CScrollRegion *m_pScrollRegion;
		SPopupMenuProperties m_Props;
		char m_aMessage[256];
		std::vector<std::string> m_vEntries;
		std::vector<CButtonContainer> m_vButtonContainers;
		const std::string *m_pSelection;
		int m_SelectionIndex;
		int m_ActiveIndex;
		float m_EntryHeight;
		float m_EntryPadding;
		float m_EntrySpacing;
		float m_FontSize;
		float m_MinimumFontSize = -1.0f;
		float m_Width;
		float m_AlignmentHeight;
		ColorRGBA m_ActiveEntryColor;
		std::optional<ColorRGBA> m_HoverEntryColor;
		bool m_TransparentButtons;
		bool m_AnchorVisible = true;
		bool m_PopupVisible = true;
		bool m_BlockUnderlyingScroll = false;
		bool m_Scrollable = false;
		bool m_ScrollToActiveItem = false;
		bool m_MenuUiFirstWheelLogged = false;
		CUIRect m_Viewport{};
		SQmDropdownPopupPolicy m_PopupPolicy;

		bool m_SpecialFontRenderMode = false; // TClient
		// QmClient: 按条目渲染字体前先检查该名字能否解析为已加载的 face（商店
		// 搜索弹层的条目是未安装的在线字体，缺字时静默跳过切换，避免逐帧失败日志）。
		bool m_FontFaceAvailabilityCheck = false;
		// 字体族列表以默认面预览；样式与商店 face 列表保持完整配置名语义。
		bool m_FontFamilySelection = false;
		bool m_Searchable = false;
		bool m_FocusSearch = false;
		CLineInputBuffered<256> m_SearchInput;
		CQmDropdownSearch m_Search;

		SSelectionPopupContext();
		// 源快照内存域由调用者持有，须存活到本上下文及存储销毁。
		explicit SSelectionPopupContext(IAllocationResource *pSourceMemory);
		void Reset();
	};
	void ShowPopupSelection(float X, float Y, SSelectionPopupContext *pContext);

	struct SColorPickerPopupContext : public SPopupMenuId
	{
		enum EColorPickerMode
		{
			MODE_UNSET = -1,
			MODE_HSVA,
			MODE_RGBA,
			MODE_HSLA,
			MODE_OKLCH,
		};
		// 主取色区形态：方图（SV 平面 + 竖向色相条）或色环（环选色相 + 环内 SV 方图）。
		enum EColorPickerShape
		{
			SHAPE_SQUARE = 0,
			SHAPE_WHEEL,
		};

		CUi *m_pUI; // set by CUi when popup is shown
		EColorPickerMode m_ColorMode = MODE_UNSET;
		EColorPickerShape m_Shape = SHAPE_SQUARE;
		bool m_Alpha = false;
		// A 通道以百分比（0..100）显示与写回。配置里存的是「颜色 + 不透明度百分比」时，
		// 百分比才是权威值，用 0..255 会让 100 这类值在往返后被舍成 99。
		bool m_AlphaPercent = false;
		unsigned int *m_pHslaColor = nullptr; // may be nullptr
		ColorHSVA m_HsvaColor;
		ColorRGBA m_RgbaColor;
		ColorHSLA m_HslaColor;
		qm_picker_color::SColorOKLCH m_OklchColor;
		// 打开时快照的初始颜色：确认关闭保持当前值，取消关闭恢复快照。
		ColorHSVA m_InitialHsvaColor;
		ColorRGBA m_InitialRgbaColor;
		ColorHSLA m_InitialHslaColor;
		qm_picker_color::SColorOKLCH m_InitialOklchColor;
		// 「我的调色板」工作副本：打开时从 g_Config.m_QmColorPickerPalette 载入，
		// 每次增删改名即刻序列化回写；全部取色器实例共享同一份配置。
		std::vector<qm_picker_palette::SSwatch> m_vPalette;
		int m_RenamingPaletteIndex = -1; // >=0 时标题行变成改名输入框
		CLineInput m_RenameInput;
		char m_aRenameBuffer[qm_picker_palette::MAX_NAME_BYTES];
		// 选中项（只对“我的颜色”生效）：删除/改名按钮的操作目标。
		int m_SelectedPaletteIndex = -1;
		// 单级撤回：记住最近一次删除的色块与插入位置，撤回后清空。
		qm_picker_palette::SSwatch m_UndoSwatch{};
		int m_UndoIndex = -1;
		bool m_UndoWasDraft = false; // 撤销缓冲里的条目是否为本次编辑的草稿
		// 「自定义 N」草稿：用户首次改动颜色时自动追加到调色板末尾并实时跟随，
		// ✓ 保留、✕ 撤销；点已有色块只应用颜色，不产生草稿。
		int m_DraftPaletteIndex = -1;
		// 关闭帧是否由内容回调自己处理（✓/✕/Esc）。外部点击、ClosePopupMenu 等
		// 不跑内容回调的关闭路径由弹层的 OnClosed 收尾。
		bool m_bCloseConsumedByCallback = false;
		// 关闭前最后一帧仍在编辑的通道/Hex 输入框。弹层关闭会先释放活动项再跑
		// OnClosed，届时 IsActive() 已为 false，只能靠这份记录补提交文本。
		CLineInput *m_pLastActiveInput = nullptr;
		// UI element IDs
		const char m_HuePickerId = 0;
		const char m_WheelPickerId = 0;
		const char m_ColorPickerId = 0;
		const char m_aValueSelectorIds[5] = {0};
		// 通道滑条行（H/S/V/L/A 与 Hex）的常驻小输入框：滑条拖动与数值输入双向。
		char m_aacChannelBuffers[4][8];
		CLineInput m_aChannelInputs[4];
		char m_aHexBuffer[16];
		CLineInput m_HexInput;
		CButtonContainer m_aModeButtons[(int)MODE_OKLCH + 1];
		CButtonContainer m_ShapeButton;
		CButtonContainer m_AcceptButton;
		CButtonContainer m_CloseButton;
		// 预设色系按钮：每组最多 8 色，按“组号 * 8 + 组内序号”平铺取用。
		static constexpr int PRESET_MAX_PER_GROUP = 8;
		CButtonContainer m_aPresetButtons[3 * PRESET_MAX_PER_GROUP];
		// 莫奈预设组（12 色相 × 4 档）：色表在 `ui_token::tag::MONET_PALETTE`，这里只留命中容器。
		CButtonContainer m_aMonetSwatchButtons[qm_picker_palette::MONET_SWATCHES];
		CButtonContainer m_aPaletteSwatchButtons[qm_picker_palette::MAX_SWATCHES];
		// 名字单独一份命中区：点名字进改名，点色块应用颜色。
		CButtonContainer m_aPaletteNameButtons[qm_picker_palette::MAX_SWATCHES];
		// 调色板首位的“当前颜色”格（实时跟随取色结果，只作指示）。
		CButtonContainer m_CurrentColorButton;
		CButtonContainer m_AddPaletteButton;
		CButtonContainer m_RenamePaletteButton;
		CButtonContainer m_DeletePaletteButton;
		CButtonContainer m_UndoPaletteButton;
		EEditState m_State = EEditState::NONE;
	};
	void ShowPopupColorPicker(float X, float Y, SColorPickerPopupContext *pContext);

	// dropdown menu
	struct SDropDownState
	{
		SDropDownState() = default;
		SDropDownState(const SDropDownState &) = delete;
		SDropDownState &operator=(const SDropDownState &) = delete;

		SSelectionPopupContext m_SelectionPopupContext;
		CQmDropdownState m_DropDownState;
		std::shared_ptr<CScrollRegion> m_pOwnedScrollRegion;
		CScrollRegion *m_pScrollRegion = nullptr;
		CUIElement m_UiElement;
		CButtonContainer m_ButtonContainer;
		bool m_Init = false;
	};
	struct SDropDownProperties
	{
		SDropDownProperties() :
			m_FontSize(-1.0f),
			m_Enabled(true),
			m_ClosePopupWhenDisabled(true),
			m_RequireSourceRefresh(true),
			m_pAnchorViewport(nullptr),
			m_pPopupViewport(nullptr)
		{
		}

		float m_FontSize;
		bool m_Enabled;
		bool m_ClosePopupWhenDisabled;
		bool m_RequireSourceRefresh;
		// 下拉框的锚点和弹层有不同的裁剪语义：锚点必须仍在所属控件内，
		// 弹层则允许离开卡片，但不能越过设置页滚动 viewport。未指定时沿用
		// 当前 clip stack，旧调用方因此保持兼容。
		const CUIRect *m_pAnchorViewport;
		const CUIRect *m_pPopupViewport;
		SQmDropdownVisualStyle m_VisualStyle;
		bool m_Searchable = false;
		const void *m_pConfigValue = nullptr;
		const void *m_pSecondConfigValue = nullptr;
	};
	int DoDropDown(CUIRect *pRect, int CurSelection, const char *const *pStrs, int Num, SDropDownState &State, const SDropDownProperties &DropDownProps = {});
	int DoDropDown(CUIRect *pRect, int CurSelection, const char *const *pStrs, int Num, SDropDownState &State, bool Enabled);
};

// 测量独立于后台只读绘制，嵌套进入时仍建立零尺寸裁剪。
class CUiScopedMeasurement
{
	CUi *m_pUi;

public:
	explicit CUiScopedMeasurement(CUi *pUi, bool Enabled = true) :
		m_pUi(Enabled ? pUi : nullptr)
	{
		if(m_pUi != nullptr)
			m_pUi->BeginRenderOnly();
	}
	~CUiScopedMeasurement()
	{
		if(m_pUi != nullptr)
			m_pUi->EndRenderOnly();
	}
	CUiScopedMeasurement(const CUiScopedMeasurement &) = delete;
	CUiScopedMeasurement &operator=(const CUiScopedMeasurement &) = delete;
};

class CUiScopedBackgroundRender
{
	CUi *m_pUi;
	bool m_ContentDraw;

public:
	explicit CUiScopedBackgroundRender(CUi *pUi, bool ContentDraw = false) :
		m_pUi(pUi), m_ContentDraw(ContentDraw) { m_pUi->BeginBackgroundRender(m_ContentDraw); }
	~CUiScopedBackgroundRender() { m_pUi->EndBackgroundRender(m_ContentDraw); }
	CUiScopedBackgroundRender(const CUiScopedBackgroundRender &) = delete;
	CUiScopedBackgroundRender &operator=(const CUiScopedBackgroundRender &) = delete;
};

class CUiScopedInteractionOwner
{
	CUi *m_pUi;
	const void *m_pPreviousContext = nullptr;
	const char *m_pPreviousCardId = nullptr;

public:
	CUiScopedInteractionOwner(CUi *pUi, const void *pContext, const char *pCardId) :
		m_pUi(pUi != nullptr && !pUi->RenderOnly() ? pUi : nullptr)
	{
		if(m_pUi == nullptr)
			return;
		m_pPreviousContext = m_pUi->m_pInteractionContext;
		m_pPreviousCardId = m_pUi->m_pInteractionCardId;
		m_pUi->m_pInteractionContext = pContext;
		m_pUi->m_pInteractionCardId = pCardId;
	}
	~CUiScopedInteractionOwner()
	{
		if(m_pUi == nullptr)
			return;
		m_pUi->m_pInteractionContext = m_pPreviousContext;
		m_pUi->m_pInteractionCardId = m_pPreviousCardId;
	}
	CUiScopedInteractionOwner(const CUiScopedInteractionOwner &) = delete;
	CUiScopedInteractionOwner &operator=(const CUiScopedInteractionOwner &) = delete;
};

// 父层淡入淡出按层相乘，离开作用域后恢复，避免页面背景设置串入控件颜色。
class CUiScopedControlAlphaScale
{
	CUi *m_pUi;
	float m_Previous;
	ITextRender *m_pTextRender;
	ColorRGBA m_PreviousText;
	ColorRGBA m_PreviousOutline;
	ColorRGBA m_PreviousSelection;

public:
	CUiScopedControlAlphaScale(CUi *pUi, float Alpha) :
		m_pUi(pUi), m_Previous(pUi != nullptr ? pUi->ControlAlphaScale() : 1.0f), m_pTextRender(pUi != nullptr ? pUi->TextRender() : nullptr)
	{
		const float Scale = std::clamp(Alpha, 0.0f, 1.0f);
		if(m_pUi != nullptr)
			m_pUi->SetControlAlphaScale(m_Previous * Scale);
		if(m_pTextRender != nullptr)
		{
			m_PreviousText = m_pTextRender->GetTextColor();
			m_PreviousOutline = m_pTextRender->GetTextOutlineColor();
			m_PreviousSelection = m_pTextRender->GetTextSelectionColor();
			m_pTextRender->TextColor(m_PreviousText.WithMultipliedAlpha(Scale));
			// 描边和选区比正文退得更快：从属行淡出时，黑色轮廓若和正文同速
			// 会先糊成一块灰黑底，看起来像文字发黑而不是在变透明。
			const float SecondaryScale = Scale * Scale;
			// 立即文字路径在非缓冲后端绘制描边时还会乘一次字形顶点 Alpha；
			// 这里只乘一档，最终得到 Scale²。选区颜色直接提交，所以一次乘到
			// Scale²。streamed 路径不会重复应用本系数，见 CUi::RenderLabel...
			m_pTextRender->TextOutlineColor(m_PreviousOutline.WithMultipliedAlpha(Scale));
			m_pTextRender->TextSelectionColor(m_PreviousSelection.WithMultipliedAlpha(SecondaryScale));
		}
	}
	~CUiScopedControlAlphaScale()
	{
		if(m_pUi != nullptr)
			m_pUi->SetControlAlphaScale(m_Previous);
		if(m_pTextRender != nullptr)
		{
			m_pTextRender->TextColor(m_PreviousText);
			m_pTextRender->TextOutlineColor(m_PreviousOutline);
			m_pTextRender->TextSelectionColor(m_PreviousSelection);
		}
	}
	CUiScopedControlAlphaScale(const CUiScopedControlAlphaScale &) = delete;
	CUiScopedControlAlphaScale &operator=(const CUiScopedControlAlphaScale &) = delete;
};

// 连续字号作用域：字形仍按整像素光栅化，但绘制尺寸使用原始浮点字号，
// 字号随动画连续变化时靠贴图等比缩放平滑过渡，不会在整数档之间跳。
// 测量与绘制必须同时处于作用域内，否则宽度与居中位置对不上。
class CUiScopedFloatFontSize
{
	ITextRender *m_pTextRender;
	unsigned m_PreviousFlags;

public:
	explicit CUiScopedFloatFontSize(ITextRender *pTextRender, bool Enabled = true) :
		m_pTextRender(Enabled ? pTextRender : nullptr), m_PreviousFlags(m_pTextRender != nullptr ? m_pTextRender->GetRenderFlags() : 0)
	{
		if(m_pTextRender != nullptr)
			m_pTextRender->SetRenderFlags(m_PreviousFlags | TEXT_RENDER_FLAG_QM_FLOAT_FONT_SIZE);
	}
	~CUiScopedFloatFontSize()
	{
		if(m_pTextRender != nullptr)
			m_pTextRender->SetRenderFlags(m_PreviousFlags);
	}
	CUiScopedFloatFontSize(const CUiScopedFloatFontSize &) = delete;
	CUiScopedFloatFontSize &operator=(const CUiScopedFloatFontSize &) = delete;
};

// 关闭整像素对齐：只给随动画连续移动/缩放的文本用。静止文本保持像素对齐，
// 字形最清晰；动画中若继续对齐，慢速收尾会把亚像素位移攒成逐像素跳变。
class CUiScopedSubpixelText
{
	ITextRender *m_pTextRender;
	unsigned m_PreviousFlags;

public:
	CUiScopedSubpixelText(ITextRender *pTextRender, bool Enabled) :
		m_pTextRender(pTextRender), m_PreviousFlags(pTextRender != nullptr ? pTextRender->GetRenderFlags() : 0)
	{
		if(m_pTextRender != nullptr && Enabled)
			m_pTextRender->SetRenderFlags(m_PreviousFlags | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
	}
	~CUiScopedSubpixelText()
	{
		if(m_pTextRender != nullptr)
			m_pTextRender->SetRenderFlags(m_PreviousFlags);
	}
	CUiScopedSubpixelText(const CUiScopedSubpixelText &) = delete;
	CUiScopedSubpixelText &operator=(const CUiScopedSubpixelText &) = delete;
};

#endif
