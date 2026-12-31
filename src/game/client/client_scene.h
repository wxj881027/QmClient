#ifndef GAME_CLIENT_CLIENT_SCENE_H
#define GAME_CLIENT_CLIENT_SCENE_H

#include "client_scene_time.h"
#include "ordered_spatial_index.h"
#include "prediction/pose_history.h"

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client_id_set.h>
#include <game/gamecore.h>
#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>

struct SSceneGhost
{
	vec2 m_Position{};
	float m_Alpha = 0.0f;
	bool m_Circle = false;
	bool m_Swapped = false;
};

// 按客户端 ID 升序发布。渲染只读取值与编号，不能带出快照指针、皮肤或预测世界。
class CClientScene
{
public:
	class CIds
	{
		static_assert(MAX_CLIENTS <= 256);
		std::array<uint8_t, MAX_CLIENTS> m_aIds{};
		CClientIdSet m_Members;
		int m_Count = 0;

	public:
		const uint8_t *begin() const { return m_aIds.data(); }
		const uint8_t *end() const { return begin() + m_Count; }
		bool Empty() const { return m_Count == 0; }
		const auto &Members() const { return m_Members; }
		int Size() const { return m_Count; }
		bool Contains(int Id) const { return m_Members.contains(Id); }

		// 单机与分身的处理顺序仍为 ID 升序。切换连接时两个槽可以临时指向同一角色。
		void SelectLocal(const CIds &All, int Main, int Dummy)
		{
			Clear();
			if(Dummy < Main)
				std::swap(Main, Dummy);
			if(All.Contains(Main))
				Add(Main);
			if(Dummy != Main && All.Contains(Dummy))
				Add(Dummy);
		}

		static const CIds &All()
		{
			static const CIds s_All = [] {
				CIds Result;
				for(int Id = 0; Id < MAX_CLIENTS; ++Id)
					Result.Add(Id);
				return Result;
			}();
			return s_All;
		}

		// 只有练习本体和分身可能在服务器快照之外。插入时保留编号顺序和唯一性。
		void Insert(int Id)
		{
			if(Id < 0 || Id >= MAX_CLIENTS || Contains(Id))
				return;
			auto *const pEnd = m_aIds.data() + m_Count;
			auto *const pSlot = std::lower_bound(m_aIds.data(), pEnd, Id);
			std::move_backward(pSlot, pEnd, pEnd + 1);
			*pSlot = static_cast<uint8_t>(Id);
			++m_Count;
			m_Members.insert(Id);
		}

		void Remove(int Id)
		{
			if(!Contains(Id))
				return;
			auto *const pEnd = m_aIds.data() + m_Count;
			auto *const pSlot = std::lower_bound(m_aIds.data(), pEnd, Id);
			std::move(pSlot + 1, pEnd, pSlot);
			--m_Count;
			m_Members.erase(Id);
		}

		void Clear()
		{
			m_Count = 0;
			m_Members.clear();
		}

		void Add(int Id)
		{
			m_aIds[m_Count++] = static_cast<uint8_t>(Id);
			m_Members.insert(Id);
		}
	};

	// 服务器快照、回放跳转和分身换视角都重新发布，不能只比较游戏 tick。
	void Invalidate()
	{
		++m_Revision;
		++m_TeamRevision;
		m_Ready.reset();
		m_FromPrediction.reset();
		m_HasRelations = false;
		m_SidesReady = false;
		m_WeaponOwner = -1;
		m_OtherTeams.clear();
		m_ServerMotionReady.reset();
		m_RenderTravelReady.reset();
		m_VelocityReady.reset();
		m_Players.Clear();
		m_Active.Clear();
		m_Characters.Clear();
		m_Frozen.Clear();
		m_aParticipants = {-1, -1};
		m_Spectators.Clear();
		m_NumPracticeOverrides = 0;
		m_Interpolated.Clear();
		BeginFrame();
	}

