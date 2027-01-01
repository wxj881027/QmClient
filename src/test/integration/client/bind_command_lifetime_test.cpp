#include <engine/shared/config.h>

#include <game/client/components/binds.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace
{
	struct SExecution
	{
		CBindStorage m_Binds;
		CActiveBindStorage m_ActiveBinds;
		std::string m_Source;
		int m_Markers = 0;
		std::vector<int> m_vStrokes;
	};

	void Mark(IConsole::IResult *, void *pUser)
	{
		++static_cast<SExecution *>(pUser)->m_Markers;
	}

	void OverwriteSource(IConsole::IResult *, void *pUser)
	{
		auto &Source = static_cast<SExecution *>(pUser)->m_Source;
		std::fill(Source.begin(), Source.end(), '#');
	}

	void ReplaceBinding(IConsole::IResult *, void *pUser)
	{
		auto &State = *static_cast<SExecution *>(pUser);
		EXPECT_TRUE(State.m_Binds.Bind(KEY_X, "+hook"));
	}

	void ClearBindings(IConsole::IResult *, void *pUser)
	{
		static_cast<SExecution *>(pUser)->m_Binds.UnbindAll();
	}

	void RecordStroke(IConsole::IResult *pResult, void *pUser)
	{
		static_cast<SExecution *>(pUser)->m_vStrokes.push_back(pResult->GetInteger(0));
	}

	void ClearActiveBinds(IConsole::IResult *, void *pUser)
	{
		static_cast<SExecution *>(pUser)->m_ActiveBinds.Clear();
	}
}

TEST(BindCommandSerialization, EscapedBindingRoundTripsThroughConsole)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	std::vector<std::string> vReloaded;
	pConsole->Register("bind", "s[key] ?r[command]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUser) {
		auto &vArguments = *static_cast<std::vector<std::string> *>(pUser);
		vArguments.emplace_back(pResult->GetString(0));
		vArguments.emplace_back(pResult->GetString(1)); }, &vReloaded, "");

	const std::string Command = R"(say "路径\文件"; +hook)" + std::string(12000, 'x');
	const auto Line = CBinds::FormatBindLine("ctrl+shift+q", Command);
	ASSERT_TRUE(Line.has_value());
	pConsole->ExecuteLine(Line->c_str());
	EXPECT_EQ(vReloaded, (std::vector<std::string>{"ctrl+shift+q", Command}));
}

TEST(BindCommandLifetime, CallbackOverwritingSourceCannotReplaceRemainingCommands)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	State.m_Source = "mutate;mark";
	pConsole->Register("mutate", "", CFGFLAG_CLIENT, OverwriteSource, &State, "");
	pConsole->Register("mark", "", CFGFLAG_CLIENT, Mark, &State, "");

	CBinds::ExecuteCommand(pConsole.get(), State.m_Source.c_str(), false, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_Source, std::string(11, '#'));
	EXPECT_EQ(State.m_Markers, 1);
}

TEST(BindCommandLifetime, RebindingOwnSlotPreservesOriginalCommandTail)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	ASSERT_TRUE(State.m_Binds.Bind(KEY_X, "replace;mark"));
	pConsole->Register("replace", "", CFGFLAG_CLIENT, ReplaceBinding, &State, "");
	pConsole->Register("mark", "", CFGFLAG_CLIENT, Mark, &State, "");

	CBinds::ExecuteCommand(pConsole.get(), State.m_Binds.Get(KEY_X, KeyModifier::NONE), false, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_STREQ(State.m_Binds.Get(KEY_X, KeyModifier::NONE), "+hook");
	EXPECT_EQ(State.m_Markers, 1);
}

