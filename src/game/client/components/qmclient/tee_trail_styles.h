#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_STYLES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_STYLES_H

#include <game/client/components/tclient/qm_tee_trail.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace qm_tee_trail
{
	// 借用帧缓冲的尾部，当前玩家的所有分段共用一份预算。
	// 只存起始下标，底层数组扩容时不会使已记录的区间失效。
	class CQuadOutput
	{
		std::vector<SQuad> &m_vFrame;
		const size_t m_First;

	public:
		CQuadOutput(std::vector<SQuad> &vFrame) :
			m_vFrame(vFrame), m_First(vFrame.size()) {}

		size_t Count() const { return m_vFrame.size() - m_First; }

		void Reserve() const
		{
			// 整帧只预留一条拖尾的上限，后续按实际写入量增长，跨帧复用。
			m_vFrame.reserve(MAX_QUADS);
		}

		void Rewind(size_t Count) const
		{
			m_vFrame.resize(m_First + Count);
		}

		void Add(vec2 A, vec2 B, vec2 C, vec2 D, ColorRGBA Ca, ColorRGBA Cb, ColorRGBA Cc, ColorRGBA Cd, bool Additive) const
		{
			if(Count() < MAX_QUADS && std::max({Ca.a, Cb.a, Cc.a, Cd.a}) >= 0.001f)
				m_vFrame.push_back({{A, B, C, D}, {Ca, Cb, Cc, Cd}, Additive});
		}
	};

	struct SPixelNoise
	{
		float m_Cluster;
		float m_Grain;
	};

	SPixelNoise SamplePixelNoise(int X, int Y, unsigned Seed);

	// 世界格与种子决定的噪声不随时间、颜色或宽度变化，缓存由渲染组件持有。
	class CPixelNoiseCache
	{
		struct SEntry
		{
			int m_X = 0, m_Y = 0;
			unsigned m_Seed = 0;
			bool m_Valid = false;
			SPixelNoise m_Noise{};
		};
		std::array<SEntry, 4096> m_aEntries{};

	public:
		const SPixelNoise &Get(int X, int Y, unsigned Seed);
	};

	// 采样器准备共同的轨迹和衰减，风格模块只负责可见形状。
	struct SStyleSample
	{
		vec2 m_Pos, m_Normal;
		ColorRGBA m_Tint;
		double m_Distance;
		float m_Age, m_Width, m_Alpha, m_Energy, m_Head, m_Remaining;
	};

	// 距离整数部分的低32位用于重播种；非有限值没有有效索引。
	std::optional<uint32_t> StyleCellId(double Distance);

	void BuildStyledEffect(const SStyleSample *pSamples, size_t Count, int Style, bool Preset, float Width, float PixelSize, unsigned Seed, const CQuadOutput &Output, CPixelNoiseCache *pPixelNoiseCache = nullptr);
}

#endif
