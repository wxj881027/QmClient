#include <game/client/components/hud_editor.h>

#include <gtest/gtest.h>

TEST(QmHudVisibleFrame, CapturesClippedContentAcrossProjectionsAndSkipsInvisibleDraws)
{
	SGraphicsHudCapture Frame;
	const CScreenRect Pixels(0, 0, 1600, 900);
	Frame.Include(Pixels, {0, 0}, {50, 50});
	EXPECT_FALSE(Frame.Visible());
	Frame.m_Measure = true;
	Frame.Include(Pixels, {-100, -20}, {-10, -5});
	Frame.Include(Pixels, {1200, 110}, {1200, 300});
	Frame.Include({0, 0, 0, 900}, {1, 1}, {10, 10});
	EXPECT_FALSE(Frame.Visible());
	Frame.Include(Pixels, {1280, 45}, {1580, 180}, {0, 0}, {0.95f, 1.0f});
	Frame.Include({-50, 20, 400, 200}, {250, 36}, {290, 80});
	ASSERT_TRUE(Frame.Visible());
	EXPECT_FLOAT_EQ(Frame.m_Min.x, 0.75f);
	EXPECT_FLOAT_EQ(Frame.m_Min.y, 0.05f);
	EXPECT_FLOAT_EQ(Frame.m_Max.x, 0.95f);
	EXPECT_FLOAT_EQ(Frame.m_Max.y, 0.30f);
}

TEST(QmHudVisibleFrame, NewlyDrawnComponentsKeepIndependentStableNamesAcrossRegistrationOrders)
{
	QmHudEditor::CNamedElements First, Second;
	const int Panel = First.Register("panel");
	ASSERT_GE(Panel, 0);
	EXPECT_EQ(Panel, First.Register("panel"));
	EXPECT_NE(Panel, First.Register("prompt"));
	const char *pSaved = First.Token(Panel);
	EXPECT_STREQ(pSaved, "@panel");
	Second.Register("prompt");
	const int Restored = Second.Register(pSaved + 1);
	EXPECT_EQ(Restored, Second.Find("panel"));
	EXPECT_STREQ(Second.Token(Restored), pSaved);
	EXPECT_EQ(Second.Register("a;b"), -1);
	EXPECT_EQ(Second.Register("a:b"), -1);
	EXPECT_EQ(Second.Register(""), -1);
	EXPECT_EQ(Second.Find("missing"), -1);
}

TEST(QmHudVisibleFrame, DraggedPanelKeepsItsPositionAndSizeAcrossDifferentRenderProjections)
{
	const CUIRect Screen{0, 0, 1000, 500};
	QmHudEditor::CNamedElements Registry;
	QmHudEditor::SVisibleElement Visible;
	Visible.m_Element = static_cast<EHudEditorElement>(Registry.Register("panel"));
	Visible.m_TransformRect = {800, 25, 100, 40};
	Visible.m_BaseWidth = 100;
	Visible.m_BaseHeight = 40;
	QmHudEditor::SElementState State;
	State.BeginCustomPosition(Visible, Screen);
	State.m_ScalePercent = 200;
	State.PlaceCaptured(Visible, Screen, {50, 100});
	SGraphicsHudCapture Frame;
	Frame.m_Offset = vec2(State.m_PosXPermille, State.m_PosYPermille) / static_cast<float>(QmHudEditor::POSITION_SCALE);
	Frame.m_Scale = State.Scale();
	const auto Pixels = Frame.Projection({0, 0, 2000, 1000});
	const auto World = Frame.Projection({-200, -100, 400, 200});
	const auto A = (vec2(1600, 50) - Pixels.m_TopLeft) / Pixels.Size();
	const auto B = (vec2(120, -90) - World.m_TopLeft) / World.Size();
	EXPECT_NEAR(A.x, 0.05f, 0.0001f);
	EXPECT_NEAR(A.y, 0.2f, 0.0001f);
	EXPECT_NEAR(A.x, B.x, 0.0001f);
	EXPECT_NEAR(A.y, B.y, 0.0001f);
	EXPECT_FLOAT_EQ(Pixels.Width(), 1000.0f);
	EXPECT_FLOAT_EQ(World.Width(), 200.0f);
}

