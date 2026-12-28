#ifndef GAME_MAP_QM_ENTITY_PROCEDURAL_H
#define GAME_MAP_QM_ENTITY_PROCEDURAL_H

#include <base/math.h>

#include <game/map/map_load_task.h>
#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/map/qm_entity_surface_topology.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <vector>

enum
{
	QM_ENTITY_NEIGHBOR_LEFT = QM_ENTITY_SURFACE_NEIGHBOR_LEFT,
	QM_ENTITY_NEIGHBOR_RIGHT = QM_ENTITY_SURFACE_NEIGHBOR_RIGHT,
	QM_ENTITY_NEIGHBOR_TOP = QM_ENTITY_SURFACE_NEIGHBOR_TOP,
	QM_ENTITY_NEIGHBOR_BOTTOM = QM_ENTITY_SURFACE_NEIGHBOR_BOTTOM,
};

enum
{
	QM_ENTITY_CORNER_TOP_LEFT = QM_ENTITY_SURFACE_CORNER_TOP_LEFT,
	QM_ENTITY_CORNER_TOP_RIGHT = QM_ENTITY_SURFACE_CORNER_TOP_RIGHT,
	QM_ENTITY_CORNER_BOTTOM_RIGHT = QM_ENTITY_SURFACE_CORNER_BOTTOM_RIGHT,
	QM_ENTITY_CORNER_BOTTOM_LEFT = QM_ENTITY_SURFACE_CORNER_BOTTOM_LEFT,
};

// 程序化网格的低 4 位保存类型编号：1..7 对应实体分类，8/9 对应
// 可钩 / 不可钩墙体。墙体沿用同一套邻域缓存，轮廓与填充不会各算一套。
enum
{
	QM_ENTITY_GRID_NONE = QM_ENTITY_SURFACE_GRID_NONE,
	QM_ENTITY_GRID_WALL_SOLID = QM_ENTITY_SURFACE_GRID_WALL_SOLID,
	QM_ENTITY_GRID_WALL_NOHOOK = QM_ENTITY_SURFACE_GRID_WALL_NOHOOK,
	QM_ENTITY_SURFACE_TELE_ENTRANCE = QM_ENTITY_SURFACE_GRID_TELE_ENTRANCE,
};

inline bool QmEntityVisibleTeleEntrance(int Type, bool TeleVisible, bool CheckpointVisible)
{
	switch(Type)
	{
	case TILE_TELEIN:
	case TILE_TELEINEVIL:
	case TILE_TELEINWEAPON:
	case TILE_TELEINHOOK:
		return TeleVisible;
	case TILE_TELECHECKIN:
	case TILE_TELECHECKINEVIL:
		return CheckpointVisible;
	default:
		return false;
	}
}

inline bool QmEntityGridIsWallType(int Type)
{
	return QmEntitySurfaceIsWall(Type);
}

inline int QmEntityWallCategory(int Type)
{
	return Type == QM_ENTITY_GRID_WALL_NOHOOK ? 1 : 0;
}

inline bool QmEntityIsWallTile(int Index)
{
	return Index == TILE_SOLID || Index == TILE_NOHOOK;
}

struct SQmEntityTelePaint
{
	ColorRGBA m_Fill;
	ColorRGBA m_Border;
};

inline ColorRGBA QmEntityEnamelMosaicBase(bool Start, bool Custom, ColorRGBA Color)
{
	if(!Custom)
		Color = ColorRGBA(Start ? 0xA0B0C0 : 0xC0A0A0, false).WithAlpha(Color.a);
	return Color;
}

inline ColorRGBA QmEntityEnamelMosaicCell(ColorRGBA Base, float Dark, float Highlight)
{
	const float LightMix = 0.12f * Highlight;
	const float DarkScale = mix(0.39f, 0.34f, Highlight);
	for(int Channel = 0; Channel < 3; ++Channel)
		Base[Channel] = mix(mix(Base[Channel], 1.0f, LightMix), Base[Channel] * DarkScale, Dark);
	return Base;
}

inline int QmEntityMosaicCells(int Style)
{
	return Style == QM_ENTITY_STYLE_ENAMEL ? 4 : 2;
}

inline ColorRGBA QmEntityMosaicCellColor(int Style, bool Start, ColorRGBA Base, int Row, int Column)
{
	if(Style == QM_ENTITY_STYLE_ENAMEL)
	{
		const bool DarkQuadrant = (Row / 2) != (Column / 2);
		const bool HighlightCell = (Row % 2) == (Column % 2);
		return QmEntityEnamelMosaicCell(Base, DarkQuadrant, HighlightCell);
	}

	const float Contrast = Start ? 0.16f / 0.55f : 0.16f / 0.48f;
	const float Opacity = ((Row + Column) & 1) == 0 ? 1.0f : Contrast;
	return Base.WithAlpha(Base.a * Opacity);
}

