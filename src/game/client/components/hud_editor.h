/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_HUD_EDITOR_H
#define GAME_CLIENT_COMPONENTS_HUD_EDITOR_H

#include <base/math.h>

#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/client/lineinput.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <new>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace QmHudEditor
{
	// 对齐参考线（屏幕中线、其它 HUD 模块）的邻近吸附半径。
	inline constexpr float SNAP_DISTANCE = 6.0f;
	inline constexpr float EPSILON = 0.001f;
	// 屏幕边吸附没有邻近半径：只有 HUD 边与窗口边真正重合时才吸附，
	// 未重合时保留拖拽后的原始位置与样式。容差只用于吸收浮点误差。
	inline constexpr float EDGE_COINCIDENCE_DISTANCE = EPSILON;
	// 不启用纵向落点下限时的哨兵值：正常 HUD 坐标远大于该值，比较时恒不生效。
	inline constexpr float NO_MINIMUM_ANCHOR_Y = -1.0e9f;
	inline constexpr int MIN_SCALE_PERCENT = 25;
	inline constexpr int MAX_SCALE_PERCENT = 400;
	inline constexpr int POSITION_SCALE = 10000;

	inline float ResolveScale(int ScalePercent, bool Scalable = true)
	{
		// 禁用缩放的元素只恢复位置，旧布局里的缩放值也不能改变尺寸。
		return Scalable ? std::clamp(ScalePercent, MIN_SCALE_PERCENT, MAX_SCALE_PERCENT) / 100.0f : 1.0f;
	}

	// 绘制后报告的可见范围可能小于预估范围（例如聊天只显示底部几行）。
	// 保存源坐标中的实际范围，让下一帧恢复、缩放和拖动使用同一个边界。
	class CVisibleBounds
	{
		bool m_Valid = false;
		bool m_ReportedThisFrame = false;
		CUIRect m_TransformRect{};
		CUIRect m_DeclaredRect{};
		CUIRect m_ObservedRect{};

		static bool SameRect(const CUIRect &Left, const CUIRect &Right)
		{
			return Left.x == Right.x && Left.y == Right.y && Left.w == Right.w && Left.h == Right.h;
		}

	public:
		// 仅在绘制帧开始轮换，避免逻辑更新使聊天边界来回失效。
		void BeginRenderFrame()
		{
			if(!m_ReportedThisFrame)
				m_Valid = false;
			m_ReportedThisFrame = false;
		}

		CUIRect Resolve(const CUIRect &TransformRect, const CUIRect &DeclaredRect) const
		{
			const CUIRect RelativeDeclared{DeclaredRect.x - TransformRect.x, DeclaredRect.y - TransformRect.y, DeclaredRect.w, DeclaredRect.h};
			const CUIRect PreviousDeclared{m_DeclaredRect.x - m_TransformRect.x, m_DeclaredRect.y - m_TransformRect.y, m_DeclaredRect.w, m_DeclaredRect.h};
			if(!m_Valid || TransformRect.w != m_TransformRect.w || TransformRect.h != m_TransformRect.h || !SameRect(RelativeDeclared, PreviousDeclared))
				return DeclaredRect;
			return {m_ObservedRect.x + TransformRect.x - m_TransformRect.x, m_ObservedRect.y + TransformRect.y - m_TransformRect.y, m_ObservedRect.w, m_ObservedRect.h};
		}

		void Observe(const CUIRect &TransformRect, const CUIRect &DeclaredRect, const CUIRect &TargetUiRect, const CUIRect &RenderedUiRect)
		{
			if(TransformRect.w <= EPSILON || TransformRect.h <= EPSILON || TargetUiRect.w <= EPSILON || TargetUiRect.h <= EPSILON || RenderedUiRect.w <= 0.0f || RenderedUiRect.h <= 0.0f)
				return;
			const float ToSourceX = TransformRect.w / TargetUiRect.w;
			const float ToSourceY = TransformRect.h / TargetUiRect.h;
			m_TransformRect = TransformRect;
			m_DeclaredRect = DeclaredRect;
			m_ObservedRect = {
				TransformRect.x + (RenderedUiRect.x - TargetUiRect.x) * ToSourceX,
				TransformRect.y + (RenderedUiRect.y - TargetUiRect.y) * ToSourceY,
				RenderedUiRect.w * ToSourceX,
				RenderedUiRect.h * ToSourceY};
			m_Valid = true;
			m_ReportedThisFrame = true;
		}
	};

	struct SAxisReference
	{
		float m_Position = 0.0f;
		float m_Size = 0.0f;
	};

	enum class ESnapGuideKind
	{
		None,
		ScreenStart,
		ScreenCenter,
		ScreenEnd,
		ReferenceStart,
		ReferenceCenter,
		ReferenceEnd,
	};

	struct SSnapAxisResult
	{
		float m_Position = 0.0f;
		bool m_HasGuide = false;
		float m_GuidePosition = 0.0f;
		ESnapGuideKind m_GuideKind = ESnapGuideKind::None;
	};

	// 与屏幕边吸附：Position 是锚点（变换空间的最小坐标），VisibleEdgeOffset 是可见矩形相对锚点的位移。
	// 约束按可见矩形取，保证可见边不会被推出屏幕；可见边没有贴到窗口边时不改动传入位置。
	inline float SnapAxisToScreenEdgesEx(float Position, float Size, float ScreenStart, float ScreenSize, float VisibleEdgeOffset = 0.0f)
	{
		const float ScreenEnd = ScreenStart + ScreenSize;
		const float MinPosition = ScreenStart - VisibleEdgeOffset;
		const float MaxPosition = Size >= ScreenSize ? MinPosition : ScreenEnd - Size - VisibleEdgeOffset;
		float SnappedPosition = std::clamp(Position, MinPosition, MaxPosition);

		if(std::fabs(SnappedPosition + VisibleEdgeOffset - ScreenStart) <= EDGE_COINCIDENCE_DISTANCE)
			return ScreenStart - VisibleEdgeOffset;
		if(std::fabs(SnappedPosition + VisibleEdgeOffset + Size - ScreenEnd) <= EDGE_COINCIDENCE_DISTANCE)
			return ScreenEnd - Size - VisibleEdgeOffset;
		return SnappedPosition;
	}

	inline float SnapAxisToScreenEdges(float Position, float Size, float ScreenStart, float ScreenSize)
	{
		return SnapAxisToScreenEdgesEx(Position, Size, ScreenStart, ScreenSize);
	}

	// 附岛纵向落点下限：跟随宿主的附岛不得高于宿主当前帧底边，
	// 宿主因内容行数增加而变高时附岛随之下移，避免遮挡宿主内容。
	// 下限与屏幕底边冲突时屏幕约束优先，仍保证元素留在可见范围内。
	inline float ClampAnchorYBelowMinimum(float AnchorY, float MinimumAnchorY, float VisibleHeight, float ScreenStart, float ScreenHeight, float VisibleEdgeOffset = 0.0f)
	{
		if(MinimumAnchorY <= AnchorY)
			return AnchorY;
		const float MaxAnchorY = ScreenStart + std::max(0.0f, ScreenHeight - VisibleHeight) - VisibleEdgeOffset;
		return std::min(MinimumAnchorY, MaxAnchorY);
	}

	// 沿用布局字段：0/1 表示可见边贴边，旧的正值仍保存变换锚点比例。
	// 锚点越出屏幕时，以 [-2,-1] 保存可见边比例，避免把合法内容位置误当成贴边。
	inline float ClampStoredAxisPosition(float Position)
	{
		return std::clamp(Position, -2.0f, 1.0f);
	}

	inline float RestoreAxisAnchor(float NormalizedPosition, float Size, float ScreenStart, float ScreenSize, float VisibleEdgeOffset)
	{
		float Position = ScreenStart + NormalizedPosition * ScreenSize;
		if(NormalizedPosition <= -1.0f)
			Position = ScreenStart + (-NormalizedPosition - 1.0f) * ScreenSize - VisibleEdgeOffset;
		else if(NormalizedPosition <= 0.0f)
			Position = ScreenStart - VisibleEdgeOffset;
		else if(NormalizedPosition >= 1.0f)
			Position = ScreenStart + std::max(0.0f, ScreenSize - Size) - VisibleEdgeOffset;
		return SnapAxisToScreenEdgesEx(Position, Size, ScreenStart, ScreenSize, VisibleEdgeOffset);
	}

	inline float StoreAxisAnchor(float Position, float Size, float ScreenStart, float ScreenSize, float VisibleEdgeOffset)
	{
		if(ScreenSize <= EPSILON || std::fabs(Position + VisibleEdgeOffset - ScreenStart) <= EDGE_COINCIDENCE_DISTANCE)
			return 0.0f;
		if(std::fabs(Position + VisibleEdgeOffset + Size - ScreenStart - ScreenSize) <= EDGE_COINCIDENCE_DISTANCE)
			return 1.0f;
		const float AnchorFraction = (Position - ScreenStart) / ScreenSize;
		// 也避开整数布局精度会舍入成 0/1 的保留值。
		if(AnchorFraction <= 0.0001f || AnchorFraction >= 0.9999f)
			return -1.0f - std::clamp((Position + VisibleEdgeOffset - ScreenStart) / ScreenSize, 0.0f, 1.0f);
		return AnchorFraction;
	}

	enum class EHorizontalPlacement
	{
		VisibleBounds,
		// 仅约束变换原点，可见内容的宽度和偏移不参与定位。
		TransformOrigin,
		// 横向完全使用调用方位置，忽略独立位置和屏幕边界约束。
		DefaultPosition,
	};

	struct SHorizontalPlacement
	{
		float m_Position;
		// 保存、吸附和拖动的参考范围，与实际绘制及命中范围分开。
		float m_Width;
		float m_Offset;
	};

	inline SHorizontalPlacement ResolveHorizontalPlacement(EHorizontalPlacement Mode, bool HasCustom, float StoredPosition,
		float DefaultPosition, float VisibleWidth, float VisibleOffset, float ScreenStart, float ScreenWidth,
		float LeftMargin = 0.0f, float RightMargin = 0.0f)
	{
		SHorizontalPlacement Result{DefaultPosition, VisibleWidth, VisibleOffset};
		if(Mode == EHorizontalPlacement::DefaultPosition)
			return Result;
		if(Mode == EHorizontalPlacement::TransformOrigin)
		{
			// 点锚定不随可见内容或缩放改变保存、吸附和边界约束的基准。
			Result.m_Width = 0.0f;
			Result.m_Offset = 0.0f;
		}
		Result.m_Position = HasCustom ?
					    RestoreAxisAnchor(ClampStoredAxisPosition(StoredPosition), Result.m_Width, ScreenStart, ScreenWidth, Result.m_Offset) :
					    SnapAxisToScreenEdgesEx(std::clamp(DefaultPosition, ScreenStart, ScreenStart + ScreenWidth), Result.m_Width,
						    ScreenStart + LeftMargin, std::max(EPSILON, ScreenWidth - LeftMargin - RightMargin), Result.m_Offset);
		return Result;
	}

	// 一个轴上的最终落点：先试屏幕边重合吸附，再试屏幕中线与其它 HUD 模块的对齐参考线。
	// 屏幕边只认重合，对齐参考线仍保留 SNAP_DISTANCE 邻近吸附。
	inline SSnapAxisResult ResolveAxisSnapEx(float Position, float Size, float ScreenStart, float ScreenSize, const SAxisReference *pReferences, int ReferenceCount, float VisibleEdgeOffset = 0.0f)
	{
		const float ScreenEnd = ScreenStart + ScreenSize;
		const float ScreenCenter = ScreenStart + ScreenSize * 0.5f;
		const float MinPosition = ScreenStart - VisibleEdgeOffset;
		const float MaxPosition = Size >= ScreenSize ? MinPosition : ScreenEnd - Size - VisibleEdgeOffset;
		SSnapAxisResult Result;
		Result.m_Position = SnapAxisToScreenEdgesEx(Position, Size, ScreenStart, ScreenSize, VisibleEdgeOffset);
		float BestDistance = SNAP_DISTANCE + EPSILON;

		const auto TrySnap = [&](float Candidate, float Distance, float GuidePosition, ESnapGuideKind GuideKind) {
			if(Distance <= SNAP_DISTANCE && Distance < BestDistance && Candidate >= MinPosition && Candidate <= MaxPosition)
			{
				Result.m_Position = std::clamp(Candidate, MinPosition, MaxPosition);
				Result.m_HasGuide = true;
				Result.m_GuidePosition = GuidePosition;
				Result.m_GuideKind = GuideKind;
				BestDistance = Distance;
			}
		};

		if(std::fabs(Result.m_Position + VisibleEdgeOffset - ScreenStart) <= EDGE_COINCIDENCE_DISTANCE)
		{
			Result.m_HasGuide = true;
			Result.m_GuidePosition = ScreenStart;
			Result.m_GuideKind = ESnapGuideKind::ScreenStart;
			return Result;
		}
		else if(std::fabs(Result.m_Position + VisibleEdgeOffset + Size - ScreenEnd) <= EDGE_COINCIDENCE_DISTANCE)
		{
			Result.m_HasGuide = true;
			Result.m_GuidePosition = ScreenEnd;
			Result.m_GuideKind = ESnapGuideKind::ScreenEnd;
			return Result;
		}

		const float VisiblePosition = Result.m_Position + VisibleEdgeOffset;
		TrySnap(ScreenCenter - Size * 0.5f - VisibleEdgeOffset, std::fabs(VisiblePosition + Size * 0.5f - ScreenCenter), ScreenCenter, ESnapGuideKind::ScreenCenter);

		if(pReferences != nullptr)
		{
			for(int i = 0; i < ReferenceCount; ++i)
			{
				const float ReferenceStart = pReferences[i].m_Position;
				const float ReferenceEnd = pReferences[i].m_Position + pReferences[i].m_Size;
				const float ReferenceCenter = pReferences[i].m_Position + pReferences[i].m_Size * 0.5f;
				TrySnap(ReferenceStart - VisibleEdgeOffset, std::fabs(VisiblePosition - ReferenceStart), ReferenceStart, ESnapGuideKind::ReferenceStart);
				TrySnap(ReferenceCenter - Size * 0.5f - VisibleEdgeOffset, std::fabs(VisiblePosition + Size * 0.5f - ReferenceCenter), ReferenceCenter, ESnapGuideKind::ReferenceCenter);
				TrySnap(ReferenceEnd - Size - VisibleEdgeOffset, std::fabs(VisiblePosition + Size - ReferenceEnd), ReferenceEnd, ESnapGuideKind::ReferenceEnd);
			}
		}
		return Result;
	}

	inline float SnapAxisToGuides(float Position, float Size, float ScreenStart, float ScreenSize, const SAxisReference *pReferences, int ReferenceCount)
	{
		return ResolveAxisSnapEx(Position, Size, ScreenStart, ScreenSize, pReferences, ReferenceCount).m_Position;
	}

	inline float SnapAxisToScreenGuides(float Position, float Size, float ScreenStart, float ScreenSize)
	{
		return SnapAxisToGuides(Position, Size, ScreenStart, ScreenSize, nullptr, 0);
	}

	struct SEdgeMargin
	{
		float m_Left = 0.0f;
		float m_Right = 0.0f;
		float m_Top = 0.0f;
		float m_Bottom = 0.0f;
		bool IsZero() const { return m_Left == 0.0f && m_Right == 0.0f && m_Top == 0.0f && m_Bottom == 0.0f; }
		static SEdgeMargin Uniform(float Value) { return {Value, Value, Value, Value}; }
	};

	enum class EHorizontalFlow
	{
		LeftToRight,
		RightToLeft,
	};

	// 在变换前空间施加边距，向屏幕内侧推：贴左 +Left，贴右 -Right；非贴边方向不动。
	// 宽高不变，与通知栏旧 InsetAnchoredRect 行为一致。
	inline CUIRect ApplyEdgeMargin(const CUIRect &Rect, const SEdgeMargin &Margin,
		bool AnchoredLeft, bool AnchoredRight, bool AnchoredTop, bool AnchoredBottom)
	{
		const float SafeLeft = std::max(0.0f, Margin.m_Left);
		const float SafeRight = std::max(0.0f, Margin.m_Right);
		const float SafeTop = std::max(0.0f, Margin.m_Top);
		const float SafeBottom = std::max(0.0f, Margin.m_Bottom);
		return {
			Rect.x + (AnchoredLeft ? SafeLeft : (AnchoredRight ? -SafeRight : 0.0f)),
			Rect.y + (AnchoredTop ? SafeTop : (AnchoredBottom ? -SafeBottom : 0.0f)),
			Rect.w,
			Rect.h};
	}

	inline CUIRect ChatEdgeBaseRect(float ScreenWidth, float ChatWidth, float EdgeMargin, bool AnchoredRight)
	{
		const float Width = std::min(ScreenWidth, std::max(190.0f, ChatWidth + 32.0f));
		const float SafeMargin = std::max(0.0f, EdgeMargin);
		const float X = AnchoredRight ? std::max(0.0f, ScreenWidth - Width - SafeMargin) : SafeMargin;
		return {X, 50.0f, Width, 250.0f};
	}

	// 通用版：从可见矩形位置推导贴左/贴右。
	// 与 anchor 距离 < EPSILON 视为贴边；非贴边按中心和屏幕中心比较。
	inline EHorizontalFlow ResolveHorizontalFlow(const CUIRect &VisibleRect, float ScreenStartX, float ScreenWidth)
	{
		const float ScreenEndX = ScreenStartX + ScreenWidth;
		if(std::fabs(VisibleRect.x - ScreenStartX) <= EPSILON)
			return EHorizontalFlow::LeftToRight;
		if(std::fabs((VisibleRect.x + VisibleRect.w) - ScreenEndX) <= EPSILON)
			return EHorizontalFlow::RightToLeft;
		const float VisibleCenterX = VisibleRect.x + VisibleRect.w * 0.5f;
		const float ScreenCenterX = ScreenStartX + ScreenWidth * 0.5f;
		return VisibleCenterX <= ScreenCenterX ? EHorizontalFlow::LeftToRight : EHorizontalFlow::RightToLeft;
	}
} // namespace QmHudEditor