TEST(QmHudVisibleFrame, MovingAndResizingThePanelKeepsItsContentsAndBackgroundTogether)
{
	const CUIRect Screen{0, 0, 1000, 600};
	QmHudEditor::CNamedElements Registry;
	QmHudEditor::SVisibleElement Panel;
	Panel.m_Element = static_cast<EHudEditorElement>(Registry.Register("monitoring"));
	Panel.m_TransformRect = {0, 0, 100, 50};
	Panel.m_BaseWidth = 100;
	Panel.m_BaseHeight = 50;
	QmHudEditor::SElementState State;
	State.BeginCustomPosition(Panel, Screen);
	State.m_ScalePercent = 150;
	State.PlaceCaptured(Panel, Screen, {100, 300});
	CUIRect Pixels{1400, 3, 200, 100};
	float Scale = 2.0f;
	State.ApplyPanel(Pixels, Scale, {2000, 1200});
	EXPECT_FLOAT_EQ(Pixels.x, 200);
	EXPECT_FLOAT_EQ(Pixels.y, 600);
	EXPECT_FLOAT_EQ(Pixels.w, 300);
	EXPECT_FLOAT_EQ(Pixels.h, 150);
	EXPECT_FLOAT_EQ(Scale, 3.0f);

	// 切换到完整图表后，较大的新面板仍须留在屏内。
	CUIRect Expanded{320, 15, 310, 220};
	Scale = 1.0f;
	State.ApplyPanel(Expanded, Scale, {640, 360});
	EXPECT_LE(Expanded.x + Expanded.w, 640.0f);
	EXPECT_LE(Expanded.y + Expanded.h, 360.0f);
	EXPECT_FLOAT_EQ(Expanded.h, 330.0f);
}

TEST(QmHudVisibleFrame, ToolbarLeavesTheFpsPanelAndRowsBelowItClickable)
{
	const CUIRect Screen{0, 0, 1000, 600};
	QmHudEditor::SVisibleElement aVisible[2];
	aVisible[0].m_Rect = {870, 10, 120, 30};
	aVisible[1].m_Rect = {800, 45, 180, 35};
	const auto WithFps = QmHudEditor::ToolbarRect(Screen, 68, 18, 10, aVisible);
	EXPECT_GT(WithFps.y, 80.0f);
	EXPECT_LE(WithFps.y + WithFps.h, Screen.h);
	const auto Empty = QmHudEditor::ToolbarRect(Screen, 68, 18, 10, {});
	EXPECT_FLOAT_EQ(Empty.y, 10.0f);
}

TEST(QmHudVisibleFrame, NestedHudKeepsMouseAccessAndEqualBoundsPreferTheTopmost)
{
	QmHudEditor::CVisibleFrame Frame;
	ASSERT_TRUE(Frame.Register({EHudEditorElement::GameTimer, {60, 20, 40, 20}}));
	ASSERT_TRUE(Frame.Register({EHudEditorElement::Chat, {0, 0, 200, 200}}));
	EXPECT_EQ(Frame.HitTest({70, 30}), 0);
	EXPECT_EQ(Frame.HitTest({10, 80}), 1);
	EXPECT_EQ(Frame.HitTest({220, 40}), -1);
	ASSERT_TRUE(Frame.Register({EHudEditorElement::Voting, {60, 20, 40, 20}}));
	EXPECT_EQ(Frame.HitTest({70, 30}), 2);
}

TEST(QmHudVisibleFrame, ExternalLayoutReusesNamedSlotsWithoutSuffixes)
{
	QmHudEditor::CNamedElements Registry;
	const int Old = Registry.Register("world_lyrics");
	Registry.Clear();
	EXPECT_EQ(Registry.Find("world_lyrics"), -1);
	EXPECT_EQ(Registry.Register("fps"), Old);
	EXPECT_STREQ(Registry.Token(Old), "@fps");
}

