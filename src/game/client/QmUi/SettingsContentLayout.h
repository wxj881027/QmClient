#ifndef GAME_CLIENT_QMUI_SETTINGSCONTENTLAYOUT_H
#define GAME_CLIENT_QMUI_SETTINGSCONTENTLAYOUT_H

#include "QmStableIdIndex.h"
#include "SettingsRowSpring.h"

#include <engine/textrender.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

inline std::array<CUIRect, 2> ResolveSettingsTextColumns(const CUIRect &Row, float PrimaryFraction, float Gap)
{
	const float Width = std::max(0.0f, Row.w);
	Gap = std::clamp(Gap, 0.0f, Width);
	const float PrimaryWidth = std::clamp(Width * std::clamp(PrimaryFraction, 0.0f, 1.0f) - Gap, 0.0f, Width - Gap);
	return {{{Row.x, Row.y, PrimaryWidth, Row.h}, {Row.x + PrimaryWidth + Gap, Row.y, Width - PrimaryWidth - Gap, Row.h}}};
}

// 行声明只包含尺寸事实；绑定值与控件输入不进入测量缓存。
struct SSettingsContentRowDeclaration
{
	std::string m_Id;
	std::string m_Text;
	float m_MinimumHeight = 0.0f;
	float m_FontSize = 0.0f;
	float m_Indent = 0.0f;
	float m_Spacing = 0.0f;
	bool m_WrappedText = false;
	bool m_ControlText = false;
	float m_TextLineSpacing = 0.0f;
	float m_TextPadding = 0.0f;
	std::string m_SecondaryText;
	float m_PrimaryFraction = 0.0f;
	float m_ColumnGap = 0.0f;
	bool m_TextColumns = false;
	// 水平方向额外内缩（左右各一份）；<0 时沿用 m_TextPadding，用于输入框等自带清除槽的行。
	float m_TextHorizontalInset = -1.0f;

	// 区块标记只参与解析，行矩形始终保留完整绘制高度。
	size_t m_RevealEnd = 0;
	float m_Progress = 1.0f;
	float m_LeadingSpacing = 0.0f;

	bool operator==(const SSettingsContentRowDeclaration &Other) const
	{
		return m_RevealEnd == Other.m_RevealEnd && m_Progress == Other.m_Progress && m_LeadingSpacing == Other.m_LeadingSpacing && m_Id == Other.m_Id && m_Text == Other.m_Text && m_MinimumHeight == Other.m_MinimumHeight && m_FontSize == Other.m_FontSize && m_Indent == Other.m_Indent && m_Spacing == Other.m_Spacing && m_WrappedText == Other.m_WrappedText && m_ControlText == Other.m_ControlText && m_TextLineSpacing == Other.m_TextLineSpacing && m_TextPadding == Other.m_TextPadding && m_SecondaryText == Other.m_SecondaryText && m_PrimaryFraction == Other.m_PrimaryFraction && m_ColumnGap == Other.m_ColumnGap && m_TextColumns == Other.m_TextColumns && m_TextHorizontalInset == Other.m_TextHorizontalInset;
	}
};

struct SSettingsContentLayoutRow
{
	SSettingsContentRowDeclaration m_Declaration;
	CUIRect m_Rect;
};

class CSettingsExclusiveReveal;

struct SSettingsRowAnimations
{
	std::map<std::string, CSettingsRowReveal, std::less<>> m_Springs;
	std::map<std::string, std::shared_ptr<CSettingsExclusiveReveal>, std::less<>> m_Exclusive;
};

struct SSettingsRevealGeometry
{
	std::string m_Id;
	CUIRect m_Rect;
	float m_Progress;
};

// 几何与页面独立。原设置页和搜索页可共用静态控件矩形，各自的动画仍归当前布局所有。
class CSettingsContentLayout
{
	friend class CSettingsContentLayoutCache;
	struct SMeasurementKey
	{
		float m_Width;
		uint64_t m_FontRevision;
		std::optional<STextContainerLayout> m_TextLayout;
		bool m_HasMeasureText;
		bool m_HasMeasureControlText;

		bool operator==(const SMeasurementKey &) const = default;
	};
	struct SGeometry
	{
		std::vector<SSettingsContentLayoutRow> m_vRows;
		std::vector<SSettingsRevealGeometry> m_vReveals;
		// 只有嵌套布局需要保留额外的分组声明。普通布局直接以已发布行核对完整键。
		std::vector<SSettingsContentRowDeclaration> m_vGroupedDeclarations;
		CQmStableIdIndex<> m_RowIndex;
		CQmStableIdIndex<> m_RevealIndex;
		SMeasurementKey m_MeasurementKey{};
		float m_Height = 0.0f;
		bool m_TextMeasurementValid = true;

