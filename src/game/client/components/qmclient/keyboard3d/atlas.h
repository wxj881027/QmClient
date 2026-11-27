#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_ATLAS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_ATLAS_H

#include "model.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace qm_keyboard3d
{
	struct SKeyBindVisualInfo
	{
		bool m_Bound = false;
		bool m_MultiCommand = false;
		bool m_Selected = false;
		bool m_Hovered = false;
		char m_aBindHint[48] = {};
	};

	// 为 16x8 网格（最多 128 颗键）离线光栅化双色注塑键帽图集 RGBA8 像素数据。
	// 纯 CPU、零外部文件 I/O（可选传入内存 TTF 字体字节以启用 FreeType 抗锯齿字形），OpenGL 与 Vulkan 共用同一份像素源。
	struct SKeycapAtlasData
	{
		int m_Width = 0;
		int m_Height = 0;
		int m_CellWidth = 80;
		int m_CellHeight = 80;
		std::vector<uint8_t> m_vRgba;
	};

	void BuildKeycapLegendAtlas(
		const SKeyboardGeometry &Geometry,
		ELegendMode LegendMode,
		const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo,
		SKeycapAtlasData &OutAtlas,
		int CellSize = 128,
		const uint8_t *pFontData = nullptr,
		size_t FontDataSize = 0,
		const uint8_t *pFallbackFontData = nullptr,
		size_t FallbackFontDataSize = 0);
} // namespace qm_keyboard3d

#endif
