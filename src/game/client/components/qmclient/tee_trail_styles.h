#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_STYLES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_STYLES_H

#include <game/client/components/qmclient/tee_trail_render.h>
#include <game/client/components/qmclient/trail_band_section.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace qm_tee_trail
{
	// 预算针对单个玩家裁剪之前的输出。屏外四边形也占用额度，镜头不能影响尾端形状。
	class CQuadOutput
	{
		std::vector<SQuad> *m_pFrame = nullptr;
		const SVisibleMesh *m_pVisible = nullptr;
		mutable size_t m_Count = 0;

	public:
		CQuadOutput(std::vector<SQuad> &vFrame) : m_pFrame(&vFrame) {}
		explicit CQuadOutput(const SVisibleMesh &Visible) : m_pVisible(&Visible) {}

		size_t Count() const { return m_Count; }

		void Reserve() const
		{
			// 整帧只预留一条拖尾的上限，后续按实际写入量增长，跨帧复用。
			if(!m_pVisible)
				m_pFrame->reserve(MAX_QUADS);
		}

		void Add(vec2 A, vec2 B, vec2 C, vec2 D, ColorRGBA Ca, ColorRGBA Cb, ColorRGBA Cc, ColorRGBA Cd, bool Additive) const
		{
			if(m_Count >= MAX_QUADS || !(std::max({Ca.a, Cb.a, Cc.a, Cd.a}) >= 0.001f))
				return;
			++m_Count;
			if(m_pVisible)
				m_pVisible->Add({{A, B, C, D}, {Ca, Cb, Cc, Cd}, Additive});
			else
				m_pFrame->push_back({{A, B, C, D}, {Ca, Cb, Cc, Cd}, Additive});
		}

		// 像素合并后是轴对齐、纯色的一行，四角只需一次颜色转换。
		void PixelRow(vec2 Min, vec2 Max, ColorRGBA Color, bool Additive) const
		{
			if(!m_pVisible)
			{
				Add(Min, {Max.x, Min.y}, Max, {Min.x, Max.y}, Color, Color, Color, Color, Additive);
				return;
			}
			if(m_Count >= MAX_QUADS || !(Color.a >= 0.001f))
				return;
			++m_Count;
			if(Max.x < m_pVisible->m_Min.x || Min.x > m_pVisible->m_Max.x ||
				Max.y < m_pVisible->m_Min.y || Min.y > m_pVisible->m_Max.y)
				return;
			const auto Tint = IGraphics::NormalizeColor(Color);
			m_pVisible->Emit({{{Min, Tint}, {{Max.x, Min.y}, Tint}, {Max, Tint}, {{Min.x, Max.y}, Tint}}}, Additive);
		}

		void BandSegment(const SQmTrailBandSection &A, const SQmTrailBandSection &B, bool Additive) const
		{
			if(!m_pVisible)
			{
				for(int i = 0; i < 3; ++i)
					Add(A.m_aPos[i], B.m_aPos[i], B.m_aPos[i + 1], A.m_aPos[i + 1],
						A.m_aColor[i], B.m_aColor[i], B.m_aColor[i + 1], A.m_aColor[i + 1], Additive);
				return;
			}

			// 每个截面的两个内点同色，外点仅把透明度归零。三条带共享两次颜色量化。
			if(m_Count >= MAX_QUADS || !(std::max(A.m_aColor[1].a, B.m_aColor[1].a) >= 0.001f))
				return;
			const size_t Strips = std::min(MAX_QUADS - m_Count, size_t{3});
			m_Count += Strips;
			const auto Ca = IGraphics::NormalizeColor(A.m_aColor[1]);
			const auto Cb = IGraphics::NormalizeColor(B.m_aColor[1]);
			auto ClearA = Ca;
			auto ClearB = Cb;
			ClearA.a = ClearB.a = 0;
			for(size_t i = 0; i < Strips; ++i)
			{
				const auto &Pa = A.m_aPos;
				const auto &Pb = B.m_aPos;
				if(m_pVisible->Visible(Pa[i], Pb[i], Pb[i + 1], Pa[i + 1]))
					m_pVisible->Emit({{{Pa[i], i == 0 ? ClearA : Ca}, {Pb[i], i == 0 ? ClearB : Cb},
								 {Pb[i + 1], i == 2 ? ClearA : Ca}, {Pa[i + 1], i == 2 ? ClearB : Cb}}},
						Additive);
			}
		}
	};

	struct SPixelNoise
	{
		float m_Cluster;
		float m_Grain;
	};

	SPixelNoise SamplePixelNoise(int X, int Y, unsigned Seed);

	struct SPixelGrid;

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
		std::unique_ptr<SPixelGrid> m_pGrid;

	public:
		CPixelNoiseCache();
		~CPixelNoiseCache();
		SPixelGrid &Grid();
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
