#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_CUSTOM_COMMUNITIES_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_CUSTOM_COMMUNITIES_H

#include <game/client/component.h>

#include <memory>

class CServerBrowser;
class CQmCustomCommunityRefresh;

class CCustomCommunities : public COnDemandUpdateComponent
{
	std::unique_ptr<CQmCustomCommunityRefresh> m_pRefresh;
	CServerBrowser &Browser() const;
	void DownloadCustomCommunitiesDDNetInfo();

public:
	CCustomCommunities();
	~CCustomCommunities() override;
	void OnInit() override;
	void OnUpdate() override;
	void OnShutdown() override;
	int Sizeof() const override { return sizeof(*this); }
};

#endif