	template<typename TSnap, typename TClients>
	void Publish(const TSnap &Snap, const TClients &aClients, const CTeamsCore &Teams)
	{
		if(m_HasRelations)
			Invalidate();
		++m_TeamRevision;
		const int Reference = TeamReference(Snap);
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			if(OtherTeam(Reference, Id, Teams, [&](int Player) { return aClients[Player].m_Solo; }))
				m_OtherTeams.insert(Id);
			if(aClients[Id].m_Active)
				m_Active.Add(Id);
			if(Snap.m_apPlayerInfos[Id])
				m_Players.Add(Id);
			if(Snap.m_aCharacters[Id].m_Active)
			{
				m_Characters.Add(Id);
				const auto &Character = Snap.m_aCharacters[Id];
				if((Character.m_HasExtendedData || Character.m_HasExtendedDisplayInfo) && Character.m_ExtendedData.m_FreezeEnd != 0)
					m_Frozen.Add(Id);
				if(Snap.m_apPlayerInfos[Id] && Snap.m_apPrevPlayerInfos[Id])
					m_Interpolated.Add(Id);
			}
		}
		m_HasRelations = true;
		m_VisibleReady = false;
		m_SidesReady = false;
		m_WeaponOwner = -1;
	}

	template<typename TSnap>
	static int TeamReference(const TSnap &Snap)
	{
		if(Snap.m_LocalClientId < 0)
			return -1;
		return Snap.m_SpecInfo.m_Active ? Snap.m_SpecInfo.m_SpectatorId : Snap.m_LocalClientId;
	}

	template<typename FSolo>
	static bool OtherTeam(int Reference, int Id, const CTeamsCore &Teams, FSolo &&Solo)
	{
		if(Reference < 0 || Reference >= MAX_CLIENTS || Id < 0 || Id >= MAX_CLIENTS || Id == Reference)
			return false;
		// 跟随视角采用目标的 solo 状态，solo 优先于超级队伍。
		return Solo(Reference) || Solo(Id) || !Teams.SameTeam(Reference, Id);
	}

	// 队伍消息可以在两次快照之间到达，不能等下一帧快照才改变透明度。
	template<typename TSnap, typename TClients>
	void RefreshTeams(const TSnap &Snap, const TClients &aClients, const CTeamsCore &Teams)
	{
		if(!m_HasRelations)
			return;
		++m_TeamRevision;
		m_WeaponOwner = -1;
		const int Reference = TeamReference(Snap);
		m_OtherTeams.clear();
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			if(OtherTeam(Reference, Id, Teams, [&](int Player) { return aClients[Player].m_Solo; }))
				m_OtherTeams.insert(Id);
	}

	bool HasRelations() const { return m_HasRelations; }
	bool OtherTeam(int Id) const { return m_OtherTeams.contains(Id); }

	struct SPredictionFilter
	{
		CClientIdSet m_CheckCharacters;
		bool m_CheckProjectiles;
	};
	SPredictionFilter PredictionFilter(const CClientIdSet &Registered, bool Practice) const
	{
		// 练习的独立 solo 状态和未发布的快照必须逐人复核。其余只复查异队和因钩联留存的旧角色。
		if(Practice || !m_HasRelations)
			return {Registered, true};
		const auto Confirmed = m_Characters.Members().Without(m_OtherTeams);
		// 发射者可能不在当前镜头内，弹体只能按完整队伍关系判断。
		return {Registered.Without(Confirmed), !m_OtherTeams.empty()};
	}

	// 两个完整状态只在来源变化时发布。高频位置单独连续存放，空间查询无需跨过皮肤与物理核心。
	struct SCharacter
	{
		CNetObj_Character m_Prev{};
		CNetObj_Character m_Cur{};
		bool m_IsPredicted = false;
		bool m_IsPredictedLocal = false;
		bool m_PredictedDead = false;
		bool m_Ahead = false;
		bool m_UsesQpi = false;
		float m_ReleaseIntra = -1.0f;
		CClientSceneTime::SPhase m_LastRelease{-1.0f, false};
		int m_PoseTick = -1;
		float m_PoseIntra = 0.0f;
		int m_AheadTuneZone = -1;
		int m_RescueWeapon = -1;
		SSceneCharacterEffects m_AheadEffects;

		// 仅覆盖已由服务器确认的计时冻。深冻、活冻和无敌各自保留原来的显示规则。
		void PublishRescue(int ConfirmedEnd, int PredictedEnd, int Weapon)
		{
			if(m_UsesQpi && !m_IsPredictedLocal && !m_PredictedDead && ConfirmedEnd > 0 && PredictedEnd == 0 && Weapon >= 0 && Weapon < NUM_WEAPONS)
				m_RescueWeapon = Weapon;
		}

		template<typename TCore>
		SSceneCharacterEffects Effects(const TCore &Core) const
		{
			return m_Ahead ? m_AheadEffects : SSceneCharacterEffects::Capture(Core);
		}
	};
	enum class ESource
	{
		SNAPSHOT,
		PREDICTED_LOCAL,
		PREDICTED_REMOTE,
	};

	const SCharacter &Character(int Id) const { return m_aFrames[Id]; }
	std::chrono::nanoseconds PresentationTime() const { return m_PresentationTime; }
	const CClientSceneTime &Time() const { return m_Time; }
	const CSceneAnimationTime &Animation() const { return m_Animation; }
	void ResetAnimation() { m_Animation = {}; }
	void BeginPresentation(uint64_t SpectatorRevision, int64_t WallNs, float Speed, std::optional<int64_t> VideoNs)
	{
		BeginFrame(SpectatorRevision, std::chrono::nanoseconds(WallNs));
		m_Animation.Publish(WallNs, Speed, VideoNs);
	}
	void PublishTime(const CClientSceneTime::SSample &Sample, float Lead) { m_Time.Publish(Sample, Lead); }
	void ResetTime() { m_Time = {}; }
	CClientSceneTime::SPhase Phase(int Id) const
	{
		const auto &Frame = m_aFrames[Id];
		if(Frame.m_ReleaseIntra >= 0.0f)
			return {Frame.m_ReleaseIntra, Frame.m_Ahead};
		return m_Time.Phase(Frame.m_UsesQpi);
	}
	void PublishQpi(int Id, bool UsesQpi, const CClientSceneTime::SPhase *pRelease)
	{
		auto &Frame = m_aFrames[Id];
		if(Frame.m_UsesQpi && !UsesQpi)
			m_VelocityReady.reset(Id);
		Frame.m_UsesQpi = UsesQpi;
		Frame.m_ReleaseIntra = pRelease ? pRelease->m_Intra : -1.0f;
		// 分身松钩后按自己的节奏逐拍回归。暂停时保留最近的挥锤相位。
		if(!Frame.m_IsPredictedLocal || !pRelease)
			Frame.m_LastRelease.m_Intra = -1.0f;
		else if(!m_Time.Paused() || Frame.m_LastRelease.m_Intra < 0.0f)
			Frame.m_LastRelease = *pRelease;
	}

	CClientSceneTime::SAttack Attack(int Id, int StartTick) const
	{
		if(Id < 0 || Id >= MAX_CLIENTS || !m_aFrames[Id].m_IsPredictedLocal)
			return m_Time.Attack(StartTick, false, false);
		const auto &Frame = m_aFrames[Id];
		if(Frame.m_ReleaseIntra >= 0.0f)
			return m_Time.Attack(StartTick, true, Phase(Id), Frame.m_LastRelease);
		return m_Time.Attack(StartTick, true, Frame.m_UsesQpi);
	}

	// 冻结回退只改变角色动作。武器发射、事件和弹道继续使用原来的物理时钟。
	float MotionIntra(int Id) const
	{
		const auto &Frame = Character(Id);
		return Frame.m_PoseTick >= 0 ? Frame.m_PoseIntra : Phase(Id).m_Intra;
	}
	// 飞行接续速度已按显示时刻插值，单位为每拍位移，与 RenderVelocity 一致。
	void PublishFlightVelocity(int Id, float Intra, vec2 Velocity)
	{
		m_aVelocities[Id] = {Velocity, Intra};
		m_VelocityReady.set(Id);
	}

	// 镜头、玩家和拖尾共享本帧发布的速度。没有接续时缓存首次取样，
	// 其他视角查询不同的时刻只读取核心，不覆盖本帧的样本。
	vec2 RenderVelocity(int Id, float Intra) const
	{
		auto &Sample = m_aVelocities[Id];
		const bool Ready = m_VelocityReady[Id];
		if(Ready && Sample.m_Intra == Intra)
			return Sample.m_Velocity;
		const auto &Frame = Character(Id);
		const vec2 Velocity = mix(vec2(Frame.m_Prev.m_VelX, Frame.m_Prev.m_VelY), vec2(Frame.m_Cur.m_VelX, Frame.m_Cur.m_VelY), Intra) / 256.0f;
		if(!Ready)
		{
			Sample = {Velocity, Intra};
			m_VelocityReady.set(Id);
		}
		return Velocity;
	}

	vec2 CameraVelocity(int Id, vec2 RegularVelocity) const
	{
		if(!m_Characters.Contains(Id))
			return RegularVelocity;
		const auto &Frame = Character(Id);
		return Frame.m_IsPredictedLocal && (Frame.m_UsesQpi || Frame.m_PoseTick >= 0) ? RenderVelocity(Id, MotionIntra(Id)) : RegularVelocity;
	}

	bool UsesQpi(int Owner) const { return m_Characters.Contains(Owner) && m_aFrames[Owner].m_UsesQpi; }
	CClientSceneTime::SPhase ItemPhase(int Owner) const { return m_Characters.Contains(Owner) ? Phase(Owner) : m_Time.Phase(false); }

	template<typename TProjectile>
	float ProjectileTime(const TProjectile &Projectile, bool OtherTeam) const
	{
		return m_Time.Projectile(Projectile.m_StartTick, ItemPhase(Projectile.m_ExtraInfo ? Projectile.m_Owner : -1), OtherTeam);
	}
	const vec2 &Position(int Id) const { return m_aPositions[Id]; }
	const auto &Positions() const { return m_aPositions; }

	// 正常情况下所有视图直接读取 Position。交换残影、显示服务器对照时，
	// 单独发布绘制坐标，不改变空间索引、瞄准、预测或物理里的角色位置。
	void PublishImages(int Id, vec2 Body, SSceneGhost Ghost)
	{
		m_aImages[Id] = {Body, Ghost};
		m_ImagesReady.set(Id);
	}

	vec2 BodyPosition(int Id) const { return m_ImagesReady[Id] ? m_aImages[Id].m_Body : Position(Id); }
	const SSceneGhost *Ghost(int Id) const
	{
		return m_ImagesReady[Id] && m_aImages[Id].m_Ghost.m_Alpha > 0.0f ? &m_aImages[Id].m_Ghost : nullptr;
	}

	vec2 HookTargetPosition(int Id, bool LocalHook, int Owner = -1) const
	{
		const vec2 Target = Position(Id);
		if(LocalHook && m_ImagesReady[Id])
		{
			const auto &Images = m_aImages[Id];
			// 仅显示服务器对照残影时，正身仍沿用预测位置，首次挂钩也要走完飞行段。
			if(Images.m_Ghost.m_Swapped)
				return Images.m_Ghost.m_Alpha > 0.0f ? Images.m_Ghost.m_Position : Images.m_Body;
			if(Images.m_Body != Target)
				return Images.m_Body;
		}
		if(!m_Bodies.Contains(Owner) || !m_Bodies.Contains(Id))
			return Target;
		const auto &Source = Character(Owner);
		const auto &Other = Character(Id);
		if(!Source.m_UsesQpi || !Other.m_UsesQpi || !Source.m_Ahead || !Other.m_Ahead ||
			!Source.m_IsPredictedLocal || !Other.m_IsPredictedLocal ||
			Source.m_Prev.m_HookState != HOOK_FLYING || Source.m_Prev.m_HookedPlayer >= 0 ||
			Source.m_Cur.m_HookState != HOOK_GRABBED || Source.m_Cur.m_HookedPlayer != Id)
			return Target;

		// 只补齐飞行钩进入挂人预览的最后一段。以移动中的目标为参照，
		// 提交边界前抵达目标。直接挂人、持续牵引和已提交的挂钩都立即贴合。
		const float Remaining = std::max(0.0f, 1.0f - m_Time.Phase(false).m_Intra);
		const float Duration = Remaining + MotionIntra(Owner);
		if(Duration <= 0.0f)
			return Target;
		const vec2 Relative = vec2(Source.m_Prev.m_HookX, Source.m_Prev.m_HookY) - vec2(Other.m_Prev.m_X, Other.m_Prev.m_Y);
		return Target + Relative * (Remaining / Duration);
	}

	// 服务器的落点与预测、旁观和练习世界无关。所有查看同一时刻的镜头共享结果。
	template<typename TCharacter>
	vec2 ServerPosition(int Id, const TCharacter &Snap, float Intra) const
	{
		auto &Sample = m_aServerPositions[Id];
		if(!m_ServerPositionReady[Id] || Intra != Sample.m_Intra)
		{
			Sample.m_Intra = Intra;
			Sample.m_Position = mix(vec2(Snap.m_Prev.m_X, Snap.m_Prev.m_Y), vec2(Snap.m_Cur.m_X, Snap.m_Cur.m_Y), Intra);
			m_ServerPositionReady.set(Id, m_HasRelations);
		}
		return Sample.m_Position;
	}

	struct SMotion
	{
		float m_Travel;
		float m_MaxSpeed;
	};

	template<typename TCharacter>
	SMotion ServerMotion(int Id, const TCharacter &Snap) const
	{
		auto &Motion = m_aServerMotion[Id];
		if(!m_ServerMotionReady[Id])
		{
			Motion.m_Travel = distance(vec2(Snap.m_Prev.m_X, Snap.m_Prev.m_Y), vec2(Snap.m_Cur.m_X, Snap.m_Cur.m_Y));
			Motion.m_MaxSpeed = std::max(length(vec2(Snap.m_Prev.m_VelX, Snap.m_Prev.m_VelY)), length(vec2(Snap.m_Cur.m_VelX, Snap.m_Cur.m_VelY))) / 256.0f;
			m_ServerMotionReady.set(Id, m_HasRelations);
		}
		return Motion;
	}

	// 预测、练习或旁观来源重发时，位移才需要重新计算。瞬时速度仍使用当帧的插值。
	float RenderTravel(int Id) const
	{
		if(!m_RenderTravelReady[Id])
		{
			const auto &Frame = Character(Id);
			m_aRenderTravel[Id] = distance(vec2(Frame.m_Prev.m_X, Frame.m_Prev.m_Y), vec2(Frame.m_Cur.m_X, Frame.m_Cur.m_Y));
			m_RenderTravelReady.set(Id);
		}
		return m_aRenderTravel[Id];
	}

	void ResetCharacter(int Id)
	{
		m_RenderTravelReady.reset(Id);
		m_VelocityReady.reset(Id);
		m_ServerPositionReady.reset(Id);
		m_ImagesReady.reset(Id);
		m_ServerMotionReady.reset(Id);
		m_Ready.reset(Id);
		m_FromPrediction.reset(Id);
		auto &Frame = m_aFrames[Id];
		Frame = {};
		Frame.m_Prev.m_Tick = Frame.m_Cur.m_Tick = -1;
		m_aPositions[Id] = vec2(0, 0);
		SetSpectator(Id, vec2(0, 0), false);
		m_IndexReady = false;
		m_VisibleReady = false;
	}

	// 同一个游戏 tick 也可能重算输入或发生校正。只丢弃用过预测核心的发布结果。
	void InvalidatePredictions()
	{
		m_Ready &= ~m_FromPrediction;
		m_VelocityReady &= ~m_FromPrediction;
		m_FromPrediction.reset();
	}

	void DiscardPredictionView()
	{
		m_Ready.reset();
		m_VelocityReady.reset();
		m_FromPrediction.reset();
		for(auto &Frame : m_aFrames)
		{
			Frame.m_IsPredicted = Frame.m_IsPredictedLocal = Frame.m_PredictedDead = Frame.m_Ahead = Frame.m_UsesQpi = false;
			Frame.m_ReleaseIntra = -1.0f;
			Frame.m_LastRelease.m_Intra = -1.0f;
			Frame.m_PoseTick = -1;
			Frame.m_AheadTuneZone = Frame.m_RescueWeapon = -1;
		}
	}

	template<typename TSnap, typename TPrev, typename TCurrent, typename F>
	SCharacter &PrepareCharacter(int Id, ESource Source, bool Transient, const TSnap &Snap, const TPrev &Previous, const TCurrent &Current, F &&Initialize, const CNetObj_CharacterCore *pAhead = nullptr, const CPoseHistory::SPair &Pose = {})
	{
		auto &Frame = m_aFrames[Id];
		const bool Predicted = Source != ESource::SNAPSHOT;
		const bool Local = Source == ESource::PREDICTED_LOCAL;
		const bool Ahead = Predicted && pAhead;
		const int PoseTick = Predicted && !Ahead && Pose ? Pose.m_Tick : -1;
		m_VelocityReady.reset(Id);
		if(Transient || !m_Ready[Id] || Frame.m_PoseTick != PoseTick || Frame.m_IsPredicted != Predicted || Frame.m_IsPredictedLocal != Local || Frame.m_Ahead != Ahead)
		{
			m_Ready.reset(Id);
			m_RenderTravelReady.reset(Id);
			Initialize(Frame);
			if(Predicted)
			{
				if(PoseTick >= 0)
				{
					// 同一对端点可以跨渲染帧和视图使用。保留快照的时间戳和武器信息。
					const int PrevTick = Frame.m_Prev.m_Tick;
					const int CurTick = Frame.m_Cur.m_Tick;
					static_cast<CNetObj_CharacterCore &>(Frame.m_Prev) = *Pose.m_pPrev;
					static_cast<CNetObj_CharacterCore &>(Frame.m_Cur) = *Pose.m_pCur;
					Frame.m_Prev.m_Tick = PrevTick;
					Frame.m_Cur.m_Tick = CurTick;
				}
				else if(Ahead)
				{
					Current.Write(&Frame.m_Prev);
					static_cast<CNetObj_CharacterCore &>(Frame.m_Cur) = *pAhead;
				}
				else
				{
					Current.Write(&Frame.m_Cur);
					Previous.Write(&Frame.m_Prev);
				}
				if(!Local)
				{
					Frame.m_Prev.m_Angle = Snap.m_Prev.m_Angle;
					Frame.m_Cur.m_Angle = Snap.m_Cur.m_Angle;
				}
			}
			Frame.m_IsPredicted = Predicted;
			Frame.m_IsPredictedLocal = Local;
			Frame.m_Ahead = Ahead;
			Frame.m_PoseTick = PoseTick;
			m_FromPrediction.set(Id, Predicted);
			m_Ready.set(Id, !Transient);
		}
		else if(Local)
		{
			// 武器预测的开关可以在两次模拟之间改变，每帧从原始值决定是否覆盖。
			Frame.m_Cur.m_Weapon = Snap.m_Cur.m_Weapon;
			Frame.m_Cur.m_AttackTick = Snap.m_Cur.m_AttackTick;
		}
		Frame.m_PredictedDead = false;
		Frame.m_PoseIntra = Pose.m_Intra;
		Frame.m_UsesQpi = false;
		Frame.m_ReleaseIntra = -1.0f;
		Frame.m_AheadTuneZone = Frame.m_RescueWeapon = -1;
		return Frame;
	}

	// 渲染视角可以比服务器多出练习角色。预测死亡状态也可能在两个快照之间变化。
	void BeginFrame(uint64_t SpectatorRevision = 0, std::chrono::nanoseconds PresentationTime = {})
	{
		m_PresentationTime = PresentationTime;
		++m_Frame;
		// 观战缓冲可能在两次网络快照之间切换历史帧，进入和退出同样要重发完整角色。
		if(SpectatorRevision != m_SpectatorRevision)
		{
			m_SpectatorRevision = SpectatorRevision;
			m_Ready.reset();
			m_FromPrediction.reset();
		}
		m_ServerPositionReady.reset();
		m_ImagesReady.reset();
		m_VelocityReady.reset();
		m_IndexReady = false;
		m_VisibleReady = false;
		m_Live.Clear();
		m_Bodies.Clear();
		m_Hooks.Clear();
	}

	// 本拍是否有轮廓与最后一次旁观坐标是两个独立条件。多目标跟随仍可读取
	// 没有新轮廓的旁观者坐标，绘制与 HUD 则必须先查询本拍成员。
	vec2 SpectatorPosition(int Id) const { return m_aSpectatorPositions[Id]; }

	void SetSpectator(int Id, vec2 Position, bool Present)
	{
		m_aSpectatorPositions[Id] = Position;
		if(Present)
			m_Spectators.Insert(Id);
		else
			m_Spectators.Remove(Id);
	}

	// 练习只覆盖主号、分身本帧的轮廓。切回服务器或同拍解除旁观时还原原快照。
	void RestorePracticeSpectators()
	{
		while(m_NumPracticeOverrides > 0)
		{
			const auto &Saved = m_aPracticeOverrides[--m_NumPracticeOverrides];
			SetSpectator(Saved.m_Id, Saved.m_Position, Saved.m_Present);
		}
	}

	void PublishPracticeSpectator(int Id, bool Hidden, vec2 Position)
	{
		const bool Present = m_Spectators.Contains(Id);
		if((!Hidden && !Present) || m_NumPracticeOverrides >= m_aPracticeOverrides.size())
			return;
		m_aPracticeOverrides[m_NumPracticeOverrides++] = {Id, Present, SpectatorPosition(Id)};
		if(Hidden)
		{
			SetSpectator(Id, Position, true);
			m_aFrames[Id].m_PredictedDead = true;
		}
		else
			m_Spectators.Remove(Id);
	}

	void PublishPosition(int Id, vec2 Position, bool Practice)
	{
		m_aPositions[Id] = Position;
		m_IndexReady = false;
		m_VisibleReady = false;
		m_ImagesReady.reset(Id);
		const auto &Frame = m_aFrames[Id];
		const bool Live = m_Interpolated.Contains(Id) && !Frame.m_PredictedDead;
		if(Live)
			m_Live.Add(Id);
		if(Live || (Practice && !Frame.m_PredictedDead))
		{
			m_Bodies.Add(Id);
			if(Frame.m_Cur.m_HookState > 0)
				m_Hooks.Add(Id);
		}
	}

	// 快照间的 0.7 换队消息会先更新红蓝阵营。玩法队伍与旁观目标的关系仍由 RefreshTeams 管理。
	void InvalidatePlayerSides()
	{
		m_SidesReady = false;
		m_WeaponOwner = -1;
		++m_TeamRevision;
	}

	// 体积显示与弹道要求当前角色和客户端均有效，不要求上一拍有玩家信息。
	template<typename TClients>
	const CClientIdSet &PlayingCharacters(const TClients &aClients) const
	{
		PrepareSides(aClients);
		return m_Playing;
	}

	// 方位指示按红蓝阵营和当前玩家信息筛选，/spec 标记与旁观队伍各自判断。
	struct SSide
	{
		CClientIdSet m_Members;
		CClientIdSet m_Frozen;
	};

	template<typename TClients>
	SSide TeamCharacters(int Team, const TClients &aClients) const
	{
		if(Team < TEAM_SPECTATORS || Team > TEAM_BLUE)
			return {};
		PrepareSides(aClients);
		return m_aSides[Team - TEAM_SPECTATORS];
	}

	// 命中资格只随场景、队伍或发射者变化。存编号而不存坐标，反弹从哪一段开始允许命中自己由轨迹决定。
	template<typename TClients>
	const CIds &WeaponTargets(int Owner, const TClients &aClients, const CTeamsCore &Teams, bool CanHitOthers) const
	{
		if(Owner == m_WeaponOwner && m_WeaponOwner >= 0 && m_WeaponOthers == CanHitOthers)
			return m_WeaponTargets;
		m_WeaponTargets.Clear();
		if(Owner < 0 || Owner >= MAX_CLIENTS)
		{
			m_WeaponOwner = -1;
			return m_WeaponTargets;
		}
		const auto &Shooter = aClients[Owner];
		const auto &Playing = PlayingCharacters(aClients);
		const auto Consider = [&](int Id) {
			const auto &Target = aClients[Id];
			if(Target.m_Super || Shooter.m_Super || (!Target.m_Solo && !Shooter.m_Solo && Teams.SameTeam(Id, Owner)))
				m_WeaponTargets.Add(Id);
		};
		if(CanHitOthers)
			Playing.VisitSnapshot(Consider);
		else if(Playing.contains(Owner))
			Consider(Owner);
		m_WeaponOthers = CanHitOthers;
		m_WeaponOwner = Owner;
		return m_WeaponTargets;
	}

	// 只在有调用方需要时检查中心点。主视图和小窗各按原始边界判断，不对含边界的浮点比较做量化。
	CClientIdSet OnScreenCharacters(vec2 TopLeft, vec2 BottomRight) const
	{
		if(!m_VisibleReady || m_ScreenTopLeft != TopLeft || m_ScreenBottomRight != BottomRight)
		{
			m_Visible.clear();
			for(const int Id : m_Characters)
			{
				const vec2 Pos = Position(Id);
				if(in_range(Pos.x, TopLeft.x, BottomRight.x) && in_range(Pos.y, TopLeft.y, BottomRight.y))
					m_Visible.insert(Id);
			}
			m_ScreenTopLeft = TopLeft;
			m_ScreenBottomRight = BottomRight;
			m_VisibleReady = true;
		}
		return m_Visible;
	}

	// 只在有空间查询的视角按需建表。背景粒子推力和武器轨迹共享同一次构建。
	template<typename F>
	void VisitNearby(vec2 From, vec2 To, float Radius, F &&Accept) const
	{
		if(m_Active.Size() >= MIN_INDEX_PLAYERS)
		{
			if(!m_IndexReady)
			{
				m_Index.Reset();
				for(const int Id : m_Active)
					m_Index.Insert(Id, m_aPositions[Id]);
				m_IndexReady = true;
			}
			if(m_Index.Visit(From, To, Radius, 0, Accept))
				return;
		}
		for(const int Id : m_Active)
			Accept(Id);
	}

	// 单人或同队目标很少时无需为了弹道给全服玩家建索引。
	template<typename F>
	void VisitNearbyTargets(const CIds &Targets, vec2 From, vec2 To, float Radius, F &&Accept) const
	{
		if(Targets.Size() < MIN_INDEX_PLAYERS)
		{
			for(const int Id : Targets)
				Accept(Id);
			return;
		}
		VisitNearby(From, To, Radius, [&](int Id) {
			if(Targets.Contains(Id))
				Accept(Id);
		});
	}

	// 一帧可以有多个镜头。只有角色位置重新发布才会使本帧的共享数据失效。
	uint64_t Frame() const { return m_Frame; }
	const CIds &Hooks() const { return m_Hooks; }
	uint64_t Revision() const { return m_Revision; }
	uint64_t TeamRevision() const { return m_TeamRevision; }
	const CIds &Active() const { return m_Active; }
	const CIds &Players() const { return m_Players; }
	// 练习分支独立冻结，服务器即使没有该角色也要保留查询。
	const CIds &FreezeCandidates(const std::array<int, 2> &Participants) const
	{
		if(Participants[0] < 0 && Participants[1] < 0)
			return m_Frozen;
		if(!m_HasRelations)
			return CIds::All();
		IncludeParticipants(Participants);
		return m_PracticeFrozen;
	}
	const CIds &Characters() const { return m_Characters; }
	const CIds &SpectatorCharacters() const { return m_Spectators; }
	const CIds &LivePlayers() const { return m_Live; }
	const CIds &Bodies() const { return m_Bodies; }

	const CIds &PositionCandidates(const std::array<int, 2> &Participants) const
	{
		if(Participants[0] < 0 && Participants[1] < 0)
			return m_Characters;
		if(!m_HasRelations)
			return CIds::All();
		IncludeParticipants(Participants);
		return m_PracticeCharacters;
	}

