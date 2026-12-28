#ifndef GAME_MAP_QM_MOVING_TILES_H
#define GAME_MAP_QM_MOVING_TILES_H

#include <base/color.h>
#include <base/math.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// Axiom 移动方块 / 冻结区图层的共享识别规则；服务端 layers.cpp 与碰撞模块均按
// 不区分大小写匹配，客户端渲染不能再使用大小写敏感的精确比较。
enum class EQmMovingTileType
{
	NONE = -1,
	FREEZE,
	UNFREEZE,
	DEEP_FREEZE,
	DEEP_UNFREEZE,
	LIVE_FREEZE,
	LIVE_UNFREEZE,
	DEATH,
	FINISH,
	STOPA,
	CFRM,
	HOOKABLE,
	UNHOOKABLE,
	TUNE,
	REJUMP,
	NUM
};

inline bool QmMovingTileLayerName(const int *pInts, size_t NumInts, char *pStr, size_t StrSize)
{
	if(pInts == nullptr || NumInts == 0 || pStr == nullptr || StrSize < NumInts * sizeof(int))
		return false;

	size_t StrIndex = 0;
	for(size_t IntIndex = 0; IntIndex < NumInts; IntIndex++)
	{
		const int CurrentInt = pInts[IntIndex];
		pStr[StrIndex++] = ((CurrentInt >> 24) & 0xff) - 128;
		pStr[StrIndex++] = ((CurrentInt >> 16) & 0xff) - 128;
		pStr[StrIndex++] = ((CurrentInt >> 8) & 0xff) - 128;
		pStr[StrIndex++] = (CurrentInt & 0xff) - 128;
	}
	pStr[StrIndex - 1] = '\0';

	if(str_utf8_check(pStr))
		return true;
	pStr[0] = '\0';
	return false;
}

inline EQmMovingTileType QmMovingTileTypeFromLayerName(const char *pLayerName)
{
	if(pLayerName == nullptr || pLayerName[0] == '\0')
		return EQmMovingTileType::NONE;

	static constexpr struct
	{
		const char *m_pName;
		EQmMovingTileType m_Type;
	} s_aRules[] = {
		{"QFr", EQmMovingTileType::FREEZE},
		{"QUnFr", EQmMovingTileType::UNFREEZE},
		{"QDeep", EQmMovingTileType::DEEP_FREEZE},
		{"QUnDeep", EQmMovingTileType::DEEP_UNFREEZE},
		{"QLiveFr", EQmMovingTileType::LIVE_FREEZE},
		{"QUnLiveFr", EQmMovingTileType::LIVE_UNFREEZE},
		{"QDeath", EQmMovingTileType::DEATH},
		{"QKill", EQmMovingTileType::DEATH},
		{"QFinish", EQmMovingTileType::FINISH},
		{"QStopa", EQmMovingTileType::STOPA},
		{"QCfrm", EQmMovingTileType::CFRM},
		{"QHook", EQmMovingTileType::HOOKABLE},
		{"QUnHook", EQmMovingTileType::UNHOOKABLE},
		{"QTune", EQmMovingTileType::TUNE},
		{"QReJump", EQmMovingTileType::REJUMP},
	};

	for(const auto &Rule : s_aRules)
	{
		if(str_comp_nocase(Rule.m_pName, pLayerName) == 0)
			return Rule.m_Type;
	}
	return EQmMovingTileType::NONE;
}

inline bool QmIsMovingWaterImageName(const char *pImageName)
{
	if(pImageName == nullptr || pImageName[0] == '\0')
		return false;

	return str_find_nocase(pImageName, "blackwater") != nullptr ||
	       str_find_nocase(pImageName, "darkwater") != nullptr ||
	       str_find_nocase(pImageName, "black_water") != nullptr ||
	       str_find_nocase(pImageName, "dark_water") != nullptr ||
	       str_find_nocase(pImageName, "water") != nullptr;
}

inline bool QmMovingTileIsForeground(EQmMovingTileType Type)
{
	return Type == EQmMovingTileType::HOOKABLE || Type == EQmMovingTileType::UNHOOKABLE;
}

