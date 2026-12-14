// Skins 静态源码合同：skins_preset_contract_test.cpp.
// 源码合同测试：皮肤资源、菜单集成和队列策略。运行时行为保留在 skins_test.cpp.
// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/gfx/image_loader.h>

#include <generated/client_data.h>

#include <game/client/animstate.h>
#include <game/client/components/skins.h>
#include <game/client/render.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <cstdlib>
#include <fstream>
#include <limits>
#include <list>
#include <sstream>

extern CDataContainer *g_pData;

static std::string FunctionBody(const std::string &Source, const std::string &Signature)
{
	const size_t FunctionStart = Source.find(Signature);
	EXPECT_NE(FunctionStart, std::string::npos) << Signature;
	const size_t BodyStart = Source.find("{", FunctionStart);
	EXPECT_NE(BodyStart, std::string::npos) << Signature;
	int Depth = 0;
	for(size_t Index = BodyStart; Index < Source.size(); ++Index)
	{
		if(Source[Index] == '{')
			++Depth;
		else if(Source[Index] == '}')
		{
			--Depth;
			if(Depth == 0)
				return Source.substr(BodyStart, Index - BodyStart);
		}
	}
	ADD_FAILURE() << Signature;
	return {};
}

TEST(SkinsContract, MapPlayerSkinQueueSyncReplacesCurrentQueue)
{
	std::ifstream File(TestSourcePath("src/game/client/components/skins.cpp"));
	ASSERT_TRUE(File.good());
	std::stringstream Buffer;
	Buffer << File.rdbuf();
	const std::string Source = Buffer.str();

	const size_t SyncPos = Source.find("void CSkins::SyncSkinQueueFromMapPlayers(int Dummy)");
	ASSERT_NE(SyncPos, std::string::npos);
	const size_t SyncEnd = Source.find("bool CSkins::IsInSkinQueue", SyncPos);
	ASSERT_NE(SyncEnd, std::string::npos);
	const std::string SyncBody = Source.substr(SyncPos, SyncEnd - SyncPos);
	const size_t UpdatePos = Source.find("void CSkins::UpdateSkinQueue(std::chrono::nanoseconds Now, int Dummy)");
	ASSERT_NE(UpdatePos, std::string::npos);
	const size_t UpdateEnd = Source.find("void CSkins::SyncSkinQueueFromMapPlayers(int Dummy)", UpdatePos);
	ASSERT_NE(UpdateEnd, std::string::npos);
	const std::string UpdateBody = Source.substr(UpdatePos, UpdateEnd - UpdatePos);
	const size_t ApplyPresetPos = Source.find("bool CSkins::ApplySkinQueuePreset(size_t PresetIndex, int Dummy)");
	ASSERT_NE(ApplyPresetPos, std::string::npos);
	const size_t ApplyPresetEnd = Source.find("bool CSkins::RemoveSkinQueuePreset", ApplyPresetPos);
	ASSERT_NE(ApplyPresetEnd, std::string::npos);
	const std::string ApplyPresetBody = Source.substr(ApplyPresetPos, ApplyPresetEnd - ApplyPresetPos);

	// Sync replaces the queue in place from map players (no grow-only merge).
	EXPECT_EQ(SyncBody.find("std::vector<CSkinQueueEntry> vMapSkins"), std::string::npos);
	EXPECT_EQ(SyncBody.find("SyncSkinQueueEntriesInPlace("), std::string::npos);
	EXPECT_NE(SyncBody.find("Queue.assign(aMapSkins.begin(), aMapSkins.begin() + DesiredCount);"), std::string::npos);
	EXPECT_NE(SyncBody.find("std::array<CSkinQueueEntry, MAX_CLIENTS> aMapSkins"), std::string::npos);
	EXPECT_NE(Source.find("#include <array>"), std::string::npos);
	// Sync only runs in server-rotation mode, so the queue is attributed to the
	// Server preset and mirrored into the Server preset's template (never the
	// Default preset at index 0).
	EXPECT_NE(SyncBody.find("m_vSkinQueuePresets[SKIN_QUEUE_SERVER_PRESET].m_Queue.assign(aMapSkins.begin(), aMapSkins.begin() + DesiredCount);"), std::string::npos);
	EXPECT_NE(SyncBody.find("m_vSkinQueuePresets[SKIN_QUEUE_SERVER_PRESET].m_Queue = Queue;"), std::string::npos);
	EXPECT_NE(SyncBody.find("m_aAppliedSkinQueuePresetIndex[Dummy] = (int)SKIN_QUEUE_SERVER_PRESET;"), std::string::npos);
	EXPECT_EQ(SyncBody.find("m_vSkinQueuePresets[0].m_Queue"), std::string::npos);
	// Server sync sets identity explicitly; legacy user configs use the unique
	// content fallback in AppliedSkinQueuePresetIndex.
	EXPECT_EQ(SyncBody.find("SkinQueueCurrentPresetIndex"), std::string::npos);
	EXPECT_EQ(Source.find("FindMatchingSkinQueuePresetIndex"), std::string::npos);
	// ApplySkinQueuePreset copies the preset into the playing queue, marks it
	// clean, and resets the rotation timer (click-to-apply model).
	EXPECT_NE(ApplyPresetBody.find("m_aSkinQueue[Dummy] = Presets[PresetIndex].m_Queue;"), std::string::npos);
	EXPECT_NE(ApplyPresetBody.find("SkinQueueIndexVar(Dummy) = 0;"), std::string::npos);
	EXPECT_NE(ApplyPresetBody.find("m_aAppliedSkinQueuePresetIndex[Dummy] = (int)PresetIndex;"), std::string::npos);
	EXPECT_NE(ApplyPresetBody.find("m_aSkinQueueDirty[Dummy] = false;"), std::string::npos);
	const size_t PresetDraftPos = ApplyPresetBody.find("AddSkinQueuePresetFromCurrent(Dummy)");
	const size_t PresetsReferencePos = ApplyPresetBody.find("const auto &Presets = m_vSkinQueuePresets;");
	ASSERT_NE(PresetDraftPos, std::string::npos);
	ASSERT_NE(PresetsReferencePos, std::string::npos);
	EXPECT_LT(PresetDraftPos, PresetsReferencePos);
	EXPECT_NE(ApplyPresetBody.find("ApplySkinQueueCurrent(Dummy);"), std::string::npos);
	EXPECT_EQ(ApplyPresetBody.find("m_aActiveSkinQueuePresetIndex"), std::string::npos);
	EXPECT_EQ(ApplyPresetBody.find("SyncSkinQueueEntriesInPlace("), std::string::npos);
	EXPECT_EQ(UpdateBody.find("TrimSkinQueueToLimit(Dummy);"), std::string::npos);
	EXPECT_EQ(ApplyPresetBody.find("TrimSkinQueueToLimit(Dummy);"), std::string::npos);
	EXPECT_EQ(UpdateBody.find("SkinQueueLengthVar(Dummy)"), std::string::npos);
}

