#include <engine/keys.h>

#include <game/client/QmUi/SettingsRowReveal.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_input.h>

#include <algorithm>

namespace
{
	class QmSettingsDependentRows : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		CSettingsContentLayoutCache m_Cache;
		CButtonContainer m_Button;
		bool m_Enabled = false;
		int m_Motion = 2;
		int m_Clicks = 0;
		CUIRect m_Child{}, m_Text{}, m_Clip{};
		float m_Alpha = 1.0f;

		void Content()
		{
			CUIRect Area{40, 40, 200, 300}, Row;
			CSettingsContentLayoutFlow Flow(Area);
			Flow.Control("parent", 20, Row);
			if(const auto Children = SettingsDependentRows::Reveal("children", &m_Ui, Flow, m_Enabled, 0.016f, m_Motion, 1.0f))
			{
				if(Flow.Control("child", 24, Row))
				{
					m_Child = Row;
					m_Alpha = m_Ui.ControlAlphaScale();
					if(m_Ui.IsClipped())
						m_Clip = *m_Ui.ClipArea();
					if(Flow.Input())
						m_Clicks += m_Ui.DoButtonLogic(&m_Button, 0, &Row, BUTTONFLAG_LEFT);
				}
				Flow.Text("description", "wrapped", 0, 10, 0, {}, [this](const CUIRect &Text, const char *) { m_Text = Text; });
				Flow.MeasuredControl("editor", "multiline", 20, 10, 12, 1, 2, Row, {});
			}
			Flow.Control("below", 20, Row);
		}

		void NestedContent()
		{
			CUIRect Area{40, 40, 200, 300}, Row;
			CSettingsContentLayoutFlow Flow(Area);
			Flow.Control("parent", 20, Row);
			if(const auto Outer = SettingsDependentRows::Reveal("outer", &m_Ui, Flow, m_Enabled, 0.016f, m_Motion, 1.0f))
			{
				Flow.Control("mode", 24, Row);
				if(const auto Inner = SettingsDependentRows::Reveal("inner", &m_Ui, Flow, m_Enabled, 0.016f, m_Motion, 1.0f))
				{
					Flow.Control("param", 24, Row);
					if(const auto Details = SettingsDependentRows::Reveal("details", &m_Ui, Flow, m_Enabled, 0.016f, m_Motion, 1.0f))
						Flow.Control("detail", 24, Row);
				}
				Flow.Control("mode-sibling", 24, Row);
			}
			Flow.Control("parent-sibling", 24, Row);
		}

		void ExclusiveContent()
		{
			CUIRect Area{40, 40, 200, 300}, Row;
			CSettingsContentLayoutFlow Flow(Area);
			Flow.Control("parent", 20, Row);
			if(const auto Outer = SettingsDependentRows::Reveal("outer", &m_Ui, Flow, m_Enabled, 0.016f, m_Motion, 1.0f))
			{
				Flow.Control("mode", 24, Row);
				CSettingsExclusiveReveal Fallback;
				auto &Group = QmSettingsExclusiveGroup("exclusive", Fallback);
				Group.Update(0, 2, 0.016f, m_Motion);
				{
					const CSettingsExclusiveBranchScope Branch(&m_Ui, Flow, Group, 0);
					if(Branch.Visible())
						Flow.Control("param", 24, Row);
				}
				{
					const CSettingsExclusiveBranchScope Branch(&m_Ui, Flow, Group, 1);
					if(Branch.Visible())
						Flow.Control("other-param", 24, Row);
				}
				Flow.SpaceExact(Group.SlotPadding());
			}
		}

		std::shared_ptr<const CSettingsContentLayout> Declare(CSettingsContentLayoutCache &Cache)
		{
			auto &vRows = Cache.ScratchDeclarations();
			{
				CSettingsContentLayoutScope Scope(vRows, &Cache.Animations());
				Content();
			}
			return Cache.Resolve(vRows, 200, 0, [](const char *, float, float) { return 36.0f; }, [](const auto &, float) { return 40.0f; });
		}

		std::shared_ptr<const CSettingsContentLayout> DeclareNested(CSettingsContentLayoutCache &Cache)
		{
			auto &vRows = Cache.ScratchDeclarations();
			{
				CSettingsContentLayoutScope Scope(vRows, &Cache.Animations());
				NestedContent();
			}
			return Cache.Resolve(vRows, 200, 0, [](const char *, float, float) { return 36.0f; }, [](const auto &, float) { return 40.0f; });
		}

