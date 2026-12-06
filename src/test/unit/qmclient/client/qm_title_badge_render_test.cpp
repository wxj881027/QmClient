#include <game/client/components/qmclient/qm_developer_badge.h>
#include <game/client/components/qmclient/qm_title_badge.h>
#include <game/client/components/qmclient/qm_title_badge_motion.h>
#include <game/client/components/qmclient/qm_title_style.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace
{
	// 仅替换纹理和 GPU 提交边界，资源生命周期、能力选择与 Logo 布局都使用生产实现。
	class CTitleBadgeGraphics final : public CIconBenchmarkGraphics
	{
		CTextureHandle m_Texture;

	public:
		struct STexture
		{
			int m_Id;
			std::string m_Path;
			int m_Flags;
		};
		struct SGeometryDraw
		{
			int m_Container;
			vec2 m_Position;
			vec2 m_Scale;
		};
		struct SDistanceDraw
		{
			int m_Texture;
			SRoundedRectSdfParams m_Params;
		};
		bool m_HasSdf = true;
		bool m_HasSdfTexture = true;
		std::string m_MissingPath;
		std::string m_LoadPath;
		std::vector<STexture> m_vTextures;
		std::vector<int> m_vUnloaded;
		std::vector<int> m_vCreatedContainers;
		std::vector<SGeometryDraw> m_vGeometryDraws;
		std::vector<SDistanceDraw> m_vDistanceDraws;
		std::vector<SRoundedRectSdfParams> m_vRoundedDraws;
		struct SQuad
		{
			std::array<vec2, 4> m_aPoints;
			std::array<ColorRGBA, 4> m_aColors;
			bool operator==(const SQuad &Other) const = default;
		};
		std::array<ColorRGBA, 4> m_aColors;
		std::vector<SQuad> m_vQuads;
		int m_LegacyRects = 0;
		float m_Zoom = 1.0f;
		uint32_t m_ResetVersion = 0;
		uint32_t GraphicsResourcesResetVersion() const override { return m_ResetVersion; }

		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = *pY0 = 0.0f;
			*pX1 = ScreenWidth() / m_Zoom;
			*pY1 = ScreenHeight() / m_Zoom;
		}
		int CreateQuadContainer(bool) override
		{
			const int Id = m_NextId++;
			m_Containers.emplace(Id, 0);
			m_vCreatedContainers.push_back(Id);
			return Id;
		}
		int QuadContainerAddQuads(int Id, const CFreeformItem *, int Num) override
		{
			const int Offset = m_Containers.at(Id);
			m_Containers.at(Id) += Num;
			return Offset;
		}
		void QuadContainerUpload(int Id) override
		{
			(void)m_Containers.at(Id);
			++m_Uploads;
		}
		void QuadContainerChangeAutomaticUpload(int, bool) override {}
		void DeleteQuadContainer(int &Id) override
		{
			EXPECT_EQ(m_Containers.erase(Id), 1u);
			Id = -1;
		}

		bool LoadPng(CImageInfo &Image, const char *pPath, int) override
		{
			m_LoadPath = pPath;
			if(m_MissingPath == pPath)
				return false;
			Image.m_Width = Image.m_Height = 1;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			Image.m_pData = static_cast<uint8_t *>(std::calloc(4, 1));
			return Image.m_pData != nullptr;
		}
		CTextureHandle LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pName) override
		{
			const auto Texture = CIconBenchmarkGraphics::LoadTextureRawMove(Image, Flags, pName);
			m_vTextures.push_back({Texture.Id(), m_LoadPath, Flags});
			return Texture;
		}
		void UnloadTexture(CTextureHandle *pTexture) override
		{
			EXPECT_TRUE(pTexture->IsValid());
			m_vUnloaded.push_back(pTexture->Id());
			pTexture->Invalidate();
		}
		void TextureSet(CTextureHandle Texture) override { m_Texture = Texture; }
		// 不重写 TextureClear：它在 IGraphics 里是非虚便捷函数（内部调本类已重写的
		// TextureSet），标 override 会编译失败，行为也完全一样。
		bool HasRoundedRectSdf() override { return m_HasSdf; }
		bool HasRoundedRectSdfTexture() override { return m_HasSdfTexture; }
		void RenderRoundedRectSdf(const SRoundedRectSdfParams &Params) override
		{
			if(Params.m_TextureParams0.x == ROUNDED_RECT_SDF_TEXTURE_DISTANCE)
				m_vDistanceDraws.push_back({m_Texture.Id(), Params});
			else
				m_vRoundedDraws.push_back(Params);
		}
		void DrawRect(float, float, float, float, ColorRGBA, int, float) override { ++m_LegacyRects; }
		void QuadsBegin() override {}
		void QuadsEnd() override {}
		void SetColor(ColorRGBA Color) override { m_aColors.fill(Color); }
		void SetColorVertex(const CColorVertex *pColors, size_t Num) override
		{
			for(size_t Index = 0; Index < Num; ++Index)
			{
				const auto &Color = pColors[Index];
				m_aColors[Color.m_Index] = ColorRGBA(Color.m_R, Color.m_G, Color.m_B, Color.m_A);
			}
		}
		void QuadsDrawFreeform(const CFreeformItem *pItems, int Num) override
		{
			for(int Index = 0; Index < Num; ++Index)
			{
				const auto &Item = pItems[Index];
				m_vQuads.push_back({{vec2(Item.m_X0, Item.m_Y0), vec2(Item.m_X1, Item.m_Y1),
							    vec2(Item.m_X2, Item.m_Y2), vec2(Item.m_X3, Item.m_Y3)},
					m_aColors});
			}
		}
		void RenderQuadContainerEx(int Id, int, int, float X, float Y, float ScaleX, float ScaleY) override
		{
			m_vGeometryDraws.push_back({Id, vec2(X, Y), vec2(ScaleX, ScaleY)});
		}
	};

	class CQmTitleBadgeRender : public testing::Test
	{
	protected:
		CTitleBadgeGraphics m_Graphics;
		CQmTitleBadge m_Badge;
		const CUIRect m_Rect{10, 20, 117, 24};

		void TearDown() override { m_Badge.Shutdown(&m_Graphics); }
	};
}

