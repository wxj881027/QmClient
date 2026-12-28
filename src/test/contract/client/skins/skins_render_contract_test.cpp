// Skins 静态源码合同：skins_render_contract_test.cpp.
// 源码合同测试：皮肤资源、菜单集成和队列策略。运行时行为保留在 skins_test.cpp.
// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/gfx/image_loader.h>

#include <generated/client_data.h>

#include <game/client/animstate.h>
#include <game/client/components/skins.h>
#include <game/client/render.h>

#include <gtest/gtest.h>
#include <test/support/qmclient_source_contract_test.h>
#include <test/test.h>

#include <cstdlib>
#include <limits>
#include <list>

extern CDataContainer *g_pData;

TEST(SkinsContract, ManagedTeeRenderInfoDefersUnloadedSkinInsteadOfApplyingFallback)
{
	const std::string Source = ReadTestSourceFile("src/game/client/gameclient.cpp");
	const size_t RefreshSkinPos = Source.find("void CGameClient::RefreshSkin(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo)");
	ASSERT_NE(RefreshSkinPos, std::string::npos);
	const size_t RefreshSkinsPos = Source.find("void CGameClient::RefreshSkins(int SkinDescriptorFlags)", RefreshSkinPos);
	ASSERT_NE(RefreshSkinsPos, std::string::npos);
	const std::string RefreshSkinBody = Source.substr(RefreshSkinPos, RefreshSkinsPos - RefreshSkinPos);

	EXPECT_NE(RefreshSkinBody.find("pManagedTeeRenderInfo->SetDescriptorRenderInfoReady(false);"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("const char *pSkinName = CSkin::IsValidName(SkinDescriptor.m_aSkinName) ? SkinDescriptor.m_aSkinName : \"default\";"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("m_Skins.FindOrNullptrUnprefixed(pSkinName)"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("bool SixReady = false;"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("SixReady = TeeInfo.SixDescriptorReady();"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("SevenReady = TeeInfo.SevenDescriptorReady();"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("DescriptorRenderInfoReady = SixReady || SevenReady;"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("pManagedTeeRenderInfo->SetDescriptorRenderInfoReady(DescriptorRenderInfoReady);"), std::string::npos);
	EXPECT_EQ(RefreshSkinBody.find("TeeInfo.Apply(m_Skins.Find("), std::string::npos);
}

TEST(SkinsContract, BrowserPreviewUsesDefaultSixSkin)
{
	const std::string BrowserSource = ReadTestSourceFile("src/game/client/components/menus_browser.cpp");
	EXPECT_EQ(BrowserSource.find("m_Skins7.FindSkinPart"), std::string::npos);
	EXPECT_NE(BrowserSource.find("GetTeeRenderInfo(vec2(Skin.w, Skin.h), \"default\", false, 0, 0)"), std::string::npos);
}

TEST(SkinsContract, StreamerSkinPrivacyStateChangesRefreshActiveManagedClientsImmediately)
{
	const std::string Source = ReadTestSourceFile("src/game/client/gameclient.cpp");
	const size_t OnUpdatePos = Source.find("void CGameClient::OnUpdate()");
	ASSERT_NE(OnUpdatePos, std::string::npos);
	const size_t OnUpdateEnd = Source.find("int CGameClient::RenderThrottleRefreshRate() const", OnUpdatePos);
	ASSERT_NE(OnUpdateEnd, std::string::npos);
	const std::string OnUpdateBody = Source.substr(OnUpdatePos, OnUpdateEnd - OnUpdatePos);
	EXPECT_NE(OnUpdateBody.find("RefreshStreamerSkinPrivacyAfterStateChange();"), std::string::npos);

	const size_t RefreshPos = Source.find("void CGameClient::RefreshStreamerSkinPrivacyAfterStateChange()");
	ASSERT_NE(RefreshPos, std::string::npos);
	const size_t RefreshEnd = Source.find("int CGameClient::RenderThrottleRefreshRate() const", RefreshPos);
	ASSERT_NE(RefreshEnd, std::string::npos);
	const std::string RefreshBody = Source.substr(RefreshPos, RefreshEnd - RefreshPos);
	EXPECT_NE(RefreshBody.find("m_LastStreamerHideSkins == g_Config.m_QmStreamerHideSkins"), std::string::npos);
	EXPECT_NE(RefreshBody.find("m_LastStreamerFriendsRevision == FriendsRevision"), std::string::npos);
	EXPECT_NE(RefreshBody.find("m_aLastStreamerLocalIds[0] == m_aLocalIds[0]"), std::string::npos);
	EXPECT_NE(RefreshBody.find("Friends()->IsFriend(ClientData.m_aName, ClientData.m_aClan, true)"), std::string::npos);
	EXPECT_NE(RefreshBody.find("ClientData.UpdateRenderInfo();"), std::string::npos);
}

TEST(SkinsContract, ManagedTeeRenderInfoAllowsTeeworldsCompatibilitySkinWithoutSixBody)
{
	const std::string Source = ReadTestSourceFile("src/game/client/gameclient.cpp");
	const size_t RefreshSkinPos = Source.find("void CGameClient::RefreshSkin(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo)");
	ASSERT_NE(RefreshSkinPos, std::string::npos);
	const size_t RefreshSkinsPos = Source.find("void CGameClient::RefreshSkins(int SkinDescriptorFlags)", RefreshSkinPos);
	ASSERT_NE(RefreshSkinsPos, std::string::npos);
	const std::string RefreshSkinBody = Source.substr(RefreshSkinPos, RefreshSkinsPos - RefreshSkinPos);

	EXPECT_NE(RefreshSkinBody.find("bool SixReady = false;"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("bool SevenReady = false;"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("SixReady = TeeInfo.SixDescriptorReady();"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("SevenReady = TeeInfo.SevenDescriptorReady();"), std::string::npos);
	EXPECT_NE(RefreshSkinBody.find("DescriptorRenderInfoReady = SixReady || SevenReady;"), std::string::npos);
	EXPECT_EQ(RefreshSkinBody.find("DescriptorRenderInfoReady = DescriptorRenderInfoReady && SevenReady;"), std::string::npos);
}

TEST(SkinsContract, ManagedTeeReadinessCoversAllSelectableTextureVariantsAndDummies)
{
	const std::string Header = ReadTestSourceFile("src/game/client/render.h");
	EXPECT_NE(Header.find("return AreTextureVariantsDrawable(m_OriginalRenderSkin.m_Body, m_ColorableRenderSkin.m_Body);"), std::string::npos);
	EXPECT_NE(Header.find("std::all_of(std::begin(m_aSixup), std::end(m_aSixup)"), std::string::npos);
	EXPECT_NE(Header.find("protocol7::SKINPART_BODY"), std::string::npos);
	EXPECT_NE(Header.find("protocol7::SKINPART_HANDS"), std::string::npos);
	EXPECT_NE(Header.find("protocol7::SKINPART_FEET"), std::string::npos);
	EXPECT_NE(Header.find("protocol7::SKINPART_EYES"), std::string::npos);
	EXPECT_NE(Header.find("Sixup.RequiredPartTextureVariantsDrawable()"), std::string::npos);
}

TEST(SkinsContract, ManagedTeeRefreshClearsTextureBranchesMissingFromDescriptor)
{
	CTeeRenderInfo Info;
	Info.m_aSixup[0].m_aUseCustomColors[protocol7::SKINPART_BODY] = true;
	Info.ResetMissingDescriptorBranches(CSkinDescriptor::FLAG_SIX);
	EXPECT_FALSE(Info.m_aSixup[0].m_aUseCustomColors[protocol7::SKINPART_BODY]);

	Info.m_SkinMetrics.m_Body.m_Width = 42;
	Info.ResetMissingDescriptorBranches(CSkinDescriptor::FLAG_SEVEN);
	EXPECT_EQ(Info.m_SkinMetrics.m_Body.m_Width, std::numeric_limits<int>::lowest());

	Info.m_aSixup[0].m_aUseCustomColors[protocol7::SKINPART_BODY] = true;
	Info.m_SkinMetrics.m_Body.m_Width = 42;
	Info.ResetMissingDescriptorBranches(CSkinDescriptor::FLAG_SIX | CSkinDescriptor::FLAG_SEVEN);
	EXPECT_TRUE(Info.m_aSixup[0].m_aUseCustomColors[protocol7::SKINPART_BODY]);
	EXPECT_EQ(Info.m_SkinMetrics.m_Body.m_Width, 42);

	const std::string Source = ReadTestSourceFile("src/game/client/gameclient.cpp");
	const size_t RefreshSkinPos = Source.find("void CGameClient::RefreshSkin(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo)");
	ASSERT_NE(RefreshSkinPos, std::string::npos);
	const size_t RefreshSkinsPos = Source.find("void CGameClient::RefreshSkins(int SkinDescriptorFlags)", RefreshSkinPos);
	ASSERT_NE(RefreshSkinsPos, std::string::npos);
	const std::string RefreshSkinBody = Source.substr(RefreshSkinPos, RefreshSkinsPos - RefreshSkinPos);
	EXPECT_NE(RefreshSkinBody.find("TeeInfo.ResetMissingDescriptorBranches(SkinDescriptor.m_Flags);"), std::string::npos);
}

TEST(SkinsContract, WarListGlowKeepsPriorityOverTeamTeeGlow)
{
	const std::string Source = ReadTestSourceFile("src/game/client/components/players.cpp");
	const std::string Body = ExtractSourceFunctionBody(Source, "void CPlayers::RenderPlayer(");

	// warlist 外发光优先，未命中 warlist 时才回落到队伍外发光；两者共用 RenderTeeGlow 平滑光晕绘制。
	const size_t WarList = Body.find("GetWarListTeeGlowColor(GameClient(), ClientId, WarListGlowColor)");
	ASSERT_NE(WarList, std::string::npos);
	const size_t TeamGlow = Body.find("GetTeamTeeGlowColor(GameClient(), ClientId, RenderInfo, TeamGlowColor)");
	ASSERT_NE(TeamGlow, std::string::npos);
	EXPECT_LT(WarList, TeamGlow);
	EXPECT_NE(Body.find("RenderTeeGlow(RenderTools(), &State, RenderInfo"), std::string::npos);
}
