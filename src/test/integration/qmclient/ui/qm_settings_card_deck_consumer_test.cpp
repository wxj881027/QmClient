// 执行真实 Deck、卡片壳、模型和 CUi；设备由 fixture 提供，完整菜单入口由 fail-loud 边界阻断。
#include <engine/keys.h>

#include <game/client/QmUi/SettingsCardDeck.h>
#include <game/client/QmUi/SettingsCardInfo.h>
#include <game/client/QmUi/SettingsMenuPrewarmScope.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/cards/QmCardCatalogTeeSkinListState.h>
#include <game/client/QmUi/cards/QmProfilesLayout.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>

#include <test/support/prediction_allocation_failure.h>
#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_input.h>

#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace
{
	constexpr const char *CARD_A = "deck:appearance-name-plate-hook-strength";
	constexpr const char *CARD_B = "deck:appearance-name-plate-key-presses";
	constexpr const char *TAB = "deck-consumer-test";

	struct SConsumerFailure
	{
		std::optional<CPredictionAllocationFailure> m_Active;
		bool m_Triggered = false;
		size_t m_Attempts = 0;

		void Start(size_t BeforeFailure)
		{
			m_Triggered = false;
			m_Attempts = 0;
			m_Active.emplace(BeforeFailure);
		}
		void Stop() noexcept
		{
			if(!m_Active)
				return;
			m_Triggered = m_Active->Triggered();
			m_Attempts = m_Active->Attempts();
			m_Active.reset();
		}
	};

	struct SCardOwner
	{
		std::string m_Id;
		float m_Height;
		uint64_t m_MeasureRevision = 1;
		int m_Measures = 0;
		int m_Draws = 0;
		int m_HeaderInputs = 0;

		SCardOwner(const char *pId, float Height) :
			m_Id(pId), m_Height(Height) {}
	};

	void AddCard(std::vector<SSettingsCardDefinition> &vCards, const std::shared_ptr<SCardOwner> &pOwner, bool ReadOnly = false, SConsumerFailure *pFailure = nullptr)
	{
		SSettingsCardDefinition Card;
		Card.m_Spec = {pOwner->m_Id.c_str(), "Card", nullptr};
		Card.m_MeasureRevision = pOwner->m_MeasureRevision;
		Card.m_IsCollapsed = [] { return false; };
		Card.m_IsVisible = [pOwner, pFailure] {
			// 绑定准备已经结束，后面的真实测量/绘制不属于本次拒收窗口。
			if(pFailure != nullptr)
				pFailure->Stop();
			return pOwner != nullptr;
		};
		Card.m_Measure = [pOwner](float) { ++pOwner->m_Measures; return pOwner->m_Height; };
		Card.m_Render = [pOwner](CUIRect) { ++pOwner->m_Draws; };
		Card.m_PreLayoutHeaderInput = [pOwner, ReadOnly](const SSettingsCardFrame &, bool) {
			if(!ReadOnly)
				++pOwner->m_HeaderInputs;
			return false;
		};
		vCards.push_back(std::move(Card));
	}

	class QmSettingsCardDeckConsumer : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		qm_card_order::CModel m_Model;
		SSettingsPageLayoutFrame m_Layout;
		SSettingsCardDeckFrameDiagnostics m_Diagnostics;
		SCardMotionSpec m_Motion;
		SSettingsCardDeckVisualOptions m_VisualOptions;

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }
		void SetUp() override
		{
			CRealUiFixture::SetUp();
			ASSERT_FALSE(HasFatalFailure());
			m_Model.SetEntries({{CARD_A, TAB, 1, 0}, {CARD_B, TAB, 2, 0}});
			m_Layout = ResolveSettingsPageLayout({20, 20, 800, 560}, false, 1.0f);
		}
		void Frame(vec2 Position = {900, 600}, bool Pressed = false, int Button = KEY_MOUSE_1)
		{
			const vec2 Pixels = Position * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
			m_Input.m_HeldKey = Pressed ? Button : 0;
			m_Client.AdvanceFrame();
			m_Ui.Update();
		}
		template<typename FBuild>
		SSettingsCardDeckResult Draw(CSettingsCardDeck &Deck, uint64_t Revision, FBuild &&Build, CScrollRegion *pScrollRegion = nullptr)
		{
			m_Diagnostics = {};
			IUiContext Ctx;
			Ctx.m_pUi = &m_Ui;
			Ctx.m_pTextRender = m_Ui.TextRender();
			Ctx.m_ScopeHash = MakeUiScopeHash("deck-consumer-test");
			SSettingsCardDeckInput Input;
			Input.m_MouseX = m_Ui.MouseX();
			Input.m_MouseY = m_Ui.MouseY();
			Input.m_MousePressed = m_Ui.MouseButtonClicked(0);
			Input.m_MouseDown = m_Ui.MouseButton(0);
			Input.m_MouseReleased = !Input.m_MouseDown && m_Ui.LastMouseButton(0);
			Input.m_AllowHeaderDrag = pScrollRegion != nullptr;
			Input.m_pDiagnostics = &m_Diagnostics;
			return Deck.RenderCached(Ctx, m_Layout, TAB, Revision, std::forward<FBuild>(Build), m_Model, pScrollRegion, Input, m_Motion, m_VisualOptions, 1);
		}
		SSettingsCardDeckResult DrawDirect(CSettingsCardDeck &Deck, const std::vector<SSettingsCardDefinition> &vCards)
		{
			m_Diagnostics = {};
			IUiContext Ctx;
			Ctx.m_pUi = &m_Ui;
			Ctx.m_pTextRender = m_Ui.TextRender();
			Ctx.m_ScopeHash = MakeUiScopeHash("deck-consumer-test");
			SSettingsCardDeckInput Input;
			Input.m_MouseX = m_Ui.MouseX();
			Input.m_MouseY = m_Ui.MouseY();
			Input.m_MousePressed = m_Ui.MouseButtonClicked(0);
			Input.m_MouseDown = m_Ui.MouseButton(0);
			Input.m_MouseReleased = !Input.m_MouseDown && m_Ui.LastMouseButton(0);
			Input.m_AllowHeaderDrag = false;
			Input.m_pDiagnostics = &m_Diagnostics;
			return Deck.Render(Ctx, m_Layout, TAB, vCards, m_Model, nullptr, Input, m_Motion, m_VisualOptions);
		}
		template<typename FDraw>
		void PressWidthButton(FDraw &&DrawCards)
		{
			Frame();
			DrawCards();
			ASSERT_EQ(m_Diagnostics.m_GeometryCount, 1u);
			const auto &Geometry = m_Diagnostics.m_aGeometry[0];
			const SSettingsCardSpec Spec{CARD_A, "Card", nullptr};
			const auto Shell = ResolveSettingsCardHeaderActions(BuildSettingsCardFrame({Geometry.m_Rect.x, Geometry.m_Rect.y, Geometry.m_Rect.w, 0}, Spec, 40, 1), 0, HasSettingsCardInfo(Spec));
			const CUIRect Button = SettingsCardWidthButtonRect(Shell);
			ASSERT_GT(Button.w, 0.0f);
			const vec2 Pointer{Button.x + Button.w * 0.5f, Button.y + Button.h * 0.5f};
			Frame(Pointer);
			DrawCards();
			Frame(Pointer, true);
			DrawCards();
		}
		void ExpectGeometry(const char *pFirst, float FirstHeight, const char *pSecond = nullptr, float SecondHeight = 0.0f)
		{
			ASSERT_EQ(m_Diagnostics.m_GeometryCount, pSecond != nullptr ? 2u : 1u);
			EXPECT_STREQ(m_Diagnostics.m_aGeometry[0].m_pStableId, pFirst);
			EXPECT_FLOAT_EQ(m_Diagnostics.m_aGeometry[0].m_TargetContentHeight, FirstHeight);
			if(pSecond != nullptr)
			{
				EXPECT_STREQ(m_Diagnostics.m_aGeometry[1].m_pStableId, pSecond);
				EXPECT_FLOAT_EQ(m_Diagnostics.m_aGeometry[1].m_TargetContentHeight, SecondHeight);
			}
		}
	};

	class QmProfileGalleryInput : public QmSettingsCardDeckConsumer
	{
	protected:
		CListBox m_List;
		qm_profiles_layout::SProfileItemIds m_aIds[2];
		int m_Selected = 0;
		bool m_ActiveDummy = false;
		std::vector<int> m_vApplied;

		void SetUp() override
		{
			QmSettingsCardDeckConsumer::SetUp();
			ASSERT_FALSE(HasFatalFailure());
			CUIElementBase::Init(&m_Ui);
			m_List.DoAutoSpacing(0.0f);
		}

		void GalleryFrame(vec2 Pos, int Button = 0)
		{
			Frame(Pos, Button != 0, Button);
			const CUIRect View{20, 20, 200, 40};
			m_List.SetActive(true);
			m_List.DoStart(40, 2, 2, 1, m_Selected, &View, false);
			int RightDoubleClick = -1;
			for(int i = 0; i < 2; ++i)
			{
				const auto Item = m_List.DoNextItem(&m_aIds[i].m_Row, m_Selected == i, -1.0f, vec2(0.0f, 0.0f), 20.0f);
				if(m_aIds[i].RightDoubleClicked(m_Ui, Item, 20.0f))
					RightDoubleClick = i;
			}
			const auto Action = qm_profiles_layout::FinishProfileGallery(m_List, RightDoubleClick, m_ActiveDummy, m_Ui.DirectTouchInput());
			m_Selected = Action.m_Selected;
			if(Action.m_ApplyTo >= 0)
				m_vApplied.push_back(Action.m_ApplyTo);
		}

		void Click(float X, int Button)
		{
			const vec2 Pos(X, 40);
			GalleryFrame(Pos);
			GalleryFrame(Pos, Button);
			GalleryFrame(Pos);
		}
	};
}