TEST_F(CQmTitleBadgeRender, DistanceLogoUsesItsOwnTextureWithoutColorMipmaps)
{
	m_Badge.Init(&m_Graphics);
	ASSERT_EQ(m_Graphics.m_vTextures.size(), 1u);
	const auto &Distance = m_Graphics.m_vTextures[0];
	EXPECT_EQ(Distance.m_Path, "qmclient/title_badges/logo_sdf.png");
	EXPECT_NE(Distance.m_Flags & IGraphics::TEXLOAD_NO_MIPMAPS, 0);
	m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
	ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vDistanceDraws[0].m_Texture, Distance.m_Id);
	for(const auto &Draw : m_Graphics.m_vGeometryDraws)
		EXPECT_NE(Draw.m_Container, m_Graphics.m_vCreatedContainers[0]);
}

TEST_F(CQmTitleBadgeRender, DistanceFieldPaddingKeepsTheOriginalLogoSizeAndPosition)
{
	m_Badge.Init(&m_Graphics);
	m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
	ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 1u);
	const auto &Params = m_Graphics.m_vDistanceDraws[0].m_Params;
	EXPECT_EQ(Params.m_Rect, vec4(16.45f, 23.25f, 17.5f, 17.5f));
	EXPECT_FLOAT_EQ(Params.m_TextureParams0.x, IGraphics::ROUNDED_RECT_SDF_TEXTURE_DISTANCE);
	// 原图左上角在外扩后的纹理中占 10%，映射回渲染矩形中的原始坐标。
	EXPECT_FLOAT_EQ(Params.m_Rect.x + Params.m_Rect.z * 0.1f, 18.2f);
	EXPECT_FLOAT_EQ(Params.m_Rect.y + Params.m_Rect.w * 0.1f, 25.0f);
	EXPECT_FLOAT_EQ(Params.m_TextureParams0.y * Params.m_Rect.z, 1.0f);
	EXPECT_FLOAT_EQ(Params.m_TextureParams0.z * Params.m_Rect.w, 1.0f);
	EXPECT_FLOAT_EQ(Params.m_TextureParams1.z, 4.0f / 20.0f);
}

