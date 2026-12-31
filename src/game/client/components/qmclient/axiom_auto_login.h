// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_AXIOM_AUTO_LOGIN_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_AXIOM_AUTO_LOGIN_H

#include <base/str.h>
#include <base/system.h>

#include <engine/shared/localization.h>

#include <game/client/component.h>

#include <cstdint>
#include <initializer_list>

inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_MAX_ATTEMPTS = 3;
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_RETRY_DELAY_SECONDS = 2;
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_REPLY_TIMEOUT_SECONDS = 30;
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_SLOW_RETRY_SECONDS = 30;
// 掉线重连时旧会话尚未释放会先返回“该帐号已在线/无效的会话”等暂时冲突，
// 这类回复保持短间隔重试覆盖会话释放窗口，超过该次数后转入 30 秒慢速重试。
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_MAX_ATTEMPTS = 15;
// 会话冲突的慢速重试总上限（约 5 分钟），避免旧会话很晚才释放时过早放弃。
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_TOTAL_MAX_ATTEMPTS = 24;
// 普通失败慢速重试的总上限：到达后按硬失败停止，避免服务器回复措辞未被识别时无限重发 /login。
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_TOTAL_MAX_ATTEMPTS = 6;
// 引擎在收到超过 tick 速率的快照后才发送 /timeout <code>；Axiom 服务端需要该 timeout_code
// 参与登录校验才能把会话绑定到超时保护，供下次掉线重连时找回旧 Tee。
inline constexpr int QMCLIENT_AXIOM_AUTO_LOGIN_POST_CONNECT_MARGIN_TICKS = 10;

inline bool QmAxiomPostConnectTimeoutCodeReady(int FirstOnlineTick, int CurrentTick, int TickSpeed)
{
	if(FirstOnlineTick < 0 || CurrentTick < FirstOnlineTick || TickSpeed <= 0)
		return false;
	return CurrentTick - FirstOnlineTick >= TickSpeed + QMCLIENT_AXIOM_AUTO_LOGIN_POST_CONNECT_MARGIN_TICKS;
}

enum class EQmAxiomLoginReply
{
	IGNORE,
	PENDING,
	SUCCESS,
	RETRYABLE_FAILURE,
	// 暂时性会话冲突（账号已在线/已在游戏中）：等旧会话释放后重试即可，不按硬失败停止。
	RETRYABLE_CONFLICT,
	HARD_FAILURE,
};

// 硬失败的原因细分：给用户可理解的失败提示，替代笼统的"登录失败"。
enum class EQmAxiomLoginFailureReason
{
	NONE,
	WRONG_PASSWORD,
	ALREADY_IN_GAME,
	BAD_CREDENTIAL,
};

struct SQmAxiomAutoLoginState
{
	bool m_Announced = false;
	bool m_Succeeded = false;
	bool m_WaitingReply = false;
	bool m_SlowRetryMode = false;
	bool m_HardFailed = false;
	int m_Attempts = 0;
	int64_t m_NextTryTick = 0;
	EQmAxiomLoginFailureReason m_LastFailureReason = EQmAxiomLoginFailureReason::NONE;
};

namespace QmAxiomAutoLoginDetail
{
	inline bool TextContainsAny(const char *pText, const std::initializer_list<const char *> &Tokens)
	{
		if(!pText || pText[0] == '\0')
			return false;

		for(const char *pToken : Tokens)
		{
			if(pToken && pToken[0] != '\0' && str_find_nocase(pText, pToken))
				return true;
		}
		return false;
	}
}

