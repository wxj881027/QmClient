#ifndef GAME_MAP_QM_ENTITY_SURFACE_TOPOLOGY_H
#define GAME_MAP_QM_ENTITY_SURFACE_TOPOLOGY_H

#include <game/map/qm_entity_overlay_build_plan.h>

#include <algorithm>
#include <array>
#include <bit>

enum
{
	QM_ENTITY_SURFACE_GRID_NONE = 0,
	QM_ENTITY_SURFACE_GRID_WALL_SOLID = 8,
	QM_ENTITY_SURFACE_GRID_WALL_NOHOOK = 9,
	QM_ENTITY_SURFACE_GRID_TELE_ENTRANCE = 10,
};

enum
{
	QM_ENTITY_SURFACE_NEIGHBOR_LEFT = 1 << 0,
	QM_ENTITY_SURFACE_NEIGHBOR_RIGHT = 1 << 1,
	QM_ENTITY_SURFACE_NEIGHBOR_TOP = 1 << 2,
	QM_ENTITY_SURFACE_NEIGHBOR_BOTTOM = 1 << 3,
};

enum
{
	QM_ENTITY_SURFACE_CORNER_TOP_LEFT = 1 << 0,
	QM_ENTITY_SURFACE_CORNER_TOP_RIGHT = 1 << 1,
	QM_ENTITY_SURFACE_CORNER_BOTTOM_RIGHT = 1 << 2,
	QM_ENTITY_SURFACE_CORNER_BOTTOM_LEFT = 1 << 3,
};

inline bool QmEntitySurfaceIsWall(int Type)
{
	return Type == QM_ENTITY_SURFACE_GRID_WALL_SOLID || Type == QM_ENTITY_SURFACE_GRID_WALL_NOHOOK;
}

struct SQmEntitySurfaceVertex
{
	std::array<unsigned, 4> m_aNeighborEdges{};
	std::array<unsigned, 4> m_aConcaveCorners{};
	std::array<unsigned, 4> m_aOwnedFillets{};
	std::array<std::array<unsigned, 4>, 4> m_aaSeamMaterials{};
};

// Solve one shared grid vertex. Quadrants and corner bits use NW, NE, SE, SW order.
inline SQmEntitySurfaceVertex QmResolveEntitySurfaceVertex(const std::array<int, 4> &aMaterials)
{
	SQmEntitySurfaceVertex Result;
	const unsigned EmptyMask = static_cast<unsigned>(aMaterials[0] == 0) |
				   (static_cast<unsigned>(aMaterials[1] == 0) << 1) |
				   (static_cast<unsigned>(aMaterials[2] == 0) << 2) |
				   (static_cast<unsigned>(aMaterials[3] == 0) << 3);
	const int Occupied = 4 - std::popcount(EmptyMask);
	if(Occupied < 2)
		return Result;

	bool RoundConcave = false;
	int FilletMaterial = 0;
	constexpr int Water = CQmEntityOverlayBuildPlan::FREEZE + 1;
	if(Occupied == 3)
	{
		const int Empty = std::countr_zero(EmptyMask);
		const int Next = aMaterials[(Empty + 1) % 4];
		const int Opposite = aMaterials[(Empty + 2) % 4];
		const int Prev = aMaterials[(Empty + 3) % 4];
		if(Next == Opposite && Opposite == Prev)
			RoundConcave = Next != QM_ENTITY_SURFACE_GRID_TELE_ENTRANCE;
		else if(QmEntitySurfaceIsWall(Opposite))
		{
			const bool NextWall = QmEntitySurfaceIsWall(Next);
			const bool PrevWall = QmEntitySurfaceIsWall(Prev);
			RoundConcave = (NextWall && (PrevWall || Prev == Water)) || (PrevWall && Next == Water);
			if(RoundConcave && !(NextWall && PrevWall))
				FilletMaterial = Water;
		}
		else if(Opposite == Water && QmEntitySurfaceIsWall(Next) && QmEntitySurfaceIsWall(Prev))
		{
			RoundConcave = true;
			FilletMaterial = std::max(Next, Prev);
		}
	}

	constexpr unsigned s_aNextEdge[] = {QM_ENTITY_SURFACE_NEIGHBOR_RIGHT, QM_ENTITY_SURFACE_NEIGHBOR_BOTTOM, QM_ENTITY_SURFACE_NEIGHBOR_LEFT, QM_ENTITY_SURFACE_NEIGHBOR_TOP};
	constexpr unsigned s_aPrevEdge[] = {QM_ENTITY_SURFACE_NEIGHBOR_BOTTOM, QM_ENTITY_SURFACE_NEIGHBOR_LEFT, QM_ENTITY_SURFACE_NEIGHBOR_TOP, QM_ENTITY_SURFACE_NEIGHBOR_RIGHT};
	for(int Quadrant = 0; Quadrant < 4; ++Quadrant)
	{
		if(aMaterials[Quadrant] == 0)
			continue;
		const int Next = aMaterials[(Quadrant + 1) % 4];
		const int Prev = aMaterials[(Quadrant + 3) % 4];
		const int Corner = (Quadrant + 2) % 4;
		const int Diagonal = aMaterials[Corner];
		if(Next)
			Result.m_aNeighborEdges[Quadrant] |= s_aNextEdge[Quadrant];
		if(Prev)
			Result.m_aNeighborEdges[Quadrant] |= s_aPrevEdge[Quadrant];
		if(RoundConcave)
		{
			Result.m_aConcaveCorners[Quadrant] |= 1u << Corner;
			if(Diagonal == 0)
				Result.m_aOwnedFillets[Quadrant] |= 1u << Corner;
		}
		if(FilletMaterial && Diagonal == 0)
			Result.m_aaSeamMaterials[Quadrant][Corner] = FilletMaterial;
		if(Occupied == 4 && Next == Prev && Next == Diagonal && Next != aMaterials[Quadrant] &&
			Next != QM_ENTITY_SURFACE_GRID_TELE_ENTRANCE && aMaterials[Quadrant] != QM_ENTITY_SURFACE_GRID_TELE_ENTRANCE &&
			!(QmEntitySurfaceIsWall(Next) && QmEntitySurfaceIsWall(aMaterials[Quadrant])))
			Result.m_aaSeamMaterials[Quadrant][Corner] = Next;
	}
	return Result;
}

#endif
