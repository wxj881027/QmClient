// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/binds.h>
#include <game/client/components/binds_deepfly_mode.h>
#include <game/client/components/qmclient/bind_index.h>

#include <gtest/gtest.h>

#include <new>
#include <stdexcept>

TEST(BindCommandSerialization, RejectsBindingsWhoseEscapedLineExceedsTheReadLimit)
{
	constexpr size_t Limit = qm_bind_editor::MAX_CONFIG_LINE_BYTES;
	const std::string AtLimit(Limit - std::string_view("bind q \"\"").size(), 'x');
	const auto Line = CBinds::FormatBindLine("q", AtLimit);
	ASSERT_TRUE(Line.has_value());
	EXPECT_EQ(Line->size(), Limit);

	const std::string NeedsEscaping(Limit / 2, '\\');
	EXPECT_FALSE(CBinds::FormatBindLine("q", NeedsEscaping).has_value());
}

TEST(Binds, AllowsUnmodifiedFallbackForSingleModifierKey)
{
	EXPECT_TRUE(CBinds::AllowsUnmodifiedFallback(KEY_LSHIFT, KeyModifier::NONE));
	EXPECT_TRUE(CBinds::AllowsUnmodifiedFallback(KEY_RSHIFT, KeyModifier::NONE));
}

TEST(Binds, BlocksShiftOnlyBindFallbackForScreenshotCombinations)
{
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_LSHIFT, 1 << KeyModifier::CTRL));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_RSHIFT, 1 << KeyModifier::CTRL));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_LSHIFT, 1 << KeyModifier::ALT));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_RSHIFT, 1 << KeyModifier::ALT));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_LSHIFT, 1 << KeyModifier::GUI));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_RSHIFT, 1 << KeyModifier::GUI));
}

TEST(Binds, KeepsPlainKeyFallbackForNonScreenshotCombinations)
{
	EXPECT_TRUE(CBinds::AllowsUnmodifiedFallback(KEY_C, 1 << KeyModifier::CTRL));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_C, (1 << KeyModifier::CTRL) | (1 << KeyModifier::SHIFT)));
	EXPECT_FALSE(CBinds::AllowsUnmodifiedFallback(KEY_C, (1 << KeyModifier::GUI) | (1 << KeyModifier::SHIFT)));
}

TEST(Binds, FixedPerfGraphShortcutUsesCtrlOrGuiWithShift)
{
	EXPECT_TRUE(CBinds::IsFixedPerfGraphShortcut(KEY_G, (1 << KeyModifier::CTRL) | (1 << KeyModifier::SHIFT)));
	EXPECT_TRUE(CBinds::IsFixedPerfGraphShortcut(KEY_G, (1 << KeyModifier::GUI) | (1 << KeyModifier::SHIFT)));
	EXPECT_FALSE(CBinds::IsFixedPerfGraphShortcut(KEY_G, 1 << KeyModifier::CTRL));
	EXPECT_FALSE(CBinds::IsFixedPerfGraphShortcut(KEY_G, 1 << KeyModifier::SHIFT));
	EXPECT_FALSE(CBinds::IsFixedPerfGraphShortcut(KEY_H, (1 << KeyModifier::CTRL) | (1 << KeyModifier::SHIFT)));
}

TEST(Binds, RevisionTracksExternalBindReplacementAndPreservesModifierSlots)
{
	CBindStorage Binds;
	const uint64_t InitialRevision = Binds.Revision();
	Binds.Bind(KEY_MOUSE_2, "+hook");
	const uint64_t HookRevision = Binds.Revision();
	Binds.Bind(KEY_MOUSE_2, "+hook", false, 1 << KeyModifier::CTRL);
	Binds.Bind(KEY_MOUSE_2, "+bindwheel");

	EXPECT_GT(HookRevision, InitialRevision);
	EXPECT_GT(Binds.Revision(), HookRevision);
	EXPECT_STREQ(Binds.Get(KEY_MOUSE_2, KeyModifier::NONE), "+bindwheel");
	EXPECT_STREQ(Binds.Get(KEY_MOUSE_2, 1 << KeyModifier::CTRL), "+hook");
}

TEST(Binds, StoresCanonicalConfigNamesWithoutChangingChatTextOrModifierSlots)
{
	CBindStorage Binds;
	Binds.Bind(KEY_X, "toggle tc_show_chat_client 0 1;say tc_show_chat_client");
	Binds.Bind(KEY_X, "tc_jump_hint 1", false, 1 << KeyModifier::CTRL);
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "toggle qm_show_chat_client 0 1;say tc_show_chat_client");
	EXPECT_STREQ(Binds.Get(KEY_X, 1 << KeyModifier::CTRL), "qm_jump_hint 1");
	Binds.Bind(KEY_X, Binds.Get(KEY_X, KeyModifier::NONE));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "toggle qm_show_chat_client 0 1;say tc_show_chat_client");
}

