#ifndef GAME_MAP_ENVELOPE_MANAGER_H
#define GAME_MAP_ENVELOPE_MANAGER_H

#include <engine/map.h>

#include <game/map/envelope_extrema.h>
#include <game/map/render_interfaces.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

class CEnvelopeManager
{
public:
	CEnvelopeManager(const IEnvelopeEval *pEnvelopeEval, IMap *pMap) :
		m_pEnvelopeEval(pEnvelopeEval), m_EnvelopeExtrema(pMap) {}

	void SetEnvelopeEval(const IEnvelopeEval *pEnvelopeEval)
	{
		m_pEnvelopeEval = pEnvelopeEval;
		++m_Revision;
		for(auto &aSamples : m_aaSamples)
			for(auto &Sample : aSamples)
				Sample.m_Index = -1;
	}
	uint64_t Revision() const { return m_Revision; }

	// 同一地图上的多个图层和镜头共享在线时钟。颜色与位置的默认值和通道数不同，分开缓存。
	// 离线包络每次调用读取本机时钟，不能合并。槽位冲突时重新求值，不依赖哈希相等。
	ColorRGBA Sample(const std::optional<std::chrono::nanoseconds> &Time, int Index, int Offset, bool Color)
	{
		ColorRGBA Result = Color ? ColorRGBA(1.f, 1.f, 1.f, 1.f) : ColorRGBA(0.f, 0.f, 0.f, 0.f);
		if(Index < 0 || !m_pEnvelopeEval)
			return Result;
		if(!Time)
		{
			m_pEnvelopeEval->EnvelopeEval(Offset, Index, Result, Color ? 4 : 3);
			return Result;
		}

		const uint32_t Hash = static_cast<uint32_t>(Index) * 0x9e3779b9u + static_cast<uint32_t>(Offset) * 0x85ebca6bu;
		auto &Sample = m_aaSamples[Color ? 1 : 0][Hash >> (32 - SAMPLE_BITS)];
		if(Sample.m_Index == Index && Sample.m_Offset == Offset && Sample.m_Time == *Time)
			return Sample.m_Value;
		m_pEnvelopeEval->EnvelopeEval(Offset, Index, Result, Color ? 4 : 3);
		Sample = {Index, Offset, *Time, Result};
		return Result;
	}
	const IEnvelopeEval *EnvelopeEval() const { return m_pEnvelopeEval; }
	const CEnvelopeExtrema *EnvelopeExtrema() const { return &m_EnvelopeExtrema; }

private:
	static constexpr unsigned SAMPLE_BITS = 6;
	struct SSample
	{
		int m_Index = -1;
		int m_Offset = 0;
		std::chrono::nanoseconds m_Time{};
		ColorRGBA m_Value{};
	};
	const IEnvelopeEval *m_pEnvelopeEval;
	CEnvelopeExtrema m_EnvelopeExtrema;
	uint64_t m_Revision = 1;
	std::array<std::array<SSample, 1u << SAMPLE_BITS>, 2> m_aaSamples{};
};

#endif
