#include <game/client/components/qmclient/dummy_distance_link.h>
#include <game/client/components/qmclient/dummy_distance_link_render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <limits>
#include <span>
#include <vector>

namespace
{
	using qm_dummy_link::MakeLink;
	using qm_dummy_link::SEndpoint;

	const SEndpoint MAIN{vec2(0, 0), false};
}

TEST(QmDummyDistanceLink, FallbackSnapshotAllowsZeroOrATickWithinThreeSeconds)
{
	EXPECT_TRUE(qm_dummy_link::CanUseFallbackSnapshot(0, 500, 50));
	EXPECT_TRUE(qm_dummy_link::CanUseFallbackSnapshot(500, 500, 50));
	EXPECT_TRUE(qm_dummy_link::CanUseFallbackSnapshot(350, 500, 50));
	EXPECT_FALSE(qm_dummy_link::CanUseFallbackSnapshot(349, 500, 50));
	EXPECT_FALSE(qm_dummy_link::CanUseFallbackSnapshot(501, 500, 50));
}

TEST(QmDummyDistanceLink, FallbackSnapshotRejectsAgeOutsideSignedTickRange)
{
	EXPECT_FALSE(qm_dummy_link::CanUseFallbackSnapshot(std::numeric_limits<int>::min(), 500, 50));
}

TEST(QmDummyDistanceLink, MissingEitherEndpointHidesLinkUntilBothArePresent)
{
	const SEndpoint Dummy{vec2(100, 0), false};
	EXPECT_FALSE(MakeLink(MAIN, std::nullopt));
	EXPECT_FALSE(MakeLink(std::nullopt, Dummy));
	ASSERT_TRUE(MakeLink(MAIN, Dummy));
	EXPECT_EQ(MakeLink(MAIN, Dummy)->m_Dummy, Dummy.m_Pos);
}

TEST(QmDummyDistanceLink, BothTeesFrozenHideLinkUntilEitherWakes)
{
	SEndpoint Main = MAIN;
	SEndpoint Dummy{vec2(100, 0), false};
	Main.m_Frozen = true;
	Dummy.m_Frozen = true;
	EXPECT_FALSE(MakeLink(Main, Dummy));
	Main.m_Frozen = false;
	EXPECT_TRUE(MakeLink(Main, Dummy));
	Main.m_Frozen = true;
	Dummy.m_Frozen = false;
	EXPECT_TRUE(MakeLink(Main, Dummy));
	Main.m_Frozen = false;
	EXPECT_TRUE(MakeLink(Main, Dummy));
}

TEST(QmDummyDistanceLink, OpacityStaysConstantThroughFifteenTiles)
{
	const auto Near = MakeLink(MAIN, SEndpoint{vec2(32.0f, 0.0f), false});
	const auto AtFadeStart = MakeLink(MAIN, SEndpoint{vec2(288.0f, 384.0f), false});
	ASSERT_TRUE(Near && AtFadeStart);
	EXPECT_FLOAT_EQ(Near->m_Alpha, 0.9f);
	EXPECT_FLOAT_EQ(AtFadeStart->m_Alpha, Near->m_Alpha);
}

TEST(QmDummyDistanceLink, OpacityFadesLinearlyAfterFifteenTiles)
{
	const auto Midway = MakeLink(MAIN, SEndpoint{vec2(720.0f, 0.0f), false});
	const auto BeforeFadeEnd = MakeLink(MAIN, SEndpoint{vec2(959.0f, 0.0f), false});
	ASSERT_TRUE(Midway && BeforeFadeEnd);
	EXPECT_FLOAT_EQ(Midway->m_Alpha, 0.45f);
	EXPECT_GT(BeforeFadeEnd->m_Alpha, 0.0f);
	EXPECT_LT(BeforeFadeEnd->m_Alpha, Midway->m_Alpha);
}