TEST_F(CQmTitleBadgeRender, LogoColorAndFadeApplyOnceForBothStyles)
{
	m_Badge.Init(&m_Graphics);
	for(const auto Style : {EQmTitleBadgeStyle::MOON, EQmTitleBadgeStyle::SUN})
	{
		m_Graphics.m_vDistanceDraws.clear();
		const SQmTitleAppearance Appearance{Style, QmTitleBadgeDefaultColor(Style), 40};
		m_Badge.RenderSurface(&m_Graphics, m_Rect, Appearance, 0.5f, 0.0);
		ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 1u);
		const auto &Params = m_Graphics.m_vDistanceDraws[0].m_Params;
		const auto Icon = QmTitleBadgePalette(Appearance, 0.5f).m_Accent;
		EXPECT_EQ(Params.m_FillColor, vec4(Icon.r, Icon.g, Icon.b, Icon.a * 0.96f));
		EXPECT_FLOAT_EQ(Params.m_TextureParams1.y, 1.0f);
	}
}

TEST_F(CQmTitleBadgeRender, CameraScaleReusesTheLoadedLogoWithOneSubmission)
{
	m_Badge.Init(&m_Graphics);
	const auto Uploads = m_Graphics.m_Uploads;
	const auto Bytes = m_Graphics.m_UploadBytes;
	for(const float Zoom : {0.375f, 0.75f, 1.0f, 4.0f, 0.375f})
	{
		m_Graphics.m_Zoom = Zoom;
		m_Graphics.m_vDistanceDraws.clear();
		m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
		ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 1u);
		const auto &Rect = m_Graphics.m_vDistanceDraws[0].m_Params.m_Rect;
		EXPECT_FLOAT_EQ(Rect.z, 17.5f);
		EXPECT_FLOAT_EQ(Rect.w, 17.5f);
		EXPECT_FLOAT_EQ(m_Graphics.m_vDistanceDraws[0].m_Params.m_Params.y, 1.0f / Zoom);
		EXPECT_EQ(m_Graphics.m_Uploads, Uploads);
		EXPECT_EQ(m_Graphics.m_UploadBytes, Bytes);
	}
}

TEST_F(CQmTitleBadgeRender, UnsupportedTexturePipelineKeepsTheExistingGeometry)
{
	m_Badge.Init(&m_Graphics);
	for(const bool HasSdf : {false, true})
	{
		m_Graphics.m_HasSdf = HasSdf;
		m_Graphics.m_HasSdfTexture = false;
		m_Graphics.m_vGeometryDraws.clear();
		m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
		EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
		ASSERT_FALSE(m_Graphics.m_vGeometryDraws.empty());
		const auto &Logo = m_Graphics.m_vGeometryDraws.back();
		EXPECT_EQ(Logo.m_Container, m_Graphics.m_vCreatedContainers[0]);
		EXPECT_EQ(Logo.m_Position, vec2(18.2f, 25.0f));
		EXPECT_EQ(Logo.m_Scale, vec2(0.875f, 0.875f));
	}
}

TEST_F(CQmTitleBadgeRender, MissingDistanceAssetKeepsTheExistingGeometry)
{
	m_Graphics.m_MissingPath = "qmclient/title_badges/logo_sdf.png";
	m_Badge.Init(&m_Graphics);
	m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
	ASSERT_FALSE(m_Graphics.m_vGeometryDraws.empty());
	EXPECT_EQ(m_Graphics.m_vGeometryDraws.back().m_Container, m_Graphics.m_vCreatedContainers[0]);
}

