#ifndef GAME_CLIENT_PREDICTION_PLAYER_MOTION_H
#define GAME_CLIENT_PREDICTION_PLAYER_MOTION_H

#include "pose_history.h"
#include "position_track.h"

#include <engine/shared/protocol.h>

#include <game/client_id_set.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>

// 角色轨迹与两种校正策略共享一份活跃集。渲染只读已发布的端点，不能改变下一次物理比较。
class CPlayerMotion
{
public:
	struct SCorrection
	{
		int64_t m_Now;
		int64_t m_Duration;
		int m_ErrorScale;
		static SCorrection Sample(int64_t Now, int PredictionMs);
	};

	// 整轮比较共用同一个服务器区间和恢复速率，不随玩家数量、顺序或视图数量变化。
	struct SComparison
	{
		int m_Start;
		int m_End;
		float m_Recovery;
		float m_MinConfidence;
		bool m_StableDirection;

		static SComparison Sample(int PrevGameTick, float ElapsedTicks, int PredictedTick, int TickSpeed,
			int PredictionMs, int ScalePercent, bool NegativeBuffer, bool StableDirection);
	};

private:
	struct SAxis
	{
		int64_t m_Start = 0;
		int64_t m_Duration = 0;
	};
	struct SFiltered
	{
		vec2 m_Previous{0, 0};
		vec2 m_Current{0, 0};
		float m_Uncertainty = 0;
		int m_Tick = -1;
	};

	std::array<CPositionTrack, MAX_CLIENTS> m_aTracks;
	std::unique_ptr<CPoseHistory[]> m_pPoses;
	CClientIdSet m_Recording;
	std::array<vec2, MAX_CLIENTS> m_aPrevious{};
	std::array<std::array<SAxis, 2>, MAX_CLIENTS> m_aCorrections{};
	std::array<SFiltered, MAX_CLIENTS> m_aFiltered{};
	CClientIdSet m_Active;
	CClientIdSet m_Filtered;
	CClientIdSet m_AwaitingAppearance;
	std::optional<uint64_t> m_CorrectedScene;

public:
	void Reset(int Id, vec2 Pos = vec2(0, 0));
	void BeginAppearance(int Id);
	void Record(int Id, int Tick, vec2 Pos) { m_aTracks[Id].Record(Tick, Pos); }
	// 交互结束后只为仍在过渡中的玩家写入完整姿势。普通预测只写原来的紧凑坐标。
	void EnablePoseHistory(bool All, const CClientIdSet *pReturning = nullptr);
	template<typename TCore>
	void RecordCore(int Id, int Tick, const TCore &Core)
	{
		Record(Id, Tick, Core.m_Pos);
		if(m_pPoses && m_Recording.contains(Id))
			m_pPoses[Id].Record(Tick, Core);
	}
	// 快照合并前还会补走旧世界，钩联保留的旧角色也可能写入相同 tick。
	// 只在新角色获得第一对有效快照后清理旧轨迹，从本次合并的真实端点重新起步。
	template<typename F>
	void AcceptAppearances(CClientIdSet Visible, int Tick, const F &ReadCore)
	{
		Visible &= m_AwaitingAppearance;
		Visible.VisitSnapshot([&](int Id) {
			const auto *pCore = ReadCore(Id);
			Reset(Id, pCore ? pCore->m_Pos : vec2(0, 0));
			if(pCore)
				RecordCore(Id, Tick, *pCore);
		});
	}
	CPoseHistory::SPair Pose(int Id, int Tick, float Intra, int Earliest, int Latest) const
	{
		return m_pPoses && m_Recording.contains(Id) && !m_AwaitingAppearance.contains(Id) ? m_pPoses[Id].Sample(Tick, Intra, Earliest, Latest) : CPoseHistory::SPair{};
	}
	const CPositionTrack &Track(int Id) const { return m_aTracks[Id]; }
	const auto &Active() const { return m_Active; }

	template<typename TIds, typename F>
	void Publish(const TIds &Characters, bool Advanced, F &&PredictedPosition)
	{
		if(Advanced)
		{
			for(int Id : Characters)
				m_aPrevious[Id] = PredictedPosition(Id);
			m_Active = Characters.Members();
		}
		else
			m_Active &= Characters.Members();
		m_Filtered &= m_Active;
	}

	bool NeedsCorrection(uint64_t Scene) const { return m_CorrectedScene != Scene; }
	void FinishCorrection(uint64_t Scene) { m_CorrectedScene = Scene; }
	void Correct(int Id, const SCorrection &Time, vec2 Current, vec2 Previous, vec2 Predicted, vec2 Rendered, vec2 Snapshot);
	float AxisProgress(int Id, int Axis, int64_t Now) const;
	void BeginComparison() { m_Filtered.clear(); }
	void Compare(int Id, const SComparison &Time, vec2 Current, vec2 PriorPrediction);
	bool Filtered(int Id) const { return m_Filtered.contains(Id); }
	int FilteredTick(int Id) const { return m_aFiltered[Id].m_Tick; }
	vec2 Position(int Id, float Intra) const { return mix(m_aFiltered[Id].m_Previous, m_aFiltered[Id].m_Current, Intra); }
};

#endif
