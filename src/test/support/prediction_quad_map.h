#ifndef TEST_SUPPORT_PREDICTION_QUAD_MAP_H
#define TEST_SUPPORT_PREDICTION_QUAD_MAP_H

#include <game/gamecore.h>

#include <test/support/prediction_collision_map.h>

#include <array>

// 可钩住的四边形，测试可选用线性位移包络。图层、动画及碰撞均由客户端读取处理。
class CPredictionQuadMap : public CPredictionCollisionMap
{
	CMapItemLayerQuads m_QuadLayer{};
	CQuad m_Quad{};
	CMapItemEnvelope m_Envelope{};
	std::array<CEnvPoint, 2> m_aPoints{};
	const int m_QuadItem = CPredictionCollisionMap::NumItems();

public:
	explicit CPredictionQuadMap(int HorizontalTravel = 0)
	{
		auto *pGroup = static_cast<CMapItemGroup *>(CPredictionCollisionMap::GetItem(0));
		++pGroup->m_NumLayers;
		m_QuadLayer.m_Layer.m_Type = LAYERTYPE_QUADS;
		m_QuadLayer.m_Version = 2;
		m_QuadLayer.m_NumQuads = 1;
		m_QuadLayer.m_Data = CPredictionCollisionMap::NumData();
		StrToInts(m_QuadLayer.m_aName, std::size(m_QuadLayer.m_aName), "QHook");
		m_Quad.m_PosEnv = m_Quad.m_ColorEnv = -1;
		if(HorizontalTravel)
		{
			m_Quad.m_PosEnv = 0;
			m_Envelope.m_Version = 2;
			m_Envelope.m_Channels = 3;
			m_Envelope.m_NumPoints = static_cast<int>(m_aPoints.size());
			m_aPoints[0].m_Curvetype = m_aPoints[1].m_Curvetype = CURVETYPE_LINEAR;
			m_aPoints[1].m_Time = CFixedTime(1000);
			m_aPoints[1].m_aValues[0] = f2fx(HorizontalTravel);
		}
		m_Quad.m_aPoints[0] = ivec2(f2fx(32), f2fx(32));
		m_Quad.m_aPoints[1] = ivec2(f2fx(64), f2fx(32));
		m_Quad.m_aPoints[2] = ivec2(f2fx(32), f2fx(64));
		m_Quad.m_aPoints[3] = ivec2(f2fx(64), f2fx(64));
		m_Quad.m_aPoints[4] = ivec2(f2fx(48), f2fx(48));
		for(auto &Color : m_Quad.m_aColors)
			Color = CColor(255, 255, 255, 255);
	}

	int NumData() const override { return m_QuadLayer.m_Data + 1; }
	int GetDataSize(int Index) const override
	{
		return Index == m_QuadLayer.m_Data ? static_cast<int>(sizeof(m_Quad)) : CPredictionCollisionMap::GetDataSize(Index);
	}
	void *GetData(int Index) override
	{
		return Index == m_QuadLayer.m_Data ? &m_Quad : CPredictionCollisionMap::GetData(Index);
	}
	int NumItems() const override { return m_QuadItem + (m_Quad.m_PosEnv >= 0 ? 3 : 1); }
	int GetItemSize(int Index) override
	{
		if(Index == m_QuadItem + 1)
			return sizeof(m_Envelope);
		if(Index == m_QuadItem + 2)
			return sizeof(m_aPoints);
		return Index == m_QuadItem ? static_cast<int>(sizeof(m_QuadLayer)) : CPredictionCollisionMap::GetItemSize(Index);
	}
	void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) override
	{
		if(Index < m_QuadItem || Index >= NumItems())
			return CPredictionCollisionMap::GetItem(Index, pType, pId);
		if(pType)
			*pType = Index == m_QuadItem ? MAPITEMTYPE_LAYER : (Index == m_QuadItem + 1 ? MAPITEMTYPE_ENVELOPE : MAPITEMTYPE_ENVPOINTS);
		if(pId)
			*pId = Index == m_QuadItem ? m_QuadItem - 1 : 0;
		if(Index == m_QuadItem + 1)
			return &m_Envelope;
		if(Index == m_QuadItem + 2)
			return m_aPoints.data();
		return &m_QuadLayer;
	}
	void GetType(int Type, int *pStart, int *pNum) override
	{
		CPredictionCollisionMap::GetType(Type, pStart, pNum);
		if(Type == MAPITEMTYPE_LAYER)
			++*pNum;
		else if(m_Quad.m_PosEnv >= 0 && (Type == MAPITEMTYPE_ENVELOPE || Type == MAPITEMTYPE_ENVPOINTS))
		{
			*pStart = m_QuadItem + (Type == MAPITEMTYPE_ENVELOPE ? 1 : 2);
			*pNum = 1;
		}
	}
	int FindItemIndex(int Type, int Id) override
	{
		int Start, Count;
		GetType(Type, &Start, &Count);
		return Id >= 0 && Id < Count ? Start + Id : -1;
	}
};

#endif