TEST_F(CQmTitleBadgeRender, DisabledOrTransparentBackdropsSubmitNoGeometry)
{
	m_Badge.Init(&m_Graphics);
	SQmTitleAppearance Transparent;
	Transparent.m_Opacity = 0;
	SQmTitleAppearance Disabled;
	Disabled.m_BackdropEnabled = false;
	m_Badge.RenderSurface(&m_Graphics, m_Rect, Transparent, 1.0f, 0.0);
	m_Badge.RenderSurface(&m_Graphics, m_Rect, Disabled, 1.0f, 0.0);
	m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 0.0f, 0.0);
	m_Badge.RenderSurface(&m_Graphics, {0, 0, 0, 24}, {}, 1.0f, 0.0);
	m_Badge.RenderSweepOverlay(&m_Graphics, m_Rect, Disabled, 1.0f, 1.0, 0);
	m_Badge.RenderSweepOverlay(&m_Graphics, m_Rect, Transparent, 1.0f, 1.0, 0);
	m_Badge.RenderSweepOverlay(&m_Graphics, m_Rect, {}, 0.0f, 1.0, 0);
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
	EXPECT_TRUE(m_Graphics.m_vGeometryDraws.empty());
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	EXPECT_EQ(m_Graphics.m_LegacyRects, 0);
}

TEST_F(CQmTitleBadgeRender, SmallPillFadesAcrossTheSamePhysicalPixelAtDifferentZoomLevels)
{
	const CUIRect Rect{10.25f, 20.25f, 54.0f, 12.0f};
	SQmTitleAppearance Appearance;
	Appearance.m_ShowLogo = false;
	for(const float Zoom : {2.0f, 4.0f})
	{
		m_Graphics.m_Zoom = Zoom;
		m_Graphics.m_vQuads.clear();
		m_Badge.RenderSurface(&m_Graphics, Rect, Appearance, 1.0f, 0.0);
		float FadedExtent = 0.0f;
		for(const auto &Quad : m_Graphics.m_vQuads)
		{
			bool Visible = false;
			float Top = 0.0f;
			for(size_t Index = 0; Index < Quad.m_aPoints.size(); ++Index)
			{
				const auto Point = Quad.m_aPoints[Index];
				const auto Alpha = Quad.m_aColors[Index].a;
				Visible |= Alpha > 0.0f;
				if(Alpha == 0.0f && Point.x >= Rect.x + Rect.h * 0.5f && Point.x <= Rect.x + Rect.w - Rect.h * 0.5f)
					Top = std::max(Top, (Rect.y - Point.y) * Zoom);
			}
			if(Visible)
				FadedExtent = std::max(FadedExtent, Top);
		}
		EXPECT_NEAR(FadedExtent, 0.5f, 0.0001f);
	}
}

TEST_F(CQmTitleBadgeRender, OpenBackdropsUseDistinctFeatheredGeometryAndCanHideTheLogo)
{
	m_Badge.Init(&m_Graphics);
	SQmTitleAppearance Appearance;
	Appearance.m_ShowLogo = false;
	m_Badge.RenderSurface(&m_Graphics, m_Rect, Appearance, 1.0f, 0.0);
	auto Previous = m_Graphics.m_vQuads;
	ASSERT_FALSE(Previous.empty());
	for(const auto Shape : {EQmTitleBackdropShape::AURA, EQmTitleBackdropShape::HORIZON})
	{
		m_Graphics.m_vQuads.clear();
		Appearance.m_BackdropShape = Shape;
		m_Badge.RenderSurface(&m_Graphics, m_Rect, Appearance, 1.0f, 0.0);
		ASSERT_FALSE(m_Graphics.m_vQuads.empty());
		EXPECT_NE(Previous, m_Graphics.m_vQuads);
		bool VisibleOutside = false;
		bool TransparentOutside = false;
		for(const auto &Quad : m_Graphics.m_vQuads)
		{
			for(size_t Index = 0; Index < Quad.m_aPoints.size(); ++Index)
			{
				const auto P = Quad.m_aPoints[Index] - vec2(m_Rect.x, m_Rect.y);
				if(P.x < 0.0f || P.x > m_Rect.w || P.y < 0.0f || P.y > m_Rect.h)
				{
					VisibleOutside |= Quad.m_aColors[Index].a > 0.0f;
					TransparentOutside |= Quad.m_aColors[Index].a == 0.0f;
				}
			}
		}
		EXPECT_TRUE(VisibleOutside);
		EXPECT_TRUE(TransparentOutside);
		Previous = m_Graphics.m_vQuads;
	}
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
	EXPECT_TRUE(m_Graphics.m_vGeometryDraws.empty());
}

