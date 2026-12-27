#include <generated/protocol.h>

#include <game/client/components/qmclient/qm_laser_render.h>
#include <game/client/gameclient.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace
{
	class CLaserGraphics : public CIconBenchmarkGraphics
	{
	public:
		bool m_Additive = false;
		int m_Batches = 0;
		int m_ColorChanges = 0;
		std::array<ColorRGBA, 4> m_aColors{};
		std::vector<TQuadVertices> m_vQuads;
		std::vector<CFreeformItem> m_vFreeforms;

		void BlendNormal() override { m_Additive = false; }
		void BlendAdditive() override { m_Additive = true; }
		using CIconBenchmarkGraphics::SetColor;
		void SetColor(ColorRGBA Color) override { m_aColors.fill(Color); }
		void QuadsDrawFreeform(const CFreeformItem *pArray, int Num) override
		{
			++m_Batches;
			m_vFreeforms.insert(m_vFreeforms.end(), pArray, pArray + Num);
		}

		void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) override
		{
			++m_ColorChanges;
			m_aColors = {TopLeft, TopRight, BottomRight, BottomLeft};
		}

		void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override
		{
			EXPECT_FALSE(Quads.empty());
			++m_Batches;
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
	};

	class CEndpointGraphics : public CLaserGraphics
	{
		CGameClient::CExtrasSkin m_Extras;
		CGameClient::CParticlesSkin m_Particles;
		int m_Texture = 99;

	public:
		struct SLayer
		{
			int m_Container;
			int m_Offset;
			int m_Texture;
			bool m_Blocker;
			bool m_Additive;
			ColorRGBA m_Color;
			std::vector<SRenderSpriteInfo> m_vSprites;
		};
		std::vector<SLayer> m_vLayers;
		float m_Rotation = 0.25f;
		int m_LayersBeforeGlow = -1;

		CEndpointGraphics()
		{
			m_Extras.m_SpritePulley = CreateTextureHandle(40);
			m_Extras.m_SpriteHectagon = CreateTextureHandle(41);
			m_Extras.m_SpriteParticleSnowflake = CreateTextureHandle(42);
			for(int i = 0; i < 3; ++i)
				m_Particles.m_aSpriteParticleSplat[i] = CreateTextureHandle(50 + i);
		}

		void Draw(const qm_laser::SBeam &Beam, bool Enhanced, float Opacity = 0.75f)
		{
			std::optional<qm_laser::SLaser> Optics;
			if(Enhanced)
			{
				Optics = qm_laser::PrepareLaser(Beam, 4.0f, 50, 1.0f, {qm_laser::EStyle::OPTICAL, 0.8f, 1.0f, Opacity, 1.0f, 0.4f, true});
				ASSERT_TRUE(Optics);
			}
			const qm_laser::SEndpointQuads Quads{{21, 22, 23}, 14, 15, 16};
			Quads.Draw(*this, 7, m_Extras, m_Particles, Beam, Optics);
		}

		void ExpectEntityLayers(bool Enhanced, int Offset, bool Blocker = false) const
		{
			EXPECT_EQ(m_LayersBeforeGlow, Enhanced ? 2 : -1);
			EXPECT_EQ(!m_vQuads.empty(), Enhanced);
			ASSERT_EQ(m_vLayers.size(), 2u);
			for(const auto &Layer : m_vLayers)
			{
				EXPECT_EQ(Layer.m_Blocker, Blocker);
				EXPECT_FALSE(Layer.m_Additive);
				EXPECT_EQ(Layer.m_Container, 7);
				EXPECT_EQ(Layer.m_Offset, Offset);
			}
		}

		void BlendAdditive() override
		{
			EXPECT_EQ(m_LayersBeforeGlow, -1);
			m_LayersBeforeGlow = static_cast<int>(m_vLayers.size());
			CLaserGraphics::BlendAdditive();
		}
		void TextureSet(CTextureHandle Texture) override { m_Texture = Texture.Id(); }
		void QuadsSetRotation(float Angle) override { m_Rotation = Angle; }
		void RenderQuadContainerEx(int Container, int Offset, int Count, float X, float Y, float ScaleX, float ScaleY) override
		{
			EXPECT_EQ(Count, 1);
			EXPECT_EQ(ScaleX, ScaleY);
			m_vLayers.push_back({Container, Offset, m_Texture, true, m_Additive, m_aColors[0], {{vec2(X, Y), ScaleX, m_Rotation}}});
		}
		void RenderQuadContainerAsSprite(int Container, int Offset, float X, float Y, float ScaleX, float ScaleY) override
		{
			EXPECT_EQ(ScaleX, ScaleY);
			m_vLayers.push_back({Container, Offset, m_Texture, false, m_Additive, m_aColors[0], {{vec2(X, Y), ScaleX, m_Rotation}}});
		}
		void RenderQuadContainerAsSpriteMultiple(int Container, int Offset, int Count, SRenderSpriteInfo *pInfo) override
		{
			m_vLayers.push_back({Container, Offset, m_Texture, false, m_Additive, m_aColors[0], {pInfo, pInfo + Count}});
		}
	};

	constexpr ColorRGBA LASER_OUTER(0.85f, 0.35f, 0.2f, 0.55f);
	constexpr ColorRGBA LASER_INNER(0.35f, 0.85f, 0.5f, 0.65f);
}

