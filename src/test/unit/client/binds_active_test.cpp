#include <game/client/components/binds.h>

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace
{
	using CRecord = CActiveBindStorage::CActiveBind;

	CActiveBindStorage::CId FindKey(const CActiveBindStorage &Binds, int Key)
	{
		return Binds.Find([&](const CRecord &Bind) { return Bind.m_Key == Key; });
	}

	std::vector<int> Keys(CActiveBindStorage &Binds)
	{
		std::vector<int> vKeys;
		Binds.Visit([&](const CRecord &Bind) { vKeys.push_back(Bind.m_Key); });
		return vKeys;
	}
}

TEST(ActiveBinds, PressPublishesRecordOnlyAfterCallbackReturns)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, 1 << KeyModifier::CTRL, [&]() {
		EXPECT_EQ(FindKey(Binds, KEY_X), 0u);
	}));
	const auto Id = FindKey(Binds, KEY_X);
	ASSERT_NE(Id, 0u);
	EXPECT_TRUE(Binds.Update(Id, [](CRecord &Bind) {
		EXPECT_EQ(Bind.m_ModifierMask, 1 << KeyModifier::CTRL);
		return true;
	}));
}

TEST(ActiveBinds, ResetDuringPressPreservesCompletedPressReleaseTracking)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
	EXPECT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() { Binds.Clear(); }));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X}));
}

TEST(ActiveBinds, NestedPressKeepsBothRecordsInPublicationOrder)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
	}));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_Y, KEY_X}));
}

TEST(ActiveBinds, ThrowingPressLeavesNoRecordAndLaterPressCanPublish)
{
	CActiveBindStorage Binds;
	EXPECT_THROW(Binds.Press(KEY_X, KeyModifier::NONE, []() { throw std::runtime_error("command failed"); }), std::runtime_error);
	EXPECT_EQ(FindKey(Binds, KEY_X), 0u);
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X}));
}

TEST(ActiveBinds, ResetInsideNestedPressKeepsCompletedAdmissions)
{
	CActiveBindStorage Binds;
	EXPECT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		EXPECT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, [&]() { Binds.Clear(); }));
		ASSERT_TRUE(Binds.Press(KEY_Z, KeyModifier::NONE, []() {}));
	}));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_Y, KEY_Z, KEY_X}));
}

TEST(ActiveBinds, RetainedShortcutStateIsCommittedAfterCallback)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	const auto Id = FindKey(Binds, KEY_X);
	ASSERT_TRUE(Binds.Update(Id, [](CRecord &Bind) {
		EXPECT_TRUE(Bind.m_ShortcutState.ReleaseWhileUnfocused("+scoreboard;+fire", [](const char *) {}));
		return true;
	}));
	EXPECT_TRUE(Binds.Update(Id, [](CRecord &Bind) {
		EXPECT_TRUE(Bind.m_ShortcutState.WaitingForFocusReturn());
		EXPECT_STREQ(Bind.m_ShortcutState.Command(nullptr), "+scoreboard");
		return true;
	}));
}

TEST(ActiveBinds, ClearingDuringRestrictionDoesNotDestroyCurrentRecord)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	const auto Id = FindKey(Binds, KEY_X);
	int Releases = 0;
	ASSERT_TRUE(Binds.Update(Id, [&](CRecord &Bind) {
		EXPECT_TRUE(Bind.m_ShortcutState.Restrict("+scoreboard;+fire;+left", [&](const char *) {
			++Releases;
			Binds.Clear();
		}));
		EXPECT_STREQ(Bind.m_ShortcutState.Command(nullptr), "+scoreboard");
		return true;
	}));
	EXPECT_EQ(Releases, 2);
	EXPECT_TRUE(Keys(Binds).empty());
}

TEST(ActiveBinds, ClearingAndRepressingSameKeyCannotEraseReplacement)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	const auto OldId = FindKey(Binds, KEY_X);
	ASSERT_TRUE(Binds.Update(OldId, [&](CRecord &) {
		Binds.Clear();
		EXPECT_TRUE(Binds.Press(KEY_X, 1 << KeyModifier::CTRL, []() {}));
		return false;
	}));
	const auto NewId = FindKey(Binds, KEY_X);
	ASSERT_NE(NewId, 0u);
	EXPECT_NE(NewId, OldId);
	EXPECT_FALSE(Binds.Erase(OldId));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X}));
}

