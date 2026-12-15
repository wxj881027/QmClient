// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>
#include <game/client/components/system_media_controls.h>
#include <game/client/components/tclient/pet.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

TEST(QmHudMediaIslandLyrics, ActiveLyricsKeepTheIslandExpandedWithoutRepeatedMorphs)
{
	SHudMediaIslandExpansionState State;
	State = QmHudMediaIslandUpdateExpansion(State, true, true, false, 1000, 3000);
	EXPECT_TRUE(State.m_Expanded);
	EXPECT_TRUE(State.m_LyricsActive);
	EXPECT_EQ(State.m_ExpandUntilTick, 0);
	EXPECT_TRUE(State.m_StartCapsuleMorph);

	State.m_StartCapsuleMorph = false;
	State = QmHudMediaIslandUpdateExpansion(State, true, true, false, 100000, 3000);
	EXPECT_TRUE(State.m_Expanded);
	EXPECT_EQ(State.m_ExpandUntilTick, 0);
	EXPECT_FALSE(State.m_StartCapsuleMorph);
}

TEST(QmHudMediaIslandLyrics, TrackDetailsUseTheDeadlineUnlessAlwaysShown)
{
	EXPECT_TRUE(QmHudMediaIslandShouldShowTrackDetails(1000, 4000, false));
	EXPECT_FALSE(QmHudMediaIslandShouldShowTrackDetails(4000, 4000, false));
	EXPECT_FALSE(QmHudMediaIslandShouldShowTrackDetails(5000, 0, false));
	EXPECT_TRUE(QmHudMediaIslandShouldShowTrackDetails(4000, 4000, true));
	EXPECT_TRUE(QmHudMediaIslandShouldShowTrackDetails(5000, 0, true));
}

TEST(QmHudMediaIslandLyrics, LosingLyricsRestoresTheNormalAutoCollapseDeadline)
{
	SHudMediaIslandExpansionState State;
	State.m_Expanded = true;
	State.m_LyricsActive = true;
	State = QmHudMediaIslandUpdateExpansion(State, true, false, false, 1000, 3000);
	EXPECT_TRUE(State.m_Expanded);
	EXPECT_EQ(State.m_ExpandUntilTick, 4000);
	EXPECT_FALSE(State.m_StartCapsuleMorph);

	State = QmHudMediaIslandUpdateExpansion(State, true, false, false, 4000, 3000);
	EXPECT_FALSE(State.m_Expanded);
	EXPECT_EQ(State.m_ExpandUntilTick, 0);
	EXPECT_TRUE(State.m_StartCapsuleMorph);
}

TEST(QmHudMediaIslandLyrics, ShortLyricsNeverScroll)
{
	EXPECT_FLOAT_EQ(QmHudMediaIslandMarqueeOffset(80.0f, 100.0f, 0.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandMarqueeOffset(100.0f, 100.0f, 500.0f), 0.0f);
}

TEST(QmHudMediaIslandLyrics, LongLyricsPauseTravelAndReturnWithinTheViewport)
{
	constexpr float TextWidth = 200.0f;
	constexpr float ViewportWidth = 100.0f;
	constexpr float Speed = 50.0f;
	EXPECT_FLOAT_EQ(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 0.0f, Speed), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 1.2f, Speed), 0.0f);
	EXPECT_NEAR(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 2.2f, Speed), 50.0f, 0.001f);
	EXPECT_NEAR(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 3.2f, Speed), 100.0f, 0.001f);
	EXPECT_NEAR(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 4.2f, Speed), 100.0f, 0.001f);
	EXPECT_NEAR(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 5.2f, Speed), 50.0f, 0.001f);
	EXPECT_NEAR(QmHudMediaIslandMarqueeOffset(TextWidth, ViewportWidth, 6.2f, Speed), 0.0f, 0.001f);
}

