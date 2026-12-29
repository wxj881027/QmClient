/* 四边形碰撞改编自 Xyrion-0805/xyrionclient，规则源于 TeeworldsAxiom/teeworlds-Axiom。 */
#ifndef GAME_QM_AXIOM_QUAD_COLLISION_H
#define GAME_QM_AXIOM_QUAD_COLLISION_H

#include <base/vmath.h>

#include <game/mapitems.h>

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

class CLayers;

namespace qm_axiom
{
	int DisplayTile(const char *pName);
	std::array<int, 4> DrawOrder(int Tile);
	bool UseEntityColor(const CQuad &Quad);
	bool UsesClipping(const CMapItemGroup &Group, int ItemSize);

	// 显示和预测各持有自己的采样值，影子回放和预测回退不会改变对方的相位。
	class CQuadAnimation
	{
		struct CEnvelope
		{
			int m_Channels = 0;
			// 直接借用地图 item，随切图清空。上游把贝塞尔控制点交错存放。
			std::span<const CEnvPoint> m_Points;
			std::span<const CEnvPointBezier> m_Bezier;
			std::span<const CEnvPointBezier_upstream> m_Upstream;

			size_t Size() const { return m_Upstream.empty() ? m_Points.size() : m_Upstream.size(); }
			const CEnvPoint &Point(size_t i) const { return m_Upstream.empty() ? m_Points[i] : m_Upstream[i]; }
			const CEnvPointBezier &Bezier(size_t i) const { return m_Upstream.empty() ? m_Bezier[i] : m_Upstream[i].m_Bezier; }
		};
		struct CEnvelopeSample
		{
			int m_Envelope;
			int m_Offset;
			int m_Channels;
			bool m_Animated;
			std::array<float, 4> m_aValues;
		};
		std::vector<CEnvelope> m_vEnvelopes;
		std::vector<CEnvelopeSample> m_vEnvelopeSamples;
		double m_Time = 0;
		void EvalEnvelope(int Index, double Seconds, float *pValues, int Channels) const;

	public:
		using TSampleIndex = std::map<std::tuple<int, int, int>, int>;
		struct STracks
		{
			int m_Position;
			int m_Color;
		};
		struct SFrame
		{
			vec2 m_Offset;
			float m_Angle;
			std::array<float, 4> m_aColor;

			bool Visible() const;
			std::array<vec2, 4> Corners(const CQuad &Quad) const;
		};

		void Init(CLayers *pLayers);
		STracks Register(const CQuad &Quad, TSampleIndex &Samples);
		bool Animated(STracks Tracks) const;
		bool SetTime(double Seconds);
		SFrame Frame(STracks Tracks) const;
	};

	template<typename TGetOuts>
	const std::vector<vec2> *FindTeleCheckpointOuts(int Checkpoint, const TGetOuts &GetOuts)
	{
		// 快照给的是 int。地图只能存储一字节的传送编号，向下查找时从最大合法编号起步。
		constexpr int MAX_NUMBER = std::numeric_limits<decltype(CTeleTile::m_Number)>::max();
		for(int Number = std::min(Checkpoint, MAX_NUMBER); Number > 0; --Number)
		{
			const auto &vOuts = GetOuts(Number - 1);
			if(!vOuts.empty())
				return &vOuts;
		}
		return nullptr;
	}
}

// 由显式启用预测的碰撞实例持有；时间由调用方传入，支持回退与重放。
class CQmAxiomQuadCollision
{
	friend class CQmAxiomPenaltyArea;
	friend class CQmAxiomSolidSweep;

	enum
	{
		MASK_SOLID = 1,
		MASK_FREEZE = 2,
		MASK_DEATH = 4,
		MASK_TUNE = 8,
		MASK_OTHER = 16,
		MASK_PENALTY = MASK_FREEZE | MASK_DEATH,
		MASK_ALL = MASK_SOLID | MASK_PENALTY | MASK_TUNE | MASK_OTHER,
	};
	static int TileMask(int Tile);

	class CQuery
	{
		const CQmAxiomQuadCollision &m_Map;
		vec2 m_Min, m_Max;
		int m_Mask;
		std::array<int, 32> m_aIndices;
		int m_Count = 0;
		int m_Next = 0;

