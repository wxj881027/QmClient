/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "flow.h"

#include <base/log.h>

#include <engine/graphics.h>

#include <game/layers.h>
#include <game/mapitems.h>

#include <array>
#include <limits>

CFlow::CFlow()
{
	m_pCells = nullptr;
	m_Height = 0;
	m_Width = 0;
	m_Spacing = 16;
}

void CFlow::DbgRender()
{
	if(!m_pCells)
		return;

	Graphics()->TextureClear();
	IGraphics::CLineItemBatch LineItemBatch;
	Graphics()->LinesBatchBegin(&LineItemBatch);
	for(int y = 0; y < m_Height; y++)
	{
		for(int x = 0; x < m_Width; x++)
		{
			vec2 Pos(x * m_Spacing, y * m_Spacing);
			vec2 Vel = m_pCells[y * m_Width + x].m_Vel * 0.01f;
			const IGraphics::CLineItem Item = IGraphics::CLineItem(Pos.x, Pos.y, Pos.x + Vel.x, Pos.y + Vel.y);
			Graphics()->LinesBatchDraw(&LineItemBatch, &Item, 1);
		}
	}
	Graphics()->LinesBatchEnd(&LineItemBatch);
}

void CFlow::Init()
{
	free(m_pCells);
	m_pCells = nullptr;

	CMapItemLayerTilemap *pTilemap = Layers()->GameLayer();
	if(pTilemap == nullptr || pTilemap->m_Width <= 0 || pTilemap->m_Height <= 0 || m_Spacing <= 0 ||
		pTilemap->m_Width > std::numeric_limits<int>::max() / 32 ||
		pTilemap->m_Height > std::numeric_limits<int>::max() / 32)
	{
		m_Width = 0;
		m_Height = 0;
		return;
	}
	m_Width = pTilemap->m_Width * 32 / m_Spacing;
	m_Height = pTilemap->m_Height * 32 / m_Spacing;
	if(m_Width <= 0 || m_Height <= 0 || (size_t)m_Width > std::numeric_limits<size_t>::max() / (size_t)m_Height)
	{
		m_Width = 0;
		m_Height = 0;
		return;
	}

	// allocate and clear
	const size_t CellCount = (size_t)m_Width * (size_t)m_Height;
	if(CellCount > std::numeric_limits<size_t>::max() / sizeof(CCell))
	{
		m_Width = 0;
		m_Height = 0;
		return;
	}
	m_pCells = (CCell *)calloc(CellCount, sizeof(CCell));
	if(m_pCells == nullptr)
	{
		log_error("flow", "Failed to allocate flow grid.");
		m_Width = 0;
		m_Height = 0;
		return;
	}
	for(int y = 0; y < m_Height; y++)
		for(int x = 0; x < m_Width; x++)
			m_pCells[y * m_Width + x].m_Vel = vec2(0.0f, 0.0f);
}

void CFlow::Update()
{
	if(!m_pCells)
		return;

	for(int y = 0; y < m_Height; y++)
		for(int x = 0; x < m_Width; x++)
			m_pCells[y * m_Width + x].m_Vel *= 0.85f;
}

vec2 CFlow::Get(vec2 Pos)
{
	if(!m_pCells)
		return vec2(0, 0);

	int x = (int)(Pos.x / m_Spacing);
	int y = (int)(Pos.y / m_Spacing);
	if(x < 0 || y < 0 || x >= m_Width || y >= m_Height)
		return vec2(0, 0);

	return m_pCells[y * m_Width + x].m_Vel;
}

void CFlow::Add(vec2 Pos, vec2 Vel, float Size)
{
	if(!m_pCells)
		return;

	int x = (int)(Pos.x / m_Spacing);
	int y = (int)(Pos.y / m_Spacing);
	if(x < 0 || y < 0 || x >= m_Width || y >= m_Height)
		return;

	m_pCells[y * m_Width + x].m_Vel += Vel;
}

void CFlow::AddExplosion(vec2 Pos)
{
	// 未建立流场时整次注入为空。只有存在网格时才准备与爆炸位置无关的径向速度。
	if(!m_pCells)
		return;

	struct SImpulse
	{
		vec2 m_Offset;
		vec2 m_Vel;
	};
	static const auto s_aImpulses = [] {
		constexpr int Radius = 8;
		constexpr int Width = Radius * 2 + 1;
		std::array<SImpulse, Width * Width - 1> aImpulses;
		size_t Index = 0;
		for(int y = -Radius; y <= Radius; ++y)
			for(int x = -Radius; x <= Radius; ++x)
			{
				if(x == 0 && y == 0)
					continue;
				const vec2 Delta(x, y);
				const float Scale = 1 - (length(Delta) / length(vec2(Radius, Radius)));
				aImpulses[Index++] = {Delta * 16.0f, normalize(Delta) * 5000.0f * Scale};
			}
		return aImpulses;
	}();
	for(const auto &Impulse : s_aImpulses)
		Add(Pos + Impulse.m_Offset, Impulse.m_Vel, 10.0f);
}
