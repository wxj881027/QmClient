#include <test/support/qm_real_ui_fixture.h>

namespace
{
	class QmTextScreenMapping : public qm_ui_test::CRealUiFixture
	{
	protected:
		bool NeedsFreshTextRender() const override { return true; }
		// 视口顶边是 25。负偏移 -42.25 后文字起点恰好落在顶边外半个像素，
		// 仍覆盖画面，并保留负半像素向外舍入的原有检查。
		static constexpr float CURSOR_Y = 67.f;
		STextContainerIndex m_Container;
		ITextRender &Text() { return *m_Ui.TextRender(); }
		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(!HasFatalFailure())
				Graphics().MapScreen(-50, 25, 910, 565);
		}
		void TearDown() override
		{
			Graphics().m_RecordLegacyText = false;
			if(m_Container.Valid())
				Text().DeleteTextContainer(m_Container);
			Graphics().m_TextBuffering = true;
			CRealUiFixture::TearDown();
		}
		bool Prepare(unsigned Flags = TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT, bool Buffered = true)
		{
			Graphics().m_TextBuffering = Buffered;
			Text().SetRenderFlags(Flags);
			CTextCursor Cursor;
			Cursor.SetPosition({0, CURSOR_Y});
			Cursor.m_FontSize = 16;
			Cursor.m_TrackLineRanges = true;
			const bool Created = Text().CreateTextContainer(m_Container, &Cursor, "ABCD");
			Text().SetRenderFlags(0);
			return Created;
		}
		void ExpectOriginalScreen()
		{
			float X0, Y0, X1, Y1;
			Graphics().GetScreen(&X0, &Y0, &X1, &Y1);
			EXPECT_EQ(X0, -50);
			EXPECT_EQ(Y0, 25);
			EXPECT_EQ(X1, 910);
			EXPECT_EQ(Y1, 565);
		}
		void Draw(float X = 31.25f, float Y = -42.25f)
		{
			Text().RenderTextContainer(m_Container, {1, 1, 1, 1}, {0, 0, 0, 0.3f}, X, Y);
		}
		void Sweep()
		{
			STextSweepParams Params;
			Params.m_Progress = 0.5f;
			Params.m_HalfWidth = 200;
			Text().RenderTextContainerSweep(m_Container, Params, 31.25f, -42.25f);
		}
	};

	class QmTextGridMapping : public QmTextScreenMapping
	{
	protected:
		class CGridGraphics : public qm_ui_test::CRealUiTestGraphics
		{
		public:
			unsigned m_Capacity = STextGridView::MAX_VECTORS;
			unsigned m_GridDraws = 0;
			unsigned m_Glyphs = 0;
			vec2 m_Origin;
			unsigned TextGridVectors() const override { return m_Capacity; }
			void RenderTextGrid(STextGridView Grid, int, CTextureHandle, CTextureHandle, const ColorRGBA &Tint) override
			{
				if(std::exchange(m_FailTextDraw, false))
					throw std::bad_alloc();
				ASSERT_TRUE(Grid.Valid(m_Capacity));
				EXPECT_EQ(Grid.Columns(), 4u);
				EXPECT_EQ(Grid.Rows(), 4u);
				EXPECT_EQ(Tint.a, 0.75f);
				m_Origin = static_cast<IGraphics &>(*this).GetScreen().m_TopLeft;
				m_Glyphs += Grid.Count();
				++m_GridDraws;
			}
		} m_Device;

		qm_ui_test::CRealUiTestGraphics *UiGraphics() override { return &m_Device; }

		void Fill()
		{
			const auto Sample = [](vec2, const void *) { return ColorRGBA(1.f, 0.5f, 0.f, 1.f); };
			Text().RenderTextContainerFill(m_Container, Sample, nullptr, 4, 4, ColorRGBA(1.f, 1.f, 1.f, 0.75f), 31.25f, -42.25f);
		}
	};
}

TEST_F(QmTextGridMapping, GridAndExpandedFallbackUseTheSameProjectionAndTint)
{
	ASSERT_TRUE(Prepare());
	const auto Buffers = Graphics().m_Buffers.size();
	Fill();
	ExpectOriginalScreen();
	ASSERT_EQ(m_Device.m_GridDraws, 1u);
	EXPECT_EQ(m_Device.m_Glyphs, 4u);
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_TRUE(Graphics().m_vTextSubmissions.empty());

	m_Device.m_Capacity = 1;
	Fill();
	ExpectOriginalScreen();
	ASSERT_EQ(m_Device.m_GridDraws, 1u);
	ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
	const auto &Submission = Graphics().m_vTextSubmissions.front();
	EXPECT_EQ(m_Device.m_Origin, vec2(-81.25f, 67.25f));
	EXPECT_EQ(m_Device.m_Origin, vec2(Submission.m_Screen.x, Submission.m_Screen.y));
	EXPECT_EQ(Submission.m_TextColor.a, 0.75f);
}

