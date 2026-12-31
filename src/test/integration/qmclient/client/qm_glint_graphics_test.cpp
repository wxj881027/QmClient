#include <engine/shared/config.h>

#include <game/client/components/qmclient/qm_glint.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/skin7_refresh_test_engine.h>

#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>

namespace
{
	class CGlintGraphics : public CIconBenchmarkGraphics
	{
	public:
		using IGraphics::CreateTextureHandle;
		CScreenRect m_View{0, 0, 1920, 1080};
		uint32_t m_Generation = 0;
		unsigned m_Batches = 0;
		size_t m_QuadsAfterTrail = 0;
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_View.m_TopLeft.x;
			*pY0 = m_View.m_TopLeft.y;
			*pX1 = m_View.m_BottomRight.x;
			*pY1 = m_View.m_BottomRight.y;
		}
		void QuadsBegin() override { ++m_Batches; }
		void QuadsDrawTrail(const SMaterialTrail &Trail) override
		{
			IGraphics::QuadsDrawTrail(Trail);
			m_QuadsAfterTrail = m_vQuads.size();
		}
		CTextureHandle LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pName) override
		{
			const auto Handle = CIconBenchmarkGraphics::LoadTextureRawMove(Image, Flags, pName);
			return CreateTextureHandle(Handle.Id(), m_Generation);
		}
		bool IsTextureHandleAllocated(CTextureHandle Handle) const override
		{
			return Handle.IsValid() && Handle.Generation() == m_Generation;
		}
		int m_Unloads = 0, m_Reads = 0;
		ivec2 m_Sample{};
		bool m_Async = false;
		uint64_t m_Requested = 0, m_Ready = 0;
		mutable std::vector<uint64_t> m_vPolled;
		uint64_t RequestPixelSample(ivec2 Position) override
		{
			if(!m_Async)
				return 0;
			m_Sample = Position;
			return ++m_Requested;
		}
		bool ReadPixelSample(uint64_t Ticket, ColorRGBA &Color) const override
		{
			m_vPolled.push_back(Ticket);
			if(Ticket != m_Ready)
				return false;
			Color = ColorRGBA(1, 1, 1, 1);
			return true;
		}
		bool m_Fail = false;
		std::vector<unsigned char> m_vLastMask;
		std::vector<TQuadVertices> m_vQuads;
		void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override
		{
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
		int m_ThrowOnUnloadId = -1;
		void UnloadTexture(CTextureHandle *pHandle) override
		{
			if(pHandle->Id() == m_ThrowOnUnloadId)
				throw std::runtime_error("texture unload interrupted");
			++m_Unloads;
			pHandle->Invalidate();
		}
		bool m_AcceptMove = true;
		unsigned m_Moves = 0;
		bool TryLoadTextureRawMoveOwned(CImageInfo &Image, int Flags, const char *pName, SGraphicsUploadRelease &Release, CTextureHandle &Texture) override
		{
			if(!m_AcceptMove || m_Fail)
				return false;
			m_vLastMask.assign(Image.m_pData, Image.m_pData + Image.DataSize());
			++m_Moves;
			return CIconBenchmarkGraphics::TryLoadTextureRawMoveOwned(Image, Flags, pName, Release, Texture);
		}
		CTextureHandle LoadTextureRaw(const CImageInfo &Image, int Flags, const char *pName) override
		{
			if(m_Fail)
				return {};
			m_vLastMask.assign(Image.m_pData, Image.m_pData + Image.DataSize());
			const auto Handle = CIconBenchmarkGraphics::LoadTextureRaw(Image, Flags, pName);
			return CreateTextureHandle(Handle.Id(), m_Generation);
		}
		void ReadPixel(ivec2 Position, ColorRGBA *pColor) override
		{
			++m_Reads;
			m_Sample = Position;
			*pColor = ColorRGBA(1, 1, 1, 1);
		}
	};

	class QmGlintGraphics : public testing::Test
	{
	protected:
		std::unique_ptr<CConfig> m_pOld = std::make_unique<CConfig>(g_Config);
		CGlintGraphics m_Graphics;
		qm_glint::CSystem m_System;
		qm_glint::SPose m_Pose{vec2(100, 80), vec2(64, 32), 0, 1};
		qm_glint::SSource m_Source;
		void SetUp() override
		{
			m_Source.m_Width = m_Source.m_Height = 4;
			m_Source.m_vAlpha.assign(16, 255);
			m_Source.m_Colors = 1;
			m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
			g_Config.m_QmGlintGunEnabled = 1;
			g_Config.m_QmGlintGunStrength = 100;
			g_Config.m_QmGlintCursorStrength = 100;
			g_Config.m_QmGlintGunHollow = 1;
			g_Config.m_QmGlintGunMode = 2;
			g_Config.m_QmGlintGunFlow = 2;
			g_Config.m_QmGlintGunSpeed = 50;
			g_Config.m_QmGlintGunQuality = 1;
			g_Config.m_QmGlintGunOpacity = 100;
			g_Config.m_QmGlintGunWidth = 20;
		}
		void TearDown() override
		{
			m_System.Reset(&m_Graphics);
			g_Config = *m_pOld;
		}
	};
}