TEST_F(QmProfileGalleryInput, LeftDoubleClickAppliesToMainWhilePlayingDummy)
{
	m_ActiveDummy = true;
	Click(150, KEY_MOUSE_1);
	EXPECT_EQ(m_Selected, 1);
	EXPECT_TRUE(m_vApplied.empty());
	Click(150, KEY_MOUSE_1);
	EXPECT_EQ(m_vApplied, std::vector<int>{0});
}

TEST_F(QmProfileGalleryInput, RightDoubleClickAppliesTheClickedIdentityToDummy)
{
	Click(150, KEY_MOUSE_2);
	EXPECT_EQ(m_Selected, 0);
	EXPECT_TRUE(m_vApplied.empty());
	Click(150, KEY_MOUSE_2);
	EXPECT_EQ(m_Selected, 1);
	EXPECT_EQ(m_vApplied, std::vector<int>{1});
}

TEST_F(QmProfileGalleryInput, MixedButtonsDoNotApply)
{
	Click(150, KEY_MOUSE_1);
	Click(150, KEY_MOUSE_2);
	EXPECT_TRUE(m_vApplied.empty());
}

TEST_F(QmProfileGalleryInput, DifferentCardsAndDeleteAreaDoNotApply)
{
	Click(150, KEY_MOUSE_2);
	Click(50, KEY_MOUSE_2);
	Click(110, KEY_MOUSE_2);
	Click(110, KEY_MOUSE_2);
	Click(110, KEY_MOUSE_1);
	Click(110, KEY_MOUSE_1);
	EXPECT_TRUE(m_vApplied.empty());
}

TEST_F(QmProfileGalleryInput, EnterKeepsApplyingToTheControlledTee)
{
	m_ActiveDummy = true;
	IInput::CEvent Enter{};
	Enter.m_Key = KEY_RETURN;
	Enter.m_Flags = IInput::FLAG_PRESS;
	ASSERT_TRUE(m_Ui.OnInput(Enter));
	GalleryFrame({50, 40});
	EXPECT_EQ(m_vApplied, std::vector<int>{1});
}