enum class EHudEditorElement
{
	HudMain,
	HudPlayerState,
	GameTimer,
	PauseNotification,
	SuddenDeath,
	ScoreHud,
	WarmupTimer,
	DummyActions,
	DummyMiniMap,
	TextInfo,
	SpectatorCount,
	MovementInfo,
	JumpHint,
	MapProgressBar,
	SpectatorHud,
	LocalTime,
	LegacyMediaInfo,
	MediaIsland,
	Lyrics,
	Voting,
	Chat,
	VoiceOverlay,
	InputOverlay,
	HudNotifications,
	GoresDrownBoard,
	GoresRelativeProgress,
	// 手机端：底部观战灵动岛（自由视角/跟随对象）。
	MobileIsland,
	FrozenTees,
	BongoTee,

	Count,
};

namespace QmHudEditor
{
	// 布局里旧元素沿用原标识。自动测量的组件按稳定名称保存，顺序变化也能恢复。
	class CNamedElements
	{
		static constexpr int FIRST = static_cast<int>(EHudEditorElement::Count);
		static constexpr int CAPACITY = 32;
		static constexpr size_t TOKEN_SIZE = 40;
		std::array<std::array<char, TOKEN_SIZE>, CAPACITY> m_aTokens{};
		std::array<uint8_t, CAPACITY> m_aLengths{};
		int m_Count = 0;

