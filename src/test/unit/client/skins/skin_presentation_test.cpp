#include <game/client/skin_binding.h>
#include <game/client/skin_presentation.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

namespace
{
	class CTextureFactory : public CIconBenchmarkGraphics
	{
	public:
		CTextureHandle Texture(int Id, unsigned Generation = 1) { return CreateTextureHandle(Id, Generation); }
	};

	class CSkinPresentationTest : public testing::Test
	{
	protected:
		CTextureFactory m_Textures;
		CTeeRenderInfo m_Target;
		CTeeRenderInfo m_Previous;
		CSkinDescriptor m_Descriptor;
		CSkinDescriptor m_Old;
		int m_Loads = 0;

		void SetUp() override
		{
			m_Descriptor.m_Flags = m_Old.m_Flags = CSkinDescriptor::FLAG_SIX;
			str_copy(m_Descriptor.m_aSkinName, "blue");
			str_copy(m_Old.m_aSkinName, "green");
			m_Target.ApplyColors(true, 0xABCD, 0x1234);
			m_Target.m_Size = 80.0f;
			m_Previous.m_OriginalRenderSkin.m_Body = m_Textures.Texture(2);
			m_Previous.m_ColorableRenderSkin.m_Body = m_Textures.Texture(3);
			m_Previous.m_Size = 64.0f;
		}

		CTeeRenderInfo Compose(const CSkinPresentation &Selection, bool DefaultReady, int Team = -1)
		{
			return Selection.Compose(m_Target, m_Previous, Team >= 0, Team, [&](CTeeRenderInfo &Default) {
				++m_Loads;
				if(DefaultReady)
				{
					Default.m_OriginalRenderSkin.m_Body = m_Textures.Texture(7);
					Default.m_ColorableRenderSkin.m_Body = m_Textures.Texture(8);
				}
				return DefaultReady;
			});
		}
	};

	TEST_F(CSkinPresentationTest, FirstPendingSkinUsesDefaultBeforeCommittingTheTarget)
	{
		m_Previous.Reset();
		CSkinPresentation Pending(m_Descriptor, false, m_Previous, true, false, false);
		CSkinDescriptor Published;
		Pending.SelectDescriptor(Published, m_Descriptor, m_Old);
		EXPECT_STREQ(Published.m_aSkinName, "default");
		const auto Fallback = Compose(Pending, true);
		EXPECT_EQ(Fallback.m_OriginalRenderSkin.m_Body.Id(), 7);
		EXPECT_FLOAT_EQ(Fallback.m_Size, 80.0f);
		m_Target.m_ColorableRenderSkin.m_Body = m_Textures.Texture(13);
		CSkinPresentation Ready(m_Descriptor, true, Fallback, true, false, false);
		Ready.SelectDescriptor(Published, m_Descriptor, m_Old);
		EXPECT_EQ(Published, m_Descriptor);
		EXPECT_EQ(Compose(Ready, true).m_ColorableRenderSkin.m_Body.Id(), 13);
		EXPECT_EQ(m_Loads, 1);
	}

