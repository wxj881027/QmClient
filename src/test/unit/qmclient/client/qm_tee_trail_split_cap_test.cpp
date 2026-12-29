#include <game/client/components/qmclient/tee_trail_styles.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

TEST(QmTeeTrailState, SplitPreservesTheHeadWhenItReturnsToTheLastSamplePosition)
{
	qm_tee_trail::CTrailState State;
	State.Update(vec2(0, 0), 100.0, 6.0f, 30.0f);
	State.Update(vec2(6, 0), 101.0, 6.0f, 30.0f);
	// 头端折返后回到原采样位置，途中没有跨过下一个采样间距。
	State.Update(vec2(8, 0), 102.0, 2.0f, 25.0f);
	State.Update(vec2(6, 0), 103.0, 2.0f, 25.0f);

	std::vector<CTrailPart> vBefore;
	State.Export(vBefore);
	ASSERT_EQ(vBefore.size(), 2u);
	const CTrailPart &Before = vBefore.front();
	ASSERT_EQ(Before.m_Pos, vec2(6, 0));
	ASSERT_DOUBLE_EQ(Before.m_Time, 103.0);

	State.Update(vec2(80, 0), 104.0, 2.0f, 25.0f, qm_tee_trail::EUpdateMode::KEEP_HISTORY);
	std::vector<CTrailPart> vAfter;
	State.Export(vAfter);
	ASSERT_EQ(vAfter.size(), vBefore.size() + 1);
	const CTrailPart &After = vAfter[1];
	EXPECT_NE(vAfter.front().m_Segment, After.m_Segment);
	EXPECT_EQ(After.m_Segment, Before.m_Segment);
	EXPECT_EQ(After.m_Pos, Before.m_Pos);
	EXPECT_DOUBLE_EQ(After.m_Time, Before.m_Time);
	EXPECT_EQ(After.m_Tick, Before.m_Tick);
	EXPECT_DOUBLE_EQ(After.m_Distance, Before.m_Distance);
	EXPECT_FLOAT_EQ(After.m_Speed, Before.m_Speed);
	EXPECT_FLOAT_EQ(After.m_Life, Before.m_Life);
}

namespace
{
	class CTrailMeshGraphics : public CIconBenchmarkGraphics
	{
	public:
		bool m_Additive = false;
		std::vector<TSolidQuad> m_vQuads;
		std::vector<bool> m_vAdditive;

		void BlendNormal() override { m_Additive = false; }
		void BlendAdditive() override { m_Additive = true; }
		void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override
		{
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
			m_vAdditive.insert(m_vAdditive.end(), Quads.size(), m_Additive);
		}
	};
}

TEST(QmTeeTrailMesh, DirectAndSplitTrailsMatchFullGeometryInPlayerOrder)
{
	using namespace qm_tee_trail;
	std::vector<CTrailPart> vTrail(24);
	for(size_t i = 0; i < vTrail.size(); ++i)
	{
		auto &Point = vTrail[i];
		Point.m_Time = 100.0 - double(i);
		Point.m_Pos = vec2(180.f - float(i) * 12.f, float(i % 4) * 7.f);
		Point.m_Col = ColorRGBA(float(i) * 0.04f, 0.8f, 0.25f, 0.93f - float(i) * 0.03f);
		Point.m_Life = 32.f;
		Point.m_Distance = 300.0 - double(i) * 12.0;
		Point.m_Speed = 18.f;
	}
	material::CSolidMesh Expected;
	material::CSolidMesh Actual;
	const SVisibleMesh Target{Actual, {-80, -2}, {125, 20}};
	std::vector<SQuad> vReference;
	std::vector<IGraphics::TSolidQuad> vSplit;
	for(int Style = STYLE_ORIGINAL; Style < STYLE_COUNT; ++Style)
	{
		for(const bool Split : {false, true})
		{
			SCOPED_TRACE(Style);
			SCOPED_TRACE(Split);
			for(size_t i = 0; i < vTrail.size(); ++i)
				vTrail[i].m_Segment = Split && i >= 12 ? 1u : 0u;
			BuildEffect(vTrail, Style, false, 100.0, 12.f, 31, vReference, 0.6f, true, true);
			AppendVisible(Expected, vReference, Target.m_Min, Target.m_Max);
			BuildVisibleEffect(vTrail, Style, false, 100.0, 12.f, 31, Target, vSplit, 0.6f, true, true, nullptr);
			if(!Split)
				EXPECT_TRUE(vSplit.empty());
			ASSERT_EQ(Actual.Size(), Expected.Size());
		}
	}
	CTrailMeshGraphics Reference, Recorded;
	Expected.Draw(Reference);
	Actual.Draw(Recorded);
	ASSERT_FALSE(Reference.m_vQuads.empty());
	EXPECT_FALSE(Recorded.m_Additive);
	EXPECT_EQ(Recorded.m_vAdditive, Reference.m_vAdditive);
	ASSERT_EQ(Recorded.m_vQuads.size(), Reference.m_vQuads.size());
	for(size_t i = 0; i < Recorded.m_vQuads.size(); ++i)
		for(int Corner = 0; Corner < 4; ++Corner)
		{
			ASSERT_EQ(Recorded.m_vQuads[i][Corner].m_Pos, Reference.m_vQuads[i][Corner].m_Pos) << i;
			ASSERT_EQ(Recorded.m_vQuads[i][Corner].m_Color, Reference.m_vQuads[i][Corner].m_Color) << i;
		}
}