TEST_F(QmSettingsCardDeckConsumer, CachedSkinListAcceptsClicksAfterMenuSlidesBackIntoView)
{
	CUIElementBase::Init(&m_Ui);
	CSettingsCardDeck Deck;
	CScrollRegion ScrollRegion;
	const auto pCard = std::make_shared<SCardOwner>(CARD_A, 80);
	CSettingsTeeSkinListState Skins;
	CListBox List;
	const char *apNames[] = {"default", "bluekitty", "cammo"};
	CUIRect aRows[3]{};
	int Selected = 0;
	int Builds = 0;
	uint64_t Revision = 1;
	const auto Build = [&](std::vector<SSettingsCardDefinition> &vCards) {
		++Builds;
		AddCard(vCards, pCard);
		vCards.back().m_RenderWhenClipped = true;
		vCards.back().m_Render = [&](CUIRect Content) {
			if(!SettingsTeeSkinListShouldRender(m_Ui, Content))
				return;
			List.SetActive(true);
			List.DoStart(48, 3, 3, 2, 0, &Content, false);
			for(int Slot = 0; Slot < 3; ++Slot)
			{
				const int Index = SettingsTeeSkinSwapFirst(Slot, Selected);
				auto &Ids = Skins.Resolve(apNames[Index], std::nullopt);
				aRows[Index] = List.DoNextItem(&Ids.m_ListItem, Slot == 0).m_Rect;
			}
			Selected = SettingsTeeSkinSwapFirst(List.DoEnd(), Selected);
		};
	};
	const auto DrawFrame = [&](vec2 Pointer, bool Pressed) {
		Frame(Pointer, Pressed);
		const CUIRect Screen = *m_Ui.Screen();
		m_Ui.ClipEnable(&Screen);
		Draw(Deck, Revision, Build, &ScrollRegion);
		m_Ui.ClipDisable();
	};
	const auto ClickSkin = [&](int Index) {
		const vec2 Pointer = aRows[Index].Center();
		DrawFrame(Pointer, false);
		DrawFrame(Pointer, true);
		DrawFrame(Pointer, false);
	};

	DrawFrame({0, 0}, false);
	ClickSkin(1);
	ASSERT_EQ(Selected, 1);

	// 重开菜单时首次构造卡片的位置在屏幕上方，滑入后宽高和定义版本都不变。
	const auto OpenLayout = m_Layout;
	Deck.BeginDisplayCycle(++Revision, true);
	aRows[2] = {};
	m_Layout = ResolveSettingsPageLayout({20, -600, 800, 560}, false, 1.0f);
	DrawFrame({0, 0}, false);
	EXPECT_EQ(aRows[2].h, 0.0f);
	m_Layout = OpenLayout;
	DrawFrame({0, 0}, false);
	ASSERT_GT(aRows[2].h, 0.0f);
	ClickSkin(2);
	EXPECT_EQ(Selected, 2);
	EXPECT_EQ(Builds, 2);
}

TEST_F(QmSettingsCardDeckConsumer, EveryConsumerAllocationRejectionKeepsTheOldOwnerAndRetriesTheSameKey)
{
	CSettingsCardDeck Trace;
	SConsumerFailure TraceFailure;
	const auto pTraceA = std::make_shared<SCardOwner>(CARD_A, 80);
	const auto pTraceB = std::make_shared<SCardOwner>(CARD_B, 30);
	Frame();
	Draw(Trace, 1, [&](auto &vCards) { AddCard(vCards, pTraceA); });
	Draw(Trace, 2, [&](auto &vCards) {
		AddCard(vCards, pTraceA, false, &TraceFailure);
		AddCard(vCards, pTraceB, false, &TraceFailure);
		TraceFailure.Start(std::numeric_limits<size_t>::max());
	});
	TraceFailure.Stop();
	ASSERT_FALSE(TraceFailure.m_Triggered);
	ASSERT_GT(TraceFailure.m_Attempts, 0u);
	ASSERT_LE(TraceFailure.m_Attempts, 4096u);
	for(size_t Allocation = 0; Allocation < TraceFailure.m_Attempts; ++Allocation)
	{
		SCOPED_TRACE(Allocation);
		CSettingsCardDeck Deck;
		SConsumerFailure Failure;
		auto pOld = std::make_shared<SCardOwner>(CARD_A, 20);
		const std::weak_ptr<SCardOwner> OldOwner = pOld;
		Draw(Deck, 1, [&](auto &vCards) { AddCard(vCards, pOld); });
		pOld.reset();
		const auto pNewA = std::make_shared<SCardOwner>(CARD_A, 80);
		const auto pNewB = std::make_shared<SCardOwner>(CARD_B, 30);
		int Builds = 0;
		const auto Build = [&](auto &vCards) {
			++Builds;
			AddCard(vCards, pNewA, false, &Failure);
			AddCard(vCards, pNewB, false, &Failure);
		};
		bool Threw = false;
		try
		{
			Draw(Deck, 2, [&](auto &vCards) { Build(vCards); Failure.Start(Allocation); });
		}
		catch(const std::bad_alloc &)
		{
			Threw = true;
		}
		Failure.Stop();
		ASSERT_FALSE(Threw);
		ASSERT_TRUE(Failure.m_Triggered);
		EXPECT_FALSE(OldOwner.expired());
		EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
		EXPECT_EQ(pNewA->m_Measures, 0);
		EXPECT_EQ(pNewB->m_Measures, 0);
		Draw(Deck, 2, Build);
		EXPECT_EQ(Builds, 2);
		EXPECT_TRUE(OldOwner.expired());
		EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 1u);
		EXPECT_EQ(pNewA->m_Measures, 1);
		EXPECT_EQ(pNewB->m_Measures, 1);
		ExpectGeometry(CARD_A, 80, CARD_B, 30);
	}
}

