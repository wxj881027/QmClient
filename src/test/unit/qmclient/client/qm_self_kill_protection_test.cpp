// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/qmclient/self_kill_protection.h>

#include <gtest/gtest.h>
#include <test/test.h>

// 默认不拦截：没配置自动开启、玩家也没按键时，K 键必须照常发出去。
// 这条是"自杀保护莫名其妙自己开了"的回归线：默认状态只能是关闭。
TEST(QmSelfKillProtection, DefaultsToOffAndNeverAutoEnablesWithoutADelay)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0);
	Protection.BeginRound();
	EXPECT_FALSE(Protection.BlocksKill());

	// 不给延迟，跑多久都不该自己切到拦截。
	for(int Step = 0; Step < 600; ++Step)
		EXPECT_FALSE(Protection.Update(1.0f));
	EXPECT_FALSE(Protection.BlocksKill());
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 0.0f);
}

// 手动按键是唯一直接开启途径，而且不会被后续帧或自动计时改回来。
TEST(QmSelfKillProtection, ManualToggleSurvivesTheAutoEnableTimer)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0);
	Protection.BeginRound();

	Protection.SetEnabled(true);
	EXPECT_TRUE(Protection.BlocksKill());

	// 玩家自己关掉之后，本局不该再被任何帧重新打开。
	Protection.SetEnabled(false);
	for(int Step = 0; Step < 600; ++Step)
		EXPECT_FALSE(Protection.Update(1.0f));
	EXPECT_FALSE(Protection.BlocksKill());
}

// 玩家显式配置了延迟之后，只有到点那一次才开启，并且只回显一次。
TEST(QmSelfKillProtection, AutoEnableFiresExactlyOnceAfterTheConfiguredDelay)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 120);
	Protection.BeginRound();
	EXPECT_FALSE(Protection.BlocksKill());

	// 到点前一直保持关闭：前 119 秒都不该触发，剩余秒数逐秒递减。
	for(int Second = 0; Second < 119; ++Second)
	{
		EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 120.0f - static_cast<float>(Second));
		EXPECT_FALSE(Protection.Update(1.0f));
		EXPECT_FALSE(Protection.BlocksKill());
	}
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 1.0f);
	// 满 120 秒那一刻触发。
	EXPECT_TRUE(Protection.Update(1.0f));
	EXPECT_TRUE(Protection.BlocksKill());
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 0.0f);

	// 只触发一次：之后玩家手动关掉也不会被同一次延迟再打开。
	Protection.SetEnabled(false);
	for(int Step = 0; Step < 60; ++Step)
		EXPECT_FALSE(Protection.Update(1.0f));
	EXPECT_FALSE(Protection.BlocksKill());
}

// 换图 / 重连要重新计时，且开局状态回到配置默认值，
// 上一局自动开启的拦截不能漏到下一局的开局瞬间。
TEST(QmSelfKillProtection, BeginRoundRestartsTheTimerAndResetsTheState)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 60);
	Protection.BeginRound();
	for(int Second = 0; Second < 60; ++Second)
		Protection.Update(1.0f);
	EXPECT_TRUE(Protection.BlocksKill());

	Protection.BeginRound();
	EXPECT_FALSE(Protection.BlocksKill());
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 60.0f);

	// 离开对局同样回到默认值：菜单里不会残留拦截状态。
	Protection.EndRound();
	EXPECT_FALSE(Protection.BlocksKill());
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 0.0f);
	// 不在对局中不计时，回来之前不会自己走到开启。
	for(int Step = 0; Step < 600; ++Step)
		EXPECT_FALSE(Protection.Update(1.0f));
	EXPECT_FALSE(Protection.BlocksKill());
}

// 设置卡/控制台改配置要立即生效：改了默认值就当一次手动开关。
TEST(QmSelfKillProtection, ConfigChangeAppliesImmediatelyEvenMidRound)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0);
	Protection.BeginRound();
	EXPECT_FALSE(Protection.BlocksKill());

	Protection.Configure(true, 0);
	EXPECT_TRUE(Protection.BlocksKill());

	Protection.Configure(false, 0);
	EXPECT_FALSE(Protection.BlocksKill());

	// 只是改延迟不该改动当前拦截状态。
	Protection.Configure(false, 30);
	EXPECT_FALSE(Protection.BlocksKill());
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 30.0f);
}

// 已经开着的时候到点，不重复回显，但不影响它保持开启。
TEST(QmSelfKillProtection, AutoEnableKeepsAnAlreadyEnabledStateWithoutAnnouncingAgain)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 30);
	Protection.BeginRound();
	Protection.SetEnabled(true);
	for(int Second = 0; Second < 30; ++Second)
		EXPECT_FALSE(Protection.Update(1.0f));
	EXPECT_FALSE(Protection.Update(1.0f));
	EXPECT_TRUE(Protection.BlocksKill());
	// 触发之后计时不再冒出剩余秒数。
	EXPECT_FLOAT_EQ(Protection.SecondsUntilAutoEnable(), 0.0f);
}

// 拦截模式永远不放行，也不产生连按进度。
TEST(QmSelfKillProtection, BlockModeNeverCountsKillAttempts)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::BLOCK));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	for(int AttemptIndex = 0; AttemptIndex < 5; ++AttemptIndex)
	{
		const SQmSelfKillAttempt Attempt = Protection.RegisterKillAttempt(1000 + AttemptIndex * 10, 100, false);
		EXPECT_FALSE(Attempt.m_Allowed);
		EXPECT_FALSE(Attempt.m_Counted);
		EXPECT_FALSE(Attempt.m_Ignored);
		EXPECT_EQ(Attempt.m_Press, 0);
		EXPECT_EQ(Attempt.m_Required, 3);
	}
}