	public:
		static constexpr int ELEMENT_COUNT = FIRST + CAPACITY;
		void Clear() { m_Count = 0; }
		static bool Named(EHudEditorElement Element) { return static_cast<int>(Element) >= FIRST; }
		const char *Token(int Index) const
		{
			return Index >= FIRST && Index < FIRST + m_Count ? m_aTokens[Index - FIRST].data() : "";
		}
		int Find(std::string_view Name) const
		{
			for(int i = 0; i < m_Count; ++i)
				if(Name.size() == m_aLengths[i] && std::memcmp(Name.data(), m_aTokens[i].data() + 1, Name.size()) == 0)
					return FIRST + i;
			return -1;
		}
		int Register(std::string_view Name)
		{
			if(Name.empty() || Name.size() > TOKEN_SIZE - 2 || Name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string_view::npos)
				return -1;
			const int Existing = Find(Name);
			if(Existing >= 0 || m_Count == CAPACITY)
				return Existing;
			auto &aToken = m_aTokens[m_Count];
			aToken[0] = '@';
			std::memcpy(aToken.data() + 1, Name.data(), Name.size());
			aToken[Name.size() + 1] = 0;
			m_aLengths[m_Count] = static_cast<uint8_t>(Name.size());
			return FIRST + m_Count++;
		}
	};

