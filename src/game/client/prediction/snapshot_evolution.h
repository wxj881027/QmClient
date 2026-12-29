#ifndef GAME_CLIENT_PREDICTION_SNAPSHOT_EVOLUTION_H
#define GAME_CLIENT_PREDICTION_SNAPSHOT_EVOLUTION_H

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/gamecore.h>

#include <array>
#include <optional>
#include <span>
#include <vector>

class CCollision;

// 服务器省略可由客户端独立推出的角色状态。每名角色独自推进，同一时刻只更新一次地图。
class CSnapshotEvolution
{
public:
	class CHistory
	{
		friend class CSnapshotEvolution;
		CNetObj_Character m_Result{};
		int m_Connection = -1;
		std::optional<int> m_QuadRoundStart;

	public:
		void Reset() { m_Connection = -1; }
	};

	// 只在当前快照的解码作用域持有借用。重复编号由最后一项覆盖。
	class CBatch
	{
		friend class CSnapshotEvolution;
		struct SSample
		{
			CNetObj_Character *m_pPrevious;
			CNetObj_Character *m_pCurrent;
			CNetObj_Character *m_pRaw;
			CHistory *m_pHistory;
		};
		std::array<SSample, MAX_CLIENTS> m_aSamples;
		CClientIdSet m_Ids;

	public:
		void Add(int Id, CNetObj_Character &Previous, CNetObj_Character &Current, CNetObj_Character &Raw, CHistory &History);
	};

	void Resolve(CCollision &Collision, int Connection, int PrevTick, int Tick, CBatch &Batch);
	void Reset();
	// 分身视角缺少可见角色时使用，不能读取另一条连接的历史。
	static void Advance(CCollision &Collision, CNetObj_Character &Character, int Tick);

private:
	// 仅启用动态图层且同时有多名角色需要追帧时才分配。最多暂存每名角色的一个核心。
	std::vector<CCharacterCore> m_vCores;

	void Run(CCollision &Collision, int Tick, std::span<CNetObj_Character *> Characters);
};

#endif
