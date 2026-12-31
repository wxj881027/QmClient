#include <game/client/components/qmclient/axiom_auto_login.h>

#include <gtest/gtest.h>

TEST(QmAxiomLoginReply, AddressTextTracksInPlaceEndpointChangesAndMissingAddress)
{
	CQmAxiomLoginAddress Address;
	NETADDR Server{};
	Server.type = NETTYPE_IPV4;
	Server.ip[0] = 127;
	Server.ip[3] = 1;
	Server.port = 8301;
	EXPECT_STREQ(Address.Resolve(&Server), "127.0.0.1:8301");
	EXPECT_STREQ(Address.Resolve(nullptr), "");
	Server.type |= NETTYPE_TW7;
	EXPECT_STREQ(Address.Resolve(&Server), "127.0.0.1:8301");
	Server.port = 8302;
	EXPECT_STREQ(Address.Resolve(&Server), "127.0.0.1:8302");
	Server.ip[3] = 2;
	EXPECT_STREQ(Address.Resolve(&Server), "127.0.0.2:8302");
	Server = {};
	Server.type = NETTYPE_IPV6;
	Server.ip[15] = 1;
	Server.port = 8303;
	char aExpected[NETADDR_MAXSTRSIZE];
	net_addr_str(&Server, aExpected, sizeof(aExpected), true);
	EXPECT_STREQ(Address.Resolve(&Server), aExpected);
	EXPECT_STREQ(Address.Resolve(&Server), aExpected);
}

TEST(QmAxiomLoginReply, ExplicitCredentialFailuresNeedNoLoginOrPasswordPrefix)
{
	for(const char *pText : {
		    "incorrect token", "token incorrect", "invalid token", "token invalid", "wrong token", "token wrong",
		    "incorrect credential", "credential incorrect", "invalid credential", "credential invalid", "wrong credential", "credential wrong",
		    "凭证无效", "凭证错误", "憑證無效", "憑證錯誤", "令牌无效", "令牌错误", "令牌無效", "令牌錯誤",
		    "token 无效", "token 無效", "无效 token", "無效 token", "INVALID TOKEN"})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(QmClassifyAxiomLoginReply(pText), EQmAxiomLoginReply::HARD_FAILURE);
		EXPECT_EQ(QmClassifyAxiomLoginFailureReason(pText), EQmAxiomLoginFailureReason::BAD_CREDENTIAL);
	}
}

TEST(QmAxiomLoginReply, AlreadyOnlineRepliesRetryInsteadOfHardFailing)
{
	// 掉线重连时旧会话还没释放，中心或服务端会先返回这些暂时冲突；重试即可成功。
	for(const char *pText : {"Player already online.", "[登录] 该帐号已在线", "[登录] 该账号已在线", "[登录] 已有玩家在线，超时重连请等待目标玩家超时后重新登录"})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(QmClassifyAxiomLoginReply(pText), EQmAxiomLoginReply::RETRYABLE_CONFLICT);
	}
	EXPECT_EQ(QmClassifyAxiomLoginFailureReason("Player already online."), EQmAxiomLoginFailureReason::ALREADY_IN_GAME);
}

TEST(QmAxiomLoginReply, InvalidSessionAndAutoLoginProgressAreRecognized)
{
	for(const char *pText : {"[登录] 无效的会话", "无效的会话", "Invalid session."})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(QmClassifyAxiomLoginReply(pText), EQmAxiomLoginReply::RETRYABLE_FAILURE);
	}
	for(const char *pText : {"[登录] 自动登录中...", "[登录] 验证中..."})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(QmClassifyAxiomLoginReply(pText), EQmAxiomLoginReply::PENDING);
	}
}