TEST(SkinsContract, SkinQueuePresetsAreSelectableEditableQueues)
{
	std::ifstream HeaderFile(TestSourcePath("src/game/client/components/skins.h"));
	ASSERT_TRUE(HeaderFile.good());
	std::stringstream HeaderBuffer;
	HeaderBuffer << HeaderFile.rdbuf();
	const std::string Header = HeaderBuffer.str();

	std::ifstream SourceFile(TestSourcePath("src/game/client/components/skins.cpp"));
	ASSERT_TRUE(SourceFile.good());
	std::stringstream SourceBuffer;
	SourceBuffer << SourceFile.rdbuf();
	const std::string Source = SourceBuffer.str();
	const size_t ApplyPresetPos = Source.find("bool CSkins::ApplySkinQueuePreset(size_t PresetIndex, int Dummy)");
	ASSERT_NE(ApplyPresetPos, std::string::npos);
	const size_t ApplyPresetEnd = Source.find("bool CSkins::RemoveSkinQueuePreset", ApplyPresetPos);
	ASSERT_NE(ApplyPresetEnd, std::string::npos);
	const std::string ApplyPresetBody = Source.substr(ApplyPresetPos, ApplyPresetEnd - ApplyPresetPos);
	const size_t ClearPos = Source.find("void CSkins::ClearSkinQueue(int Dummy)");
	ASSERT_NE(ClearPos, std::string::npos);
	const size_t ClearEnd = Source.find("bool CSkins::SaveSkinQueueToAppliedPreset", ClearPos);
	ASSERT_NE(ClearEnd, std::string::npos);
	const std::string ClearBody = Source.substr(ClearPos, ClearEnd - ClearPos);

	// Preset model: Default(0, USER) + Server(1, SERVER) built-ins, then user presets.
	EXPECT_NE(Header.find("static constexpr size_t SKIN_QUEUE_DEFAULT_PRESET = 0;"), std::string::npos);
	EXPECT_NE(Header.find("static constexpr size_t SKIN_QUEUE_SERVER_PRESET = 1;"), std::string::npos);
	EXPECT_NE(Header.find("bool IsBuiltInSkinQueuePreset(size_t PresetIndex) const"), std::string::npos);
	EXPECT_NE(Header.find("int AppliedSkinQueuePresetIndex(int Dummy) const"), std::string::npos);
	EXPECT_NE(Header.find("bool SkinQueueDirty(int Dummy) const"), std::string::npos);
	EXPECT_NE(Header.find("bool SaveSkinQueueToAppliedPreset(int Dummy)"), std::string::npos);
	EXPECT_NE(Header.find("bool AddActiveSkinQueue("), std::string::npos);
	EXPECT_NE(Header.find("bool RemoveActiveSkinQueue("), std::string::npos);
	EXPECT_NE(Header.find("void MoveActiveSkinQueueItem("), std::string::npos);
	EXPECT_NE(Header.find("bool ApplySkinQueueIndex(size_t QueueIndex, int Dummy)"), std::string::npos);
	EXPECT_NE(Header.find("void TrimActiveSkinQueueToLimit("), std::string::npos);
	EXPECT_NE(Header.find("std::array<int, NUM_DUMMIES> m_aAppliedSkinQueuePresetIndex"), std::string::npos);
	EXPECT_NE(Header.find("std::array<bool, NUM_DUMMIES> m_aSkinQueueDirty"), std::string::npos);
	EXPECT_NE(Header.find("std::vector<CSkinQueuePreset> m_vSkinQueuePresets"), std::string::npos);
	EXPECT_EQ(Header.find("std::array<std::vector<CSkinQueuePreset>, NUM_DUMMIES> m_aSkinQueuePresets"), std::string::npos);
	// Removed: the old "active/edit-state" preset selection model.
	EXPECT_EQ(Header.find("int ActiveSkinQueuePresetIndex(int Dummy) const"), std::string::npos);
	EXPECT_EQ(Header.find("bool SelectSkinQueuePreset(size_t PresetIndex, int Dummy)"), std::string::npos);
	EXPECT_EQ(Header.find("void ClearSkinQueuePresetSelection(int Dummy)"), std::string::npos);
	EXPECT_EQ(Header.find("const std::vector<CSkinQueueEntry> &ActiveSkinQueue(int Dummy) const"), std::string::npos);
	EXPECT_EQ(Header.find("int SkinQueueCurrentPresetIndex(int Dummy) const"), std::string::npos);
	EXPECT_EQ(Header.find("std::array<int, NUM_DUMMIES> m_aActiveSkinQueuePresetIndex"), std::string::npos);

	EXPECT_NE(Source.find("std::fill(m_aAppliedSkinQueuePresetIndex.begin(), m_aAppliedSkinQueuePresetIndex.end(), -1);"), std::string::npos);
	EXPECT_NE(Source.find("m_vSkinQueuePresets.push_back({\"Default preset\", {}, CSkinQueuePreset::EKind::USER});"), std::string::npos);
	EXPECT_NE(Source.find("m_vSkinQueuePresets.push_back({\"Server preset\", {}, CSkinQueuePreset::EKind::SERVER});"), std::string::npos);
	EXPECT_EQ(Source.find("std::fill(m_aActiveSkinQueuePresetIndex.begin(), m_aActiveSkinQueuePresetIndex.end(), -1);"), std::string::npos);
	EXPECT_EQ(Source.find("ActiveSkinQueueMutable"), std::string::npos);
	EXPECT_EQ(Source.find("FindMatchingSkinQueuePresetIndex"), std::string::npos);
	EXPECT_EQ(Source.find("m_aSkinQueuePresets[Dummy]"), std::string::npos);
	EXPECT_NE(Source.find("Localize(\"Preset %d\")"), std::string::npos);
	EXPECT_EQ(Source.find("\"Preset %d\""), Source.find("Localize(\"Preset %d\")") + strlen("Localize("));

	// Apply = click-to-apply; presets are read-only templates until Save/Save-As.
	EXPECT_NE(ApplyPresetBody.find("if(PresetIndex == SKIN_QUEUE_SERVER_PRESET)"), std::string::npos);
	EXPECT_NE(ApplyPresetBody.find("m_aSkinQueue[Dummy] = Presets[PresetIndex].m_Queue;"), std::string::npos);
	EXPECT_NE(ApplyPresetBody.find("m_aAppliedSkinQueuePresetIndex[Dummy] = (int)PresetIndex;"), std::string::npos);
	EXPECT_NE(ApplyPresetBody.find("m_aSkinQueueDirty[Dummy] = false;"), std::string::npos);
	EXPECT_EQ(ApplyPresetBody.find("m_aActiveSkinQueuePresetIndex"), std::string::npos);
	EXPECT_EQ(ApplyPresetBody.find("if(PresetIndex < 2)"), std::string::npos);

	// Save writes the playing queue back to the applied preset; Server is not writable.
	EXPECT_NE(Source.find("m_vSkinQueuePresets[PresetIndex].m_Queue = m_aSkinQueue[Dummy];"), std::string::npos);
	EXPECT_NE(Source.find("if(!IsSkinQueuePresetWritable(PresetIndex, m_vSkinQueuePresets.size()))"), std::string::npos);

	// Clear empties the playing queue, keeps Applied (clear-then-save writes back), marks dirty.
	EXPECT_NE(ClearBody.find("m_aSkinQueue[Dummy].clear();"), std::string::npos);
	EXPECT_NE(ClearBody.find("SkinQueueRotateMapVar(Dummy) = 0;"), std::string::npos);
	EXPECT_NE(ClearBody.find("m_aSkinQueueDirty[Dummy] = true;"), std::string::npos);
	EXPECT_EQ(ClearBody.find("m_aAppliedSkinQueuePresetIndex[Dummy] = -1;"), std::string::npos);

	EXPECT_NE(Source.find("m_vSkinQueuePresets.push_back({\"Server preset\", {}, CSkinQueuePreset::EKind::SERVER});"), std::string::npos);
	EXPECT_EQ(Source.find("if(PresetIndex == 1)"), std::string::npos);
	EXPECT_EQ(Source.find("m_aActiveSkinQueuePresetIndex[Dummy] = -1;"), std::string::npos);
	EXPECT_EQ(Source.find("m_vSkinQueuePresets[PresetIndex].IsProtected()"), std::string::npos);
}

