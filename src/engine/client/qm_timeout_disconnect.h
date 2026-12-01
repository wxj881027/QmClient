#ifndef ENGINE_CLIENT_QM_TIMEOUT_DISCONNECT_H
#define ENGINE_CLIENT_QM_TIMEOUT_DISCONNECT_H

#include <base/dbg.h>
#include <base/mem.h>
#include <base/str.h>

#include <engine/client.h>
#include <engine/shared/localization.h>

namespace qm_timeout_disconnect
{
	enum class EAction
	{
		ALL,
		DUMMY,
		RECONNECT,
		DETACH,
		INVALID,
	};

	inline EAction ParseAction(const char *pArg)
	{
		if(!pArg || !pArg[0] || str_comp_nocase(pArg, "all") == 0)
			return EAction::ALL;
		if(str_comp_nocase(pArg, "dummy") == 0)
			return EAction::DUMMY;
		if(str_comp_nocase(pArg, "reconnect") == 0)
			return EAction::RECONNECT;
		if(str_comp_nocase(pArg, "detach") == 0)
			return EAction::DETACH;
		return EAction::INVALID;
	}

	enum class EProtectionStatus
	{
		PROTECTED,
		PENDING_POST_CONNECT,
		UNSUPPORTED_SERVER,
		SIXUP_CLIENT_LIMITATION,
		NOT_IN_GAME,
		MISSING_TIMEOUT_CODE,
	};

	struct SProtectionInput
	{
		int m_ClientState = 0;
		bool m_IsSixup = false;
		bool m_ServerSupportsChatTimeoutCode = false;
		bool m_DidPostConnect = false;
		bool m_HasTimeoutCode = false;
	};

	inline EProtectionStatus EvaluateProtectionStatus(const SProtectionInput &Input)
	{
		if(Input.m_ClientState != IClient::STATE_ONLINE)
			return EProtectionStatus::NOT_IN_GAME;
		if(!Input.m_ServerSupportsChatTimeoutCode)
			return EProtectionStatus::UNSUPPORTED_SERVER;
		if(Input.m_IsSixup)
			return EProtectionStatus::SIXUP_CLIENT_LIMITATION;
		if(!Input.m_HasTimeoutCode)
			return EProtectionStatus::MISSING_TIMEOUT_CODE;
		if(!Input.m_DidPostConnect)
			return EProtectionStatus::PENDING_POST_CONNECT;
		return EProtectionStatus::PROTECTED;
	}

	inline const char *ProtectionReasonText(EProtectionStatus Status)
	{
		switch(Status)
		{
		case EProtectionStatus::PROTECTED: return Localizable("Silent disconnect (timeout protection active)");
		case EProtectionStatus::PENDING_POST_CONNECT: return Localizable("Silent disconnect (timeout code not sent yet; Tee may not be protected)");
		case EProtectionStatus::UNSUPPORTED_SERVER: return Localizable("Silent disconnect (server does not advertise timeout protection)");
		case EProtectionStatus::SIXUP_CLIENT_LIMITATION: return Localizable("Silent disconnect (0.7 clients cannot reclaim timeout-protected Tees)");
		case EProtectionStatus::NOT_IN_GAME: return Localizable("Silent disconnect (disconnected before entering game)");
		case EProtectionStatus::MISSING_TIMEOUT_CODE: return Localizable("Silent disconnect (no timeout code configured)");
		}
		dbg_assert_failed("invalid timeout protection status");
	}

	class CDetachedTimeoutStore
	{
		bool m_Valid = false;
		char m_aServerAddress[256] = "";
		char m_aMainTimeoutCode[32] = "";
		char m_aDummyTimeoutCode[32] = "";
		bool m_HadDummy = false;
		bool m_WasProtected = false;

	public:
		void Clear()
		{
			m_Valid = false;
			mem_zero(m_aServerAddress, sizeof(m_aServerAddress));
			mem_zero(m_aMainTimeoutCode, sizeof(m_aMainTimeoutCode));
			mem_zero(m_aDummyTimeoutCode, sizeof(m_aDummyTimeoutCode));
			m_HadDummy = false;
			m_WasProtected = false;
		}

		bool Record(const char *pServerAddress, const char *pMainTimeoutCode, const char *pDummyTimeoutCode, bool HadDummy, bool WasProtected)
		{
			// 截断的地址可能与另一台服务器完全相同。
			if(!pServerAddress || !pServerAddress[0] || str_length(pServerAddress) >= (int)sizeof(m_aServerAddress))
				return false;
			Clear();
			str_copy(m_aServerAddress, pServerAddress);
			str_copy(m_aMainTimeoutCode, pMainTimeoutCode ? pMainTimeoutCode : "");
			str_copy(m_aDummyTimeoutCode, pDummyTimeoutCode ? pDummyTimeoutCode : "");
			m_HadDummy = HadDummy;
			m_WasProtected = WasProtected;
			m_Valid = true;
			return true;
		}

		bool Valid() const { return m_Valid; }
		bool HadDummy() const { return m_HadDummy; }
		bool WasProtected() const { return m_WasProtected; }
		const char *ServerAddress() const { return m_aServerAddress; }
		const char *MainTimeoutCode() const { return m_aMainTimeoutCode; }
		const char *DummyTimeoutCode() const { return m_aDummyTimeoutCode; }

		bool MatchesServer(const char *pServerAddress) const
		{
			return m_Valid && pServerAddress && pServerAddress[0] && str_comp_nocase(pServerAddress, m_aServerAddress) == 0;
		}

		bool BuildReclaimChatCommand(bool ForDummy, char *pBuf, size_t BufSize) const
		{
			if(!pBuf || !BufSize)
				return false;
			pBuf[0] = '\0';
			const char *pCode = ForDummy ? m_aDummyTimeoutCode : m_aMainTimeoutCode;
			const int Required = (int)sizeof("/timeout ") + str_length(pCode);
			if(!m_Valid || !pCode[0] || BufSize < (size_t)Required)
				return false;
			str_format(pBuf, Required, "/timeout %s", pCode);
			return true;
		}
	};
}

#endif