TEST(ActiveBinds, ErasingAndRepressingSameKeyCannotOverwriteReplacementState)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	const auto OldId = FindKey(Binds, KEY_X);
	ASSERT_TRUE(Binds.Update(OldId, [&](CRecord &Bind) {
		EXPECT_TRUE(Bind.m_ShortcutState.Restrict("+scoreboard", [](const char *) {}));
		EXPECT_TRUE(Binds.Erase(OldId));
		EXPECT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
		return true;
	}));
	const auto NewId = FindKey(Binds, KEY_X);
	ASSERT_NE(NewId, 0u);
	EXPECT_TRUE(Binds.Update(NewId, [](CRecord &Bind) {
		EXPECT_FALSE(Bind.m_ShortcutState.Restricted());
		return true;
	}));
}

TEST(ActiveBinds, VisitStopsUsingClearedRecords)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
	std::vector<int> vVisited;
	Binds.Visit([&](const CRecord &Bind) {
		Binds.Clear();
		vVisited.push_back(Bind.m_Key);
	});
	EXPECT_EQ(vVisited, (std::vector<int>{KEY_X}));
	EXPECT_TRUE(Keys(Binds).empty());
}

TEST(ActiveBinds, VisitDoesNotConsumeRecordsAddedByCallback)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
	std::vector<int> vVisited;
	Binds.Visit([&](const CRecord &Bind) {
		vVisited.push_back(Bind.m_Key);
		if(Bind.m_Key == KEY_X)
			EXPECT_TRUE(Binds.Press(KEY_Z, KeyModifier::NONE, []() {}));
	});
	EXPECT_EQ(vVisited, (std::vector<int>{KEY_X, KEY_Y}));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X, KEY_Y, KEY_Z}));
}

TEST(ActiveBinds, VisitCanEraseCurrentRecordWithoutSkippingNext)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
	std::vector<int> vVisited;
	Binds.Visit([&](const CRecord &Bind) {
		EXPECT_TRUE(Binds.Erase(Bind.m_Id));
		vVisited.push_back(Bind.m_Key);
	});
	EXPECT_EQ(vVisited, (std::vector<int>{KEY_X, KEY_Y}));
	EXPECT_TRUE(Keys(Binds).empty());
}

TEST(ActiveBinds, RestrictionIsVisibleToReentrantQueriesBeforeCallbackReturns)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	const auto Id = FindKey(Binds, KEY_X);
	EXPECT_TRUE(Binds.Update(Id, [&](CRecord &Bind) {
		EXPECT_TRUE(Bind.m_ShortcutState.Restrict("+scoreboard;+fire", [&](const char *) {
			EXPECT_EQ(Binds.Find([](const CRecord &Current) { return Current.m_ShortcutState.Restricted(); }), Id);
		}));
		return true;
	}));
}

TEST(ActiveBinds, ThrowingOuterPressPreservesCompletedNestedPress)
{
	CActiveBindStorage Binds;
	EXPECT_THROW(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		EXPECT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
		throw std::runtime_error("outer command failed after nested press");
	}),
		std::runtime_error);
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_Y}));
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_Y, KEY_X}));
}

TEST(ActiveBinds, MissingIdentityDoesNotInvokeStateCallback)
{
	CActiveBindStorage Binds;
	EXPECT_FALSE(Binds.Update(0, [](CRecord &) {
		ADD_FAILURE() << "missing identity invoked callback";
		return false;
	}));
	EXPECT_FALSE(Binds.Erase(0));
}

TEST(ActiveBinds, NestedPressAndExceptionRestoreTheOuterActionOwner)
{
	CActiveBindStorage Binds;
	EXPECT_EQ(Binds.Pressing(), nullptr);
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		auto *pOuter = Binds.Pressing();
		ASSERT_NE(pOuter, nullptr);
		pOuter->Button(0, CGameplayBindRelease::EButton::HOOK, true);
		EXPECT_THROW(Binds.Press(KEY_Y, KeyModifier::NONE, [&]() {
			EXPECT_NE(Binds.Pressing(), pOuter);
			throw std::runtime_error("cancel nested input");
		}),
			std::runtime_error);
		EXPECT_EQ(Binds.Pressing(), pOuter);
	}));
	EXPECT_EQ(Binds.Pressing(), nullptr);
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X}));
}