TEST(Binds, RestrictsShiftOnlyBindWhenShortcutModifierIsPressedLater)
{
	EXPECT_TRUE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_LSHIFT, KeyModifier::NONE), 1 << KeyModifier::CTRL));
	EXPECT_TRUE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_RSHIFT, KeyModifier::NONE), 1 << KeyModifier::CTRL));
	EXPECT_TRUE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_LSHIFT, KeyModifier::NONE), 1 << KeyModifier::ALT));
	EXPECT_TRUE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_RSHIFT, KeyModifier::NONE), 1 << KeyModifier::ALT));
	EXPECT_TRUE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_LSHIFT, KeyModifier::NONE), 1 << KeyModifier::GUI));
	EXPECT_TRUE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_RSHIFT, KeyModifier::NONE), 1 << KeyModifier::GUI));
	EXPECT_FALSE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_C, KeyModifier::NONE), 1 << KeyModifier::CTRL));
	EXPECT_FALSE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_LSHIFT, 1 << KeyModifier::SHIFT), 1 << KeyModifier::CTRL));
	EXPECT_FALSE(CBinds::ShouldRestrictUnmodifiedShiftBindOnModifierPress(CBindSlot(KEY_LSHIFT, KeyModifier::NONE), (1 << KeyModifier::CTRL) | (1 << KeyModifier::ALT)));
}

TEST(Binds, DetectsCoreDeepflyModes)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire"), DEEPFLY_MODE_NORMAL);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_HDF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_DF);
}

TEST(Binds, AllowsWhitelistedDeepflyAuxiliaryCommands)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+weapon1;+fire;+toggle cl_dummy_hammer 1 0;dummy_reset"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echo \"DF enabled\";+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echo \"DF; enabled\";+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+showhookcoll;+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echo \"HDF\";+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_HDF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+weapon1;+toggle cl_dummy_hammer 1 0;dummy_reset"), DEEPFLY_MODE_HDF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+weapon1;+fire;dummy_reset"), DEEPFLY_MODE_NORMAL);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echo \"normal fire\";+fire"), DEEPFLY_MODE_NORMAL);
}

TEST(Binds, IgnoresEmoteCommandsInDeepflyDetection)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;emote 14"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;+emote"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;emote_cycle"), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("emote 2;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_HDF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;emote 5"), DEEPFLY_MODE_NORMAL);
	EXPECT_TRUE(IsDeepflyAuxiliaryCommand("emote 14"));
	EXPECT_TRUE(IsDeepflyAuxiliaryCommand("+emote"));
	EXPECT_TRUE(IsDeepflyAuxiliaryCommand("emote_cycle"));
	EXPECT_FALSE(IsDeepflyAuxiliaryCommand("emotefoo"));
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("emotefoo;+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_CUSTOM);
}

TEST(Binds, NestedBindWrapperDoesNotCountAsDeepflyBind)
{
	// 包装脚本（echo + 内嵌 bind mouse1 + emote）：顶层无 +fire / 锤子切换 → NONE；
	// 嵌套 bind 执行后 mouse1 单独识别为 HDF，其中 emote 2 被辅助命令过滤。
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echo 鼠标后侧键键开启hdf;bind mouse1 \"+toggle cl_dummy_hammer 1 0;emote 2\";emote 1"), DEEPFLY_MODE_NONE);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+toggle cl_dummy_hammer 1 0;emote 2"), DEEPFLY_MODE_HDF);
}

TEST(Binds, KeepsInputAndScriptCommandsCustomForDeepflyModes)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;+left"), DEEPFLY_MODE_CUSTOM);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;+jump"), DEEPFLY_MODE_CUSTOM);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;exec cfg/deepfly.cfg"), DEEPFLY_MODE_CUSTOM);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;bind mouse1 +fire"), DEEPFLY_MODE_CUSTOM);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;unbind mouse1"), DEEPFLY_MODE_CUSTOM);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire;+toggle cl_dummy_hammer 1 0;unbindall"), DEEPFLY_MODE_CUSTOM);
}

TEST(Binds, MatchesDeepflyAuxiliaryCommandsByCommandName)
{
	EXPECT_TRUE(IsDeepflyAuxiliaryCommand("echo test"));
	EXPECT_TRUE(IsDeepflyAuxiliaryCommand("echo \"DF enabled\""));
	EXPECT_FALSE(IsDeepflyAuxiliaryCommand("echofoo"));
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echofoo;+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_CUSTOM);
}