TEST(QmAxiomLoginReply, ReconnectSessionConflictKeepsFastRetriesUntilConflictCap)
{
	const int64_t Freq = 1000;
	SQmAxiomAutoLoginState State;
	for(int Attempt = 1; Attempt < QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_MAX_ATTEMPTS; ++Attempt)
	{
		SCOPED_TRACE(Attempt);
		QmMarkAxiomAutoLoginAttempt(State, 1000, Freq);
		ASSERT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 该帐号已在线"), 1001, Freq, "[登录] 该帐号已在线"), EQmAxiomLoginReply::RETRYABLE_CONFLICT);
		EXPECT_FALSE(State.m_HardFailed);
		EXPECT_FALSE(State.m_WaitingReply);
		EXPECT_FALSE(State.m_SlowRetryMode);
		EXPECT_EQ(State.m_NextTryTick, 1001 + (int64_t)QMCLIENT_AXIOM_AUTO_LOGIN_RETRY_DELAY_SECONDS * Freq);
	}
	// 到达冲突快重试上限后转入慢速重试，总尝试上限内仍继续尝试。
	for(int Attempt = QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_MAX_ATTEMPTS; Attempt < QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_TOTAL_MAX_ATTEMPTS; ++Attempt)
	{
		SCOPED_TRACE(Attempt);
		QmMarkAxiomAutoLoginAttempt(State, 2000, Freq);
		ASSERT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 该帐号已在线"), 2001, Freq, "[登录] 该帐号已在线"), EQmAxiomLoginReply::RETRYABLE_CONFLICT);
		EXPECT_FALSE(State.m_HardFailed);
		EXPECT_TRUE(State.m_SlowRetryMode);
		EXPECT_EQ(State.m_NextTryTick, 2001 + (int64_t)QMCLIENT_AXIOM_AUTO_LOGIN_SLOW_RETRY_SECONDS * Freq);
	}
	QmMarkAxiomAutoLoginAttempt(State, 3000, Freq);
	EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 该帐号已在线"), 3001, Freq, "[登录] 该帐号已在线"), EQmAxiomLoginReply::RETRYABLE_CONFLICT);
	EXPECT_TRUE(State.m_HardFailed);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 999999, Freq));
}

TEST(QmAxiomLoginReply, ReconnectSwallowedLoginRetriesAfterReplyTimeout)
{
	const int64_t Freq = 1000;
	SQmAxiomAutoLoginState State;
	QmMarkAxiomAutoLoginAttempt(State, 1000, Freq);
	// /login 被服务端 /timeout 自动登录作业占用而吞掉后，服务端返回“自动登录中/无效的会话”，
	// 客户端应很快重新尝试密码登录，而不是等满 30 秒回执超时。
	EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 自动登录中..."), 1001, Freq, "[登录] 自动登录中..."), EQmAxiomLoginReply::PENDING);
	EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 无效的会话"), 1002, Freq, "[登录] 无效的会话"), EQmAxiomLoginReply::RETRYABLE_FAILURE);
	EXPECT_FALSE(State.m_HardFailed);
	EXPECT_FALSE(State.m_WaitingReply);
	EXPECT_EQ(State.m_NextTryTick, 1002 + (int64_t)QMCLIENT_AXIOM_AUTO_LOGIN_RETRY_DELAY_SECONDS * Freq);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, State.m_NextTryTick - 1, Freq));
	EXPECT_TRUE(QmUpdateAxiomAutoLoginState(State, State.m_NextTryTick, Freq));
	QmMarkAxiomAutoLoginAttempt(State, 3000, Freq);
	EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 欢迎回来 woshib"), 3001, Freq, "[登录] 欢迎回来 woshib"), EQmAxiomLoginReply::SUCCESS);
	EXPECT_TRUE(State.m_Succeeded);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 999999, Freq));
}

TEST(QmAxiomLoginReply, AutoLoginWaitsForPostConnectTimeoutCode)
{
	// /timeout <code> 在收到超过 tick 速率的快照后才发送，首个 /login 必须等到那之后。
	EXPECT_FALSE(QmAxiomPostConnectTimeoutCodeReady(-1, 100, 50));
	EXPECT_FALSE(QmAxiomPostConnectTimeoutCodeReady(100, 99, 50));
	EXPECT_FALSE(QmAxiomPostConnectTimeoutCodeReady(100, 159, 50));
	EXPECT_TRUE(QmAxiomPostConnectTimeoutCodeReady(100, 160, 50));
	EXPECT_TRUE(QmAxiomPostConnectTimeoutCodeReady(100, 300, 50));
	EXPECT_FALSE(QmAxiomPostConnectTimeoutCodeReady(100, 300, 0));
}

TEST(QmAxiomLoginReply, DelayedConflictReplyDoesNotOverrideScheduledRetry)
{
	SQmAxiomAutoLoginState State;
	QmMarkAxiomAutoLoginAttempt(State, 1000, 1000);
	QmScheduleAxiomAutoLoginRetry(State, 1001, 1000);
	const int64_t ScheduledTick = State.m_NextTryTick;
	EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply("[登录] 该帐号已在线"), 1002, 1000, "[登录] 该帐号已在线"), EQmAxiomLoginReply::IGNORE);
	EXPECT_EQ(State.m_NextTryTick, ScheduledTick);
}