		std::string_view RowId(size_t Index) const { return m_vRows[Index].m_Declaration.m_Id; }
		std::string_view RevealId(size_t Index) const { return m_vReveals[Index].m_Id; }
		bool MatchesMetrics(const SMeasurementKey &Key) const
		{
			return m_TextMeasurementValid && m_MeasurementKey == Key;
		}
		bool MatchesRows(const std::vector<SSettingsContentRowDeclaration> &vRows) const
		{
			if(!m_vReveals.empty())
				return m_vGroupedDeclarations == vRows;
			return m_vRows.size() == vRows.size() && std::equal(vRows.begin(), vRows.end(), m_vRows.begin(), [](const auto &Declaration, const auto &Row) {
				return Declaration == Row.m_Declaration;
			});
		}
	};
	std::shared_ptr<const SGeometry> m_pGeometry;
	std::shared_ptr<SSettingsRowAnimations> m_pAnimations;

public:
	CSettingsContentLayout(std::shared_ptr<const SGeometry> pGeometry, std::shared_ptr<SSettingsRowAnimations> pAnimations) :
		m_pGeometry(std::move(pGeometry)), m_pAnimations(std::move(pAnimations)) {}
	SSettingsRowAnimations *Animations() const { return m_pAnimations.get(); }
	const SSettingsRevealGeometry *FindReveal(const char *pId) const
	{
		return m_pGeometry->m_RevealIndex.Find(pId, m_pGeometry->m_vReveals, [this](size_t Index) { return m_pGeometry->RevealId(Index); });
	}
	float Width() const { return m_pGeometry->m_MeasurementKey.m_Width; }
	float Height() const { return m_pGeometry->m_Height; }
	const std::vector<SSettingsContentLayoutRow> &Rows() const { return m_pGeometry->m_vRows; }
	const SSettingsContentLayoutRow *Find(const char *pId) const
	{
		return m_pGeometry->m_RowIndex.Find(pId, m_pGeometry->m_vRows, [this](size_t Index) { return m_pGeometry->RowId(Index); });
	}
};

class CSettingsContentLayoutCache
{
	friend class CSettingsContentLayoutScope;

public:
	using TGeometry = std::shared_ptr<const CSettingsContentLayout::SGeometry>;

private:
	TGeometry m_pReusableGeometry;
	std::shared_ptr<const CSettingsContentLayout> m_pLayout;
	std::shared_ptr<SSettingsRowAnimations> m_pAnimations;
	// 声明缓冲由缓存持有并复用：每帧每张卡都会重新声明内容，不能每次新建 vector。
	std::vector<SSettingsContentRowDeclaration> m_vScratchDeclarations;

public:
	// 页面退场时只保留有界的纯控件几何，不带动态文本、测量回调或交互来源。
	TGeometry ReusableGeometry() const noexcept
	{
		if(!m_pLayout)
			return {};
		const auto &Geometry = *m_pLayout->m_pGeometry;
		if(!Geometry.m_vReveals.empty() || Geometry.m_vRows.empty() || Geometry.m_vRows.size() > 128)
			return {};
		for(const auto &Row : Geometry.m_vRows)
		{
			const auto &D = Row.m_Declaration;
			if(D.m_Id.size() > 128 || D.m_TextColumns || D.m_WrappedText || D.m_ControlText || !D.m_Text.empty() || !D.m_SecondaryText.empty())
				return {};
		}
		return m_pLayout->m_pGeometry;
	}
	void SeedGeometry(const TGeometry &pGeometry) noexcept { m_pReusableGeometry = pGeometry; }