TEST(BindCommandLifetime, UnbindAllDuringExecutionPreservesOriginalCommandTail)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	ASSERT_TRUE(State.m_Binds.Bind(KEY_X, "clear;mark"));
	ASSERT_TRUE(State.m_Binds.Bind(KEY_Y, "+left"));
	pConsole->Register("clear", "", CFGFLAG_CLIENT, ClearBindings, &State, "");
	pConsole->Register("mark", "", CFGFLAG_CLIENT, Mark, &State, "");

	CBinds::ExecuteCommand(pConsole.get(), State.m_Binds.Get(KEY_X, KeyModifier::NONE), false, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_STREQ(State.m_Binds.Get(KEY_X, KeyModifier::NONE), "");
	EXPECT_STREQ(State.m_Binds.Get(KEY_Y, KeyModifier::NONE), "");
	EXPECT_EQ(State.m_Markers, 1);
}

TEST(BindCommandLifetime, ReleaseStrokeKeepsTailAfterSourceChanges)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	State.m_Source = "+mutate;+fire";
	pConsole->Register("+mutate", "", CFGFLAG_CLIENT, OverwriteSource, &State, "");
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");

	CBinds::ExecuteCommand(pConsole.get(), State.m_Source.c_str(), false, 0, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{0}));
}

TEST(BindCommandLifetime, GoresAddsPreviousWeaponOnlyWhenMissing)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");
	pConsole->Register("+prevweapon", "", CFGFLAG_CLIENT, RecordStroke, &State, "");

	CBinds::ExecuteCommand(pConsole.get(), "+fire", true, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{1, 1}));
	State.m_vStrokes.clear();
	CBinds::ExecuteCommand(pConsole.get(), "+fire;+prevweapon", true, 0, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{0, 0}));
}

TEST(BindCommandLifetime, GoresDisabledKeepsFireStrokeAlone)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");
	pConsole->Register("+prevweapon", "", CFGFLAG_CLIENT, RecordStroke, &State, "");

	CBinds::ExecuteCommand(pConsole.get(), "+fire", false, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{1}));
}

TEST(BindCommandLifetime, NullAndEmptyCommandsDoNotInvokeCallbacks)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	pConsole->Register("mark", "", CFGFLAG_CLIENT, Mark, &State, "");
	CBinds::ExecuteCommand(pConsole.get(), nullptr, true, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	CBinds::ExecuteCommand(pConsole.get(), "", true, 1, IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_Markers, 0);
}

TEST(BindCommandLifetime, RefreshKeepsStrokedTailAfterMutationAndSkipsOtherCommands)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	State.m_Source = "+mutate;mark;+fire";
	pConsole->Register("+mutate", "", CFGFLAG_CLIENT, OverwriteSource, &State, "");
	pConsole->Register("mark", "", CFGFLAG_CLIENT, Mark, &State, "");
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");

	CBinds::RefreshCommand(pConsole.get(), State.m_Source.c_str(), IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{1}));
	EXPECT_EQ(State.m_Markers, 0);
}

TEST(BindCommandLifetime, RefreshSurvivesRebindingOwnSlot)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	ASSERT_TRUE(State.m_Binds.Bind(KEY_X, "+replace;+fire"));
	pConsole->Register("+replace", "", CFGFLAG_CLIENT, ReplaceBinding, &State, "");
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");

	CBinds::RefreshCommand(pConsole.get(), State.m_Binds.Get(KEY_X, KeyModifier::NONE), IConsole::CLIENT_ID_UNSPECIFIED);
	EXPECT_STREQ(State.m_Binds.Get(KEY_X, KeyModifier::NONE), "+hook");
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{1}));
}

TEST(BindCommandLifetime, ReleaseCommandCanResetActiveRecordsWhileTailContinues)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	pConsole->Register("+clear_active", "", CFGFLAG_CLIENT, ClearActiveBinds, &State, "");
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");
	ASSERT_TRUE(State.m_ActiveBinds.Press(KEY_X, KeyModifier::NONE, []() {}));
	const auto Id = State.m_ActiveBinds.Find([](const CActiveBindStorage::CActiveBind &Bind) { return Bind.m_Key == KEY_X; });
	ASSERT_NE(Id, 0u);

	EXPECT_TRUE(State.m_ActiveBinds.Update(Id, [&](CActiveBindStorage::CActiveBind &Bind) {
		CBinds::ExecuteCommand(pConsole.get(), "+clear_active;+fire", false, 0, IConsole::CLIENT_ID_UNSPECIFIED);
		EXPECT_EQ(Bind.m_Key, KEY_X);
		return false;
	}));
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{0}));
	EXPECT_EQ(State.m_ActiveBinds.Find([](const CActiveBindStorage::CActiveBind &) { return true; }), 0u);
}