inline SQmEntityTelePaint QmEntityTelePaint(ColorRGBA Accent, bool Exit, bool CustomFill, unsigned FillHsla, bool CustomOutline, unsigned OutlineHsla, float OutlineOpacity)
{
	ColorRGBA Fill = CustomFill ? color_cast<ColorRGBA>(ColorHSLA(FillHsla)) : Accent;
	if(!CustomFill && !Exit)
		Fill = ColorRGBA(Accent.r * 0.28f, Accent.g * 0.28f, Accent.b * 0.28f, Accent.a);
	ColorRGBA Border = CustomOutline ? color_cast<ColorRGBA>(ColorHSLA(OutlineHsla)) : Accent;
	return {Fill.WithAlpha(Accent.a), Border.WithAlpha(Accent.a * (CustomOutline ? OutlineOpacity : 0.95f))};
}

template<typename T>
constexpr std::array<T, 4> QmEntityFreeformOrder(const std::array<T, 4> &aPerimeter)
{
	return {aPerimeter[0], aPerimeter[1], aPerimeter[3], aPerimeter[2]};
}

// 纯色三角扇的周界按绘制顺序传入，闭合时末点重复首点。自由四边形按
// 0,1,3 和 0,3,2 拆分；只有明确按三角形提交时，才把两段放进同一项。
template<typename F>
void QmForEachEntityFanItem(vec2 Center, std::span<const vec2> Arc, bool PairTriangles, F &&Emit)
{
	for(size_t First = 0; First + 1 < Arc.size();)
	{
		const size_t End = First + (PairTriangles && First + 2 < Arc.size() ? 2 : 1);
		Emit(Center, Arc[First], Arc[End], Arc[First + 1]);
		First = End;
	}
}

struct SQmEntityMotion
{
	float m_Brightness = 1.0f;
	float m_ScrollX = 0.0f;
	float m_ScrollY = 0.0f;
	float m_Sweep = 0.0f;
};

enum
{
	QM_ENTITY_EFFECT_OFF,
	QM_ENTITY_EFFECT_GLOW,
	QM_ENTITY_EFFECT_PULSE,
};

enum
{
	QM_ENTITY_EFFECT_TARGET_WALL_SOLID,
	QM_ENTITY_EFFECT_TARGET_WALL_NOHOOK,
	QM_ENTITY_EFFECT_TARGET_DEATH,
	QM_ENTITY_EFFECT_TARGET_FREEZE,
	QM_ENTITY_EFFECT_TARGET_DEEP_FREEZE,
	QM_ENTITY_EFFECT_TARGET_UNFREEZE,
	QM_ENTITY_EFFECT_TARGET_DEEP_UNFREEZE,
	QM_ENTITY_EFFECT_TARGET_START,
	QM_ENTITY_EFFECT_TARGET_FINISH,
	QM_ENTITY_EFFECT_TARGET_TELE_IN,
	QM_ENTITY_EFFECT_TARGET_TELE_OUT,
	QM_ENTITY_EFFECT_TARGET_COUNT,
};

inline int QmEntityEffectTargetForType(int Type)
{
	switch(Type)
	{
	case QM_ENTITY_GRID_WALL_SOLID: return QM_ENTITY_EFFECT_TARGET_WALL_SOLID;
	case QM_ENTITY_GRID_WALL_NOHOOK: return QM_ENTITY_EFFECT_TARGET_WALL_NOHOOK;
	case CQmEntityOverlayBuildPlan::DEATH + 1: return QM_ENTITY_EFFECT_TARGET_DEATH;
	case CQmEntityOverlayBuildPlan::FREEZE + 1: return QM_ENTITY_EFFECT_TARGET_FREEZE;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE + 1: return QM_ENTITY_EFFECT_TARGET_DEEP_FREEZE;
	case CQmEntityOverlayBuildPlan::UNFREEZE + 1: return QM_ENTITY_EFFECT_TARGET_UNFREEZE;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE + 1: return QM_ENTITY_EFFECT_TARGET_DEEP_UNFREEZE;
	case CQmEntityOverlayBuildPlan::START_LINE + 1: return QM_ENTITY_EFFECT_TARGET_START;
	case CQmEntityOverlayBuildPlan::FINISH + 1: return QM_ENTITY_EFFECT_TARGET_FINISH;
	case QM_ENTITY_SURFACE_TELE_ENTRANCE: return QM_ENTITY_EFFECT_TARGET_TELE_IN;
	case TILE_TELEOUT: return QM_ENTITY_EFFECT_TARGET_TELE_OUT;
	default: return -1;
	}
}

inline int QmEntityEffectForType(int Type, const std::array<int, QM_ENTITY_EFFECT_TARGET_COUNT> &aEffects)
{
	const int Target = QmEntityEffectTargetForType(Type);
	return Target < 0 ? static_cast<int>(QM_ENTITY_EFFECT_OFF) :
			    std::clamp(aEffects[Target], static_cast<int>(QM_ENTITY_EFFECT_OFF), static_cast<int>(QM_ENTITY_EFFECT_PULSE));
}

inline float QmEntityPulseBrightness(float TimeSeconds)
{
	if(!std::isfinite(TimeSeconds))
		return 1.0f;
	constexpr float TwoPi = 6.28318530717958647692f;
	return 0.68f + 0.32f * std::sin(TwoPi * TimeSeconds / 3.2f);
}