TEST(Binds, StorageFreeOnlyAndAliasedReplacementPreserveCommands)
{
	CBindStorage Binds;
	Binds.Bind(KEY_RIGHT, "spectate_next");
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_RIGHT, "+right", true));
	EXPECT_EQ(Binds.Revision(), Revision);
	EXPECT_TRUE(Binds.Bind(KEY_RIGHT, Binds.Get(KEY_RIGHT, KeyModifier::NONE)));
	EXPECT_STREQ(Binds.Get(KEY_RIGHT, KeyModifier::NONE), "spectate_next");
	Binds.UnbindAll();
	Binds.UnbindAll();
	EXPECT_STREQ(Binds.Get(KEY_RIGHT, KeyModifier::NONE), "");
}

TEST(Binds, CommandIndexFindsTheKeyBoundToAnExactCommand)
{
	CBindStorage Binds;
	Binds.Bind(KEY_X, "+hook");
	CCommandBindIndex Index;
	Index.EnsureFresh(Binds);

	bool ExactMatch = false;
	const CBindSlot Slot = Index.Find("+hook", &ExactMatch);
	EXPECT_EQ(Slot.m_Key, KEY_X);
	EXPECT_EQ(Slot.m_ModifierMask, KeyModifier::NONE);
	EXPECT_TRUE(ExactMatch);
	// 未绑定的命令必须返回空槽位，否则绑定行会把别人的键显示成自己的。
	const CBindSlot Missing = Index.Find("+fire", &ExactMatch);
	EXPECT_EQ(Missing.m_Key, KEY_UNKNOWN);
	EXPECT_FALSE(ExactMatch);
}

TEST(Binds, CommandIndexMatchesWhitespaceVariantsWithoutLosingExactness)
{
	// 手改 cfg 常留下多余空格：归一化后仍要能显示出来，但标记为非精确命中。
	CBindStorage Binds;
	Binds.Bind(KEY_G, "toggle   qm_gores   0 1");
	CCommandBindIndex Index;
	Index.EnsureFresh(Binds);

	bool ExactMatch = true;
	const CBindSlot Slot = Index.Find("toggle qm_gores 0 1", &ExactMatch);
	EXPECT_EQ(Slot.m_Key, KEY_G);
	EXPECT_FALSE(ExactMatch);
	// 参数不同就是另一条命令：不能因为前缀相同就把键显示过来。
	EXPECT_EQ(Index.Find("toggle qm_gores 0 2").m_Key, KEY_UNKNOWN);
}

TEST(Binds, CommandIndexKeepsQuotedChatTextUnchanged)
{
	// 引号里的聊天内容原样保留，"hello  world" 与 "hello world" 不是同一条消息。
	CBindStorage Binds;
	Binds.Bind(KEY_Y, "say \"hello  world\"");
	CCommandBindIndex Index;
	Index.EnsureFresh(Binds);

	EXPECT_EQ(Index.Find("say \"hello  world\"").m_Key, KEY_Y);
	EXPECT_EQ(Index.Find("say \"hello world\"").m_Key, KEY_UNKNOWN);
}

TEST(Binds, CommandIndexRebuildsAfterExternalBindChanges)
{
	// 设置页打开期间在控制台改键：索引必须跟随 Revision 更新，而不是冻结在首次扫描。
	CBindStorage Binds;
	Binds.Bind(KEY_X, "+hook");
	CCommandBindIndex Index;
	Index.EnsureFresh(Binds);
	EXPECT_EQ(Index.Find("+hook").m_Key, KEY_X);

	Binds.Bind(KEY_X, "");
	Binds.Bind(KEY_C, "+hook");
	EXPECT_TRUE(Index.EnsureFresh(Binds));
	EXPECT_EQ(Index.Find("+hook").m_Key, KEY_C);

	Binds.UnbindAll();
	Index.EnsureFresh(Binds);
	EXPECT_EQ(Index.Find("+hook").m_Key, KEY_UNKNOWN);
}

TEST(Binds, CommandIndexSkipsRebuildWhenRevisionIsUnchanged)
{
	CBindStorage Binds;
	Binds.Bind(KEY_X, "+hook");
	CCommandBindIndex Index;
	EXPECT_TRUE(Index.EnsureFresh(Binds));
	EXPECT_FALSE(Index.EnsureFresh(Binds));
}