	SSettingsRowAnimations &Animations()
	{
		if(!m_pAnimations)
			m_pAnimations = std::make_shared<SSettingsRowAnimations>();
		return *m_pAnimations;
	}
	using FMeasureText = std::function<float(const char *, float, float)>;
	using FMeasureControlText = std::function<float(const SSettingsContentRowDeclaration &, float)>;
	const std::vector<SSettingsContentRowDeclaration> &Declarations() const { return m_vScratchDeclarations; }
	std::vector<SSettingsContentRowDeclaration> &ScratchDeclarations()
	{
		m_vScratchDeclarations.clear();
		return m_vScratchDeclarations;
	}
	// 标准排版提供投影与字体状态，允许跨布局复用单行测量。自定义回调仍只复用完整布局。
	std::shared_ptr<const CSettingsContentLayout> Resolve(const std::vector<SSettingsContentRowDeclaration> &vRows, float Width, uint64_t FontRevision, const FMeasureText &MeasureText, const FMeasureControlText &MeasureControlText = {}, const std::optional<STextContainerLayout> &TextLayout = {})
	{
		Width = std::isfinite(Width) ? std::max(0.0f, Width) : 0.0f;
		const CSettingsContentLayout::SMeasurementKey Key{Width, FontRevision, TextLayout, TextLayout && MeasureText, TextLayout && MeasureControlText};
		const bool SameMetrics = m_pLayout && m_pLayout->m_pGeometry->MatchesMetrics(Key);
		if(SameMetrics && m_pLayout->m_pGeometry->MatchesRows(vRows))
			return m_pLayout;
		if(m_pReusableGeometry && m_pReusableGeometry->MatchesMetrics(Key) && m_pReusableGeometry->MatchesRows(vRows))
		{
			m_pLayout = std::make_shared<CSettingsContentLayout>(m_pReusableGeometry, m_pAnimations);
			m_pReusableGeometry.reset();
			return m_pLayout;
		}
		// 声明键、索引与几何共用同一候选快照，准备失败不修改已发布缓存。
		std::vector<SSettingsContentRowDeclaration> Declarations(vRows);
		auto pGeometry = std::make_shared<CSettingsContentLayout::SGeometry>();
		pGeometry->m_MeasurementKey = Key;
		const auto pPrevious = SameMetrics && TextLayout ? m_pLayout : nullptr;
		pGeometry->m_vRows.reserve(Declarations.size());
		const bool Grouped = std::any_of(Declarations.begin(), Declarations.end(), [](const auto &Row) { return Row.m_RevealEnd != 0; });
		const auto ResolveRange = [&](const auto &Self, size_t Begin, size_t End, float BlockIndent) -> void {
			for(size_t i = Begin; i < End; ++i)
			{
				auto &Declaration = Declarations[i];
				if(Declaration.m_RevealEnd)
				{
					const float Top = pGeometry->m_Height;
					const float Left = std::clamp(BlockIndent + Declaration.m_Indent, 0.0f, Width);
					const size_t Next = std::min(End, Declaration.m_RevealEnd);
					// 顶层最后的揭示组不再把预留的分组尾距算进总高，否则展开/收起后卡尾多一档空白。
					const bool TrimTrailing = Begin == 0 && Next == End;
					if(Top > 0.0f)
						pGeometry->m_Height += Declaration.m_LeadingSpacing;
					Self(Self, i + 1, Next, Left);
					const float VisibleHeight = (pGeometry->m_Height - Top) * Declaration.m_Progress;
					pGeometry->m_vReveals.push_back({Declaration.m_Id, {Left, Top, Width - Left, VisibleHeight}, Declaration.m_Progress});
					pGeometry->m_Height = Top + VisibleHeight + (TrimTrailing ? 0.0f : Declaration.m_Spacing);
					i = Next - 1;
					continue;
				}
				const float Indent = std::clamp(BlockIndent + Declaration.m_Indent, 0.0f, Width);
				const float RowWidth = std::max(0.0f, Width - Indent);
				const float Left = Declaration.m_ControlText ? BlockIndent : Indent;
				float Height = std::max(0.0f, Declaration.m_MinimumHeight);
				// 展开进度只改变纵向布局。多行控件的矩形包含标签，核对父级缩进后才能复用行高。
				const auto *pOldRow = pPrevious && (Declaration.m_TextColumns || Declaration.m_WrappedText) ? pPrevious->Find(Declaration.m_Id.c_str()) : nullptr;
				if(pOldRow && pOldRow->m_Rect.x == Left && pOldRow->m_Declaration == Declaration)
					Height = pOldRow->m_Rect.h;
				else if(Declaration.m_TextColumns && MeasureText)
				{
					const auto Columns = ResolveSettingsTextColumns({0, 0, RowWidth, Height}, Declaration.m_PrimaryFraction, Declaration.m_ColumnGap);
					const char *apText[] = {Declaration.m_Text.c_str(), Declaration.m_SecondaryText.c_str()};
					for(int Index = 0; Index < 2; ++Index)
					{
						if(Columns[Index].w <= 0.0f)
							continue;
						const float TextHeight = MeasureText(apText[Index], Columns[Index].w, Declaration.m_FontSize);
						if(std::isfinite(TextHeight))
							Height = std::max(Height, TextHeight);
						else
							pGeometry->m_TextMeasurementValid = false;
					}
				}
				else if(Declaration.m_WrappedText && RowWidth > 0.0f && (MeasureText || (Declaration.m_ControlText && MeasureControlText)))
				{
					const float TextHeight = Declaration.m_ControlText && MeasureControlText ? MeasureControlText(Declaration, RowWidth) : MeasureText(Declaration.m_Text.c_str(), RowWidth, Declaration.m_FontSize);
					if(std::isfinite(TextHeight))
						Height = std::max(Height, TextHeight);
					else
						pGeometry->m_TextMeasurementValid = false;
				}
				const CUIRect Rect{Left, pGeometry->m_Height, Declaration.m_ControlText ? Width - BlockIndent : RowWidth, Height};
				pGeometry->m_Height += Height + std::max(0.0f, Declaration.m_Spacing);
				pGeometry->m_vRows.push_back({Grouped ? Declaration : std::move(Declaration), Rect});
			}
		};
		ResolveRange(ResolveRange, 0, Declarations.size(), 0.0f);
		if(Grouped)
			pGeometry->m_vGroupedDeclarations = std::move(Declarations);
		pGeometry->m_RowIndex = CQmStableIdIndex<>(pGeometry->m_vRows.size(), [&](size_t Index) { return pGeometry->RowId(Index); });
		pGeometry->m_RevealIndex = CQmStableIdIndex<>(pGeometry->m_vReveals.size(), [&](size_t Index) { return pGeometry->RevealId(Index); });
		m_pLayout = std::make_shared<CSettingsContentLayout>(std::move(pGeometry), m_pAnimations);
		m_pReusableGeometry.reset();
		return m_pLayout;
	}
};