TEST(QmHudVisibleFrame, RegistrationOwnsTheElementGeometry)
{
	QmHudEditor::SVisibleElement Element;
	Element.m_Element = EHudEditorElement::LegacyMediaInfo;
	Element.m_Rect = {1, 2, 30, 40};
	Element.m_TransformRect = {5, 6, 70, 80};
	Element.m_DeclaredVisibleRect = {9, 10, 11, 12};
	Element.m_TargetUiRect = {13, 14, 15, 16};
	Element.m_BaseWidth = 17;
	Element.m_BaseHeight = 18;
	Element.m_StateOffsetX = 19;
	Element.m_StateOffsetY = 20;
	Element.m_HorizontalPlacement = QmHudEditor::EHorizontalPlacement::TransformOrigin;
	Element.m_Scalable = false;
	QmHudEditor::CVisibleFrame Frame;
	ASSERT_TRUE(Frame.Register(Element));
	Element.m_Rect.x = 999;
	const auto &Registered = Frame.Elements()[0];
	EXPECT_EQ(Registered.m_Element, EHudEditorElement::LegacyMediaInfo);
	EXPECT_FLOAT_EQ(Registered.m_Rect.x, 1);
	EXPECT_FLOAT_EQ(Registered.m_Rect.h, 40);
	EXPECT_FLOAT_EQ(Registered.m_TransformRect.y, 6);
	EXPECT_FLOAT_EQ(Registered.m_TransformRect.w, 70);
	EXPECT_FLOAT_EQ(Registered.m_DeclaredVisibleRect.x, 9);
	EXPECT_FLOAT_EQ(Registered.m_DeclaredVisibleRect.h, 12);
	EXPECT_FLOAT_EQ(Registered.m_TargetUiRect.y, 14);
	EXPECT_FLOAT_EQ(Registered.m_TargetUiRect.w, 15);
	EXPECT_FLOAT_EQ(Registered.m_BaseWidth, 17);
	EXPECT_FLOAT_EQ(Registered.m_BaseHeight, 18);
	EXPECT_FLOAT_EQ(Registered.m_StateOffsetX, 19);
	EXPECT_FLOAT_EQ(Registered.m_StateOffsetY, 20);
	EXPECT_EQ(Registered.m_HorizontalPlacement, QmHudEditor::EHorizontalPlacement::TransformOrigin);
	EXPECT_FALSE(Registered.m_Scalable);
	EXPECT_TRUE(Frame.Complete());
}

TEST(QmHudVisibleFrame, RepeatedElementsKeepTheirOriginalRegistrationOrder)
{
	QmHudEditor::CVisibleFrame Frame;
	QmHudEditor::SVisibleElement Element;
	Element.m_Rect.x = 1;
	ASSERT_TRUE(Frame.Register(Element));
	Element.m_Rect.x = 2;
	ASSERT_TRUE(Frame.Register(Element));
	ASSERT_EQ(Frame.Elements().size(), 2u);
	EXPECT_FLOAT_EQ(Frame.Elements()[0].m_Rect.x, 1);
	EXPECT_FLOAT_EQ(Frame.Elements()[1].m_Rect.x, 2);
}

TEST(QmHudVisibleFrame, MutableReportsRemainVisibleThroughTheReadOnlyFrameView)
{
	QmHudEditor::CVisibleFrame Frame;
	ASSERT_TRUE(Frame.Register({}));
	Frame.Elements()[0].m_Rect = {10, 20, 100, 30};
	Frame.Elements()[0].m_StateOffsetY = 7;
	const auto &ReadOnly = Frame;
	EXPECT_FLOAT_EQ(ReadOnly.Elements()[0].m_Rect.y, 20);
	EXPECT_FLOAT_EQ(ReadOnly.Elements()[0].m_Rect.h, 30);
	EXPECT_FLOAT_EQ(ReadOnly.Elements()[0].m_StateOffsetY, 7);
}

TEST(QmHudVisibleFrame, RemovingAnEmptyElementPreservesOtherElementsAndFrameCompleteness)
{
	QmHudEditor::CVisibleFrame Frame;
	ASSERT_TRUE(Frame.Register({EHudEditorElement::HudMain}));
	ASSERT_TRUE(Frame.Register({EHudEditorElement::Chat}));
	ASSERT_TRUE(Frame.Register({EHudEditorElement::Voting}));

	Frame.RemoveAt(1);

	ASSERT_EQ(Frame.Elements().size(), 2u);
	EXPECT_EQ(Frame.Elements()[0].m_Element, EHudEditorElement::HudMain);
	EXPECT_EQ(Frame.Elements()[1].m_Element, EHudEditorElement::Voting);
	EXPECT_TRUE(Frame.Complete());
}

TEST(QmHudVisibleFrame, NextFrameDiscardsPreviousInteractionElements)
{
	QmHudEditor::CVisibleFrame Frame;
	ASSERT_TRUE(Frame.Register({}));
	Frame.BeginFrame();
	EXPECT_TRUE(Frame.Complete());
	EXPECT_TRUE(Frame.Elements().empty());
	QmHudEditor::SVisibleElement NewElement;
	NewElement.m_Element = EHudEditorElement::Lyrics;
	ASSERT_TRUE(Frame.Register(NewElement));
	ASSERT_EQ(Frame.Elements().size(), 1u);
	EXPECT_EQ(Frame.Elements()[0].m_Element, EHudEditorElement::Lyrics);
}
