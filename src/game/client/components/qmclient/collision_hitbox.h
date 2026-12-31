// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_COLLISION_HITBOX_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_COLLISION_HITBOX_H

#include "collision_hitbox_logic.h"
#include "solid_quad_batch.h"

#include <base/color.h>

#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/gamecore.h>
#include <game/map/map_load_task.h>

#include <algorithm>
#include <span>
#include <vector>

class CTile;
class CTeleTile;

// 碰撞体积类型枚举
enum ECollisionHitboxType
{
	HITBOX_NONE = 0,
	HITBOX_SOLID,
	HITBOX_FREEZE,
	HITBOX_DFREEZE,
	HITBOX_DEATH,
};

// 同一视口按 ID 筛选一次。三组只存绘制者，不限制可被锤中或勾住的目标。
class CQmHitboxView
{
	int m_Scope;
	int m_LocalId;
	int m_CounterpartId;
	std::span<const SSwitchers> m_Switchers;
	int m_SwitchTeam = 0;
	bool m_Super = false;

public:
	CScreenRect m_Screen;
	SQmCollisionHitboxVisibility m_Visibility;
	float m_Alpha;
	CClientIdSet m_Tees;
	CClientIdSet m_Hammers;
	CClientIdSet m_Hooks;
	float m_aPlayerAlpha[MAX_CLIENTS]{};

	CQmHitboxView(const CScreenRect &Screen, const SQmCollisionHitboxVisibility &Visibility, float Alpha, int Scope, int LocalId, int CounterpartId) :
		m_Scope(std::clamp(Scope, 0, 2)), m_LocalId(LocalId), m_CounterpartId(CounterpartId),
		m_Screen(Screen), m_Visibility(Visibility), m_Alpha(Alpha) {}

	// 借用本次绘制所在时间线的开关。拾取物闪烁和冻结特效的显示规则分别在各自绘制处判断。
	void SetSwitchers(std::span<const SSwitchers> Switchers, int Team, bool Super)
	{
		m_Switchers = Switchers;
		m_SwitchTeam = std::clamp(Team, 0, NUM_DDRACE_TEAMS - 1);
		m_Super = Super;
	}

	bool IsSwitchActive(int Number) const
	{
		return m_Super || Number <= 0 || static_cast<std::size_t>(Number) >= m_Switchers.size() || m_Switchers[Number].m_aStatus[m_SwitchTeam];
	}

	bool ShouldRenderClient(int Id) const
	{
		return Id >= 0 && Id < MAX_CLIENTS && (m_Scope == 2 || Id == m_LocalId || (m_Scope == 1 && Id == m_CounterpartId));
	}

	bool IsOnScreen(vec2 Position, float Margin) const
	{
		return Position.x >= m_Screen.m_TopLeft.x - Margin && Position.x <= m_Screen.m_BottomRight.x + Margin &&
		       Position.y >= m_Screen.m_TopLeft.y - Margin && Position.y <= m_Screen.m_BottomRight.y + Margin;
	}

	bool IsLineOnScreen(vec2 From, vec2 To, float Margin) const
	{
		return std::max(From.x, To.x) >= m_Screen.m_TopLeft.x - Margin && std::min(From.x, To.x) <= m_Screen.m_BottomRight.x + Margin &&
		       std::max(From.y, To.y) >= m_Screen.m_TopLeft.y - Margin && std::min(From.y, To.y) <= m_Screen.m_BottomRight.y + Margin;
	}

	template<typename TScene, typename TSnap, typename TClients, typename F>
	void CollectPlayers(const TScene &Scene, const TSnap &Snap, const TClients &aClients, F &&TeamAlpha)
	{
		const auto Add = [&](int Id, const CClientIdSet *pVisible) {
			AddPlayer(Id, Scene.Position(Id), m_Visibility.m_HammerAndHook && Scene.Character(Id).m_Cur.m_HookState > 0, TeamAlpha, pVisible);
		};
		if(m_Scope == 2 && Scene.HasRelations())
		{
			auto Playing = Scene.PlayingCharacters(aClients);
			CClientIdSet Visible;
			if(m_Visibility.m_TeeCircle || m_Visibility.m_TeeCheckPoints)
			{
				Visible = Scene.OnScreenCharacters(m_Screen.m_TopLeft, m_Screen.m_BottomRight);
				// 锤子的范围大于角色，钩线能从屏幕外穿入，只有单独画角色时才能提前裁掉屏外玩家。
				if(!m_Visibility.m_HammerAndHook)
					Playing &= Visible;
			}
			Playing.VisitSnapshot([&](int Id) { Add(Id, &Visible); });
			return;
		}

		// 只看本体或分身时按编号直接取一至两个角色。场景未发布时也能读取当前快照。
		CClientIdSet Candidates;
		if(m_Scope == 2)
			Candidates = CClientIdSet::All();
		else
		{
			Candidates.insert(m_LocalId);
			if(m_Scope == 1)
				Candidates.insert(m_CounterpartId);
		}
		Candidates.VisitSnapshot([&](int Id) {
			if(Snap.m_aCharacters[Id].m_Active && aClients[Id].m_Active && aClients[Id].m_Team >= 0)
				Add(Id, nullptr);
		});
	}