struct SQmEntityMaterial
{
	bool m_Textured = false;
	float m_Period = 256.0f;
	vec2 m_Phase{};
	vec2 m_Scale{1.0f, 1.0f};
	float m_Rotation = 0.0f;
};

// 七段数字位：a=1,b=2,c=4,d=8,e=16,f=32,g=64。
inline unsigned QmEntitySevenSegmentMask(int Digit)
{
	static constexpr unsigned s_aMasks[10] = {
		0x3Fu, // 0: a b c d e f
		0x06u, // 1: b c
		0x5Bu, // 2: a b d e g
		0x4Fu, // 3: a b c d g
		0x66u, // 4: b c f g
		0x6Du, // 5: a c d f g
		0x7Du, // 6: a c d e f g
		0x07u, // 7: a b c
		0x7Fu, // 8: a b c d e f g
		0x6Fu, // 9: a b c d f g
	};
	return Digit >= 0 && Digit <= 9 ? s_aMasks[Digit] : 0u;
}

// 顶点颜色的低 16 位打包：低 4 位圆角，接着 3 位类别，第 7/8 位方向与翻转，
// 高 7 位在实体类里是亮度百分比，在数字类里是颜色变体。SVertex 没有额外属性，
// 因此用 R/G 两个字节承载，B/A 保持 255。
inline unsigned QmEntityPackCellBits(unsigned RoundedCorners, int Category, bool Horizontal = false, bool Reverse = false, unsigned Variant = 100)
{
	unsigned Packed = RoundedCorners & 0xFu;
	Packed |= ((unsigned)Category & 0x7u) << 4;
	if(Horizontal)
		Packed |= 1u << 7;
	if(Reverse)
		Packed |= 1u << 8;
	Packed |= (Variant & 0x7Fu) << 9;
	return Packed;
}

inline unsigned QmEntityBatchBoundaryMask(unsigned Neighbors)
{
	return (QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_TOP | QM_ENTITY_NEIGHBOR_BOTTOM) & ~Neighbors;
}

inline int QmEntityArcSegments(float RadiusPixels)
{
	if(std::isnan(RadiusPixels) || RadiusPixels <= 0.0f)
		return 1;
	if(!std::isfinite(RadiusPixels))
		return 16;
	constexpr double MaxSagittaPixels = 0.12;
	const double HalfStep = std::acos(std::clamp(1.0 - MaxSagittaPixels / RadiusPixels, -1.0, 1.0));
	const double RequiredSegments = std::ceil((3.14159265358979323846 * 0.25) / HalfStep);
	if(!std::isfinite(RequiredSegments) || RequiredSegments >= 16.0)
		return 16;
	// 圆弧顶点来自每象限 16 段的查表，细分数必须能整除 16。
	for(const int Segments : {1, 2, 4, 8, 16})
	{
		if(Segments >= RequiredSegments)
			return Segments;
	}
	return 16;
}

// 纹理坐标不再逐顶点取模：四边形跨周期边界时，取模会让相邻顶点跳到 0 附近，
// 插值后整格被拉成一整张纹理。材质本身可平铺，交给采样器的 REPEAT 处理即可。
inline vec2 QmEntityMaterialUV(vec2 Position, const SQmEntityMaterial &Material)
{
	vec2 P(Position.x / Material.m_Period, Position.y / Material.m_Period);
	if(Material.m_Rotation != 0.0f)
	{
		const float Cos = std::cos(Material.m_Rotation);
		const float Sin = std::sin(Material.m_Rotation);
		P = vec2(P.x * Cos - P.y * Sin, P.x * Sin + P.y * Cos);
	}
	P.x *= Material.m_Scale.x;
	P.y *= Material.m_Scale.y;
	return P + Material.m_Phase;
}

inline SQmEntityMaterial QmEntityMaterialForCategory(bool Textured, CQmEntityOverlayBuildPlan::ECategory Category, const SQmEntityMotion &Motion)
{
	constexpr float Pi = 3.14159265358979323846f;
	SQmEntityMaterial Material;
	Material.m_Textured = Textured;
	Material.m_Phase = vec2((int)Category * 0.173f + Motion.m_ScrollX, (int)Category * 0.117f + Motion.m_ScrollY);
	Material.m_Phase.x -= std::floor(Material.m_Phase.x);
	Material.m_Phase.y -= std::floor(Material.m_Phase.y);
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		// 横向波纹：纵向采样更快，和冻结的无方向颗粒拉开。
		Material.m_Scale = vec2(0.45f, 2.4f);
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Material.m_Scale = vec2(1.7f, 1.7f);
		Material.m_Rotation = Pi * 0.25f;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Material.m_Scale = vec2(0.55f, 3.0f);
		Material.m_Rotation = Pi * 0.25f;
		break;
	case CQmEntityOverlayBuildPlan::DEATH:
		Material.m_Scale = vec2(1.2f, 1.2f);
		Material.m_Rotation = Pi * 0.25f;
		break;
	default:
		break;
	}
	return Material;
}