TEST(QmHudMediaIslandLyrics, NewLineResetsTheMarqueeAtItsStartingPause)
{
	EXPECT_FALSE(QmHudMediaIslandShouldResetMarquee("same", "same"));
	EXPECT_TRUE(QmHudMediaIslandShouldResetMarquee("first", "second"));
	EXPECT_TRUE(QmHudMediaIslandShouldResetMarquee(nullptr, "line"));
	EXPECT_FLOAT_EQ(QmHudMediaIslandMarqueeOffset(200.0f, 100.0f, 0.0f), 0.0f);
}

TEST(QmHudMediaIslandRecording, AlphaBreathRepeatsEveryTwoPointFourSeconds)
{
	EXPECT_NEAR(QmHudRecordingDotAlpha(0.0), 0.95f, 0.00001f);
	EXPECT_NEAR(QmHudRecordingDotAlpha(0.6), 0.80f, 0.00001f);
	EXPECT_NEAR(QmHudRecordingDotAlpha(1.2), 0.65f, 0.00001f);
	EXPECT_NEAR(QmHudRecordingDotAlpha(1.8), 0.80f, 0.00001f);
	EXPECT_NEAR(QmHudRecordingDotAlpha(2.4), 0.95f, 0.00001f);
}

TEST(QmHudMediaIslandLyrics, EachSupportedHookEnablesUnifiedLyrics)
{
	CQmMusicSourceSelection Selection;
	size_t Count;
	const auto *pHooks = QmMusicHookRegistry(&Count);
	for(size_t i = 0; i < Count; ++i)
	{
		Selection.UpdateSession(pHooks[i].m_pAppId, true);
		const auto Enabled = Selection.Active(true);
		const auto Disabled = Selection.Active(false);
		EXPECT_EQ(Enabled, pHooks[i].m_Source);
		EXPECT_TRUE(SystemMediaControls::AnyMediaSourceEnabled(false, Enabled != EQmMusicSource::NONE));
		EXPECT_FALSE(SystemMediaControls::AnyMediaSourceEnabled(false, Disabled != EQmMusicSource::NONE));
		EXPECT_TRUE(SystemMediaControls::AnyMediaSourceEnabled(true, Disabled != EQmMusicSource::NONE));
	}
}

TEST(QmHudMediaIslandRecording, SdfDotIsAPlainCircleWithPixelFeather)
{
	const SHudMediaIslandSdfRenderState State = QmHudRecordingDotSdfState(vec2(20.0f, 30.0f), 6.0f, 0.7f, 0.5f);
	EXPECT_FLOAT_EQ(State.m_MainRect.x, 17.0f);
	EXPECT_FLOAT_EQ(State.m_MainRect.y, 27.0f);
	EXPECT_FLOAT_EQ(State.m_MainRect.w, 6.0f);
	EXPECT_FLOAT_EQ(State.m_MainRect.h, 6.0f);
	EXPECT_FLOAT_EQ(State.m_MainRadius, 3.0f);
	EXPECT_EQ(State.m_MainCorners, IGraphics::CORNER_ALL);
	EXPECT_FLOAT_EQ(State.m_BackgroundColor.r, 1.0f);
	EXPECT_FLOAT_EQ(State.m_BackgroundColor.g, 0.15f);
	EXPECT_FLOAT_EQ(State.m_BackgroundColor.b, 0.15f);
	EXPECT_FLOAT_EQ(State.m_BackgroundColor.a, 0.7f);
	EXPECT_EQ(State.m_ItemCount, 0);
	EXPECT_FALSE(State.m_HasRightCapsule);
	EXPECT_FLOAT_EQ(State.m_OuterShadowSize, 0.0f);
	EXPECT_FLOAT_EQ(State.m_OuterShadowOpacity, 0.0f);
	EXPECT_FLOAT_EQ(State.m_BackdropUv.z, 0.0f);
	EXPECT_LT(State.m_Rect.x, State.m_MainRect.x);

	IGraphics::SMediaIslandSdfParams Params;
	ASSERT_TRUE(QmHudMediaIslandBuildGpuSdfParams(State, Params));
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_MAIN_PARAMS].x, 3.0f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_METADATA].w, 0.5f);
	EXPECT_FLOAT_EQ(Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKGROUND].w, 0.7f);
}

