#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_QUEUE_ROSTER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_QUEUE_ROSTER_H

#include <base/str.h>

#include <engine/client/enums.h>
#include <engine/shared/protocol.h>
#include <engine/shared/protocol7.h>

#include <generated/protocol7.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class CQmSkinQueueEntry
{
public:
	std::string m_SkinName;
	bool m_UseCustomColor = false;
	int m_ColorBody = 0;
	int m_ColorFeet = 0;
	bool m_HasSixup = false;
	char m_aaSixupSkinPartNames[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_LENGTH] = {};
	int m_aSixupUseCustomColors[protocol7::NUM_SKINPARTS] = {};
	int m_aSixupSkinPartColors[protocol7::NUM_SKINPARTS] = {};

	bool operator==(const CQmSkinQueueEntry &Other) const
	{
		if(m_SkinName != Other.m_SkinName || m_UseCustomColor != Other.m_UseCustomColor || m_HasSixup != Other.m_HasSixup)
			return false;
		if(!m_UseCustomColor)
			return !m_HasSixup || SixupEquals(Other);
		return m_ColorBody == Other.m_ColorBody && m_ColorFeet == Other.m_ColorFeet && (!m_HasSixup || SixupEquals(Other));
	}

private:
	bool SixupEquals(const CQmSkinQueueEntry &Other) const
	{
		for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
		{
			if(str_comp(m_aaSixupSkinPartNames[Part], Other.m_aaSixupSkinPartNames[Part]) != 0 ||
				m_aSixupUseCustomColors[Part] != Other.m_aSixupUseCustomColors[Part] ||
				m_aSixupSkinPartColors[Part] != Other.m_aSixupSkinPartColors[Part])
			{
				return false;
			}
		}
		return true;
	}
};

// 服务器预设持有唯一的来源列表。两个播放队列独立保留当前选择、轮换计时和手动编辑。
class CQmSkinQueueRoster
{
public:
	struct SKey
	{
		uint64_t m_AppearanceRevision;
		int m_MainId;
		int m_DummyId;
		int m_SixupConnection;
		bool operator==(const SKey &) const = default;
	};

	enum class ESync
	{
		UNCHANGED,
		UPDATED,
		APPLY_FIRST,
	};

private:
	using TQueue = std::vector<CQmSkinQueueEntry>;
	std::optional<SKey> m_Source;
	std::array<bool, NUM_DUMMIES> m_aCurrent{};

public:
	void Edited(int Dummy) { m_aCurrent[Dummy] = false; }
	void Invalidate()
	{
		m_Source.reset();
		m_aCurrent.fill(false);
	}

	template<typename FCollect>
	void Publish(const SKey &Key, TQueue &vServer, FCollect &&Collect)
	{
		if(m_Source && *m_Source == Key)
			return;

		// 只在来源变化时构建候选。按首次出现的玩家编号排列，散列相同仍逐项核对部件和颜色。
		TQueue vNext;
		vNext.reserve(vServer.size());
		std::array<unsigned, MAX_CLIENTS * 2> aSlots{};
		Collect([&](CQmSkinQueueEntry Entry) {
			// 最多每位玩家提供一项，查找始终保留空槽。
			if(vNext.size() >= MAX_CLIENTS)
				return;
			const auto Hash = std::hash<std::string_view>{}(Entry.m_SkinName);
			const auto Color = Entry.m_UseCustomColor ? static_cast<unsigned>(Entry.m_ColorBody) * 31u + static_cast<unsigned>(Entry.m_ColorFeet) : 0u;
			size_t Slot = (Hash ^ Color) % aSlots.size();
			while(aSlots[Slot])
			{
				if(vNext[aSlots[Slot] - 1] == Entry)
					return;
				Slot = (Slot + 1) % aSlots.size();
			}
			vNext.push_back(std::move(Entry));
			aSlots[Slot] = static_cast<unsigned>(vNext.size());
		});
		if(vNext != vServer)
		{
			vNext.swap(vServer);
			m_aCurrent.fill(false);
		}
		m_Source = Key;
	}

	ESync Sync(int Dummy, const TQueue &vServer, TQueue &vPlaying, int &Index)
	{
		if(m_aCurrent[Dummy])
			return ESync::UNCHANGED;
		if(vPlaying == vServer)
		{
			m_aCurrent[Dummy] = true;
			return ESync::UNCHANGED;
		}

		auto Match = vServer.end();
		if(!vPlaying.empty())
		{
			const size_t Previous = Index >= 0 && static_cast<size_t>(Index) < vPlaying.size() ? static_cast<size_t>(Index) : 0;
			Match = std::find(vServer.begin(), vServer.end(), vPlaying[Previous]);
		}
		vPlaying = vServer;
		Index = Match != vServer.end() ? static_cast<int>(Match - vServer.begin()) : 0;
		m_aCurrent[Dummy] = true;
		return Match == vServer.end() && !vServer.empty() ? ESync::APPLY_FIRST : ESync::UPDATED;
	}
};

#endif
