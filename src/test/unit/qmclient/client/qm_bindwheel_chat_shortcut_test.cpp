#include <game/client/components/qmclient/chat_wheel_shortcuts.h>

#include <gtest/gtest.h>

#include <array>
#include <initializer_list>
#include <optional>

namespace
{
	struct SEntry
	{
		const char *m_pTitle;
		std::optional<qm_wheel_presets::SPreset> m_Preset;
	};

	template<size_t N>
	const qm_wheel_presets::SPreset *Find(const std::array<SEntry, N> &Entries, const char *pTitle, int IgnoreIndex = -1)
	{
		return qm_chat_wheel_shortcuts::FindFirst(pTitle, IgnoreIndex, [&](const auto &Matches) {
			for(size_t Index = 0; Index < Entries.size(); ++Index)
			{
				const auto &Entry = Entries[Index];
				if(Matches(static_cast<int>(Index), Entry.m_pTitle, [&] { return Entry.m_Preset ? &*Entry.m_Preset : nullptr; }))
					break;
			}
		});
	}
}

TEST(QmBindWheelChatShortcut, NormalizesOneBangAndMatchesWithUnicodeCaseFolding)
{
	const std::array Entries = {
		SEntry{"  ! 好球 ÄÖ  ", qm_wheel_presets::ParseCommand("say \"Nice shot\"")},
		SEntry{"!!GG", qm_wheel_presets::ParseCommand("say \"Double bang\"")},
	};
	ASSERT_TRUE(Find(Entries, "好球 äö"));
	EXPECT_EQ(Find(Entries, "好球 äö")->m_Chat, "Nice shot");
	EXPECT_EQ(Find(Entries, "好球 äö "), nullptr);
	EXPECT_EQ(Find(Entries, "好球"), nullptr);
	EXPECT_EQ(Find(Entries, "gg"), nullptr);
	ASSERT_TRUE(Find(Entries, "!gg"));
	EXPECT_EQ(Find(Entries, "!gg")->m_Chat, "Double bang");
}

TEST(QmBindWheelChatShortcut, SelectsTheFirstValidEntryInVisibleOrder)
{
	const std::array Entries = {
		SEntry{"!Ready", qm_wheel_presets::ParseCommand("name \"Other preset\"")},
		SEntry{" Ready ", qm_wheel_presets::ParseCommand("say \"First\"")},
		SEntry{"!ready", qm_wheel_presets::ParseCommand("say_team \"Second\"")},
		SEntry{" ! ", qm_wheel_presets::ParseCommand("say \"Empty title\"")},
	};
	ASSERT_TRUE(Find(Entries, "READY"));
	EXPECT_EQ(Find(Entries, "READY")->m_Chat, "First");
	ASSERT_TRUE(Find(Entries, "READY", 1));
	EXPECT_EQ(Find(Entries, "READY", 1)->m_Chat, "Second");
	EXPECT_EQ(Find(Entries, ""), nullptr);
}

TEST(QmBindWheelChatShortcut, WheelEntriesPreemptLegacyAndRespectTheChatMode)
{
	auto Public = qm_wheel_presets::ParseCommand("say \"Good game\"");
	auto Team = qm_wheel_presets::ParseCommand("say_team \"Need help\"");
	ASSERT_TRUE(Public);
	ASSERT_TRUE(Team);
	int LegacyCalls = 0;
	const auto Legacy = [&](const char *) { ++LegacyCalls; return true; };
	EXPECT_FALSE(qm_chat_wheel_shortcuts::Resolve("!gg", false, false, [&](const char *) { return &*Public; }, Legacy).m_TeamChat);
	EXPECT_TRUE(qm_chat_wheel_shortcuts::Resolve("!gg", true, false, [&](const char *) { return &*Public; }, Legacy).m_TeamChat);
	EXPECT_TRUE(qm_chat_wheel_shortcuts::Resolve("!help", false, false, [&](const char *) { return &*Team; }, Legacy).m_TeamChat);
	EXPECT_EQ(LegacyCalls, 0);
}

TEST(QmBindWheelChatShortcut, MissPassesTheOriginalLineToLegacyOrNormalChat)
{
	int FindCalls = 0;
	const auto Miss = [&](const char *) -> const qm_wheel_presets::SPreset * { ++FindCalls; return nullptr; };
	EXPECT_TRUE(qm_chat_wheel_shortcuts::Resolve("!war Tee", false, false, Miss, [](const char *pText) {
		EXPECT_STREQ(pText, "!war Tee");
		return true;
	}).m_LegacyHandled);
	for(const char *pLine : {"!pause", " !gg", "!"})
	{
		const auto Result = qm_chat_wheel_shortcuts::Resolve(pLine, false, false, Miss, [&](const char *pText) {
			EXPECT_STREQ(pText, pLine);
			return false;
		});
		EXPECT_EQ(Result.m_pPreset, nullptr);
		EXPECT_FALSE(Result.m_LegacyHandled);
	}
	EXPECT_EQ(FindCalls, 2);
}

TEST(QmBindWheelChatShortcut, WhisperDoesNotInvokeEitherShortcutHandler)
{
	const auto Result = qm_chat_wheel_shortcuts::Resolve("!gg", false, true, [](const char *) -> const qm_wheel_presets::SPreset * {
		ADD_FAILURE() << "looked up a wheel shortcut for a whisper";
		return nullptr;
	}, [](const char *) {
		ADD_FAILURE() << "invoked a legacy shortcut for a whisper";
		return true;
	});
	EXPECT_EQ(Result.m_pPreset, nullptr);
	EXPECT_FALSE(Result.m_LegacyHandled);
}