TEST_F(QmGlintGraphics, AnimationRecolorsTheSameTextureAndGeometryChangesRebuildIt)
{
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	ASSERT_FALSE(m_Graphics.m_vQuads.empty());
	const auto First = m_Graphics.m_vQuads.front()[0].m_Color;
	m_Graphics.m_vQuads.clear();
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
	const auto Next = m_Graphics.m_vQuads.front()[0].m_Color;
	EXPECT_TRUE(First.r != Next.r || First.g != Next.g || First.b != Next.b);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	g_Config.m_QmGlintGunWidth = 50;
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 3));
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, {});
	EXPECT_EQ(m_Graphics.m_Unloads, 2);
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 4));
}

TEST_F(QmGlintGraphics, PendingMaskIsClaimedAtFirstUseAndObsoleteSpritesAreCancelled)
{
	CSkin7RefreshTestEngine Engine;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	m_System.PumpMasks(&Engine, m_Graphics);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(m_Graphics.m_Moves, 1u);
	m_System.PumpMasks(&Engine, m_Graphics);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	m_System.PumpMasks(&Engine, m_Graphics);
	ASSERT_EQ(Engine.m_pAccepted->State(), IJob::STATE_QUEUED);
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, {});
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_ABORTED);
	m_System.PumpMasks(&Engine, m_Graphics);
	EXPECT_EQ(m_Graphics.m_Moves, 1u);
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
}

TEST_F(QmGlintGraphics, PreparedMaskMatchesSynchronousCopyUploadAndDoesNotCrossSettings)
{
	CJobPool Pool;
	Pool.Init(1);
	CSkin7RefreshTestEngine Engine;
	Engine.m_pPool = &Pool;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	m_System.PumpMasks(&Engine, m_Graphics);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	const auto Until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while(!Engine.m_pAccepted->Finished() && std::chrono::steady_clock::now() < Until)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	ASSERT_TRUE(Engine.m_pAccepted->Finished());
	ASSERT_EQ(Engine.m_pAccepted->State(), IJob::STATE_DONE);
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
	m_System.PumpMasks(&Engine, m_Graphics);
	const auto Ready = m_Graphics.m_vLastMask;
	ASSERT_FALSE(Ready.empty());
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(m_Graphics.m_Moves, 1u);

	Engine.m_Accept = false;
	m_Graphics.m_AcceptMove = false;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	m_System.PumpMasks(&Engine, m_Graphics);
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Moves, 1u);
	EXPECT_EQ(Ready, m_Graphics.m_vLastMask);

	Engine.m_Accept = true;
	Engine.m_pPool = nullptr;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	m_System.PumpMasks(&Engine, m_Graphics);
	g_Config.m_QmGlintGunWidth = 100;
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_ABORTED);
	EXPECT_NE(Ready, m_Graphics.m_vLastMask);
}

TEST_F(QmGlintGraphics, FailedUploadKeepsTheWeaponAndCanRecover)
{
	m_Graphics.m_Fail = true;
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	m_Graphics.m_Fail = false;
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
	m_System.Reset(nullptr);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 3));
}