// Deck 与行为测试共用同帧边界：先消费既有布局上的输入，再发布本帧最终布局。
template<typename TInput, typename TResolve>
inline bool ExecuteSettingsContentInputThenResolve(const std::shared_ptr<const CSettingsContentLayout> &pPreviousLayout, const CUIRect &Content, TInput &&Input, TResolve &&Resolve)
{
	if(!pPreviousLayout)
		return false;
	Input(*pPreviousLayout, Content);
	return Resolve(pPreviousLayout->Width()) != pPreviousLayout;
}

enum class ESettingsContentPass
{
	DECLARE,
	INPUT,
	DRAW,
};

// 旧菜单签名的迁移桥：作用域明确携带声明或不可变布局，不修改全局配置快照。
// 新模块可直接使用声明和 Layout，迁移模块在同一内容函数中登记稳定行 ID。
class CSettingsContentLayoutScope
{
	inline static thread_local CSettingsContentLayoutScope *s_pCurrent = nullptr;
	CSettingsContentLayoutScope *m_pPrevious;
	// 复用缓存自有缓冲时仅前缀是本趟声明，退出作用域后截掉未使用的旧行。
	size_t m_DeclaredCount = 0;
	bool m_ReusingRows = false;

public:
	ESettingsContentPass m_Pass;
	std::vector<SSettingsContentRowDeclaration> *m_pDeclarations = nullptr;
	const CSettingsContentLayout *m_pLayout = nullptr;
	CUIRect m_Origin{};
	bool m_HasOrigin = false;
	// 纯控件卡片无需读取文字投影，也不因投影变化重算布局。
	bool m_HasTextRows = false;
	// 已由声明方自行预留行距的行：后续对该行的间距只按较大者合并，避免重复叠加成双倍空隙。
	size_t m_MinimumSpacingRow = SIZE_MAX;
	size_t m_LastGroup = SIZE_MAX;
	float m_PendingGroupGap = 0.0f;
	float m_SubRowSpacing = -1.0f;
	// 卡片默认行距：由声明桥按当前页面 LineSpacing 注入，Flow 未显式传间距时使用。
	float m_DefaultRowSpacing = 0.0f;
	int m_DependentIndentDepth = 0;
	size_t m_AnonymousGroup = 0;
	SSettingsRowAnimations *m_pAnimations = nullptr;
	CSettingsContentLayoutScope(std::vector<SSettingsContentRowDeclaration> &vRows, SSettingsRowAnimations *pAnimations = nullptr) : m_pPrevious(s_pCurrent), m_Pass(ESettingsContentPass::DECLARE), m_pDeclarations(&vRows), m_pAnimations(pAnimations ? pAnimations : (s_pCurrent ? s_pCurrent->m_pAnimations : nullptr)) { s_pCurrent = this; }
	explicit CSettingsContentLayoutScope(CSettingsContentLayoutCache &Cache) :
		CSettingsContentLayoutScope(Cache.m_vScratchDeclarations, &Cache.Animations())
	{
		m_ReusingRows = true;
	}
	size_t DeclarationCount() const { return m_ReusingRows ? m_DeclaredCount : m_pDeclarations->size(); }
	SSettingsContentRowDeclaration &AppendRow(const char *pId, const char *pText = "", const char *pSecondary = "")
	{
		const size_t Index = DeclarationCount();
		if(Index == m_pDeclarations->size())
			m_pDeclarations->emplace_back();
		auto &Row = (*m_pDeclarations)[Index];
		// 保留字符串容量，重置上一趟可能写入的全部行属性，包括控制行与展开组互换。
		Row.m_Id.assign(pId);
		Row.m_Text.assign(pText);
		Row.m_SecondaryText.assign(pSecondary);
		Row.m_MinimumHeight = 0.0f;
		Row.m_FontSize = 0.0f;
		Row.m_Indent = 0.0f;
		Row.m_Spacing = 0.0f;
		Row.m_WrappedText = false;
		Row.m_ControlText = false;
		Row.m_TextLineSpacing = 0.0f;
		Row.m_TextPadding = 0.0f;
		Row.m_PrimaryFraction = 0.0f;
		Row.m_ColumnGap = 0.0f;
		Row.m_TextColumns = false;
		Row.m_TextHorizontalInset = -1.0f;
		Row.m_RevealEnd = 0;
		Row.m_Progress = 1.0f;
		Row.m_LeadingSpacing = 0.0f;
		++m_DeclaredCount;
		return Row;
	}
	CSettingsContentLayoutScope(const CSettingsContentLayout &Layout, ESettingsContentPass Pass) : m_pPrevious(s_pCurrent), m_Pass(Pass), m_pLayout(&Layout), m_pAnimations(Layout.Animations() ? Layout.Animations() : (s_pCurrent ? s_pCurrent->m_pAnimations : nullptr)) { s_pCurrent = this; }
	// 专用二维编辑器自行解析内部几何；外层只登记真实块尺寸，内部不复用卡片行坐标。
	CSettingsContentLayoutScope() : m_pPrevious(s_pCurrent), m_Pass(ESettingsContentPass::DRAW) { s_pCurrent = nullptr; }
	~CSettingsContentLayoutScope()
	{
		if(m_ReusingRows)
			m_pDeclarations->resize(m_DeclaredCount);
		s_pCurrent = m_pPrevious;
	}
	CSettingsContentLayoutScope(const CSettingsContentLayoutScope &) = delete;
	CSettingsContentLayoutScope &operator=(const CSettingsContentLayoutScope &) = delete;
	static CSettingsContentLayoutScope *Current() { return s_pCurrent; }
};