inline EQmAxiomLoginReply QmClassifyAxiomLoginReply(const char *pText)
{
	using QmAxiomAutoLoginDetail::TextContainsAny;

	// 成功判定必须在失败词之前：服务器回复可能形如“登录成功，但……”，
	// 若先匹配失败词会被当成可重试失败，造成反复重新登录。
	if(TextContainsAny(pText, {"login successful", "login success", "you are logged in", "you are now logged in", "already logged in", "authentication successful", "authenticated successfully", "登入成功", "登录成功", "已经登录", "已登录", "已經登入", "已登入", "欢迎回来"}))
		return EQmAxiomLoginReply::SUCCESS;

	// 掉线重连时旧连接/旧会话尚未释放，中心或服务端会先返回“该帐号已在线/已有玩家在线”。
	// 等旧会话过期后重新 /login 即可成功，按暂时冲突短间隔重试，不能当成硬失败停止。
	if(TextContainsAny(pText, {"该帐号已在线", "该账号已在线", "該帳號已在線", "該賬號已在線", "帐号已在线", "账号已在线", "帳號已在線", "賬號已在線", "已有玩家在线", "已有玩家在線", "已在游戏中", "已在遊戲中", "player already online", "already in game", "already online", "account is already online", "account already online"}))
		return EQmAxiomLoginReply::RETRYABLE_CONFLICT;

	if(TextContainsAny(pText, {"incorrect password", "password incorrect", "invalid password", "password invalid", "wrong password", "password wrong", "incorrect token", "token incorrect", "invalid token", "token invalid", "wrong token", "token wrong", "incorrect credential", "credential incorrect", "invalid credential", "credential invalid", "wrong credential", "credential wrong", "unauthenticated", "not authenticated", "密码错误", "密码不正确", "密碼錯誤", "密碼不正確", "凭证无效", "凭证错误", "憑證無效", "憑證錯誤", "令牌无效", "令牌错误", "令牌無效", "令牌錯誤", "token 无效", "token 無效", "无效 token", "無效 token"}))
		return EQmAxiomLoginReply::HARD_FAILURE;

	// 服务端 /timeout 自动登录用的会话失效时只影响那一次尝试，客户端应尽快改用密码重试。
	if(TextContainsAny(pText, {"invalid session", "session invalid", "session expired", "无效的会话", "無效的會話", "会话无效", "會話無效", "会话过期", "會話過期"}))
		return EQmAxiomLoginReply::RETRYABLE_FAILURE;

	// 明确的凭据错误也可能不带 login/password；只给宽泛失败词保留相关性筛选。
	if(!TextContainsAny(pText, {"login", "logged in", "password", "authenticated", "authentication", "登入", "登录", "密碼", "密码", "in game", "在线", "在線"}))
		return EQmAxiomLoginReply::IGNORE;

	if(TextContainsAny(pText, {"fail", "failed", "unsuccessful", "not successful", "not succeeded", "did not succeed", "denied", "error", "went wrong", "not logged in", "登入失败", "登录失败", "登入失敗", "登录失敗", "失败", "失敗", "错误", "錯誤", "拒绝", "拒絕", "无法连接", "無法連接"}))
		return EQmAxiomLoginReply::RETRYABLE_FAILURE;

	if(TextContainsAny(pText, {"verifying", "verification in progress", "authenticating", "auto login in progress", "auto-login in progress", "验证中", "驗證中", "自动登录中", "自動登入中"}))
		return EQmAxiomLoginReply::PENDING;

	return EQmAxiomLoginReply::IGNORE;
}

// 从硬失败回执中细分原因；仅在 QmClassifyAxiomLoginReply 判为 HARD_FAILURE 后调用，
// 词表是其硬失败词表的子集，判定顺序为密码 → 已在游戏 → 凭据。
inline EQmAxiomLoginFailureReason QmClassifyAxiomLoginFailureReason(const char *pText)
{
	using QmAxiomAutoLoginDetail::TextContainsAny;

	if(TextContainsAny(pText, {"incorrect password", "password incorrect", "invalid password", "password invalid", "wrong password", "password wrong", "密码错误", "密码不正确", "密碼錯誤", "密碼不正確"}))
		return EQmAxiomLoginFailureReason::WRONG_PASSWORD;

	if(TextContainsAny(pText, {"already in game", "player already online", "已有玩家在线", "已有玩家在線", "已在游戏中", "已在遊戲中"}))
		return EQmAxiomLoginFailureReason::ALREADY_IN_GAME;

	if(TextContainsAny(pText, {"incorrect token", "token incorrect", "invalid token", "token invalid", "wrong token", "token wrong", "incorrect credential", "credential incorrect", "invalid credential", "credential invalid", "wrong credential", "credential wrong", "unauthenticated", "not authenticated", "凭证无效", "凭证错误", "憑證無效", "憑證錯誤", "令牌无效", "令牌错误", "令牌無效", "令牌錯誤", "token 无效", "token 無效", "无效 token", "無效 token"}))
		return EQmAxiomLoginFailureReason::BAD_CREDENTIAL;

	return EQmAxiomLoginFailureReason::NONE;
}