TEST_F(QmGlintGraphics, ChangingWeaponPackKeepsShadowsOutAndUpdatesTheActualSilhouette)
{
	for(int x = 0; x < 4; ++x)
		m_Source.m_vAlpha[x] = 0;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	const auto Clean = m_Graphics.m_vLastMask;
	ASSERT_FALSE(Clean.empty());

	for(int x = 0; x < 4; ++x)
		m_Source.m_vAlpha[x] = 118;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
	EXPECT_EQ(m_Graphics.m_vLastMask, Clean);

	m_Source.m_vAlpha[1] = 255;
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 3));
	EXPECT_NE(m_Graphics.m_vLastMask, Clean);
	EXPECT_EQ(m_Graphics.m_Unloads, 2);
}

TEST_F(QmGlintGraphics, BlurWorksWithoutHighlightAndPreviewDoesNotSampleTheScreen)
{
	m_System.Replace(m_Graphics, qm_glint::CURSOR, 0, m_Source);
	g_Config.m_QmGlintCursorEnabled = 0;
	g_Config.m_QmGlintCursorAdaptive = 0;
	g_Config.m_QmGlintCursorBlur = 1;
	g_Config.m_QmGlintCursorExposure = 20;
	const auto Texture = m_Graphics.CreateTextureHandle(99);
	auto Draw = [&](double Time, bool Preview = false) { m_System.Pointer(m_Graphics, qm_glint::CURSOR, 0, Texture, m_Pose, Time, Preview); };
	Draw(1);
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	m_Pose.m_Center.x += 30;
	Draw(1.01);
	EXPECT_FALSE(m_Graphics.m_vQuads.empty());
	EXPECT_EQ(m_Graphics.m_Reads, 0);
	g_Config.m_QmGlintCursorBlur = 0;
	g_Config.m_QmGlintCursorAdaptive = 1;
	g_Config.m_QmGlintCursorRadius = 12;
	m_Pose.m_Size *= 2.0f;
	Draw(1.02, true);
	EXPECT_EQ(m_Graphics.m_Reads, 0);
	m_Pose.m_Size *= 0.5f;
	Draw(1.03);
	Draw(1.04);
	EXPECT_EQ(m_Graphics.m_Reads, 1);
	const ivec2 Point = m_Graphics.m_Sample;
	m_Pose.m_Size *= 2.0f;
	Draw(1.16, true);
	m_Pose.m_Size *= 0.5f;
	Draw(1.17);
	EXPECT_EQ(m_Graphics.m_Reads, 2);
	EXPECT_EQ(m_Graphics.m_Sample, Point);
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
}

TEST_F(QmGlintGraphics, LocalHookBlurWorksWithoutAnOutlineAndResetsOnOwnerChange)
{
	g_Config.m_QmGlintHookEnabled = 0;
	g_Config.m_QmGlintHookStrength = 100;
	g_Config.m_QmGlintHookBlur = 1;
	g_Config.m_QmGlintHookExposure = 20;
	auto Draw = [&](int Owner, double Time) {
		m_System.BeginFrame(Owner);
		m_System.DrawMoving(m_Graphics, qm_glint::HOOK, 0, m_Graphics.CreateTextureHandle(99), m_Pose, Time, ColorRGBA(1, 1, 1, 1));
	};
	Draw(1, 1);
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	m_Pose.m_Center.x += 20;
	Draw(1, 1.01);
	EXPECT_FALSE(m_Graphics.m_vQuads.empty());
	m_Graphics.m_vQuads.clear();
	m_Pose.m_Center.x += 20;
	Draw(2, 1.02);
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
}