TEST(QmAxiomLoginReply, InvalidCredentialReplyStopsTheWaitingAttemptAndLaterRetries)
{
	SQmAxiomAutoLoginState State;
	QmMarkAxiomAutoLoginAttempt(State, 1000, 1000);
	const char *pReply = "Invalid token.";
	const auto Reply = QmClassifyAxiomLoginReply(pReply);
	EXPECT_EQ(QmApplyAxiomLoginReply(State, Reply, 1001, 1000, pReply), EQmAxiomLoginReply::HARD_FAILURE);
	EXPECT_TRUE(State.m_HardFailed);
	EXPECT_FALSE(State.m_WaitingReply);
	EXPECT_FALSE(State.m_SlowRetryMode);
	EXPECT_EQ(State.m_LastFailureReason, EQmAxiomLoginFailureReason::BAD_CREDENTIAL);
	EXPECT_EQ(State.m_NextTryTick, 0);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
	EXPECT_EQ(State.m_Attempts, 1);
}

TEST(QmAxiomLoginReply, ExplicitSuccessStillTakesPriorityOverCredentialFailureWords)
{
	EXPECT_EQ(QmClassifyAxiomLoginReply("Login successful, previous token invalid."), EQmAxiomLoginReply::SUCCESS);
	EXPECT_EQ(QmClassifyAxiomLoginReply("登录成功，之前令牌无效"), EQmAxiomLoginReply::SUCCESS);
}

TEST(QmAxiomLoginReply, UnrecognizedTokenOrCredentialErrorsRemainUnrelated)
{
	for(const char *pText : {"Token expired.", "Token parsing failed.", "Credential database error.", "Your token balance changed."})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(QmClassifyAxiomLoginReply(pText), EQmAxiomLoginReply::IGNORE);
	}
}

TEST(QmAxiomLoginReply, AxiomWelcomeMessagesCountAsSuccessfulLogin)
{
	for(const char *pText : {"[登录] 欢迎回来 Player", "[登录] 重连成功！欢迎回来 Player"})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(QmClassifyAxiomLoginReply(pText), EQmAxiomLoginReply::SUCCESS);

		SQmAxiomAutoLoginState State;
		QmMarkAxiomAutoLoginAttempt(State, 1000, 1000);
		EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply(pText), 1001, 1000, pText), EQmAxiomLoginReply::SUCCESS);
		EXPECT_TRUE(State.m_Succeeded);
		EXPECT_FALSE(State.m_WaitingReply);
		EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
	}
}

TEST(QmAxiomLoginReply, ServerConfirmedAutoLoginBeforeAnyAttemptPreventsResend)
{
	SQmAxiomAutoLoginState State;
	const char *pReply = "[登录] 欢迎回来 Player";
	ASSERT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply(pReply), 1001, 1000, pReply), EQmAxiomLoginReply::SUCCESS);
	EXPECT_TRUE(State.m_Succeeded);
	EXPECT_EQ(State.m_Attempts, 0);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));

	SQmAxiomAutoLoginState Unattempted;
	EXPECT_EQ(QmApplyAxiomLoginReply(Unattempted, QmClassifyAxiomLoginReply("登录失败"), 1001, 1000, "登录失败"), EQmAxiomLoginReply::IGNORE);
	EXPECT_FALSE(Unattempted.m_HardFailed);
	EXPECT_TRUE(QmUpdateAxiomAutoLoginState(Unattempted, 1000000, 1000));
}

TEST(QmAxiomLoginReply, LocalNameChangeConfirmsLoginWithoutSuccessText)
{
	SQmAxiomLocalNameObservation Observation;
	SQmAxiomAutoLoginState State;
	QmMarkAxiomAutoLoginAttempt(State, 1000, 1000);
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	EXPECT_FALSE(Observation.ConfirmsLogin());
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	EXPECT_FALSE(Observation.ConfirmsLogin());
	Observation.Observe("RegisteredAccount");
	EXPECT_TRUE(Observation.ConfirmsLogin());
	EXPECT_TRUE(QmApplyAxiomObservedNameLogin(State, Observation, 1003, 1000));
	EXPECT_TRUE(State.m_Succeeded);
	EXPECT_FALSE(State.m_WaitingReply);
	EXPECT_EQ(State.m_NextTryTick, 0);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
	EXPECT_FALSE(QmApplyAxiomObservedNameLogin(State, Observation, 1004, 1000));
}

