#ifndef GAME_CLIENT_PREDICTION_POSE_HISTORY_H
#define GAME_CLIENT_PREDICTION_POSE_HISTORY_H

#include <generated/protocol.h>

#include <array>

// 冻结回退和交互后的快照交接都需要同拍的角色、钩头和速度。只保留绘制核心，
// 不复制物理世界、输入或音效。两个端点只在本次场景发布时借用。
class CPoseHistory
{
public:
	static constexpr int MAX_LAG = 20;

private:
	// 另留起点、终点和下一拍的预览。
	static constexpr int CAPACITY = MAX_LAG + 3;
	struct SEntry
	{
		int m_Tick = -1;
		CNetObj_CharacterCore m_Core{};
	};
	std::array<SEntry, CAPACITY> m_aEntries;

public:
	struct SPair
	{
		const CNetObj_CharacterCore *m_pPrev = nullptr;
		const CNetObj_CharacterCore *m_pCur = nullptr;
		int m_Tick = -1;
		float m_Intra = 0.0f;

		explicit operator bool() const { return m_pPrev && m_pCur && m_Tick > 0; }
	};

	void Reset()
	{
		for(auto &Entry : m_aEntries)
			Entry.m_Tick = -1;
	}

	template<typename TCore>
	void Record(int Tick, const TCore &Core)
	{
		if(Tick < 0)
			return;
		auto &Entry = m_aEntries[Tick % CAPACITY];
		Core.Write(&Entry.m_Core);
		Entry.m_Tick = Tick;
	}

	SPair Sample(int Tick, float Intra, int Earliest, int Latest) const
	{
		if(Tick <= 0 || Tick - 1 < Earliest || Tick > Latest)
			return {};
		const auto &From = m_aEntries[(Tick - 1) % CAPACITY];
		const auto &To = m_aEntries[Tick % CAPACITY];
		if(From.m_Tick != Tick - 1 || To.m_Tick != Tick)
			return {};
		return {&From.m_Core, &To.m_Core, Tick, Intra};
	}
};

#endif