TEST_F(QmTextGridMapping, GridFailureRestoresScreenAndCanRetryWithoutRebuildingTheText)
{
	ASSERT_TRUE(Prepare());
	Graphics().m_FailTextDraw = true;
	EXPECT_THROW(Fill(), std::bad_alloc);
	ExpectOriginalScreen();
	ASSERT_TRUE(m_Container.Valid());
	EXPECT_NO_THROW(Fill());
	EXPECT_EQ(m_Device.m_GridDraws, 1u);
	ExpectOriginalScreen();
}

TEST_F(QmTextScreenMapping, OffsetSuccessKeepsPixelAlignmentAndRestoresTheIncomingScreen)
{
	ASSERT_TRUE(Prepare(0));
	const auto Before = Text().GetBoundingBoxTextContainer(m_Container);
	const auto Draws = Graphics().m_Draws;
	Draw();
	ExpectOriginalScreen();
	const auto After = Text().GetBoundingBoxTextContainer(m_Container);
	EXPECT_EQ(After.m_X, 31.5f);
	EXPECT_EQ(After.m_Y, -42.5f);
	EXPECT_EQ(After.m_W, Before.m_W);
	EXPECT_EQ(After.m_H, Before.m_H);
	EXPECT_EQ(Graphics().m_Draws, Draws + 1);
}

TEST_F(QmTextScreenMapping, FractionalProjectionOriginAlignsBothLinesAndDrawOffset)
{
	Graphics().MapScreen(-50.2f, 25.125f, 909.8f, 565.125f);
	CTextCursor Cursor;
	Cursor.SetPosition({0, CURSOR_Y});
	Cursor.m_FontSize = 16;
	Cursor.m_CalculateVisualBoundingBox = true;
	ASSERT_TRUE(Text().CreateTextContainer(m_Container, &Cursor, "A\nA"));
	ASSERT_EQ(Cursor.m_LineCount, 2);
	ASSERT_TRUE(Cursor.m_HasVisualBoundingBox);
	const auto ExpectPixel = [](float Pixel) { EXPECT_NEAR(Pixel, std::round(Pixel), 0.0001f); };
	const IGraphics &Device = Graphics();
	const vec2 Scale = Device.ScreenPixelScale();
	const auto Original = Device.GetScreen();
	ExpectPixel((Cursor.m_VisualLeft - Original.m_TopLeft.x) * Scale.x);
	ExpectPixel((Cursor.m_VisualTop - Original.m_TopLeft.y) * Scale.y);
	ExpectPixel((Cursor.m_VisualBottom - Original.m_TopLeft.y) * Scale.y);

	Draw(31.18f, -42.12f);
	ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
	const CUIRect &Mapped = Graphics().m_vTextSubmissions.back().m_Screen;
	ExpectPixel((Cursor.m_VisualLeft - Mapped.x) * Scale.x);
	ExpectPixel((Cursor.m_VisualTop - Mapped.y) * Scale.y);
	EXPECT_EQ(Device.GetScreen().m_TopLeft, Original.m_TopLeft);
}

TEST_F(QmTextScreenMapping, OffsetBufferedDrawFailureRestoresScreenAndKeepsTheContainerForRetry)
{
	ASSERT_TRUE(Prepare());
	Graphics().m_FailTextDraw = true;
	EXPECT_THROW(Draw(), std::bad_alloc);
	ExpectOriginalScreen();
	ASSERT_TRUE(m_Container.Valid());
	EXPECT_TRUE(Graphics().m_vTextSubmissions.empty());
	EXPECT_NO_THROW(Draw(17, 23));
	EXPECT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
	ExpectOriginalScreen();
	const auto Box = Text().GetBoundingBoxTextContainer(m_Container);
	EXPECT_EQ(Box.m_X, 17);
	EXPECT_EQ(Box.m_Y, 23);
}