TEST(QmLaserGraphics, RoundCapsKeepSixteenSectorsPerEndpointInOneColorBatch)
{
	const vec2 From(-23.0f, 17.0f);
	const vec2 To(73.0f, -29.0f);
	const ColorRGBA Color(0.2f, 0.45f, 0.7f, 0.6f);
	for(const float Radius : {7.0f, 2.5f, 0.0f})
	{
		SCOPED_TRACE(Radius);
		const float Chord = 2.0f * Radius * std::sin(pi / 16.0f);
		CLaserGraphics Graphics;
		qm_laser::DrawRoundCaps(Graphics, From, To, Radius, Color);
		EXPECT_EQ(Graphics.m_Batches, 1);
		EXPECT_EQ(Graphics.m_aColors[0], Color);
		ASSERT_EQ(Graphics.m_vFreeforms.size(), 16u);
		for(size_t End = 0; End < 2; ++End)
		{
			const vec2 Center = End == 0 ? From : To;
			vec2 Previous = Center + vec2(Radius, 0.0f);
			for(size_t i = 0; i < 8; ++i)
			{
				const auto &Fan = Graphics.m_vFreeforms[End * 8 + i];
				EXPECT_EQ(vec2(Fan.m_X0, Fan.m_Y0), Center);
				EXPECT_EQ(vec2(Fan.m_X1, Fan.m_Y1), Previous);
				const vec2 Middle(Fan.m_X3, Fan.m_Y3);
				const vec2 Next(Fan.m_X2, Fan.m_Y2);
				EXPECT_NEAR(distance(Middle, Center), Radius, 0.0001f);
				EXPECT_NEAR(distance(Next, Center), Radius, 0.0001f);
				EXPECT_NEAR(distance(Previous, Middle), Chord, 0.0001f);
				EXPECT_NEAR(distance(Middle, Next), Chord, 0.0001f);
				if(i == 1)
					EXPECT_NEAR(Next.y, Center.y + Radius, 0.00001f);
				Previous = Next;
			}
			EXPECT_LT(distance(Previous, Center + vec2(Radius, 0.0f)), 0.00001f);
		}
	}
}

TEST(QmLaserGraphics, DraggerKeepsPulleyBeforeOrbsAndReusesTheirPoseForBothLayers)
{
	const vec2 From(63, -118);
	const ColorRGBA Outer(0.2f, 0.4f, 0.1f, 0.7f);
	const ColorRGBA Inner(0.7f, 0.8f, 0.4f, 0.9f);
	for(const bool DrawPulley : {true, false})
	{
		CEndpointGraphics Graphics;
		qm_laser::DrawDraggerHead(Graphics, 7, 15, From, DrawPulley, -90.0f, Outer, Inner);
		ASSERT_EQ(Graphics.m_vLayers.size(), 2u);
		const size_t FirstOrb = DrawPulley ? 1 : 0;
		const std::array<vec2, 3> aOffsets{vec2(0, -10), vec2(8.660254f, 5), vec2(-8.660254f, 5)};
		for(size_t i = 0; i < Graphics.m_vLayers.size(); ++i)
		{
			const auto &Layer = Graphics.m_vLayers[i];
			EXPECT_EQ(Layer.m_Container, 7);
			EXPECT_EQ(Layer.m_Offset, 15);
			EXPECT_EQ(Layer.m_Color, i == 0 ? Outer : Inner);
			ASSERT_EQ(Layer.m_vSprites.size(), FirstOrb + 3);
			if(DrawPulley)
			{
				const auto &Pulley = Layer.m_vSprites.front();
				EXPECT_EQ(Pulley.m_Pos, From);
				EXPECT_FLOAT_EQ(Pulley.m_Scale, i == 0 ? 1.0f : 0.8f);
				EXPECT_FLOAT_EQ(Pulley.m_Rotation, 0.0f);
			}
			for(size_t j = 0; j < aOffsets.size(); ++j)
			{
				const auto &Orb = Layer.m_vSprites[FirstOrb + j];
				EXPECT_NEAR(Orb.m_Pos.x, From.x + aOffsets[j].x, 0.0001f);
				EXPECT_NEAR(Orb.m_Pos.y, From.y + aOffsets[j].y, 0.0001f);
				EXPECT_FLOAT_EQ(Orb.m_Scale, i == 0 ? 0.75f : 0.55f);
				EXPECT_FLOAT_EQ(Orb.m_Rotation, -90.0f + static_cast<float>(j) * (2.0f * pi / 3.0f));
			}
		}
		EXPECT_FLOAT_EQ(Graphics.m_Rotation, Graphics.m_vLayers.back().m_vSprites.back().m_Rotation);
	}
}