// 连按模式：同一时间窗内第 3 次才放行，放行后计数归零。
TEST(QmSelfKillProtection, TriplePressAllowsOnTheThirdCountedAttempt)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	SQmSelfKillAttempt Attempt = Protection.RegisterKillAttempt(1000, 100, false);
	EXPECT_FALSE(Attempt.m_Allowed);
	EXPECT_TRUE(Attempt.m_Counted);
	EXPECT_EQ(Attempt.m_Press, 1);

	Attempt = Protection.RegisterKillAttempt(1010, 100, false);
	EXPECT_FALSE(Attempt.m_Allowed);
	EXPECT_TRUE(Attempt.m_Counted);
	EXPECT_EQ(Attempt.m_Press, 2);

	Attempt = Protection.RegisterKillAttempt(1020, 100, false);
	EXPECT_TRUE(Attempt.m_Allowed);
	EXPECT_TRUE(Attempt.m_Counted);
	EXPECT_EQ(Attempt.m_Press, 3);

	// 放行后下一次重新从 1 开始。
	Attempt = Protection.RegisterKillAttempt(1030, 100, false);
	EXPECT_FALSE(Attempt.m_Allowed);
	EXPECT_EQ(Attempt.m_Press, 1);
}

// 时间窗从第一次计数开始；超时后下一次请求重新从 1 开始。
TEST(QmSelfKillProtection, TriplePressWindowExpiryRestartsTheCount)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	EXPECT_EQ(Protection.RegisterKillAttempt(1000, 100, false).m_Press, 1);
	// 超出窗口：第二次请求不算第二击，而是新序列的第一击。
	EXPECT_EQ(Protection.RegisterKillAttempt(1101, 100, false).m_Press, 1);
	EXPECT_EQ(Protection.RegisterKillAttempt(1150, 100, false).m_Press, 2);
	const SQmSelfKillAttempt Attempt = Protection.RegisterKillAttempt(1200, 100, false);
	EXPECT_TRUE(Attempt.m_Allowed);
	EXPECT_EQ(Attempt.m_Press, 3);
}

// 按住 K 的自动重复不推进连按，也不会重置窗口；真实按下三次才放行。
TEST(QmSelfKillProtection, RepeatedInputDoesNotAdvanceOrResetTheTriplePressCount)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	EXPECT_EQ(Protection.RegisterKillAttempt(1000, 100, false).m_Press, 1);
	SQmSelfKillAttempt Repeated = Protection.RegisterKillAttempt(1010, 100, true);
	EXPECT_TRUE(Repeated.m_Ignored);
	EXPECT_FALSE(Repeated.m_Counted);
	EXPECT_EQ(Repeated.m_Press, 0);

	EXPECT_EQ(Protection.RegisterKillAttempt(1020, 100, false).m_Press, 2);
	Repeated = Protection.RegisterKillAttempt(1030, 100, true);
	EXPECT_TRUE(Repeated.m_Ignored);
	EXPECT_FALSE(Repeated.m_Allowed);

	const SQmSelfKillAttempt Attempt = Protection.RegisterKillAttempt(1040, 100, false);
	EXPECT_TRUE(Attempt.m_Allowed);
	EXPECT_EQ(Attempt.m_Press, 3);
}

// 同一 tick 内执行多条 kill 命令（例如宏）不能一次算成多击。
TEST(QmSelfKillProtection, SameTickDuplicateKillCommandsDoNotDoubleCount)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	EXPECT_EQ(Protection.RegisterKillAttempt(1000, 100, false).m_Press, 1);
	SQmSelfKillAttempt Duplicate = Protection.RegisterKillAttempt(1000, 100, false);
	EXPECT_TRUE(Duplicate.m_Ignored);
	EXPECT_FALSE(Duplicate.m_Allowed);
	EXPECT_EQ(Protection.RegisterKillAttempt(1001, 100, false).m_Press, 2);
	EXPECT_TRUE(Protection.RegisterKillAttempt(1002, 100, false).m_Allowed);
}

// time_get() 在进程极早期可能正好为 0；第一击不能被“同 tick 去重”吞掉。
TEST(QmSelfKillProtection, TriplePressCountsTheFirstAttemptAtTickZero)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	const SQmSelfKillAttempt Attempt = Protection.RegisterKillAttempt(0, 100, false);
	EXPECT_TRUE(Attempt.m_Counted);
	EXPECT_FALSE(Attempt.m_Ignored);
	EXPECT_EQ(Attempt.m_Press, 1);
}

// 切换模式会清空进行中的连按序列，避免把旧模式的进度带进新模式。
TEST(QmSelfKillProtection, SwitchingModeResetsTriplePressProgress)
{
	CQmSelfKillProtection Protection;
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	Protection.BeginRound();
	Protection.SetEnabled(true);

	EXPECT_EQ(Protection.RegisterKillAttempt(1000, 100, false).m_Press, 1);
	EXPECT_EQ(Protection.RegisterKillAttempt(1010, 100, false).m_Press, 2);

	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::BLOCK));
	Protection.Configure(false, 0, static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS));
	EXPECT_EQ(Protection.RegisterKillAttempt(1020, 100, false).m_Press, 1);
}