	struct SVisibleElement
	{
		EHudEditorElement m_Element = EHudEditorElement::HudMain;
		CUIRect m_Rect{};
		CUIRect m_TransformRect{};
		CUIRect m_DeclaredVisibleRect{};
		CUIRect m_TargetUiRect{};
		float m_BaseWidth = 0.0f;
		float m_BaseHeight = 0.0f;
		float m_StateOffsetX = 0.0f;
		float m_StateOffsetY = 0.0f;
		EHorizontalPlacement m_HorizontalPlacement = EHorizontalPlacement::VisibleBounds;
		bool m_Scalable = true;
		bool m_ScaleOnly = false;
	};

	struct SElementState
	{
		bool m_HasCustom = false;
		int m_PosXPermille = 0;
		int m_PosYPermille = 0;
		int m_ScalePercent = 100;

		float Scale(bool Scalable = true) const { return ResolveScale(m_HasCustom ? m_ScalePercent : 100, Scalable); }

		// 在内容高度尚未确定时读取目标锚点。贴底时返回屏幕底边。
		float AnchorY(float ScreenHeight) const
		{
			return RestoreAxisAnchor(m_PosYPermille / (float)POSITION_SCALE, 0.0f, 0.0f, ScreenHeight, 0.0f);
		}

		void BeginCustomPosition(const SVisibleElement &Visible, const CUIRect &Screen)
		{
			if(m_HasCustom)
				return;
			if(CNamedElements::Named(Visible.m_Element))
			{
				m_HasCustom = true;
				return;
			}

			// 首次操作可能只滚动滚轮。先记下当前锚点，不能把尚未保存的坐标当成左上角。
			m_PosXPermille = round_to_int(StoreAxisAnchor(Visible.m_TargetUiRect.x, Visible.m_BaseWidth, Screen.x, Screen.w, Visible.m_StateOffsetX) * POSITION_SCALE);
			m_PosYPermille = round_to_int(StoreAxisAnchor(Visible.m_TargetUiRect.y, Visible.m_BaseHeight, Screen.y, Screen.h, Visible.m_StateOffsetY) * POSITION_SCALE);
			m_HasCustom = true;
		}