TEST_F(QmSettingsCardDeckConsumer, DeferredReleaseCancelsDragBeforeTheNextClick)
{
	CSettingsCardDeck Deck;
	CScrollRegion ScrollRegion;
	m_Model.SetEntries({{CARD_A, TAB, 1, 0}, {CARD_B, TAB, 1, 1}});
	m_Model.ClearDirty();
	const uint64_t LayoutRevision = m_Model.LayoutRevision();
	const auto pFirst = std::make_shared<SCardOwner>(CARD_A, 40);
	const auto pSecond = std::make_shared<SCardOwner>(CARD_B, 40);
	const auto Build = [&](auto &vCards) {
		AddCard(vCards, pFirst);
		AddCard(vCards, pSecond);
	};

	Frame();
	Draw(Deck, 1, Build, &ScrollRegion);
	ASSERT_EQ(m_Diagnostics.m_GeometryCount, 2u);
	const CUIRect First = m_Diagnostics.m_aGeometry[0].m_Rect;
	const CUIRect Second = m_Diagnostics.m_aGeometry[1].m_Rect;
	const CUIRect Header = BuildSettingsCardFrame(First, {CARD_A, "Card", nullptr}, pFirst->m_Height, 1.0f).m_HeaderRect;
	const CUIRect Content = BuildSettingsCardFrame(Second, {CARD_B, "Card", nullptr}, pSecond->m_Height, 1.0f).m_ContentRect;
	const vec2 Press{Header.x + 12.0f, Header.y + Header.h * 0.5f};
	const vec2 Click{Content.x + 12.0f, Content.y + Content.h * 0.75f};
	ASSERT_TRUE(ScrollRegion.ClipRect()->Inside(Press));
	ASSERT_TRUE(ScrollRegion.ClipRect()->Inside(Click));
	ASSERT_GT(Click.y, Second.y + Second.h * 0.5f);

	Frame(Press, true);
	Draw(Deck, 1, Build, &ScrollRegion);
	Frame(Click, true);
	Draw(Deck, 1, Build, &ScrollRegion);
	ASSERT_EQ(m_Diagnostics.m_GeometryCount, 2u);
	ASSERT_STREQ(m_Diagnostics.m_aGeometry[0].m_pStableId, CARD_B);

	Frame(Click);
	const auto Reject = [](auto &) { throw std::bad_alloc(); };
	EXPECT_FALSE(Draw(Deck, 2, Reject, &ScrollRegion).m_OrderChanged);
	EXPECT_EQ(m_Diagnostics.m_GeometryCount, 0u);

	Frame(Click, true);
	Draw(Deck, 2, Build, &ScrollRegion);
	Frame(Click);
	EXPECT_FALSE(Draw(Deck, 2, Build, &ScrollRegion).m_OrderChanged);
	EXPECT_EQ(m_Model.LayoutRevision(), LayoutRevision);
	EXPECT_FALSE(m_Model.IsDirty());
	ExpectGeometry(CARD_A, 40, CARD_B, 40);
}

TEST_F(QmSettingsCardDeckConsumer, UnchangedKeyAndDisplayReentryReuseMeasurements)
{
	CSettingsCardDeck Deck;
	const auto pOwner = std::make_shared<SCardOwner>(CARD_A, 40);
	int Builds = 0;
	const auto Build = [&](auto &vCards) { ++Builds; AddCard(vCards, pOwner); };
	Frame();
	Draw(Deck, 1, Build);
	ASSERT_EQ(pOwner->m_Measures, 1);
	Frame();
	Draw(Deck, 1, Build);
	EXPECT_EQ(Builds, 1);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
	EXPECT_EQ(m_Diagnostics.m_MeasureCount, 0u);
	Deck.BeginDisplayCycle(2, false);
	Frame();
	Draw(Deck, 1, Build);
	EXPECT_EQ(Builds, 1);
	EXPECT_EQ(pOwner->m_Measures, 1);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
	ExpectGeometry(CARD_A, 40);
}

TEST_F(QmSettingsCardDeckConsumer, VisibleCardsDrawWithoutCopyingTheirCapturedOwners)
{
	CSettingsCardDeck Deck;
	const auto pFirst = std::make_shared<SCardOwner>(CARD_A, 40);
	const auto pSecond = std::make_shared<SCardOwner>(CARD_B, 24);
	const auto pRenderOwner = std::make_shared<int>(0);
	const auto pMeasuredOwner = std::make_shared<int>(0);
	const auto pLayoutOwner = std::make_shared<int>(0);
	long RenderOwners = 0;
	long MeasuredOwners = 0;
	long LayoutOwners = 0;
	const auto Build = [&](auto &vCards) {
		AddCard(vCards, pFirst);
		vCards.back().m_Render = [pRenderOwner, &RenderOwners](CUIRect) {
			++*pRenderOwner;
			RenderOwners = pRenderOwner.use_count();
		};
		AddCard(vCards, pSecond);
		vCards.back().m_RenderMeasured = [pMeasuredOwner, &MeasuredOwners](CUIRect &Content) {
			++*pMeasuredOwner;
			MeasuredOwners = pMeasuredOwner.use_count();
			Content.y += 24;
		};
		vCards.back().m_ResolveContentLayout = [](CSettingsContentLayoutCache &Cache, float Width) {
			return Cache.Resolve({{"control", {}, 24}}, Width, 0, {});
		};
		vCards.back().m_ContentLayoutDraw = [pLayoutOwner, &LayoutOwners](const CSettingsContentLayout &, CUIRect) {
			++*pLayoutOwner;
			LayoutOwners = pLayoutOwner.use_count();
		};
	};
	for(int FrameIndex = 1; FrameIndex <= 2; ++FrameIndex)
	{
		Frame();
		Draw(Deck, 1, Build);
		EXPECT_EQ(*pRenderOwner, FrameIndex);
		EXPECT_EQ(RenderOwners, pRenderOwner.use_count());
		EXPECT_EQ(*pLayoutOwner, FrameIndex);
		EXPECT_EQ(LayoutOwners, pLayoutOwner.use_count());
		EXPECT_EQ(*pMeasuredOwner, 0);
	}
	Frame();
	Draw(Deck, 2, [&](auto &vCards) {
		Build(vCards);
		vCards.back().m_ResolveContentLayout = {};
		vCards.back().m_ContentLayoutDraw = {};
	});
	EXPECT_EQ(*pMeasuredOwner, 1);
	EXPECT_EQ(MeasuredOwners, pMeasuredOwner.use_count());
	EXPECT_EQ(*pLayoutOwner, 2);
}