	TEST_F(CSkinPresentationTest, PendingSkinReusesOnlyThePreviousBase)
	{
		m_Target.m_aSixup[1].m_aUseCustomColors[0] = true;
		m_Target.m_aSixup[1].m_aColors[0] = ColorRGBA(0.5f, 0.6f, 0.4f, 1.0f);
		CSkinPresentation Pending(m_Descriptor, false, m_Previous, true, false, false);
		EXPECT_TRUE(Pending.RetainsPrevious());
		CSkinDescriptor Published;
		Pending.SelectDescriptor(Published, m_Descriptor, m_Old);
		EXPECT_EQ(Published, m_Old);
		const auto Result = Compose(Pending, true);
		EXPECT_EQ(m_Loads, 0);
		EXPECT_EQ(Result.m_ColorableRenderSkin.m_Body.Id(), 3);
		EXPECT_TRUE(Result.m_CustomColoredSkin);
		EXPECT_EQ(Result.m_ColorBody, m_Target.m_ColorBody);
		EXPECT_EQ(Result.m_ColorFeet, m_Target.m_ColorFeet);
		EXPECT_TRUE(Result.m_aSixup[1].m_aUseCustomColors[0]);
		EXPECT_FLOAT_EQ(Result.m_aSixup[1].m_aColors[0].g, 0.6f);
		const auto Red = Compose(Pending, false, TEAM_RED);
		EXPECT_EQ(Red.m_ColorBody, Red.m_ColorFeet);
		EXPECT_NE(Red.m_ColorBody, Result.m_ColorBody);
		EXPECT_NE(Compose(Pending, false, TEAM_BLUE).m_ColorBody, Red.m_ColorBody);
	}

	TEST_F(CSkinPresentationTest, ProtocolChangeHidesPreviousSevenUnlessEveryFallbackIsMissing)
	{
		m_Previous.Reset();
		m_Previous.m_aSixup[1].m_aOriginalTextures[protocol7::SKINPART_BODY] = m_Textures.Texture(4);
		CSkinPresentation Pending(m_Descriptor, false, m_Previous, true, false, false);
		EXPECT_FALSE(Pending.RetainsPrevious());
		EXPECT_TRUE(Pending.DiscardTransition());
		const auto Result = Compose(Pending, true);
		EXPECT_EQ(Result.m_OriginalRenderSkin.m_Body.Id(), 7);
		EXPECT_FALSE(Result.m_aSixup[1].PartTexture(protocol7::SKINPART_BODY).IsValid());
		EXPECT_TRUE(Compose(Pending, false).Valid());
		CSkinPresentation Stale(m_Descriptor, false, m_Previous, false, false, false);
		EXPECT_FALSE(Compose(Stale, false).Valid());
	}

	TEST_F(CSkinPresentationTest, PrivacyRetainsTeamColorsAndLoadsOneDefault)
	{
		CSkinPresentation Public(m_Descriptor, false, m_Previous, true, false, false);
		CSkinPresentation Hidden(m_Descriptor, false, m_Previous, true, true, false);
		EXPECT_TRUE(Hidden.DiscardTransition());
		const auto Team = Compose(Public, true, TEAM_BLUE);
		const auto Redacted = Compose(Hidden, true, TEAM_BLUE);
		EXPECT_EQ(Redacted.m_ColorBody, Team.m_ColorBody);
		EXPECT_EQ(Redacted.m_ColorableRenderSkin.m_Body.Id(), 8);
		EXPECT_EQ(m_Loads, 1);
		m_Previous.Reset();
		CSkinPresentation Missing(m_Descriptor, false, m_Previous, false, true, true);
		EXPECT_EQ(Compose(Missing, true).m_OriginalRenderSkin.m_Body.Id(), 7);
		EXPECT_EQ(m_Loads, 2);
	}

	TEST_F(CSkinPresentationTest, BlockedPlayerNeverLeaksTheOriginalWhenDefaultIsMissing)
	{
		m_Target.m_OriginalRenderSkin.m_Body = m_Textures.Texture(11);
		m_Target.m_ColorableRenderSkin.m_Body = m_Textures.Texture(12);
		CSkinPresentation Blocked(m_Descriptor, true, m_Previous, true, true, true);
		EXPECT_FALSE(Compose(Blocked, false).Valid());
		EXPECT_FALSE(Compose(Blocked, false, TEAM_RED).Valid());
		CSkinPresentation Private(m_Descriptor, true, m_Previous, true, true, false);
		EXPECT_TRUE(Compose(Private, false).Valid());
	}

