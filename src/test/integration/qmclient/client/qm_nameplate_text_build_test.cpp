#include <game/client/components/qmclient/nameplate_text_build.h>
#include <game/client/components/qmclient/qm_text_effect_render.h>
#include <game/client/components/qmclient/qm_title_badge.h>

#include <test/support/qm_real_ui_fixture.h>

#include <algorithm>
#include <array>
#include <new>
#include <utility>
#include <vector>

namespace
{
	class QmNameplateTextBuildIntegration : public qm_ui_test::CRealUiFixture
	{
	protected:
		STextContainerIndex m_Index;
		CQmNameplateTextBuild m_Build;
		CQmNameplateTextCache m_Cache;
		bool m_Reuse = false;
		static constexpr unsigned SAVED_FLAGS = TEXT_RENDER_FLAG_KERNING | TEXT_RENDER_FLAG_NO_X_BEARING;
		ITextRender &Text() { return *m_Ui.TextRender(); }
		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(::testing::Test::HasFatalFailure())
				return;
			Text().SetRenderFlags(SAVED_FLAGS);
			Graphics().MapScreen(1, 2, 301, 202);
		}
		void TearDown() override
		{
			if(m_Ui.TextRender())
			{
				Graphics().m_FailBufferObjectCreate = false;
				Graphics().m_FailBufferContainerCreate = false;
				Graphics().m_BufferObjectDeleteFailure = qm_ui_test::CRealUiTestGraphics::EDeleteFailure::NONE;
				Graphics().m_FailQuadContainerDelete = false;
				m_Build.Reset(Text(), m_Index);
			}
			CRealUiFixture::TearDown();
		}
		bool Build(bool KeepPrevious, const char *pText, bool Caret = false, bool ThrowAfterBuild = false, float Size = 14.f)
		{
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(10, 20));
			Cursor.m_FontSize = Size;
			Cursor.m_LineWidth = 200;
			if(Caret)
			{
				Cursor.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
				Cursor.m_CursorCharacter = 0;
			}
			CQmNameplateTextContext Scope(Text(), Graphics(), true);
			Scope.Apply(TEXT_RENDER_FLAG_QM_NAMEPLATE, [&] { Graphics().MapScreen(10, 20, 310, 220); });
			return m_Build.Run(Text(), m_Index, m_Reuse, KeepPrevious, m_Cache, [&] {
				if(m_Reuse)
					QmUpdateNameplateTextContainer(&Text(), m_Index, &Cursor, pText);
				else
					Text().CreateOrAppendTextContainer(m_Index, &Cursor, pText);
				if(ThrowAfterBuild)
					throw 7;
				Scope.Finish();
			});
		}
		void ExpectContextRestored(std::array<float, 4> Expected = {1, 2, 301, 202})
		{
			EXPECT_EQ(Text().GetRenderFlags(), SAVED_FLAGS);
			std::array<float, 4> Screen;
			Graphics().GetScreen(&Screen[0], &Screen[1], &Screen[2], &Screen[3]);
			EXPECT_EQ(Screen, Expected);
		}
		void PrepareUploadFailure()
		{
			Graphics().m_FailBufferContainerCreate = true;
			EXPECT_THROW(Build(true, "new density"), std::bad_alloc);
		}
	};

	class QmNameplateOutlineIntegration : public QmNameplateTextBuildIntegration
	{
	protected:
		class COutlineGraphics : public qm_ui_test::CRealUiTestGraphics
		{
		public:
			bool m_Accept = true;
			bool m_RejectNextContainer = false;
			int m_LastLayerContainer = -1;
			std::vector<STextOutlineLayer> m_vLayers;
			std::vector<STextBody> m_vBodies;

			int CreateBufferContainer(SBufferContainerInfo *pInfo) override
			{
				if(std::exchange(m_RejectNextContainer, false))
					return -1;
				return CRealUiTestGraphics::CreateBufferContainer(pInfo);
			}
			bool SupportsTextOutlines() const override { return true; }
			bool RenderTextLayers(int Container, int, int, CTextureHandle, CTextureHandle, std::span<const STextOutlineLayer> Layers, const STextBody &Body) override
			{
				if(!m_Accept)
					return false;
				m_LastLayerContainer = Container;
				m_vLayers.assign(Layers.begin(), Layers.end());
				m_vBodies.push_back(Body);
				return true;
			}
		} m_Device;

		qm_ui_test::CRealUiTestGraphics *UiGraphics() override { return &m_Device; }
	};
}