TEST_F(QmSettingsCardDeckConsumer, SameAddressModelReplacementCanDeferAndRebindTheNewIndices)
{
	CSettingsCardDeck Deck;
	const auto pA = std::make_shared<SCardOwner>(CARD_A, 80);
	const auto pB = std::make_shared<SCardOwner>(CARD_B, 30);
	int Builds = 0;
	const auto Build = [&](auto &vCards) { ++Builds; AddCard(vCards, pA); AddCard(vCards, pB); };
	Frame();
	Draw(Deck, 1, Build);
	ExpectGeometry(CARD_A, 80, CARD_B, 30);
	const auto *pModel = &m_Model;
	qm_card_order::CModel Candidate;
	Candidate.SetEntries({{CARD_B, TAB, 1, 0}, {CARD_A, TAB, 2, 0}});
	m_Model.SwapContent(Candidate);
	SConsumerFailure Failure;
	bool Threw = false;
	Failure.Start(0);
	try
	{
		Draw(Deck, 1, Build);
	}
	catch(const std::bad_alloc &)
	{
		Threw = true;
	}
	Failure.Stop();
	EXPECT_FALSE(Threw);
	EXPECT_TRUE(Failure.m_Triggered);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
	Frame();
	Draw(Deck, 1, Build);
	EXPECT_EQ(&m_Model, pModel);
	EXPECT_EQ(Builds, 1);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 1u);
	ExpectGeometry(CARD_B, 30, CARD_A, 80);
}

TEST_F(QmSettingsCardDeckConsumer, DefinitionRetirementKeepsOwnedIdsAndUnchangedNeighbourMeasurements)
{
	CSettingsCardDeck Deck;
	auto pOldA = std::make_shared<SCardOwner>(CARD_A, 20);
	auto pOldB = std::make_shared<SCardOwner>(CARD_B, 30);
	const std::weak_ptr<SCardOwner> OldA = pOldA, OldB = pOldB;
	Frame();
	Draw(Deck, 1, [&](auto &vCards) { AddCard(vCards, pOldA); AddCard(vCards, pOldB); });
	pOldA.reset();
	pOldB.reset();
	const auto pA = std::make_shared<SCardOwner>(CARD_A, 80);
	const auto pB = std::make_shared<SCardOwner>(CARD_B, 30);
	pA->m_MeasureRevision = 2;
	const auto Build = [&](auto &vCards) { AddCard(vCards, pA); AddCard(vCards, pB); };
	Frame();
	Draw(Deck, 2, Build);
	EXPECT_TRUE(OldA.expired());
	EXPECT_TRUE(OldB.expired());
	EXPECT_EQ(pA->m_Measures, 1);
	EXPECT_EQ(pB->m_Measures, 0);
	EXPECT_EQ(m_Diagnostics.m_MeasureCount, 1u);
	ExpectGeometry(CARD_A, 80, CARD_B, 30);
	Frame();
	Draw(Deck, 2, Build);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
	EXPECT_EQ(m_Diagnostics.m_MeasureCount, 0u);
	ExpectGeometry(CARD_A, 80, CARD_B, 30);
}

TEST_F(QmSettingsCardDeckConsumer, BackgroundAndMeasurementPassesRebindBeforeReturningToInteractiveInput)
{
	CSettingsCardDeck Deck;
	const auto pOwner = std::make_shared<SCardOwner>(CARD_A, 40);
	int Builds = 0;
	const auto Build = [&](auto &vCards) { ++Builds; AddCard(vCards, pOwner, m_Ui.RenderOnly()); };
	Frame();
	Draw(Deck, 1, Build);
	ASSERT_EQ(pOwner->m_HeaderInputs, 1);
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		Draw(Deck, 1, Build);
		EXPECT_EQ(pOwner->m_HeaderInputs, 1);
	}
	Draw(Deck, 1, Build);
	EXPECT_EQ(pOwner->m_HeaderInputs, 2);
	RunSettingsTextPlanMeasurement(&m_Ui, [&] {
		Draw(Deck, 1, Build);
		EXPECT_EQ(pOwner->m_HeaderInputs, 2);
	});
	Draw(Deck, 1, Build);
	EXPECT_EQ(Builds, 5);
	EXPECT_EQ(pOwner->m_HeaderInputs, 3);
	EXPECT_FALSE(m_Ui.RenderOnly());
	EXPECT_FALSE(m_Ui.MeasurementOnly());
	ExpectGeometry(CARD_A, 40);
}

TEST_F(QmSettingsCardDeckConsumer, ViewChangeClosesItsPopupBeforeRetiringTheOldDefinitionOwner)
{
	CSettingsCardDeck Deck;
	auto pOld = std::make_shared<SCardOwner>(CARD_A, 40);
	const std::weak_ptr<SCardOwner> OldOwner = pOld;
	Frame();
	Draw(Deck, 1, [&](auto &vCards) { AddCard(vCards, pOld); });
	pOld.reset();
	struct SClosed
	{
		int m_Count = 0;
		bool m_OwnerAlive = false;
	};
	const auto pClosed = std::make_shared<SClosed>();
	SPopupMenuId Popup;
	SPopupMenuProperties Props;
	Props.m_AutoReposition = false;
	Props.m_Animate = false;
	Props.m_OnClosed = [pClosed, OldOwner] { ++pClosed->m_Count; pClosed->m_OwnerAlive = !OldOwner.expired(); };
	{
		CUiScopedInteractionOwner Source(&m_Ui, &Deck, CARD_A);
		m_Ui.DoPopupMenu(&Popup, 40, 40, 240, 120, nullptr, [](void *, CUIRect, bool) { return CUi::POPUP_KEEP_OPEN; }, Props);
	}
	ASSERT_TRUE(m_Ui.IsPopupOpen(&Popup));
	const auto pNew = std::make_shared<SCardOwner>(CARD_B, 30);
	Draw(Deck, 2, [&](auto &vCards) { AddCard(vCards, pNew); });
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Popup));
	EXPECT_EQ(pClosed->m_Count, 1);
	EXPECT_TRUE(pClosed->m_OwnerAlive);
	EXPECT_TRUE(OldOwner.expired());
	ExpectGeometry(CARD_B, 30);
}