TEST(ActiveBinds, ClosingOverlayKeepsOnlyTheReleaseAndCannotStartAnActionFromRepeat)
{
	CActiveBindStorage Binds;
	// 在聊天框内开始的按键没有游戏绑定，关掉聊天后不能靠重复事件变成移动。
	EXPECT_FALSE(Binds.CanRepeat(KEY_A));
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::HOOK, true);
	}));
	ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, []() {}));
	EXPECT_TRUE(Binds.CanRepeat(KEY_X));
	Binds.RetainReleases();
	Binds.RetainReleases();
	EXPECT_FALSE(Binds.CanRepeat(KEY_X));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X}));
	std::vector<std::string> vReleased;
	ASSERT_TRUE(Binds.Update(FindKey(Binds, KEY_X), [&](CRecord &Bind) {
		EXPECT_EQ(Bind.m_State, CRecord::EState::RELEASE_ONLY);
		Bind.m_Gameplay.Release(0, [&](const char *pAction) { vReleased.emplace_back(pAction); });
		return false;
	}));
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+hook"}));
	EXPECT_TRUE(Keys(Binds).empty());
}

TEST(ActiveBinds, MenuMouseReleaseKeepsTheActionUntilTheNextGameplayClick)
{
	using EButton = CGameplayBindRelease::EButton;
	for(const auto &[Key, Action, pCommand] : {
		    std::tuple{KEY_MOUSE_1, EButton::FIRE, "+fire"},
		    std::tuple{KEY_MOUSE_2, EButton::HOOK, "+hook"},
		    std::tuple{KEY_MOUSE_4, EButton::JUMP, "+jump"},
		    std::tuple{KEY_MOUSE_5, EButton::LEFT, "+left"},
		    std::tuple{KEY_MOUSE_9, EButton::RIGHT, "+right"}})
	{
		CActiveBindStorage Binds;
		ASSERT_TRUE(Binds.Press(Key, KeyModifier::NONE, [&] { Binds.Pressing()->Button(0, Action, true); }));
		const auto Id = FindKey(Binds, Key);
		std::vector<std::string> vReleased;
		const auto Send = [&](const char *pCommandToRelease) { vReleased.emplace_back(pCommandToRelease); };
		ASSERT_TRUE(Binds.Update(Id, [&](CRecord &Bind) {
			Bind.TakeMenuReleases(Key, 0).Release(0, Send);
			return Bind.MenuHeld();
		}));
		EXPECT_TRUE(vReleased.empty());
		EXPECT_FALSE(Binds.CanRepeat(Key));
		Binds.RetainReleases();
		Binds.RetainReleases();
		ASSERT_TRUE(Binds.Update(Id, [&](CRecord &Bind) {
			EXPECT_TRUE(Bind.MenuHeld());
			EXPECT_FALSE(Bind.TakeMenuReleases(Key, 0).Pending());
			EXPECT_TRUE(Bind.ResumeMenuHold(0));
			EXPECT_FALSE(Bind.MenuHeld());
			EXPECT_FALSE(Bind.ResumeMenuHold(0));
			return true;
		}));
		EXPECT_FALSE(Binds.CanRepeat(Key));
		ASSERT_TRUE(Binds.Update(Id, [&](CRecord &Bind) {
			Bind.m_Gameplay.Release(0, Send);
			return false;
		}));
		EXPECT_EQ(vReleased, (std::vector<std::string>{pCommand}));
		EXPECT_TRUE(Keys(Binds).empty());
	}
}