TEST_F(CQmTitleBadgeRender, EveryCelestialBodyMovesAndClosesOnTheSynchronizedClock)
{
	std::vector<CTitleBadgeGraphics::SQuad> PreviousTheme;
	for(size_t Index = 0; Index < QM_TITLE_BADGE_THEMES.size(); ++Index)
	{
		SCOPED_TRACE(QM_TITLE_BADGE_THEMES[Index].m_pId);
		SQmTitleAppearance Appearance{static_cast<EQmTitleBadgeStyle>(Index), 0x808080, 45};
		Appearance.m_ShowLogo = false;
		const auto Frame = [&](double Time) {
			m_Graphics.m_vQuads.clear();
			m_Badge.RenderSurface(&m_Graphics, m_Rect, Appearance, 0.5f, QmTitleAnimationTime(Time, 0.0, false));
			return m_Graphics.m_vQuads;
		};
		const auto First = Frame(0.0);
		ASSERT_FALSE(First.empty());
		EXPECT_NE(First, PreviousTheme);
		EXPECT_NE(First, Frame(0.25));
		EXPECT_EQ(First, Frame(3600.0));
		for(const auto &Quad : First)
		{
			for(const auto &Color : Quad.m_aColors)
			{
				EXPECT_GE(Color.a, 0.0f);
				EXPECT_LE(Color.a, 0.225f + 0.00001f);
			}
		}
		PreviousTheme = First;
	}
}

TEST(QmTitleSweep, RandomIntervalsAlsoFitAcrossTheCycleBoundary)
{
	EXPECT_DOUBLE_EQ(QmTitleSweepSchedule(0).m_aStarts[0], 0.6);
	for(const uint32_t Seed : {0u, 1u, 17u, 63u, 128u, 0xffffffffu})
	{
		const auto Schedule = QmTitleSweepSchedule(Seed);
		ASSERT_GT(Schedule.m_Count, 1u);
		for(size_t Index = 0; Index < Schedule.m_Count; ++Index)
		{
			const double Start = Schedule.m_aStarts[Index];
			const double Next = Index + 1 < Schedule.m_Count ? Schedule.m_aStarts[Index + 1] : Schedule.m_aStarts[0] + QM_TITLE_SWEEP_CYCLE_SEC;
			const double Rest = Next - Start - QM_TITLE_SWEEP_DURATION_SEC;
			EXPECT_GE(Rest, 1.8 - 0.00001);
			EXPECT_LE(Rest, 6.8 + 0.00001);
			const double Sample = Start + 0.39;
			EXPECT_NEAR(QmTitleSweepProgress(Sample, Seed), 0.5, 0.00001);
			EXPECT_NEAR(QmTitleSweepProgress(Sample + 3600.0, Seed), 0.5, 0.00001);
			EXPECT_NEAR(QmTitleSweepProgress(Sample - 240.0, Seed), 0.5, 0.00001);
			EXPECT_EQ(QmTitleSweepProgress(Start + 0.9, Seed), -1.0);
		}
	}
	EXPECT_NE(QmTitleSweepSchedule(1).m_aStarts, QmTitleSweepSchedule(2).m_aStarts);
}

TEST_F(CQmTitleBadgeRender, PillSweepIsClippedAndOpenSweepsFeatherPastTheCapsule)
{
	size_t AuraQuadCount = 0;
	for(const auto Shape : {EQmTitleBackdropShape::PILL, EQmTitleBackdropShape::AURA, EQmTitleBackdropShape::HORIZON})
	{
		SQmTitleAppearance Appearance;
		Appearance.m_BackdropShape = Shape;
		m_Graphics.m_vQuads.clear();
		m_Badge.RenderSweepOverlay(&m_Graphics, m_Rect, Appearance, 0.5f, 0.99, 0);
		ASSERT_FALSE(m_Graphics.m_vQuads.empty());
		bool HitTextArea = false;
		bool FeatherOutside = false;
		for(const auto &Quad : m_Graphics.m_vQuads)
		{
			for(size_t Index = 0; Index < Quad.m_aPoints.size(); ++Index)
			{
				const auto P = Quad.m_aPoints[Index] - vec2(m_Rect.x, m_Rect.y);
				const float Dx = P.x - std::clamp(P.x, 12.0f, m_Rect.w - 12.0f);
				const bool Outside = Dx * Dx + (P.y - 12.0f) * (P.y - 12.0f) > 144.01f;
				const float Alpha = Quad.m_aColors[Index].a;
				if(Shape == EQmTitleBackdropShape::PILL)
					EXPECT_FALSE(Outside);
				FeatherOutside |= Outside && Alpha == 0.0f;
				EXPECT_LE(Alpha, 0.5f);
				HitTextArea |= P.x >= 26.5f && P.x <= m_Rect.w - 27.5f && Alpha > 0.0f;
			}
		}
		EXPECT_TRUE(HitTextArea);
		if(Shape != EQmTitleBackdropShape::PILL)
			EXPECT_TRUE(FeatherOutside);
		if(Shape == EQmTitleBackdropShape::AURA)
			AuraQuadCount = m_Graphics.m_vQuads.size();
		if(Shape == EQmTitleBackdropShape::HORIZON)
			EXPECT_GT(m_Graphics.m_vQuads.size(), AuraQuadCount);
	}
}