inline float QmEntityMotionScale(int MotionLevel)
{
	switch(std::clamp(MotionLevel, 0, 2))
	{
	case 0: return 0.0f;
	case 2: return 1.6f;
	default: return 1.0f;
	}
}

inline unsigned QmEntityRoundedCornerMask(unsigned CardinalMask)
{
	unsigned Corners = 0;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_TOP)) == 0)
		Corners |= QM_ENTITY_CORNER_TOP_LEFT;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_TOP)) == 0)
		Corners |= QM_ENTITY_CORNER_TOP_RIGHT;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_BOTTOM)) == 0)
		Corners |= QM_ENTITY_CORNER_BOTTOM_RIGHT;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_BOTTOM)) == 0)
		Corners |= QM_ENTITY_CORNER_BOTTOM_LEFT;
	return Corners;
}

template<typename F>
unsigned QmEntityCardinalNeighbors(int X, int Y, F &&Occupied)
{
	return (Occupied(X - 1, Y) ? QM_ENTITY_NEIGHBOR_LEFT : 0) |
	       (Occupied(X + 1, Y) ? QM_ENTITY_NEIGHBOR_RIGHT : 0) |
	       (Occupied(X, Y - 1) ? QM_ENTITY_NEIGHBOR_TOP : 0) |
	       (Occupied(X, Y + 1) ? QM_ENTITY_NEIGHBOR_BOTTOM : 0);
}

// 2x2 四格中恰好一格为空时，格点处是区域的凹角；返回空格所在象限。
// 少于或多于一个空格都不是单侧补料能处理的拓扑。
template<typename F>
unsigned QmEntityConcaveEmptyQuadrant(int CornerX, int CornerY, F &&GetBlock)
{
	const bool NW = GetBlock(CornerX - 1, CornerY - 1) != 0;
	const bool NE = GetBlock(CornerX, CornerY - 1) != 0;
	const bool SW = GetBlock(CornerX - 1, CornerY) != 0;
	const bool SE = GetBlock(CornerX, CornerY) != 0;
	if((int)NW + (int)NE + (int)SW + (int)SE != 3)
		return 0;
	if(!NW)
		return QM_ENTITY_CORNER_TOP_LEFT;
	if(!NE)
		return QM_ENTITY_CORNER_TOP_RIGHT;
	if(!SE)
		return QM_ENTITY_CORNER_BOTTOM_RIGHT;
	return QM_ENTITY_CORNER_BOTTOM_LEFT;
}

class SQmEntityCellTopology
{
	unsigned m_Packed = 0;

public:
	SQmEntityCellTopology(unsigned Packed = 0) :
		m_Packed(Packed)
	{
	}

	unsigned Packed() const { return m_Packed; }
	unsigned Neighbors() const { return m_Packed & 15u; }
	unsigned ConcaveCorners() const { return (m_Packed >> 4) & 15u; }
	unsigned OwnedFillets() const { return (m_Packed >> 8) & 15u; }
	unsigned MaterialSeams() const { return m_Packed >> 12; }
	int SeamMaterial(int Corner) const { return (MaterialSeams() >> (4 * Corner)) & 15u; }
	bool IsFillet(int Corner) const { return (OwnedFillets() & (1u << Corner)) != 0; }
	void RemoveOwnedFilletsAndMaterialSeams() { m_Packed &= 0xffu; }
	unsigned CellSeams() const
	{
		unsigned Seams = MaterialSeams();
		for(unsigned Fillets = OwnedFillets(); Fillets != 0; Fillets &= Fillets - 1)
			Seams &= ~(15u << (4 * std::countr_zero(Fillets)));
		return Seams;
	}
};

template<typename F>
SQmEntityCellTopology QmBuildEntityCellTopology(int X, int Y, F &&GetBlock)
{
	const unsigned Neighbors = QmEntityCardinalNeighbors(X, Y, GetBlock);
	if(Neighbors == 0)
		return {0};

	constexpr int s_aCornerX[] = {0, 1, 1, 0};
	constexpr int s_aCornerY[] = {0, 0, 1, 1};
	unsigned Concave = 0;
	unsigned Fillets = 0;
	for(unsigned Corner = 0; Corner < 4; ++Corner)
	{
		const unsigned Quadrant = QmEntityConcaveEmptyQuadrant(X + s_aCornerX[Corner], Y + s_aCornerY[Corner], GetBlock);
		if(Quadrant != 0)
			Concave |= 1u << Corner;
		if(Quadrant == (1u << Corner))
			Fillets |= 1u << Corner;
	}
	return SQmEntityCellTopology(Neighbors | (Concave << 4) | (Fillets << 8));
}