TEST_F(QmNameplateOutlineIntegration, DeviceRejectingDensityKeepsTheOldLayerBufferUntilRetry)
{
	const auto Buffers = m_Device.m_Buffers.size();
	const auto Containers = m_Device.m_Containers.size();
	ASSERT_TRUE(Build(false, "old density"));
	m_Cache.OnUpdate(Text().GlyphAtlasRevision());
	const int OldSlot = m_Index.m_Index;
	SQmTextEffectRenderStyle Style;
	Style.m_Effects = QM_TEXT_EFFECT_GLOW;
	Style.m_GlowRange = 2.f;
	const auto Draw = [&] { QmRenderTextContainerWithEffects(Text(), m_Index, Style, 12.f, 24.f); };
	Draw();
	ASSERT_EQ(m_Device.m_vBodies.size(), 1u);
	const int OldContainer = m_Device.m_LastLayerContainer;
	ASSERT_TRUE(m_Device.m_Containers.contains(OldContainer));

	// 模拟设备返回无效句柄。旧密度必须仍可画，新缓冲由待清理槽位持有。
	m_Device.m_RejectNextContainer = true;
	EXPECT_THROW(Build(true, "new density"), std::bad_alloc);
	EXPECT_FALSE(m_Device.m_RejectNextContainer);
	ASSERT_TRUE(m_Index.Valid());
	EXPECT_EQ(m_Index.m_Index, OldSlot);
	EXPECT_TRUE(m_Cache.NeedsUpdate(true, false));
	EXPECT_TRUE(m_Build.HasPendingCleanup());
	EXPECT_EQ(m_Device.m_Buffers.size(), Buffers + 2);
	EXPECT_EQ(m_Device.m_Containers.size(), Containers + 1);
	Draw();
	ASSERT_EQ(m_Device.m_vBodies.size(), 2u);
	EXPECT_EQ(m_Device.m_LastLayerContainer, OldContainer);
	EXPECT_TRUE(m_Device.m_Containers.contains(OldContainer));
	ExpectContextRestored();

	ASSERT_TRUE(Build(true, "new density"));
	EXPECT_FALSE(m_Build.HasPendingCleanup());
	EXPECT_FALSE(m_Device.m_Containers.contains(OldContainer));
	EXPECT_EQ(m_Device.m_Buffers.size(), Buffers + 1);
	EXPECT_EQ(m_Device.m_Containers.size(), Containers + 1);
	Draw();
	ASSERT_EQ(m_Device.m_vBodies.size(), 3u);
	EXPECT_NE(m_Device.m_LastLayerContainer, OldContainer);
	EXPECT_TRUE(m_Device.m_Containers.contains(m_Device.m_LastLayerContainer));
	ExpectContextRestored();
}