TEST_F(CQmTitleBadgeRender, DeviceResetFallsBackToGeometryUntilResourcesAreInitializedAgain)
{
	m_Badge.Init(&m_Graphics);
	// 设备旧容器已丢失，生产几何组件应按新代际重新创建。
	m_Graphics.m_Containers.clear();
	++m_Graphics.m_ResetVersion;
	m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
	ASSERT_FALSE(m_Graphics.m_vGeometryDraws.empty());
	EXPECT_EQ(m_Graphics.m_vGeometryDraws.back().m_Container, m_Graphics.m_vCreatedContainers.back());
	m_Badge.Init(&m_Graphics);
	m_Badge.RenderSurface(&m_Graphics, m_Rect, {}, 1.0f, 0.0);
	EXPECT_EQ(m_Graphics.m_vDistanceDraws.size(), 1u);
}

TEST_F(CQmTitleBadgeRender, ReinitializationAndRepeatedShutdownReleaseEachTextureOnce)
{
	m_Badge.Init(&m_Graphics);
	m_Badge.Init(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_vUnloaded.size(), 1u);
	m_Badge.Shutdown(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_vUnloaded.size(), 2u);
	m_Badge.Shutdown(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_vUnloaded.size(), 2u);
	EXPECT_TRUE(m_Graphics.m_Containers.empty());
	for(size_t i = 0; i < m_Graphics.m_vUnloaded.size(); ++i)
		EXPECT_EQ(m_Graphics.m_vUnloaded[i], m_Graphics.m_vTextures[i].m_Id);
}

namespace
{
	class CQmDeveloperBadgeRender : public testing::Test
	{
	protected:
		CTitleBadgeGraphics m_Graphics;
		CQmTitleBadge m_Title;
		CQmDeveloperBadge m_Badge;
		const CUIRect m_Rect{10, 20, 91, 24};
		int m_CircuitContainer = -1;
		int m_LetteringContainer = -1;
		int m_LogoTexture = -1;

		void Init()
		{
			m_Title.Init(&m_Graphics);
			m_LogoTexture = m_Graphics.m_vTextures.back().m_Id;
			const auto FirstContainer = m_Graphics.m_vCreatedContainers.size();
			m_Badge.Init(&m_Graphics, m_Title);
			m_CircuitContainer = m_Graphics.m_vCreatedContainers[FirstContainer];
			m_LetteringContainer = m_Graphics.m_vCreatedContainers.back();
		}
		void Render(float Alpha = 1.0f)
		{
			// 本组只验证静态字形提交，光点轨迹由独立的运动测试负责。
			m_Badge.Render(&m_Graphics, m_Rect, Alpha, std::numeric_limits<double>::quiet_NaN());
		}
		void TearDown() override
		{
			m_Badge.Shutdown(&m_Graphics);
			m_Title.Shutdown(&m_Graphics);
		}
	};
}