class CSettingsContentLayoutFlow
{
public:
	// 传入该值表示让布局流使用卡片默认行距；显式传 0 表示紧凑行。
	static constexpr float AUTO_SPACING = -1.0f;

private:
	CUIRect &m_Content;
	CSettingsContentLayoutScope *m_pScope = CSettingsContentLayoutScope::Current();
	const CUIRect m_Origin;
	const float m_DefaultRowSpacing = 0.0f;
	const SSettingsContentLayoutRow *Place(const char *pId, CUIRect &Row)
	{
		const auto *pRow = m_pScope->m_pLayout->Find(pId);
		if(pRow == nullptr)
			return nullptr; // 输入提交新增分支时，本帧不能命中上一布局不存在的控件。
		Row = pRow->m_Rect;
		Row.x += m_Origin.x;
		Row.y += m_Origin.y;
		m_Content.y = m_Origin.y + m_pScope->m_pLayout->Height();
		m_Content.h = m_Origin.h - m_pScope->m_pLayout->Height();
		return pRow;
	}

public:
	explicit CSettingsContentLayoutFlow(CUIRect &Content, float DefaultRowSpacing = 0.0f) :
		m_Content(Content), m_Origin(ResolveOrigin(Content)), m_DefaultRowSpacing(std::max(0.0f, DefaultRowSpacing)) {}

	float DefaultRowSpacing() const
	{
		if(m_pScope != nullptr && m_pScope->m_DefaultRowSpacing > 0.0f)
			return m_pScope->m_DefaultRowSpacing;
		return m_DefaultRowSpacing;
	}
	bool InSubRowReveal() const { return m_pScope != nullptr && m_pScope->m_SubRowSpacing >= 0.0f; }

private:
	float ResolveRowSpacing(float SpacingBefore) const
	{
		return RowSpacing(SpacingBefore < 0.0f ? DefaultRowSpacing() : SpacingBefore);
	}
	CUIRect ResolveOrigin(const CUIRect &Content)
	{
		if(m_pScope == nullptr || Declaring())
			return Content;
		// 同一卡片可由多个内容 helper 声明；回放必须始终使用卡片原点，
		// 不能把前一个 helper 已消费的光标当成下一组行的原点。
		if(!m_pScope->m_HasOrigin)
		{
			m_pScope->m_Origin = Content;
			m_pScope->m_HasOrigin = true;
		}
		return m_pScope->m_Origin;
	}

public:
	bool Input() const { return m_pScope == nullptr || m_pScope->m_Pass == ESettingsContentPass::INPUT; }
	bool Drawing() const { return m_pScope == nullptr || m_pScope->m_Pass == ESettingsContentPass::DRAW; }
	bool Declaring() const { return m_pScope && m_pScope->m_Pass == ESettingsContentPass::DECLARE; }
	// 只读：Flow 到此刻已经推进的高度。用法是「声明一段内容前后各取一次，差值是它的占高」。
	// 声明趟按已登记的「行高 + 行距」累计，与布局高度同口径；自动换行的文本要等布局解析
	// 才有真实行高，所以含换行文本的行会比最终布局高度略小。输入/绘制趟不再产生声明，
	// 这里返回本帧布局总高度（区间差恒为 0），只适合观察总量。没有布局作用域的自绘卡片
	// 直接按内容游标位移给出真实推进高度。
	float AdvancedHeight() const
	{
		if(Declaring())
		{
			if(m_pScope->m_pDeclarations == nullptr)
				return 0.0f;
			const auto &vRows = *m_pScope->m_pDeclarations;
			const auto Measure = [&](const auto &Self, size_t Begin, size_t End) -> float {
				float Height = 0.0f;
				for(size_t i = Begin; i < End; ++i)
				{
					const auto &Row = vRows[i];
					Height += Row.m_Spacing;
					if(Row.m_RevealEnd)
					{
						const size_t Next = std::min(End, Row.m_RevealEnd);
						Height += (Row.m_LeadingSpacing + Self(Self, i + 1, Next)) * Row.m_Progress;
						i = Next - 1;
					}
					else
						Height += std::max(0.0f, Row.m_MinimumHeight);
				}
				return Height;
			};
			return Measure(Measure, 0, m_pScope->DeclarationCount());
		}
		if(m_pScope != nullptr)
			return m_pScope->m_pLayout != nullptr ? m_pScope->m_pLayout->Height() : 0.0f;
		return std::max(0.0f, m_Content.y - m_Origin.y);
	}
	const char *PublishedText(const char *pId, const char *pFallback) const
	{
		if(m_pScope && m_pScope->m_pLayout)
		{
			const auto *pRow = m_pScope->m_pLayout->Find(pId);
			if(pRow)
				return pRow->m_Declaration.m_Text.c_str();
		}
		return pFallback;
	}
	bool Control(const char *pId, float Height, CUIRect &Row, float SpacingBefore = AUTO_SPACING)
	{
		Height = std::max(0.0f, Height);
		if(Declaring())
		{
			const float Spacing = ResolveRowSpacing(SpacingBefore);
			if(Spacing > 0.0f)
			{
				if(m_pScope->m_SubRowSpacing >= 0.0f)
					ReserveSpacing(Spacing);
				else
					EnsureSpacing(Spacing);
			}
			FinishGroupSpacing();
			m_pScope->AppendRow(pId).m_MinimumHeight = Height;
			return false;
		}
		if(m_pScope)
			return Place(pId, Row) != nullptr && Row.w > 0.0f && Row.h > 0.0f;
		if(m_Content.y != m_Origin.y)
			EnsureSpacing(ResolveRowSpacing(SpacingBefore));
		m_Content.HSplitTop(Height, &Row, &m_Content);
		return true;
	}