// 失败原因对应的本地化 key；NONE 返回旧 key 兜底（被合同测试锁定，不可改名）。
inline const char *QmAxiomAutoLoginFailureKey(EQmAxiomLoginFailureReason Reason)
{
	switch(Reason)
	{
	case EQmAxiomLoginFailureReason::WRONG_PASSWORD:
		return Localizable("Axiom auto login failed: wrong password");
	case EQmAxiomLoginFailureReason::ALREADY_IN_GAME:
		return Localizable("Axiom auto login failed: already in game");
	case EQmAxiomLoginFailureReason::BAD_CREDENTIAL:
		return Localizable("Axiom auto login failed: invalid credentials");
	case EQmAxiomLoginFailureReason::NONE:
		break;
	}
	return Localizable("Axiom auto login failed");
}

inline bool QmShouldHandleAxiomLoginReply(EQmAxiomLoginReply Reply, int Attempts, bool WaitingReply)
{
	if(Reply == EQmAxiomLoginReply::IGNORE)
		return false;
	// Axiom 会在 50 个快照后通过 `/timeout` 自动登录；若它先完成，
	// 服务器主动回复的成功消息也要结束等待，避免再发 `/login` 触发“已经登录过”。
	if(Attempts <= 0)
		return Reply == EQmAxiomLoginReply::SUCCESS;
	if(WaitingReply)
		return true;
	return Reply == EQmAxiomLoginReply::SUCCESS || Reply == EQmAxiomLoginReply::HARD_FAILURE;
}

inline void QmScheduleAxiomAutoLoginRetry(SQmAxiomAutoLoginState &State, int64_t Now, int64_t TimeFreq, int FastAttemptLimit = QMCLIENT_AXIOM_AUTO_LOGIN_MAX_ATTEMPTS, int TotalAttemptLimit = QMCLIENT_AXIOM_AUTO_LOGIN_TOTAL_MAX_ATTEMPTS)
{
	// 总尝试次数到达上限即按硬失败停止：慢速重试不再无限进行，
	// 否则服务器回复未被精确识别时会每 30 秒重复触发一次验证。
	if(State.m_Attempts >= TotalAttemptLimit)
	{
		State.m_WaitingReply = false;
		State.m_SlowRetryMode = false;
		State.m_HardFailed = true;
		State.m_NextTryTick = 0;
		return;
	}
	State.m_WaitingReply = false;
	State.m_SlowRetryMode = State.m_Attempts >= FastAttemptLimit;
	const int DelaySeconds = State.m_SlowRetryMode ? QMCLIENT_AXIOM_AUTO_LOGIN_SLOW_RETRY_SECONDS : QMCLIENT_AXIOM_AUTO_LOGIN_RETRY_DELAY_SECONDS;
	State.m_NextTryTick = Now + (int64_t)DelaySeconds * TimeFreq;
}

inline void QmMarkAxiomAutoLoginAttempt(SQmAxiomAutoLoginState &State, int64_t Now, int64_t TimeFreq)
{
	++State.m_Attempts;
	State.m_WaitingReply = true;
	State.m_NextTryTick = Now + (int64_t)QMCLIENT_AXIOM_AUTO_LOGIN_REPLY_TIMEOUT_SECONDS * TimeFreq;
}

