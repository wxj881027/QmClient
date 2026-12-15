#include <game/client/components/qmclient/qm_music_hook_registry.h>

#include <gtest/gtest.h>

TEST(QmMusicRegistry, KugouAndQQMusicHaveIndependentSources)
{
	size_t Count = 0;
	const SQmMusicHookEntry *pEntries = QmMusicHookRegistry(&Count);
	const uint64_t Kugou = QmMusicHookMaskForProcess(L"kugou.exe", pEntries, Count);
	const uint64_t QQMusic = QmMusicHookMaskForProcess(L"QQMusic.exe", pEntries, Count);
	EXPECT_NE(Kugou, uint64_t(0));
	EXPECT_NE(QQMusic, uint64_t(0));
	EXPECT_EQ(Kugou & QQMusic, uint64_t(0));
	EXPECT_EQ(QmMusicHookMaskForProcess(L"KUGOU.EXE", pEntries, Count), Kugou);
	EXPECT_EQ(QmMusicHookMaskForProcess(L"QQMusicHelper.exe", pEntries, Count), uint64_t(0));
	EXPECT_EQ(QmMusicHookMaskForProcess(L"KuGou.exe.bak", pEntries, Count), uint64_t(0));
}

TEST(QmMusicRegistry, RegisteredPlayersHaveMatchingUniqueSessionAndProcessIdentities)
{
	size_t Count = 0;
	const auto *pEntries = QmMusicHookRegistry(&Count);
	ASSERT_GT(Count, 0u);
	ASSERT_LE(Count, 64u);
	for(size_t Index = 0; Index < Count; ++Index)
	{
		const auto &Entry = pEntries[Index];
		EXPECT_NE(Entry.m_Source, EQmMusicSource::NONE);
		EXPECT_EQ(QmPlayingMusicSource(Entry.m_pAppId), Entry.m_Source);
		EXPECT_EQ(QmMusicHookMaskForProcess(Entry.m_pProcessName, pEntries, Count), uint64_t(1) << Index);
		for(size_t Other = 0; Other < Index; ++Other)
			EXPECT_NE(Entry.m_Source, pEntries[Other].m_Source);
	}
}