		std::shared_ptr<const CSettingsContentLayout> DeclareExclusive(CSettingsContentLayoutCache &Cache)
		{
			auto &vRows = Cache.ScratchDeclarations();
			{
				CSettingsContentLayoutScope Scope(vRows, &Cache.Animations());
				ExclusiveContent();
			}
			return Cache.Resolve(vRows, 200, 0, [](const char *, float, float) { return 36.0f; }, [](const auto &, float) { return 40.0f; });
		}

		void Replay(const CSettingsContentLayout &Layout, ESettingsContentPass Pass)
		{
			CSettingsContentLayoutScope Scope(Layout, Pass);
			Content();
		}
	};
}

TEST_F(QmSettingsDependentRows, GroupOwnsOneGapOnEachSideWithOrWithoutCallerSpacing)
{
	for(const bool CallerSpacing : {false, true})
	{
		constexpr float Gap = 6.5f;
		std::vector<SSettingsContentRowDeclaration> vRows;
		{
			CSettingsContentLayoutScope Scope(vRows);
			CUIRect Area{0, 0, 200, 300}, Row;
			CSettingsContentLayoutFlow Flow(Area);
			Flow.Control("parent", 20, Row);
			if(CallerSpacing)
				Flow.Space(Gap);
			if(const auto Children = SettingsDependentRows::Reveal("children", &m_Ui, Flow, true, 0.016f, 0, 1.0f, UINT64_MAX, -1.0f, Gap))
				Flow.Control("child", 24, Row, CallerSpacing ? Gap : 0.0f);
			Flow.Control("next", 20, Row);
		}
		const auto pLayout = m_Cache.Resolve(vRows, 200, 0, {});
		ASSERT_NE(pLayout->Find("child"), nullptr);
		EXPECT_FLOAT_EQ(pLayout->Find("child")->m_Rect.y, 20 + Gap);
		EXPECT_FLOAT_EQ(pLayout->Find("next")->m_Rect.y, 44 + 2 * Gap);
	}
}

TEST_F(QmSettingsDependentRows, InitiallyEnabledStartsFullyOpenInEachView)
{
	auto pPage = Declare(m_Cache);
	m_Enabled = true;
	Replay(*pPage, ESettingsContentPass::INPUT);
	pPage = Declare(m_Cache);
	CSettingsContentLayoutCache Search;
	auto pSearch = Declare(Search);
	EXPECT_FLOAT_EQ(pSearch->Height(), 140.0f + 2 * ui_token::settings::ROW_GAP);
	EXPECT_LT(pPage->Height(), pSearch->Height());
	EXPECT_EQ(Declare(m_Cache), pPage);
}

TEST_F(QmSettingsDependentRows, DrawUsesNaturalRowsInsideThePublishedParentClip)
{
	auto pLayout = Declare(m_Cache);
	m_Enabled = true;
	Replay(*pLayout, ESettingsContentPass::INPUT);
	pLayout = Declare(m_Cache);
	ASSERT_NE(pLayout->FindReveal("children"), nullptr);
	const float Progress = pLayout->FindReveal("children")->m_Progress;
	ASSERT_GT(Progress, 0.0f);
	ASSERT_LT(Progress, 1.0f);
	const float Gap = ui_token::settings::ROW_GAP;
	EXPECT_NEAR(pLayout->Find("below")->m_Rect.y, 20.0f + (100.0f + Gap) * Progress + Gap, 0.001f);
	const CUIRect ParentClip{52, 61, 120, 80};
	m_Ui.ClipEnable(&ParentClip);
	Replay(*pLayout, ESettingsContentPass::DRAW);
	EXPECT_FLOAT_EQ(m_Alpha, Progress);
	EXPECT_FLOAT_EQ(m_Child.y, 60 + Gap);
	EXPECT_FLOAT_EQ(m_Child.h, 24);
	// 从属行左缩进按正文推导：2 个 CJK / 约 4 个拉丁字母，不是固定 spacing 档。
	const float ExpectedIndent = ui_token::settings::SubRowIndent(ui_token::control::BodySizeFromScale(1.0f));
	EXPECT_FLOAT_EQ(m_Child.x, 40.0f + ExpectedIndent);
	EXPECT_FLOAT_EQ(m_Child.w, 200.0f - ExpectedIndent);
	EXPECT_FLOAT_EQ(m_Text.x, 40.0f + ExpectedIndent);
	EXPECT_FLOAT_EQ(m_Text.y, 84 + Gap);
	EXPECT_FLOAT_EQ(m_Text.h, 36);
	EXPECT_FLOAT_EQ(pLayout->Find("editor")->m_Rect.h, 40);
	EXPECT_FLOAT_EQ(m_Clip.x, std::max(ParentClip.x, 40.0f + ExpectedIndent));
	EXPECT_FLOAT_EQ(m_Clip.y, ParentClip.y);
	EXPECT_NEAR(m_Clip.y + m_Clip.h, 40 + pLayout->Find("below")->m_Rect.y - Gap, 0.001f);
	EXPECT_FLOAT_EQ(m_Ui.ClipArea()->h, ParentClip.h);
	m_Ui.ClipDisable();
	EXPECT_FLOAT_EQ(m_Ui.ControlAlphaScale(), 1.0f);
	EXPECT_EQ(Declare(m_Cache), pLayout);
}