inline EQmAxiomLoginReply QmApplyAxiomLoginReply(SQmAxiomAutoLoginState &State, EQmAxiomLoginReply Reply, int64_t Now, int64_t TimeFreq, const char *pReplyText = nullptr)
{
	if(!QmShouldHandleAxiomLoginReply(Reply, State.m_Attempts, State.m_WaitingReply))
		return EQmAxiomLoginReply::IGNORE;

	switch(Reply)
	{
	case EQmAxiomLoginReply::PENDING:
		State.m_NextTryTick = Now + (int64_t)QMCLIENT_AXIOM_AUTO_LOGIN_REPLY_TIMEOUT_SECONDS * TimeFreq;
		break;
	case EQmAxiomLoginReply::SUCCESS:
		State.m_Succeeded = true;
		State.m_WaitingReply = false;
		State.m_SlowRetryMode = false;
		State.m_HardFailed = false;
		State.m_LastFailureReason = EQmAxiomLoginFailureReason::NONE;
		State.m_NextTryTick = 0;
		break;
	case EQmAxiomLoginReply::RETRYABLE_FAILURE:
		QmScheduleAxiomAutoLoginRetry(State, Now, TimeFreq);
		break;
	case EQmAxiomLoginReply::RETRYABLE_CONFLICT:
		QmScheduleAxiomAutoLoginRetry(State, Now, TimeFreq, QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_MAX_ATTEMPTS, QMCLIENT_AXIOM_AUTO_LOGIN_CONFLICT_TOTAL_MAX_ATTEMPTS);
		break;
	case EQmAxiomLoginReply::HARD_FAILURE:
		State.m_WaitingReply = false;
		State.m_SlowRetryMode = false;
		State.m_HardFailed = true;
		if(pReplyText && pReplyText[0] != '\0')
			State.m_LastFailureReason = QmClassifyAxiomLoginFailureReason(pReplyText);
		State.m_NextTryTick = 0;
		break;
	case EQmAxiomLoginReply::IGNORE:
		break;
	}
	return Reply;
}

inline bool QmUpdateAxiomAutoLoginState(SQmAxiomAutoLoginState &State, int64_t Now, int64_t TimeFreq)
{
	if(State.m_Succeeded || State.m_HardFailed)
		return false;

	if(State.m_WaitingReply)
	{
		if(State.m_NextTryTick > 0 && Now >= State.m_NextTryTick)
			QmScheduleAxiomAutoLoginRetry(State, Now, TimeFreq);
		return false;
	}

	return State.m_Attempts == 0 || (State.m_NextTryTick > 0 && Now >= State.m_NextTryTick);
}

// Axiom 未登录时在快照中固定下发占位名，登录成功后才改为账号名。
// 用占位名到账号名的转换过滤本地改名等非登录变化；观察挂在连接生命周期上，
// 玩家中途打开开关或“/timeout”自动登录先完成时仍能命中。
inline constexpr const char *QMCLIENT_AXIOM_UNAUTHENTICATED_NAME = "(未登录)";

struct SQmAxiomLocalNameObservation
{
	char m_aBaseline[64] = "";
	char m_aCurrent[64] = "";
	bool m_LoginReported = false;

	static bool IsUnauthenticatedName(const char *pName)
	{
		return pName && str_comp(pName, QMCLIENT_AXIOM_UNAUTHENTICATED_NAME) == 0;
	}

	bool ConfirmsLogin() const
	{
		return m_aBaseline[0] != '\0' && m_aCurrent[0] != '\0' && IsUnauthenticatedName(m_aBaseline) && !IsUnauthenticatedName(m_aCurrent);
	}

	void Observe(const char *pLocalName)
	{
		if(!pLocalName || pLocalName[0] == '\0')
			return;
		if(m_aBaseline[0] == '\0')
			str_copy(m_aBaseline, pLocalName, sizeof(m_aBaseline));
		str_copy(m_aCurrent, pLocalName, sizeof(m_aCurrent));
		if(str_comp(m_aCurrent, m_aBaseline) == 0)
			m_LoginReported = false;
	}