TEST_F(QmSettingsCardDeckConsumer, CloseCallbackModelChangeCanRejectPreparationWithoutPublishingDefinitions)
{
	CSettingsCardDeck Deck;
	auto pOld = std::make_shared<SCardOwner>(CARD_A, 40);
	const std::weak_ptr<SCardOwner> OldOwner = pOld;
	Frame();
	Draw(Deck, 1, [&](auto &vCards) { AddCard(vCards, pOld); });
	pOld.reset();
	const auto pFailure = std::make_shared<SConsumerFailure>();
	SPopupMenuId Popup;
	SPopupMenuProperties Props;
	Props.m_AutoReposition = false;
	Props.m_Animate = false;
	Props.m_OnClosed = [this, pFailure] {
		m_Model.SetEntries({{CARD_B, TAB, 1, 0}, {CARD_A, TAB, 2, 0}});
		pFailure->Start(0);
	};
	{
		CUiScopedInteractionOwner Source(&m_Ui, &Deck, CARD_A);
		m_Ui.DoPopupMenu(&Popup, 40, 40, 240, 120, nullptr, [](void *, CUIRect, bool) { return CUi::POPUP_KEEP_OPEN; }, Props);
	}
	ASSERT_TRUE(m_Ui.IsPopupOpen(&Popup));
	const auto pNew = std::make_shared<SCardOwner>(CARD_B, 30);
	int Builds = 0;
	const auto Build = [&](auto &vCards) { ++Builds; AddCard(vCards, pNew, false, pFailure.get()); };
	bool Threw = false;
	try
	{
		Draw(Deck, 2, Build);
	}
	catch(const std::bad_alloc &)
	{
		Threw = true;
	}
	pFailure->Stop();
	EXPECT_FALSE(Threw);
	ASSERT_TRUE(pFailure->m_Triggered);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Popup));
	EXPECT_FALSE(OldOwner.expired());
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
	EXPECT_EQ(pNew->m_Measures, 0);
	Draw(Deck, 2, Build);
	EXPECT_EQ(Builds, 2);
	EXPECT_TRUE(OldOwner.expired());
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 1u);
	ExpectGeometry(CARD_B, 30);
}

TEST_F(QmSettingsCardDeckConsumer, ReplacingRuntimeStorageReleasesThePressedWidthButton)
{
	CSettingsCardDeck Deck;
	const auto pA = std::make_shared<SCardOwner>(CARD_A, 40);
	const auto pB = std::make_shared<SCardOwner>(CARD_B, 30);
	const auto BuildA = [&](auto &vCards) { AddCard(vCards, pA); };
	Frame();
	Draw(Deck, 1, BuildA);
	ASSERT_EQ(m_Diagnostics.m_GeometryCount, 1u);
	const auto &Geometry = m_Diagnostics.m_aGeometry[0];
	const SSettingsCardSpec Spec{CARD_A, "Card", nullptr};
	const auto Shell = ResolveSettingsCardHeaderActions(BuildSettingsCardFrame({Geometry.m_Rect.x, Geometry.m_Rect.y, Geometry.m_Rect.w, 0}, Spec, 40, 1), 0, HasSettingsCardInfo(Spec));
	const CUIRect Button = SettingsCardWidthButtonRect(Shell);
	ASSERT_GT(Button.w, 0.0f);
	const vec2 Pointer{Button.x + Button.w * 0.5f, Button.y + Button.h * 0.5f};
	Frame(Pointer);
	Draw(Deck, 1, BuildA);
	Frame(Pointer, true);
	Draw(Deck, 1, BuildA);
	ASSERT_NE(m_Ui.ActiveItem(), nullptr);
	Frame(Pointer, true);
	Draw(Deck, 2, [&](auto &vCards) { AddCard(vCards, pB); });
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	ExpectGeometry(CARD_B, 30);
}

TEST_F(QmSettingsCardDeckConsumer, CachedBackgroundViewChangeDefersWithItsOldOwnerAndPressedWidthButton)
{
	CSettingsCardDeck Deck;
	auto pOld = std::make_shared<SCardOwner>(CARD_A, 40);
	const std::weak_ptr<SCardOwner> OldOwner = pOld;
	const auto BuildOld = [&](auto &vCards) { AddCard(vCards, pOld); };
	PressWidthButton([&] { Draw(Deck, 1, BuildOld); });
	ASSERT_NE(m_Ui.ActiveItem(), nullptr);
	const void *pPressed = m_Ui.ActiveItem();
	pOld.reset();
	const auto pNew = std::make_shared<SCardOwner>(CARD_B, 30);
	int Builds = 0;
	const auto BuildNew = [&](auto &vCards) { ++Builds; AddCard(vCards, pNew, m_Ui.RenderOnly()); };
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		Draw(Deck, 2, BuildNew);
		EXPECT_EQ(m_Ui.ActiveItem(), pPressed);
		EXPECT_FALSE(OldOwner.expired());
		EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
		EXPECT_EQ(m_Diagnostics.m_MeasureCount, 0u);
		EXPECT_EQ(m_Diagnostics.m_GeometryCount, 0u);
		EXPECT_EQ(pNew->m_Measures, 0);
	}
	Frame({900, 600}, true);
	Draw(Deck, 2, BuildNew);
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	EXPECT_TRUE(OldOwner.expired());
	EXPECT_EQ(Builds, 2);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 1u);
	EXPECT_EQ(pNew->m_Measures, 1);
	ExpectGeometry(CARD_B, 30);
}