// 未带图片的 Q 图层在纯实体模式下按对应实体砖贴图绘制；返回 -1 表示无对应贴图。
inline int QmMovingTileEntityTile(EQmMovingTileType Type)
{
	switch(Type)
	{
	case EQmMovingTileType::FREEZE: return TILE_FREEZE;
	case EQmMovingTileType::UNFREEZE: return TILE_UNFREEZE;
	case EQmMovingTileType::DEEP_FREEZE: return TILE_DFREEZE;
	case EQmMovingTileType::DEEP_UNFREEZE: return TILE_DUNFREEZE;
	case EQmMovingTileType::LIVE_FREEZE: return TILE_LFREEZE;
	case EQmMovingTileType::LIVE_UNFREEZE: return TILE_LUNFREEZE;
	case EQmMovingTileType::DEATH: return TILE_DEATH;
	case EQmMovingTileType::FINISH: return TILE_FINISH;
	case EQmMovingTileType::STOPA: return TILE_NOHOOK;
	case EQmMovingTileType::CFRM: return TILE_TELECHECKINEVIL;
	case EQmMovingTileType::HOOKABLE: return TILE_SOLID;
	case EQmMovingTileType::UNHOOKABLE: return TILE_NOHOOK;
	case EQmMovingTileType::TUNE: return TILE_TUNE;
	case EQmMovingTileType::REJUMP: return TILE_REFILL_JUMPS;
	default: return -1;
	}
}

inline int QmMovingTileEntityOverlayAlpha(EQmMovingTileType Type)
{
	// 实体层叠加强度；与 CRenderLayerEntityBase::RenderSpecialEntityTileLayers 的分类滑杆一致。
	switch(Type)
	{
	case EQmMovingTileType::FREEZE:
	case EQmMovingTileType::LIVE_FREEZE:
		return g_Config.m_QmEntityOverlayFreezeAlpha;
	case EQmMovingTileType::UNFREEZE:
	case EQmMovingTileType::LIVE_UNFREEZE:
		return g_Config.m_QmEntityOverlayUnfreezeAlpha;
	case EQmMovingTileType::DEEP_FREEZE:
		return g_Config.m_QmEntityOverlayDeepFreezeAlpha;
	case EQmMovingTileType::DEEP_UNFREEZE:
		return g_Config.m_QmEntityOverlayDeepUnfreezeAlpha;
	case EQmMovingTileType::DEATH:
		return g_Config.m_QmEntityOverlayDeathAlpha;
	default:
		return 100;
	}
}

inline float QmMovingTileEntityAlpha(EQmMovingTileType Type, int OverlayPercent)
{
	return QmComposeEntityOverlayAlpha(OverlayPercent, QmMovingTileEntityOverlayAlpha(Type));
}

struct SQmMovingTileOutlineStyle
{
	bool m_Enabled = false;
	float m_Width = 0.0f;
	ColorRGBA m_Color{};
};

inline SQmMovingTileOutlineStyle QmMovingTileOutlineStyle(EQmMovingTileType Type, float AlphaScale)
{
	if(!g_Config.m_QmOutline || AlphaScale <= 0.0f)
		return {};

	int Enabled = 0;
	int Width = 0;
	unsigned ColorValue = 0;
	bool Wall = false;
	switch(Type)
	{
	case EQmMovingTileType::FREEZE:
	case EQmMovingTileType::LIVE_FREEZE:
		Enabled = g_Config.m_QmOutlineFreeze;
		Width = g_Config.m_QmOutlineWidthFreeze;
		ColorValue = g_Config.m_QmOutlineColorFreeze;
		break;
	case EQmMovingTileType::UNFREEZE:
	case EQmMovingTileType::LIVE_UNFREEZE:
		Enabled = g_Config.m_QmOutlineUnfreeze;
		Width = g_Config.m_QmOutlineWidthUnfreeze;
		ColorValue = g_Config.m_QmOutlineColorUnfreeze;
		break;
	case EQmMovingTileType::DEEP_FREEZE:
		Enabled = g_Config.m_QmOutlineDeepFreeze;
		Width = g_Config.m_QmOutlineWidthDeepFreeze;
		ColorValue = g_Config.m_QmOutlineColorDeepFreeze;
		break;
	case EQmMovingTileType::DEEP_UNFREEZE:
		Enabled = g_Config.m_QmOutlineDeepUnfreeze;
		Width = g_Config.m_QmOutlineWidthDeepUnfreeze;
		ColorValue = g_Config.m_QmOutlineColorDeepUnfreeze;
		break;
	case EQmMovingTileType::DEATH:
		Enabled = g_Config.m_QmOutlineKill;
		Width = g_Config.m_QmOutlineWidthKill;
		ColorValue = g_Config.m_QmOutlineColorKill;
		break;
	case EQmMovingTileType::HOOKABLE:
		Enabled = g_Config.m_QmOutlineSolid;
		Width = g_Config.m_QmOutlineWidthSolid;
		ColorValue = g_Config.m_QmOutlineColorSolid;
		Wall = true;
		break;
	case EQmMovingTileType::UNHOOKABLE:
		Enabled = g_Config.m_QmOutlineNoHook;
		Width = g_Config.m_QmOutlineWidthNoHook;
		ColorValue = g_Config.m_QmOutlineColorNoHook;
		Wall = true;
		break;
	default:
		return {};
	}

	if(!Enabled || Width <= 0)
		return {};
	ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(ColorValue));
	Color.a *= std::clamp(g_Config.m_QmOutlineAlpha, 0, 100) / 100.0f * AlphaScale;
	if(Wall)
		Color.a *= std::clamp(g_Config.m_QmOutlineSolidAlpha, 0, 100) / 100.0f;
	if(Color.a <= 0.0f)
		return {};
	return {true, static_cast<float>(Width), Color};
}