TEST(SkinsContract, AppliedSkinQueuePresetIdentityIsPersisted)
{
	std::ifstream HeaderFile(TestSourcePath("src/game/client/components/skins.h"));
	ASSERT_TRUE(HeaderFile.good());
	std::stringstream HeaderBuffer;
	HeaderBuffer << HeaderFile.rdbuf();
	const std::string Header = HeaderBuffer.str();
	EXPECT_NE(Header.find("std::array<bool, NUM_DUMMIES> m_aSkinQueuePresetIdentityKnown"), std::string::npos);

	std::ifstream SourceFile(TestSourcePath("src/game/client/components/skins.cpp"));
	ASSERT_TRUE(SourceFile.good());
	std::stringstream SourceBuffer;
	SourceBuffer << SourceFile.rdbuf();
	const std::string Source = SourceBuffer.str();
	EXPECT_NE(Source.find("Console()->Register(\"qm_skin_queue_applied_preset\""), std::string::npos);

	const std::string AppliedBody = FunctionBody(Source, "int CSkins::AppliedSkinQueuePresetIndex(int Dummy) const");
	const std::string DirtyBody = FunctionBody(Source, "bool CSkins::SkinQueueDirty(int Dummy) const");
	const std::string RestoreBody = FunctionBody(Source, "void CSkins::ConAppliedSkinQueuePreset(IConsole::IResult *pResult, void *pUserData)");
	const std::string SaveBody = FunctionBody(Source, "void CSkins::OnQueueConfigSave(IConfigManager *pConfigManager)");
	const size_t AppliedKnown = AppliedBody.find("if(m_aSkinQueuePresetIdentityKnown[Dummy])");
	ASSERT_NE(AppliedKnown, std::string::npos);
	EXPECT_LT(AppliedKnown, AppliedBody.find("if(SkinQueueRotateMapVar(Dummy))"));
	EXPECT_NE(AppliedBody.find("Preset.m_Queue != m_aSkinQueue[Dummy]"), std::string::npos);
	EXPECT_NE(AppliedBody.find("if(Match >= 0)"), std::string::npos);
	EXPECT_NE(DirtyBody.find("if(m_aSkinQueuePresetIdentityKnown[Dummy])"), std::string::npos);
	EXPECT_NE(RestoreBody.find("PresetIndex < -1 || PresetIndex >= (int)pSelf->m_vSkinQueuePresets.size()"), std::string::npos);
	EXPECT_NE(RestoreBody.find("m_aSkinQueuePresetIdentityKnown[Dummy] = true"), std::string::npos);
	EXPECT_NE(SaveBody.find("\"qm_skin_queue_applied_preset %d %d\""), std::string::npos);
	EXPECT_NE(SaveBody.find("AppliedSkinQueuePresetIndex(Dummy)"), std::string::npos);
}

