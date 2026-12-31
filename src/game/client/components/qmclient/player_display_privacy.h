#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_DISPLAY_PRIVACY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_DISPLAY_PRIVACY_H

#include <engine/shared/protocol.h>

#include <array>
#include <bitset>
#include <cstdint>

namespace QmPlayerDisplayPrivacy
{
	struct SSettings
	{
		bool m_HideNonFriendNames = false;
		bool m_HideNonFriendSkins = false;
		bool m_BlockEnemies = false;
		bool operator==(const SSettings &) const = default;
	};

	struct SPlayer
	{
		int m_ClientId = -1;
		bool m_Local = false;
		bool m_Friend = false;
		bool m_Enemy = false;
	};

	struct SDecisions
	{
		bool m_HideIdentity = false;
		bool m_HideSkin = false;
		bool m_BlockChat = false;
	};

	inline SDecisions Resolve(const SSettings &Settings, const SPlayer &Player)
	{
		if(Player.m_ClientId < 0 || Player.m_ClientId >= MAX_CLIENTS || Player.m_Local)
			return {};

		// 敌对屏蔽优先于好友豁免，主播模式仍只隐藏非好友。
		const bool Blocked = Settings.m_BlockEnemies && Player.m_Enemy;
		return {
			Blocked || (Settings.m_HideNonFriendNames && !Player.m_Friend),
			Blocked || (Settings.m_HideNonFriendSkins && !Player.m_Friend),
			Blocked};
	}
	// 编辑名单、切换主播开关或本地角色时立即失效。未被读取的玩家不做查询。
	struct SScope
	{
		SSettings m_Settings;
		uint64_t m_Identities;
		uint64_t m_Relations;
		uint64_t m_WarList;
		int m_Main;
		int m_Dummy;
		bool operator==(const SScope &) const = default;
	};

	class CView
	{
		SScope m_Scope{};
		uint64_t m_Revision = 0;
		std::bitset<MAX_CLIENTS> m_Known;
		std::array<SDecisions, MAX_CLIENTS> m_aDecisions{};

	public:
		uint64_t Sync(const SScope &Scope)
		{
			if(m_Scope != Scope)
			{
				m_Scope = Scope;
				m_Known.reset();
				++m_Revision;
			}
			return m_Revision;
		}

		template<typename FPlayer>
		SDecisions Lookup(int Id, FPlayer &&Read)
		{
			if(Id < 0 || Id >= MAX_CLIENTS)
				return {};
			if(!m_Known[Id])
			{
				m_aDecisions[Id] = Resolve(m_Scope.m_Settings, Read(Id));
				m_Known.set(Id);
			}
			return m_aDecisions[Id];
		}
	};
}

#endif