TEST_F(QmNameplateOutlineIntegration, PixelAlignedBatchMatchesPerLayerFallbackAndRestoresProjection)
{
	ASSERT_TRUE(Build(false, "Outline"));
	SQmTextEffectRenderStyle Style;
	Style.m_Effects = QM_TEXT_EFFECT_BORDER | QM_TEXT_EFFECT_GLOW;
	Style.m_BorderRange = 4.f;
	Style.m_GlowRange = 8.125f;
	Style.m_TextColor.a = 0.63f;
	const auto Draw = [&] { QmRenderTextContainerWithEffects(Text(), m_Index, Style, 2.31f, 3.29f); };
	Draw();
	ASSERT_EQ(m_Device.m_vLayers.size(), 56u);
	EXPECT_TRUE(m_Device.m_vTextSubmissions.empty());
	ASSERT_EQ(m_Device.m_vBodies.size(), 1u);
	const auto vLayers = m_Device.m_vLayers;
	const auto Body = m_Device.m_vBodies.front();
	EXPECT_EQ(Body.m_OutlineColor, Style.m_BorderColor.WithMultipliedAlpha(Style.m_TextColor.a));
	EXPECT_EQ(vLayers.front().m_Color, Style.m_GlowColor.WithMultipliedAlpha(Style.m_TextColor.a));
	ExpectContextRestored();

	m_Device.m_vTextSubmissions.clear();
	m_Device.m_Accept = false;
	Draw();
	ASSERT_EQ(m_Device.m_vTextSubmissions.size(), vLayers.size() + 1);
	EXPECT_EQ(m_Device.m_vBodies.size(), 1u);
	for(size_t i = 0; i < vLayers.size(); ++i)
	{
		const auto &Submission = m_Device.m_vTextSubmissions[i];
		EXPECT_EQ(Submission.m_Screen.x, 1.f - vLayers[i].m_Offset.x);
		EXPECT_EQ(Submission.m_Screen.y, 2.f - vLayers[i].m_Offset.y);
		EXPECT_EQ(Submission.m_OutlineColor, vLayers[i].m_Color);
		EXPECT_EQ(Submission.m_TextColor.a, 0.f);
	}
	EXPECT_EQ(m_Device.m_vTextSubmissions.back().m_TextColor, Body.m_TextColor);
	EXPECT_EQ(m_Device.m_vTextSubmissions.back().m_OutlineColor, Body.m_OutlineColor);
	EXPECT_EQ(m_Device.m_vTextSubmissions.back().m_Screen.x, 1.f - Body.m_Offset.x);
	EXPECT_EQ(m_Device.m_vTextSubmissions.back().m_Screen.y, 2.f - Body.m_Offset.y);
	ExpectContextRestored();
}

TEST_F(QmNameplateOutlineIntegration, SubpixelOffsetsRemainExactAcrossPositionAndOpacityChanges)
{
	Text().SetRenderFlags(TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
	CTextCursor Cursor;
	Cursor.m_FontSize = 14.f;
	Cursor.SetPosition(vec2(2.5f, 7.1f));
	Text().CreateOrAppendTextContainer(m_Index, &Cursor, "Subpixel");
	ASSERT_TRUE(m_Index.Valid());
	Text().SetRenderFlags(SAVED_FLAGS);
	SQmTextEffectRenderStyle Style;
	Style.m_Effects = QM_TEXT_EFFECT_GLOW;
	Style.m_GlowRange = 2.25f;
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, 2.31f, 3.29f);
	ASSERT_EQ(m_Device.m_vLayers.size(), 8u);
	EXPECT_EQ(m_Device.m_vLayers.front().m_Offset, vec2(2.31f + 1.125f, 3.29f));
	Style.m_TextColor.a = 0.37f;
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, -4.32f, -6.51f);
	ASSERT_EQ(m_Device.m_vLayers.size(), 8u);
	EXPECT_EQ(m_Device.m_vLayers.back().m_Offset, vec2(-4.32f, -6.51f - 2.25f));
	EXPECT_EQ(m_Device.m_vLayers.front().m_Color, Style.m_GlowColor.WithMultipliedAlpha(0.37f));
	ASSERT_TRUE(m_Device.m_vTextSubmissions.empty());
	ASSERT_EQ(m_Device.m_vBodies.size(), 2u);
	EXPECT_EQ(m_Device.m_vBodies.front().m_Offset, vec2(2.31f, 3.29f));
	EXPECT_EQ(m_Device.m_vBodies.back().m_Offset, vec2(-4.32f, -6.51f));
	EXPECT_EQ(m_Device.m_vBodies.back().m_TextColor.a, 0.37f);
	ExpectContextRestored();
}

