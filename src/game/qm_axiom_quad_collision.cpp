/* 四边形碰撞改编自 Xyrion-0805/xyrionclient，规则源于 TeeworldsAxiom/teeworlds-Axiom。 */
#include "qm_axiom_quad_collision.h"

#include <base/str.h>

#include <engine/map.h>

#include <game/gamecore.h>
#include <game/layers.h>
#include <game/mapitems_ex.h>
#include <game/penalty_sampling.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace
{
	constexpr float EPSILON = 0.00001f;
	constexpr int LEAF_SIZE = 4;
	// 每次半平面裁剪最多留下 n 个点并额外产生 floor(n / 2) 个点。
	// 对凹四边形也预留 4 -> 6 -> 9 -> 13 -> 19 个点，回退和重放不再扩容。
	constexpr int MAX_CLIPPED_POINTS = 19;

	bool FinitePoint(vec2 Point)
	{
		return std::isfinite(Point.x) && std::isfinite(Point.y);
	}

	float Cross(vec2 A, vec2 B)
	{
		return A.x * B.y - A.y * B.x;
	}

	vec2 Rotate(vec2 Point, float Angle)
	{
		const float C = std::cos(Angle), S = std::sin(Angle);
		return vec2(Point.x * C - Point.y * S, Point.x * S + Point.y * C);
	}

	bool Solid(int Tile)
	{
		return Tile == TILE_SOLID || Tile == TILE_NOHOOK;
	}

	bool FreezeLayer(int Tile)
	{
		return Tile == TILE_FREEZE || Tile == TILE_UNFREEZE || Tile == TILE_DFREEZE ||
		       Tile == TILE_DUNFREEZE || Tile == TILE_LFREEZE || Tile == TILE_LUNFREEZE;
	}

	bool InsideTriangle(vec2 Point, vec2 A, vec2 B, vec2 C)
	{
		const vec2 AC = C - A, AB = B - A, AP = Point - A;
		const float CC = dot(AC, AC), CB = dot(AC, AB), BB = dot(AB, AB);
		const float CP = dot(AC, AP), BP = dot(AB, AP);
		const float Denominator = CC * BB - CB * CB;
		if(!(Denominator > 0))
			return false;
		const float Inverse = 1.0f / Denominator;
		const float U = (BB * CP - CB * BP) * Inverse;
		const float V = (CC * BP - CB * CP) * Inverse;
		return U >= 0 && V >= 0 && U + V < 1;
	}

	int LayerTile(const char *pName)
	{
		static const struct
		{
			const char *m_pName;
			int m_Tile;
		} s_aRules[] = {
			{"QFr", TILE_FREEZE}, {"QUnFr", TILE_UNFREEZE},
			{"QDeep", TILE_DFREEZE}, {"QUnDeep", TILE_DUNFREEZE},
			{"QLiveFr", TILE_LFREEZE}, {"QUnLiveFr", TILE_LUNFREEZE},
			{"QKill", TILE_DEATH}, {"QFinish", TILE_FINISH},
			{"QCfrm", TILE_TELECHECKINEVIL}, {"QHook", TILE_SOLID},
			{"QStopa", TILE_NOHOOK}, {"QTune", TILE_TUNE},
			{"QReJump", TILE_REFILL_JUMPS}};
		for(const auto &Rule : s_aRules)
			if(str_comp_nocase(pName, Rule.m_pName) == 0)
				return Rule.m_Tile;
		return 0;
	}

	std::array<vec2, 5> QuadPoints(const CQuad &Quad)
	{
		std::array<vec2, 5> aPoints;
		for(size_t i = 0; i < aPoints.size(); ++i)
			aPoints[i] = vec2(fx2f(Quad.m_aPoints[i].x), fx2f(Quad.m_aPoints[i].y));
		return aPoints;
	}

	std::array<vec2, 4> TransformCorners(const std::array<vec2, 5> &aPoints, vec2 Offset, float Angle)
	{
		std::array<vec2, 4> aCorners;
		if(Angle == 0)
		{
			for(size_t i = 0; i < aCorners.size(); ++i)
				aCorners[i] = aPoints[i] + Offset;
			return aCorners;
		}
		const vec2 Pivot = aPoints[4];
		const float C = std::cos(Angle), S = std::sin(Angle);
		for(size_t i = 0; i < aCorners.size(); ++i)
		{
			const vec2 Local = aPoints[i] - Pivot;
			aCorners[i] = Pivot + vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C) + Offset;
		}
		return aCorners;
	}

	// 偶数次裁剪后结果恰好回到原位置。暂存区只在处理裁剪层时占用栈空间。
	size_t ClipPolygon(vec2 *pVertices, vec2 Min, vec2 Max)
	{
		std::array<vec2, MAX_CLIPPED_POINTS> aScratch;
		vec2 *pOutput = aScratch.data();
		size_t Count = 4;
		for(int Side = 0; Side < 4 && Count; ++Side)
		{
			const bool Horizontal = Side < 2;
			const bool Lower = Side % 2 == 0;
			const float Limit = Horizontal ? (Lower ? Min.x : Max.x) : (Lower ? Min.y : Max.y);
			const auto Coordinate = [Horizontal](vec2 Point) { return Horizontal ? Point.x : Point.y; };
			const auto Inside = [&](vec2 Point) { return Lower ? Coordinate(Point) >= Limit : Coordinate(Point) <= Limit; };
			vec2 Prev = pVertices[Count - 1];
			size_t Written = 0;
			for(vec2 Point : std::span<const vec2>(pVertices, Count))
			{
				if(Inside(Point) != Inside(Prev))
				{
					const float Fraction = (Limit - Coordinate(Prev)) / (Coordinate(Point) - Coordinate(Prev));
					pOutput[Written++] = mix(Prev, Point, Fraction);
				}
				if(Inside(Point))
					pOutput[Written++] = Point;
				Prev = Point;
			}
			Count = Written;
			std::swap(pVertices, pOutput);
		}
		return Count;
	}

	float Cubic(float P0, float P1, float P2, float P3, float T)
	{
		return bezier(P0, P1, P2, P3, T);
	}
} // namespace

int qm_axiom::DisplayTile(const char *pName)
{
	// TClient 的两个旧名只参与补画，不向预测引入额外的死亡区或实心块。
	if(str_comp_nocase(pName, "QDeath") == 0)
		return TILE_DEATH;
	if(str_comp_nocase(pName, "QUnHook") == 0)
		return TILE_NOHOOK;
	return LayerTile(pName);
}