TEST(QmHudMediaIslandWaveformClock, NormalPlaybackFollowsRealTime)
{
	SHudMediaIslandWaveformClock Clock;
	EXPECT_EQ(Clock.Update(1000, 9000, false), 1000);
	EXPECT_EQ(Clock.Update(1250, 9500, false), 1250);
}

TEST(QmHudMediaIslandWaveformClock, ExportFrameRatesIgnoreRenderingDuration)
{
	constexpr int64_t Frequency = 24000;
	constexpr int64_t StartTick = Frequency;
	for(const int Fps : {30, 60, 120, 240})
	{
		SCOPED_TRACE(Fps);
		for(const int64_t RenderTicksPerFrame : {20, 4000})
		{
			SCOPED_TRACE(RenderTicksPerFrame);
			SHudMediaIslandWaveformClock Clock;
			Clock.Update(StartTick, StartTick, true);
			int64_t WaveTick = StartTick;
			for(int Frame = 1; Frame <= Fps; ++Frame)
				WaveTick = Clock.Update(StartTick + Frame * RenderTicksPerFrame, StartTick + Frame * (Frequency / Fps), true);

			EXPECT_EQ(WaveTick - StartTick, Frequency);
			for(int Bar = 0; Bar < 7; ++Bar)
				EXPECT_FLOAT_EQ(QmHudMediaIslandWaveBarHeight(Bar, WaveTick / static_cast<float>(Frequency), 1.0f), QmHudMediaIslandWaveBarHeight(Bar, 2.0f, 1.0f));
		}
	}
}

TEST(QmHudMediaIslandWaveformClock, PausedExportDoesNotAdvanceWithRealTime)
{
	SHudMediaIslandWaveformClock Clock;
	const int64_t Before = Clock.Update(1000, 1000, true);
	const int64_t After = Clock.Update(9000, 1000, true);
	EXPECT_EQ(After, Before);
	for(int Bar = 0; Bar < 7; ++Bar)
		EXPECT_FLOAT_EQ(QmHudMediaIslandWaveBarHeight(Bar, Before / 1000.0f, 1.0f), QmHudMediaIslandWaveBarHeight(Bar, After / 1000.0f, 1.0f));
}

TEST(QmHudMediaIslandWaveformClock, SwitchingClockPreservesPhaseAndPausedBarSettling)
{
	for(const int64_t RealTickAfterExport : {2000, 9000})
	{
		SCOPED_TRACE(RealTickAfterExport);
		SHudMediaIslandWaveformClock Clock;
		EXPECT_EQ(Clock.Update(1000, 0, false), 1000);
		EXPECT_EQ(Clock.Update(1100, 5000, true), 1000);
		const int64_t SettleStart = Clock.Update(1200, 5100, true);
		const int64_t BeforeStop = Clock.Update(1300, 5500, true);
		EXPECT_EQ(BeforeStop, 1500);
		EXPECT_EQ(Clock.Update(RealTickAfterExport, 0, false), BeforeStop);
		const int64_t AfterStop = Clock.Update(RealTickAfterExport + 1000, 0, false);
		for(int Bar = 0; Bar < 7; ++Bar)
		{
			const float BeforeProgress = QmHudMediaIslandWaveBarSettleProgress(Bar, 7, (BeforeStop - SettleStart) / 1000.0f);
			const float AfterProgress = QmHudMediaIslandWaveBarSettleProgress(Bar, 7, (AfterStop - SettleStart) / 1000.0f);
			EXPECT_GE(AfterProgress, BeforeProgress);
			EXPECT_FLOAT_EQ(AfterProgress, 1.0f);
		}
		EXPECT_EQ(Clock.Update(RealTickAfterExport + 1100, 20000, true), AfterStop);
		EXPECT_EQ(Clock.Update(RealTickAfterExport + 1200, 20100, true), AfterStop + 100);
	}
}