TEST_F(QmSettingsCardDeckConsumer, DirectBackgroundViewChangeDefersUntilItsPressedRuntimeCanBeRetired)
{
	CSettingsCardDeck Deck;
	auto pOld = std::make_shared<SCardOwner>(CARD_A, 40);
	const std::weak_ptr<SCardOwner> OldOwner = pOld;
	std::vector<SSettingsCardDefinition> vOld;
	AddCard(vOld, pOld);
	pOld.reset();
	PressWidthButton([&] { DrawDirect(Deck, vOld); });
	ASSERT_NE(m_Ui.ActiveItem(), nullptr);
	const void *pPressed = m_Ui.ActiveItem();
	const auto pNew = std::make_shared<SCardOwner>(CARD_B, 30);
	std::vector<SSettingsCardDefinition> vNew;
	AddCard(vNew, pNew);
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		DrawDirect(Deck, vNew);
		EXPECT_EQ(m_Ui.ActiveItem(), pPressed);
		EXPECT_FALSE(OldOwner.expired());
		EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
		EXPECT_EQ(m_Diagnostics.m_MeasureCount, 0u);
		EXPECT_EQ(m_Diagnostics.m_GeometryCount, 0u);
		EXPECT_EQ(pNew->m_Measures, 0);
	}
	Frame({900, 600}, true);
	DrawDirect(Deck, vNew);
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 1u);
	ExpectGeometry(CARD_B, 30);
	// 直传定义由调用方持有，绑定成功后才允许其释放上一份 owner。
	vOld.clear();
	EXPECT_TRUE(OldOwner.expired());
	DrawDirect(Deck, vNew);
	EXPECT_EQ(m_Diagnostics.m_DefinitionsPrepareCount, 0u);
	EXPECT_EQ(m_Diagnostics.m_MeasureCount, 0u);
	ExpectGeometry(CARD_B, 30);
}

TEST_F(QmSettingsCardDeckConsumer, ClippedCardHeaderCannotStartDrag)
{
	CSettingsCardDeck Deck;
	CScrollRegion ScrollRegion;
	m_Layout = ResolveSettingsPageLayout({20, 65, 500, 250}, false, 1.0f);
	m_Model.SetEntries({{CARD_A, TAB, 1, 0}, {CARD_B, TAB, 1, 1}});
	const auto pA = std::make_shared<SCardOwner>(CARD_A, 100);
	const auto pB = std::make_shared<SCardOwner>(CARD_B, 80);
	const auto Build = [&](auto &vCards) {
		AddCard(vCards, pA);
		AddCard(vCards, pB);
	};
	const auto DrawCards = [&] { return Draw(Deck, 1, Build, &ScrollRegion); };

	Frame();
	DrawCards();
	ScrollRegion.SetScrollOffsetY(-40.0f);
	Frame();
	DrawCards();
	ASSERT_EQ(m_Diagnostics.m_GeometryCount, 2u);
	const CUIRect First = m_Diagnostics.m_aGeometry[0].m_Rect;
	const CUIRect Second = m_Diagnostics.m_aGeometry[1].m_Rect;
	const SSettingsCardSpec Spec{CARD_A, "Card", nullptr};
	const CUIRect HiddenHeader = BuildSettingsCardFrame(First, Spec, pA->m_Height, 1.0f).m_HeaderRect;
	const vec2 HiddenPress{HiddenHeader.x + 12.0f, HiddenHeader.y + HiddenHeader.h * 0.5f};
	const vec2 Drop{HiddenPress.x, Second.y + Second.h * 0.5f + 4.0f};
	ASSERT_LT(HiddenPress.y, ScrollRegion.ClipRect()->y);
	ASSERT_TRUE(ScrollRegion.ClipRect()->Inside(Drop));

	const uint64_t LayoutRevision = m_Model.LayoutRevision();
	Frame(HiddenPress, true);
	DrawCards();
	Frame(Drop);
	EXPECT_FALSE(DrawCards().m_OrderChanged);
	ASSERT_EQ(m_Model.LayoutRevision(), LayoutRevision);

	const SSettingsCardSpec SecondSpec{CARD_B, "Card", nullptr};
	const CUIRect VisibleHeader = BuildSettingsCardFrame(Second, SecondSpec, pB->m_Height, 1.0f).m_HeaderRect;
	const vec2 VisiblePress{HiddenPress.x, VisibleHeader.y + VisibleHeader.h * 0.5f};
	const vec2 VisibleDrop{HiddenPress.x, ScrollRegion.ClipRect()->y + 4.0f};
	ASSERT_TRUE(ScrollRegion.ClipRect()->Inside(VisiblePress));
	Frame(VisiblePress, true);
	DrawCards();
	Frame(VisibleDrop);
	EXPECT_TRUE(DrawCards().m_OrderChanged);
	EXPECT_EQ(m_Model.Entry(m_Model.FindByStableId(CARD_B)).m_OrderInColumn, 0);
}