TEST_F(CQmDeveloperBadgeRender, WordmarkAndCodeUseSeparateDistanceTexturesWithoutColorMipmaps)
{
	Init();
	ASSERT_EQ(m_Graphics.m_vTextures.size(), 3u);
	EXPECT_EQ(m_Graphics.m_vTextures[1].m_Path, "qmclient/title_badges/developer_wordmark_sdf.png");
	EXPECT_EQ(m_Graphics.m_vTextures[2].m_Path, "qmclient/title_badges/developer_code_sdf.png");
	for(size_t i = 1; i < m_Graphics.m_vTextures.size(); ++i)
		EXPECT_NE(m_Graphics.m_vTextures[i].m_Flags & IGraphics::TEXLOAD_NO_MIPMAPS, 0);
	Render(0.4f);
	ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 3u);
	const auto &Wordmark = m_Graphics.m_vDistanceDraws[0];
	const auto &Code = m_Graphics.m_vDistanceDraws[1];
	EXPECT_EQ(Wordmark.m_Texture, m_Graphics.m_vTextures[1].m_Id);
	EXPECT_EQ(Code.m_Texture, m_Graphics.m_vTextures[2].m_Id);
	const ColorRGBA WordmarkColor(0xd8fff5);
	const ColorRGBA CodeColor(0x8bdfcf);
	EXPECT_EQ(Wordmark.m_Params.m_FillColor, vec4(WordmarkColor.r, WordmarkColor.g, WordmarkColor.b, 0.4f));
	EXPECT_EQ(Code.m_Params.m_FillColor, vec4(CodeColor.r, CodeColor.g, CodeColor.b, 0.55f * 0.4f));
	// 正常管线只绘制电路线网格，文字回退网格不能与距离场叠加。
	ASSERT_EQ(m_Graphics.m_vGeometryDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vGeometryDraws[0].m_Container, m_CircuitContainer);
}

TEST_F(CQmDeveloperBadgeRender, FieldsKeepTheOriginalDesignCoordinates)
{
	Init();
	Render();
	ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 3u);
	const auto &Wordmark = m_Graphics.m_vDistanceDraws[0].m_Params;
	const auto &Code = m_Graphics.m_vDistanceDraws[1].m_Params;
	EXPECT_EQ(Wordmark.m_Rect, vec4(44, 16, 32, 32));
	EXPECT_EQ(Code.m_Rect, vec4(75, 22, 20, 20));
	EXPECT_FLOAT_EQ(Wordmark.m_TextureParams0.y * Wordmark.m_Rect.z, 1.0f);
	EXPECT_FLOAT_EQ(Wordmark.m_TextureParams0.z * Wordmark.m_Rect.w, 1.0f);
	EXPECT_FLOAT_EQ(Wordmark.m_TextureParams1.z, 4.0f / 32.0f);
	EXPECT_FLOAT_EQ(Code.m_TextureParams1.z, 4.0f / 20.0f);
}

TEST_F(CQmDeveloperBadgeRender, SmallDeveloperCapsuleUsesPhysicalAntialiasingWithLegacyFallback)
{
	Init();
	m_Graphics.m_Zoom = 0.375f;
	Render(0.4f);
	ASSERT_EQ(m_Graphics.m_vRoundedDraws.size(), 1u);
	const auto &Surface = m_Graphics.m_vRoundedDraws[0];
	EXPECT_FLOAT_EQ(Surface.m_Params.y, 1.0f / m_Graphics.m_Zoom);
	EXPECT_EQ(Surface.m_Rect, vec4(10, 20, 91, 24));
	EXPECT_FLOAT_EQ(Surface.m_FillColor.a, 0.4f);
	EXPECT_FLOAT_EQ(Surface.m_BorderColor.a, 0.4f);
	EXPECT_EQ(m_Graphics.m_LegacyRects, 0);

	m_Graphics.m_HasSdf = false;
	Render(0.4f);
	EXPECT_EQ(m_Graphics.m_vRoundedDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_LegacyRects, 2);
}