TEST(QmDummyDistanceLink, LinkIsHiddenAtThirtyTilesAndBeyond)
{
	EXPECT_FALSE(MakeLink(MAIN, SEndpoint{vec2(960.0f, 0.0f), false}));
	EXPECT_FALSE(MakeLink(MAIN, SEndpoint{vec2(961.0f, 0.0f), false}));
}

TEST(QmDummyDistanceLink, LineConnectsOpposingTipsAndLengthensAsDropsRecede)
{
	const SEndpoint Main{vec2(42, 10), false};
	const SEndpoint Dummy{vec2(42, -200), false};
	auto Link = MakeLink(Main, Dummy);
	ASSERT_TRUE(Link);
	qm_dummy_link::CDropletMotion Motion;
	Link->m_Shape = Motion.Advance(Link->m_Distance, 1.0f, 0);
	const vec2 Start = Link->LineStart(), End = Link->LineEnd();
	EXPECT_LT(Start.y, Main.m_Pos.y);
	EXPECT_GT(End.y, Dummy.m_Pos.y);
	EXPECT_GT(Start.y, End.y);
	EXPECT_FLOAT_EQ(Main.m_Pos.y - Start.y, End.y - Dummy.m_Pos.y);
	Link->m_Shape = Motion.Advance(0.0f, 1.0f, 0);
	EXPECT_EQ(Link->LineStart(), Main.m_Pos);
	EXPECT_EQ(Link->LineEnd(), Dummy.m_Pos);
}

TEST(QmDummyDistanceLink, DistantDropsHaveLongerNarrowerNoses)
{
	qm_dummy_link::CDropletMotion Motion;
	const auto Near = Motion.Advance(110.0f, 0.0f, 0);
	const auto Far = Motion.Advance(700.0f, 0.0f, 0);
	EXPECT_GT(Far.Offset(vec2(1, 0)).x, Near.Offset(vec2(1, 0)).x);
	EXPECT_LT(Far.Offset(vec2(0.8f, 0.6f)).y, Near.Offset(vec2(0.8f, 0.6f)).y);
}

TEST(QmDummyDistanceLink, ReversingMidRetractionResumesFromTheVisibleSize)
{
	qm_dummy_link::CDropletMotion Motion;
	const auto Open = Motion.Advance(100.0f, 1.0f, 2);
	const auto Closing = Motion.Advance(60.0f, 0.1f, 2);
	const auto Reversed = Motion.Advance(100.0f, 0.0f, 2);
	EXPECT_GT(Closing.m_Radius, 0.0f);
	EXPECT_LT(Closing.m_Radius, Open.m_Radius);
	EXPECT_FLOAT_EQ(Closing.m_Radius, Reversed.m_Radius);
	EXPECT_GT(Motion.Advance(250.0f, 0.7f, 2).m_Radius, Closing.m_Radius);
}

TEST(QmDummyDistanceLink, GrowFromCenterOnlyAfterLeavingHammerReach)
{
	qm_dummy_link::CDropletMotion Motion;
	EXPECT_FLOAT_EQ(Motion.Advance(qm_dummy_link::HAMMER_REACH, 1.0f, 2).m_Radius, 0.0f);
	const float First = Motion.Advance(200.0f, 0.016f, 2).m_Radius;
	EXPECT_GT(First, 0.0f);
	EXPECT_LT(First, Motion.Advance(200.0f, 0.2f, 2).m_Radius);
	Motion.Advance(50.0f, 2.0f, 2);
	EXPECT_FLOAT_EQ(Motion.Advance(50.0f, 0.016f, 2).m_Radius, 0.0f);
	EXPECT_FLOAT_EQ(Motion.Advance(0.0f, 0.016f, 2).m_Radius, 0.0f);
}