std::array<int, 4> qm_axiom::DrawOrder(int Tile)
{
	// Freeform 沿 0、3 切分。旋转提交次序后，两个三角形恰好共用冻结判定的 1、2 边。
	return FreezeLayer(Tile) ? std::array{1, 3, 0, 2} : std::array{0, 1, 2, 3};
}

bool qm_axiom::UseEntityColor(const CQuad &Quad)
{
	// 顶点全透明常用于隐藏判定层，真正控制判定开关的是颜色包络。
	return std::all_of(std::begin(Quad.m_aColors), std::end(Quad.m_aColors), [](const CColor &Color) { return Color.a <= 0; });
}

bool qm_axiom::UsesClipping(const CMapItemGroup &Group, int ItemSize)
{
	// v2 组已经有完整裁剪矩形，但还没有末尾的组名。
	return Group.m_Version >= 2 && ItemSize >= static_cast<int>(sizeof(CMapItemGroup) - sizeof(Group.m_aName)) && Group.m_UseClipping;
}

void qm_axiom::CQuadAnimation::Init(CLayers *pLayers)
{
	m_vEnvelopes.clear();
	m_vEnvelopeSamples.clear();
	m_Time = 0;
	if(!pLayers || !pLayers->Map())
		return;
	IMap *pMap = pLayers->Map();
	int Start, Num;
	pMap->GetType(MAPITEMTYPE_ENVELOPE, &Start, &Num);
	m_vEnvelopes.resize(Num);
	bool UpstreamBezier = false;
	for(int i = 0; i < Num; ++i)
	{
		if(pMap->GetItemSize(Start + i) >= (int)sizeof(CMapItemEnvelope_v1))
		{
			const auto *pEnv = static_cast<CMapItemEnvelope_v1 *>(pMap->GetItem(Start + i));
			UpstreamBezier |= pEnv && pEnv->m_Version >= CMapItemEnvelope::VERSION_TEEWORLDS_BEZIER;
		}
	}
	int PointsStart, PointsNum;
	pMap->GetType(MAPITEMTYPE_ENVPOINTS, &PointsStart, &PointsNum);
	if(PointsNum == 0)
		return;
	const void *pPoints = pMap->GetItem(PointsStart);
	const int PointSize = UpstreamBezier ? sizeof(CEnvPointBezier_upstream) : sizeof(CEnvPoint);
	const int NumPoints = pMap->GetItemSize(PointsStart) / PointSize;
	int BezierStart, BezierNum;
	pMap->GetType(MAPITEMTYPE_ENVPOINTS_BEZIER, &BezierStart, &BezierNum);
	const auto *pBezier = BezierNum > 0 && pMap->GetItemSize(BezierStart) / (int)sizeof(CEnvPointBezier) == NumPoints ? static_cast<CEnvPointBezier *>(pMap->GetItem(BezierStart)) : nullptr;
	if(!pPoints || NumPoints <= 0)
		return;
	for(int i = 0; i < Num; ++i)
	{
		if(pMap->GetItemSize(Start + i) < (int)sizeof(CMapItemEnvelope_v1))
			continue;
		const auto *pEnv = static_cast<CMapItemEnvelope_v1 *>(pMap->GetItem(Start + i));
		if(!pEnv || pEnv->m_Channels <= 0 || pEnv->m_Channels > 4 || pEnv->m_StartPoint < 0 || pEnv->m_StartPoint > NumPoints || pEnv->m_NumPoints < 0 || pEnv->m_NumPoints > NumPoints - pEnv->m_StartPoint)
			continue;
		CEnvelope &Env = m_vEnvelopes[i];
		Env.m_Channels = pEnv->m_Channels;
		const size_t Count = pEnv->m_NumPoints;
		const int First = pEnv->m_StartPoint;
		if(UpstreamBezier)
			Env.m_Upstream = {static_cast<const CEnvPointBezier_upstream *>(pPoints) + First, Count};
		else
		{
			Env.m_Points = {static_cast<const CEnvPoint *>(pPoints) + First, Count};
			if(pBezier)
				Env.m_Bezier = {pBezier + First, Count};
		}
		// 无效范围和逆序包络不参与求值。
		if(!std::is_sorted(Env.m_Points.begin(), Env.m_Points.end()) || !std::is_sorted(Env.m_Upstream.begin(), Env.m_Upstream.end()))
			Env = {};
	}
}