	struct SReveal
	{
		size_t m_Start = SIZE_MAX;
		float m_Top = 0.0f;
		float m_PreviousSpacing = -1.0f;
		float m_Progress = 1.0f;
		bool m_AddedDependentIndent = false;
		size_t m_PrecedingRow = SIZE_MAX;
		std::optional<CUIRect> m_Clip;
	};

	SReveal BeginReveal(float Progress, const char *pId = nullptr, float Indent = 0.0f, float SubRowSpacing = -1.0f)
	{
		SReveal Reveal;
		Reveal.m_Progress = std::clamp(Progress, 0.0f, 1.0f);
		Reveal.m_Top = m_Content.y;
		if(!m_pScope)
			return Reveal;
		std::string Anonymous;
		if(!pId)
		{
			Anonymous = "#" + std::to_string(m_pScope->m_AnonymousGroup++);
			pId = Anonymous.c_str();
		}
		if(Declaring())
		{
			if(SubRowSpacing >= 0.0f && m_pScope->DeclarationCount() != 0)
			{
				Reveal.m_PrecedingRow = LastSpacingRow();
			}
			FinishGroupSpacing();
			if(SubRowSpacing >= 0.0f && Indent > 0.0f)
			{
				Reveal.m_AddedDependentIndent = m_pScope->m_DependentIndentDepth < 2;
				if(Reveal.m_AddedDependentIndent)
					++m_pScope->m_DependentIndentDepth;
				else
					Indent = 0.0f;
			}
			Reveal.m_Start = m_pScope->DeclarationCount();
			auto &Group = m_pScope->AppendRow(pId);
			Group.m_Progress = Reveal.m_Progress;
			Group.m_Indent = Indent;
			Group.m_RevealEnd = SIZE_MAX;
			Reveal.m_PreviousSpacing = m_pScope->m_SubRowSpacing;
			if(SubRowSpacing >= 0.0f)
				m_pScope->m_SubRowSpacing = SubRowSpacing;
		}
		else if(const auto *pGroup = m_pScope->m_pLayout->FindReveal(pId))
		{
			Reveal.m_Progress = pGroup->m_Progress;
			if(Reveal.m_Progress < 1.0f)
			{
				Reveal.m_Clip = pGroup->m_Rect;
				Reveal.m_Clip->x += m_Origin.x;
				Reveal.m_Clip->y += m_Origin.y;
			}
		}
		else
			Reveal.m_Clip = CUIRect{};
		return Reveal;
	}

	void EndReveal(const SReveal &Reveal)
	{
		if(Declaring())
		{
			auto &vRows = *m_pScope->m_pDeclarations;
			auto &Group = vRows[Reveal.m_Start];
			Group.m_RevealEnd = m_pScope->DeclarationCount();
			if(Reveal.m_PrecedingRow != SIZE_MAX && Reveal.m_Start + 1 < Group.m_RevealEnd)
			{
				// 父行已留的间距移到组后，组前间距随展开进度变化。卡尾不额外留白。
				auto &Previous = vRows[Reveal.m_PrecedingRow];
				const float Gap = m_pScope->m_SubRowSpacing;
				// 揭示区首行可能显式声明了更大的 SectionGap，不能被普通子行间距压回去。
				Group.m_LeadingSpacing = std::max(Group.m_LeadingSpacing, Gap);
				auto &Tail = vRows[LastSpacingRow()];
				Group.m_Spacing = std::min(Gap, Tail.m_Spacing);
				Tail.m_Spacing -= Group.m_Spacing;
				if(Previous.m_RevealEnd != SIZE_MAX)
				{
					const float Reserved = std::min(Gap, Previous.m_Spacing);
					Group.m_Spacing = std::max(Group.m_Spacing, Reserved);
					Previous.m_Spacing -= Reserved;
				}
				m_pScope->m_PendingGroupGap = Gap;
				m_pScope->m_MinimumSpacingRow = Reveal.m_Start;
			}
			m_pScope->m_LastGroup = Reveal.m_Start;
			m_pScope->m_SubRowSpacing = Reveal.m_PreviousSpacing;
			if(Reveal.m_AddedDependentIndent)
				--m_pScope->m_DependentIndentDepth;
		}
		else if(!m_pScope)
		{
			const float Hidden = (m_Content.y - Reveal.m_Top) * (1.0f - Reveal.m_Progress);
			m_Content.y -= Hidden;
			m_Content.h += Hidden;
		}
	}