TEST(SkinsContract, TeeQueueShowcaseNavigationAppliesCurrentSkin)
{
	std::ifstream File(TestSourcePath("src/game/client/QmUi/cards/QmCardCatalogTee.cpp"));
	ASSERT_TRUE(File.good());
	std::stringstream Buffer;
	Buffer << File.rdbuf();
	const std::string Source = Buffer.str();
	const std::string Body = FunctionBody(Source, "void CMenus::RenderSettingsTeeSkinQueue(");

	EXPECT_NE(Body.find("const auto ApplyShowcaseIndex = [&](size_t Index)"), std::string::npos);
	EXPECT_NE(Body.find("GameClient()->m_Skins.ApplySkinQueueIndex(Index, QueueDummy)"), std::string::npos);
	EXPECT_NE(Body.find("s_ShowcaseIndex = (size_t)QueueIndex;"), std::string::npos);
	EXPECT_NE(Body.find("ApplyShowcaseIndex(s_ShowcaseIndex);"), std::string::npos);
}

TEST(SkinsContract, TeeSkinQueueEditActivatesSelectedPresetBeforeMutation)
{
	// 皮肤列表按钮由菜单交互状态驱动，testrunner 没有整套 CUi/CMenus 生命周期；
	// 这里只锁定无法拆成纯函数的关键接线顺序，队列算法本身仍由 skins 单测覆盖。
	std::ifstream File(TestSourcePath("src/game/client/QmUi/cards/QmCardCatalogTee.cpp"));
	ASSERT_TRUE(File.good());
	std::stringstream Buffer;
	Buffer << File.rdbuf();
	const std::string Source = Buffer.str();
	const std::string Body = FunctionBody(Source, "void CMenus::RenderSettingsTeeSkinList(");

	const size_t ActivatePos = Body.find("QmEnsureSelectedSkinQueuePresetIsEditable(GameClient()->m_Skins, QueueDummy)");
	const size_t AddPos = Body.find("AddActiveSkinQueue(pSkinContainer->Name()");
	const size_t RemovePos = Body.find("RemoveActiveSkinQueue(pSkinContainer->Name()");
	ASSERT_NE(ActivatePos, std::string::npos);
	ASSERT_NE(AddPos, std::string::npos);
	ASSERT_NE(RemovePos, std::string::npos);
	EXPECT_LT(ActivatePos, AddPos);
	EXPECT_LT(ActivatePos, RemovePos);
	EXPECT_EQ(Body.find("m_aSelectedQueuePreset[QueueDummy] = -1"), std::string::npos);
	EXPECT_NE(Body.find("m_aSelectedQueuePreset[QueueDummy] = GameClient()->m_Skins.AppliedSkinQueuePresetIndex(QueueDummy)"), std::string::npos);

	const std::string Helper = FunctionBody(Source, "bool QmEnsureSelectedSkinQueuePresetIsEditable(CSkins &Skins, int Dummy)");
	EXPECT_NE(Helper.find("ApplySkinQueuePreset((size_t)TargetPreset, Dummy)"), std::string::npos);
	EXPECT_NE(Helper.find("Selected = Skins.AppliedSkinQueuePresetIndex(Dummy)"), std::string::npos);
}