template<typename F>
void QmAccumulateEntitySurfaceTopologyRow(int Width, int Height, int Y, std::span<unsigned> Topology, const F &GetMaterial, bool ExtendMapBoundary)
{
	auto SampleMaterial = [&](int X, int SampleY) {
		if(X >= 0 && X < Width && SampleY >= 0 && SampleY < Height)
			return static_cast<int>(GetMaterial(X, SampleY));
		if(!ExtendMapBoundary)
			return 0;
		return static_cast<int>(GetMaterial(std::clamp(X, 0, Width - 1), std::clamp(SampleY, 0, Height - 1)));
	};
	int TopLeft = SampleMaterial(-1, Y - 1);
	int BottomLeft = SampleMaterial(-1, Y);
	for(int X = 0; X <= Width; ++X)
	{
		const int TopRight = SampleMaterial(X, Y - 1);
		const int BottomRight = SampleMaterial(X, Y);
		const int aMaterials[] = {TopLeft, TopRight, BottomRight, BottomLeft};
		TopLeft = TopRight;
		BottomLeft = BottomRight;
		const SQmEntitySurfaceVertex Vertex = QmResolveEntitySurfaceVertex({aMaterials[0], aMaterials[1], aMaterials[2], aMaterials[3]});

		const int aCellX[] = {X - 1, X, X, X - 1};
		const int aCellY[] = {Y - 1, Y - 1, Y, Y};
		for(int Quadrant = 0; Quadrant < 4; ++Quadrant)
		{
			if(aMaterials[Quadrant] == 0)
				continue;
			if(aCellX[Quadrant] < 0 || aCellX[Quadrant] >= Width || aCellY[Quadrant] < 0 || aCellY[Quadrant] >= Height)
				continue;
			const int Corner = (Quadrant + 2) % 4;
			unsigned &Bits = Topology[static_cast<size_t>(aCellY[Quadrant]) * Width + aCellX[Quadrant]];
			Bits |= Vertex.m_aNeighborEdges[Quadrant];
			Bits |= Vertex.m_aConcaveCorners[Quadrant] << 4;
			Bits |= Vertex.m_aOwnedFillets[Quadrant] << 8;
			Bits |= static_cast<unsigned>(Vertex.m_aaSeamMaterials[Quadrant][Corner]) << (12 + 4 * Corner);
		}
	}
}

template<typename F>
void QmBuildEntitySurfaceTopology(int Width, int Height, std::span<unsigned> Topology, F &&GetMaterial, bool ExtendMapBoundary = false)
{
	if(Width <= 0 || Height <= 0 || Topology.size() / static_cast<size_t>(Width) != static_cast<size_t>(Height) ||
		Topology.size() % static_cast<size_t>(Width) != 0)
		return;
	std::fill(Topology.begin(), Topology.end(), 0u);
	for(int Y = 0; Y <= Height; ++Y)
		QmAccumulateEntitySurfaceTopologyRow(Width, Height, Y, Topology, GetMaterial, ExtendMapBoundary);
}

struct SQmEntityMapEdgeExtension
{
	int m_X;
	int m_Y;
	int m_Width;
	int m_Height;
	int m_Material;
};

template<typename FMaterial, typename FVisit>
void QmForEachEntityMapEdgeExtension(int Width, int Height, int ViewX0, int ViewY0, int ViewX1, int ViewY1, FMaterial &&GetMaterial, FVisit &&Visit)
{
	if(Width <= 0 || Height <= 0 || ViewX0 >= ViewX1 || ViewY0 >= ViewY1 ||
		(ViewX0 >= 0 && ViewY0 >= 0 && ViewX1 <= Width && ViewY1 <= Height))
		return;

	auto Sample = [&](int X, int Y) {
		return static_cast<int>(GetMaterial(std::clamp(X, 0, Width - 1), std::clamp(Y, 0, Height - 1)));
	};
	auto EmitHorizontalRun = [&](int StartX, int EndX, int Y, int RunHeight, int FixedMaterial, bool Fixed) {
		if(StartX >= EndX)
			return;
		if(Fixed)
		{
			if(FixedMaterial != 0)
				Visit(SQmEntityMapEdgeExtension{StartX, Y, EndX - StartX, RunHeight, FixedMaterial});
			return;
		}
		int RunStart = StartX;
		int RunMaterial = Sample(RunStart, Y < 0 ? 0 : Height - 1);
		for(int X = StartX + 1; X < EndX; ++X)
		{
			const int Material = Sample(X, Y < 0 ? 0 : Height - 1);
			if(Material == RunMaterial)
				continue;
			if(RunMaterial != 0)
				Visit(SQmEntityMapEdgeExtension{RunStart, Y, X - RunStart, RunHeight, RunMaterial});
			RunStart = X;
			RunMaterial = Material;
		}
		if(RunMaterial != 0)
			Visit(SQmEntityMapEdgeExtension{RunStart, Y, EndX - RunStart, RunHeight, RunMaterial});
	};
	auto EmitHorizontal = [&](int Y, int RunHeight) {
		const int MaterialY = Y < 0 ? 0 : Height - 1;
		const int LeftEnd = std::min(ViewX1, 0);
		if(ViewX0 < LeftEnd)
			EmitHorizontalRun(ViewX0, LeftEnd, Y, RunHeight, Sample(0, MaterialY), true);
		EmitHorizontalRun(std::max(ViewX0, 0), std::min(ViewX1, Width), Y, RunHeight, 0, false);
		const int RightStart = std::max(ViewX0, Width);
		if(RightStart < ViewX1)
			EmitHorizontalRun(RightStart, ViewX1, Y, RunHeight, Sample(Width - 1, MaterialY), true);
	};
	if(ViewY0 < 0)
		EmitHorizontal(ViewY0, std::min(ViewY1, 0) - ViewY0);
	if(ViewY1 > Height)
	{
		const int StartY = std::max(ViewY0, Height);
		EmitHorizontal(StartY, ViewY1 - StartY);
	}

	auto EmitVertical = [&](int X, int RunWidth) {
		const int StartY = std::max(ViewY0, 0);
		const int EndY = std::min(ViewY1, Height);
		if(StartY >= EndY)
			return;
		int RunStart = StartY;
		int RunMaterial = Sample(X, RunStart);
		for(int Y = StartY + 1; Y < EndY; ++Y)
		{
			const int Material = Sample(X, Y);
			if(Material == RunMaterial)
				continue;
			if(RunMaterial != 0)
				Visit(SQmEntityMapEdgeExtension{X, RunStart, RunWidth, Y - RunStart, RunMaterial});
			RunStart = Y;
			RunMaterial = Material;
		}
		if(RunMaterial != 0)
			Visit(SQmEntityMapEdgeExtension{X, RunStart, RunWidth, EndY - RunStart, RunMaterial});
	};
	if(ViewX0 < 0)
		EmitVertical(ViewX0, std::min(ViewX1, 0) - ViewX0);
	if(ViewX1 > Width)
	{
		const int StartX = std::max(ViewX0, Width);
		EmitVertical(StartX, ViewX1 - StartX);
	}
}