TEST(ActiveBinds, MenuKeepsOnlyMouseActionsAndReleasesWeaponChangesAndTemporarySettings)
{
	using EButton = CGameplayBindRelease::EButton;
	CRecord Bind(KEY_MOUSE_1, KeyModifier::NONE, 1);
	Bind.m_Gameplay.Button(1, EButton::FIRE, true);
	Bind.m_Gameplay.Button(1, EButton::HOOK, true);
	Bind.m_Gameplay.Button(1, EButton::PREV, true);
	Bind.m_Gameplay.Toggle("cl_dummy_hammer", true, false, 0);
	std::vector<std::string> vReleased;
	const auto Send = [&](const char *pCommand) { vReleased.emplace_back(pCommand); };
	Bind.TakeMenuReleases(KEY_MOUSE_1, 1).Release(1, Send);
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+prevweapon", "+toggle cl_dummy_hammer 0 0"}));
	ASSERT_TRUE(Bind.ResumeMenuHold(1));
	vReleased.clear();
	Bind.m_Gameplay.Release(1, Send);
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+hook", "+fire"}));
}

TEST(ActiveBinds, MenuHoldCannotConsumeTheOtherPlayersPress)
{
	CRecord Bind(KEY_MOUSE_2, KeyModifier::NONE, 1);
	Bind.m_Gameplay.Button(0, CGameplayBindRelease::EButton::HOOK, true);
	EXPECT_FALSE(Bind.TakeMenuReleases(KEY_MOUSE_2, 0).Pending());
	ASSERT_TRUE(Bind.MenuHeld());
	EXPECT_FALSE(Bind.ResumeMenuHold(1));
	Bind.m_Gameplay.Release(1, [](const char *) { ADD_FAILURE() << "released the other player's hook"; });
}

TEST(ActiveBinds, KeyboardWheelAndModifierReleasesCannotLatchMouseActions)
{
	for(const int Key : {KEY_X, KEY_MOUSE_WHEEL_UP, KEY_MOUSE_2})
	{
		CRecord Bind(Key, 1 << KeyModifier::CTRL, 1);
		Bind.m_Gameplay.Button(0, CGameplayBindRelease::EButton::HOOK, true);
		const int ReleasedKey = Key == KEY_MOUSE_2 ? KEY_LCTRL : Key;
		std::vector<std::string> vReleased;
		Bind.TakeMenuReleases(ReleasedKey, 0).Release(0, [&](const char *pCommand) { vReleased.emplace_back(pCommand); });
		EXPECT_EQ(vReleased, (std::vector<std::string>{"+hook"}));
		EXPECT_FALSE(Bind.MenuHeld());
	}
}

TEST(ActiveBinds, FocusLossEndsMenuHoldWithoutReplayingTheBind)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_MOUSE_2, KeyModifier::NONE, [&] {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::HOOK, true);
	}));
	ASSERT_TRUE(Binds.Update(FindKey(Binds, KEY_MOUSE_2), [](CRecord &Bind) {
		EXPECT_FALSE(Bind.TakeMenuReleases(KEY_MOUSE_2, 0).Pending());
		return Bind.MenuHeld();
	}));
	std::vector<std::string> vReleased;
	Binds.FocusLost([](const CRecord &) { return "+hook;+scoreboard"; }, [&](CRecord &Bind) {
		Bind.m_Gameplay.Release(0, [&](const char *pCommand) { vReleased.emplace_back(pCommand); });
	});
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+hook"}));
	EXPECT_TRUE(Keys(Binds).empty());
}

TEST(ActiveBinds, MissingFocusReleaseKeepsScreenshotPanelWithoutRunningOtherBoundCommands)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::LEFT, true);
	}));
	ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, [&]() {
		Binds.Pressing()->Toggle("cl_dummy_hook", true, false, 0);
	}));
	std::vector<std::string> vReleased;
	const auto Get = [](const CRecord &Bind) {
		return Bind.m_Key == KEY_X ? "+scoreboard; +left; +toggle cl_dummy 1 0; disconnect" : "+toggle cl_dummy_hook 1 0";
	};
	const auto Release = [&](CRecord &Bind) {
		Bind.m_Gameplay.Release(0, [&](const char *pAction) { vReleased.emplace_back(pAction); });
	};
	Binds.FocusLost(Get, Release);
	Binds.FocusLost(Get, Release);
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+left", "+toggle cl_dummy_hook 0 0"}));
	EXPECT_EQ(Keys(Binds), (std::vector<int>{KEY_X}));
	ASSERT_TRUE(Binds.Update(FindKey(Binds, KEY_X), [](CRecord &Bind) {
		EXPECT_TRUE(Bind.m_ShortcutState.ReleaseOnFocusReturn(true));
		EXPECT_STREQ(Bind.m_ShortcutState.Command(nullptr), "+scoreboard");
		return false;
	}));
}