	void MarkLoginReported()
	{
		m_LoginReported = true;
	}
};

inline bool QmApplyAxiomObservedNameLogin(SQmAxiomAutoLoginState &State, SQmAxiomLocalNameObservation &Observation, int64_t Now, int64_t TimeFreq)
{
	if(!Observation.ConfirmsLogin() || State.m_Succeeded || State.m_HardFailed)
		return false;
	const bool FirstReport = !Observation.m_LoginReported;
	if(QmApplyAxiomLoginReply(State, EQmAxiomLoginReply::SUCCESS, Now, TimeFreq) != EQmAxiomLoginReply::SUCCESS)
		return false;
	Observation.MarkLoginReported();
	return FirstReport;
}

enum class EQmAxiomDummyLoginAction
{
	NONE,
	LOGIN,
	RECONNECT,
};

// 登录只依赖已连接的分身；自动重连单独由玩家的连接/断开意图控制。
struct SQmAxiomDummyLoginState
{
	bool m_LoginSent = false;
	bool m_ReconnectAllowed = false;

	EQmAxiomDummyLoginAction Update(bool Connected, bool HasPassword, bool CanReconnect)
	{
		if(!Connected || !HasPassword)
			m_LoginSent = false;
		if(!HasPassword)
			return EQmAxiomDummyLoginAction::NONE;
		if(!Connected)
			return m_ReconnectAllowed && CanReconnect ? EQmAxiomDummyLoginAction::RECONNECT : EQmAxiomDummyLoginAction::NONE;
		if(m_LoginSent)
			return EQmAxiomDummyLoginAction::NONE;
		m_LoginSent = true;
		return EQmAxiomDummyLoginAction::LOGIN;
	}
};

class CQmAxiomLoginAddress
{
	NETADDR m_Address{};
	char m_aText[NETADDR_MAXSTRSIZE] = "";

public:
	const char *Resolve(const NETADDR *pAddress)
	{
		if(!pAddress)
			return "";
		// 协议标记改变时重新格式化，仍由原来的地址文本决定是否清除登录状态。
		if(!m_aText[0] || m_Address != *pAddress)
		{
			m_Address = *pAddress;
			net_addr_str(&m_Address, m_aText, sizeof(m_aText), true);
		}
		return m_aText;
	}
};

class CQmAxiomAutoLogin : public CComponent
{
	CQmAxiomLoginAddress m_ServerAddress;
	SQmAxiomAutoLoginState m_AutoLoginState;
	SQmAxiomLocalNameObservation m_LocalNameObservation;
	char m_aAutoLoginServer[NETADDR_MAXSTRSIZE] = "";
	char m_aObservedServerAddress[NETADDR_MAXSTRSIZE] = "";
	SQmAxiomDummyLoginState m_DummyLoginState;
	int m_MainFirstOnlineTick = -1;
	// 服务端收到 /timeout 后会用 timeout_code 先尝试找回旧会话；其作业运行期间 /login 会被静默忽略。
	bool m_ServerAutoLoginPending = false;
	int64_t m_ServerAutoLoginDeadline = 0;
	bool m_AutoLoginEnabledLastFrame = false;
	// 每服最多提示一次的门控：密码未填提示与重试耗尽提示。
	bool m_PasswordHintAnnounced = false;
	bool m_ExhaustionAnnounced = false;
	char m_aDummyAutoLoginServer[NETADDR_MAXSTRSIZE] = "";

	const char *CurrentCommunityId() const;
	void TrySendLogin();
	void TrySendDummyLogin();
	void ResetConnectionObservation();

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnMessage(int MsgType, void *pRawMsg) override;

	bool IsAxiomCommunity() const;
	void ResetState();
	void EnableDummyReconnectForServer();
	void DisableDummyReconnectForServer();
};

#endif