TEST(Binds, RejectedAllocationPreservesOldCommandRevisionAndOtherModifier)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire"));
	ASSERT_TRUE(Binds.Bind(KEY_X, "+hook", false, 1 << KeyModifier::CTRL));
	const char *pOld = Binds.Get(KEY_X, KeyModifier::NONE);
	const uint64_t Revision = Binds.Revision();

	EXPECT_FALSE(Binds.Bind(KEY_X, "+left", false, KeyModifier::NONE, [](size_t) -> void * { return nullptr; }));
	EXPECT_EQ(Binds.Get(KEY_X, KeyModifier::NONE), pOld);
	EXPECT_STREQ(pOld, "+fire");
	EXPECT_STREQ(Binds.Get(KEY_X, 1 << KeyModifier::CTRL), "+hook");
	EXPECT_EQ(Binds.Revision(), Revision);
}

TEST(Binds, RejectedNewBindingLeavesSlotEmptyAndRevisionUnchanged)
{
	CBindStorage Binds;
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_X, "+fire", false, KeyModifier::NONE, [](size_t) -> void * { return nullptr; }));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "");
	EXPECT_EQ(Binds.Revision(), Revision);
}

TEST(Binds, RejectedAliasedReplacementKeepsBorrowedCommandAlive)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire;+hook"));
	const char *pCommand = Binds.Get(KEY_X, KeyModifier::NONE);
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_X, pCommand, false, KeyModifier::NONE, [](size_t) -> void * { return nullptr; }));
	EXPECT_EQ(Binds.Get(KEY_X, KeyModifier::NONE), pCommand);
	EXPECT_STREQ(pCommand, "+fire;+hook");
	EXPECT_EQ(Binds.Revision(), Revision);
}

TEST(Binds, FreeOnlyOccupiedSlotDoesNotRequestAllocation)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire"));
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_X, "+hook", true, KeyModifier::NONE, [](size_t) -> void * {
		ADD_FAILURE() << "occupied free-only binding requested allocation";
		return nullptr;
	}));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "+fire");
	EXPECT_EQ(Binds.Revision(), Revision);
}

TEST(Binds, UnbindingSucceedsWithoutAllocating)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire"));
	const uint64_t Revision = Binds.Revision();
	EXPECT_TRUE(Binds.Bind(KEY_X, "", false, KeyModifier::NONE, [](size_t) -> void * {
		ADD_FAILURE() << "empty binding requested allocation";
		return nullptr;
	}));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "");
	EXPECT_EQ(Binds.Revision(), Revision + 1);
}

TEST(Binds, RetryAfterAllocationFailurePublishesMigratedBindingOnce)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire"));
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_X, "tc_jump_hint 1", false, KeyModifier::NONE, [](size_t) -> void * { return nullptr; }));
	ASSERT_TRUE(Binds.Bind(KEY_X, "tc_jump_hint 1"));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "qm_jump_hint 1");
	EXPECT_EQ(Binds.Revision(), Revision + 1);
}

TEST(Binds, AllocationExceptionPreservesBindingAndRevision)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire"));
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_X, "+hook", false, KeyModifier::NONE, [](size_t) -> void * { throw std::bad_alloc(); }));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "+fire");
	EXPECT_EQ(Binds.Revision(), Revision);
}

TEST(Binds, AllocationLengthErrorPreservesBindingAndRevision)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_X, "+fire"));
	const uint64_t Revision = Binds.Revision();
	EXPECT_FALSE(Binds.Bind(KEY_X, "+hook", false, KeyModifier::NONE, [](size_t) -> void * { throw std::length_error("binding allocation rejected"); }));
	EXPECT_STREQ(Binds.Get(KEY_X, KeyModifier::NONE), "+fire");
	EXPECT_EQ(Binds.Revision(), Revision);
}

TEST(Binds, BindContainsCommandMatchesCompoundBindingParts)
{
	EXPECT_TRUE(BindContainsCommand("toggle_scoreboard_cursor; +spectate", "toggle_scoreboard_cursor"));
	EXPECT_TRUE(BindContainsCommand("toggle_scoreboard_cursor; +spectate", "+spectate"));
	EXPECT_TRUE(BindContainsCommand("  TOGGLE_SCOREBOARD_CURSOR ;+spectate", "toggle_scoreboard_cursor"));
	EXPECT_FALSE(BindContainsCommand("toggle_scoreboard_cursor_extra; +spectate", "toggle_scoreboard_cursor"));
	EXPECT_FALSE(BindContainsCommand("say \"toggle_scoreboard_cursor; +spectate\"", "toggle_scoreboard_cursor"));
	EXPECT_FALSE(BindContainsCommand("+left", "toggle_scoreboard_cursor"));
}