TEST_F(QmNameplateOutlineIntegration, EmptyOrHiddenEffectsKeepExactlyTheRequestedBody)
{
	ASSERT_TRUE(Build(false, "Body"));
	SQmTextEffectRenderStyle Style;
	Style.m_Effects = 0;
	Style.m_TextColor = ColorRGBA(0.1f, 0.2f, 0.3f, 0.7f);
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, 1.f, 2.f);
	ASSERT_EQ(m_Device.m_vTextSubmissions.size(), 1u);
	EXPECT_EQ(m_Device.m_vTextSubmissions.front().m_TextColor, Style.m_TextColor);
	Style.m_Effects = QM_TEXT_EFFECT_GLOW;
	Style.m_GlowRange = 4.f;
	Style.m_TextColor.a = 0.f;
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, 1.f, 2.f);
	EXPECT_EQ(m_Device.m_vTextSubmissions.size(), 1u);
	EXPECT_TRUE(m_Device.m_vBodies.empty());
	EXPECT_TRUE(m_Device.m_vLayers.empty());
	ExpectContextRestored();
}

TEST_F(QmNameplateOutlineIntegration, CaretKeepsPerLayerRenderSideEffects)
{
	ASSERT_TRUE(Build(false, "Caret", true));
	SQmTextEffectRenderStyle Style;
	Style.m_Effects = QM_TEXT_EFFECT_GLOW;
	Style.m_GlowRange = 1.f;
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, 1.f, 2.f);
	EXPECT_TRUE(m_Device.m_vBodies.empty());
	ASSERT_EQ(m_Device.m_vTextSubmissions.size(), QM_NAMEPLATE_EFFECT_GLOW_DRAWS_PER_PASS + 1u);
	EXPECT_EQ(m_Device.m_vTextSubmissions.back().m_TextColor, Style.m_TextColor);
	ExpectContextRestored();
}

TEST_F(QmNameplateTextBuildIntegration, PreviewReturningToOriginalFontSizeDoesNotAppendGlyphs)
{
	ASSERT_TRUE(Build(false, "Tee"));
	const vec2 Initial = Text().GetBoundingBoxTextContainer(m_Index).Size();
	ASSERT_GT(Initial.x, 0.f);
	const size_t Containers = Graphics().m_Containers.size();
	m_Reuse = true;
	for(const float Size : {22.f, 12.f, 18.f})
	{
		ASSERT_TRUE(Build(false, "Tee", false, false, Size));
		EXPECT_NE(Text().GetBoundingBoxTextContainer(m_Index).Size(), Initial);
		ASSERT_TRUE(Build(false, "Tee"));
		EXPECT_EQ(Text().GetBoundingBoxTextContainer(m_Index).Size(), Initial);
		EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	}
	ExpectContextRestored();
}

TEST_F(QmNameplateTextBuildIntegration, SuccessfulDensityReplacementReturnsToOneContainer)
{
	ASSERT_TRUE(Build(false, "old density"));
	const size_t Buffers = Graphics().m_Buffers.size(), Containers = Graphics().m_Containers.size();
	const int OldSlot = m_Index.m_Index;
	ASSERT_TRUE(Build(true, "new density"));
	EXPECT_TRUE(m_Index.Valid());
	EXPECT_NE(m_Index.m_Index, OldSlot);
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	ExpectContextRestored();
	EXPECT_NO_THROW(Text().OnPreWindowResize());
}

TEST_F(QmNameplateTextBuildIntegration, FailedDensityUploadRetainsOldAndRestoresContextBeforeRetry)
{
	ASSERT_TRUE(Build(false, "old density"));
	m_Cache.OnUpdate(Text().GlyphAtlasRevision());
	const int OldSlot = m_Index.m_Index;
	const size_t Buffers = Graphics().m_Buffers.size(), Containers = Graphics().m_Containers.size();
	PrepareUploadFailure();
	ASSERT_TRUE(m_Index.Valid());
	EXPECT_EQ(m_Index.m_Index, OldSlot);
	EXPECT_TRUE(m_Cache.NeedsUpdate(true, false));
	ExpectContextRestored();
	EXPECT_NO_THROW(Text().OnPreWindowResize());
	m_Build.Cleanup(Text());
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	ASSERT_TRUE(Build(true, "new density"));
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
}