TEST(BindCommandLifetime, OverlayReleaseEndsTheOriginalFireWithoutExecutingReboundCommands)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, RecordStroke, &State, "");
	pConsole->Register("+mark", "", CFGFLAG_CLIENT, Mark, &State, "");
	ASSERT_TRUE(State.m_Binds.Bind(KEY_X, "+fire"));
	ASSERT_TRUE(State.m_ActiveBinds.Press(KEY_X, KeyModifier::NONE, [&]() {
		CBinds::ExecuteCommand(pConsole.get(), State.m_Binds.Get(KEY_X, KeyModifier::NONE), false, true, IConsole::CLIENT_ID_UNSPECIFIED);
		State.m_ActiveBinds.Pressing()->Button(0, CGameplayBindRelease::EButton::FIRE, true);
	}));
	ASSERT_TRUE(State.m_Binds.Bind(KEY_X, "+mark"));
	State.m_ActiveBinds.RetainReleases();
	const auto Id = State.m_ActiveBinds.Find([](const auto &Bind) { return Bind.m_Key == KEY_X; });
	ASSERT_TRUE(State.m_ActiveBinds.Update(Id, [&](CActiveBindStorage::CActiveBind &Bind) {
		Bind.m_Gameplay.ReleaseToConsole(0, pConsole.get());
		return false;
	}));
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{1, 0}));
	EXPECT_EQ(State.m_Markers, 0);
}

TEST(BindCommandLifetime, MenuMouseHoldSeparatesFireFromTheAppendedGoresWeaponSwitch)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	CActiveBindStorage Binds;
	using EButton = CGameplayBindRelease::EButton;
	struct SAction
	{
		CActiveBindStorage &m_Binds;
		EButton m_Button;
		std::vector<int> m_vStrokes;
	};
	SAction Fire{Binds, EButton::FIRE, {}};
	SAction Prev{Binds, EButton::PREV, {}};
	const auto Record = [](IConsole::IResult *pResult, void *pUser) {
		auto &Action = *static_cast<SAction *>(pUser);
		const int Stroke = pResult->GetInteger(0);
		Action.m_vStrokes.push_back(Stroke);
		if(auto *pPress = Action.m_Binds.Pressing())
			pPress->Button(0, Action.m_Button, Stroke != 0);
	};
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, Record, &Fire, "");
	pConsole->Register("+prevweapon", "", CFGFLAG_CLIENT, Record, &Prev, "");
	ASSERT_TRUE(Binds.Press(KEY_MOUSE_1, KeyModifier::NONE, [&] {
		CBinds::ExecuteCommand(pConsole.get(), "+fire", true, true, IConsole::CLIENT_ID_UNSPECIFIED);
	}));
	const auto Id = Binds.Find([](const auto &Bind) { return Bind.m_Key == KEY_MOUSE_1; });
	ASSERT_TRUE(Binds.Update(Id, [&](auto &Bind) {
		Bind.TakeMenuReleases(KEY_MOUSE_1, 0).ReleaseToConsole(0, pConsole.get());
		return Bind.MenuHeld();
	}));
	EXPECT_EQ(Fire.m_vStrokes, (std::vector<int>{1}));
	EXPECT_EQ(Prev.m_vStrokes, (std::vector<int>{1, 0}));
	Binds.RetainReleases();
	ASSERT_TRUE(Binds.Update(Id, [&](auto &Bind) {
		EXPECT_TRUE(Bind.ResumeMenuHold(0));
		Bind.m_Gameplay.ReleaseToConsole(0, pConsole.get());
		return false;
	}));
	EXPECT_EQ(Fire.m_vStrokes, (std::vector<int>{1, 0}));
	EXPECT_EQ(Prev.m_vStrokes, (std::vector<int>{1, 0}));
}