	template<typename F>
	void AddPlayer(int Id, vec2 Position, bool HookActive, F &&TeamAlpha, const CClientIdSet *pVisible = nullptr)
	{
		if(!ShouldRenderClient(Id))
			return;
		const bool Tee = (m_Visibility.m_TeeCircle || m_Visibility.m_TeeCheckPoints) && (pVisible ? pVisible->contains(Id) : m_Screen.Inside(Position));
		const bool Hammer = m_Visibility.m_HammerAndHook && IsOnScreen(Position, 128.0f);
		// 钩线可能从屏幕外穿入，拿到练习或观战视角的实际终点后再裁剪。
		const bool Hook = m_Visibility.m_HammerAndHook && HookActive;
		if(!Tee && !Hammer && !Hook)
			return;
		const float Alpha = m_Alpha * TeamAlpha(Id);
		if(Alpha <= 0.0f)
			return;
		m_aPlayerAlpha[Id] = Alpha;
		if(Tee)
			m_Tees.insert(Id);
		if(Hammer)
			m_Hammers.insert(Id);
		if(Hook)
			m_Hooks.insert(Id);
	}
};

// 每条边按原来的次序向两侧淡出。一块容纳一条最高分段数的圆形轮廓。
class CQmHitboxStrokes
{
	CQmSolidQuadBatch<2 * CQmHitboxCircleDirections::MAX_SEGMENTS> m_Batch;

public:
	void Flush(IGraphics &Graphics) { m_Batch.Flush(Graphics); }

	template<typename TEmitEdges>
	void Add(IGraphics &Graphics, ColorRGBA Color, float Feather, const TEmitEdges &EmitEdges)
	{
		const GL_SColor Center = IGraphics::NormalizeColor(Color);
		GL_SColor Fade = Center;
		Fade.a = 0;
		EmitEdges([&](vec2 From, vec2 To, vec2 FromNormal, vec2 ToNormal) {
			const vec2 FromOffset = FromNormal * Feather;
			const vec2 ToOffset = ToNormal * Feather;
			// 自由四边形的第 3、4 角在前端交换，紧凑顶点直接按周界写出。
			m_Batch.Add(Graphics, {{{From, Center}, {To, Center}, {To + ToOffset, Fade}, {From + FromOffset, Fade}}});
			m_Batch.Add(Graphics, {{{To, Center}, {From, Center}, {From - FromOffset, Fade}, {To - ToOffset, Fade}}});
		});
	}
};

class CCollisionHitbox : public CComponent
{
private:
	COptionalMapPreparation m_MapPreparation;
	CMapLoadTask PrepareMap();
	ivec2 m_MapDataSize;
	std::vector<int> m_vMapData;

	// 单位圆方向按分段数预计算并复用，避免每次绘制重复三角运算。
	CQmHitboxCircleDirections m_CircleDirections;
	CQmHitboxStrokes m_Strokes;
	float m_WorldUnitsPerPixel = 0.0f;

	float HitboxAlpha() const;
	bool HitboxModeEnabled() const;
	ColorRGBA FreezeColor(float Alpha) const;
	ColorRGBA TeeColor(int ClientId, float Alpha) const;
	ColorRGBA WeaponColor(float Alpha) const;
	void DrawLine(vec2 From, vec2 To, ColorRGBA Color);
	void DrawCross(vec2 Position, float Size, ColorRGBA Color);
	void DrawCircleOutline(vec2 Center, float Radius, ColorRGBA Color);
	void DrawBoxOutline(vec2 Center, float Radius, ColorRGBA Color);
	void DrawCapsuleOutline(vec2 From, vec2 To, float Radius, ColorRGBA Color);
	bool GetProjectileRenderPosition(const class CProjectileData &Projectile, bool IsOtherTeam, vec2 &Position, vec2 &PreviousPosition) const;

	void RenderTileHitboxes(const CQmHitboxView &View);
	void RenderTeeHitboxes(const CQmHitboxView &View);
	void RenderPickupHitboxes(const CQmHitboxView &View);
	void RenderWeaponHitboxes(const CQmHitboxView &View);
	void RenderHammerHitboxes(const CQmHitboxView &View);
	void RenderProjectileHitboxes(const CQmHitboxView &View);
	void RenderLaserHitboxes(const CQmHitboxView &View);
	void RenderHookHitboxes(const CQmHitboxView &View);

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnMapLoad() override;
	void OnRender() override;
};

#endif