		// 已经有像素布局的面板在排版前应用位置，模糊、文字、图表和命中框共用最终矩形。
		void ApplyPanel(CUIRect &Panel, float &PanelScale, vec2 Extent) const
		{
			if(!m_HasCustom || Panel.w <= 0 || Panel.h <= 0 || Extent.x <= 0 || Extent.y <= 0)
				return;
			const float Factor = std::min({Scale(), Extent.x / Panel.w, Extent.y / Panel.h});
			Panel.w *= Factor;
			Panel.h *= Factor;
			PanelScale *= Factor;
			Panel.x = std::clamp(Extent.x * m_PosXPermille / POSITION_SCALE, 0.0f, std::max(0.0f, Extent.x - Panel.w));
			Panel.y = std::clamp(Extent.y * m_PosYPermille / POSITION_SCALE, 0.0f, std::max(0.0f, Extent.y - Panel.h));
		}

		// 自动捕获的组件可能在内部多次切换投影，存相对屏幕的平移量即可一次应用到全部绘制。
		void PlaceCaptured(const SVisibleElement &Visible, const CUIRect &Screen, vec2 Target)
		{
			if(Visible.m_ScaleOnly || Screen.w <= EPSILON || Screen.h <= EPSILON)
				return;
			const float Factor = Scale();
			const auto Axis = [Factor](float Position, float Base, float Size, float Start, float Extent) {
				const float Anchor = SnapAxisToScreenEdges(Position, Size * Factor, Start, Extent);
				return round_to_int(((Anchor - Start) - (Base - Start) * Factor) * POSITION_SCALE / Extent);
			};
			m_PosXPermille = Axis(Target.x, Visible.m_TransformRect.x, Visible.m_BaseWidth, Screen.x, Screen.w);
			m_PosYPermille = Axis(Target.y, Visible.m_TransformRect.y, Visible.m_BaseHeight, Screen.y, Screen.h);
		}
	};

	inline CUIRect ToolbarRect(const CUIRect &Screen, float Width, float Height, float Margin, std::span<const SVisibleElement> Elements)
	{
		// 右上角常驻 FPS、丢包和击杀提示。优先沿右侧找到第一个不遮挡 HUD 的位置。
		const float X = std::max(Screen.x, Screen.x + Screen.w - Width - Margin);
		const float Bottom = Screen.y + Screen.h - Margin;
		CUIRect Candidate{X, Screen.y + Margin, Width, Height};
		for(size_t i = 0; i <= Elements.size(); ++i)
		{
			float Y = Candidate.y;
			for(const auto &Element : Elements)
			{
				const auto &Rect = Element.m_Rect;
				if(Rect.x < X + Width && Rect.x + Rect.w > X && Rect.y < Candidate.y + Height && Rect.y + Rect.h > Candidate.y)
					Y = std::max(Y, Rect.y + Rect.h + Margin);
			}
			if(Y == Candidate.y || Y + Height > Bottom)
				break;
			Candidate.y = Y;
		}
		return Candidate;
	}

