#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DDNET_PLAYER_SEARCH_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DDNET_PLAYER_SEARCH_H

#include "ddnet_player_search_data.h"

#include <game/client/component.h>

#include <cstdint>
#include <memory>

class IHttpRequest;

// 好友页的官方 DDNet 精确玩家查询。请求与解析状态独立于菜单生命周期，
// 晚到的旧响应按 generation 丢弃，不会覆盖新查询。
class CQmDdnetPlayerSearch : public COnDemandUpdateComponent
{
	std::shared_ptr<IHttpRequest> m_pRequest;
	uint64_t m_RequestGeneration = 0;
	uint64_t m_Generation = 0;
	SQmDdnetPlayerSearchResult m_Result;

	void AbortRequest(bool ResetFetchingState) noexcept;

protected:
	virtual std::shared_ptr<IHttpRequest> CreateRequest(const char *pUrl);
	virtual void SubmitRequest(const std::shared_ptr<IHttpRequest> &pRequest);

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnShutdown() override;

	void Search(const char *pQuery) noexcept;
	void Clear() noexcept;
	const SQmDdnetPlayerSearchResult &Result() const { return m_Result; }
};

#endif
