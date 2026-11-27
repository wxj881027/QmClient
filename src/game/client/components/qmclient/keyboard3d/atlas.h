#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_ATLAS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_ATLAS_H

#include "model.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace qm_keyboard3d
{
	struct SKeyBindVisualInfo
	{
		bool m_Bound = false;
		bool m_MultiCommand = false;
		int m_CommandCount = 0;
		bool m_Selected = false;
		bool m_Hovered = false;
		char m_aBindHint[64] = {};
	};

	struct SOledDisplayInfo
	{
		std::string m_SelectedKeyLabel;
		int m_BoundKeyCount = 0;
	};

	// 为键帽与 Pro75 OLED 离线光栅化 RGBA8 像素图集（按物理宽高比等比行打包）。
	// CellSize 决定每个 UV 单元的像素密度：384 时图集为 6144x3072，兼顾长文本（bind 提示）锐度与显存占用。
	// 纯 CPU、零外部文件 I/O（可选传入内存 TTF 字体字节以启用 FreeType 抗锯齿字形），OpenGL 与 Vulkan 共用同一份像素源。
	struct SKeycapAtlasData
	{
		int m_Width = 0;
		int m_Height = 0;
		int m_CellWidth = 80;
		int m_CellHeight = 80;
		std::vector<uint8_t> m_vRgba;
	};

	// 解析用于 UI 胶囊/摘要展示的标准按键字符名（与实体键帽同源，保持大写如 "M"、"Space"）。
	std::string ResolveKeyDisplayLegend(const SKeyPlacement &Placement, ELegendMode Mode, EKeyboardModelId ModelId);

	void BuildKeycapLegendAtlas(
		const SKeyboardGeometry &Geometry,
		ELegendMode LegendMode,
		const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo,
		SKeycapAtlasData &OutAtlas,
		int CellSize = 128,
		const uint8_t *pFontData = nullptr,
		size_t FontDataSize = 0,
		const uint8_t *pFallbackFontData = nullptr,
		size_t FallbackFontDataSize = 0,
		const SOledDisplayInfo *pOledInfo = nullptr,
		int MainFaceIndex = 0,
		int FallbackFaceIndex = -1);
} // namespace qm_keyboard3d

#endif