void qm_axiom::CQuadAnimation::EvalEnvelope(int Index, double Seconds, float *pValues, int Channels) const
{
	if(Index < 0 || Index >= (int)m_vEnvelopes.size())
		return;
	const CEnvelope &Env = m_vEnvelopes[Index];
	if(Env.Size() == 0)
		return;
	Channels = std::min(Channels, Env.m_Channels);
	const auto Copy = [&](const CEnvPoint &Point) {
		for(int c = 0; c < Channels; ++c)
			pValues[c] = fx2f(Point.m_aValues[c]);
	};
	if(Env.Size() == 1)
	{
		Copy(Env.Point(0));
		return;
	}
	// Axiom 保留 fmod 的负余数；没有命中区间时取末帧。STEP 在分界点仍取前一段。
	const float Duration = Env.Point(Env.Size() - 1).m_Time.AsSeconds();
	const float Time = Duration > 0 ? std::fmod(static_cast<float>(Seconds), Duration) * 1000.0f : 0;
	const auto SegmentEnd = [Time](const auto &Points) {
		const auto End = std::lower_bound(Points.begin() + 1, Points.end(), Time,
			[](const CEnvPoint &Point, float Value) { return Point.m_Time.GetInternal() < Value; });
		return End - Points.begin();
	};
	const size_t EndIndex = Env.m_Upstream.empty() ? SegmentEnd(Env.m_Points) : SegmentEnd(Env.m_Upstream);
	if(EndIndex == Env.Size() || Time < Env.Point(0).m_Time.GetInternal())
	{
		Copy(Env.Point(Env.Size() - 1));
		return;
	}
	const size_t Segment = EndIndex - 1;
	for(size_t i = Segment; i + 1 < Env.Size(); ++i)
	{
		const CEnvPoint &A = Env.Point(i), &B = Env.Point(i + 1);
		const double Start = A.m_Time.GetInternal(), End = B.m_Time.GetInternal();
		if(Time < Start)
			break;
		if(End <= Start)
			continue;
		// 精确命中端点时不要让贝塞尔二分的残差把零透明度变成微小正值。
		if(Time == Start || A.m_Curvetype == CURVETYPE_STEP)
		{
			Copy(A);
			return;
		}
		if(Time == End)
		{
			Copy(B);
			return;
		}
		float Fraction = (Time - Start) / (End - Start);
		switch(A.m_Curvetype)
		{
		case CURVETYPE_SLOW: Fraction = Fraction * Fraction * Fraction; break;
		case CURVETYPE_FAST: Fraction = 1 - (1 - Fraction) * (1 - Fraction) * (1 - Fraction); break;
		case CURVETYPE_SMOOTH: Fraction = -2.0f * Fraction * Fraction * Fraction + 3.0f * Fraction * Fraction; break;
		default: break;
		}
		for(int c = 0; c < Channels; ++c)
		{
			const float V0 = fx2f(A.m_aValues[c]), V3 = fx2f(B.m_aValues[c]);
			if(A.m_Curvetype == CURVETYPE_BEZIER && (!Env.m_Upstream.empty() || !Env.m_Bezier.empty()))
			{
				const float X1 = std::clamp(float(Start + Env.Bezier(i).m_aOutTangentDeltaX[c].GetInternal()), float(Start), float(End));
				const float X2 = std::clamp(float(End + Env.Bezier(i + 1).m_aInTangentDeltaX[c].GetInternal()), float(Start), float(End));
				float Low = 0, High = 1;
				for(int Iteration = 0; Iteration < 24; ++Iteration)
				{
					const float Mid = (Low + High) * 0.5f;
					if(Cubic(Start, X1, X2, End, Mid) < Time)
						Low = Mid;
					else
						High = Mid;
				}
				pValues[c] = Cubic(V0, V0 + fx2f(Env.Bezier(i).m_aOutTangentDeltaY[c]), V3 + fx2f(Env.Bezier(i + 1).m_aInTangentDeltaY[c]), V3, (Low + High) * 0.5f);
			}
			else
				pValues[c] = V0 + (V3 - V0) * Fraction;
		}
		return;
	}
	Copy(Env.Point(Env.Size() - 1));
}

int CQmAxiomQuadCollision::TileMask(int Tile)
{
	if(Solid(Tile))
		return MASK_SOLID;
	if(Tile == TILE_DEATH)
		return MASK_DEATH;
	if(QmCollision::IsPenaltyTile(Tile))
		return MASK_FREEZE;
	return Tile == TILE_TUNE ? MASK_TUNE : MASK_OTHER;
}

void CQmAxiomQuadCollision::Init(CLayers *pLayers)
{
	++m_Revision;
	m_vQuads.clear();
	m_vVertices.clear();
	m_vAxes.clear();
	m_Animation.Init(pLayers);
	m_vBounds.clear();
	m_vOrder.clear();
	m_vNodes.clear();
	m_MovingBegin = m_MovingNodeBegin = 0;
	m_LayerMask = 0;
	if(!pLayers || !pLayers->Map())
		return;
	// 相同包络与时间偏移共用采样，碰撞不保留纹理坐标和顶点颜色。
	qm_axiom::CQuadAnimation::TSampleIndex Samples;
	size_t NumVertices = 0, NumAxes = 0;
	IMap *pMap = pLayers->Map();
	int LayerStart, LayerNum;
	pMap->GetType(MAPITEMTYPE_LAYER, &LayerStart, &LayerNum);
	int GroupStart, GroupNum;
	pMap->GetType(MAPITEMTYPE_GROUP, &GroupStart, &GroupNum);
	for(int g = 0; g < GroupNum; ++g)
	{
		if(pMap->GetItemSize(GroupStart + g) < (int)sizeof(CMapItemGroup_v1))
			continue;
		const CMapItemGroup *pGroup = pLayers->GetGroup(g);
		if(!pGroup || pGroup->m_StartLayer < 0 || pGroup->m_StartLayer > LayerNum || pGroup->m_NumLayers < 0 || pGroup->m_NumLayers > LayerNum - pGroup->m_StartLayer)
			continue;
		// Axiom 使用四边形原坐标判定碰撞，组偏移与视差不参与服务端物理。
		const bool Clip = qm_axiom::UsesClipping(*pGroup, pMap->GetItemSize(GroupStart + g));
		for(int l = 0; l < pGroup->m_NumLayers; ++l)
		{
			const int LayerIndex = pGroup->m_StartLayer + l;
			if(pMap->GetItemSize(LayerStart + LayerIndex) < (int)sizeof(CMapItemLayerQuads))
				continue;
			const auto *pLayer = reinterpret_cast<CMapItemLayerQuads *>(pLayers->GetLayer(LayerIndex));
			if(!pLayer || pLayer->m_Layer.m_Type != LAYERTYPE_QUADS || pLayer->m_Version < 2 || pLayer->m_Data < 0 || pLayer->m_Data >= pMap->NumData() || pLayer->m_NumQuads < 0)
				continue;
			char aName[13];
			IntsToStr(pLayer->m_aName, std::size(pLayer->m_aName), aName, sizeof(aName));
			const int Tile = LayerTile(aName);
			if(!Tile || pLayer->m_NumQuads > pMap->GetDataSize(pLayer->m_Data) / (int)sizeof(CQuad))
				continue;
			const auto *pQuads = static_cast<CQuad *>(pMap->GetDataSwapped(pLayer->m_Data));
			if(!pQuads)
				continue;
			for(int q = 0; q < pLayer->m_NumQuads; ++q)
			{
				CCollisionQuad Quad{};
				Quad.m_aPoints = QuadPoints(pQuads[q]);
				Quad.m_Tracks = m_Animation.Register(pQuads[q], Samples);
				Quad.m_TuneZone = pQuads[q].m_ColorEnvOffset;
				Quad.m_VertexOffset = NumVertices;
				Quad.m_AxisOffset = NumAxes;
				const size_t Capacity = Clip && !FreezeLayer(Tile) ? MAX_CLIPPED_POINTS : 4;
				NumVertices += Capacity;
				if(Solid(Tile))
					NumAxes += Capacity + 2;
				Quad.m_Tile = Tile;
				Quad.m_Clipped = Clip;
				Quad.m_ClipMin = Clip ? vec2(pGroup->m_ClipX, pGroup->m_ClipY) : vec2(0, 0);
				Quad.m_ClipMax = Clip ? Quad.m_ClipMin + vec2(pGroup->m_ClipW, pGroup->m_ClipH) : vec2(0, 0);
				m_vQuads.push_back(std::move(Quad));
			}
		}
	}
	if(m_vQuads.size() > std::numeric_limits<int>::max() / 2)
		throw std::length_error("too many Axiom collision quads");
	const int Count = static_cast<int>(m_vQuads.size());
	// 顶点和投影轴在读图时统一分配，位置或透明度变化只覆盖对应的片段。
	m_vVertices.resize(NumVertices);
	m_vAxes.resize(NumAxes);
	m_vBounds.resize(Count);
	m_vOrder.resize(Count);
	for(int Index = 0; Index < Count; ++Index)
	{
		m_vOrder[Index] = Index;
		UpdateQuad(Index);
	}

	// 位置与包络会回退。静态树只建一次，动态树沿用拓扑，只更新包围盒。
	const auto Moving = std::partition(m_vOrder.begin(), m_vOrder.end(), [this](int Index) {
		return !m_Animation.Animated(m_vQuads[Index].m_Tracks);
	});
	m_MovingBegin = static_cast<int>(Moving - m_vOrder.begin());
	if(Count > LEAF_SIZE)
	{
		m_vNodes.reserve(Count);
		BuildTree(0, m_MovingBegin);
		m_MovingNodeBegin = static_cast<int>(m_vNodes.size());
		BuildTree(m_MovingBegin, Count);
	}
	RefreshLayerMask();
}