	float RowSpacing(float Spacing) const
	{
		Spacing = std::max(0.0f, Spacing);
		if(Spacing > 0.0f && m_pScope && m_pScope->m_SubRowSpacing >= 0.0f)
			return std::max(Spacing, m_pScope->m_SubRowSpacing);
		return Spacing;
	}
	// 折叠行已预留的行距可以跨过紧随其后的区块边界抵扣。
	void ReserveSpacing(float Height)
	{
		ApplySpacing(Height, true);
	}
	void Space(float Height) { ApplySpacing(RowSpacing(Height), false); }
	void SpaceExact(float Height) { ApplySpacing(Height, false); }
	// 只保证至少一档行距，不与已有行尾间距叠加；自动行距与行前距走这里。
	void EnsureSpacing(float Height)
	{
		Height = std::max(0.0f, Height);
		if(Declaring())
		{
			auto &vRows = *m_pScope->m_pDeclarations;
			if(m_pScope->DeclarationCount() == 0)
				return;
			size_t Index = LastSpacingRow();
			// 正在声明的 reveal 组首行：行前距归前一条可见行，避免与它已有尾距叠成双倍。
			if(vRows[Index].m_RevealEnd == SIZE_MAX)
			{
				while(Index > 0 && vRows[Index].m_RevealEnd == SIZE_MAX)
					--Index;
				if(vRows[Index].m_RevealEnd == SIZE_MAX)
					return;
			}
			vRows[Index].m_Spacing = std::max(vRows[Index].m_Spacing, Height);
		}
		else if(!m_pScope)
		{
			if(m_Content.y != m_Origin.y)
				m_Content.HSplitTop(Height, nullptr, &m_Content);
		}
	}

private:
	size_t LastSpacingRow() const
	{
		const auto &vRows = *m_pScope->m_pDeclarations;
		const size_t Last = m_pScope->m_LastGroup;
		const size_t Count = m_pScope->DeclarationCount();
		return Last < Count && vRows[Last].m_RevealEnd == Count ? Last : Count - 1;
	}

	void FinishGroupSpacing()
	{
		if(m_pScope->m_PendingGroupGap > 0.0f)
		{
			ReserveSpacing(m_pScope->m_PendingGroupGap);
			m_pScope->m_PendingGroupGap = 0.0f;
		}
	}