TEST(BindCommandLifetime, InterruptedDummyBindReleasesOnlyTemporaryControlAndRestoresThroughTheConsole)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	struct SButtons
	{
		CGameplayBindRelease m_Held;
		std::vector<std::string> m_vReleased;
	} Buttons;
	const auto Toggle = [](IConsole::IResult *pResult, void *pUser) {
		auto &State = *static_cast<SButtons *>(pUser);
		if(pResult->GetInteger(0))
			State.m_Held.Toggle(*pResult);
		else
			State.m_vReleased.emplace_back(pResult->GetString(1));
	};
	pConsole->Register("+toggle", "s[name] s[on] s[off]", CFGFLAG_CLIENT, Toggle, &Buttons, "");
	pConsole->Register("+toggle_restore", "s[name] s[on]", CFGFLAG_CLIENT, Toggle, &Buttons, "");
	CBinds::ExecuteCommand(pConsole.get(), "+toggle cl_dummy_control 1 0; +toggle_restore cl_dummy_hook 1; +toggle cl_dummy 1 0", false, true, IConsole::CLIENT_ID_UNSPECIFIED);
	Buttons.m_Held.ReleaseToConsole(0, pConsole.get());
	Buttons.m_Held.ReleaseToConsole(0, pConsole.get());
	EXPECT_EQ(Buttons.m_vReleased, (std::vector<std::string>{"cl_dummy_control", "cl_dummy_hook"}));
}

TEST(BindCommandLifetime, ReplacedComboOnlyReleasesTheActionsThatActuallyRan)
{
	auto pConsole = CreateConsole(CFGFLAG_CLIENT);
	SExecution State;
	pConsole->Register("+fire", "", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUser) {
		auto &Execution = *static_cast<SExecution *>(pUser);
		RecordStroke(pResult, pUser);
		if(auto *pPress = Execution.m_ActiveBinds.Pressing())
			pPress->Button(0, CGameplayBindRelease::EButton::FIRE, pResult->GetInteger(0) != 0); }, &State, "");
	pConsole->Register("replace", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) {
		auto &Execution = *static_cast<SExecution *>(pUser);
		ASSERT_TRUE(Execution.m_Binds.Bind(KEY_X, "+mark"));
		Execution.m_ActiveBinds.BindingChanged({KEY_X, KeyModifier::NONE}); }, &State, "");
	pConsole->Register("+mark", "", CFGFLAG_CLIENT, Mark, &State, "");
	ASSERT_TRUE(State.m_Binds.Bind(KEY_X, "replace; +fire"));
	ASSERT_TRUE(State.m_ActiveBinds.Press(KEY_X, KeyModifier::NONE, [&] {
		CBinds::ExecuteCommand(pConsole.get(), State.m_Binds.Get(KEY_X, KeyModifier::NONE), false, true, IConsole::CLIENT_ID_UNSPECIFIED);
	}));
	EXPECT_STREQ(State.m_Binds.Get(KEY_X, KeyModifier::NONE), "+mark");
	EXPECT_FALSE(State.m_ActiveBinds.CanRepeat(KEY_X));
	const auto Id = State.m_ActiveBinds.Find([](const auto &Bind) { return Bind.m_Key == KEY_X; });
	ASSERT_TRUE(State.m_ActiveBinds.Update(Id, [&](CActiveBindStorage::CActiveBind &Bind) {
		EXPECT_EQ(Bind.m_State, CActiveBindStorage::CActiveBind::EState::RELEASE_ONLY);
		Bind.m_Gameplay.ReleaseToConsole(0, pConsole.get());
		return false;
	}));
	EXPECT_EQ(State.m_vStrokes, (std::vector<int>{1, 0}));
	EXPECT_EQ(State.m_Markers, 0);
}
