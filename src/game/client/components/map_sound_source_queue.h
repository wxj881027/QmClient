#ifndef GAME_CLIENT_COMPONENTS_MAP_SOUND_SOURCE_QUEUE_H
#define GAME_CLIENT_COMPONENTS_MAP_SOUND_SOURCE_QUEUE_H

#include <base/color.h>
#include <base/math.h>

#include <engine/sound.h>

#include <game/layers.h>
#include <game/map/map_render_items.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

struct SMapSoundSource
{
	int m_Sound = -1;
	bool m_HighDetail = false;
	bool m_Finished = false;
	ISound::CVoiceHandle m_Voice;
	const CMapItemGroup *m_pGroup = nullptr;
	const CSoundSource *m_pSource = nullptr;
};

// 全部来源都已结束、尚未开始或被画质设置过滤时，队列只在越过某个开始时间时改变。
// 回放倒退到已播放来源的开始时间之前也要重新扫描，才能在下一次经过时重新触发。
class CMapSoundActivity
{
	float m_LastFinishedStart = 0.0f;
	float m_NextStart = 0.0f;
	bool m_HighDetail = false;
	bool m_Idle = false;

public:
	bool BeginFrame(float Time, bool HighDetail)
	{
		if(m_Idle && HighDetail == m_HighDetail && Time >= m_LastFinishedStart && Time < m_NextStart)
			return false;
		m_HighDetail = HighDetail;
		m_LastFinishedStart = -std::numeric_limits<float>::infinity();
		m_NextStart = std::numeric_limits<float>::infinity();
		m_Idle = std::isfinite(Time);
		return true;
	}

	void WaitUntil(int Delay) { m_NextStart = std::min(m_NextStart, static_cast<float>(Delay)); }
	void Finished(int Delay) { m_LastFinishedStart = std::max(m_LastFinishedStart, static_cast<float>(Delay)); }
	void Wake() { m_Idle = false; }
};

// 一次地图声音提交共用一份相机和包络视图。帧结束后不保留地图指针或旧视角的结果。
template<typename TEvaluator>
class CMapSoundFrame
{
	const TEvaluator &m_Evaluator;
	const vec2 m_Center;
	std::optional<bool> m_ShareTime;
	std::optional<std::array<int, 4>> m_Group;
	std::optional<std::array<int, 4>> m_Previous;
	vec2 m_GroupShift;
	vec2 m_PreviousPosition;

	struct SCurve
	{
		int m_Index;
		int m_Offset;
		vec2 m_Value;
	};
	// 位置和音量各占 32 格。位图标识本帧已填写的格子，冲突只导致重新求值。
	std::array<SCurve, 64> m_aCurves;
	uint64_t m_Used = 0;

	bool ShareTime()
	{
		// 离线包络按实际调用时刻采样，不能借用上一次求值。
		if(!m_ShareTime.has_value())
			m_ShareTime = m_Evaluator.OnlineSampleTime().has_value();
		return *m_ShareTime;
	}