TEST_F(QmSettingsCardDeckConsumer, RejectedCardPreparationRestoresTheParentClipAndScrollRange)
{
	for(const bool LengthError : {false, true})
	{
		SCOPED_TRACE(LengthError);
		CSettingsCardDeck Deck;
		CScrollRegion ScrollRegion;
		const auto pCard = std::make_shared<SCardOwner>(CARD_A, 650.0f);
		bool RejectMeasure = false;
		bool RejectionReached = false;
		const auto Build = [&](auto &vCards) {
			AddCard(vCards, pCard);
			vCards.back().m_MeasureEachFrame = true;
			vCards.back().m_Measure = [&](float) {
				if(RejectMeasure)
				{
					RejectionReached = true;
					EXPECT_TRUE(m_Ui.IsClipped());
					if(m_Ui.IsClipped())
						EXPECT_FLOAT_EQ(m_Ui.ClipArea()->w, ScrollRegion.ClipRect()->w);
					if(LengthError)
						throw std::length_error("card preparation");
					throw std::bad_alloc();
				}
				return pCard->m_Height;
			};
		};
		const auto DrawCards = [&] { return Draw(Deck, 1, Build, &ScrollRegion); };

		Frame();
		DrawCards();
		constexpr float ScrollOffset = -40.0f;
		const float MaxScroll = ScrollRegion.MaxScroll();
		ASSERT_GT(MaxScroll, -ScrollOffset);
		ScrollRegion.SetScrollOffsetY(ScrollOffset);
		const int DrawsBeforeRejection = pCard->m_Draws;

		const CUIRect ParentClip{0, 0, 1000, 700};
		RejectMeasure = true;
		Frame();
		m_Ui.ClipEnable(&ParentClip);
		EXPECT_NO_THROW(DrawCards());
		EXPECT_TRUE(RejectionReached);
		EXPECT_EQ(pCard->m_Draws, DrawsBeforeRejection);
		EXPECT_TRUE(m_Ui.IsClipped());
		if(m_Ui.IsClipped())
			EXPECT_FLOAT_EQ(m_Ui.ClipArea()->w, ParentClip.w);
		m_Ui.ResetClipState();
		EXPECT_FLOAT_EQ(ScrollRegion.MaxScroll(), MaxScroll);
		EXPECT_FLOAT_EQ(ScrollRegion.State().Offset(), -ScrollOffset);

		RejectMeasure = false;
		Frame();
		DrawCards();
		EXPECT_FALSE(m_Ui.IsClipped());
		EXPECT_FLOAT_EQ(ScrollRegion.ContentScrollOffsetY(), ScrollOffset);
		EXPECT_EQ(pCard->m_Draws, DrawsBeforeRejection + 1);
	}
}

TEST_F(QmSettingsCardDeckConsumer, RejectedContentInputRestoresScrollClipAndContinuesWithTheNextCard)
{
	for(const bool LengthError : {false, true})
	{
		SCOPED_TRACE(LengthError);
		CSettingsCardDeck Deck;
		CScrollRegion ScrollRegion;
		const auto pFirst = std::make_shared<SCardOwner>(CARD_A, 24.0f);
		const auto pSecond = std::make_shared<SCardOwner>(CARD_B, 24.0f);
		CSettingsContentLayoutCache Cache;
		const auto pLayout = Cache.Resolve({{"control", "", 24.0f}}, 240.0f, 0, {});
		int Inputs = 0;
		int CompletedInputs = 0;
		bool RejectInput = true;
		const auto Build = [&](auto &vCards) {
			AddCard(vCards, pFirst);
			vCards.back().m_ResolveContentLayout = [pLayout](CSettingsContentLayoutCache &, float) { return pLayout; };
			vCards.back().m_ContentLayoutInput = [&](const CSettingsContentLayout &, CUIRect) {
				++Inputs;
				EXPECT_TRUE(m_Ui.PreLayoutInput());
				EXPECT_TRUE(m_Ui.IsClipped());
				if(RejectInput)
				{
					if(LengthError)
						throw std::length_error("card input");
					throw std::bad_alloc();
				}
				++CompletedInputs;
			};
			AddCard(vCards, pSecond);
			vCards.back().m_PreLayoutHeaderInput = [&](const SSettingsCardFrame &, bool) {
				++pSecond->m_HeaderInputs;
				EXPECT_TRUE(m_Ui.PreLayoutInput());
				EXPECT_TRUE(m_Ui.IsClipped());
				if(m_Ui.IsClipped())
					EXPECT_FLOAT_EQ(m_Ui.ClipArea()->w, ScrollRegion.ClipRect()->w);
				return false;
			};
		};

		const CUIRect ParentClip{0, 0, 1000, 700};
		Frame();
		m_Ui.ClipEnable(&ParentClip);
		EXPECT_NO_THROW(Draw(Deck, 1, Build, &ScrollRegion));
		EXPECT_FALSE(m_Ui.PreLayoutInput());
		EXPECT_TRUE(m_Ui.IsClipped());
		if(m_Ui.IsClipped())
			EXPECT_FLOAT_EQ(m_Ui.ClipArea()->w, ParentClip.w);
		m_Ui.ResetClipState();
		EXPECT_EQ(Inputs, 1);
		EXPECT_EQ(CompletedInputs, 0);
		EXPECT_EQ(pSecond->m_HeaderInputs, 1);
		EXPECT_EQ(pSecond->m_Draws, 1);

		RejectInput = false;
		Frame();
		Draw(Deck, 1, Build, &ScrollRegion);
		EXPECT_FALSE(m_Ui.PreLayoutInput());
		EXPECT_FALSE(m_Ui.IsClipped());
		EXPECT_EQ(Inputs, 2);
		EXPECT_EQ(CompletedInputs, 1);
		EXPECT_EQ(pSecond->m_HeaderInputs, 2);
	}
}

TEST_F(QmSettingsCardDeckConsumer, PreparedRevealStringCommitsWithoutAllocationAndIsConsumedOnce)
{
	CSettingsCardDeck Deck;
	const auto pOwner = std::make_shared<SCardOwner>(CARD_A, 40);
	const auto Build = [&](auto &vCards) { AddCard(vCards, pOwner); };
	std::string StableId = CARD_A;
	bool Triggered = false;
	size_t Attempts = 0;
	{
		CPredictionAllocationFailure Failure;
		Deck.RequestReveal(std::move(StableId));
		Triggered = Failure.Triggered();
		Attempts = Failure.Attempts();
	}
	EXPECT_FALSE(Triggered);
	EXPECT_EQ(Attempts, 0u);
	Frame();
	EXPECT_STREQ(Draw(Deck, 1, Build).m_pRevealedStableId, CARD_A);
	EXPECT_EQ(Draw(Deck, 1, Build).m_pRevealedStableId, nullptr);
	Deck.RequestReveal(CARD_A);
	Deck.RequestReveal(nullptr);
	EXPECT_EQ(Draw(Deck, 1, Build).m_pRevealedStableId, nullptr);
}