TEST(QmHudMediaIslandWaveformClock, RewindingVideoClockKeepsTheAnimationMovingForward)
{
	SHudMediaIslandWaveformClock Clock;
	Clock.Update(1000, 5000, true);
	EXPECT_EQ(Clock.Update(1100, 5100, true), 5100);
	EXPECT_EQ(Clock.Update(1200, 2000, true), 5100);
	EXPECT_EQ(Clock.Update(1300, 2100, true), 5200);
}

TEST(QmHudMediaIslandWaveformClock, ResetDiscardsThePreviousClock)
{
	SHudMediaIslandWaveformClock Clock;
	Clock.Update(1000, 5000, true);
	Clock.Update(2000, 5500, true);
	Clock.Reset();
	EXPECT_EQ(Clock.Update(200, 0, false), 200);
}

TEST(QmHudMediaIslandWaveform, PlayingBarsVaryIndependentlyAndPausedBarsSettle)
{
	bool AnyChanged = false;
	for(int Bar = 0; Bar < 7; ++Bar)
	{
		const float First = QmHudMediaIslandWaveBarHeight(Bar, 1.0f, 1.0f);
		const float Next = QmHudMediaIslandWaveBarHeight(Bar, 1.1f, 1.0f);
		EXPECT_GE(First, 0.20f);
		EXPECT_LE(First, 1.0f);
		EXPECT_FLOAT_EQ(QmHudMediaIslandWaveBarHeight(Bar, 1.0f, 0.0f), 0.20f);
		EXPECT_FLOAT_EQ(QmHudMediaIslandWaveBarHeight(Bar, 1.0f, 0.5f), 0.20f + (First - 0.20f) * 0.5f);
		AnyChanged |= std::abs(First - Next) > 0.001f;
	}
	EXPECT_TRUE(AnyChanged);

	constexpr int SampleCount = 80;
	constexpr float SampleStep = 0.125f;
	for(int FirstBar = 0; FirstBar < 7; ++FirstBar)
	{
		for(int SecondBar = FirstBar + 1; SecondBar < 7; ++SecondBar)
		{
			double FirstSum = 0.0;
			double SecondSum = 0.0;
			double FirstSquaredSum = 0.0;
			double SecondSquaredSum = 0.0;
			double ProductSum = 0.0;
			for(int Sample = 0; Sample < SampleCount; ++Sample)
			{
				const float Time = Sample * SampleStep;
				const double First = QmHudMediaIslandWaveBarHeight(FirstBar, Time, 1.0f);
				const double Second = QmHudMediaIslandWaveBarHeight(SecondBar, Time, 1.0f);
				FirstSum += First;
				SecondSum += Second;
				FirstSquaredSum += First * First;
				SecondSquaredSum += Second * Second;
				ProductSum += First * Second;
			}

			const double Numerator = SampleCount * ProductSum - FirstSum * SecondSum;
			const double Denominator = std::sqrt(
				(SampleCount * FirstSquaredSum - FirstSum * FirstSum) *
				(SampleCount * SecondSquaredSum - SecondSum * SecondSum));
			ASSERT_GT(Denominator, 0.0);
			EXPECT_LT(std::abs(Numerator / Denominator), 0.20) << "bars " << FirstBar << " and " << SecondBar;
		}
	}
}