qm_axiom::CQuadAnimation::STracks qm_axiom::CQuadAnimation::Register(const CQuad &Quad, TSampleIndex &Samples)
{
	const auto Sample = [&](int Envelope, int Offset, int Channels) {
		const auto Key = std::make_tuple(Envelope, Offset, Channels);
		const auto Existing = Samples.find(Key);
		if(Existing != Samples.end())
			return Existing->second;
		const int Index = m_vEnvelopeSamples.size();
		CEnvelopeSample Entry{Envelope, Offset, Channels, false, {0, 0, 0, 0}};
		if(Channels == 4)
			Entry.m_aValues.fill(1.0f);
		Entry.m_Animated = Envelope >= 0 && Envelope < (int)m_vEnvelopes.size() && m_vEnvelopes[Envelope].Size() > 1;
		EvalEnvelope(Envelope, m_Time + Offset / 1000.0, Entry.m_aValues.data(), Channels);
		Samples.emplace(Key, Index);
		m_vEnvelopeSamples.push_back(Entry);
		return Index;
	};
	return {Sample(Quad.m_PosEnv, Quad.m_PosEnvOffset, 3), Sample(Quad.m_ColorEnv, Quad.m_ColorEnvOffset, 4)};
}

bool qm_axiom::CQuadAnimation::Animated(STracks Tracks) const
{
	return m_vEnvelopeSamples[Tracks.m_Position].m_Animated || m_vEnvelopeSamples[Tracks.m_Color].m_Animated;
}

bool qm_axiom::CQuadAnimation::SetTime(double Seconds)
{
	if(!std::isfinite(Seconds) || std::abs(Seconds) > std::numeric_limits<float>::max() || Seconds == m_Time)
		return false;
	m_Time = Seconds;
	for(auto &Sample : m_vEnvelopeSamples)
	{
		if(Sample.m_Animated)
			EvalEnvelope(Sample.m_Envelope, Seconds + Sample.m_Offset / 1000.0, Sample.m_aValues.data(), Sample.m_Channels);
	}
	return true;
}

qm_axiom::CQuadAnimation::SFrame qm_axiom::CQuadAnimation::Frame(STracks Tracks) const
{
	const auto &Position = m_vEnvelopeSamples[Tracks.m_Position].m_aValues;
	return {vec2(Position[0], Position[1]), Position[2] / 360.0f * pi * 2.0f, m_vEnvelopeSamples[Tracks.m_Color].m_aValues};
}

bool qm_axiom::CQuadAnimation::SFrame::Visible() const
{
	return m_aColor[3] > 0 && std::isfinite(m_Angle) && FinitePoint(m_Offset);
}

std::array<vec2, 4> qm_axiom::CQuadAnimation::SFrame::Corners(const CQuad &Quad) const
{
	return TransformCorners(QuadPoints(Quad), m_Offset, m_Angle);
}

void CQmAxiomQuadCollision::SetTime(double Seconds)
{
	if(!m_Animation.SetTime(Seconds))
		return;
	bool Changed = false;
	for(int i = m_MovingBegin; i < (int)m_vOrder.size(); ++i)
		Changed |= UpdateQuad(m_vOrder[i]);
	if(Changed)
	{
		++m_Revision;
		RefitMovingTree();
		RefreshLayerMask();
	}
}

void CQmAxiomQuadCollision::RefreshLayerMask()
{
	// 两棵树的根已经汇总所有有效图层。极小地图没有树，直接合并至多四个包围盒。
	// 动画透明度、裁剪和时间回退都可能改变当前有效的图层，不能只看加载时的类型。
	m_LayerMask = 0;
	if(m_vNodes.empty())
	{
		for(const auto &Bounds : m_vBounds)
			m_LayerMask |= Bounds.m_Mask;
		return;
	}
	for(int Root = 0; Root < (int)m_vNodes.size(); Root = m_vNodes[Root].m_Skip)
		m_LayerMask |= m_vNodes[Root].m_Bounds.m_Mask;
}