constexpr int QM_ENTITY_TOPOLOGY_SHIFT = 13;

inline SQmEntityCellTopology QmCachedEntityCellTopology(int Cell)
{
	return {static_cast<unsigned>(Cell) >> QM_ENTITY_TOPOLOGY_SHIFT};
}

inline constexpr int QM_ENTITY_INTERIOR_NEIGHBORS = QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_TOP | QM_ENTITY_NEIGHBOR_BOTTOM;

inline bool QmEntityCanJoinHorizontalRun(unsigned Neighbors)
{
	constexpr unsigned Horizontal = QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_RIGHT;
	return (Neighbors & Horizontal) == Horizontal;
}

class CQmEntityCellBlocks
{
	// 按行记录非空的 32 格区段。连续填充与边缘共用索引，枚举次序仍是从上到下、从左到右。
	struct SBlock
	{
		int m_X;
		int m_Y;
		uint32_t m_Cells;
	};
	std::vector<SBlock> m_vBlocks;
	bool m_Valid = false;

protected:
	// 构建时每个坐标只写入一次，按行、列升序追加。
	size_t AddCell(int X, int Y)
	{
		const int BlockX = X & ~31;
		if(m_vBlocks.empty() || m_vBlocks.back().m_Y != Y || m_vBlocks.back().m_X != BlockX)
			m_vBlocks.push_back({BlockX, Y, 0});
		m_vBlocks.back().m_Cells |= uint32_t{1} << (X & 31);
		return m_vBlocks.size() - 1;
	}

	template<typename F>
	void ForEachCell(int StartX, int StartY, int EndX, int EndY, F &&Visit) const
	{
		if(StartX >= EndX || StartY >= EndY)
			return;
		if(!m_Valid)
		{
			for(int Y = StartY; Y < EndY; ++Y)
				for(int X = StartX; X < EndX; ++X)
					Visit(X, Y, SIZE_MAX, 0);
			return;
		}
		const int Left = StartX & ~31;
		const int Right = (EndX - 1) & ~31;
		const uint32_t LeftMask = ~uint32_t{0} << (StartX & 31);
		const uint32_t RightMask = ~uint32_t{0} >> (31 - ((EndX - 1) & 31));
		const auto Seek = [&](auto Begin, int Row) {
			return std::lower_bound(Begin, m_vBlocks.end(), Row, [Left](const SBlock &Block, int Y) {
				return Block.m_Y < Y || (Block.m_Y == Y && Block.m_X < Left);
			});
		};
		auto Block = Seek(m_vBlocks.begin(), StartY);
		while(Block != m_vBlocks.end() && Block->m_Y < EndY)
		{
			if(Block->m_X < Left || Block->m_X > Right)
			{
				Block = Seek(Block + 1, Block->m_Y + (Block->m_X > Right));
				continue;
			}
			uint32_t Cells = Block->m_Cells;
			int Offset = 0;
			if(Block->m_X == Left)
			{
				// 切掉左端的格子后，仍按整段的原始顺序访问对应的紧凑数据。
				Offset = std::popcount(Cells & ~LeftMask);
				Cells &= LeftMask;
			}
			if(Block->m_X == Right)
				Cells &= RightMask;
			const size_t BlockIndex = Block - m_vBlocks.begin();
			for(; Cells; Cells &= Cells - 1)
				Visit(Block->m_X + std::countr_zero(Cells), Block->m_Y, BlockIndex, Offset++);
			++Block;
		}
	}

public:
	void Clear()
	{
		m_vBlocks.clear();
		m_Valid = false;
	}