TEST_F(QmNameplateTextBuildIntegration, FailedPendingDeletionPreventsAnotherNativeCreation)
{
	ASSERT_TRUE(Build(false, "old density"));
	const int OldSlot = m_Index.m_Index;
	const size_t Buffers = Graphics().m_Buffers.size();
	PrepareUploadFailure();
	Graphics().m_BufferObjectDeleteFailure = qm_ui_test::CRealUiTestGraphics::EDeleteFailure::ALLOCATION;
	bool Created = false;
	EXPECT_THROW(m_Build.Run(Text(), m_Index, m_Reuse, true, m_Cache, [&] { Created = true; }), std::bad_alloc);
	EXPECT_FALSE(Created);
	EXPECT_TRUE(m_Index.Valid());
	EXPECT_EQ(m_Index.m_Index, OldSlot);
	EXPECT_NO_THROW(Text().OnPreWindowResize());
	m_Build.Cleanup(Text());
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	ASSERT_TRUE(Build(true, "recovered density"));
}

TEST_F(QmNameplateTextBuildIntegration, OldDeletionFailureKeepsBothSlotsOwnedUntilCleanup)
{
	ASSERT_TRUE(Build(false, "old density", true));
	m_Cache.OnUpdate(Text().GlyphAtlasRevision());
	const int OldSlot = m_Index.m_Index;
	Graphics().m_FailQuadContainerDelete = true;
	EXPECT_THROW(Build(true, "new density"), std::bad_alloc);
	ASSERT_TRUE(m_Index.Valid());
	EXPECT_NE(m_Index.m_Index, OldSlot);
	EXPECT_TRUE(m_Cache.NeedsUpdate(true, false));
	ExpectContextRestored();
	EXPECT_NO_THROW(Text().OnPreWindowResize());
	m_Build.Cleanup(Text());
	EXPECT_NO_THROW(Text().RenderTextContainer(m_Index, ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 1)));
	EXPECT_NO_THROW(Text().OnPreWindowResize());
}

TEST_F(QmNameplateTextBuildIntegration, EmptyInitialTextCompletesAsAValidEmptyResult)
{
	const size_t Buffers = Graphics().m_Buffers.size(), Containers = Graphics().m_Containers.size();
	ASSERT_TRUE(Build(false, ""));
	EXPECT_FALSE(m_Index.Valid());
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	ExpectContextRestored();
}

TEST_F(QmNameplateTextBuildIntegration, EmptyDensityCandidateKeepsThePreviouslyDisplayedContainer)
{
	ASSERT_TRUE(Build(false, "old density"));
	const int OldSlot = m_Index.m_Index;
	const size_t Buffers = Graphics().m_Buffers.size(), Containers = Graphics().m_Containers.size();
	EXPECT_FALSE(Build(true, ""));
	EXPECT_TRUE(m_Index.Valid());
	EXPECT_EQ(m_Index.m_Index, OldSlot);
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	ExpectContextRestored();
	EXPECT_NO_THROW(Text().OnPreWindowResize());
}

TEST_F(QmNameplateTextBuildIntegration, OrdinaryUploadFailureHidesPartialTextAndAllowsSameContentRetry)
{
	ASSERT_TRUE(Build(false, "old name"));
	m_Cache.OnUpdate(Text().GlyphAtlasRevision());
	Graphics().m_FailBufferContainerCreate = true;
	EXPECT_THROW(Build(false, "changed name"), std::bad_alloc);
	EXPECT_FALSE(m_Index.Valid());
	EXPECT_TRUE(m_Cache.NeedsUpdate(true, false));
	ExpectContextRestored();
	EXPECT_NO_THROW(Text().OnPreWindowResize());
	ASSERT_TRUE(Build(false, "changed name"));
	EXPECT_TRUE(m_Index.Valid());
	EXPECT_NO_THROW(Text().OnPreWindowResize());
}

