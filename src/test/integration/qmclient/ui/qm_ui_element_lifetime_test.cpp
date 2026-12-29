// 真实 UI 元素与文字引擎的资源生命周期协作；仅替换 GPU 设备提交。
#include <game/client/ui_listbox.h>

#include <test/support/qm_real_ui_fixture.h>

#include <memory>
#include <unordered_map>
#include <vector>

namespace
{
	class QmUiElementLifetime : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CRealUiTestGraphics &Graphics()
		{
			return *static_cast<qm_ui_test::CRealUiTestGraphics *>(m_Ui.Graphics());
		}

		void Populate(CUIElement &Element, const char *pText = "036")
		{
			const CUIRect Rect{0, 0, 96, 18};
			SLabelProperties Props;
			Props.m_MaxWidth = Rect.w;
			Props.m_StopAtEnd = true;
			Props.m_EllipsisAtEnd = true;
			m_Ui.DoLabelStreamed(*Element.Rect(0), &Rect, pText, 12, TEXTALIGN_ML, Props);
		}
	};
}

TEST_F(QmUiElementLifetime, DestroyingElementReturnsItsTextBuffers)
{
	const auto InitialContainers = Graphics().m_Containers.size();
	const auto InitialBuffers = Graphics().m_Buffers.size();
	std::weak_ptr<STextContainerUsages> Usage;
	{
		CUIElement Element;
		Element.Init(&m_Ui, 1);
		Populate(Element);
		ASSERT_TRUE(Element.Rect(0)->m_UITextContainer.Valid());
		Usage = Element.Rect(0)->m_UITextContainer.m_UseCount;
		ASSERT_GT(Graphics().m_Containers.size(), InitialContainers);
	}

	ASSERT_TRUE(Usage.expired());
	EXPECT_EQ(Graphics().m_Containers.size(), InitialContainers);
	EXPECT_EQ(Graphics().m_Buffers.size(), InitialBuffers);
	m_Ui.TextRender()->OnPreWindowResize();
}

TEST_F(QmUiElementLifetime, EvictingCachedElementsAllowsResizeAndRecreation)
{
	std::unordered_map<int, std::unique_ptr<CUIElement>> Cache;
	for(int Id = 0; Id < 2; ++Id)
	{
		auto pElement = std::make_unique<CUIElement>();
		pElement->Init(&m_Ui, 1);
		Populate(*pElement);
		ASSERT_TRUE(pElement->Rect(0)->m_UITextContainer.Valid());
		Cache.emplace(Id, std::move(pElement));
	}
	const std::weak_ptr<STextContainerUsages> EvictedUsage = Cache.at(0)->Rect(0)->m_UITextContainer.m_UseCount;
	Cache.erase(0);
	ASSERT_TRUE(EvictedUsage.expired());
	EXPECT_TRUE(Cache.at(1)->Rect(0)->m_UITextContainer.Valid());

	m_Ui.TextRender()->OnPreWindowResize();
	m_Ui.OnWindowResize();
	m_Ui.TextRender()->OnWindowResize();
	EXPECT_FALSE(Cache.at(1)->Rect(0)->m_UITextContainer.Valid());
	Populate(*Cache.at(1), "Recreated");
	ASSERT_TRUE(Cache.at(1)->Rect(0)->m_UITextContainer.Valid());
	const std::weak_ptr<STextContainerUsages> RecreatedUsage = Cache.at(1)->Rect(0)->m_UITextContainer.m_UseCount;
	Cache.clear();
	ASSERT_TRUE(RecreatedUsage.expired());
	m_Ui.TextRender()->OnPreWindowResize();
}

TEST_F(QmUiElementLifetime, DestroyingResetElementKeepsReusedTextSlotAlive)
{
	auto pOldElement = std::make_unique<CUIElement>();
	pOldElement->Init(&m_Ui, 1);
	Populate(*pOldElement);
	ASSERT_TRUE(pOldElement->Rect(0)->m_UITextContainer.Valid());
	const int OldSlot = pOldElement->Rect(0)->m_UITextContainer.m_Index;
	m_Ui.ResetUIElement(*pOldElement);
	m_Ui.ResetUIElement(*pOldElement);

	CUIElement NewElement;
	NewElement.Init(&m_Ui, 1);
	Populate(NewElement, "Replacement");
	ASSERT_TRUE(NewElement.Rect(0)->m_UITextContainer.Valid());
	ASSERT_EQ(NewElement.Rect(0)->m_UITextContainer.m_Index, OldSlot);
	const auto LiveContainers = Graphics().m_Containers.size();
	pOldElement.reset();
	EXPECT_TRUE(NewElement.Rect(0)->m_UITextContainer.Valid());
	EXPECT_EQ(Graphics().m_Containers.size(), LiveContainers);
	m_Ui.TextRender()->OnPreWindowResize();
}

TEST_F(QmUiElementLifetime, ElementCanBeDestroyedAfterUiShutdown)
{
	auto pElement = std::make_unique<CUIElement>();
	pElement->Init(&m_Ui, 1);
	Populate(*pElement);
	ASSERT_TRUE(pElement->Rect(0)->m_UITextContainer.Valid());
	STextContainerIndex PreviousContainer = pElement->Rect(0)->m_UITextContainer;

	m_Ui.OnShutdown();
	EXPECT_FALSE(PreviousContainer.Valid());
	EXPECT_EQ(m_Ui.Graphics(), nullptr);
	EXPECT_EQ(m_Ui.TextRender(), nullptr);
	pElement.reset();
	EXPECT_FALSE(PreviousContainer.Valid());
}

TEST_F(QmUiElementLifetime, ScrollingAndResortingKeepVisibleRowsAndBoundTextResources)
{
	m_Ui.MapScreen();
	const auto Initial = Graphics().m_Buffers.size();
	CListBoxRowSlots Rows;
	std::vector<CUIElement *> vpElements;
	const auto Show = [&](int Index) {
		const size_t Slot = Rows.Acquire(Index);
		if(Slot == vpElements.size())
			vpElements.push_back(m_Ui.GetNewUIElement(1));
		auto *pElement = vpElements.at(Slot);
		const auto Label = std::to_string(Index);
		Populate(*pElement, Label.c_str());
		EXPECT_EQ(pElement->Rect(0)->m_Text, Label);
		return pElement->Rect(0)->m_UITextContainer;
	};

	Rows.BeginPass(10000);
	const auto First = Show(300);
	const auto Second = Show(750);
	ASSERT_TRUE(First.Valid());
	ASSERT_TRUE(Second.Valid());
	Rows.BeginPass(10000);
	Show(900);
	const auto Bytes = Graphics().m_BufferBytes;
	Show(750);
	Show(300);
	EXPECT_TRUE(First.Valid());
	EXPECT_TRUE(Second.Valid());
	EXPECT_EQ(Bytes, Graphics().m_BufferBytes);

	// 每次都切换为完全不同的三行，列表大小和排序也会变化。
	for(int Page = 0; Page < 100; ++Page)
	{
		Rows.BeginPass(Page % 2 ? 10000 : 400);
		for(int Column = 0; Column < 3; ++Column)
			EXPECT_TRUE(Show(Page * 3 + Column).Valid());
		ASSERT_LE(vpElements.size(), 6u);
		ASSERT_LE(Graphics().m_Buffers.size(), Initial + 6);
	}
	EXPECT_FALSE(First.Valid());
	EXPECT_FALSE(Second.Valid());
	m_Ui.OnElementsReset();
	EXPECT_EQ(Graphics().m_Buffers.size(), Initial);
	Rows.BeginPass(1);
	EXPECT_TRUE(Show(0).Valid());
}