	class CVisibleFrame
	{
		std::vector<SVisibleElement> m_vElements;
		bool m_Complete = true;

	public:
		void BeginFrame() noexcept
		{
			m_vElements.clear();
			m_Complete = true;
		}
		bool Complete() const noexcept { return m_Complete; }
		std::span<SVisibleElement> Elements() noexcept { return m_vElements; }
		std::span<const SVisibleElement> Elements() const noexcept { return m_vElements; }
		int HitTest(vec2 Mouse) const
		{
			// 大面板会包住常驻的小 HUD，优先选中被包住的元素。部分重叠时保留绘制顺序。
			int Hit = -1;
			for(int i = static_cast<int>(m_vElements.size()) - 1; i >= 0; --i)
			{
				const auto &Rect = m_vElements[i].m_Rect;
				if(!Rect.Inside(Mouse))
					continue;
				if(Hit >= 0)
				{
					const auto &Outer = m_vElements[Hit].m_Rect;
					if(Rect.x < Outer.x || Rect.y < Outer.y || Rect.x + Rect.w > Outer.x + Outer.w || Rect.y + Rect.h > Outer.y + Outer.h ||
						(Rect.w == Outer.w && Rect.h == Outer.h))
						continue;
				}
				Hit = i;
			}
			return Hit;
		}
		void RemoveAt(size_t Index) noexcept
		{
			m_vElements.erase(m_vElements.begin() + Index);
		}
		bool Register(const SVisibleElement &Element) noexcept
		{
			if(!m_Complete)
				return false;
			try
			{
				m_vElements.push_back(Element);
				return true;
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
			// 不让部分登记参与本帧拖动或缩放；HUD 的实际变换由调用方继续应用。
			m_vElements.clear();
			m_Complete = false;
			return false;
		}
	};

	inline const char *ElementToken(EHudEditorElement Element)
	{
		switch(Element)
		{
		case EHudEditorElement::HudMain: return "hud_main";
		case EHudEditorElement::HudPlayerState: return "hud_player_state";
		case EHudEditorElement::GameTimer: return "game_timer";
		case EHudEditorElement::PauseNotification: return "pause_notification";
		case EHudEditorElement::SuddenDeath: return "sudden_death";
		case EHudEditorElement::ScoreHud: return "score_hud";
		case EHudEditorElement::WarmupTimer: return "warmup_timer";
		case EHudEditorElement::DummyActions: return "dummy_actions";
		case EHudEditorElement::DummyMiniMap: return "dummy_minimap";
		case EHudEditorElement::TextInfo: return "text_info";
		case EHudEditorElement::SpectatorCount: return "spectator_count";
		case EHudEditorElement::MovementInfo: return "movement_info";
		case EHudEditorElement::JumpHint: return "jump_hint";
		case EHudEditorElement::MapProgressBar: return "map_progress_bar";
		case EHudEditorElement::SpectatorHud: return "spectator_hud";
		case EHudEditorElement::LocalTime: return "local_time";
		case EHudEditorElement::LegacyMediaInfo: return "legacy_media_info";
		case EHudEditorElement::MediaIsland: return "media_island";
		case EHudEditorElement::Lyrics: return "lyrics";
		case EHudEditorElement::Voting: return "voting";
		case EHudEditorElement::Chat: return "chat";
		case EHudEditorElement::VoiceOverlay: return "voice_overlay";
		case EHudEditorElement::InputOverlay: return "input_overlay";
		case EHudEditorElement::HudNotifications: return "hud_notifications";
		case EHudEditorElement::GoresDrownBoard: return "gores_drown_board";
		case EHudEditorElement::GoresRelativeProgress: return "gores_relative_progress";
		case EHudEditorElement::MobileIsland: return "mobile_island";
		case EHudEditorElement::FrozenTees: return "frozen_tees";
		case EHudEditorElement::BongoTee: return "bongo_tee";
		case EHudEditorElement::Count: break;
		}
		return "";
	}

	inline int ElementFromToken(const char *pToken)
	{
		for(int i = 0; i < static_cast<int>(EHudEditorElement::Count); ++i)
		{
			const auto Element = static_cast<EHudEditorElement>(i);
			if(std::strcmp(ElementToken(Element), pToken) == 0)
				return i;
		}
		return -1;
	}

	// 与 qm_jump_hint_text 配置容量一致；cpp 中的 static_assert 保证两边不漂移。
	inline constexpr int JUMP_HINT_TEXT_SIZE = 512;

	// 固定容量的撤销/重做栈：记录快照本身，撤销时把当前快照压回另一侧。
	// 栈满后丢弃最旧条目，避免长时间编辑无限占用内存。
	template<typename TSnapshot, size_t MaxEntries>
	class CUndoHistory
	{
		static_assert(MaxEntries > 0);

		std::vector<TSnapshot> m_vUndo;
		std::vector<TSnapshot> m_vRedo;

		static void PushCapped(std::vector<TSnapshot> &vEntries, const TSnapshot &Snapshot)
		{
			if(vEntries.size() >= MaxEntries)
				vEntries.erase(vEntries.begin());
			vEntries.push_back(Snapshot);
		}