bool CQmAxiomQuadCollision::UpdateQuad(int Index)
{
	auto &Quad = m_vQuads[Index];
	const auto Frame = m_Animation.Frame(Quad.m_Tracks);
	const vec2 Offset = Frame.m_Offset;
	const float Angle = Frame.m_Angle;
	const bool Visible = Frame.Visible();
	if(Quad.m_GeometryInitialized && Visible == Quad.m_Visible && (!Visible || (Offset == Quad.m_Position && Angle == Quad.m_Angle)))
		return false;
	Quad.m_GeometryInitialized = true;
	Quad.m_Position = Offset;
	Quad.m_Angle = Angle;
	Quad.m_Visible = Visible;
	Quad.m_NumVertices = Quad.m_NumAxes = 0;
	auto &Bounds = m_vBounds[Index];
	bool Active = Visible;
	if(Visible)
	{
		const auto aCorners = TransformCorners(Quad.m_aPoints, Offset, Angle);
		vec2 *pVertices = m_vVertices.data() + Quad.m_VertexOffset;
		std::copy(aCorners.begin(), aCorners.end(), pVertices);
		Quad.m_NumVertices = aCorners.size();
		// 冻结检测保留三角带顺序，裁剪只限制查询点，不能改变三角形的边界归属。
		if(FreezeLayer(Quad.m_Tile))
		{
			Active = std::fabs(Cross(aCorners[1] - aCorners[0], aCorners[2] - aCorners[0])) > EPSILON ||
				 std::fabs(Cross(aCorners[2] - aCorners[1], aCorners[3] - aCorners[1])) > EPSILON;
		}
		else
		{
			std::swap(pVertices[2], pVertices[3]);
			if(Quad.m_Clipped)
				Quad.m_NumVertices = ClipPolygon(pVertices, Quad.m_ClipMin, Quad.m_ClipMax);
			float Area = 0;
			// 以首顶点为原点，避免远离地图原点的小方块因大数相减被误判为退化。
			for(size_t i = 1; i + 1 < Quad.m_NumVertices; ++i)
				Area += Cross(pVertices[i] - pVertices[0], pVertices[i + 1] - pVertices[0]);
			Active = Quad.m_NumVertices >= 3 && std::fabs(Area) > EPSILON;
		}
		if(Active)
		{
			Bounds.m_Min = Bounds.m_Max = pVertices[0];
			for(vec2 Point : Polygon(Quad))
			{
				Bounds.m_Min.x = std::min(Bounds.m_Min.x, Point.x);
				Bounds.m_Min.y = std::min(Bounds.m_Min.y, Point.y);
				Bounds.m_Max.x = std::max(Bounds.m_Max.x, Point.x);
				Bounds.m_Max.y = std::max(Bounds.m_Max.y, Point.y);
			}
			if(Quad.m_Clipped && FreezeLayer(Quad.m_Tile))
			{
				Bounds.m_Min.x = std::max(Bounds.m_Min.x, Quad.m_ClipMin.x);
				Bounds.m_Min.y = std::max(Bounds.m_Min.y, Quad.m_ClipMin.y);
				Bounds.m_Max.x = std::min(Bounds.m_Max.x, Quad.m_ClipMax.x);
				Bounds.m_Max.y = std::min(Bounds.m_Max.y, Quad.m_ClipMax.y);
				Active = Bounds.m_Min.x <= Bounds.m_Max.x && Bounds.m_Min.y <= Bounds.m_Max.y;
			}
		}
	}
	Bounds.m_Mask = Active ? TileMask(Quad.m_Tile) : 0;
	if(Bounds.m_Mask == MASK_SOLID)
		UpdateAxes(Quad);
	return true;
}

void CQmAxiomQuadCollision::CBounds::Include(const CBounds &Other)
{
	if(!Other.m_Mask)
		return;
	if(!m_Mask)
	{
		*this = Other;
		return;
	}
	m_Min.x = std::min(m_Min.x, Other.m_Min.x);
	m_Min.y = std::min(m_Min.y, Other.m_Min.y);
	m_Max.x = std::max(m_Max.x, Other.m_Max.x);
	m_Max.y = std::max(m_Max.y, Other.m_Max.y);
	m_Mask |= Other.m_Mask;
}

bool CQmAxiomQuadCollision::CBounds::Overlaps(vec2 Min, vec2 Max, int Mask) const
{
	return (m_Mask & Mask) && m_Min.x <= Max.x && m_Max.x >= Min.x && m_Min.y <= Max.y && m_Max.y >= Min.y;
}

void CQmAxiomQuadCollision::BuildTree(int Begin, int End)
{
	if(Begin >= End)
		return;
	CBounds Bounds;
	for(int i = Begin; i < End; ++i)
		Bounds.Include(m_vBounds[m_vOrder[i]]);

	const int Node = static_cast<int>(m_vNodes.size());
	m_vNodes.push_back({Bounds, Begin, End, 0});
	if(End - Begin > LEAF_SIZE)
	{
		const bool ByX = Bounds.m_Max.x - Bounds.m_Min.x >= Bounds.m_Max.y - Bounds.m_Min.y;
		const auto Center = [&](int Index) {
			const auto &Box = m_vBounds[Index];
			// 初始透明的图层仍需进树，后续可重新出现。
			if(Box.m_Mask)
				return ByX ? Box.m_Min.x * 0.5f + Box.m_Max.x * 0.5f : Box.m_Min.y * 0.5f + Box.m_Max.y * 0.5f;
			const vec2 Pivot = m_vQuads[Index].m_aPoints[4];
			return ByX ? Pivot.x : Pivot.y;
		};
		const int Mid = Begin + (End - Begin) / 2;
		std::nth_element(m_vOrder.begin() + Begin, m_vOrder.begin() + Mid, m_vOrder.begin() + End, [&](int A, int B) {
			return Center(A) < Center(B);
		});
		BuildTree(Begin, Mid);
		BuildTree(Mid, End);
	}
	m_vNodes[Node].m_Skip = static_cast<int>(m_vNodes.size());
}

void CQmAxiomQuadCollision::RefitMovingTree()
{
	// 静态树排在前面。从后往前更新时，两个孩子都已就绪，无需递归或重新分桶。
	for(int i = static_cast<int>(m_vNodes.size()) - 1; i >= m_MovingNodeBegin; --i)
	{
		auto &Node = m_vNodes[i];
		CBounds Bounds;
		if(Node.m_Skip == i + 1)
		{
			for(int j = Node.m_Begin; j < Node.m_End; ++j)
				Bounds.Include(m_vBounds[m_vOrder[j]]);
		}
		else
		{
			const auto &Left = m_vNodes[i + 1];
			Bounds = Left.m_Bounds;
			Bounds.Include(m_vNodes[Left.m_Skip].m_Bounds);
		}
		Node.m_Bounds = Bounds;
	}
}