	void Finish() { m_Valid = true; }
};

class CQmEntityCellSet : public CQmEntityCellBlocks
{
public:
	void Add(int X, int Y) { AddCell(X, Y); }

	template<typename F>
	void ForEach(int StartX, int StartY, int EndX, int EndY, F &&Visit) const
	{
		ForEachCell(StartX, StartY, EndX, EndY, [&](int X, int Y, size_t, int) { Visit(X, Y); });
	}
};

class CQmEntitySurfaceEdges
{
	// 描边需要全部边缘，GPU 填充后只需处理凹角与接缝。额外索引按实际非空块增长，
	// 极密地图或内存紧张时直接复用完整边缘，调用方仍检查每格拓扑。
	CQmEntityCellSet m_Edges;
	std::optional<CQmEntityCellSet> m_Patches{std::in_place};
	size_t m_PatchCount = 0;

public:
	void Clear()
	{
		m_Edges.Clear();
		if(m_Patches)
			m_Patches->Clear();
		else
			m_Patches.emplace();
		m_PatchCount = 0;
	}

	void Add(int X, int Y, SQmEntityCellTopology Topology)
	{
		const bool Patch = Topology.OwnedFillets() != 0 || Topology.MaterialSeams() != 0;
		if(Topology.Neighbors() != QM_ENTITY_INTERIOR_NEIGHBORS || Patch)
			m_Edges.Add(X, Y);
		if(!Patch || !m_Patches)
			return;
		constexpr size_t MaxPatchCells = 16 * 1024;
		if(++m_PatchCount > MaxPatchCells)
		{
			m_Patches.reset();
			return;
		}
		try
		{
			m_Patches->Add(X, Y);
		}
		catch(const std::bad_alloc &)
		{
			m_Patches.reset();
		}
	}

	void Finish()
	{
		m_Edges.Finish();
		if(m_Patches)
			m_Patches->Finish();
	}

	const CQmEntityCellSet &PatchCandidates() const { return m_Patches ? *m_Patches : m_Edges; }

	template<typename F>
	void ForEach(int StartX, int StartY, int EndX, int EndY, F &&Visit) const
	{
		m_Edges.ForEach(StartX, StartY, EndX, EndY, Visit);
	}
};

// 一个非空区段保留一个连续起点，拓扑只随实际传送点数量增长，不按地图面积分配。
class CQmEntityTeleCells : private CQmEntityCellBlocks
{
	std::vector<size_t> m_vStarts;
	std::vector<uint16_t> m_vTopology;

public:
	using CQmEntityCellBlocks::Finish;

	void Clear()
	{
		CQmEntityCellBlocks::Clear();
		m_vStarts.clear();
		m_vTopology.clear();
	}

	void Add(int X, int Y, SQmEntityCellTopology Topology)
	{
		const size_t Block = AddCell(X, Y);
		if(Block == m_vStarts.size())
			m_vStarts.push_back(m_vTopology.size());
		m_vTopology.push_back(static_cast<uint16_t>(Topology.Packed()));
	}

	template<typename F>
	void ForEach(int StartX, int StartY, int EndX, int EndY, F &&Visit) const
	{
		ForEachCell(StartX, StartY, EndX, EndY, [&](int X, int Y, size_t Block, int Offset) {
			std::optional<SQmEntityCellTopology> Topology;
			if(Block != SIZE_MAX)
				Topology.emplace(m_vTopology[m_vStarts[Block] + Offset]);
			Visit(X, Y, Topology);
		});
	}
};

inline int QmEntityInteriorRunEnd(const int *pRow, int Start, int End)
{
	const int Key = pRow[Start] & (15 | (15 << QM_ENTITY_TOPOLOGY_SHIFT));
	int Next = Start + 1;
	while(Next < End && (pRow[Next] & (15 | (15 << QM_ENTITY_TOPOLOGY_SHIFT))) == Key)
		++Next;
	return Next;
}

class CQmEntityWallRuns
{
	struct SRun
	{
		int m_Start;
		int m_End;
		int m_Category;
		unsigned m_Neighbors;
	};
	std::vector<SRun> m_vRuns;
	std::vector<size_t> m_vRows;

public:
	void Clear()
	{
		*this = {};
	}

	template<typename T, typename F>
	static bool ScanRow(std::span<T> Grid, std::span<const uint32_t> Surface, int StartX, int EndX, F &&Visit)
	{
		for(int X = StartX; X < EndX;)
		{
			const int Start = X++;
			const int Type = Grid[Start] & 15;
			if(!QmEntityGridIsWallType(Type))
				continue;
			const unsigned Neighbors = SQmEntityCellTopology{Surface[Start]}.Neighbors();
			if(QmEntityCanJoinHorizontalRun(Neighbors) && SQmEntityCellTopology{Surface[Start]}.CellSeams() == 0)
			{
				while(X < EndX && (Grid[X] & 15) == Type &&
					Surface[X] == Surface[Start])
					++X;
			}
			if(!Visit(Start, X, QmEntityWallCategory(Type), Neighbors))
				return false;
		}
		return true;
	}