TEST(QmHudMediaIslandWaveform, StoppedBarsSettleFromOutsideIn)
{
	constexpr int BarCount = 7;
	constexpr float MidSettleTime = 0.40f;
	const float Outer = QmHudMediaIslandWaveBarSettleProgress(0, BarCount, MidSettleTime);
	const float NextOuter = QmHudMediaIslandWaveBarSettleProgress(1, BarCount, MidSettleTime);
	const float NextInner = QmHudMediaIslandWaveBarSettleProgress(2, BarCount, MidSettleTime);
	const float Center = QmHudMediaIslandWaveBarSettleProgress(3, BarCount, MidSettleTime);

	EXPECT_GT(Outer, NextOuter);
	EXPECT_GT(NextOuter, NextInner);
	EXPECT_GT(NextInner, Center);
	EXPECT_FLOAT_EQ(Outer, QmHudMediaIslandWaveBarSettleProgress(6, BarCount, MidSettleTime));
	EXPECT_FLOAT_EQ(NextOuter, QmHudMediaIslandWaveBarSettleProgress(5, BarCount, MidSettleTime));
	EXPECT_FLOAT_EQ(NextInner, QmHudMediaIslandWaveBarSettleProgress(4, BarCount, MidSettleTime));
	for(int Bar = 0; Bar < BarCount; ++Bar)
	{
		EXPECT_FLOAT_EQ(QmHudMediaIslandWaveBarSettleProgress(Bar, BarCount, -0.1f), 0.0f);
		EXPECT_FLOAT_EQ(QmHudMediaIslandWaveBarSettleProgress(Bar, BarCount, 0.9f), 1.0f);
	}
}

TEST(QmHudMediaIslandWaveform, SevenBarsDoNotRepeatAcrossMultiSecondOffsets)
{
	for(int OffsetMs = 800; OffsetMs <= 15000; OffsetMs += 10)
	{
		float LargestDifference = 0.0f;
		for(int Sample = 0; Sample < 8; ++Sample)
		{
			const float Time = Sample * 0.125f;
			for(int Bar = 0; Bar < 7; ++Bar)
				LargestDifference = std::max(LargestDifference, std::abs(QmHudMediaIslandWaveBarHeight(Bar, Time, 1.0f) -
											 QmHudMediaIslandWaveBarHeight(Bar, Time + OffsetMs * 0.001f, 1.0f)));
		}
		EXPECT_GT(LargestDifference, 0.02f) << OffsetMs;
	}
}

TEST(SystemMediaAlbumGradient, DualToneCoverRetainsBothHues)
{
	const uint8_t aPixels[] = {255, 0, 0, 255, 0, 0, 255, 255};
	const auto Gradient = SystemMediaControls::ExtractAlbumArtGradient(aPixels, 2, 1);
	ASSERT_TRUE(Gradient.m_Valid);
	EXPECT_GT(Gradient.m_aStops[0].r, Gradient.m_aStops[0].b);
	EXPECT_GT(Gradient.m_aStops[2].b, Gradient.m_aStops[2].r);
	for(const auto &Color : Gradient.m_aStops)
		EXPECT_GE(color_cast<ColorHSLA>(Color).l, 0.599f);
}

TEST(SystemMediaAlbumGradient, NeutralAndDarkCoversStayVisibleAndTransparentArtUsesFallback)
{
	for(uint8_t Gray : {0, 5, 128, 255})
	{
		const uint8_t aPixel[] = {Gray, Gray, Gray, 255};
		const auto Gradient = SystemMediaControls::ExtractAlbumArtGradient(aPixel, 1, 1);
		ASSERT_TRUE(Gradient.m_Valid);
		EXPECT_NEAR(Gradient.m_aStops[0].r, 0.68f, 0.001f);
		EXPECT_NEAR(Gradient.m_aStops[1].g, 0.80f, 0.001f);
		EXPECT_NEAR(Gradient.m_aStops[2].b, 0.92f, 0.001f);
	}
	const uint8_t aTransparent[] = {255, 255, 255, 0};
	EXPECT_FALSE(SystemMediaControls::ExtractAlbumArtGradient(aTransparent, 1, 1).m_Valid);
}

TEST(QmHudMediaIslandSpectator, InkMarginsMatchForOneToFourDigits)
{
	for(float CountWidth : {2.8f, 6.2f, 9.3f, 12.1f})
	{
		constexpr float CapsuleX = 31.5f;
		const auto LayoutFor = [&](float Width, float Alpha) {
			return QmHudMediaIslandSpectatorContentLayout(CapsuleX, Width, 11.2f, SpectatorSatellitePaddingX, 4.4f, 1.5f, CountWidth, Alpha);
		};
		const float TargetWidth = LayoutFor(0, 1).m_CapsuleWidth;
		const auto Layout = LayoutFor(TargetWidth, 1);
		const float Left = Layout.m_IconVisualX - CapsuleX;
		EXPECT_NEAR(Left, CapsuleX + TargetWidth - Layout.m_CountVisualX - CountWidth, 0.0001f);
		EXPECT_GE(Left + 0.0001f, SpectatorSatellitePaddingX);
		EXPECT_NEAR(LayoutFor(TargetWidth, 0).m_IconVisualX + 2.2f, CapsuleX + TargetWidth * 0.5f, 0.0001f);
	}
}