TEST_F(QmNameplateTextBuildIntegration, ReusedContainerCallbackFailureKeepsItsResourcesForCleanup)
{
	m_Reuse = true;
	ASSERT_TRUE(Build(false, "X:1.00"));
	m_Cache.OnUpdate(Text().GlyphAtlasRevision());
	EXPECT_THROW(Build(false, "X:2.00", false, true), int);
	EXPECT_FALSE(m_Index.Valid());
	EXPECT_TRUE(m_Reuse);
	EXPECT_TRUE(m_Cache.NeedsUpdate(true, false));
	ExpectContextRestored();
	EXPECT_NO_THROW(Text().OnPreWindowResize());
	ASSERT_TRUE(Build(false, "X:2.00"));
	EXPECT_TRUE(m_Index.Valid());
}

TEST_F(QmNameplateTextBuildIntegration, ResetAfterFailedCreationReleasesBothNativeContainers)
{
	const size_t Buffers = Graphics().m_Buffers.size(), Containers = Graphics().m_Containers.size();
	ASSERT_TRUE(Build(false, "old density"));
	PrepareUploadFailure();
	m_Build.Reset(Text(), m_Index);
	EXPECT_FALSE(m_Index.Valid());
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	EXPECT_NO_THROW(Text().OnPreWindowResize());
}

TEST_F(QmNameplateOutlineIntegration, MovingViewportKeepsEveryGlyphAndOuterGlowCorner)
{
	const auto Layout = QmNameplateTextLayout(Text().GetTextContainerLayout(), true, false, true);
	Text().SetRenderFlags(Layout.m_RenderFlags);
	CTextCursor Cursor;
	Cursor.m_FontSize = 17.25f;
	Cursor.m_CalculateVisualBoundingBox = true;
	Text().CreateOrAppendTextContainer(m_Index, &Cursor, "jÄVög");
	ASSERT_TRUE(m_Index.Valid());
	ASSERT_TRUE(Cursor.m_HasVisualBoundingBox);
	CQmNameplateTextBounds Bounds;
	Bounds.Capture(Cursor, Layout.m_RenderFlags);
	Text().SetRenderFlags(SAVED_FLAGS);

	SQmTextEffectRenderStyle Style;
	Style.m_Effects = QM_TEXT_EFFECT_BORDER | QM_TEXT_EFFECT_GLOW;
	Style.m_BorderRange = 4.f;
	Style.m_GlowRange = 12.f;
	const vec2 Origin(601.25f, 403.5f);
	const auto FirstView = SQmNameplateViewport::From({1, 2}, {301, 202}, {900, 600});
	EXPECT_TRUE(Bounds.Outside(FirstView, Origin, Style.m_GlowRange));
	const auto Bytes = m_Device.m_BufferBytes;
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, Origin.x, Origin.y);
	EXPECT_TRUE(m_Device.m_vLayers.empty());
	EXPECT_TRUE(m_Device.m_vBodies.empty());
	EXPECT_TRUE(m_Device.m_vTextSubmissions.empty());
	EXPECT_EQ(m_Device.m_BufferBytes, Bytes);
	ExpectContextRestored();

	// 仅移动视口，仍然使用原来的容器和世界坐标。此时整个正文和所有外圈都在屏内。
	m_Device.MapScreen(501, 302, 801, 502);
	const auto SecondView = SQmNameplateViewport::From({501, 302}, {801, 502}, {900, 600});
	EXPECT_FALSE(Bounds.Outside(SecondView, Origin, Style.m_GlowRange));
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, Origin.x, Origin.y);
	ASSERT_EQ(m_Device.m_vLayers.size(), 56u);
	ASSERT_EQ(m_Device.m_vBodies.size(), 1u);
	EXPECT_EQ(m_Device.m_vBodies.front().m_Offset, Origin);
	ExpectContextRestored({501, 302, 801, 502});

	// 真实引擎的旧绘制路径给出带图集留白的四边形。逐层平移后让视口只露出一个角。
	m_Device.m_TextBuffering = false;
	m_Device.m_RecordLegacyText = true;
	Text().RenderTextContainer(m_Index, Style.m_TextColor, Style.m_OutlineColor, Origin.x, Origin.y);
	ASSERT_FALSE(m_Device.m_vLegacyDraws.empty());
	for(const auto &Draw : m_Device.m_vLegacyDraws)
	{
		const auto &Item = Draw.m_Item;
		for(const auto &Layer : m_Device.m_vLayers)
			for(float X : {Item.m_X, Item.m_X + Item.m_Width})
				for(float Y : {Item.m_Y, Item.m_Y + Item.m_Height})
				{
					const vec2 Corner = Layer.m_Offset + vec2(X, Y);
					const auto View = SQmNameplateViewport::From(Corner, Corner + vec2(1, 1), {5, 5});
					EXPECT_FALSE(Bounds.Outside(View, Origin, Style.m_GlowRange));
				}
	}
	m_Device.m_TextBuffering = true;
	ExpectContextRestored({501, 302, 801, 502});

	// 再让真实投影只碰到最左侧辉光的一个角。正文已经离屏，唯一可见层仍要按原色提交。
	const auto Leftmost = std::min_element(m_Device.m_vLegacyDraws.begin(), m_Device.m_vLegacyDraws.end(), [](const auto &A, const auto &B) {
		return A.m_Item.m_X < B.m_Item.m_X;
	});
	const auto Outer = *std::min_element(m_Device.m_vLayers.begin(), m_Device.m_vLayers.end(), [](const auto &A, const auto &B) {
		return A.m_Offset.x < B.m_Offset.x;
	});
	const vec2 Corner = Outer.m_Offset + vec2(Leftmost->m_Item.m_X, Leftmost->m_Item.m_Y);
	m_Device.MapScreen(Corner.x - 0.5f, Corner.y - 0.5f, Corner.x + 0.5f, Corner.y + 0.5f);
	QmRenderTextContainerWithEffects(Text(), m_Index, Style, Origin.x, Origin.y);
	ASSERT_EQ(m_Device.m_vBodies.size(), 1u);
	ASSERT_EQ(m_Device.m_vTextSubmissions.size(), 1u);
	const auto &Only = m_Device.m_vTextSubmissions.front();
	EXPECT_EQ(Only.m_TextColor.a, 0.f);
	EXPECT_EQ(Only.m_OutlineColor, Outer.m_Color);
	EXPECT_EQ(Only.m_Screen.x, Corner.x - 0.5f - Outer.m_Offset.x);
	EXPECT_EQ(Only.m_Screen.y, Corner.y - 0.5f - Outer.m_Offset.y);
	ExpectContextRestored({Corner.x - 0.5f, Corner.y - 0.5f, Corner.x + 0.5f, Corner.y + 0.5f});
}