	void Build(int Width, int Height, std::span<const int> Grid, std::span<const uint32_t> Surface)
	{
		BuildSliced(Width, Height, Grid, Surface).Finish();
	}

	template<typename T>
	CMapLoadTask BuildSliced(int Width, int Height, std::span<T> Grid, std::span<const uint32_t> Surface)
	{
		Clear();
		if(Width <= 0 || Height <= 0 || Grid.size() / Width != static_cast<size_t>(Height) ||
			Grid.size() % Width != 0 || Grid.size() != Surface.size())
			co_return;
		m_vRows.reserve(static_cast<size_t>(Height) + 1);
		CMapLoadSliceBudget SliceBudget;
		for(int Y = 0; Y < Height; ++Y)
		{
			if(SliceBudget.Expired())
				co_await std::suspend_always{};
			m_vRows.push_back(m_vRuns.size());
			const size_t Row = static_cast<size_t>(Y) * Width;
			if(!ScanRow(Grid.subspan(Row, Width), Surface.subspan(Row, Width), 0, Width,
				   [&](int Start, int End, int Category, unsigned Neighbors) {
					   constexpr size_t MaxRuns = (32 * 1024 * 1024) / sizeof(SRun);
					   if(m_vRuns.size() == MaxRuns)
						   return false;
					   m_vRuns.push_back({Start, End, Category, Neighbors});
					   return true;
				   }))
			{
				Clear();
				co_return;
			}
		}
		m_vRows.push_back(m_vRuns.size());
	}

	bool Valid() const { return !m_vRows.empty(); }

	template<typename F>
	void ForEach(int StartX, int StartY, int EndX, int EndY, F &&Visit) const
	{
		if(!Valid() || StartX >= EndX)
			return;
		StartY = std::max(StartY, 0);
		EndY = std::min(EndY, static_cast<int>(m_vRows.size() - 1));
		for(int Y = StartY; Y < EndY; ++Y)
		{
			const auto End = m_vRuns.begin() + m_vRows[Y + 1];
			auto Run = std::lower_bound(m_vRuns.begin() + m_vRows[Y], End, StartX,
				[](const SRun &Candidate, int Left) { return Candidate.m_End <= Left; });
			for(; Run != End && Run->m_Start < EndX; ++Run)
				Visit(std::max(StartX, Run->m_Start), Y, std::min(EndX, Run->m_End), Run->m_Category, Run->m_Neighbors);
		}
	}
};

inline SQmEntityMotion QmResolveEntityMotion(int Style, int MotionLevel, CQmEntityOverlayBuildPlan::ECategory Category, float TimeSeconds, float DistanceToLocalTiles)
{
	SQmEntityMotion Motion;
	if(!QmEntityRenderStyleUsesProceduralFill(Style) || MotionLevel == 0)
		return Motion;

	const float Amount = QmEntityMotionScale(MotionLevel);
	const float TwoPi = 2.0f * 3.14159265358979323846f;
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::FREEZE:
		Motion.m_Brightness = 1.0f + 0.10f * Amount * std::sin(TwoPi * TimeSeconds / 3.2f);
		Motion.m_ScrollX = TimeSeconds * 0.018f * Amount;
		Motion.m_ScrollY = TimeSeconds * 0.009f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Motion.m_Brightness = 1.0f + 0.08f * Amount * std::sin(TwoPi * TimeSeconds / 2.6f + 1.3f);
		// 晶格频率按普通冻结的 1.8 倍推进。
		Motion.m_ScrollX = TimeSeconds * 0.032f * Amount;
		Motion.m_ScrollY = TimeSeconds * 0.016f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		Motion.m_Brightness = 1.0f + 0.06f * Amount * std::sin(TwoPi * TimeSeconds / 4.0f + 0.7f);
		Motion.m_ScrollY = -TimeSeconds * 0.035f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Motion.m_Brightness = 1.0f + 0.05f * Amount * std::sin(TwoPi * TimeSeconds / 3.4f + 2.1f);
		Motion.m_ScrollY = -TimeSeconds * 0.045f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::DEATH:
	{
		const float Proximity = std::clamp(1.0f - DistanceToLocalTiles / 3.0f, 0.0f, 1.0f);
		const float Period = mix(3.0f, 2.4f, Proximity);
		Motion.m_Brightness = 1.0f + 0.18f * Amount * Proximity * std::sin(TwoPi * TimeSeconds / Period);
		Motion.m_ScrollX = TimeSeconds * 0.012f * Amount;
		Motion.m_ScrollY = TimeSeconds * 0.021f * Amount;
		break;
	}
	case CQmEntityOverlayBuildPlan::START_LINE:
		Motion.m_Sweep = std::fmod(TimeSeconds / 0.8f, 1.0f);
		break;
	case CQmEntityOverlayBuildPlan::FINISH:
		Motion.m_Sweep = std::fmod(TimeSeconds / 2.2f, 1.0f);
		break;
	default:
		break;
	}
	return Motion;
}

#endif