TEST(QmLaserGraphics, DoorPlacesOnlyTwoUntexturedBlockersAtTheEndBeforeGlow)
{
	const vec2 End(43, -71);
	for(const bool Enhanced : {false, true})
		for(const vec2 From : {vec2(21, 18), End})
		{
			CEndpointGraphics Graphics;
			ASSERT_NO_FATAL_FAILURE(Graphics.Draw({From, End, LASER_OUTER, LASER_INNER, 4.0f, LASERTYPE_DOOR}, Enhanced));
			ASSERT_NO_FATAL_FAILURE(Graphics.ExpectEntityLayers(Enhanced, 14, true));
			for(size_t i = 0; i < 2; ++i)
			{
				const auto &Layer = Graphics.m_vLayers[i];
				EXPECT_EQ(Layer.m_Texture, -1);
				EXPECT_EQ(Layer.m_Color, i == 0 ? LASER_OUTER : LASER_INNER);
				ASSERT_EQ(Layer.m_vSprites.size(), 1u);
				const auto &Blocker = Layer.m_vSprites[0];
				EXPECT_EQ(Blocker.m_Pos, End - (i == 0 ? vec2(8, 8) : vec2(6, 6)));
				EXPECT_FLOAT_EQ(Blocker.m_Scale, i == 0 ? 1.0f : 0.75f);
				EXPECT_FLOAT_EQ(Blocker.m_Rotation, 0.0f);
			}
		}
}

TEST(QmLaserGraphics, DraggerUsesOnlyPulleyTextureAtStartAndOmitsCenterWhenCoincident)
{
	const vec2 From(43, -71);
	for(const bool Enhanced : {false, true})
		for(const vec2 End : {vec2(-8, 18), vec2(43, -70.995f), From})
		{
			CEndpointGraphics Graphics;
			ASSERT_NO_FATAL_FAILURE(Graphics.Draw({From, End, LASER_OUTER, LASER_INNER, 0.0f, LASERTYPE_DRAGGER}, Enhanced));
			ASSERT_NO_FATAL_FAILURE(Graphics.ExpectEntityLayers(Enhanced, 15));
			for(size_t i = 0; i < 2; ++i)
			{
				const auto &Layer = Graphics.m_vLayers[i];
				EXPECT_EQ(Layer.m_Texture, 40);
				EXPECT_EQ(Layer.m_Color, i == 0 ? LASER_OUTER : LASER_INNER);
				ASSERT_EQ(Layer.m_vSprites.size(), End == From ? 3u : 4u);
				if(End != From)
					EXPECT_EQ(Layer.m_vSprites[0].m_Pos, From);
				EXPECT_EQ(Layer.m_vSprites[End == From ? 0 : 1].m_Pos, From + vec2(10, 0));
			}
		}
}

TEST(QmLaserGraphics, FreezeDrawsPulsingHectagonAndSnowflakeAtEndBeforeGlow)
{
	const vec2 From(43, -71);
	for(const bool Enhanced : {false, true})
		for(const vec2 End : {vec2(43, 18), vec2(43, -70.995f), From})
		{
			CEndpointGraphics Graphics;
			ASSERT_NO_FATAL_FAILURE(Graphics.Draw({From, End, LASER_OUTER, LASER_INNER, pi, LASERTYPE_FREEZE}, Enhanced));
			ASSERT_NO_FATAL_FAILURE(Graphics.ExpectEntityLayers(Enhanced, 16));
			for(size_t i = 0; i < 2; ++i)
			{
				const auto &Layer = Graphics.m_vLayers[i];
				EXPECT_EQ(Layer.m_Texture, i == 0 ? 41 : 42);
				EXPECT_EQ(Layer.m_Color, i == 0 ? LASER_OUTER : ColorRGBA(1, 1, 1, LASER_INNER.a));
				ASSERT_EQ(Layer.m_vSprites.size(), 1u);
				EXPECT_EQ(Layer.m_vSprites[0].m_Pos, End);
				EXPECT_FLOAT_EQ(Layer.m_vSprites[0].m_Rotation, End == From ? 0.0f : pi / 2.0f);
				EXPECT_FLOAT_EQ(Layer.m_vSprites[0].m_Scale, i == 0 ? 1.56f : 1.3f);
			}
		}
}