TEST(SkinsContract, TeePresetInlineEditorReservesRowAndSelectsCreatedPreset)
{
	std::ifstream File(TestSourcePath("src/game/client/QmUi/cards/QmCardCatalogTee.cpp"));
	ASSERT_TRUE(File.good());
	std::stringstream Buffer;
	Buffer << File.rdbuf();
	const std::string Source = Buffer.str();

	const std::string RowCount = FunctionBody(Source, "int QmSkinQueuePresetRowCount(int Dummy, int PresetCount)");
	EXPECT_NE(RowCount.find("m_QueuePresetEditIndex == -1"), std::string::npos);
	EXPECT_NE(RowCount.find("PresetCount) + (EditingNewPreset ? 1 : 0)"), std::string::npos);

	const std::string RenderBody = FunctionBody(Source, "void CMenus::RenderSettingsTeeSkinQueue(");
	const size_t GeometryPos = RenderBody.find("QmSkinQueuePresetRowCount(QueueDummy, static_cast<int>(vQueuePresets.size()))");
	const size_t StartPos = RenderBody.find("QmSkinQueuePresetRowCount(QueueDummy, (int)vQueuePresets.size())");
	ASSERT_NE(GeometryPos, std::string::npos);
	ASSERT_NE(StartPos, std::string::npos);
	EXPECT_NE(RenderBody.find("DoCustomRow(TeeMetrics.m_ListRowHeight + ui_token::list::ROW_SPACING, FocusName)"), std::string::npos);
	EXPECT_NE(RenderBody.find("Editing && FocusName && NameEditorFrameVisible && !Ui()->RenderOnly() && !Ui()->MeasurementOnly()"), std::string::npos);
	EXPECT_NE(RenderBody.find("!Ui()->MouseButtonClicked(0) && !Ui()->MouseButtonClicked(1)"), std::string::npos);
	EXPECT_NE(RenderBody.find("s_NameInput.Activate(EInputPriority::UI)"), std::string::npos);
	EXPECT_NE(RenderBody.find("ResolveSettingsInputActionsLayout(PresetHeader, Editing ? 0 : 3, TeeMetrics)"), std::string::npos);
	EXPECT_NE(RenderBody.find("Ui()->MouseInside(&NameEditorFrame)"), std::string::npos);
	EXPECT_NE(RenderBody.find("!(NameEditorFrameVisible && HoveredNameRow)"), std::string::npos);
	EXPECT_NE(RenderBody.find("SelectedPresetIndex = NewPresetIndex;"), std::string::npos);
	EXPECT_NE(Source.find("QmSkinQueuePresetRowCount(Dummy, static_cast<int>(vPresets.size()))"), std::string::npos);
}