TEST_F(QmSettingsDependentRows, ClosingChildRejectsPressAndReleaseInsideItsVisiblePart)
{
	m_Enabled = true;
	auto pLayout = Declare(m_Cache);
	const auto Frame = [&](bool Pressed) {
		m_Input.m_HeldKey = Pressed ? KEY_MOUSE_1 : 0;
		const vec2 Pixels = vec2(80, 65 + ui_token::settings::ROW_GAP) * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
		const auto Delta = Pixels - m_Ui.UpdatedMousePos();
		m_Ui.OnCursorMove(Delta.x, Delta.y);
		m_Client.AdvanceFrame();
		m_Ui.Update();
		Replay(*pLayout, ESettingsContentPass::INPUT);
		pLayout = Declare(m_Cache);
	};
	Frame(false);
	Frame(true);
	ASSERT_EQ(m_Ui.ActiveItem(), &m_Button);
	m_Enabled = false;
	Frame(false);
	EXPECT_EQ(m_Clicks, 0);
	Frame(true);
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	Frame(false);
	EXPECT_EQ(m_Clicks, 0);
	EXPECT_GT(pLayout->Height(), 40);
	EXPECT_FALSE(m_Ui.PointerInputSuppressed());
}

TEST_F(QmSettingsDependentRows, NestedRowsAddAtMostTwoIndentLevels)
{
	m_Motion = 0;
	m_Enabled = true;
	const auto pLayout = DeclareNested(m_Cache);

	const auto *pMode = pLayout->Find("mode");
	const auto *pParam = pLayout->Find("param");
	const auto *pDetail = pLayout->Find("detail");
	const auto *pModeSibling = pLayout->Find("mode-sibling");
	const auto *pParentSibling = pLayout->Find("parent-sibling");
	ASSERT_NE(pMode, nullptr);
	ASSERT_NE(pParam, nullptr);
	ASSERT_NE(pDetail, nullptr);
	ASSERT_NE(pModeSibling, nullptr);
	ASSERT_NE(pParentSibling, nullptr);
	const float ExpectedIndent = ui_token::settings::SubRowIndent(ui_token::control::BodySizeFromScale(1.0f));
	// 布局里的 m_Rect 相对内容原点，只校验缩进本身；绝对坐标由 Replay 的 Row 提供。
	EXPECT_FLOAT_EQ(pMode->m_Rect.x, ExpectedIndent);
	EXPECT_FLOAT_EQ(pParam->m_Rect.x, 2.0f * ExpectedIndent);
	EXPECT_FLOAT_EQ(pParam->m_Rect.w, pMode->m_Rect.w - ExpectedIndent);
	EXPECT_FLOAT_EQ(pDetail->m_Rect.x, pParam->m_Rect.x);
	EXPECT_FLOAT_EQ(pDetail->m_Rect.w, pParam->m_Rect.w);
	EXPECT_FLOAT_EQ(pModeSibling->m_Rect.x, pMode->m_Rect.x);
	EXPECT_FLOAT_EQ(pParentSibling->m_Rect.x, 0.0f);
	const float Step = 24 + ui_token::settings::ROW_GAP;
	EXPECT_FLOAT_EQ(pParam->m_Rect.y, pMode->m_Rect.y + Step);
	EXPECT_FLOAT_EQ(pDetail->m_Rect.y, pParam->m_Rect.y + Step);
	EXPECT_FLOAT_EQ(pModeSibling->m_Rect.y, pDetail->m_Rect.y + Step);
	EXPECT_FLOAT_EQ(pParentSibling->m_Rect.y, pModeSibling->m_Rect.y + Step);
}

