/* 四边形碰撞改编自 Xyrion-0805/xyrionclient，规则源于 TeeworldsAxiom/teeworlds-Axiom。 */
#ifndef GAME_QM_AXIOM_QUAD_COLLISION_H
#define GAME_QM_AXIOM_QUAD_COLLISION_H

#include <base/vmath.h>

#include <game/mapitems.h>

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <tuple>
#include <unordered_map>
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
public:
	void Init(CLayers *pLayers);
	void SetTime(double Seconds);
	int TileAt(vec2 Pos, bool SolidOnly = false) const;
	bool HasTile(vec2 Pos, int Tile) const;
	bool HasPenalty(vec2 Pos) const;
	std::vector<int> TilesAt(vec2 Pos) const;
	int TuneZoneAt(vec2 Pos) const;
	bool TestBox(vec2 Pos, vec2 HalfSize) const;
	bool Pushout(vec2 Pos, vec2 HalfSize, vec2 *pPush, vec2 *pNormal) const;
	// pIncomplete 非空时，报告索引查询是否因分配失败而未完成；为真时返回值
	// 只覆盖常规瓦片，不能当成「没有四边形」。点的查询仍按降级处理。
	int IntersectLine(vec2 From, vec2 To, float *pFraction, vec2 *pNormal = nullptr, bool *pIncomplete = nullptr) const;
	bool FindHookAnchor(vec2 Pos, int *pQuadIndex, vec2 *pLocalPos) const;
	bool HookAnchor(int QuadIndex, vec2 LocalPos, vec2 *pWorldPos) const;

private:
	struct CCollisionQuad
	{
		CQuad m_Quad;
		int m_Tile;
		bool m_Clipped;
		vec2 m_ClipMin;
		vec2 m_ClipMax;
		vec2 m_Position = vec2(0, 0);
		float m_Angle = 0;
		bool m_Active = false;
		vec2 m_Min = vec2(0, 0);
		vec2 m_Max = vec2(0, 0);
		std::vector<vec2> m_vPolygon;
		std::vector<vec2> m_vClipScratch;
		qm_axiom::CQuadAnimation::STracks m_Tracks;
		bool m_GeometryInitialized = false;
		bool m_Visible = false;
		bool m_Indexed = false;
		bool m_Large = false;
		int m_MinCellX = 0, m_MinCellY = 0;
		int m_MaxCellX = 0, m_MaxCellY = 0;
	};
	void UpdateQuad(int Index);
	void UpdateQuadIndex(int Index);
	// 返回 false 表示索引因分配失败而不完整，vIndices 已清空。
	bool QueryBox(vec2 Min, vec2 Max, std::vector<int> &vIndices) const;
	const std::vector<int> &QueryPoint(vec2 Pos, std::vector<int> &vFallback) const;
	static bool BoundsOverlap(const CCollisionQuad &Quad, vec2 Min, vec2 Max);
	static bool Contains(const CCollisionQuad &Quad, vec2 Pos);
	static bool PointInside(vec2 Pos, const std::vector<vec2> &vPolygon);
	static bool BoxPushout(vec2 Pos, vec2 HalfSize, const std::vector<vec2> &vPolygon, vec2 *pPush, vec2 *pNormal);

	qm_axiom::CQuadAnimation m_Animation;
	std::vector<CCollisionQuad> m_vQuads;
	std::vector<int> m_vAnimatedQuads;
	std::unordered_map<uint64_t, std::vector<int>> m_Grid;
	std::vector<int> m_vLargeQuads;
};

#endif