inline void QmRotateMovingTilePoint(const vec2 &Center, vec2 &Point, float Rotation)
{
	const vec2 RelativePos = Point - Center;
	Point.x = RelativePos.x * std::cos(Rotation) - RelativePos.y * std::sin(Rotation) + Center.x;
	Point.y = RelativePos.x * std::sin(Rotation) + RelativePos.y * std::cos(Rotation) + Center.y;
}

// 统一计算移动四边形：源点 0..3、旋转中心 4、基础角度与 envelope 位置/角度/偏移。
inline void QmBuildMovingTileQuad(const vec2 aSource[5], float BaseAngle, const ColorRGBA &PositionEval, vec2 aPoints[4])
{
	for(int PointIndex = 0; PointIndex < 4; ++PointIndex)
		aPoints[PointIndex] = aSource[PointIndex];
	const float Rotation = PositionEval.b / 180.0f * pi + BaseAngle;
	if(Rotation != 0.0f)
	{
		for(int PointIndex = 0; PointIndex < 4; ++PointIndex)
			QmRotateMovingTilePoint(aSource[4], aPoints[PointIndex], Rotation);
	}
	const vec2 Offset(PositionEval.r, PositionEval.g);
	for(int PointIndex = 0; PointIndex < 4; ++PointIndex)
		aPoints[PointIndex] += Offset;
}

// 在已绑定纹理且 QuadsBegin 状态下提交一个普通地图四边形（顶点色 × 叠加色）。
inline void QmDrawMovingTileQuad(IGraphics *pGraphics, const CQuad *pQuad, const vec2 aPoints[4], const ColorRGBA &Color)
{
	if(pGraphics == nullptr || pQuad == nullptr)
		return;
	pGraphics->QuadsSetSubsetFree(
		fx2f(pQuad->m_aTexcoords[0].x), fx2f(pQuad->m_aTexcoords[0].y),
		fx2f(pQuad->m_aTexcoords[1].x), fx2f(pQuad->m_aTexcoords[1].y),
		fx2f(pQuad->m_aTexcoords[2].x), fx2f(pQuad->m_aTexcoords[2].y),
		fx2f(pQuad->m_aTexcoords[3].x), fx2f(pQuad->m_aTexcoords[3].y));
	constexpr float ColorConv = 1.0f / 255.0f;
	const IGraphics::CColorVertex aColors[4] = {
		IGraphics::CColorVertex(0, ColorRGBA(pQuad->m_aColors[0].r, pQuad->m_aColors[0].g, pQuad->m_aColors[0].b, pQuad->m_aColors[0].a).Multiply(Color).Multiply(ColorConv)),
		IGraphics::CColorVertex(1, ColorRGBA(pQuad->m_aColors[1].r, pQuad->m_aColors[1].g, pQuad->m_aColors[1].b, pQuad->m_aColors[1].a).Multiply(Color).Multiply(ColorConv)),
		IGraphics::CColorVertex(2, ColorRGBA(pQuad->m_aColors[2].r, pQuad->m_aColors[2].g, pQuad->m_aColors[2].b, pQuad->m_aColors[2].a).Multiply(Color).Multiply(ColorConv)),
		IGraphics::CColorVertex(3, ColorRGBA(pQuad->m_aColors[3].r, pQuad->m_aColors[3].g, pQuad->m_aColors[3].b, pQuad->m_aColors[3].a).Multiply(Color).Multiply(ColorConv)),
	};
	pGraphics->SetColorVertex(aColors, std::size(aColors));
	const IGraphics::CFreeformItem Freeform(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);
	pGraphics->QuadsDrawFreeform(&Freeform, 1);
}