TEST(SkinsContract, SkinQueuePresetCompatibilityKeepsLimitAndMigratesLegacyDummyPresetCommands)
{
	std::ifstream File(TestSourcePath("src/game/client/components/skins.cpp"));
	ASSERT_TRUE(File.good());
	std::stringstream Buffer;
	Buffer << File.rdbuf();
	const std::string Source = Buffer.str();

	const size_t AddQueuePos = Source.find("bool CSkins::AddSkinQueue(const char *pName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy)");
	ASSERT_NE(AddQueuePos, std::string::npos);
	const size_t AddQueueEnd = Source.find("bool CSkins::AddActiveSkinQueue", AddQueuePos);
	ASSERT_NE(AddQueueEnd, std::string::npos);
	const std::string AddQueueBody = Source.substr(AddQueuePos, AddQueueEnd - AddQueuePos);
	const size_t AddActivePos = AddQueueEnd;
	const size_t AddActiveEnd = Source.find("bool CSkins::RemoveSkinQueue", AddActivePos);
	ASSERT_NE(AddActiveEnd, std::string::npos);
	const std::string AddActiveBody = Source.substr(AddActivePos, AddActiveEnd - AddActivePos);
	const size_t AddPresetItemPos = Source.find("bool CSkins::AddSkinQueuePresetItem(int PresetIndex, const char *pSkinName, bool UseCustomColor, int ColorBody, int ColorFeet, int)");
	ASSERT_NE(AddPresetItemPos, std::string::npos);
	const size_t AddPresetItemEnd = Source.find("bool CSkins::AddSkinQueuePresetFromCurrent", AddPresetItemPos);
	ASSERT_NE(AddPresetItemEnd, std::string::npos);
	const std::string AddPresetItemBody = Source.substr(AddPresetItemPos, AddPresetItemEnd - AddPresetItemPos);
	const size_t AddPresetPos = Source.find("bool CSkins::AddSkinQueuePreset(const char *pName, int Dummy)");
	ASSERT_NE(AddPresetPos, std::string::npos);
	ASSERT_LT(AddPresetPos, AddPresetItemPos);
	const std::string AddPresetBody = Source.substr(AddPresetPos, AddPresetItemPos - AddPresetPos);
	const size_t DummyPresetPos = Source.find("void CSkins::ConAddDummySkinQueuePreset(IConsole::IResult *pResult, void *pUserData)");
	ASSERT_NE(DummyPresetPos, std::string::npos);
	const size_t DummyPresetEnd = Source.find("void CSkins::ConAddSkinQueuePresetItem", DummyPresetPos);
	ASSERT_NE(DummyPresetEnd, std::string::npos);
	const std::string DummyPresetBody = Source.substr(DummyPresetPos, DummyPresetEnd - DummyPresetPos);
	const size_t DummyPresetItemPos = Source.find("void CSkins::ConAddDummySkinQueuePresetItem(IConsole::IResult *pResult, void *pUserData)");
	ASSERT_NE(DummyPresetItemPos, std::string::npos);
	const size_t DummyPresetItemEnd = Source.find("void CSkins::ConAddSkinQueuePresetItemEx", DummyPresetItemPos);
	ASSERT_NE(DummyPresetItemEnd, std::string::npos);
	const std::string DummyPresetItemBody = Source.substr(DummyPresetItemPos, DummyPresetItemEnd - DummyPresetItemPos);
	const size_t DummyPresetItemExPos = Source.find("void CSkins::ConAddDummySkinQueuePresetItemEx(IConsole::IResult *pResult, void *pUserData)");
	ASSERT_NE(DummyPresetItemExPos, std::string::npos);
	const size_t DummyPresetItemExEnd = Source.find("void CSkins::ConfigSaveCallback", DummyPresetItemExPos);
	ASSERT_NE(DummyPresetItemExEnd, std::string::npos);
	const std::string DummyPresetItemExBody = Source.substr(DummyPresetItemExPos, DummyPresetItemExEnd - DummyPresetItemExPos);
	const size_t SavePos = Source.find("void CSkins::OnQueueConfigSave(IConfigManager *pConfigManager)");
	ASSERT_NE(SavePos, std::string::npos);
	const std::string SaveBody = Source.substr(SavePos);

	EXPECT_NE(AddQueueBody.find("const int Limit = std::min(SKIN_QUEUE_HARD_LIMIT, std::max(0, SkinQueueLengthVar(Dummy)));"), std::string::npos);
	EXPECT_NE(AddQueueBody.find("if((int)Queue.size() >= Limit)"), std::string::npos);
	// AddActiveSkinQueue forwards to AddSkinQueue (the limit check lives in the latter).
	EXPECT_NE(AddActiveBody.find("AddSkinQueue(pName, UseCustomColor, ColorBody, ColorFeet, Dummy)"), std::string::npos);
	EXPECT_EQ(AddActiveBody.find("const int Limit = std::min(SKIN_QUEUE_HARD_LIMIT"), std::string::npos);
	EXPECT_NE(Source.find("SKIN_QUEUE_PRESET_HARD_LIMIT"), std::string::npos);
	EXPECT_NE(AddPresetBody.find("Presets.size() >= SKIN_QUEUE_PRESET_HARD_LIMIT"), std::string::npos);
	// 查重收敛到 SkinQueuePresetNameInUse：只比用户预设，且共享预设不受播放队列长度影响。
	EXPECT_NE(AddPresetBody.find("SkinQueuePresetNameInUse(Presets, aPresetName)"), std::string::npos);
	EXPECT_NE(Source.find("std::any_of(vPresets.begin(), vPresets.end()"), std::string::npos);
	EXPECT_NE(Source.find("Preset.m_Name == pName"), std::string::npos);
	EXPECT_NE(AddPresetItemBody.find("if(Queue.size() >= SKIN_QUEUE_HARD_LIMIT)"), std::string::npos);

	EXPECT_NE(DummyPresetBody.find("AddSkinQueuePreset("), std::string::npos);
	EXPECT_NE(DummyPresetItemBody.find("AddSkinQueuePresetItem("), std::string::npos);
	EXPECT_NE(DummyPresetItemExBody.find("AddSkinQueuePresetItem("), std::string::npos);
	EXPECT_EQ(DummyPresetBody.find("Ignoring legacy dummy skin queue preset"), std::string::npos);
	EXPECT_EQ(DummyPresetItemBody.find("Ignoring legacy dummy skin queue preset item"), std::string::npos);
	EXPECT_EQ(DummyPresetItemExBody.find("Ignoring legacy dummy skin queue preset item"), std::string::npos);
	EXPECT_EQ(SaveBody.find("add_dummy_skin_queue_preset"), std::string::npos);
	EXPECT_EQ(SaveBody.find("QueuePresetIndex < 2"), std::string::npos);
	EXPECT_NE(SaveBody.find("QueuePresetIndex != SKIN_QUEUE_DEFAULT_PRESET"), std::string::npos);
	EXPECT_NE(SaveBody.find("WriteQueueEntry(QueueSkin, false, (int)QueuePresetIndex);"), std::string::npos);
}