TEST(QmLaserGraphics, WeaponsDrawOnlyTheSelectedSplatAfterGlow)
{
	const vec2 End(43, -71);
	const auto Palette = qm_laser::DeriveOpticalPalette(LASER_OUTER, LASER_INNER);
	struct SFrame
	{
		vec2 m_From;
		float m_Tick;
		int m_Index;
		float m_Rotation;
	};
	const SFrame aFrames[] = {{End, 0.5f, 0, 0.0f}, {vec2(21, 18), 4.5f, 1, 4.0f}, {vec2(-18, 52), -1.75f, 2, -1.0f}};
	for(const int Type : {LASERTYPE_RIFLE, LASERTYPE_SHOTGUN})
		for(const bool Enhanced : {false, true})
			for(const auto &Frame : aFrames)
			{
				SCOPED_TRACE(Frame.m_Tick);
				CEndpointGraphics Graphics;
				ASSERT_NO_FATAL_FAILURE(Graphics.Draw({Frame.m_From, End, LASER_OUTER, LASER_INNER, Frame.m_Tick, Type}, Enhanced));
				EXPECT_EQ(Graphics.m_LayersBeforeGlow, Enhanced ? 0 : -1);
				EXPECT_EQ(!Graphics.m_vQuads.empty(), Enhanced);
				ASSERT_EQ(Graphics.m_vLayers.size(), 2u);
				for(size_t i = 0; i < 2; ++i)
				{
					const auto &Layer = Graphics.m_vLayers[i];
					EXPECT_FALSE(Layer.m_Blocker);
					EXPECT_EQ(Layer.m_Additive, Enhanced);
					EXPECT_EQ(Layer.m_Container, 7);
					EXPECT_EQ(Layer.m_Offset, 21 + Frame.m_Index);
					EXPECT_EQ(Layer.m_Texture, 50 + Frame.m_Index);
					if(Enhanced)
						EXPECT_EQ(Layer.m_Color, i == 0 ? Palette.m_Halo.WithMultipliedAlpha(0.42f * 0.75f) : Palette.m_HotCore.WithMultipliedAlpha(0.86f * 0.75f));
					else
						EXPECT_EQ(Layer.m_Color, i == 0 ? LASER_OUTER : LASER_INNER);
					ASSERT_EQ(Layer.m_vSprites.size(), 1u);
					EXPECT_EQ(Layer.m_vSprites[0].m_Pos, End);
					EXPECT_FLOAT_EQ(Layer.m_vSprites[0].m_Rotation, Frame.m_Rotation);
					EXPECT_FLOAT_EQ(Layer.m_vSprites[0].m_Scale, Enhanced ? (i == 0 ? 22.f / 24.f : 15.f / 24.f) : (i == 0 ? 1.0f : 20.f / 24.f));
				}
			}
}

TEST(QmLaserGraphics, TransparentEnhancementSkipsWeaponSplatButRetainsEntityLayers)
{
	for(const int Type : {LASERTYPE_RIFLE, LASERTYPE_DOOR, LASERTYPE_DRAGGER, LASERTYPE_FREEZE})
	{
		CEndpointGraphics Graphics;
		ASSERT_NO_FATAL_FAILURE(Graphics.Draw({vec2(17, 23), vec2(55, 42), LASER_OUTER, LASER_INNER, 3.0f, Type}, true, 0.0f));
		EXPECT_TRUE(Graphics.m_vQuads.empty());
		EXPECT_EQ(Graphics.m_vLayers.size(), Type == LASERTYPE_RIFLE ? 0u : 2u);
		EXPECT_EQ(Graphics.m_LayersBeforeGlow, Type == LASERTYPE_RIFLE ? 0 : 2);
	}
}