TEST_F(QmGlintGraphics, AdaptiveCursorAcceptsLatestReadyFrameAndDropsReplacedMaterial)
{
	m_System.Replace(m_Graphics, qm_glint::CURSOR, 0, m_Source);
	g_Config.m_QmGlintCursorAdaptive = 1;
	g_Config.m_QmGlintCursorRadius = 12;
	m_Graphics.m_Async = true;
	const auto Texture = m_Graphics.CreateTextureHandle(99);
	auto Draw = [&](double Time, bool Preview = false) { m_System.Pointer(m_Graphics, qm_glint::CURSOR, 0, Texture, m_Pose, Time, Preview); };
	Draw(1);
	Draw(1.05, true);
	EXPECT_TRUE(m_Graphics.m_vPolled.empty());
	Draw(1.06);
	EXPECT_EQ(m_Graphics.m_Requested, 1u);
	Draw(1.11);
	EXPECT_EQ(m_Graphics.m_Requested, 2u);
	m_Graphics.m_Ready = 2;
	m_Graphics.m_vPolled.clear();
	Draw(1.12);
	Draw(1.13);
	EXPECT_EQ(m_Graphics.m_vPolled, std::vector<uint64_t>{2});
	Draw(1.22);
	EXPECT_EQ(m_Graphics.m_Requested, 3u);
	m_Graphics.m_Ready = 3;
	m_System.Replace(m_Graphics, qm_glint::CURSOR, 0, m_Source);
	Draw(1.23);
	EXPECT_EQ(m_Graphics.m_vPolled, std::vector<uint64_t>{2});
	EXPECT_EQ(m_Graphics.m_Reads, 0);
}

TEST_F(QmGlintGraphics, SharedParticleCoverageKeepsBothPalettesAndPreviewSamplesIndependent)
{
	auto Style = qm_glint::Style(g_Config, qm_glint::PARTICLES);
	qm_glint::ApplyPreset(Style, qm_glint::MATERIAL);
	Style.m_Enabled = 1;
	Style.m_Strength = 100;
	Style.m_Quality = 2;
	Style.m_Flow = 0;
	m_Source.m_aPalette[0] = ColorRGBA(1, 0, 0, 1);
	m_System.Replace(m_Graphics, qm_glint::PARTICLES, 0, m_Source);
	m_Source.m_aPalette[0] = ColorRGBA(0, 0, 1, 1);
	m_System.Replace(m_Graphics, qm_glint::PARTICLES, 1, m_Source);
	const auto Red = m_System.PrepareShell(m_Graphics, qm_glint::PARTICLES, 0, 1);
	const auto Blue = m_System.PrepareShell(m_Graphics, qm_glint::PARTICLES, 1, 1);
	ASSERT_FALSE(Red.m_Samples.m_Colors.empty());
	ASSERT_FALSE(Blue.m_Samples.m_Colors.empty());
	EXPECT_EQ(Red.m_Surface.m_Texture.Id(), Blue.m_Surface.m_Texture.Id());
	EXPECT_FLOAT_EQ(Red.m_Samples.m_Colors.front().r, 1.0f);
	EXPECT_FLOAT_EQ(Blue.m_Samples.m_Colors.front().b, 1.0f);

	const auto Preview = m_System.PrepareShell(m_Graphics, qm_glint::PARTICLES, 0, 2, true);
	EXPECT_EQ(Preview.m_Samples.m_Divisions, 16u);
	EXPECT_EQ(Red.m_Samples.m_Divisions, 4u);
	EXPECT_NE(Preview.m_Samples.m_Colors.data(), Red.m_Samples.m_Colors.data());
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);

	m_System.Replace(m_Graphics, qm_glint::PARTICLES, 0, {});
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	ASSERT_TRUE(m_System.PrepareShell(m_Graphics, qm_glint::PARTICLES, 1, 3).m_Surface.Valid(m_Graphics));
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	m_System.Replace(m_Graphics, qm_glint::PARTICLES, 1, {});
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
}

TEST_F(QmGlintGraphics, RemovingOneSlashFrameDoesNotCancelAnotherFramesWarmup)
{
	m_System.Reset(&m_Graphics);
	auto Settings = qm_glint::Style(g_Config, qm_glint::SLASH);
	Settings.m_Enabled = 1;
	Settings.m_Strength = 100;
	m_System.Replace(m_Graphics, qm_glint::SLASH, 0, m_Source);
	m_System.Replace(m_Graphics, qm_glint::SLASH, 1, m_Source);
	CSkin7RefreshTestEngine Engine;
	m_System.PumpMasks(&Engine, m_Graphics);
	ASSERT_EQ(Engine.m_Attempts, 1);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	const auto pShared = Engine.m_pAccepted;
	m_System.Replace(m_Graphics, qm_glint::SLASH, 0, {});
	EXPECT_EQ(pShared->State(), IJob::STATE_QUEUED);

	m_Source.m_vAlpha[0] = 0;
	m_System.Replace(m_Graphics, qm_glint::SLASH, 0, m_Source);
	m_System.PumpMasks(&Engine, m_Graphics);
	EXPECT_EQ(Engine.m_Attempts, 2);
	EXPECT_NE(Engine.m_pAccepted, pShared);
	m_System.Replace(m_Graphics, qm_glint::SLASH, 1, {});
	EXPECT_EQ(pShared->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_QUEUED);
	m_System.Reset(nullptr);
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
}