	template<int Channels>
	vec2 Curve(int Index, int Offset)
	{
		static_assert(Channels == 1 || Channels == 2);
		const uint32_t Key = static_cast<uint32_t>(Index) * 0x9e3779b9u + static_cast<uint32_t>(Offset) * 0x85ebca6bu;
		const unsigned Slot = (Key >> 27) + (Channels - 1) * 32;
		const uint64_t Bit = uint64_t{1} << Slot;
		auto &Entry = m_aCurves[Slot];
		if((m_Used & Bit) && Entry.m_Index == Index && Entry.m_Offset == Offset && ShareTime())
			return Entry.m_Value;
		// 缺失或无效包络不改写默认量。位置默认原点，音量默认全量。
		ColorRGBA Result(Channels == 1 ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
		m_Evaluator.EnvelopeEval(Offset, Index, Result, Channels);
		Entry = {Index, Offset, vec2(Result.r, Result.g)};
		m_Used |= Bit;
		return Entry.m_Value;
	}

public:
	CMapSoundFrame(const TEvaluator &Evaluator, vec2 Center) :
		m_Evaluator(Evaluator), m_Center(Center) {}

	vec2 Position(const CMapItemGroup &Group, const CSoundSource &Source)
	{
		const std::array GroupKey{Group.m_ParallaxX, Group.m_ParallaxY, Group.m_OffsetX, Group.m_OffsetY};
		if(!m_Group || *m_Group != GroupKey)
		{
			m_Group = GroupKey;
			m_Previous.reset();
			m_GroupShift = vec2(m_Center.x * (1.0f - Group.m_ParallaxX / 100.0f), m_Center.y * (1.0f - Group.m_ParallaxY / 100.0f));
		}
		const std::array Key{Source.m_Position.x, Source.m_Position.y, Source.m_PosEnv, Source.m_PosEnvOffset};
		if(m_Previous && *m_Previous == Key && (Source.m_PosEnv < 0 || ShareTime()))
			return m_PreviousPosition;

		const vec2 Offset = Source.m_PosEnv >= 0 ? Curve<2>(Source.m_PosEnv, Source.m_PosEnvOffset) : vec2(0, 0);
		vec2 Position(fx2f(Source.m_Position.x) + Offset.x, fx2f(Source.m_Position.y) + Offset.y);
		// 保留原计算的加减顺序，尤其是大地图坐标下的浮点舍入。
		Position += m_GroupShift;
		Position.x -= Group.m_OffsetX;
		Position.y -= Group.m_OffsetY;
		m_Previous = Key;
		m_PreviousPosition = Position;
		return Position;
	}

	float Volume(const CSoundSource &Source)
	{
		return Source.m_SoundEnv >= 0 ? Curve<1>(Source.m_SoundEnv, Source.m_SoundEnvOffset).x : 1.0f;
	}
};

// 调用前须终结旧来源的播放，复用队列容量并在完整准备后发布。
// CLayers::Init 已固定声音层数据。声源与组元数据均只读借用至整张地图卸载，播放句柄仍逐项独立。
template<typename TAllocator>
bool PrepareMapSoundSourceQueue(const CLayers &Layers, std::span<const int> aSounds,
	std::vector<SMapSoundSource, TAllocator> &vOutput) noexcept
{
	try
	{
		std::vector<SMapSoundSource, TAllocator> vCandidate(vOutput.get_allocator());
		vCandidate.swap(vOutput);
		vCandidate.clear();
		IMap *pMap = Layers.Map();
		if(!pMap)
			return false;
		if(std::none_of(aSounds.begin(), aSounds.end(), [](int Id) { return Id >= 0; }))
		{
			vOutput.swap(vCandidate);
			return true;
		}
		int LayersStart, LayersNum;
		pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersNum);
		for(int GroupIndex = 0; GroupIndex < Layers.NumGroups(); ++GroupIndex)
		{
			const CMapItemGroup *pGroup = Layers.GetGroup(GroupIndex);
			if(!pGroup)
				continue;
			for(int LayerIndex = 0; LayerIndex < pGroup->m_NumLayers; ++LayerIndex)
			{
				const CMapItemLayer *pLayer = Layers.GetLayer(pGroup->m_StartLayer + LayerIndex);
				if(!pLayer || pLayer->m_Type != LAYERTYPE_SOUNDS)
					continue;
				const auto SoundLayer = MapRenderItems::ReadSoundLayer(*pMap, LayersStart + pGroup->m_StartLayer + LayerIndex);
				if(!SoundLayer || SoundLayer->m_Version < 1 || SoundLayer->m_Version > 2)
					continue;
				if(SoundLayer->m_Sound < 0 || static_cast<size_t>(SoundLayer->m_Sound) >= aSounds.size() || aSounds[SoundLayer->m_Sound] == -1)
					continue;
				const auto Sources = MapRenderItems::ReadDataItems<CSoundSource>(*pMap, SoundLayer->m_Data,
					SoundLayer->m_NumSources, MapRenderItems::EDataCountPolicy::ALLOW_PARTIAL);
				if(Sources.size() > vCandidate.max_size() - vCandidate.size())
					return false;
				const size_t Required = vCandidate.size() + Sources.size();
				if(Required > vCandidate.capacity())
				{
					const size_t Existing = vCandidate.capacity();
					const size_t Growth = std::min(Existing, vCandidate.max_size() - Existing);
					vCandidate.reserve(std::max(Required, Existing + Growth));
				}
				for(const auto &Source : Sources)
				{
					vCandidate.push_back({SoundLayer->m_Sound, (pLayer->m_Flags & LAYERFLAG_DETAIL) != 0,
						false, {}, pGroup, &Source});
				}
			}
		}
		vOutput.swap(vCandidate);
		return true;
	}
	catch(...)
	{
		// 候选自行回收；分配或读取失败不发布部分来源。
		vOutput.clear();
		return false;
	}
}

#endif // GAME_CLIENT_COMPONENTS_MAP_SOUND_SOURCE_QUEUE_H