TEST_F(QmTextScreenMapping, OffscreenLayoutDefersUploadUntilTheFirstVisibleDraw)
{
	const auto Buffers = Graphics().m_Buffers.size();
	const auto Containers = Graphics().m_Containers.size();
	const auto Bytes = Graphics().m_BufferBytes;
	ASSERT_TRUE(Prepare());
	Graphics().m_FailBufferContainerCreate = true;
	EXPECT_NO_THROW(Draw(31.25f, -500.f));
	ExpectOriginalScreen();
	EXPECT_TRUE(Graphics().m_FailBufferContainerCreate);
	EXPECT_TRUE(Graphics().m_vTextSubmissions.empty());
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	EXPECT_EQ(Graphics().m_BufferBytes, Bytes);
	const auto Box = Text().GetBoundingBoxTextContainer(m_Container);
	EXPECT_EQ(Box.m_X, 31.25f);
	EXPECT_EQ(Box.m_Y, -500.f);

	EXPECT_THROW(Draw(), std::bad_alloc);
	ExpectOriginalScreen();
	ASSERT_TRUE(m_Container.Valid());
	ASSERT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
	EXPECT_TRUE(Graphics().m_vTextSubmissions.empty());
	EXPECT_NO_THROW(Draw());
	ExpectOriginalScreen();
	ASSERT_EQ(Graphics().m_vTextSubmissions.size(), 1u);
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers + 1);
}

TEST_F(QmTextScreenMapping, OffsetUploadFailureRestoresScreenAndRetainsItsPartialBufferForRetry)
{
	ASSERT_TRUE(Prepare(TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD));
	const size_t Buffers = Graphics().m_Buffers.size();
	Graphics().m_FailBufferContainerCreate = true;
	EXPECT_THROW(Draw(), std::bad_alloc);
	ExpectOriginalScreen();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
	ASSERT_TRUE(m_Container.Valid());
	EXPECT_NO_THROW(Draw());
	ExpectOriginalScreen();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
}

TEST_F(QmTextScreenMapping, OffsetUnbufferedSubmissionFailureAlsoRestoresTheScreen)
{
	ASSERT_TRUE(Prepare(TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT, false));
	Graphics().m_RecordLegacyText = true;
	Graphics().m_FailLegacyDrawAfter = 1;
	EXPECT_THROW(Draw(), std::bad_alloc);
	ExpectOriginalScreen();
	EXPECT_EQ(Graphics().m_vLegacyDraws.size(), 1u);
	// 替身不模拟原生Begin/End状态；这里只验证投影收尾。
}

TEST_F(QmTextScreenMapping, SweepSuccessRestoresScreenWithoutMovingTheBaseTextBounds)
{
	ASSERT_TRUE(Prepare());
	const auto Before = Text().GetBoundingBoxTextContainer(m_Container);
	const auto Draws = Graphics().m_Draws;
	Sweep();
	ExpectOriginalScreen();
	const auto After = Text().GetBoundingBoxTextContainer(m_Container);
	EXPECT_EQ(After.m_X, Before.m_X);
	EXPECT_EQ(After.m_Y, Before.m_Y);
	EXPECT_EQ(After.m_W, Before.m_W);
	EXPECT_EQ(After.m_H, Before.m_H);
	EXPECT_EQ(Graphics().m_Draws, Draws + 1);
}

TEST_F(QmTextScreenMapping, SweepBufferAllocationFailureRestoresScreenAndCanRetry)
{
	ASSERT_TRUE(Prepare());
	Graphics().m_FailBufferObjectCreate = true;
	EXPECT_THROW(Sweep(), std::bad_alloc);
	ExpectOriginalScreen();
	EXPECT_NO_THROW(Sweep());
	ExpectOriginalScreen();
}

TEST_F(QmTextScreenMapping, SweepContainerAllocationFailureRestoresScreenAndRetainsItsOwnedBuffer)
{
	ASSERT_TRUE(Prepare());
	const size_t Buffers = Graphics().m_Buffers.size();
	Graphics().m_FailBufferContainerCreate = true;
	EXPECT_THROW(Sweep(), std::bad_alloc);
	ExpectOriginalScreen();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
	EXPECT_NO_THROW(Sweep());
	ExpectOriginalScreen();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
}

TEST_F(QmTextScreenMapping, SweepBufferedDrawFailureRestoresScreenAndCanRetry)
{
	ASSERT_TRUE(Prepare());
	Graphics().m_FailTextDraw = true;
	EXPECT_THROW(Sweep(), std::bad_alloc);
	ExpectOriginalScreen();
	EXPECT_NO_THROW(Sweep());
	ExpectOriginalScreen();
}

TEST_F(QmTextScreenMapping, SweepUnbufferedDeviceErrorRestoresScreenAndStillPropagates)
{
	ASSERT_TRUE(Prepare(TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT, false));
	// 此设备替身拒绝未支持的非缓冲绘制接口，用其异常检查原错误不被吞掉。
	EXPECT_THROW(Sweep(), std::logic_error);
	ExpectOriginalScreen();
}