	public:
		CQuery(const CQmAxiomQuadCollision &Map, vec2 Min, vec2 Max, int Mask);
		int Next();
		bool CheckBoxWithin(vec2 Pos, vec2 HalfSize, uint64_t Revision, vec2 *pPush, vec2 *pNormal) const;
		bool Empty(uint64_t Revision) const { return m_Mask && !m_Count && Revision == m_Map.m_Revision; }
		int FirstTileWithin(vec2 Pos, int Mask, uint64_t Revision) const;
	};

public:
	void Init(CLayers *pLayers);
	void SetTime(double Seconds);
	int TileAt(vec2 Pos, bool SolidOnly = false) const;
	bool HasTile(vec2 Pos, int Tile) const;
	bool HasPenalty(vec2 Pos) const;
	bool HasSolidLayer() const { return (m_LayerMask & MASK_SOLID) != 0; }
	bool HasDeathLayer() const { return (m_LayerMask & MASK_DEATH) != 0; }
	bool HasPenaltyLayer() const { return (m_LayerMask & MASK_PENALTY) != 0; }
	bool HasDeathAtAny(std::span<const vec2> Points) const;
	// 只在本次调用内借用访问器，按地图顺序分发，允许嵌套只读查询。
	void VisitTilesAt(vec2 Pos, void (*pVisit)(const void *, int), const void *pUser) const;
	int TuneZoneAt(vec2 Pos) const;
	bool TestBox(vec2 Pos, vec2 HalfSize) const;
	bool Pushout(vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal) const;
	// 保留旧射线接口的状态输出。查询无需分配，候选过多时走完整的按序扫描。
	int IntersectLine(vec2 From, vec2 To, float *pFraction, vec2 *pNormal = nullptr, bool *pIncomplete = nullptr) const;
	bool FindHookAnchor(vec2 Pos, int *pQuadIndex, vec2 *pLocalPos) const;
	bool HookAnchor(int QuadIndex, vec2 LocalPos, vec2 *pWorldPos) const;

private:
	struct CCollisionQuad
	{
		std::array<vec2, 5> m_aPoints;
		int m_Tile;
		int m_TuneZone;
		bool m_Clipped;
		vec2 m_ClipMin;
		vec2 m_ClipMax;
		vec2 m_Position = vec2(0, 0);
		float m_Angle = 0;
		size_t m_VertexOffset;
		size_t m_AxisOffset;
		size_t m_NumVertices = 0;
		size_t m_NumAxes = 0;
		qm_axiom::CQuadAnimation::STracks m_Tracks;
		bool m_GeometryInitialized = false;
		bool m_Visible = false;
	};
	struct CAxis
	{
		vec2 m_Direction;
		float m_Min, m_Max;
	};
	struct CBounds
	{
		vec2 m_Min = vec2(0, 0);
		vec2 m_Max = vec2(0, 0);
		int m_Mask = 0;

		void Include(const CBounds &Other);
		bool Overlaps(vec2 Min, vec2 Max, int Mask) const;
	};
	struct CNode
	{
		CBounds m_Bounds;
		int m_Begin, m_End; // 叶节点引用的四边形序号范围。
		int m_Skip; // 按前序连续存储，未命中可直接跳过整棵子树。
	};
	int FirstTile(vec2 Pos, int Mask) const;
	bool UpdateQuad(int Index);
	void BuildTree(int Begin, int End);
	void RefitMovingTree();
	void RefreshLayerMask();
	std::span<const vec2> Polygon(const CCollisionQuad &Quad) const;
	bool Contains(const CCollisionQuad &Quad, vec2 Pos) const;
	static bool PointInside(vec2 Pos, std::span<const vec2> Vertices);
	void UpdateAxes(CCollisionQuad &Quad);
	bool BoxPushout(const CCollisionQuad &Quad, vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal) const;
	bool ResolveBox(vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal, const auto &Next) const;

	qm_axiom::CQuadAnimation m_Animation;
	std::vector<CCollisionQuad> m_vQuads;
	std::vector<vec2> m_vVertices;
	std::vector<CAxis> m_vAxes;
	// 小范围扫描只读紧凑的包围盒，进入精确判定后才读取原图和多边形。
	std::vector<CBounds> m_vBounds;
	std::vector<CNode> m_vNodes;
	std::vector<int> m_vOrder;
	int m_LayerMask = 0;
	int m_MovingBegin = 0;
	int m_MovingNodeBegin = 0;
	uint64_t m_Revision = 0;
};

// 箱体移动和离散采样共用一次候选查询。动画变化、反弹或浮点累积越界时退回单次查询。
class CQmAxiomSolidSweep
{
	vec2 m_HalfSize;
	uint64_t m_Revision;
	CQmAxiomQuadCollision::CQuery m_Solids;

public:
	CQmAxiomSolidSweep(const CQmAxiomQuadCollision &Map, vec2 From, vec2 To);
	CQmAxiomSolidSweep(const CQmAxiomQuadCollision &Map, vec2 Pos, vec2 Velocity, vec2 HalfSize);
	// 只保证查询范围内没有实体，范围外的点仍应正常判定。
	bool Empty() const { return m_Solids.Empty(m_Revision); }
	bool CheckPoint(vec2 Pos) const;
	bool TestBox(vec2 Pos) const { return m_Solids.CheckBoxWithin(Pos, m_HalfSize, m_Revision, nullptr, nullptr); }
	bool Pushout(vec2 Pos, vec2 *pPush, vec2 *pNormal) const { return m_Solids.CheckBoxWithin(Pos, m_HalfSize, m_Revision, pPush, pNormal); }
};

// 在同一组采样点内借用碰撞对象。禁用动态四边形时无需构建查询。
class CQmAxiomPenaltyArea
{
	const CQmAxiomQuadCollision *m_pMap;
	vec2 m_Center;
	float m_Radius;
	std::optional<CQmAxiomQuadCollision::CQuery> m_Query;
	uint64_t m_Revision = 0;
	bool CheckPoint(vec2 Pos);

public:
	CQmAxiomPenaltyArea(const CQmAxiomQuadCollision *pMap, vec2 Center, float Radius) :
		m_pMap(pMap), m_Center(Center), m_Radius(Radius) {}
	bool HasPenalty(vec2 Pos) { return m_pMap && m_pMap->HasPenaltyLayer() && CheckPoint(Pos); }
};

#endif