// 在已绑定单格实体纹理且已 TrianglesBegin 的状态下，把实体砖贴图按 32 世界单位平铺到
// 移动四边形上。quad 角点顺序与 CQuad/QuadsDrawFreeform 一致：TL、TR、BL、BR。
// 颜色由实体叠加层统一控制，不能乘地图 quad 的占位 alpha（QFr 等通常是 159）。
inline void QmDrawMovingTileEntityQuad(IGraphics *pGraphics, const vec2 aPoints[4], const ColorRGBA &Color, float CellUVInset)
{
	constexpr float TileSize = 32.0f;
	if(pGraphics == nullptr || Color.a <= 0.0f)
		return;

	const float Width = 0.5f * (length(aPoints[1] - aPoints[0]) + length(aPoints[3] - aPoints[2]));
	const float Height = 0.5f * (length(aPoints[2] - aPoints[0]) + length(aPoints[3] - aPoints[1]));
	if(Width < 0.5f || Height < 0.5f)
		return;

	// 绑定的是单格实体纹理且默认 GL_REPEAT：直接用 UV 重复覆盖整块移动四边形，
	// 一次 QuadsDrawFreeform 完成，不再按 32 单位拆成大量单格绘制。
	const float UVInset = std::clamp(CellUVInset, 0.0f, 0.25f);
	const float U0 = UVInset;
	const float V0 = UVInset;
	const float U1 = UVInset + Width / TileSize;
	const float V1 = UVInset + Height / TileSize;

	const IGraphics::CColorVertex aColors[4] = {
		IGraphics::CColorVertex(0, Color),
		IGraphics::CColorVertex(1, Color),
		IGraphics::CColorVertex(2, Color),
		IGraphics::CColorVertex(3, Color),
	};
	pGraphics->SetColorVertex(aColors, 4);
	pGraphics->QuadsSetSubsetFree(
		U0, V0,
		U1, V0,
		U0, V1,
		U1, V1);
	const IGraphics::CFreeformItem Freeform(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);
	pGraphics->QuadsDrawFreeform(&Freeform, 1);
}

inline bool QmPointInMovingTileQuad(const std::array<vec2, 4> &aPoints, const vec2 &Point)
{
	static constexpr int s_aPerimeter[4] = {0, 1, 3, 2};
	float Sign = 0.0f;
	for(int Edge = 0; Edge < 4; ++Edge)
	{
		const vec2 A = aPoints[s_aPerimeter[Edge]];
		const vec2 B = aPoints[s_aPerimeter[(Edge + 1) % 4]];
		const vec2 EdgeVec = B - A;
		const float EdgeLen = length(EdgeVec);
		if(EdgeLen < 0.001f)
			continue;
		const float Cross = EdgeVec.x * (Point.y - A.y) - EdgeVec.y * (Point.x - A.x);
		if(Sign == 0.0f)
			Sign = Cross;
		else if(Cross * Sign < -0.0001f * EdgeLen)
			return false;
	}
	return Sign != 0.0f;
}

inline void QmDrawMovingTileOutlineStrip(IGraphics *pGraphics, const vec2 &A, const vec2 &B, const vec2 &Center, float Width)
{
	const vec2 EdgeVec = B - A;
	const float EdgeLen = length(EdgeVec);
	if(EdgeLen < 0.001f)
		return;
	const vec2 Dir = EdgeVec / EdgeLen;
	vec2 Normal(-Dir.y, Dir.x);
	if(dot(Normal, Center - (A + B) * 0.5f) < 0.0f)
		Normal = -Normal;
	const vec2 InnerA = A + Normal * Width;
	const vec2 InnerB = B + Normal * Width;
	// CFreeformItem 周长顺序为 p0,p1,p3,p2，内部四边形 A→B→InnerB→InnerA 对应 p2=InnerA, p3=InnerB。
	const IGraphics::CFreeformItem Strip(A, B, InnerA, InnerB);
	pGraphics->QuadsDrawFreeform(&Strip, 1);
}