// 只排序可能命中的序号。密集重叠时直接按原图顺序扫描紧凑包围盒，
// 不丢弃候选，也不让空间划分的顺序改变射线平局或冻结、解冻的先后。
CQmAxiomQuadCollision::CQuery::CQuery(const CQmAxiomQuadCollision &Map, vec2 Min, vec2 Max, int Mask) :
	m_Map(Map), m_Min(Min), m_Max(Max), m_Mask(Mask)
{
	if(!(Map.m_LayerMask & Mask))
		return;
	if(!FinitePoint(Min) || !FinitePoint(Max) || Min.x > Max.x || Min.y > Max.y)
	{
		m_Mask = 0;
		return;
	}
	if(Map.m_vNodes.empty())
	{
		// 极小场景在建图时不构建树。
		static_assert(LEAF_SIZE <= std::tuple_size_v<decltype(m_aIndices)>);
		if(Map.m_vBounds.size() > m_aIndices.size())
		{
			m_Count = -1;
			return;
		}
		for(int i = 0; i < (int)Map.m_vBounds.size(); ++i)
			if(Map.m_vBounds[i].Overlaps(Min, Max, Mask))
				m_aIndices[m_Count++] = i;
		return;
	}
	for(int i = 0; i < (int)Map.m_vNodes.size();)
	{
		const auto &Node = Map.m_vNodes[i];
		if(!Node.m_Bounds.Overlaps(Min, Max, Mask))
		{
			i = Node.m_Skip;
			continue;
		}
		if(++i != Node.m_Skip)
			continue;
		for(int j = Node.m_Begin; j < Node.m_End; ++j)
		{
			const int Index = Map.m_vOrder[j];
			if(!Map.m_vBounds[Index].Overlaps(Min, Max, Mask))
				continue;
			if(m_Count == (int)m_aIndices.size())
			{
				m_Count = -1;
				return;
			}
			m_aIndices[m_Count++] = Index;
		}
	}
	if(m_Count > 1)
		std::sort(m_aIndices.begin(), m_aIndices.begin() + m_Count);
}

int CQmAxiomQuadCollision::CQuery::Next()
{
	if(m_Count >= 0)
		return m_Next < m_Count ? m_aIndices[m_Next++] : -1;
	while(m_Next < (int)m_Map.m_vBounds.size())
	{
		const int Index = m_Next++;
		if(m_Map.m_vBounds[Index].Overlaps(m_Min, m_Max, m_Mask))
			return Index;
	}
	return -1;
}

CQmAxiomSolidSweep::CQmAxiomSolidSweep(const CQmAxiomQuadCollision &Map, vec2 From, vec2 To) :
	m_HalfSize(0, 0),
	m_Revision(Map.m_Revision),
	m_Solids(Map, vec2(std::min(From.x, To.x), std::min(From.y, To.y)),
		vec2(std::max(From.x, To.x), std::max(From.y, To.y)), CQmAxiomQuadCollision::MASK_SOLID)
{
}

bool CQmAxiomSolidSweep::CheckPoint(vec2 Pos) const
{
	return m_Solids.FirstTileWithin(Pos, CQmAxiomQuadCollision::MASK_SOLID, m_Revision) != 0;
}

CQmAxiomSolidSweep::CQmAxiomSolidSweep(const CQmAxiomQuadCollision &Map, vec2 Pos, vec2 Velocity, vec2 HalfSize) :
	m_HalfSize(HalfSize),
	m_Revision(Map.m_Revision),
	m_Solids(Map, Pos - vec2(std::fabs(Velocity.x) + 1, std::fabs(Velocity.y) + 1) - HalfSize,
		Pos + vec2(std::fabs(Velocity.x) + 1, std::fabs(Velocity.y) + 1) + HalfSize, CQmAxiomQuadCollision::MASK_SOLID)
{
}

bool CQmAxiomQuadCollision::CQuery::CheckBoxWithin(vec2 Pos, vec2 HalfSize, uint64_t Revision, vec2 *pPush, vec2 *pNormal) const
{
	const vec2 Min = Pos - HalfSize, Max = Pos + HalfSize;
	if(Revision != m_Map.m_Revision || m_Mask != MASK_SOLID || m_Count < 0 || !(Min.x >= m_Min.x && Min.y >= m_Min.y && Max.x <= m_Max.x && Max.y <= m_Max.y))
		return pPush ? m_Map.Pushout(Pos, HalfSize, pPush, pNormal) : m_Map.TestBox(Pos, HalfSize);
	if(m_Count == 0 || Min.x > Max.x || Min.y > Max.y)
		return false;
	int Cursor = 0;
	return m_Map.ResolveBox(Pos, HalfSize, pPush, pNormal, [&] {
		while(Cursor < m_Count)
		{
			const int Index = m_aIndices[Cursor++];
			if(m_Map.m_vBounds[Index].Overlaps(Min, Max, MASK_SOLID))
				return Index;
		}
		return -1;
	});
}

bool CQmAxiomPenaltyArea::CheckPoint(vec2 Pos)
{
	// 静态层已命中或坐标无效时不会进入这里，也无需查动态树。
	if(!m_Query || m_Revision != m_pMap->m_Revision)
	{
		m_Revision = m_pMap->m_Revision;
		const vec2 Half(m_Radius, m_Radius);
		m_Query.emplace(*m_pMap, m_Center - Half, m_Center + Half, CQmAxiomQuadCollision::MASK_PENALTY);
	}
	return m_Query->FirstTileWithin(Pos, CQmAxiomQuadCollision::MASK_PENALTY, m_Revision) != 0;
}

int CQmAxiomQuadCollision::CQuery::FirstTileWithin(vec2 Pos, int Mask, uint64_t Revision) const
{
	if(Revision != m_Map.m_Revision || m_Mask != Mask || m_Count < 0 ||
		!(Pos.x >= m_Min.x && Pos.y >= m_Min.y && Pos.x <= m_Max.x && Pos.y <= m_Max.y))
		return m_Map.FirstTile(Pos, Mask);
	for(int i = 0; i < m_Count; ++i)
	{
		const int Index = m_aIndices[i];
		if(m_Map.m_vBounds[Index].Overlaps(Pos, Pos, Mask) && m_Map.Contains(m_Map.m_vQuads[Index], Pos))
			return m_Map.m_vQuads[Index].m_Tile;
	}
	return 0;
}

std::span<const vec2> CQmAxiomQuadCollision::Polygon(const CCollisionQuad &Quad) const
{
	return {m_vVertices.data() + Quad.m_VertexOffset, Quad.m_NumVertices};
}