TEST(QmHudMediaIslandLayout, WaveformPrecedesTeamAndTitleClearsBoth)
{
	const auto Layout = QmHudMediaIslandRightMetaLayout(10, 90, 4, 2, true, 10, true, 8);
	EXPECT_FLOAT_EQ(Layout.m_TeamX, 88);
	EXPECT_FLOAT_EQ(Layout.m_WaveformSlotX, 76);
	EXPECT_FLOAT_EQ(Layout.m_TitleRight, 74);
}

TEST(QmHudMediaIslandWaveform, LateCoverColorsSurviveAsOutgoingPalette)
{
	SHudMediaIslandTrackSnapshot Current, Outgoing;
	bool HasIdentity = false, Transition = false, ResetNodes = false;
	int64_t Start = 0;
	SHudMediaIslandTrackInput Input;
	Input.m_pTitle = "first";
	auto Update = [&] { return QmHudMediaIslandUpdateTrackSnapshots(Current, Outgoing, HasIdentity, Transition, ResetNodes, Start, 1000, Input); };
	Update();
	EXPECT_FALSE(Current.m_HasCoverGradient);
	Input.m_aCoverGradient = {{{0.7f, 0.2f, 0.3f}, {0.5f, 0.6f, 0.7f}, {0.2f, 0.4f, 0.8f}}};
	Input.m_HasCoverGradient = true;
	Update();
	ASSERT_TRUE(Current.m_HasCoverGradient);
	EXPECT_EQ(Current.m_aCoverGradient, Input.m_aCoverGradient);
	Input.m_pTitle = "second";
	Input.m_HasCoverGradient = false;
	Update();
	EXPECT_FALSE(Current.m_HasCoverGradient);
	ASSERT_TRUE(Outgoing.m_HasCoverGradient);
	for(int Stop = 0; Stop < 3; ++Stop)
	{
		const auto Color = QmHudMediaIslandWaveBarColor(Outgoing.m_aCoverGradient, true, Stop * 3, 7, 0, 0.8f);
		EXPECT_FLOAT_EQ(Color.r, Input.m_aCoverGradient[Stop].r);
		EXPECT_FLOAT_EQ(Color.g, Input.m_aCoverGradient[Stop].g);
		EXPECT_FLOAT_EQ(Color.b, Input.m_aCoverGradient[Stop].b);
		EXPECT_FLOAT_EQ(Color.a, 0.8f);
	}
	const auto Crest = QmHudMediaIslandWaveBarColor(Outgoing.m_aCoverGradient, true, 0, 7, 1, 1);
	EXPECT_GT(Crest.r, Input.m_aCoverGradient[0].r);
}

TEST(SystemMediaAlbumGradient, SevenBandsFollowArtworkFromLeftToRight)
{
	const uint8_t aPixels[] = {
		190, 16, 12, 255, 210, 20, 8, 255, 175, 30, 20, 255, 12, 170, 18, 255,
		9, 16, 160, 255, 10, 16, 190, 255, 8, 14, 200, 255};
	const auto Gradient = SystemMediaControls::ExtractAlbumArtGradient(aPixels, 7, 1);
	ASSERT_TRUE(Gradient.m_HasBarColors);
	for(int i = 0; i < 7; ++i)
	{
		const auto &C = Gradient.m_aBarColors[i];
		if(i < 3)
			EXPECT_GT(C.r, std::max(C.g, C.b) * 3);
		else if(i == 3)
			EXPECT_GT(C.g, std::max(C.r, C.b) * 3);
		else
			EXPECT_GT(C.b, std::max(C.r, C.g) * 3);
	}
}