	TEST_F(CSkinPresentationTest, GenerationChangesAndDecorationsAreDistinguished)
	{
		auto Updated = m_Previous;
		EXPECT_FALSE(SSkinTextureChanges::Compare(m_Previous, Updated).m_Resource);
		Updated.m_aSixup[1].m_HatTexture = m_Textures.Texture(9);
		const auto HatOnly = SSkinTextureChanges::Compare(m_Previous, Updated);
		EXPECT_FALSE(HatOnly.m_Resource);
		EXPECT_TRUE(HatOnly.m_Decoration);
		Updated.m_ColorableRenderSkin.m_Body = m_Textures.Texture(3, 2);
		EXPECT_TRUE(SSkinTextureChanges::Compare(m_Previous, Updated).m_Resource);
	}

	TEST_F(CSkinPresentationTest, PendingKeyDoesNotStartUntilTheTextureArrives)
	{
		using namespace std::chrono_literals;
		CSkinTransition Animation;
		CSkinTransitionKey Key;
		Key.m_SkinDescriptor = m_Old;
		Animation.Publish(m_Previous, m_Previous, Key, true, false, 500, 0ms);
		Key.m_SkinDescriptor = m_Descriptor;
		Animation.Publish(m_Previous, m_Previous, Key, false, false, 500, 20ms);
		EXPECT_EQ(Animation.Key().m_SkinDescriptor, m_Old);
		EXPECT_FALSE(Animation.Blend().HasPrevious());

		m_Target.m_ColorableRenderSkin.m_Body = m_Textures.Texture(11);
		Animation.Publish(m_Previous, m_Target, Key, true, false, 500, 50ms);
		const auto Sample = Animation.Blend().Sample(300ms, 500);
		ASSERT_NE(Sample.m_pPrevious, nullptr);
		EXPECT_EQ(Sample.m_pPrevious->m_ColorableRenderSkin.m_Body.Id(), 3);
		EXPECT_FLOAT_EQ(Sample.m_Progress, 0.5f);
		Animation.Publish(m_Target, m_Target, Key, true, false, 0, 301ms);
		EXPECT_FALSE(Animation.Blend().HasPrevious());
	}

	TEST_F(CSkinPresentationTest, PaletteChangesKeepTheClockAndExpiredTexturesAreReleased)
	{
		using namespace std::chrono_literals;
		CSkinTransition Animation;
		CSkinTransitionKey Key;
		Key.m_SkinDescriptor = m_Old;
		Animation.Publish(m_Previous, m_Previous, Key, true, false, 500, 0ms);
		Key.m_UseCustomColor = 1;
		Animation.Publish(m_Previous, m_Previous, Key, true, false, 500, 10ms);
		Key.m_ColorBody = 42;
		Animation.Publish(m_Previous, m_Previous, Key, true, false, 500, 110ms);
		EXPECT_FLOAT_EQ(Animation.Blend().Sample(260ms, 500).m_Progress, 0.5f);
		EXPECT_EQ(Animation.Blend().Sample(510ms, 500).m_pPrevious, nullptr);
		Animation.Expire(510ms, 2000);
		EXPECT_NE(Animation.Blend().Sample(510ms, 1000).m_pPrevious, nullptr);
		Animation.Expire(2010ms, 2000);
		EXPECT_FALSE(Animation.Blend().HasPrevious());
	}

	TEST_F(CSkinPresentationTest, PreviewSnapshotsCanBeCopiedWithoutSharingSubsequentEdits)
	{
		using namespace std::chrono_literals;
		CSkinBlend Preview;
		Preview.Start(m_Previous, 0ms);
		const CSkinBlend Saved = Preview;
		m_Previous.m_ColorableRenderSkin.m_Body = m_Textures.Texture(14);
		Preview.Start(m_Previous, 100ms);
		EXPECT_EQ(Saved.Previous()->m_ColorableRenderSkin.m_Body.Id(), 3);
		EXPECT_EQ(Preview.Previous()->m_ColorableRenderSkin.m_Body.Id(), 14);
	}
}