bool CQmAxiomQuadCollision::PointInside(vec2 Pos, std::span<const vec2> Vertices)
{
	bool Inside = false;
	for(size_t i = 0, j = Vertices.size() - 1; i < Vertices.size(); j = i++)
	{
		const vec2 A = Vertices[j], B = Vertices[i];
		const vec2 Edge = B - A;
		const float EdgeLength = length(Edge);
		if(EdgeLength > EPSILON && std::fabs(Cross(Edge, Pos - A)) <= EPSILON * EdgeLength && dot(Pos - A, Pos - B) <= EPSILON)
			return true;
		if((A.y > Pos.y) != (B.y > Pos.y) && Pos.x < (B.x - A.x) * (Pos.y - A.y) / (B.y - A.y) + A.x)
			Inside = !Inside;
	}
	return Inside;
}

bool CQmAxiomQuadCollision::Contains(const CCollisionQuad &Quad, vec2 Pos) const
{
	const auto Corners = Polygon(Quad);
	if(!FreezeLayer(Quad.m_Tile))
		return PointInside(Pos, Corners);
	return InsideTriangle(Pos, Corners[0], Corners[1], Corners[2]) || InsideTriangle(Pos, Corners[1], Corners[2], Corners[3]);
}

int CQmAxiomQuadCollision::FirstTile(vec2 Pos, int Mask) const
{
	CQuery Query(*this, Pos, Pos, Mask);
	for(int Index = Query.Next(); Index >= 0; Index = Query.Next())
		if(Contains(m_vQuads[Index], Pos))
			return m_vQuads[Index].m_Tile;
	return 0;
}

bool CQmAxiomQuadCollision::HasPenalty(vec2 Pos) const
{
	return FirstTile(Pos, MASK_PENALTY) != 0;
}

int CQmAxiomQuadCollision::TileAt(vec2 Pos, bool SolidOnly) const
{
	return FirstTile(Pos, SolidOnly ? MASK_SOLID : MASK_ALL);
}

CQmAxiomQuadCollision::CQuery CQmAxiomQuadCollision::AllLayersAt(std::span<const vec2> Points) const
{
	vec2 Min = Points.front(), Max = Min;
	for(vec2 Point : Points.subspan(1))
	{
		Min.x = std::min(Min.x, Point.x);
		Min.y = std::min(Min.y, Point.y);
		Max.x = std::max(Max.x, Point.x);
		Max.y = std::max(Max.y, Point.y);
	}
	// 与 GetCollisionAt 相同，所有图层中第一个命中的四边形决定结果。
	// 不能只筛死亡区，否则重叠于上层的终点、冻结区或实体会失去遮挡作用。
	return CQuery(*this, Min, Max, MASK_ALL);
}

bool CQmAxiomQuadCollision::HasDeathAtAny(std::span<const vec2> Points) const
{
	if(!HasDeathLayer() || Points.empty())
		return false;
	if(Points.size() == 1)
		return TileAt(Points.front()) == TILE_DEATH;
	const CQuery Query = AllLayersAt(Points);
	for(vec2 Point : Points)
		if(Query.FirstTileWithin(Point, MASK_ALL, m_Revision) == TILE_DEATH)
			return true;
	return false;
}

uint8_t CQmAxiomQuadCollision::DeathCornerMask(const std::array<vec2, 4> &aCorners, uint8_t VisibleMask) const
{
	if(!VisibleMask || !HasDeathLayer())
		return 0;
	const CQuery Query = AllLayersAt(aCorners);
	uint8_t Mask = 0;
	for(size_t i = 0; i < aCorners.size(); ++i)
		if((VisibleMask & (1u << i)) && Query.FirstTileWithin(aCorners[i], MASK_ALL, m_Revision) == TILE_DEATH)
			Mask |= 1u << i;
	return Mask;
}

bool CQmAxiomQuadCollision::HasTile(vec2 Pos, int Tile) const
{
	CQuery Query(*this, Pos, Pos, TileMask(Tile));
	for(int Index = Query.Next(); Index >= 0; Index = Query.Next())
		if(m_vQuads[Index].m_Tile == Tile && Contains(m_vQuads[Index], Pos))
			return true;
	return false;
}

void CQmAxiomQuadCollision::VisitTilesAt(vec2 Pos, void (*pVisit)(const void *, int), const void *pUser) const
{
	CQuery Query(*this, Pos, Pos, MASK_ALL);
	for(int Index = Query.Next(); Index >= 0; Index = Query.Next())
		if(Contains(m_vQuads[Index], Pos))
			pVisit(pUser, m_vQuads[Index].m_Tile);
}

int CQmAxiomQuadCollision::TuneZoneAt(vec2 Pos) const
{
	CQuery Query(*this, Pos, Pos, MASK_TUNE);
	for(int Index = Query.Next(); Index >= 0; Index = Query.Next())
		if(Contains(m_vQuads[Index], Pos))
			return m_vQuads[Index].m_TuneZone;
	return 0;
}

// 盒体的位置只影响自身投影。四边形的轴和投影区间按几何变化更新一次，
// 所有角色及其移动子步复用，轴的先后仍决定等深时的推出方向。
void CQmAxiomQuadCollision::UpdateAxes(CCollisionQuad &Quad)
{
	const auto Vertices = Polygon(Quad);
	for(size_t i = 0; i < Vertices.size() + 2; ++i)
	{
		vec2 Axis;
		if(i < 2)
			Axis = i == 0 ? vec2(1, 0) : vec2(0, 1);
		else
		{
			const size_t EdgeIndex = i - 2;
			const vec2 Edge = Vertices[(EdgeIndex + 1) % Vertices.size()] - Vertices[EdgeIndex];
			if(length(Edge) <= EPSILON)
				continue;
			Axis = normalize(vec2(-Edge.y, Edge.x));
		}
		float Min = dot(Axis, Vertices.front()), Max = Min;
		for(vec2 Point : Vertices)
		{
			const float Projected = dot(Axis, Point);
			Min = std::min(Min, Projected);
			Max = std::max(Max, Projected);
		}
		m_vAxes[Quad.m_AxisOffset + Quad.m_NumAxes++] = {Axis, Min, Max};
	}
}