TEST_F(QmGlintGraphics, DisabledBloomIgnoresIntensityAndFailedReplacementKeepsOnlyTheOldKey)
{
	g_Config.m_QmGlintGunBloom = 0;
	g_Config.m_QmGlintGunIntensity = 10;
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	g_Config.m_QmGlintGunIntensity = 180;
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);

	g_Config.m_QmGlintGunBloom = 20;
	m_Graphics.m_Fail = true;
	m_Graphics.m_vQuads.clear();
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 3));
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	g_Config.m_QmGlintGunBloom = 0;
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 4));
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
}

TEST_F(QmGlintGraphics, NewDeviceReusingATextureNumberDoesNotReleaseTheNewMask)
{
	const auto First = m_System.PrepareShell(m_Graphics, qm_glint::GUN, 0, 1).m_Surface;
	ASSERT_TRUE(First.Valid(m_Graphics));
	++m_Graphics.m_Generation;
	m_Graphics.m_NextId = First.m_Texture.Id();
	const auto Second = m_System.PrepareShell(m_Graphics, qm_glint::GUN, 0, 2).m_Surface;
	ASSERT_TRUE(Second.Valid(m_Graphics));
	EXPECT_FALSE(First.Valid(m_Graphics));
	EXPECT_EQ(First.m_Texture.Id(), Second.m_Texture.Id());
	EXPECT_EQ(m_Graphics.m_Uploads, 2u);
	EXPECT_EQ(m_Graphics.m_Unloads, 0);
	m_System.Reset(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
}

TEST_F(QmGlintGraphics, OffscreenWeaponLeavesQueuedMaskForASecondView)
{
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	CSkin7RefreshTestEngine Engine;
	m_System.PumpMasks(&Engine, m_Graphics);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	m_Pose.m_Center.x = -1000;
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	EXPECT_EQ(m_Graphics.m_Uploads, 0u);
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_QUEUED);

	m_Graphics.m_View = CScreenRect(-1100, 0, 400, 240);
	EXPECT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	EXPECT_FALSE(m_Graphics.m_vQuads.empty());
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(Engine.m_pAccepted->State(), IJob::STATE_ABORTED);
}

TEST_F(QmGlintGraphics, NarrowSpriteGlowAndSweptTrailCanReachInsideWithoutTheirCenters)
{
	m_Source.m_Width = 1;
	m_Source.m_Height = 64;
	m_Source.m_vAlpha.assign(64, 255);
	m_System.Replace(m_Graphics, qm_glint::GUN, 0, m_Source);
	g_Config.m_QmGlintGunQuality = 2;
	g_Config.m_QmGlintGunBloom = 35;
	g_Config.m_QmGlintGunWidth = 100;
	m_Pose.m_Size = vec2(4, 64);
	m_Pose.m_Center.x = -80;
	ASSERT_TRUE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 1));
	ASSERT_FALSE(m_Graphics.m_vQuads.empty());
	m_Graphics.m_vQuads.clear();

	g_Config.m_QmGlintGunEnabled = 0;
	g_Config.m_QmGlintGunBlur = 1;
	m_Pose.m_Size = vec2(64, 32);
	const auto Texture = m_Graphics.CreateTextureHandle(99);
	m_System.Blur(m_Graphics, qm_glint::GUN, 0, Texture, m_Pose, {vec2(96, 0)}, ColorRGBA(1, 1, 1, 1));
	EXPECT_TRUE(m_Graphics.m_vQuads.empty());
	m_System.Blur(m_Graphics, qm_glint::GUN, 0, Texture, m_Pose, {vec2(-96, 0)}, ColorRGBA(1, 1, 1, 1));
	EXPECT_FALSE(m_Graphics.m_vQuads.empty());
}

