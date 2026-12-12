#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_ISLAND_MESSAGES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_ISLAND_MESSAGES_H

#include "qq_notifications.h"

#include <game/client/component.h>

class CQmIslandMessages final : public CComponent
{
	QmIslandMessages::CSlot m_Slot;
	QmIslandMessages::CQqNotifications m_Qq;
	QmIslandMessages::SOptions Options() const;

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnNewSnapshot() override;
	void OnReset() override;
	void OnShutdown() override;

	static bool PrivateMode();
	static bool IsSaveCodeLine(const char *pText, bool ServerMessage);
	void Post(QmIslandMessages::EKind Kind, int Number = 0, const char *pDetail = "");
	const QmIslandMessages::SMessage &Current();
	QmIslandMessages::CQqNotifications &Qq() { return m_Qq; }
};

#endif