TEST(QmLaserGraphics, AdditiveStarHasTransparentTipsAtBothEndsOfEachRay)
{
	const vec2 Impact(12.0f, -23.0f);
	const ColorRGBA Outline(0.2f, 0.05f, 0.05f, 0.5f);
	const ColorRGBA Inner(1.0f, 0.6f, 0.2f, 0.75f);
	const auto Laser = qm_laser::PrepareLaser({Impact, Impact, Outline, Inner, 25.0f, LASERTYPE_RIFLE}, 4.0f, 50, 0.5f,
		{qm_laser::EStyle::OPTICAL, 0.0f, 1.0f, 1.0f, 1.0f, 0.4f, true});
	ASSERT_TRUE(Laser);

	CLaserGraphics Graphics;
	qm_laser::DrawLaserPass(Graphics, *Laser, qm_laser::EPass::ADDITIVE);
	EXPECT_TRUE(Graphics.m_Additive);
	ASSERT_EQ(Graphics.m_vQuads.size(), 2u);
	for(const auto &Quad : Graphics.m_vQuads)
	{
		for(const auto &Vertex : Quad)
		{
			if(distance(Vertex.m_Pos, Impact) > 2.0f)
				EXPECT_EQ(Vertex.m_Color.a, 0);
			else
				EXPECT_GT(Vertex.m_Color.a, 0);
		}
	}
}

TEST(QmLaserGraphics, BatchesPreserveContourOrderGradientsAndFinalColorAcrossStyles)
{
	using namespace qm_laser;
	for(const auto Style : {EStyle::OPTICAL, EStyle::PULSE, EStyle::PLASMA, EStyle::PRISM})
	{
		const auto Laser = PrepareLaser({vec2(-320, 20), vec2(700, -213), ColorRGBA(0.3f, 0.2f, 0.1f, 0.5f), ColorRGBA(0.9f, 0.8f, 0.7f, 0.75f), 18.0f, LASERTYPE_RIFLE},
			1.0f, 50, 0.9f,
			{Style, 1.0f, 1.0f, 0.8f, 1.0f, 0.4f, true});
		ASSERT_TRUE(Laser);
		for(const auto Pass : {EPass::NORMAL, EPass::ADDITIVE})
		{
			std::vector<SQuad> vGeometry;
			BuildLaserPass(*Laser, Pass, {&vGeometry, [](void *pContext, const SQuad &Quad) {
							     static_cast<std::vector<SQuad> *>(pContext)->push_back(Quad);
						     }});
			ASSERT_FALSE(vGeometry.empty());
			CLaserGraphics Graphics;
			Graphics.m_Additive = Pass == EPass::NORMAL;
			DrawLaserPass(Graphics, *Laser, Pass);
			EXPECT_EQ(Graphics.m_Additive, Pass == EPass::ADDITIVE);
			ASSERT_EQ(Graphics.m_vQuads.size(), vGeometry.size());
			EXPECT_LT(Graphics.m_Batches, static_cast<int>(vGeometry.size()));
			if(Pass == EPass::ADDITIVE && Style == EStyle::PLASMA)
				EXPECT_GT(Graphics.m_Batches, 1);
			EXPECT_EQ(Graphics.m_ColorChanges, 1);
			constexpr std::array<size_t, 4> aOrder{0, 1, 3, 2};
			constexpr std::array<vec2, 4> aTex{vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 1)};
			for(size_t i = 0; i < vGeometry.size(); ++i)
			{
				const auto &Expected = vGeometry[i];
				for(size_t j = 0; j < aOrder.size(); ++j)
				{
					const size_t Corner = aOrder[j];
					const auto &Vertex = Graphics.m_vQuads[i][j];
					const auto Color = Expected.m_Color.WithMultipliedAlpha(Expected.m_aAlphaFactors[Corner]);
					EXPECT_EQ(Vertex.m_Pos, Expected.m_aPositions[Corner]);
					EXPECT_EQ(Vertex.m_Tex, aTex[j]);
					EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Color));
					if(i + 1 == vGeometry.size())
						EXPECT_EQ(Graphics.m_aColors[Corner], Color);
				}
			}
		}
	}
}

TEST(QmLaserGraphics, EmptyBodyDoesNotSubmitVerticesOrOverrideColor)
{
	using namespace qm_laser;
	const auto Laser = PrepareLaser({vec2(0, 0), vec2(0, 0), ColorRGBA(1, 0, 0), ColorRGBA(1, 1, 1), 1.0f, LASERTYPE_RIFLE},
		0.0f, 50, 1.0f, {EStyle::OPTICAL, 1.0f, 1.0f, 1.0f, 1.0f, 0.4f, true});
	ASSERT_TRUE(Laser);
	CLaserGraphics Graphics;
	DrawLaserPass(Graphics, *Laser, EPass::NORMAL);
	EXPECT_EQ(Graphics.m_Batches, 0);
	EXPECT_EQ(Graphics.m_ColorChanges, 0);
}