TEST(QmNameplateTitleGeometry, SurfaceChangesPreserveAnimatedVertexColorsAndWaveOffsets)
{
	SQmTitleAppearance Original;
	Original.m_ShowLogo = true;
	Original.m_TextShimmer = true;
	Original.m_Opacity = 38;
	Original.m_BackdropShape = EQmTitleBackdropShape::HORIZON;
	const char *pTitle = "A栖B";
	for(bool Backdrop : {false, true})
	{
		Original.m_BackdropEnabled = Backdrop;
		const auto Ink = QmNameplateTitleTextAppearance(Original);
		const auto Text = QmTitleDisplayText(pTitle, Original);
		ASSERT_EQ(Text, QmTitleDisplayText(pTitle, Ink));
		CQmTitleTextRun Run;
		for(double Time : {0.0, 1.25, 5.375})
		{
			CTextCursor Reference, Cached;
			Reference.m_FontSize = Cached.m_FontSize = 18.f;
			QmPrepareTitleTextCursor(Reference, Text.c_str(), Original, true, Time);
			Run.Apply(Cached, Text.c_str(), Ink, true, Time);
			ASSERT_FALSE(Reference.m_vColorSplits.empty());
			ASSERT_FALSE(Reference.m_vCharOffsets.empty());
			EXPECT_EQ(Cached.m_vColorSplits, Reference.m_vColorSplits);
			EXPECT_EQ(Cached.m_vCharOffsets, Reference.m_vCharOffsets);
		}
	}
}
