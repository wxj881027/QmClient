#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_OUTLINES_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_OUTLINES_H

#include <game/client/component.h>
#include <game/map/map_load_task.h>
#include <game/map/qm_outline_gradient.h>

#include <array>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

class CTile;
class CTeleTile;

// 新地图不能复用旧描边；只有可选缓存的资源不足在此回退，未知异常继续传播。
template<typename TBuild>
bool QmPrepareOutlineMapCache(ivec2 &Size, std::vector<int> &vData, TBuild &&Build)
{
	vData.clear();
	Size = {0, 0};
	const auto Disable = [&] {
		Size = {0, 0};
		std::vector<int>().swap(vData);
	};
	try
	{
		std::forward<TBuild>(Build)();
		return true;
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
	catch(...)
	{
		Disable();
		throw;
	}
	Disable();
	return false;
}

struct SQmOutlineDrawKey
{
	struct SStyle
	{
		int m_Width = 0;
		int m_Count = 0;
		std::array<unsigned, qm_outline::MAX_COLORS> m_aColors{};
		bool operator==(const SStyle &) const = default;
	};

	ivec2 m_Begin{};
	ivec2 m_End{};
	int m_Alpha = 0;
	int m_SolidAlpha = 0;
	std::array<SStyle, 8> m_aStyles{};
	bool operator==(const SQmOutlineDrawKey &) const = default;
};

class COutlines : public CComponent
{
private:
	COptionalMapPreparation m_MapPreparation;
	CMapLoadTask PrepareMap();
	ivec2 m_MapDataSize;
	std::vector<int> m_vMapData;
	qm_outline::CRegions m_GradientRegions;
	SQmOutlineDrawKey m_LastDraw;
	int m_QuadContainer = -1;
	int m_CachedQuads = -1;
	void ClearGeometry();

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnMapLoad() override;
	void OnShutdown() override { ClearGeometry(); }
	void OnRender() override;
};

#endif