	public:
		void Clear()
		{
			m_vUndo.clear();
			m_vRedo.clear();
		}
		bool CanUndo() const { return !m_vUndo.empty(); }
		bool CanRedo() const { return !m_vRedo.empty(); }

		// 一次修改完成后调用：前后状态相同则不入栈，避免空拖动占历史。
		void Record(const TSnapshot &Before, const TSnapshot &After)
		{
			if(Before == After)
				return;
			PushCapped(m_vUndo, Before);
			m_vRedo.clear();
		}

		bool Undo(const TSnapshot &Current, TSnapshot &Restored)
		{
			if(m_vUndo.empty())
				return false;
			PushCapped(m_vRedo, Current);
			Restored = m_vUndo.back();
			m_vUndo.pop_back();
			return true;
		}

		bool Redo(const TSnapshot &Current, TSnapshot &Restored)
		{
			if(m_vRedo.empty())
				return false;
			PushCapped(m_vUndo, Current);
			Restored = m_vRedo.back();
			m_vRedo.pop_back();
			return true;
		}
	};
} // namespace QmHudEditor

class CHudEditor : public CComponent
{
public:
	enum class ECaptureMode
	{
		OVERLAY,
		WORLD,
		PANEL,
	};

	// 自动捕获可嵌套，子组件或已有精确边界的 HUD 不并入外层。
	class CCapture
	{
		CHudEditor &m_Editor;
		const char *m_pName;
		ECaptureMode m_Mode;
		SGraphicsHudCapture m_Draw;
		SGraphicsHudCapture *m_pPrevious = nullptr;
		float m_Scale = 1.0f;

	public:
		CCapture(CHudEditor &Editor, const char *pName, ECaptureMode Mode);
		~CCapture();
		CCapture(const CCapture &) = delete;
		CCapture &operator=(const CCapture &) = delete;
		float Scale() const { return m_Scale; }
	};
	[[nodiscard]] CCapture Capture(const char *pName) { return {*this, pName, ECaptureMode::OVERLAY}; }
	[[nodiscard]] CCapture CaptureWorld(const char *pName) { return {*this, pName, ECaptureMode::WORLD}; }
	[[nodiscard]] CCapture CapturePanel(const char *pName) { return {*this, pName, ECaptureMode::PANEL}; }
	void ApplyPanel(const char *pName, CUIRect &Panel, float &PanelScale, vec2 Extent) const;
	bool NeedsCapture() const { return m_Active || m_HasNamedLayout; }

	struct STransformScope
	{
		SGraphicsHudCapture *m_pParentCapture = nullptr;
		bool m_Applied = false;
		float m_ScreenX0 = 0.0f;
		float m_ScreenY0 = 0.0f;
		float m_ScreenX1 = 0.0f;
		float m_ScreenY1 = 0.0f;
		CUIRect m_TargetRect{};
		CUIRect m_VisibleRect{};
		int m_Corners = IGraphics::CORNER_ALL;
		bool m_AnchoredLeft = false;
		bool m_AnchoredRight = false;
		bool m_AnchoredTop = false;
		bool m_AnchoredBottom = false;
		QmHudEditor::SEdgeMargin m_EdgeMargin{};
	};

	CHudEditor();
	int Sizeof() const override { return sizeof(*this); }

	void OnRender() override;
	void OnReset() override;
	void OnRelease() override;
	void OnStateChange(int NewState, int OldState) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnInput(const IInput::CEvent &Event) override;

	void SetActive(bool Active);
	bool IsActive() const { return m_Active; }
	void BeginRenderFrame();
	void UpdateVisibleRect(EHudEditorElement Element, const CUIRect &RenderedRect);
	const QmHudEditor::SElementState &LayoutState(EHudEditorElement Element) { return EnsureState(Element); }

	STransformScope PreviewTransform(EHudEditorElement Element, const CUIRect &DefaultRect, bool Scalable = true);
	STransformScope PreviewTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, bool Scalable = true);
	STransformScope PreviewTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, const QmHudEditor::SEdgeMargin &EdgeMargin, bool Scalable = true);
	STransformScope BeginTransform(EHudEditorElement Element, const CUIRect &DefaultRect, bool Scalable = true, bool ApplyMapScreen = true);
	STransformScope BeginTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, bool Scalable = true, bool ApplyMapScreen = true);
	STransformScope BeginTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, QmHudEditor::EHorizontalPlacement HorizontalPlacement, bool Scalable = true, bool ApplyMapScreen = true, float MinimumAnchorY = QmHudEditor::NO_MINIMUM_ANCHOR_Y);
	STransformScope BeginTransform(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, const QmHudEditor::SEdgeMargin &EdgeMargin, bool Scalable = true, bool ApplyMapScreen = true, QmHudEditor::EHorizontalPlacement HorizontalPlacement = QmHudEditor::EHorizontalPlacement::VisibleBounds, float MinimumAnchorY = QmHudEditor::NO_MINIMUM_ANCHOR_Y);
	void EndTransform(const STransformScope &Scope);