namespace
{
	class CLinkGraphics : public CIconBenchmarkGraphics
	{
	public:
		int m_Batches = 0;
		std::vector<TSolidQuad> m_vQuads;
		void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override
		{
			++m_Batches;
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
	};
}

TEST(QmDummyDistanceLink, PlainConnectorKeepsCenterAndBothFeatherStrips)
{
	auto Link = MakeLink(MAIN, SEndpoint{vec2(100.f, 0.f), false});
	ASSERT_TRUE(Link);
	const ColorRGBA Color(0.25f, 0.85f, 1.f, Link->m_Alpha);
	CLinkGraphics Graphics;
	qm_dummy_link::DrawLinkGeometry(Graphics, *Link, 2.f, Color);
	ASSERT_EQ(Graphics.m_Batches, 1);
	ASSERT_EQ(Graphics.m_vQuads.size(), 3u);
	const auto &Center = Graphics.m_vQuads[0];
	EXPECT_EQ(Center[0].m_Pos, vec2(0.f, -1.7f));
	EXPECT_EQ(Center[1].m_Pos, vec2(100.f, -1.7f));
	EXPECT_EQ(Center[2].m_Pos, vec2(100.f, 1.7f));
	EXPECT_EQ(Center[3].m_Pos, vec2(0.f, 1.7f));
	for(const auto &Vertex : Center)
		EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Color));
	for(int i : {1, 2})
	{
		const auto &Edge = Graphics.m_vQuads[i];
		EXPECT_EQ(Edge[0].m_Color, IGraphics::NormalizeColor(Color));
		EXPECT_EQ(Edge[1].m_Color, IGraphics::NormalizeColor(Color));
		EXPECT_EQ(Edge[2].m_Color, IGraphics::NormalizeColor(Color.WithAlpha(0.f)));
		EXPECT_EQ(Edge[3].m_Color, IGraphics::NormalizeColor(Color.WithAlpha(0.f)));
		EXPECT_FLOAT_EQ(Edge[2].m_Pos.y, i == 1 ? -3.7f : 3.7f);
	}
}

TEST(QmDummyDistanceLink, DropsKeepMirroredTipsAndDrawEachFanBeforeItsOwnEdge)
{
	auto Link = MakeLink(MAIN, SEndpoint{vec2(200.f, 0.f), false});
	ASSERT_TRUE(Link);
	Link->m_Shape = {10.f, 0.5f};
	for(const bool InReach : {false, true})
	{
		Link->m_InHookRange = InReach;
		const ColorRGBA Color(0.3f, 0.9f, 0.5f, Link->m_Alpha);
		const auto Fill = IGraphics::NormalizeColor(Color.WithAlpha(Link->m_Alpha * (InReach ? 0.82f : 0.55f)));
		CLinkGraphics Graphics;
		qm_dummy_link::DrawLinkGeometry(Graphics, *Link, 1.f, Color);
		ASSERT_EQ(Graphics.m_Batches, 1);
		ASSERT_EQ(Graphics.m_vQuads.size(), 195u);
		for(int Start : {3, 99})
		{
			const auto &Fan = Graphics.m_vQuads[Start];
			const auto &Rim = Graphics.m_vQuads[Start + 32];
			const auto &End = Graphics.m_vQuads[Start + 95];
			EXPECT_EQ(Fan[0].m_Pos, Start == 3 ? Link->m_Main : Link->m_Dummy);
			EXPECT_EQ(Fan[1].m_Pos, Start == 3 ? Link->LineStart() : Link->LineEnd());
			EXPECT_EQ(Fan[1].m_Pos, Rim[0].m_Pos);
			EXPECT_EQ(Fan[2].m_Pos, Rim[1].m_Pos);
			EXPECT_EQ(Fan[1].m_Pos, End[1].m_Pos);
			EXPECT_EQ(Rim[3].m_Pos, End[2].m_Pos);
			EXPECT_EQ(Fan[0].m_Color, Fill);
			EXPECT_EQ(Rim[1].m_Color, Fill);
			EXPECT_EQ(Rim[2].m_Color.a, 0);
			EXPECT_EQ(Rim[3].m_Color.a, 0);
		}
	}
}