private:
	template<typename TClients>
	void PrepareSides(const TClients &aClients) const
	{
		if(m_SidesReady)
			return;
		m_Playing.clear();
		m_aSides = {};
		for(const int Id : m_Characters)
		{
			const auto &Player = aClients[Id];
			const int Team = Player.m_Team;
			if(m_Active.Contains(Id) && Team >= 0)
				m_Playing.insert(Id);
			if(m_Players.Contains(Id) && !Player.m_Spec && in_range(Team, int(TEAM_SPECTATORS), int(TEAM_BLUE)))
			{
				auto &Side = m_aSides[Team - TEAM_SPECTATORS];
				Side.m_Members.insert(Id);
				// 保留玩家指示的冻结语义，不等同于含练习覆盖的冻结角色列表。
				if(Player.m_FreezeEnd > 0 || Player.m_DeepFrozen)
					Side.m_Frozen.insert(Id);
			}
		}
		m_SidesReady = true;
	}

	void IncludeParticipants(const std::array<int, 2> &Participants) const
	{
		if(m_aParticipants == Participants)
			return;
		m_aParticipants = Participants;
		m_PracticeCharacters = m_Characters;
		m_PracticeFrozen = m_Frozen;
		for(const int Id : Participants)
		{
			m_PracticeCharacters.Insert(Id);
			m_PracticeFrozen.Insert(Id);
		}
	}

	mutable std::array<int, 2> m_aParticipants{-1, -1};
	mutable CIds m_PracticeCharacters;
	mutable CIds m_PracticeFrozen;
	uint64_t m_SpectatorRevision = 0;
	struct SServerPosition
	{
		vec2 m_Position;
		float m_Intra;
	};
	struct SVelocity
	{
		vec2 m_Velocity;
		float m_Intra;
	};
	mutable std::array<SVelocity, MAX_CLIENTS> m_aVelocities{};
	mutable std::bitset<MAX_CLIENTS> m_VelocityReady;
	mutable std::bitset<MAX_CLIENTS> m_ServerPositionReady;
	mutable std::bitset<MAX_CLIENTS> m_ServerMotionReady;
	mutable std::bitset<MAX_CLIENTS> m_RenderTravelReady;
	mutable std::array<SServerPosition, MAX_CLIENTS> m_aServerPositions{};
	mutable std::array<SMotion, MAX_CLIENTS> m_aServerMotion{};
	mutable std::array<float, MAX_CLIENTS> m_aRenderTravel{};
	struct SImages
	{
		vec2 m_Body;
		SSceneGhost m_Ghost;
	};
	std::array<SImages, MAX_CLIENTS> m_aImages{};
	std::bitset<MAX_CLIENTS> m_ImagesReady;
	std::array<vec2, MAX_CLIENTS> m_aPositions{};
	std::array<SCharacter, MAX_CLIENTS> m_aFrames{};
	std::bitset<MAX_CLIENTS> m_Ready;
	std::bitset<MAX_CLIENTS> m_FromPrediction;
	bool m_HasRelations = false;
	CClientIdSet m_OtherTeams;
	CClientSceneTime m_Time;
	CSceneAnimationTime m_Animation;
	std::chrono::nanoseconds m_PresentationTime{};
	uint64_t m_Frame = 0;
	uint64_t m_Revision = 0;
	uint64_t m_TeamRevision = 0;
	static constexpr int MIN_INDEX_PLAYERS = 16;
	mutable COrderedSpatialIndex<MAX_CLIENTS, 256> m_Index;
	mutable bool m_IndexReady = false;
	mutable bool m_SidesReady = false;
	mutable CClientIdSet m_Playing;
	mutable std::array<SSide, TEAM_BLUE - TEAM_SPECTATORS + 1> m_aSides;
	mutable CIds m_WeaponTargets;
	mutable int m_WeaponOwner = -1;
	mutable bool m_WeaponOthers = false;
	mutable bool m_VisibleReady = false;
	mutable CClientIdSet m_Visible;
	mutable vec2 m_ScreenTopLeft{};
	mutable vec2 m_ScreenBottomRight{};
	CIds m_Active;
	CIds m_Players;
	CIds m_Characters;
	CIds m_Frozen;
	CIds m_Spectators;
	std::array<vec2, MAX_CLIENTS> m_aSpectatorPositions{};
	struct SPracticeOverride
	{
		int m_Id;
		bool m_Present;
		vec2 m_Position;
	};
	std::array<SPracticeOverride, 2> m_aPracticeOverrides{};
	size_t m_NumPracticeOverrides = 0;
	CIds m_Interpolated;
	CIds m_Live;
	CIds m_Bodies;
	CIds m_Hooks;
};

#endif