TEST_F(QmGlintGraphics, HollowWeaponSubmitsItsTrailBeforeTheShellInOneBatch)
{
	g_Config.m_QmGlintGunBlur = 1;
	g_Config.m_QmGlintGunExposure = 20;
	const auto Texture = m_Graphics.CreateTextureHandle(99);
	m_System.BeginFrame(2);
	m_System.Track(qm_glint::GUN, m_Pose, 1.0);
	m_System.BeginFrame(2);
	m_Pose.m_Center.x += 22;
	ASSERT_TRUE(m_System.DrawMoving(m_Graphics, qm_glint::GUN, 0, Texture, m_Pose, 1.01, ColorRGBA(1, 1, 1, 1)));
	EXPECT_EQ(m_Graphics.m_Batches, 1u);
	EXPECT_EQ(m_Graphics.m_Uploads, 1u);
	EXPECT_EQ(m_Graphics.m_QuadsAfterTrail, 9u);
	EXPECT_GT(m_Graphics.m_vQuads.size(), m_Graphics.m_QuadsAfterTrail);
}

TEST_F(QmGlintGraphics, InterruptedResetDoesNotReattachReleasedVariantsToReusedSlots)
{
	auto Laser = qm_glint::Style(g_Config, qm_glint::LASER);
	Laser.m_Enabled = 1;
	Laser.m_Strength = 100;
	m_System.Replace(m_Graphics, qm_glint::LASER, 0, m_Source);
	const auto GunMask = m_System.PrepareShell(m_Graphics, qm_glint::GUN, 0, 1).m_Surface;
	const auto LaserMask = m_System.PrepareShell(m_Graphics, qm_glint::LASER, 0, 1).m_Surface;
	ASSERT_TRUE(GunMask.Valid(m_Graphics));
	ASSERT_TRUE(LaserMask.Valid(m_Graphics));
	ASSERT_NE(GunMask.m_Texture.Id(), LaserMask.m_Texture.Id());

	m_Graphics.m_ThrowOnUnloadId = LaserMask.m_Texture.Id();
	EXPECT_THROW(m_System.Reset(&m_Graphics), std::runtime_error);
	m_Graphics.m_ThrowOnUnloadId = -1;
	EXPECT_EQ(m_Graphics.m_Unloads, 1);
	m_System.Replace(m_Graphics, qm_glint::HOOK, 0, m_Source);
	EXPECT_FALSE(m_System.Draw(m_Graphics, qm_glint::GUN, 0, m_Pose, 2));
	m_System.Reset(&m_Graphics);
	EXPECT_EQ(m_Graphics.m_Unloads, 2);
}

TEST_F(QmGlintGraphics, MotionTracksAreIsolatedPerOwner)
{
	g_Config.m_QmGlintGunEnabled = 0;
	g_Config.m_QmGlintGunBlur = 1;
	g_Config.m_QmGlintGunExposure = 20;
	g_Config.m_QmGlintGunStrength = 100;
	const auto Texture = m_Graphics.CreateTextureHandle(99);
	auto Draw = [&](int Owner, vec2 Center, double Time) {
		m_System.DrawMoving(m_Graphics, qm_glint::GUN, 0, Texture, {Center, m_Pose.m_Size, 0, 1}, Time, ColorRGBA(1, 1, 1, 1), Owner);
	};
	m_System.BeginFrame(1);
	Draw(63, vec2(100, 80), 1.0);
	Draw(MAX_CLIENTS - 1, vec2(300, 80), 1.0);
	m_Graphics.m_vQuads.clear();

	m_System.BeginFrame(1);
	Draw(63, vec2(140, 80), 1.01);
	EXPECT_FALSE(m_Graphics.m_vQuads.empty());
	m_Graphics.m_vQuads.clear();

	Draw(MAX_CLIENTS - 1, vec2(340, 80), 1.01);
	EXPECT_FALSE(m_Graphics.m_vQuads.empty());
}