// 设置卡里的模式参数走互斥分支；分支自身缩进为 0，仍与模式行同层。
TEST_F(QmSettingsDependentRows, ExclusiveModeParametersKeepTheSingleParentIndent)
{
	m_Motion = 0;
	m_Enabled = true;
	const auto pLayout = DeclareExclusive(m_Cache);

	const auto *pMode = pLayout->Find("mode");
	const auto *pParam = pLayout->Find("param");
	const auto *pOther = pLayout->Find("other-param");
	ASSERT_NE(pMode, nullptr);
	ASSERT_NE(pParam, nullptr);
	EXPECT_EQ(pOther, nullptr);
	EXPECT_FLOAT_EQ(pParam->m_Rect.x, pMode->m_Rect.x);
	EXPECT_FLOAT_EQ(pParam->m_Rect.w, pMode->m_Rect.w);
}

TEST_F(QmSettingsDependentRows, NestedDependentRowCollapsesWithMasterAndStaysUnderTrigger)
{
	CSettingsContentLayoutCache Cache;
	bool Master = false;
	bool CustomColor = true;
	const auto RunContent = [&]() {
		CUIRect Area{40, 40, 240, 300}, Row;
		CSettingsContentLayoutFlow Flow(Area);
		Flow.Control("master", 20, Row);
		if(const auto Options = SettingsDependentRows::Reveal("options", &m_Ui, Flow, Master, 0.016f, 0, 1.0f))
		{
			Flow.Control("preview", 90, Row, 6);
			Flow.Control("mode", 20, Row, 6);
			if(const auto Custom = SettingsDependentRows::Reveal("custom-color", &m_Ui, Flow, CustomColor, 0.016f, 0, 1.0f))
				Flow.Control("color-picker", 24, Row, 6);
			Flow.Control("strength", 20, Row, 6);
			Flow.Control("size", 20, Row, 6);
		}
	};
	const auto DeclareNested = [&]() {
		auto &vRows = Cache.ScratchDeclarations();
		{
			CSettingsContentLayoutScope Scope(vRows, &Cache.Animations());
			RunContent();
		}
		return Cache.Resolve(vRows, 240, 0, {});
	};
	const auto StepInputAndDeclare = [&](const std::shared_ptr<const CSettingsContentLayout> &pPrev) {
		{
			CSettingsContentLayoutScope Scope(*pPrev, ESettingsContentPass::INPUT);
			RunContent();
		}
		return DeclareNested();
	};

	auto pLayout = DeclareNested();
	EXPECT_FLOAT_EQ(pLayout->Height(), 20.0f);
	EXPECT_EQ(pLayout->Find("preview"), nullptr);
	EXPECT_EQ(pLayout->Find("mode"), nullptr);
	EXPECT_EQ(pLayout->Find("color-picker"), nullptr);

	Master = true;
	CustomColor = false;
	pLayout = StepInputAndDeclare(pLayout);
	ASSERT_NE(pLayout->Find("preview"), nullptr);
	ASSERT_NE(pLayout->Find("mode"), nullptr);
	ASSERT_NE(pLayout->Find("strength"), nullptr);
	EXPECT_EQ(pLayout->Find("color-picker"), nullptr);

	CustomColor = true;
	pLayout = StepInputAndDeclare(pLayout);
	const auto *pMode = pLayout->Find("mode");
	const auto *pColor = pLayout->Find("color-picker");
	const auto *pStrength = pLayout->Find("strength");
	ASSERT_NE(pMode, nullptr);
	ASSERT_NE(pColor, nullptr);
	ASSERT_NE(pStrength, nullptr);
	EXPECT_GT(pColor->m_Rect.y, pMode->m_Rect.y);
	EXPECT_LT(pColor->m_Rect.y, pStrength->m_Rect.y);
	EXPECT_GT(pColor->m_Rect.x, pMode->m_Rect.x);

	Master = false;
	pLayout = StepInputAndDeclare(pLayout);
	EXPECT_FLOAT_EQ(pLayout->Height(), 20.0f);
	EXPECT_EQ(pLayout->Find("preview"), nullptr);
	EXPECT_EQ(pLayout->Find("color-picker"), nullptr);
}