TEST(QmAxiomLoginReply, ServerNameChangeBeforeLoginAttemptMarksSucceeded)
{
	SQmAxiomLocalNameObservation Observation;
	SQmAxiomAutoLoginState State;
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	EXPECT_FALSE(Observation.ConfirmsLogin());
	Observation.Observe("Account");
	EXPECT_TRUE(Observation.ConfirmsLogin());
	EXPECT_TRUE(QmApplyAxiomObservedNameLogin(State, Observation, 1001, 1000));
	EXPECT_TRUE(State.m_Succeeded);
	EXPECT_EQ(State.m_Attempts, 0);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
}

TEST(QmAxiomLoginReply, LoginCompletedBeforeAutoLoginEnabledNeedsNoPasswordRequest)
{
	SQmAxiomLocalNameObservation Observation;
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	// 本地配置名与账号名相同时也应只依赖服务器占位名到账号名的变化。
	Observation.Observe("Player");
	EXPECT_TRUE(Observation.ConfirmsLogin());
	// 玩家在已经登录后才打开自动登录开关：自动登录状态为初始值，不应再发 /login。
	SQmAxiomAutoLoginState State;
	EXPECT_TRUE(QmApplyAxiomObservedNameLogin(State, Observation, 1000, 1000));
	EXPECT_TRUE(State.m_Succeeded);
	EXPECT_EQ(State.m_Attempts, 0);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
}

TEST(QmAxiomLoginReply, ConnectionObservationResetsForNewServerConnection)
{
	SQmAxiomLocalNameObservation Observation;
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	Observation.Observe("account-a");
	EXPECT_TRUE(Observation.ConfirmsLogin());
	Observation = {};
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	EXPECT_FALSE(Observation.ConfirmsLogin());
	Observation.Observe("account-b");
	EXPECT_TRUE(Observation.ConfirmsLogin());
}

TEST(QmAxiomLoginReply, LocalRenameFromNonPlaceholderDoesNotConfirmLogin)
{
	SQmAxiomLocalNameObservation Observation;
	Observation.Observe("Player");
	Observation.Observe("FinishRenameName");
	EXPECT_FALSE(Observation.ConfirmsLogin());
	SQmAxiomAutoLoginState State;
	EXPECT_FALSE(QmApplyAxiomObservedNameLogin(State, Observation, 1000, 1000));
	EXPECT_FALSE(State.m_Succeeded);
	EXPECT_TRUE(QmUpdateAxiomAutoLoginState(State, 1000, 1000));
}

TEST(QmAxiomLoginReply, ReportedNameChangeDoesNotReplayAfterStateReset)
{
	SQmAxiomLocalNameObservation Observation;
	SQmAxiomAutoLoginState State;
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	Observation.Observe("Account");
	ASSERT_TRUE(QmApplyAxiomObservedNameLogin(State, Observation, 1000, 1000));
	State = {};
	EXPECT_FALSE(QmApplyAxiomObservedNameLogin(State, Observation, 1001, 1000));
	EXPECT_TRUE(State.m_Succeeded);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
}

TEST(QmAxiomLoginReply, ReturningToPlaceholderAllowsNewLoginConfirmation)
{
	SQmAxiomLocalNameObservation Observation;
	SQmAxiomAutoLoginState State;
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	Observation.Observe("Account");
	ASSERT_TRUE(QmApplyAxiomObservedNameLogin(State, Observation, 1000, 1000));
	State = {};
	Observation.Observe(QMCLIENT_AXIOM_UNAUTHENTICATED_NAME);
	EXPECT_FALSE(Observation.ConfirmsLogin());
	Observation.Observe("NewAccount");
	EXPECT_TRUE(Observation.ConfirmsLogin());
	EXPECT_TRUE(QmApplyAxiomObservedNameLogin(State, Observation, 1001, 1000));
	EXPECT_TRUE(State.m_Succeeded);
}

TEST(QmAxiomLoginReply, LateCredentialFailureStopsAnAlreadyScheduledRetry)
{
	SQmAxiomAutoLoginState State;
	QmMarkAxiomAutoLoginAttempt(State, 1000, 1000);
	QmScheduleAxiomAutoLoginRetry(State, 1001, 1000);
	ASSERT_FALSE(State.m_WaitingReply);
	ASSERT_GT(State.m_NextTryTick, 1001);
	const char *pReply = "令牌無效";
	EXPECT_EQ(QmApplyAxiomLoginReply(State, QmClassifyAxiomLoginReply(pReply), 1002, 1000, pReply), EQmAxiomLoginReply::HARD_FAILURE);
	EXPECT_FALSE(QmUpdateAxiomAutoLoginState(State, 1000000, 1000));
	EXPECT_EQ(State.m_LastFailureReason, EQmAxiomLoginFailureReason::BAD_CREDENTIAL);
}
