#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_QQ_NOTIFICATIONS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_QQ_NOTIFICATIONS_H

#include "message_state.h"

#include <memory>

class IEngine;

namespace QmIslandMessages
{
	class CQqNotifications
	{
		struct SImpl;
		std::unique_ptr<SImpl> m_pImpl;
		bool m_Unavailable = false;

	public:
		enum class EAccess
		{
			OFF,
			PENDING,
			ALLOWED,
			DENIED,
			UNAVAILABLE,
		};

		CQqNotifications();
		~CQqNotifications();

		// 只有用户在设置界面手动开启才可以请求权限。
		void RequestAccess();
		void SkipOlderNotifications();
		EAccess Access() const;
		void Stop();
		bool Update(IEngine &Engine, bool InGame, bool Streamer, int64_t Now, SQqPreview &Out);
	};
}

#endif