TEST(QmTeeTrailMesh, ClippedFacesConsumeBudgetBeforeTheLastPartialBand)
{
	using namespace qm_tee_trail;
	material::CSolidMesh Mesh;
	const SVisibleMesh Target{Mesh, {-20, -20}, {20, 20}};
	const CQuadOutput Output(Target);
	const ColorRGBA Color(0.1f, 0.3f, 0.8f, 0.6f);
	const vec2 Offscreen(32, 0);
	for(size_t i = 0; i < MAX_QUADS - 2; ++i)
		Output.Add(Offscreen, Offscreen, Offscreen, Offscreen, Color, Color, Color, Color, false);
	const auto A = QmPrepareTrailBandSection({0, 0}, 4, 4, Color, {0, 1}, 0.1f, 1);
	const auto B = QmPrepareTrailBandSection({8, 0}, 4, 4, Color, {0, 1}, 0.1f, 1);
	Output.BandSegment(A, B, true);
	Output.BandSegment(B, A, false);
	EXPECT_EQ(Output.Count(), MAX_QUADS);
	EXPECT_EQ(Mesh.Size(), 2u);
	CTrailMeshGraphics Recorded;
	Mesh.Draw(Recorded);
	EXPECT_EQ(Recorded.m_vAdditive, (std::vector<bool>{true, true}));
}

TEST(QmTeeTrailState, RecolorsHistoryAfterWrapHiddenSamplesAndAppearanceChanges)
{
	using namespace qm_tee_trail;
	CTrailState State;
	std::vector<CTrailPart> vVisible;
	STrailPalette Palette{STrailPalette::EMode::RAINBOW, ColorRGBA(1, 1, 1, 0.8f), 3, 100};
	const auto Check = [&] {
		ASSERT_TRUE(State.ExportVisible(vVisible, {-10, -10}, {4000, 10}, Palette));
		for(const auto &Part : vVisible)
			ASSERT_EQ(Part.m_Col, Palette.Sample(Part)) << Part.m_Time;
	};
	for(int Tick = 0; Tick <= 240; ++Tick)
	{
		State.Update({6.f * Tick, 0}, Tick, 6.f + float(Tick % 9), 400.f);
		if(Tick > 0 && Tick % 31 == 0)
			Check();
		else
			EXPECT_FALSE(State.ExportVisible(vVisible, {-40, 50}, {40, 60}, Palette));
	}
	Check();
	ASSERT_EQ(vVisible.size(), MAX_POINTS);
	Palette.m_Color.a = 0.2f;
	Check();
	Palette.m_Length = 27;
	Check();
	Palette.m_Mode = STrailPalette::EMode::RANDOM;
	Check();
	++Palette.m_ClientId;
	Check();
	Palette.m_Mode = STrailPalette::EMode::SPEED;
	Check();
	Palette.m_Mode = STrailPalette::EMode::FIXED;
	Palette.m_Color = ColorRGBA(0.2f, 1.f, 0.6f, 0.7f);
	Check();
	Palette.m_Color.r = 0.5f;
	Check();
}

TEST(QmTeeTrailState, SplitRecolorsTheReplacedCapBeforeTheNextAppend)
{
	using namespace qm_tee_trail;
	CTrailState State;
	const STrailPalette Palette{STrailPalette::EMode::RAINBOW, ColorRGBA(1, 1, 1, 0.8f), 4, 15};
	std::vector<CTrailPart> vVisible;
	State.Update({0, 0}, 100.0, 6.f, 30.f);
	State.Update({6, 0}, 101.0, 6.f, 30.f);
	ASSERT_TRUE(State.ExportVisible(vVisible, {-1, -1}, {90, 1}, Palette));
	State.Update({8, 0}, 102.0, 2.f, 25.f);
	State.Update({6, 0}, 103.0, 2.f, 25.f);
	State.Update({80, 0}, 104.0, 2.f, 25.f, EUpdateMode::KEEP_HISTORY);
	ASSERT_TRUE(State.ExportVisible(vVisible, {-1, -1}, {90, 1}, Palette));
	ASSERT_EQ(vVisible.size(), 3u);
	EXPECT_DOUBLE_EQ(vVisible[1].m_Time, 103.0);
	EXPECT_EQ(vVisible[1].m_Col, Palette.Sample(vVisible[1]));
}