TEST_F(CQmDeveloperBadgeRender, CameraZoomReusesBothFieldsWithoutUploadsOrContainerRebuilds)
{
	Init();
	const auto Uploads = m_Graphics.m_Uploads;
	const auto Containers = m_Graphics.m_vCreatedContainers.size();
	for(const float Zoom : {0.375f, 0.75f, 1.0f, 4.0f, 0.375f})
	{
		m_Graphics.m_Zoom = Zoom;
		m_Graphics.m_vDistanceDraws.clear();
		Render();
		ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 3u);
		EXPECT_FLOAT_EQ(m_Graphics.m_vDistanceDraws[0].m_Params.m_Params.y, 1.0f / Zoom);
		EXPECT_FLOAT_EQ(m_Graphics.m_vDistanceDraws[1].m_Params.m_Params.y, 1.0f / Zoom);
		EXPECT_EQ(m_Graphics.m_Uploads, Uploads);
		EXPECT_EQ(m_Graphics.m_vTextures.size(), 3u);
		EXPECT_EQ(m_Graphics.m_vCreatedContainers.size(), Containers);
	}
}

TEST_F(CQmDeveloperBadgeRender, MissingEitherFieldFallsBackToTheCompleteLettering)
{
	for(const char *pMissing : {"qmclient/title_badges/developer_wordmark_sdf.png", "qmclient/title_badges/developer_code_sdf.png"})
	{
		SCOPED_TRACE(pMissing);
		m_Graphics.m_MissingPath = pMissing;
		Init();
		m_Graphics.m_vDistanceDraws.clear();
		m_Graphics.m_vGeometryDraws.clear();
		Render();
		// 仅剩共享兔子使用距离场，Dev 和代码符号整体回退。
		ASSERT_EQ(m_Graphics.m_vDistanceDraws.size(), 1u);
		EXPECT_EQ(m_Graphics.m_vDistanceDraws[0].m_Texture, m_LogoTexture);
		ASSERT_EQ(m_Graphics.m_vGeometryDraws.size(), 3u);
		EXPECT_EQ(m_Graphics.m_vGeometryDraws[1].m_Container, m_LetteringContainer);
		EXPECT_EQ(m_Graphics.m_vGeometryDraws[2].m_Container, m_LetteringContainer);
	}
}

TEST_F(CQmDeveloperBadgeRender, UnsupportedTexturePipelineKeepsBothOriginalGlyphLayers)
{
	Init();
	for(const bool HasSdf : {false, true})
	{
		m_Graphics.m_HasSdf = HasSdf;
		m_Graphics.m_HasSdfTexture = false;
		m_Graphics.m_vGeometryDraws.clear();
		Render();
		EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
		ASSERT_EQ(m_Graphics.m_vGeometryDraws.size(), 4u);
		EXPECT_EQ(m_Graphics.m_vGeometryDraws[1].m_Container, m_LetteringContainer);
		EXPECT_EQ(m_Graphics.m_vGeometryDraws[2].m_Container, m_LetteringContainer);
	}
}

TEST_F(CQmDeveloperBadgeRender, DeviceResetUsesGeometryUntilLetteringIsInitializedAgain)
{
	Init();
	m_Graphics.m_Containers.clear();
	++m_Graphics.m_ResetVersion;
	Render();
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
	EXPECT_EQ(m_Graphics.m_vGeometryDraws.size(), 4u);
	Init();
	m_Graphics.m_vDistanceDraws.clear();
	Render();
	EXPECT_EQ(m_Graphics.m_vDistanceDraws.size(), 3u);
}

TEST_F(CQmDeveloperBadgeRender, ReinitializationAndRepeatedShutdownReleaseBothFieldsOnce)
{
	Init();
	m_Badge.Init(&m_Graphics, m_Title);
	EXPECT_EQ(m_Graphics.m_vUnloaded.size(), 2u);
	m_Badge.Shutdown(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_vUnloaded.size(), 4u);
	m_Badge.Shutdown(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_vUnloaded.size(), 4u);
	EXPECT_FALSE(m_Badge.Available());
	m_Graphics.m_vDistanceDraws.clear();
	Render();
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
}

TEST_F(CQmDeveloperBadgeRender, InvisibleOrEmptyBadgesDoNotSubmitTheLettering)
{
	Init();
	Render(0.0f);
	m_Badge.Render(&m_Graphics, {0, 0, 0, 24}, 1.0f, 0.0);
	EXPECT_TRUE(m_Graphics.m_vDistanceDraws.empty());
	EXPECT_TRUE(m_Graphics.m_vGeometryDraws.empty());
}