	void ApplySpacing(float Height, bool Reserve)
	{
		Height = std::max(0.0f, Height);
		if(Declaring())
		{
			auto &vRows = *m_pScope->m_pDeclarations;
			if(m_pScope->DeclarationCount() == 0)
				return;
			const size_t Index = LastSpacingRow();
			auto &Row = vRows[Index];
			const bool Leading = Row.m_RevealEnd == SIZE_MAX;
			float &Gap = Leading ? Row.m_LeadingSpacing : Row.m_Spacing;
			if(Reserve || Index == m_pScope->m_MinimumSpacingRow)
				Gap = std::max(Gap, Height);
			else if(Leading && Index && Index - 1 == m_pScope->m_MinimumSpacingRow)
				Gap += std::max(0.0f, Height - vRows[Index - 1].m_Spacing);
			else
				Gap += Height;
			if(Reserve)
				m_pScope->m_MinimumSpacingRow = Index;
		}
		else if(!m_pScope)
			m_Content.HSplitTop(Height, nullptr, &m_Content);
	}

public:
	// 多行输入测量 control 列的文本，回放仍发布包含 label 的完整行。
	bool MeasuredControl(const char *pId, const char *pText, float MinimumHeight, float FontSize, float ControlIndent, float TextLineSpacing, float TextPadding, CUIRect &Row, const CSettingsContentLayoutCache::FMeasureControlText &Measure, float TextHorizontalInset = -1.0f, float SpacingBefore = AUTO_SPACING)
	{
		if(Declaring())
		{
			const float Spacing = ResolveRowSpacing(SpacingBefore);
			if(Spacing > 0.0f)
			{
				if(m_pScope->m_SubRowSpacing >= 0.0f)
					ReserveSpacing(Spacing);
				else
					EnsureSpacing(Spacing);
			}
			FinishGroupSpacing();
			m_pScope->m_HasTextRows = true;
			auto &Declaration = m_pScope->AppendRow(pId, pText);
			Declaration.m_MinimumHeight = MinimumHeight;
			Declaration.m_FontSize = FontSize;
			Declaration.m_Indent = ControlIndent;
			Declaration.m_WrappedText = true;
			Declaration.m_ControlText = true;
			Declaration.m_TextLineSpacing = TextLineSpacing;
			Declaration.m_TextPadding = TextPadding;
			Declaration.m_TextHorizontalInset = TextHorizontalInset;
			return false;
		}
		if(m_pScope)
			return Place(pId, Row) != nullptr && Row.w > 0.0f && Row.h > 0.0f;
		EnsureSpacing(ResolveRowSpacing(SpacingBefore));
		SSettingsContentRowDeclaration Declaration{pId, pText, MinimumHeight, FontSize, ControlIndent, 0.0f, true, true, TextLineSpacing, TextPadding};
		Declaration.m_TextHorizontalInset = TextHorizontalInset;
		const float Height = Measure ? std::max(MinimumHeight, Measure(Declaration, std::max(0.0f, m_Content.w - ControlIndent))) : MinimumHeight;
		m_Content.HSplitTop(Height, &Row, &m_Content);
		return true;
	}
	void Text(const char *pId, const char *pText, float Indent, float FontSize, const CSettingsContentLayoutCache::FMeasureText &Measure, const std::function<void(const CUIRect &, const char *)> &Draw, float MinimumHeight = 0.0f, float SpacingBefore = AUTO_SPACING)
	{
		const float Spacing = ResolveRowSpacing(SpacingBefore);
		if(Declaring())
		{
			if(Spacing > 0.0f)
			{
				if(m_pScope->m_SubRowSpacing >= 0.0f)
					ReserveSpacing(Spacing);
				else
					EnsureSpacing(Spacing);
			}
			FinishGroupSpacing();
			m_pScope->m_HasTextRows = true;
			auto &Declaration = m_pScope->AppendRow(pId, pText);
			Declaration.m_MinimumHeight = std::max(FontSize, MinimumHeight);
			Declaration.m_FontSize = FontSize;
			Declaration.m_Indent = Indent;
			Declaration.m_WrappedText = true;
			return;
		}
		CUIRect Row;
		if(m_pScope)
		{
			const auto *pRow = Place(pId, Row);
			if(pRow && Row.w > 0.0f && Row.h > 0.0f && m_pScope->m_Pass == ESettingsContentPass::DRAW)
				Draw(Row, pRow->m_Declaration.m_Text.c_str());
			return;
		}
		EnsureSpacing(Spacing);
		const float Left = std::clamp(Indent, 0.0f, std::max(0.0f, m_Content.w));
		const float Width = std::max(1.0f, m_Content.w - Left);
		m_Content.HSplitTop(std::max({FontSize, MinimumHeight, Measure ? Measure(pText, Width, FontSize) : FontSize}), &Row, &m_Content);
		Row.x += Left;
		Row.w = Width;
		Draw(Row, pText);
	}
	void TextColumns(const char *pId, const char *pPrimary, const char *pSecondary, float FontSize, float MinimumHeight, float PrimaryFraction, float Gap, const CSettingsContentLayoutCache::FMeasureText &Measure, const std::function<void(const CUIRect &, const char *)> &Draw, float SpacingBefore = AUTO_SPACING)
	{
		const auto DrawColumns = [&](const CUIRect &Row, const SSettingsContentRowDeclaration &Declaration) {
			const auto Columns = ResolveSettingsTextColumns(Row, Declaration.m_PrimaryFraction, Declaration.m_ColumnGap);
			if(Columns[0].w > 0.0f)
				Draw(Columns[0], Declaration.m_Text.c_str());
			if(Columns[1].w > 0.0f)
				Draw(Columns[1], Declaration.m_SecondaryText.c_str());
		};
		CUIRect Row;
		if(m_pScope && !Declaring())
		{
			const auto *pRow = Place(pId, Row);
			if(pRow && Drawing())
				DrawColumns(Row, pRow->m_Declaration);
			return;
		}
		const float Spacing = ResolveRowSpacing(SpacingBefore);
		const auto SetColumns = [&](SSettingsContentRowDeclaration &Declaration) {
			Declaration.m_MinimumHeight = MinimumHeight;
			Declaration.m_FontSize = FontSize;
			Declaration.m_PrimaryFraction = PrimaryFraction;
			Declaration.m_ColumnGap = Gap;
			Declaration.m_TextColumns = true;
		};
		if(Declaring())
		{
			if(Spacing > 0.0f)
			{
				if(m_pScope->m_SubRowSpacing >= 0.0f)
					ReserveSpacing(Spacing);
				else
					EnsureSpacing(Spacing);
			}
			FinishGroupSpacing();
			m_pScope->m_HasTextRows = true;
			SetColumns(m_pScope->AppendRow(pId, pPrimary, pSecondary));
			return;
		}
		EnsureSpacing(Spacing);
		SSettingsContentRowDeclaration Declaration{pId, pPrimary};
		Declaration.m_SecondaryText = pSecondary;
		SetColumns(Declaration);
		CSettingsContentLayoutCache Cache;
		const auto pLayout = Cache.Resolve({Declaration}, m_Content.w, 0, Measure);
		m_Content.HSplitTop(pLayout->Height(), &Row, &m_Content);
		DrawColumns(Row, Declaration);
	}
};

#endif