TEST(ActiveBinds, ClearingAndRepressingDuringFocusLossDoesNotCancelNewPress)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&]() {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::FIRE, true);
	}));
	const auto Replace = [&](const char *) {
		Binds.Clear();
		ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, []() {}));
	};
	const auto Get = [](const CRecord &) { return "+fire"; };
	Binds.FocusLost(Get, [&](CRecord &Bind) { Bind.m_Gameplay.Release(0, Replace); });
	EXPECT_TRUE(Binds.CanRepeat(KEY_X));
}

TEST(ActiveBinds, SessionResetReleasesTemporarySettingsWithoutPressingKeysOnTheNextTee)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&] {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::HOOK, true);
		Binds.Pressing()->Toggle("cl_dummy_control", true, true, 0);
	}));
	std::vector<std::string> vActions;
	auto Restore = [&](CGameplayBindRelease &Held) {
		Held.Release(-1, [&](const char *pCommand) {
			vActions.emplace_back(pCommand);
			Binds.Press(KEY_Y, KeyModifier::NONE, [] {});
		});
	};
	Binds.EndSession(Restore);
	EXPECT_FALSE(Binds.CanRepeat(KEY_X));
	EXPECT_TRUE(Binds.CanRepeat(KEY_Y));
	Binds.EndSession(Restore);
	EXPECT_EQ(vActions, (std::vector<std::string>{"+toggle_restore cl_dummy_control 0"}));
}

TEST(ActiveBinds, ChangingOneChordProtectsOnlyItsPendingGameActions)
{
	CActiveBindStorage Binds;
	const int Shift = 1 << KeyModifier::SHIFT;
	ASSERT_TRUE(Binds.Press(KEY_X, Shift, [&] {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::NEXT, true);
		Binds.Pressing()->Toggle("cl_dummy_hammer", true, false, 0);
	}));
	ASSERT_TRUE(Binds.Press(KEY_Y, Shift, [&] {
		Binds.Pressing()->Button(0, CGameplayBindRelease::EButton::HOOK, true);
	}));
	Binds.BindingChanged({KEY_X, KeyModifier::NONE});
	EXPECT_TRUE(Binds.CanRepeat(KEY_X));
	Binds.BindingChanged({KEY_X, Shift});
	Binds.BindingChanged({KEY_X, Shift});
	EXPECT_FALSE(Binds.CanRepeat(KEY_X));
	EXPECT_TRUE(Binds.CanRepeat(KEY_Y));

	std::vector<std::string> vReleased;
	const auto Get = [](const CRecord &Bind) {
		EXPECT_EQ(Bind.m_Key, KEY_Y);
		return "+hook";
	};
	const auto Release = [&](CRecord &Bind) {
		Bind.m_Gameplay.Release(0, [&](const char *pCommand) { vReleased.emplace_back(pCommand); });
	};
	Binds.FocusLost(Get, Release);
	Binds.FocusLost(Get, Release);
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+nextweapon", "+toggle cl_dummy_hammer 0 0", "+hook"}));
	EXPECT_TRUE(Keys(Binds).empty());
}

TEST(ActiveBinds, NestedRebindBeforeAnOuterActionStillPairsThatAction)
{
	CActiveBindStorage Binds;
	ASSERT_TRUE(Binds.Press(KEY_X, KeyModifier::NONE, [&] {
		ASSERT_TRUE(Binds.Press(KEY_Y, KeyModifier::NONE, [&] {
			Binds.BindingChanged();
		}));
		Binds.Pressing()->Button(1, CGameplayBindRelease::EButton::FIRE, true);
	}));
	EXPECT_FALSE(Binds.CanRepeat(KEY_X));
	EXPECT_TRUE(Binds.CanRepeat(KEY_Y));
	std::vector<std::string> vReleased;
	ASSERT_TRUE(Binds.Update(FindKey(Binds, KEY_X), [&](CRecord &Bind) {
		Bind.m_Gameplay.Release(1, [&](const char *pCommand) { vReleased.emplace_back(pCommand); });
		return false;
	}));
	EXPECT_EQ(vReleased, (std::vector<std::string>{"+fire"}));
}