bool CQmAxiomQuadCollision::BoxPushout(const CCollisionQuad &Quad, vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal) const
{
	float Best = std::numeric_limits<float>::max();
	vec2 Normal(0, 0);
	for(const auto &Projection : std::span<const CAxis>(m_vAxes.data() + Quad.m_AxisOffset, Quad.m_NumAxes))
	{
		const vec2 Axis = Projection.m_Direction;
		const float Center = dot(Axis, Pos);
		const float Radius = std::fabs(Axis.x) * HalfSize.x + std::fabs(Axis.y) * HalfSize.y;
		const float Neg = Center + Radius - Projection.m_Min, PosDepth = Projection.m_Max - (Center - Radius);
		if(Neg <= EPSILON || PosDepth <= EPSILON)
			return false;
		// 计算完全分离距离，兼容盒体被四边形完全包含的情况。
		const float Depth = std::min(Neg, PosDepth);
		if(Depth < Best)
		{
			Best = Depth;
			Normal = Neg < PosDepth ? -Axis : Axis;
		}
	}
	if(pPush)
		*pPush = Normal * (Best + 0.001f);
	if(pNormal)
		*pNormal = Normal;
	return true;
}

bool CQmAxiomQuadCollision::ResolveBox(vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal, const auto &Next) const
{
	// 探测只需第一个接触。挤出要选择最深的接触，深度相同仍以地图先后顺序为准。
	float Deepest = 0;
	for(int Index = Next(); Index >= 0; Index = Next())
	{
		if(!pPush)
		{
			if(BoxPushout(m_vQuads[Index], Pos, HalfSize, nullptr, nullptr))
				return true;
			continue;
		}
		vec2 Push, Normal;
		if(!BoxPushout(m_vQuads[Index], Pos, HalfSize, &Push, &Normal))
			continue;
		const float Depth = length(Push);
		if(Depth > Deepest)
		{
			Deepest = Depth;
			*pPush = Push;
			*pNormal = Normal;
		}
	}
	return Deepest > 0;
}

bool CQmAxiomQuadCollision::TestBox(vec2 Pos, vec2 HalfSize) const
{
	CQuery Query(*this, Pos - HalfSize, Pos + HalfSize, MASK_SOLID);
	return ResolveBox(Pos, HalfSize, nullptr, nullptr, [&] { return Query.Next(); });
}

bool CQmAxiomQuadCollision::Pushout(vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal) const
{
	CQuery Query(*this, Pos - HalfSize, Pos + HalfSize, MASK_SOLID);
	return ResolveBox(Pos, HalfSize, pPush, pNormal, [&] { return Query.Next(); });
}

int CQmAxiomQuadCollision::IntersectLine(vec2 From, vec2 To, float *pFraction, vec2 *pNormal, bool *pIncomplete) const
{
	if(pIncomplete)
		*pIncomplete = false;
	if(!FinitePoint(From) || !FinitePoint(To))
		return 0;
	CQuery Query(*this, vec2(std::min(From.x, To.x), std::min(From.y, To.y)), vec2(std::max(From.x, To.x), std::max(From.y, To.y)), MASK_SOLID);
	float Best = 2;
	int Tile = 0;
	vec2 BestNormal(0, 0), Delta = To - From;
	for(int Index = Query.Next(); Index >= 0 && Best > 0; Index = Query.Next())
	{
		const auto &Quad = m_vQuads[Index];
		const auto Vertices = Polygon(Quad);
		if(PointInside(From, Vertices))
		{
			Best = 0;
			Tile = Quad.m_Tile;
			BestNormal = length(Delta) > EPSILON ? -normalize(Delta) : vec2(0, -1);
			break;
		}
		for(size_t i = 0; i < Vertices.size(); ++i)
		{
			const vec2 A = Vertices[i], B = Vertices[(i + 1) % Vertices.size()], Edge = B - A;
			const float Denom = Cross(Delta, Edge);
			if(std::fabs(Denom) <= EPSILON)
				continue;
			const float Fraction = Cross(A - From, Edge) / Denom;
			const float AlongEdge = Cross(A - From, Delta) / Denom;
			if(Fraction >= 0 && Fraction <= 1 && AlongEdge >= 0 && AlongEdge <= 1 && Fraction < Best)
			{
				Best = Fraction;
				Tile = Quad.m_Tile;
				BestNormal = normalize(vec2(-Edge.y, Edge.x));
				if(dot(BestNormal, Delta) > 0)
					BestNormal = -BestNormal;
			}
		}
	}
	if(Tile)
	{
		if(pFraction)
			*pFraction = Best;
		if(pNormal)
			*pNormal = BestNormal;
	}
	return Tile;
}

bool CQmAxiomQuadCollision::FindHookAnchor(vec2 Pos, int *pQuadIndex, vec2 *pLocalPos) const
{
	CQuery Query(*this, Pos - vec2(1, 1), Pos + vec2(1, 1), MASK_SOLID);
	for(int Index = Query.Next(); Index >= 0; Index = Query.Next())
	{
		const auto &Quad = m_vQuads[Index];
		if(Quad.m_Tile != TILE_SOLID)
			continue;
		// 核心会将钩子坐标量化为整数，允许边缘量化误差。
		const auto Vertices = Polygon(Quad);
		bool Hit = PointInside(Pos, Vertices);
		for(vec2 Offset : {vec2(-0.75f, 0), vec2(0.75f, 0), vec2(0, -0.75f), vec2(0, 0.75f)})
			Hit = Hit || PointInside(Pos + Offset, Vertices);
		if(Hit)
		{
			const vec2 Pivot = Quad.m_aPoints[4];
			*pQuadIndex = Index;
			*pLocalPos = Rotate(Pos - Pivot - Quad.m_Position, -Quad.m_Angle);
			return true;
		}
	}
	return false;
}

bool CQmAxiomQuadCollision::HookAnchor(int QuadIndex, vec2 LocalPos, vec2 *pWorldPos) const
{
	if(QuadIndex < 0 || QuadIndex >= (int)m_vQuads.size())
		return false;
	const auto &Quad = m_vQuads[QuadIndex];
	if(!m_vBounds[QuadIndex].m_Mask || Quad.m_Tile != TILE_SOLID)
		return false;
	const vec2 Pivot = Quad.m_aPoints[4];
	const vec2 Pos = Pivot + Quad.m_Position + Rotate(LocalPos, Quad.m_Angle);
	if(Quad.m_Clipped && (Pos.x < Quad.m_ClipMin.x || Pos.x > Quad.m_ClipMax.x || Pos.y < Quad.m_ClipMin.y || Pos.y > Quad.m_ClipMax.y))
		return false;
	*pWorldPos = Pos;
	return true;
}