TEST(SystemMediaAlbumGradient, DarkCoversRetainChromaAndNeutralCoversRemainNeutral)
{
	const uint8_t aRed[] = {78, 5, 4, 255};
	const uint8_t aBlue[] = {4, 9, 80, 255};
	for(auto pPixel : {aRed, aBlue})
	{
		const auto Gradient = SystemMediaControls::ExtractAlbumArtGradient(pPixel, 1, 1);
		ASSERT_TRUE(Gradient.m_HasBarColors);
		for(const auto &Color : Gradient.m_aBarColors)
		{
			const auto Hsl = color_cast<ColorHSLA>(Color);
			EXPECT_GT(Hsl.s, 0.75f);
			EXPECT_LT(Hsl.l, 0.59f);
			EXPECT_GT(std::max(Color.r, Color.b), 0.6f);
		}
	}
	const uint8_t aGray[] = {95, 97, 98, 255};
	const auto Gray = SystemMediaControls::ExtractAlbumArtGradient(aGray, 1, 1).m_aBarColors[3];
	EXPECT_NEAR(Gray.r, 95.0f / 255.0f, 0.001f);
	EXPECT_NEAR(Gray.b, 98.0f / 255.0f, 0.001f);
}

TEST(SystemMediaAlbumGradient, MissingBandsUseDominantColorAndEmptyArtHasNoBarPalette)
{
	const uint8_t aPixels[] = {0, 0, 0, 255, 255, 0, 0, 0, 0, 160, 90, 255};
	const auto Gradient = SystemMediaControls::ExtractAlbumArtGradient(aPixels, 3, 1);
	ASSERT_TRUE(Gradient.m_HasBarColors);
	for(const auto &Color : Gradient.m_aBarColors)
	{
		EXPECT_NEAR(Color.g, 160.0f / 255.0f, 0.001f);
		EXPECT_NEAR(Color.b, 90.0f / 255.0f, 0.001f);
	}
	EXPECT_FALSE(SystemMediaControls::ExtractAlbumArtGradient(aPixels + 4, 1, 1).m_HasBarColors);
}

TEST(QmHudMediaIslandWaveform, LateSevenBandPaletteIsUsedDirectlyAndFollowsOutgoingTrack)
{
	SHudMediaIslandTrackSnapshot Current, Outgoing;
	SHudMediaIslandTrackInput Input;
	bool HasIdentity = false, Transition = false, ResetNodes = false;
	int64_t Start = 0;
	auto Update = [&] {
		return QmHudMediaIslandUpdateTrackSnapshots(Current, Outgoing, HasIdentity, Transition, ResetNodes, Start, 1000, Input);
	};
	Input.m_pTitle = "first";
	Update();
	ASSERT_FALSE(Current.m_HasBarColors);
	Input.m_HasBarColors = true;
	for(int i = 0; i < 7; ++i)
		Input.m_aBarColors[i] = {0.1f * i, 0.2f, 0.3f};
	Update();
	ASSERT_TRUE(Current.m_HasBarColors);
	Input.m_pTitle = "next";
	Input.m_HasBarColors = false;
	Update();
	ASSERT_TRUE(Outgoing.m_HasBarColors);
	EXPECT_FALSE(Current.m_HasBarColors);
	for(int i = 0; i < 7; ++i)
	{
		const auto At = [&](bool HasBars, float Height) {
			return QmHudMediaIslandWaveBarColor(Outgoing.m_aCoverGradient, false, Outgoing.m_aBarColors, HasBars, i, 7, Height, 0.8f);
		};
		EXPECT_EQ(At(true, 0), Input.m_aBarColors[i].WithAlpha(0.8f));
		EXPECT_GT(At(true, 1).g, At(true, 0).g);
		EXPECT_EQ(At(false, 0), QmHudMediaIslandWaveBarColor(Outgoing.m_aCoverGradient, false, i, 7, 0, 0.8f));
	}
}