TEST(QmTeeTrailMesh, SplitTrailsDeferOnlyVisibleGlowAndClearItForTheNextPlayer)
{
	using namespace qm_tee_trail;
	std::vector<CTrailPart> vTrail(24);
	for(size_t i = 0; i < vTrail.size(); ++i)
	{
		auto &Part = vTrail[i];
		Part.m_Segment = unsigned(i / 8);
		Part.m_Pos = {120.f - float(i % 8) * 15.f, 100.f * Part.m_Segment};
		Part.m_Time = 100.0 - double(i);
		Part.m_Distance = 360.0 - double(i) * 15.0;
		Part.m_Life = 80.f;
		Part.m_Speed = 15.f;
	}
	material::CSolidMesh Mesh;
	const SVisibleMesh Target{Mesh, {20, 80}, {110, 120}};
	std::vector<IGraphics::TSolidQuad> vGlow;
	BuildVisibleEffect(vTrail, STYLE_MAGIC, true, 100, 16, 8, Target, vGlow, 1.f, true, false, nullptr);
	CTrailMeshGraphics Recorded;
	Mesh.Draw(Recorded);
	ASSERT_FALSE(vGlow.empty());
	ASSERT_GT(Recorded.m_vQuads.size(), vGlow.size());
	const size_t Bodies = Recorded.m_vQuads.size() - vGlow.size();
	for(size_t i = 0; i < Recorded.m_vQuads.size(); ++i)
		EXPECT_EQ(Recorded.m_vAdditive[i], i >= Bodies);
	for(size_t i = 0; i < vGlow.size(); ++i)
		for(int Corner = 0; Corner < 4; ++Corner)
		{
			EXPECT_EQ(Recorded.m_vQuads[Bodies + i][Corner].m_Pos, vGlow[i][Corner].m_Pos);
			EXPECT_EQ(Recorded.m_vQuads[Bodies + i][Corner].m_Color, vGlow[i][Corner].m_Color);
		}
	const SVisibleMesh Hidden{Mesh, {500, 500}, {600, 600}};
	BuildVisibleEffect(vTrail, STYLE_MAGIC, true, 100, 16, 8, Hidden, vGlow, 1.f, true, false, nullptr);
	EXPECT_TRUE(vGlow.empty());
	EXPECT_EQ(Mesh.Size(), Recorded.m_vQuads.size());
}

TEST(QmTeeTrailMesh, PixelRowsRetainTheBoundaryAndQuantizeAllCornersAfterClipping)
{
	using namespace qm_tee_trail;
	material::CSolidMesh Mesh;
	const SVisibleMesh Target{Mesh, {0, 0}, {10, 10}};
	const CQuadOutput Output(Target);
	const ColorRGBA Color(0.34567f, 0.87654f, 0.12345f, 0.45678f);
	Output.PixelRow({-8, 2}, {-1, 4}, Color, false);
	Output.PixelRow({-8, 2}, {0, 4}, Color, true);
	Output.PixelRow({2, 2}, {4, 4}, Color.WithAlpha(0.0009f), false);
	EXPECT_EQ(Output.Count(), 2u);
	CTrailMeshGraphics Recorded;
	Mesh.Draw(Recorded);
	ASSERT_EQ(Recorded.m_vQuads.size(), 1u);
	EXPECT_TRUE(Recorded.m_vAdditive[0]);
	EXPECT_EQ(Recorded.m_vQuads[0][0].m_Pos, vec2(-8, 2));
	EXPECT_EQ(Recorded.m_vQuads[0][2].m_Pos, vec2(0, 4));
	for(const auto &Vertex : Recorded.m_vQuads[0])
		EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Color));
}

TEST(QmTeeTrailState, OffscreenHistoryCanReenterAtTheMovingCapOrASurvivingSample)
{
	using namespace qm_tee_trail;
	CTrailState State;
	std::vector<CTrailPart> vVisible;
	const vec2 Min(0, -2), Max(1, 2);
	State.Update({-14, 0}, 10, 6, 5);
	State.Update({-2, 0}, 12, 6, 5);
	EXPECT_FALSE(State.ExportVisible(vVisible, Min, Max));
	State.Update({0, 0}, 13, 2, 5);
	ASSERT_TRUE(State.ExportVisible(vVisible, Min, Max));
	EXPECT_EQ(vVisible.front().m_Pos, vec2(0, 0));
	State.Update({10, 0}, 14, 10, 5);
	ASSERT_TRUE(State.ExportVisible(vVisible, Min, Max));
	EXPECT_EQ(vVisible.front().m_Pos, vec2(10, 0));
	State.Update({28, 0}, 18, 6, 5);
	EXPECT_FALSE(State.ExportVisible(vVisible, Min, Max));
	EXPECT_FALSE(State.ExportVisible(vVisible, Min, Max));
	ASSERT_TRUE(State.ExportVisible(vVisible, {10, -2}, {11, 2}));
	EXPECT_EQ(vVisible.back().m_Pos, vec2(4, 0));
	State.Reset();
	State.Update({-12, 1}, 100, 6, 30);
	State.Update({0, 1}, 102, 6, 30);
	ASSERT_TRUE(State.ExportVisible(vVisible, Min, Max));
	EXPECT_EQ(vVisible.back().m_Pos, vec2(-12, 1));
}