private:
	using SElementState = QmHudEditor::SElementState;
	using SVisibleElement = QmHudEditor::SVisibleElement;
	static constexpr int ELEMENT_COUNT = QmHudEditor::CNamedElements::ELEMENT_COUNT;

	struct SAlignmentReferences
	{
		std::array<QmHudEditor::SAxisReference, ELEMENT_COUNT> m_aXReferences{};
		std::array<QmHudEditor::SAxisReference, ELEMENT_COUNT> m_aYReferences{};
		int m_XCount = 0;
		int m_YCount = 0;
	};

	static constexpr int POSITION_SCALE = QmHudEditor::POSITION_SCALE;
	static constexpr int MIN_SCALE_PERCENT = QmHudEditor::MIN_SCALE_PERCENT;
	static constexpr int MAX_SCALE_PERCENT = QmHudEditor::MAX_SCALE_PERCENT;
	static constexpr size_t UNDO_HISTORY_LIMIT = 64;

	struct SLayoutSnapshot
	{
		std::array<SElementState, ELEMENT_COUNT> m_aElementStates{};
		char m_aJumpHintText[QmHudEditor::JUMP_HINT_TEXT_SIZE] = {};

		bool operator==(const SLayoutSnapshot &Other) const
		{
			if(std::strcmp(m_aJumpHintText, Other.m_aJumpHintText) != 0)
				return false;
			for(int i = 0; i < ELEMENT_COUNT; ++i)
			{
				const SElementState &Left = m_aElementStates[i];
				const SElementState &Right = Other.m_aElementStates[i];
				if(Left.m_HasCustom != Right.m_HasCustom ||
					Left.m_PosXPermille != Right.m_PosXPermille ||
					Left.m_PosYPermille != Right.m_PosYPermille ||
					Left.m_ScalePercent != Right.m_ScalePercent)
					return false;
			}
			return true;
		}
	};

	bool m_Active = false;
	bool m_HasNamedLayout = false;
	bool m_CaptureReady = false;
	QmHudEditor::CNamedElements m_NamedElements;
	bool m_DirtyLayout = false;
	bool m_LayoutLoaded = false;
	int m_DraggingElement = -1;
	vec2 m_DragGrabOffset = vec2(0.0f, 0.0f);
	// 手机：点选元素后右下角出现缩放把手，拖把手按中心距比例改缩放。
	int m_MobileSelectedElement = -1;
	bool m_MobileScaling = false;
	float m_MobileScaleStartPercent = 100.0f;
	float m_MobileScaleStartDistance = 1.0f;
	char m_aLayoutCache[2048] = {};
	std::array<SElementState, ELEMENT_COUNT> m_aElementStates{};
	std::array<QmHudEditor::CVisibleBounds, static_cast<int>(EHudEditorElement::Count)> m_aVisibleBounds{};
	QmHudEditor::CVisibleFrame m_VisibleFrame;
	bool m_InteractionUiActive = false;
	bool m_InteractionFrameSkipped = false;
	bool m_JumpHintTextEditorActive = false;
	bool m_JumpHintTextEditorNeedsFocus = false;
	CLineInputBuffered<512> m_JumpHintTextInput;
	QmHudEditor::CUndoHistory<SLayoutSnapshot, UNDO_HISTORY_LIMIT> m_LayoutHistory;
	bool m_UndoCaptureActive = false;
	SLayoutSnapshot m_UndoCapture{};

	void ResetRuntimeState();
	void SyncLayoutConfig();
	void ParseLayoutConfig(const char *pConfig);
	void SaveLayoutConfig();
	void ResetLayoutConfig();
	SLayoutSnapshot CaptureLayoutSnapshot();
	void ApplyLayoutSnapshot(const SLayoutSnapshot &Snapshot);
	void BeginUndoCapture();
	void CommitUndoCapture();
	void CancelUndoCapture();
	void Undo();
	void Redo();
	void ClampStateToScreen(SElementState &State, float BaseWidth, float BaseHeight, float StateOffsetX, float StateOffsetY) const;
	SElementState &EnsureState(EHudEditorElement Element);
	const SElementState &State(EHudEditorElement Element) const;
	int FindHoveredVisibleElement() const;
	int FindVisibleElementIndex(EHudEditorElement Element) const;
	void UpdateInteractionUi();
	void OpenJumpHintTextEditor();
	void SaveJumpHintTextEditor();
	void CloseJumpHintTextEditor();
	bool HandleElementDoubleClick(EHudEditorElement Element);
	bool DoJumpHintTextArea(CLineInput *pLineInput, const CUIRect *pRect, float FontSize);
	void RenderJumpHintTextEditor(const CUIRect &Screen);
	SAlignmentReferences BuildAlignmentReferences(EHudEditorElement DraggingElement) const;
	bool ComputeTransformPlacement(EHudEditorElement Element, const CUIRect &TransformRect, const CUIRect &VisibleRect, bool Scalable, STransformScope &Scope, SVisibleElement *pVisible, const QmHudEditor::SEdgeMargin &EdgeMargin, QmHudEditor::EHorizontalPlacement HorizontalPlacement = QmHudEditor::EHorizontalPlacement::VisibleBounds, float MinimumAnchorY = QmHudEditor::NO_MINIMUM_ANCHOR_Y);
	const char *ElementToken(EHudEditorElement Element) const;
	int ElementFromToken(const char *pToken);
};

#endif