// 实体层轮廓：沿移动冻结区四边形外沿绘制与 COutlines 相同的边框。
// 同一图层相邻/重叠的同类四边形共边不描边，只保留区域外轮廓。
// 调用前需已 QuadsBegin、TextureClear。
inline void QmDrawMovingTileOutlines(IGraphics *pGraphics, const std::array<vec2, 4> *pQuads, size_t NumQuads, EQmMovingTileType Type, float AlphaScale)
{
	const SQmMovingTileOutlineStyle Outline = QmMovingTileOutlineStyle(Type, AlphaScale);
	if(!Outline.m_Enabled || pGraphics == nullptr || pQuads == nullptr || NumQuads == 0)
		return;

	struct SOutlineAabb
	{
		float m_X0, m_Y0, m_X1, m_Y1;
	};
	// 轮廓遮挡点查询用每帧构建的均匀网格：原先每个探针都遍历整层 O(N^2)，
	// 大图层单层即可占满一帧；网格只缩小候选集合，再用同一精确点判定保证画面一致。
	thread_local std::vector<SOutlineAabb> s_vAabb;
	thread_local std::vector<int> s_vCellStart;
	thread_local std::vector<int> s_vCellCursor;
	thread_local std::vector<int> s_vCellItems;
	constexpr float CoverEpsilon = 0.001f;
	float MinX = pQuads[0][0].x;
	float MinY = pQuads[0][0].y;
	float MaxX = MinX;
	float MaxY = MinY;
	s_vAabb.resize(NumQuads);
	for(size_t Index = 0; Index < NumQuads; ++Index)
	{
		const auto &aPoints = pQuads[Index];
		float X0 = aPoints[0].x;
		float Y0 = aPoints[0].y;
		float X1 = X0;
		float Y1 = Y0;
		for(int PointIndex = 1; PointIndex < 4; ++PointIndex)
		{
			X0 = std::min(X0, aPoints[PointIndex].x);
			Y0 = std::min(Y0, aPoints[PointIndex].y);
			X1 = std::max(X1, aPoints[PointIndex].x);
			Y1 = std::max(Y1, aPoints[PointIndex].y);
		}
		s_vAabb[Index] = {X0 - CoverEpsilon, Y0 - CoverEpsilon, X1 + CoverEpsilon, Y1 + CoverEpsilon};
		MinX = std::min(MinX, X0);
		MinY = std::min(MinY, Y0);
		MaxX = std::max(MaxX, X1);
		MaxY = std::max(MaxY, Y1);
	}

	constexpr int MaxCellsPerAxis = 64;
	const float ExtentX = std::max(MaxX - MinX, 0.0f);
	const float ExtentY = std::max(MaxY - MinY, 0.0f);
	const float CellSize = std::max(std::max(ExtentX, ExtentY) / MaxCellsPerAxis, 16.0f);
	const int CellsX = std::clamp(static_cast<int>(std::ceil(ExtentX / CellSize)), 1, MaxCellsPerAxis);
	const int CellsY = std::clamp(static_cast<int>(std::ceil(ExtentY / CellSize)), 1, MaxCellsPerAxis);
	const auto CellCoord = [&](const vec2 &Point) {
		const int CellX = std::clamp(static_cast<int>(std::floor((Point.x - MinX) / CellSize)), 0, CellsX - 1);
		const int CellY = std::clamp(static_cast<int>(std::floor((Point.y - MinY) / CellSize)), 0, CellsY - 1);
		return CellY * CellsX + CellX;
	};
	const auto CellBounds = [&](const SOutlineAabb &Box, int &X0, int &Y0, int &X1, int &Y1) {
		X0 = std::clamp(static_cast<int>(std::floor((Box.m_X0 - MinX) / CellSize)), 0, CellsX - 1);
		Y0 = std::clamp(static_cast<int>(std::floor((Box.m_Y0 - MinY) / CellSize)), 0, CellsY - 1);
		X1 = std::clamp(static_cast<int>(std::floor((Box.m_X1 - MinX) / CellSize)), 0, CellsX - 1);
		Y1 = std::clamp(static_cast<int>(std::floor((Box.m_Y1 - MinY) / CellSize)), 0, CellsY - 1);
	};

	bool UseGrid = NumQuads > 1;
	if(UseGrid)
	{
		const size_t NumCells = static_cast<size_t>(CellsX) * CellsY;
		s_vCellStart.assign(NumCells + 1, 0);
		for(size_t Index = 0; Index < NumQuads; ++Index)
		{
			int X0, Y0, X1, Y1;
			CellBounds(s_vAabb[Index], X0, Y0, X1, Y1);
			for(int CellY = Y0; CellY <= Y1; ++CellY)
			{
				for(int CellX = X0; CellX <= X1; ++CellX)
					s_vCellStart[CellY * CellsX + CellX + 1]++;
			}
		}
		for(size_t Cell = 0; Cell < NumCells; ++Cell)
			s_vCellStart[Cell + 1] += s_vCellStart[Cell];
		s_vCellCursor.assign(s_vCellStart.begin(), s_vCellStart.begin() + NumCells);
		s_vCellItems.resize(s_vCellStart[NumCells]);
		for(size_t Index = 0; Index < NumQuads; ++Index)
		{
			int X0, Y0, X1, Y1;
			CellBounds(s_vAabb[Index], X0, Y0, X1, Y1);
			for(int CellY = Y0; CellY <= Y1; ++CellY)
			{
				for(int CellX = X0; CellX <= X1; ++CellX)
					s_vCellItems[s_vCellCursor[CellY * CellsX + CellX]++] = static_cast<int>(Index);
			}
		}
		UseGrid = s_vCellStart[NumCells] > 0;
	}

	const auto IsCovered = [&](const vec2 &Probe, size_t SelfIndex) -> bool {
		if(!UseGrid)
			return false;
		const int Cell = CellCoord(Probe);
		const int CellBegin = s_vCellStart[Cell];
		const int CellEnd = s_vCellStart[Cell + 1];
		for(int Item = CellBegin; Item < CellEnd; ++Item)
		{
			const int Index = s_vCellItems[Item];
			if(static_cast<size_t>(Index) == SelfIndex)
				continue;
			const SOutlineAabb &Box = s_vAabb[Index];
			if(Probe.x < Box.m_X0 || Probe.x > Box.m_X1 || Probe.y < Box.m_Y0 || Probe.y > Box.m_Y1)
				continue;
			if(QmPointInMovingTileQuad(pQuads[Index], Probe))
				return true;
		}
		return false;
	};

	pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	pGraphics->SetColor(Outline.m_Color);
	for(size_t QuadIndex = 0; QuadIndex < NumQuads; ++QuadIndex)
	{
		const auto &aPoints = pQuads[QuadIndex];
		// CQuad 点序 TL,TR,BL,BR；周长顺序 TL,TR,BR,BL。
		const vec2 aPerimeter[4] = {aPoints[0], aPoints[1], aPoints[3], aPoints[2]};
		const vec2 Center = (aPoints[0] + aPoints[1] + aPoints[2] + aPoints[3]) * 0.25f;
		for(int Edge = 0; Edge < 4; ++Edge)
		{
			const vec2 A = aPerimeter[Edge];
			const vec2 B = aPerimeter[(Edge + 1) % 4];
			const vec2 EdgeVec = B - A;
			const float EdgeLen = length(EdgeVec);
			if(EdgeLen < 0.001f)
				continue;
			const vec2 Dir = EdgeVec / EdgeLen;
			vec2 Inward(-Dir.y, Dir.x);
			if(dot(Inward, Center - (A + B) * 0.5f) < 0.0f)
				Inward = -Inward;
			const vec2 Outward = -Inward;
			const float Width = std::min(Outline.m_Width, EdgeLen * 0.5f);
			const int Segments = std::clamp(static_cast<int>(std::ceil(EdgeLen / 16.0f)), 1, 128);
			for(int Segment = 0; Segment < Segments; ++Segment)
			{
				const float T0 = static_cast<float>(Segment) / Segments;
				const float T1 = static_cast<float>(Segment + 1) / Segments;
				const vec2 SegmentA = A + EdgeVec * T0;
				const vec2 SegmentB = A + EdgeVec * T1;
				const bool Covered = IsCovered((SegmentA + SegmentB) * 0.5f + Outward * 0.35f, QuadIndex);
				if(!Covered)
					QmDrawMovingTileOutlineStrip(pGraphics, SegmentA, SegmentB, Center, Width);
			}
		}
	}
}

#endif
