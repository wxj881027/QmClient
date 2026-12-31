#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/dummy_input.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/input_step.h>
#include <game/client/prediction/qpi_frame.h>
#include <game/client/prediction/render_frame.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace
{
	struct CScenario
	{
		CPredictionTestWorld m_World;
		CNetObj_Character m_Input{};
		CCharacter *m_pCharacter;

		explicit CScenario(int Tick = 100, int Weapon = WEAPON_HAMMER, CCollision *pCollision = nullptr)
		{
			if(pCollision)
				m_World.Init(pCollision, m_World.TuningList(), nullptr);
			m_World.m_GameTick = Tick;
			m_World.m_WorldConfig.m_PredictWeapons = true;
			m_World.m_WorldConfig.m_InfiniteAmmo = true;
			m_World.TuningList()->m_JetpackStrength = 0.0f;
			m_Input.m_HookedPlayer = -1;
			m_Input.m_Weapon = Weapon;
			m_Input.m_Emote = EMOTE_NORMAL;
			m_pCharacter = new CCharacter(&m_World, 0, &m_Input);
			m_World.InsertEntity(m_pCharacter);
		}

		void ArmGun()
		{
			CNetObj_PlayerInput Input{};
			Input.m_TargetX = 1;
			m_pCharacter->OnDirectInput(&Input);
			m_pCharacter->OnDirectInput(&Input);
			Input.m_Fire = 1;
			m_pCharacter->SetInput(&Input);
		}

		void ReadFreezeEnd(int Tick, int EndTick)
		{
			m_World.m_GameTick = Tick;
			m_World.m_WorldConfig.m_PredictFreeze = true;
			// 进入已有冻结状态，避免依赖其它测试留下的 sv_freeze_delay 全局配置。
			m_pCharacter->m_FreezeTime = 1;
			CNetObj_DDNetCharacter Extended{};
			Extended.m_Flags = CHARACTERFLAG_WEAPON_HAMMER;
			Extended.m_FreezeEnd = EndTick;
			m_pCharacter->Read(&m_Input, &Extended, false);
		}
	};
}

namespace
{
	// 用真实的图层和碰撞加载流程，只在测试边界补齐前景、传送和加速层数据。
	class CPathMap : public CPredictionCollisionMap
	{
		std::array<CMapItemLayerTilemap, 3> m_aExtra{};

	public:
		std::array<CTile, 16 * 16> m_aFront{};
		std::array<CTeleTile, 16 * 16> m_aTele{};
		std::array<CSpeedupTile, 16 * 16> m_aSpeedup{};

		CPathMap()
		{
			auto *pGroup = static_cast<CMapItemGroup *>(CPredictionCollisionMap::GetItem(0));
			pGroup->m_NumLayers = 5;
			for(auto &Layer : m_aExtra)
			{
				Layer = *static_cast<CMapItemLayerTilemap *>(CPredictionCollisionMap::GetItem(1));
				Layer.m_Data = -1;
			}
			m_aExtra[0].m_Flags = TILESLAYERFLAG_FRONT;
			m_aExtra[0].m_Front = 2;
			m_aExtra[1].m_Flags = TILESLAYERFLAG_TELE;
			m_aExtra[1].m_Tele = 3;
			m_aExtra[2].m_Flags = TILESLAYERFLAG_SPEEDUP;
			m_aExtra[2].m_Speedup = 4;
		}

		int NumData() const override { return 5; }
		int GetDataSize(int Index) const override
		{
			switch(Index)
			{
			case 2: return sizeof(m_aFront);
			case 3: return sizeof(m_aTele);
			case 4: return sizeof(m_aSpeedup);
			default: return CPredictionCollisionMap::GetDataSize(Index);
			}
		}
		void *GetData(int Index) override
		{
			switch(Index)
			{
			case 2: return m_aFront.data();
			case 3: return m_aTele.data();
			case 4: return m_aSpeedup.data();
			default: return CPredictionCollisionMap::GetData(Index);
			}
		}
		int NumItems() const override { return 6; }
		int GetItemSize(int Index) override
		{
			return Index >= 3 && Index < NumItems() ? static_cast<int>(sizeof(CMapItemLayerTilemap)) : CPredictionCollisionMap::GetItemSize(Index);
		}
		void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) override
		{
			if(Index < 3 || Index >= NumItems())
				return CPredictionCollisionMap::GetItem(Index, pType, pId);
			if(pType)
				*pType = MAPITEMTYPE_LAYER;
			if(pId)
				*pId = Index - 1;
			return &m_aExtra[Index - 3];
		}
		void GetType(int Type, int *pStart, int *pNum) override
		{
			CPredictionCollisionMap::GetType(Type, pStart, pNum);
			if(Type == MAPITEMTYPE_LAYER)
				*pNum = 5;
		}
		int FindItemIndex(int Type, int Id) override
		{
			return Type == MAPITEMTYPE_LAYER && Id >= 0 && Id < 5 ? Id + 1 : CPredictionCollisionMap::FindItemIndex(Type, Id);
		}
	};

	class PredictionTilePath : public testing::Test
	{
		const int m_FreezeDelay = std::exchange(g_Config.m_SvFreezeDelay, 3);
		const int m_LagDelay = std::exchange(g_Config.m_QmUnfreezeLagDelayTicks, 8);
		const int m_OldHook = std::exchange(g_Config.m_SvOldTeleportHook, 0);
		const int m_OldWeapons = std::exchange(g_Config.m_SvOldTeleportWeapons, 0);
		const int m_HoldHook = std::exchange(g_Config.m_SvTeleportHoldHook, 0);
		const int m_LoseWeapons = std::exchange(g_Config.m_SvTeleportLoseWeapons, 0);

	protected:
		CPathMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;

		~PredictionTilePath() override
		{
			g_Config.m_SvFreezeDelay = m_FreezeDelay;
			g_Config.m_QmUnfreezeLagDelayTicks = m_LagDelay;
			g_Config.m_SvOldTeleportHook = m_OldHook;
			g_Config.m_SvOldTeleportWeapons = m_OldWeapons;
			g_Config.m_SvTeleportHoldHook = m_HoldHook;
			g_Config.m_SvTeleportLoseWeapons = m_LoseWeapons;
		}

		void Initialize()
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			ASSERT_EQ(m_Collision.GetWidth(), 16);
		}

		struct CRun : CScenario
		{
			CRun(CCollision &Collision, int From, int To, int Y = 48) :
				CScenario(100, WEAPON_HAMMER, &Collision)
			{
				m_World.InitSwitchers(Collision.m_HighestSwitchNumber);
				m_World.m_WorldConfig.m_PredictDDRace = true;
				m_World.m_WorldConfig.m_PredictTiles = true;
				m_World.m_WorldConfig.m_PredictFreeze = true;
				m_World.m_WorldConfig.m_PredictTeleport = true;
				m_World.TuningList()->m_Gravity = 0.0f;
				m_Input.m_X = To;
				m_Input.m_Y = Y;
				m_pCharacter->Read(&m_Input, nullptr, true);
				m_pCharacter->m_PrevPos = vec2(From, Y);
			}
		};
	};
}

TEST_F(PredictionTilePath, PairFlightUsesOnePublishedOriginEvenAfterSkippingATick)
{
	Initialize();
	CRun Server(m_Collision, 160, 160, 160);
	auto Other = Server.m_Input;
	Other.m_Y += 38;
	Server.m_World.InsertEntity(new CCharacter(&Server.m_World, 1, &Other));
	const int Snapshot = Server.m_World.GameTick();
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorld(&Server.m_World));
	Regular.m_GameTick = Snapshot + 2;
	auto *pLocal = Regular.GetCharacterById(0);
	ASSERT_NE(pLocal, nullptr);
	auto Core = pLocal->GetCore();
	Core.m_Pos += vec2(10, -5);
	pLocal->SetCore(Core);
	const auto Direction = [&](int Origin, int Published) {
		return QpiPairDirection(0, 1, Origin, Snapshot, Published, Server.m_World, Regular);
	};
	const vec2 Base(0, -38);
	const vec2 Advanced(10, -43);
	EXPECT_EQ(Direction(Snapshot + 2, Snapshot + 2), Advanced);
	EXPECT_EQ(Direction(Snapshot + 3, Snapshot + 2), Advanced);
	EXPECT_EQ(QpiPairDirection(1, 0, Snapshot + 4, Snapshot, Snapshot + 2, Server.m_World, Regular), -Advanced);
	EXPECT_EQ(Direction(Snapshot, Snapshot + 2), Base);
	EXPECT_EQ(Direction(Snapshot + 3, Snapshot + 1), Base);
	EXPECT_FALSE(Direction(Snapshot - 1, Snapshot + 2));
	EXPECT_FALSE(QpiPairDirection(0, 2, Snapshot + 2, Snapshot, Snapshot + 2, Server.m_World, Regular));
}

TEST_F(PredictionTilePath, PairFlightPreviewAndRegularStepAgreeOnTheNextImpulse)
{
	Initialize();
	for(bool Pull : {false, true})
	{
		CRun S(m_Collision, 160, 160, 160);
		S.m_World.TuningList()->m_Gravity = CTuningParams::DEFAULT.m_Gravity;
		auto Partner = S.m_Input;
		Partner.m_Y += 38;
		auto *pPartner = new CCharacter(&S.m_World, 1, &Partner);
		S.m_World.InsertEntity(pPartner);
		S.m_World.Teams()->Team(1, S.m_World.Teams()->Team(0));
		CQmDummyInputOwner Owner;
		CNetObj_PlayerInput Physical{};
		const auto Aim = [&] { return S.m_pCharacter->Core()->m_Pos - pPartner->Core()->m_Pos; };
		const auto *pFirst = Owner.SampleHammer(Physical, true, Aim);
		ASSERT_NE(pFirst, nullptr);
		const auto Held = *pFirst;
		for(int i = 1; i < QM_DUMMY_HAMMER_INTERVAL; ++i)
			Owner.SampleHammer(Physical, true, Aim);
		pPartner->OnDirectInput(&Held);
		pPartner->OnDirectInput(&Held);
		pPartner->SetReloadTimer(0);

		// 在同一个常规终点反复预览。旧按住状态没有新按下沿，下一次真实输入有。
		CNetObj_PlayerInput Preview{};
		for(int i = 0; i < 40; ++i)
			ASSERT_TRUE(Owner.PreviewHammer(1, Aim(), Preview));
		EXPECT_EQ(Owner.Sampled(1).m_Fire, Held.m_Fire);
		EXPECT_EQ(CountInput(Held.m_Fire, Preview.m_Fire).m_Presses, 1);
		const auto *pSample = Owner.SampleHammer(Physical, true, Aim);
		ASSERT_NE(pSample, nullptr);
		EXPECT_EQ(Preview.m_Fire, pSample->m_Fire);
		CNetObj_PlayerInput Main{};
		Main.m_TargetY = 1;
		Main.m_Hook = Pull;
		const auto Step = [&](CGameWorld &World, const CNetObj_PlayerInput &Input) {
			CPreInputPlayback PreInputs(nullptr, 0, 1);
			SPredictionInputs{&Main, &Input, false}.Apply(World, 101, *World.GetCharacterById(0), World.GetCharacterById(1), PreInputs);
			World.Tick();
			return World.GetCharacterById(0)->GetCore();
		};
		CPredictionTestWorld Future;
		ASSERT_TRUE(Future.ForkFastInput(S.m_World));
		const auto WithoutImpulse = Step(Future, Held);
		ASSERT_TRUE(Future.ForkFastInput(S.m_World));
		const auto Predicted = Step(Future, Preview);
		const auto Regular = Step(S.m_World, *pSample);
		EXPECT_LT(Regular.m_Vel.y, WithoutImpulse.m_Vel.y);
		EXPECT_NE(Regular.m_Pos, WithoutImpulse.m_Pos);
		EXPECT_EQ(Regular.m_Pos, Predicted.m_Pos);
		EXPECT_EQ(Regular.m_Vel, Predicted.m_Vel);
		EXPECT_EQ(Regular.m_HookPos, Predicted.m_HookPos);
		EXPECT_EQ(Regular.HookedPlayer(), Predicted.HookedPlayer());
		RecordProperty(Pull ? "previous_error_with_pull" : "previous_error", round_to_int(distance(Regular.m_Pos, WithoutImpulse.m_Pos)));
		RecordProperty(Pull ? "preview_error_with_pull" : "preview_error", round_to_int(distance(Regular.m_Pos, Predicted.m_Pos)));
	}
}

TEST_F(PredictionTilePath, PairFlightPreviewMatchesEachCommittedStepAcrossHammerAndHookCycles)
{
	Initialize();
	int MaxError = 0;
	for(int MainId : {0, 1})
	{
		SCOPED_TRACE(MainId);
		const int DummyId = 1 - MainId;
		CRun S(m_Collision, 240, 240, MainId == 0 ? 240 : 278);
		S.m_World.m_LocalClientId = MainId;
		S.m_World.TuningList()->m_Gravity = CTuningParams::DEFAULT.m_Gravity;
		auto Second = S.m_Input;
		Second.m_Y = MainId == 0 ? 278 : 240;
		auto *pSecond = new CCharacter(&S.m_World, 1, &Second);
		S.m_World.InsertEntity(pSecond);
		S.m_World.Teams()->Team(1, S.m_World.Teams()->Team(0));
		pSecond->Read(&Second, nullptr, true);

		const auto *pMain = S.m_World.GetCharacterById(MainId);
		const auto *pDummy = S.m_World.GetCharacterById(DummyId);
		const auto Aim = [&] { return pMain->Core()->m_Pos - pDummy->Core()->m_Pos; };
		CNetObj_PlayerInput Main{};
		Main.m_TargetY = 1;
		const auto Advance = [&](CGameWorld &World, const CNetObj_PlayerInput &Input) {
			CPreInputPlayback PreInputs(nullptr, MainId, DummyId);
			SPredictionInputs{&Main, &Input, DummyId < MainId}.Apply(World, World.GameTick() + 1,
				*World.GetCharacterById(MainId), World.GetCharacterById(DummyId), PreInputs);
			World.Tick();
		};

		// 空手输入一拍后才开启自动锤。两次出锤之间由真实装填和牵引决定能否再次命中。
		CQmDummyInputOwner Owner;
		CNetObj_PlayerInput Physical{};
		Physical.m_TargetY = -1;
		Advance(S.m_World, Physical);
		auto Sent = Physical;
		CPredictionTestWorld Future;
		for(int Step = 0; Step < QM_DUMMY_HAMMER_INTERVAL + 4; ++Step)
		{
			SCOPED_TRACE(Step);
			// 两人拉到最远处时短暂松钩。第二锤出手时再松一拍，紧接着重新挂住。
			Main.m_Hook = (Step < 10 || Step >= 15) && Step != QM_DUMMY_HAMMER_INTERVAL;
			const int SourceTick = S.m_World.GameTick();
			const int BeforeFire = Owner.Sampled(1).m_Fire;
			CNetObj_PlayerInput Preview{};
			ASSERT_TRUE(Owner.PreviewHammer(1, Aim(), Preview));
			ASSERT_TRUE(Future.ForkFastInput(S.m_World));
			Advance(Future, Preview);
			ASSERT_EQ(S.m_World.GameTick(), SourceTick);
			ASSERT_EQ(Owner.Sampled(1).m_Fire, BeforeFire);

			// 没有新包的拍沿用最后实际送出的输入，不借用预览结果。
			if(const auto *pPacket = Owner.SampleHammer(Physical, true, Aim))
				Sent = *pPacket;
			EXPECT_EQ(Preview.m_Fire, Sent.m_Fire);
			EXPECT_EQ(Preview.m_TargetX, Sent.m_TargetX);
			EXPECT_EQ(Preview.m_TargetY, Sent.m_TargetY);
			Advance(S.m_World, Sent);
			ASSERT_EQ(Future.GameTick(), S.m_World.GameTick());
			EXPECT_EQ(pMain->Core()->HookedPlayer(), Main.m_Hook ? DummyId : -1);
			const bool Strike = Step == 0 || Step == QM_DUMMY_HAMMER_INTERVAL;
			EXPECT_EQ(pDummy->GetAttackTick() == SourceTick, Strike);
			EXPECT_EQ(pMain->GetLastDamageTick() == SourceTick, Strike);
			for(int Id : {MainId, DummyId})
			{
				SCOPED_TRACE(Id);
				const auto *pPreview = Future.GetCharacterById(Id);
				const auto *pActual = S.m_World.GetCharacterById(Id);
				const auto &A = *pPreview->Core();
				const auto &B = *pActual->Core();
				MaxError = std::max(MaxError, round_to_int(distance(A.m_Pos, B.m_Pos)));
				EXPECT_EQ(A.m_Pos, B.m_Pos);
				EXPECT_EQ(A.m_Vel, B.m_Vel);
				EXPECT_EQ(A.m_HookPos, B.m_HookPos);
				EXPECT_EQ(A.m_HookState, B.m_HookState);
				EXPECT_EQ(A.m_HookTick, B.m_HookTick);
				EXPECT_EQ(A.HookedPlayer(), B.HookedPlayer());
				EXPECT_EQ(pPreview->GetAttackTick(), pActual->GetAttackTick());
				EXPECT_EQ(pPreview->GetReloadTimer(), pActual->GetReloadTimer());
				EXPECT_EQ(pPreview->GetLastDamageTick(), pActual->GetLastDamageTick());
			}
		}
	}
	RecordProperty("max_pair_preview_position_error", MaxError);
}

TEST_F(PredictionTilePath, SameTickBrakeStaysContinuousWhenGravityRemainderHitsTheFloor)
{
	for(int X = 2; X <= 4; ++X)
		m_Map.SetGameTile(X, 4, TILE_SOLID);
	Initialize();
	constexpr int Origin = 112;
	constexpr int FloorY = 4 * 32 - static_cast<int>(CCharacterCore::PhysicalSize() / 2) - 1;
	for(int Sign : {-1, 1})
	{
		SCOPED_TRACE(Sign);
		CQpiFrame Frame;
		auto Publish = [&](int Direction, int Distance) {
			CRun S(m_Collision, Origin, Origin, FloorY);
			auto *pCharacter = S.m_pCharacter;
			const float Gravity = CTuningParams::DEFAULT.m_Gravity;
			S.m_World.TuningList()->m_Gravity = Gravity;
			pCharacter->SetRawVelocity(vec2(10 * Sign, Gravity));
			const auto Start = pCharacter->GetCore();
			CNetObj_PlayerInput Input{};
			Input.m_Direction = Direction;
			Input.m_TargetX = Sign;
			pCharacter->OnPredictedInput(&Input);
			pCharacter->Tick();
			pCharacter->TickDeferred();
			const auto &End = *pCharacter->Core();
			ASSERT_EQ(pCharacter->m_PrevPos, Start.m_Pos);
			ASSERT_EQ(End.m_Pos, vec2(Origin + Distance * Sign, FloorY));
			ASSERT_EQ(End.m_Vel.y, 0.0f);
			Frame.Begin();
			Frame.Track(0, -1, -1, -1, -1, -1);
			Frame.Publish(100, 0, false, [&](int, auto &Out) {
				End.Write(&Out.m_Core);
				Out.m_Weapon = pCharacter->GetActiveWeapon();
				Out.m_Effects = SSceneCharacterEffects::Capture(End); }, &Start, 0, {&m_Collision, End.m_Tuning.m_Gravity});
		};
		Publish(Sign, 10);
		const float Last = Origin + Sign * 7.5f;
		EXPECT_FLOAT_EQ(Frame.LocalX(0.75f, Last), Last);
		Publish(0, 5);
		EXPECT_FLOAT_EQ(Frame.LocalX(0.75f, Origin + Sign * 3.75f), Last);
		EXPECT_FLOAT_EQ(Frame.LocalX(0.875f, Origin + Sign * 4.375f), Origin + Sign * 6.25f);
		const auto *pStop = Frame.Select(0, false).Linked();
		ASSERT_NE(pStop, nullptr);
		EXPECT_EQ(pStop->m_Core.m_X, Origin + Sign * 5);
		EXPECT_EQ(pStop->m_Core.m_VelX, Sign * 5 * 256);
		EXPECT_EQ(pStop->m_Core.m_Direction, 0);
		EXPECT_FLOAT_EQ(Frame.LocalX(1.0f, Origin + Sign * 5), Origin + Sign * 5);
	}
}

TEST_F(PredictionTilePath, GoresAirReversalKeepsOnlyTheDrawnXAndArrivesAtThePhysicalEndpoint)
{
	Initialize();
	constexpr int Origin = 160;
	for(int Sign : {-1, 1})
	{
		for(float Vertical : {-3.5f, 3.5f})
		{
			SCOPED_TRACE(Sign);
			SCOPED_TRACE(Vertical);
			CQpiFrame Frame;
			const auto Publish = [&](int Direction, CNetObj_CharacterCore &Physical) {
				CRun S(m_Collision, Origin, Origin, Origin);
				auto *pCharacter = S.m_pCharacter;
				S.m_World.TuningList()->m_Gravity = CTuningParams::DEFAULT.m_Gravity;
				pCharacter->SetRawVelocity(vec2(Sign * 5.f, Vertical));
				const auto Start = pCharacter->GetCore();
				CNetObj_PlayerInput Input{};
				Input.m_Direction = Direction;
				Input.m_TargetX = Sign;
				pCharacter->OnPredictedInput(&Input);
				pCharacter->Tick();
				pCharacter->TickDeferred();
				const auto &End = *pCharacter->Core();
				End.Write(&Physical);
				ASSERT_NE(Physical.m_Y, Origin);
				Frame.Begin();
				Frame.Track(0, -1, -1, -1, -1, -1);
				Frame.Publish(100, 0, false, [&](int, auto &Out) {
					Out.m_Core = Physical;
					Out.m_Weapon = pCharacter->GetActiveWeapon();
					Out.m_Effects = SSceneCharacterEffects::Capture(End); }, &Start, 0, {&m_Collision, End.m_Tuning.m_Gravity, true});
			};
			CNetObj_CharacterCore Run{}, Reversed{};
			Publish(Sign, Run);
			const float Last = mix(float(Origin), float(Run.m_X), 0.5f);
			EXPECT_FLOAT_EQ(Frame.LocalX(0.5f, Last), Last);
			Publish(-Sign, Reversed);
			ASSERT_LT((Reversed.m_X - Origin) * Sign, (Run.m_X - Origin) * Sign);
			ASSERT_EQ(Reversed.m_Y, Run.m_Y);
			ASSERT_EQ(Reversed.m_VelY, Run.m_VelY);
			const auto Raw = [&](float Intra) { return mix(float(Origin), float(Reversed.m_X), Intra); };
			EXPECT_FLOAT_EQ(Frame.LocalX(0.5f, Raw(0.5f)), Last);
			auto Dense = Frame;
			for(int i = 51; i < 75; ++i)
				Dense.LocalX(i / 100.f, Raw(i / 100.f));
			const float Middle = Frame.LocalX(0.75f, Raw(0.75f));
			EXPECT_FLOAT_EQ(Middle, mix(Last, float(Reversed.m_X), 0.5f));
			EXPECT_FLOAT_EQ(Dense.LocalX(0.75f, Raw(0.75f)), Middle);
			EXPECT_FLOAT_EQ(Frame.LocalX(1.f, Raw(1.f)), Reversed.m_X);
			const auto *pTarget = Frame.Select(0, false).Linked();
			ASSERT_NE(pTarget, nullptr);
			EXPECT_EQ(pTarget->m_Core.m_X, Reversed.m_X);
			EXPECT_EQ(pTarget->m_Core.m_VelX, Reversed.m_VelX);
			EXPECT_EQ(pTarget->m_Core.m_Y, Reversed.m_Y);
			EXPECT_EQ(pTarget->m_Core.m_VelY, Reversed.m_VelY);
		}
	}
}

TEST_F(PredictionTilePath, AirBrakeRejectsTileContactModeChangesAndVerticalCorrections)
{
	// 起点在第三列，原终点右侧会进入第四列。改向后即使已经避开也不能沿用旧轨迹。
	m_Map.SetGameTile(4, 2, TILE_SOLID);
	m_Map.m_aFront[4 * 16 + 4].m_Index = TILE_FREEZE;
	m_Map.m_aTele[6 * 16 + 4] = {1, TILE_TELEIN};
	m_Map.m_aSpeedup[8 * 16 + 4].m_Force = 10;
	Initialize();
	const auto Reversal = [&](int X, int Row, bool Enabled, int Correction) {
		CNetObj_CharacterCore From{};
		From.m_X = X;
		From.m_Y = Row * 32 + 16;
		From.m_VelX = 5 * 256;
		From.m_VelY = 3 * 256 + 128;
		From.m_HookedPlayer = -1;
		auto Run = From;
		Run.m_X += 5;
		Run.m_Y += 4;
		Run.m_VelY += 128;
		Run.m_Direction = 1;
		auto Stop = Run;
		Stop.m_X -= 2;
		Stop.m_VelX = 3 * 256;
		Stop.m_VelY += Correction;
		Stop.m_Direction = -1;
		CQpiMotion Motion;
		Motion.Publish(100, 0, From, Run, {&m_Collision, 0.5f, true});
		Motion.Sample(0.5f, X + 2.5f);
		Motion.Publish(100, 0, From, Stop, {&m_Collision, 0.5f, Enabled});
		return Motion.Sample(0.5f, X + 1.5f);
	};
	constexpr int X = 109;
	EXPECT_FLOAT_EQ(Reversal(X, 11, true, 0), X + 2.5f);
	EXPECT_FLOAT_EQ(Reversal(X, 11, false, 0), X + 1.5f);
	EXPECT_FLOAT_EQ(Reversal(X, 11, true, 1), X + 1.5f);
	EXPECT_FLOAT_EQ(Reversal(12, 11, true, 0), 13.5f);
	for(int Row : {2, 4, 6, 8})
		EXPECT_FLOAT_EQ(Reversal(X, Row, true, 0), X + 1.5f);
}

TEST_F(PredictionTilePath, OnlyActualFloorContactAndMatchingGravityCanExtendABrake)
{
	m_Map.SetGameTile(3, 4, TILE_NOHOOK);
	Initialize();
	constexpr int FloorY = 4 * 32 - static_cast<int>(CCharacterCore::PhysicalSize() / 2) - 1;
	const auto Brake = [&](int X, int Y, int StartVy, int RunVy, int StopVy, float Gravity) {
		CNetObj_CharacterCore Start{};
		Start.m_X = X;
		Start.m_Y = Y;
		Start.m_VelX = 10 * 256;
		Start.m_VelY = StartVy;
		Start.m_HookedPlayer = -1;
		auto Run = Start;
		Run.m_X += 10;
		Run.m_VelY = RunVy;
		Run.m_Direction = 1;
		auto Stop = Start;
		Stop.m_X += 5;
		Stop.m_VelX = 5 * 256;
		Stop.m_VelY = StopVy;
		const CQpiMotion::SFloor Floor{&m_Collision, Gravity};
		CQpiMotion Motion;
		Motion.Publish(100, 0, Start, Run, Floor);
		Motion.Sample(0.75f, X + 7.5f);
		Motion.Publish(100, 0, Start, Stop, Floor);
		return Motion.Sample(0.75f, X + 3.75f);
	};
	// 不同水平速度会改变 MoveBox 的子步数，余速可能只出现在其中一个终点。
	EXPECT_FLOAT_EQ(Brake(112, FloorY, 0, 128, 0, 0.5f), 119.5f);
	EXPECT_FLOAT_EQ(Brake(112, FloorY, 0, 0, 128, 0.5f), 119.5f);
	EXPECT_FLOAT_EQ(Brake(112, FloorY, 64, 128, 128, 0.25f), 119.5f);
	EXPECT_FLOAT_EQ(Brake(112, FloorY, 64, 128, 128, 0.5f), 115.75f);
	EXPECT_FLOAT_EQ(Brake(112, FloorY, 128, 0, 64, 0.5f), 115.75f);
	EXPECT_FLOAT_EQ(Brake(112, FloorY, -64, 0, 0, 0.25f), 115.75f);
	EXPECT_FLOAT_EQ(Brake(112, FloorY, 192, 0, 0, 0.25f), 115.75f);
	ASSERT_TRUE(m_Collision.IsOnGround(vec2(112, FloorY - 1), CCharacterCore::PhysicalSize()));
	EXPECT_FLOAT_EQ(Brake(112, FloorY - 1, 128, 0, 0, 0.5f), 115.75f);
	// 原跑动终点已越过边缘，不能把它当成后一个刹车终点所在的地板。
	EXPECT_FLOAT_EQ(Brake(134, FloorY, 128, 0, 0, 0.5f), 137.75f);
}

TEST_F(PredictionTilePath, HighSpeedCrossingUsesTravelOrderAcrossGameAndFrontFreeze)
{
	m_Map.SetGameTile(1, 1, TILE_FREEZE);
	m_Map.m_aFront[19].m_Index = TILE_UNFREEZE;
	Initialize();
	for(bool Reverse : {false, true})
	{
		SCOPED_TRACE(Reverse);
		CRun S(m_Collision, Reverse ? 144 : 16, Reverse ? 16 : 144);
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->m_FreezeTime, Reverse ? 150 : 0);
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, Reverse ? 250 : 0);
		EXPECT_EQ(S.m_pCharacter->m_FrozenLastTick, !Reverse);
		EXPECT_FALSE(S.m_pCharacter->Core()->m_IsInFreeze);
	}
}

TEST_F(PredictionTilePath, OppositeEffectsUseTheIncomingStateAndLiveFreezeWins)
{
	m_Map.SetGameTile(1, 1, TILE_DUNFREEZE);
	m_Map.m_aFront[17].m_Index = TILE_DFREEZE;
	m_Map.SetGameTile(2, 1, TILE_LUNFREEZE);
	m_Map.m_aFront[18].m_Index = TILE_LFREEZE;
	m_Map.SetGameTile(3, 1, TILE_EHOOK_DISABLE);
	m_Map.m_aFront[19].m_Index = TILE_EHOOK_ENABLE;
	m_Map.SetGameTile(4, 1, TILE_HIT_ENABLE);
	m_Map.m_aFront[20].m_Index = TILE_HIT_DISABLE;
	Initialize();
	for(bool Initial : {false, true})
	{
		SCOPED_TRACE(Initial);
		CRun S(m_Collision, 16, 176);
		EditCharacterCore(S.m_pCharacter, [&](CCharacterCore &Core) {
			Core.m_DeepFrozen = Core.m_LiveFrozen = Core.m_EndlessHook = Initial;
			Core.m_HammerHitDisabled = true;
			Core.m_GrenadeHitDisabled = Core.m_ShotgunHitDisabled = Core.m_LaserHitDisabled = Initial;
		});
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->Core()->m_DeepFrozen, !Initial);
		EXPECT_TRUE(S.m_pCharacter->Core()->m_LiveFrozen);
		EXPECT_EQ(S.m_pCharacter->Core()->m_EndlessHook, !Initial);
		EXPECT_EQ(S.m_pCharacter->HammerHitDisabled(), !Initial);
		EXPECT_EQ(S.m_pCharacter->ShotgunHitDisabled(), !Initial);
		EXPECT_EQ(S.m_pCharacter->LaserHitDisabled(), !Initial);
		EXPECT_EQ(S.m_pCharacter->GrenadeHitDisabled(), !Initial);
	}
}

TEST_F(PredictionTilePath, NormalFreezeRunsBeforeDeepFreezeRegardlessOfLayerOrder)
{
	m_Map.SetGameTile(1, 1, TILE_DFREEZE);
	m_Map.m_aFront[17].m_Index = TILE_FREEZE;
	m_Map.SetGameTile(1, 2, TILE_FREEZE);
	m_Map.m_aFront[33].m_Index = TILE_DFREEZE;
	Initialize();
	for(int Y : {48, 80})
	{
		SCOPED_TRACE(Y);
		CRun S(m_Collision, 16, 80, Y);
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 150);
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 250);
		EXPECT_TRUE(S.m_pCharacter->Core()->m_DeepFrozen);
		EXPECT_EQ(SRegularPrediction::Capture(*S.m_pCharacter->Core()).m_FreezeEnd, -1);
		EXPECT_EQ(SSceneCharacterEffects::Capture(*S.m_pCharacter->Core()).m_FreezeEnd, -1);
	}
}

TEST_F(PredictionTilePath, DeepFreezePublishesOnContactAndRestoresFiniteTimerOnExit)
{
	m_Map.SetGameTile(1, 1, TILE_DFREEZE);
	Initialize();
	CRun S(m_Collision, 48, 48);
	S.m_pCharacter->Tick();
	ASSERT_TRUE(S.m_pCharacter->Core()->m_DeepFrozen);
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_EQ(SSceneCharacterEffects::Capture(*S.m_pCharacter->Core()).m_FreezeEnd, -1);

	m_Collision.SetCollisionAt(48, 48, TILE_DUNFREEZE);
	++S.m_World.m_GameTick;
	S.m_pCharacter->Tick();
	EXPECT_FALSE(S.m_pCharacter->Core()->m_DeepFrozen);
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 150);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 251);
	EXPECT_EQ(SRegularPrediction::Capture(*S.m_pCharacter->Core()).m_FreezeEnd, 251);
}

TEST_F(PredictionTilePath, DisabledFreezePredictionKeepsSnapshotDisplayOnDeepFreeze)
{
	m_Map.SetGameTile(1, 1, TILE_DFREEZE);
	Initialize();
	CRun S(m_Collision, 48, 48);
	S.m_World.m_WorldConfig.m_PredictFreeze = false;
	S.m_pCharacter->Tick();
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_EQ(SSceneCharacterEffects::Capture(*S.m_pCharacter->Core()).m_FreezeEnd, 0);
}

TEST_F(PredictionTilePath, ExpiredSnapshotRestrictsExactlyOneStepAndClearsDisplayedFreeze)
{
	Initialize();
	CRun S(m_Collision, 48, 48);
	S.ReadFreezeEnd(200, 100);
	CNetObj_PlayerInput Input{};
	Input.m_Direction = Input.m_Jump = Input.m_Hook = Input.m_TargetX = 1;
	S.m_pCharacter->OnPredictedInput(&Input);
	S.m_pCharacter->PreTick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Direction, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Hook, 0);
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_FALSE(S.m_pCharacter->m_FrozenLastTick);
	EXPECT_EQ(SRegularPrediction::Capture(*S.m_pCharacter->Core()).m_FreezeEnd, 0);
	++S.m_World.m_GameTick;
	S.m_pCharacter->PreTick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Direction, 1);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Jump, 1);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Hook, 1);
}

TEST_F(PredictionTilePath, CheckpointTeleportPreservesTheRemainingOriginalPathAndVelocityRule)
{
	m_Map.m_aTele[17] = {5, TILE_TELECHECK};
	m_Map.m_aTele[18] = {0, TILE_TELECHECKINEVIL};
	m_Map.SetGameTile(3, 1, TILE_LFREEZE);
	m_Map.m_aFront[20].m_Index = TILE_JETPACK_ENABLE;
	m_Map.m_aTele[27] = {2, TILE_TELECHECKOUT};
	m_Map.m_aTele[28] = {6, TILE_TELECHECKOUT};
	Initialize();
	for(bool Predict : {false, true})
	{
		SCOPED_TRACE(Predict);
		CRun S(m_Collision, 16, 176);
		S.m_World.m_WorldConfig.m_PredictTeleport = Predict;
		S.m_pCharacter->SetRawVelocity(vec2(0, 5));
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->m_TeleCheckpoint, 5);
		EXPECT_EQ(S.m_pCharacter->Core()->m_Pos, vec2(Predict ? 368 : 176, 48));
		EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, Predict ? 0.0f : 5.0f);
		EXPECT_TRUE(S.m_pCharacter->Core()->m_LiveFrozen);
		EXPECT_TRUE(S.m_pCharacter->Core()->m_Jetpack);
	}
}

TEST_F(PredictionTilePath, LegacyTeleportKeepsOrdinaryEntrancesDisabledAndEvilVelocityIntact)
{
	m_Map.m_aTele[17] = {2, TILE_TELEIN};
	m_Map.m_aTele[33] = {2, TILE_TELEINEVIL};
	m_Map.m_aTele[27] = {2, TILE_TELEOUT};
	Initialize();
	for(int Mode : {0, 1, 2})
	{
		SCOPED_TRACE(Mode);
		g_Config.m_SvOldTeleportHook = Mode == 1;
		g_Config.m_SvOldTeleportWeapons = Mode == 2;
		for(bool Evil : {false, true})
		{
			SCOPED_TRACE(Evil);
			CRun S(m_Collision, 16, 80, Evil ? 80 : 48);
			S.m_pCharacter->SetRawVelocity(vec2(0, 5));
			S.m_pCharacter->Tick();
			EXPECT_EQ(S.m_pCharacter->Core()->m_Pos, !Mode || Evil ? vec2(368, 48) : vec2(80, 48));
			EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, !Mode && Evil ? 0.0f : 5.0f);
		}
	}
}

TEST_F(PredictionTilePath, OnlySuccessfulMultiExitTeleportConsumesRandomness)
{
	m_Map.m_aTele[17] = {1, TILE_TELEIN};
	m_Map.m_aTele[18] = {2, TILE_TELEIN};
	m_Map.m_aTele[19] = {3, TILE_TELEIN};
	m_Map.m_aTele[26] = {2, TILE_TELEOUT};
	m_Map.m_aTele[27] = {3, TILE_TELEOUT};
	m_Map.m_aTele[28] = {3, TILE_TELEOUT};
	Initialize();
	CPrng Generator, Reference;
	uint64_t aSeed[] = {123, 456};
	Generator.Seed(aSeed);
	Reference.Seed(aSeed);
	CRun S(m_Collision, 16, 144);
	S.m_World.m_Core.m_pPrng = &Generator;
	S.m_pCharacter->Tick();
	const vec2 Expected = (Reference.RandomBits() % 2) == 0 ? vec2(368, 48) : vec2(400, 48);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Pos, Expected);
	EXPECT_EQ(Generator.RandomBits(), Reference.RandomBits());
}

TEST_F(PredictionTilePath, DoorChangesClampOnlyBetweenTheOpenAndCloseSamples)
{
	auto *pSwitch = static_cast<CSwitchTile *>(m_Map.GetData(1));
	pSwitch[17].m_Number = pSwitch[18].m_Number = 1;
	pSwitch[17].m_Type = TILE_SWITCHOPEN;
	pSwitch[18].m_Type = TILE_SWITCHCLOSE;
	Initialize();
	m_Collision.SetDoorCollisionAt(144, 80, TILE_STOPA, 0, 1);
	CRun S(m_Collision, 16, 144);
	const int Team = S.m_pCharacter->Team();
	S.m_World.ApplySwitchState(1, Team, false, 0);
	S.m_pCharacter->SetRawVelocity(vec2(0, 5));
	S.m_pCharacter->Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, 0);
	EXPECT_FALSE(S.m_World.Switchers()[1].m_aStatus[Team]);
	S.m_pCharacter->SetVelocity(vec2(0, 5));
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, 5);
}

TEST_F(PredictionTilePath, SeparatePlayerPhasesObserveDoorUpdatesAfterPreTick)
{
	Initialize();
	m_Collision.SetDoorCollisionAt(80, 80, TILE_STOPA, 0, 1);
	CRun S(m_Collision, 80, 80);
	S.m_World.m_WorldConfig.m_NoWeakHookAndBounce = true;
	const int Team = S.m_pCharacter->Team();
	S.m_World.ApplySwitchState(1, Team, false, 0);
	S.m_pCharacter->SetRawVelocity(vec2(0, 5));
	S.m_pCharacter->PreTick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, 5);
	S.m_World.ApplySwitchState(1, Team, true, 0);
	S.m_pCharacter->Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, 0);
}

TEST_F(PredictionTilePath, OneWayStopperOnAnEarlierCenterKeepsItsOwnDirection)
{
	m_Map.SetGameTile(1, 1, TILE_STOP);
	Initialize();
	CRun S(m_Collision, 48, 80);
	S.m_pCharacter->SetRawVelocity(vec2(0, 5));
	S.m_pCharacter->Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->MoveRestrictions(), 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel.y, 0);
	EXPECT_EQ(S.m_pCharacter->m_TileIndex, TILE_STOP);
}

TEST_F(PredictionTilePath, UnnumberedFreezeUsesDelayEvenIfSwitchZeroIsClosed)
{
	auto *pSwitch = static_cast<CSwitchTile *>(m_Map.GetData(1));
	pSwitch[17].m_Type = TILE_FREEZE;
	pSwitch[17].m_Delay = 2;
	Initialize();
	CRun S(m_Collision, 16, 80);
	S.m_World.ApplySwitchState(0, S.m_pCharacter->Team(), false, 0);
	S.m_pCharacter->Tick();
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 100);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 200);
}

TEST_F(PredictionTilePath, FrozenInputRemainsBlockedOnThawAndResumesWithoutAnotherInputEvent)
{
	m_Map.SetGameTile(1, 1, TILE_FREEZE);
	m_Map.SetGameTile(1, 2, TILE_SOLID);
	Initialize();
	CRun S(m_Collision, 48, 48);
	CNetObj_PlayerInput Input{};
	Input.m_Direction = 1;
	Input.m_Jump = Input.m_Hook = Input.m_TargetX = 1;
	S.m_pCharacter->OnPredictedInput(&Input);
	ASSERT_TRUE(S.m_pCharacter->Freeze(1));
	for(int i = 0; i < 12; ++i)
	{
		S.m_pCharacter->PreTick();
		++S.m_World.m_GameTick;
	}
	EXPECT_EQ(S.m_pCharacter->m_FreezeAccumulation, 8);
	EXPECT_EQ(S.m_pCharacter->m_AliveAccumulation, -8);
	m_Collision.SetCollisionAt(48, 48, TILE_AIR);
	S.m_pCharacter->m_FreezeTime = 2;
	S.m_pCharacter->PreTick();
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_EQ(S.m_pCharacter->m_FreezeAccumulation, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Direction, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Jump, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Hook, 0);
	++S.m_World.m_GameTick;
	S.m_pCharacter->PreTick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Direction, 1);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Jump, 1);
	EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Hook, 1);
}

TEST_F(PredictionTilePath, HeldHookReaimsTheFirstPlayablePreviewAfterThawButNotItsFlight)
{
	Initialize();
	for(int Sign : {-1, 1})
	{
		SCOPED_TRACE(Sign);
		CRun S(m_Collision, 240, 240, 240);
		CNetObj_PlayerInput Held{};
		Held.m_Hook = 1;
		Held.m_TargetX = Sign;
		CQpiInput Queue;
		Queue.Hook(true, Sign, 0);
		Queue.Commit(100, true, true, Held);
		S.m_pCharacter->m_FreezeTime = 2;
		S.m_pCharacter->OnPredictedInput(&Held);
		S.m_pCharacter->PreTick();
		ASSERT_EQ(S.m_pCharacter->m_FreezeTime, 0);
		ASSERT_EQ(S.m_pCharacter->Core()->m_HookState, HOOK_IDLE);
		ASSERT_EQ(S.m_pCharacter->Core()->m_Input.m_Hook, 0);

		CQpiFrame Frame;
		const auto Advance = [&](const CNetObj_PlayerInput &Input) {
			const int Tick = S.m_World.GameTick();
			CGameWorld::CInteractionScope Observe(S.m_World, &Frame.Begin(Tick, 0));
			++S.m_World.m_GameTick;
			S.m_pCharacter->OnPredictedInput(&Input);
			S.m_pCharacter->PreTick();
			Frame.Track(0, -1, -1, -1, -1, -1);
			Frame.Publish(Tick, 0, false, [](int, CQpiFrame::SCharacter &) {});
			return Frame.UsedHeldAim(Tick, 0, 0, Input);
		};
		const bool Launch = Advance(Held);
		ASSERT_EQ(S.m_pCharacter->Core()->m_HookState, HOOK_FLYING);
		EXPECT_EQ(S.m_pCharacter->Core()->m_HookDir, vec2(Sign, 0));
		EXPECT_TRUE(Launch);

		auto Moved = Held;
		Moved.m_TargetX = -Sign;
		Moved = Queue.Preview(Moved, true);
		EXPECT_FALSE(QmInputActionsChanged(Moved, Held));
		EXPECT_FALSE(Queue.ShouldReaim(Moved, Held, Held));
		EXPECT_TRUE(Queue.ShouldReaim(Moved, Held, Held, Launch));
		EXPECT_FALSE(Queue.ShouldReaim(Held, Held, Held, Launch));
		EXPECT_TRUE(Frame.NeedsHookAim(S.m_World.GameTick(), 0, Held, Moved));
		EXPECT_FALSE(Frame.NeedsHookAim(S.m_World.GameTick(), 0, Held, Held));
		const SDummyInputRoute Copy{true, false, 0, 0, 0};
		EXPECT_TRUE(Copy.NeedsReplay(Moved, Held, Held, Launch));

		const bool Flight = Advance(Moved);
		EXPECT_FALSE(Flight);
		EXPECT_FALSE(Frame.NeedsHookAim(S.m_World.GameTick(), 0, Moved, Held));
		EXPECT_FALSE(Queue.ShouldReaim(Moved, Held, Held, Flight));
		EXPECT_FALSE(Copy.NeedsReplay(Moved, Held, Held, Flight));
		EXPECT_EQ(S.m_pCharacter->Core()->m_HookDir, vec2(Sign, 0));
	}
}

TEST_F(PredictionTilePath, HeldFireDoesNotRotateAThawedHookUntilTheNewTargetCanBeSent)
{
	Initialize();
	for(bool NewPacket : {false, true})
	{
		SCOPED_TRACE(NewPacket);
		CRun S(m_Collision, 240, 240, 240);
		CNetObj_PlayerInput Sent{};
		Sent.m_PlayerFlags = PLAYERFLAG_PLAYING;
		Sent.m_Hook = Sent.m_Fire = 1;
		Sent.m_TargetX = -160;
		CQpiInput Queue;
		Queue.Commit(S.m_World.GameTick(), true, false, Sent);
		S.m_pCharacter->m_FreezeTime = 2;
		S.m_pCharacter->OnPredictedInput(&Sent);
		S.m_pCharacter->PreTick();
		ASSERT_EQ(S.m_pCharacter->m_FreezeTime, 0);
		ASSERT_EQ(S.m_pCharacter->Core()->m_HookState, HOOK_IDLE);

		auto Input = Sent;
		Input.m_TargetX = 160;
		if(NewPacket)
			Input.m_Direction = 1;
		auto Preview = Queue.Preview(Input, false);
		Queue.AlignHeldAim(Preview, Sent, [&](int Tick) { return Tick == S.m_World.GameTick(); });
		++S.m_World.m_GameTick;
		S.m_pCharacter->OnPredictedInput(&Preview);
		S.m_pCharacter->PreTick();
		ASSERT_EQ(S.m_pCharacter->Core()->m_HookState, HOOK_FLYING);
		EXPECT_EQ(S.m_pCharacter->Core()->m_HookDir, vec2(NewPacket ? 1 : -1, 0));
		EXPECT_EQ(Preview.m_Fire, Sent.m_Fire);
	}
}

TEST_F(PredictionTilePath, HookTeleportUsesNewAimEvenWhenTheCoreClearsLaunchEvents)
{
	m_Map.m_aTele[18] = {1, TILE_TELEINHOOK};
	m_Map.m_aTele[25] = {1, TILE_TELEOUT};
	Initialize();
	for(bool SpecCam : {false, true})
	{
		CRun S(m_Collision, 48, 48);
		EditCharacterCore(S.m_pCharacter, [](CCharacterCore &Core) {
			Core.m_HookState = HOOK_FLYING;
			Core.m_HookPos = vec2(48, 48);
			Core.m_HookDir = vec2(1, 0);
		});
		CNetObj_PlayerInput Held{};
		Held.m_Hook = 1;
		Held.m_TargetY = 1;
		Held.m_PlayerFlags = SpecCam ? PLAYERFLAG_SPEC_CAM : PLAYERFLAG_PLAYING;
		const int Origin = S.m_World.GameTick();
		CQpiFrame Frame;
		auto &Contacts = Frame.Begin(Origin, 0);
		CGameWorld::CInteractionScope Observe(S.m_World, &Contacts);
		S.m_pCharacter->OnPredictedInput(&Held);
		S.m_pCharacter->PreTick();
		ASSERT_TRUE(S.m_pCharacter->Core()->m_NewHook);
		EXPECT_EQ(S.m_pCharacter->Core()->m_TriggeredEvents & COREEVENT_HOOK_LAUNCH, 0);
		if(!SpecCam)
			EXPECT_EQ(S.m_pCharacter->Core()->m_HookDir, vec2(0, 1));
		EXPECT_EQ(Contacts.UsedActionAim(0), !SpecCam);
		Frame.Track(0, -1, -1, -1, -1, -1);
		Frame.Publish(Origin, 0, false, [](int, auto &) {});
		auto Sent = Held;
		Sent.m_TargetY = -1;
		EXPECT_EQ(Frame.NeedsHookAim(Origin + 1, 0, Sent, Held), !SpecCam);
		Contacts.Reset();
		++S.m_World.m_GameTick;
		S.m_pCharacter->PreTick();
		EXPECT_FALSE(Contacts.UsedActionAim(0));
	}
}

TEST_F(PredictionTilePath, HeldHammerUsesAimOnTheThawStepEvenAfterAMiss)
{
	Initialize();
	for(int Direction : {-1, 1})
	{
		CRun S(m_Collision, 48, 48);
		S.ArmGun();
		auto Held = *S.m_pCharacter->LatestInput();
		Held.m_TargetX = Direction;
		S.m_pCharacter->RebaseInput(Held);
		S.m_pCharacter->SetReloadTimer(0);
		S.m_pCharacter->m_FreezeTime = 2;

		auto Target = S.m_Input;
		Target.m_X += 45;
		auto *pTarget = new CCharacter(&S.m_World, 1, &Target);
		S.m_World.InsertEntity(pTarget);
		S.m_World.Teams()->Team(1, S.m_World.Teams()->Team(0));
		pTarget->m_FreezeTime = 10;
		CCharacterInteractions Contacts;
		CGameWorld::CInteractionScope Observe(S.m_World, &Contacts);
		S.m_pCharacter->OnDirectInput(&Held);
		EXPECT_FALSE(Contacts.UsedActionAim(0));
		S.m_pCharacter->OnPredictedInput(&Held);
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
		EXPECT_EQ(S.m_pCharacter->GetAttackTick(), S.m_World.GameTick());
		EXPECT_TRUE(Contacts.UsedActionAim(0));
		EXPECT_FALSE(Contacts.UsedActionAim(1));
		EXPECT_EQ(pTarget->Rescuer(), Direction > 0 ? 0 : -1);
	}
}

TEST_F(PredictionTilePath, OnlyCenterPenaltyCountsTowardsGroundedFreezeDelay)
{
	m_Map.SetGameTile(2, 2, TILE_DEATH);
	m_Map.SetGameTile(1, 2, TILE_SOLID);
	Initialize();
	CRun S(m_Collision, 55, 55, 55);
	S.m_pCharacter->m_FreezeTime = 10;
	S.m_pCharacter->m_FreezeAccumulation = 3;
	S.m_pCharacter->PreTick();
	EXPECT_TRUE(S.m_pCharacter->Core()->m_IsInFreeze);
	EXPECT_EQ(S.m_pCharacter->m_FreezeAccumulation, 3);
	m_Collision.SetCollisionAt(55, 55, TILE_FREEZE);
	S.m_pCharacter->PreTick();
	EXPECT_EQ(S.m_pCharacter->m_FreezeAccumulation, 4);
}

TEST_F(PredictionTilePath, DisabledTilePredictionStillUsesOnlyTheDestinationSpeedup)
{
	m_Map.m_aSpeedup[17] = {255, 25, TILE_SPEED_BOOST_OLD, 0, 90};
	m_Map.SetGameTile(2, 1, TILE_FREEZE);
	m_Map.m_aSpeedup[20] = {255, 35, TILE_SPEED_BOOST_OLD, 0, 0};
	m_Map.m_aFront[20].m_Index = TILE_TELE_GUN_ENABLE;
	Initialize();
	CRun S(m_Collision, 16, 144);
	S.m_World.m_WorldConfig.m_PredictTiles = false;
	S.m_pCharacter->m_LastRefillJumps = true;
	S.m_pCharacter->Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(7, 0));
	EXPECT_EQ(S.m_pCharacter->m_TileFIndex, TILE_TELE_GUN_ENABLE);
	EXPECT_FALSE(S.m_pCharacter->Core()->m_HasTelegunGun);
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_TRUE(S.m_pCharacter->m_LastRefillJumps);
}

TEST_F(PredictionTilePath, PreparedMapReplacesAllTeleportGroupsAndFrontStateTogether)
{
	m_Map.m_aTele[17] = {1, TILE_TELEIN};
	m_Map.m_aTele[18] = {1, TILE_TELEOUT};
	m_Map.m_aTele[19] = {1, TILE_TELECHECKOUT};
	m_Map.m_aTele[20] = {1, TILE_TELEINEVIL};
	m_Map.m_aFront[17].m_Index = TILE_LFREEZE;
	Initialize();
	ASSERT_EQ(m_Collision.TeleAllSize(0), 4u);
	for(int i = 0; i < 4; ++i)
		EXPECT_EQ(m_Collision.TeleAllGet(0, i), vec2(48 + i * 32, 48));
	EXPECT_EQ(m_Collision.TeleAllGet(0, 4), vec2(-1, -1));

	CPathMap NewMap;
	NewMap.m_aTele[17] = {255, TILE_TELEIN};
	NewMap.m_aTele[26] = {255, TILE_TELEOUT};
	NewMap.m_aFront[17].m_Index = TILE_EHOOK_ENABLE;
	CLayers NewLayers;
	NewLayers.Init(&NewMap, false);
	CCollision Prepared;
	Prepared.Init(&NewLayers);
	m_Collision.AdoptPrepared(std::move(Prepared), &NewLayers);
	EXPECT_EQ(m_Collision.TeleAllSize(0), 0u);
	EXPECT_EQ(m_Collision.FindTeleCheckpointOuts(255), nullptr);
	EXPECT_EQ(m_Collision.TeleAllSize(254), 2u);
	{
		CRun S(m_Collision, 16, 80);
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->Core()->m_Pos, vec2(336, 48));
		EXPECT_TRUE(S.m_pCharacter->Core()->m_EndlessHook);
		EXPECT_FALSE(S.m_pCharacter->Core()->m_LiveFrozen);
	}
	m_Collision.Unload();
	EXPECT_EQ(m_Collision.TeleAllSize(254), 0u);
}

TEST(PredictionCharacterTiming, DeathRequiresServerSupportAndResetsOnSnapshot)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(2, 2, TILE_DEATH);
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	CScenario S(100, WEAPON_HAMMER, &Collision);
	S.m_World.m_WorldConfig.m_PredictDDRace = true;
	S.m_World.m_WorldConfig.m_PredictTiles = true;
	S.m_Input.m_X = 80;
	S.m_Input.m_Y = 80;
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.m_pCharacter->Tick();
	EXPECT_FALSE(S.m_pCharacter->IsPredictedDead());
	S.m_World.m_WorldConfig.m_PredictDeath = true;
	S.m_pCharacter->Tick();
	EXPECT_TRUE(S.m_pCharacter->IsPredictedDead());
	EXPECT_EQ(S.m_World.GetCharacterById(0), S.m_pCharacter);
	EXPECT_EQ(S.m_World.GetAliveCharacterById(0), nullptr);
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	EXPECT_FALSE(S.m_pCharacter->IsPredictedDead());
	EXPECT_EQ(S.m_World.GetAliveCharacterById(0), S.m_pCharacter);
	EXPECT_EQ(S.m_World.m_Core.m_apCharacters[0], S.m_pCharacter->Core());
}

TEST_F(PredictionTilePath, PracticeDeathTileFreezesWithoutRemovingTeeFromDuoPhysics)
{
	m_Map.SetGameTile(2, 2, TILE_DEATH);
	Initialize();
	CRun S(m_Collision, 80, 80, 80);
	S.m_World.m_WorldConfig.m_PredictDeath = true;
	CNetObj_DDNetCharacter Extended{};
	Extended.m_Flags = CHARACTERFLAG_PRACTICE_MODE | CHARACTERFLAG_WEAPON_HAMMER;
	Extended.m_Jumps = 2;
	S.m_pCharacter->Read(&S.m_Input, &Extended, true);
	CNetObj_Character Dummy = S.m_Input;
	Dummy.m_X = 208;
	Dummy.m_HookedPlayer = 0;
	Dummy.m_HookState = HOOK_GRABBED;
	Dummy.m_HookX = Dummy.m_HookY = 80;
	auto *pDummy = new CCharacter(&S.m_World, 1, &Dummy);
	S.m_World.InsertEntity(pDummy, true);
	S.m_World.Tick();
	EXPECT_EQ(S.m_World.GetAliveCharacterById(0), S.m_pCharacter);
	EXPECT_GT(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_TRUE(S.m_pCharacter->Core()->m_AttachedPlayers.contains(1));
	EXPECT_GT(S.m_pCharacter->Core()->m_Vel.x, 0.0f);
	EXPECT_EQ(pDummy->Core()->HookedPlayer(), 0);
}

TEST(PredictionCharacterTiming, DeadInputsCannotFireAndConsumedShortPressDoesNotReplayOnRecovery)
{
	CScenario S(0, WEAPON_GUN);
	S.m_World.m_GameTick = 60;
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.m_pCharacter->SetReloadTimer(0);
	S.ArmGun();
	S.m_pCharacter->SetPredictedDead(true);
	S.m_pCharacter->FireWeapon();
	auto Input = *S.m_pCharacter->LatestInput();
	for(int Fire : {2, 3, 4})
	{
		Input.m_Fire = Fire;
		S.m_pCharacter->OnDirectInput(&Input);
	}
	EXPECT_EQ(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.m_pCharacter->SetReloadTimer(0);
	S.m_pCharacter->FireWeapon();
	EXPECT_EQ(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	Input.m_Fire = 5;
	S.m_pCharacter->OnDirectInput(&Input);
	EXPECT_NE(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
}

TEST(PredictionCharacterTiming, EditingRetainedTeeCannotReviveOrReconnectItsHook)
{
	CScenario S;
	auto *pOther = new CCharacter(&S.m_World, 1, &S.m_Input);
	S.m_World.InsertEntity(pOther);
	auto *pMain = S.m_pCharacter;
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	ASSERT_TRUE(pMain->Freeze(3));
	ASSERT_TRUE(pMain->Unfreeze(1));
	ASSERT_EQ(pMain->Rescuer(), 1);
	EditCharacterCore(pMain, [](CCharacterCore &Core) { Core.SetHookedPlayer(1); });
	ASSERT_TRUE(pOther->Core()->m_AttachedPlayers.contains(0));
	pMain->SetPredictedDead(true);
	EXPECT_EQ(pMain->Rescuer(), -1);
	EXPECT_FALSE(pOther->Core()->m_AttachedPlayers.contains(0));
	EXPECT_FALSE(pMain->Freeze(3));
	pMain->m_FreezeTime = 10;
	EXPECT_FALSE(pMain->Unfreeze(1));
	EXPECT_EQ(pMain->m_FreezeTime, 10);
	EditCharacterCore(pMain, [](CCharacterCore &Core) {
		Core.m_Pos = vec2(500, 400);
		Core.m_HookState = HOOK_GRABBED;
		Core.SetHookedPlayer(1);
	});
	EXPECT_EQ(pMain->Core()->m_Pos, vec2(500, 400));
	EXPECT_EQ(pMain->Core()->HookedPlayer(), -1);
	EXPECT_FALSE(pOther->Core()->m_AttachedPlayers.contains(0));
	EXPECT_EQ(S.m_World.GetAliveCharacterById(0), nullptr);
	pMain->SetPredictedDead(false);
	EXPECT_TRUE(pMain->Unfreeze(1));
	EXPECT_EQ(pMain->Rescuer(), 1);
}

TEST(PredictionCharacterTiming, CrossedSwitchesControlTheFreezeBetweenThemInTravelOrder)
{
	CPredictionCollisionMap Map;
	auto *pSwitch = static_cast<CSwitchTile *>(Map.GetData(1));
	for(int X : {1, 2, 3})
		pSwitch[16 + X].m_Number = 1;
	pSwitch[17].m_Type = TILE_SWITCHOPEN;
	pSwitch[18].m_Type = TILE_LFREEZE;
	pSwitch[19].m_Type = TILE_SWITCHCLOSE;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);

	for(bool Reverse : {false, true})
	{
		SCOPED_TRACE(Reverse);
		CScenario S(100, WEAPON_HAMMER, &Collision);
		S.m_World.InitSwitchers(Collision.m_HighestSwitchNumber);
		S.m_World.m_WorldConfig.m_PredictDDRace = true;
		S.m_World.m_WorldConfig.m_PredictTiles = true;
		S.m_Input.m_X = Reverse ? 16 : 144;
		S.m_Input.m_Y = 48;
		S.m_pCharacter->Read(&S.m_Input, nullptr, true);
		S.m_pCharacter->m_PrevPos = vec2(Reverse ? 144 : 16, 48);
		const int Team = S.m_pCharacter->Team();
		S.m_World.ApplySwitchState(1, Team, Reverse, 0);
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->Core()->m_LiveFrozen, !Reverse);
		EXPECT_EQ(S.m_World.Switchers()[1].m_aStatus[Team], Reverse);
	}
}

TEST(PredictionCharacterTiming, EmptyCrossingStillHandlesTheCurrentTileAtIndexZero)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(0, 0, TILE_LFREEZE);
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	CScenario S(100, WEAPON_HAMMER, &Collision);
	S.m_World.m_WorldConfig.m_PredictDDRace = true;
	S.m_World.m_WorldConfig.m_PredictTiles = true;
	S.m_Input.m_X = 16;
	S.m_Input.m_Y = 16;
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.m_pCharacter->m_PrevPos = vec2(8, 16);
	S.m_pCharacter->Tick();
	EXPECT_TRUE(S.m_pCharacter->Core()->m_LiveFrozen);
}

TEST(PredictionCharacterTiming, RemoteJumpHoldFollowsSnapshotAcrossTicks)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	CScenario S(100, WEAPON_HAMMER, &Collision);
	for(int Jumped : {1, 3, 2, 0})
	{
		S.m_Input.m_Jumped = Jumped;
		S.m_pCharacter->Read(&S.m_Input, nullptr, false);
		S.m_pCharacter->PreTick();
		EXPECT_EQ(S.m_pCharacter->Core()->m_Input.m_Jump, Jumped & 1);
		S.m_World.m_GameTick++;
	}
}

TEST(PredictionCharacterTiming, OldNinjaActivationAtOppositeTickExtremeExpires)
{
	CScenario S;
	S.m_pCharacter->GiveNinja();
	S.m_pCharacter->SetNinjaActivationTick(std::numeric_limits<int>::min());
	S.m_pCharacter->SetNinjaCurrentMoveTime(0);
	S.m_World.m_GameTick = std::numeric_limits<int>::max();
	S.m_pCharacter->HandleNinja();
	EXPECT_FALSE(S.m_pCharacter->GetWeaponGot(WEAPON_NINJA));
	EXPECT_EQ(S.m_pCharacter->GetActiveWeapon(), WEAPON_HAMMER);
}

TEST(PredictionCharacterTiming, NinjaDurationKeepsStrictFifteenSecondBoundary)
{
	// 生产武器数据为15秒，固定50tick/s；零移动阶段不访问地图。
	for(const auto &[Activation, Expired] : {std::pair{250, false}, {249, true}})
	{
		SCOPED_TRACE(Activation);
		CScenario S(1000);
		S.m_pCharacter->GiveNinja();
		S.m_pCharacter->SetNinjaActivationTick(Activation);
		S.m_pCharacter->SetNinjaCurrentMoveTime(0);
		S.m_pCharacter->HandleNinja();
		EXPECT_EQ(S.m_pCharacter->GetWeaponGot(WEAPON_NINJA), !Expired);
	}
}

TEST(PredictionCharacterTiming, FutureNinjaActivationDoesNotExpireEarly)
{
	CScenario S;
	S.m_pCharacter->GiveNinja();
	S.m_pCharacter->SetNinjaActivationTick(std::numeric_limits<int>::max());
	S.m_pCharacter->SetNinjaCurrentMoveTime(0);
	S.m_pCharacter->HandleNinja();
	EXPECT_TRUE(S.m_pCharacter->GetWeaponGot(WEAPON_NINJA));
}

TEST(PredictionCharacterTiming, WideFutureReloadKeepsGunBlocked)
{
	CScenario S(0, WEAPON_GUN);
	S.m_World.TuningList()->m_GunFireDelay = 2000.0f;
	S.m_World.m_GameTick = 60;
	S.m_Input.m_AttackTick = std::numeric_limits<int>::max();
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.ArmGun();
	S.m_pCharacter->FireWeapon();
	S.m_pCharacter->HandleWeapons();
	S.m_pCharacter->FireWeapon();
	EXPECT_EQ(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	EXPECT_EQ(S.m_pCharacter->GetAttackTick(), std::numeric_limits<int>::max());
}

TEST(PredictionCharacterTiming, OrdinaryReloadWaitsUntilTheLastRemainingStep)
{
	CScenario S(0, WEAPON_GUN);
	S.m_World.TuningList()->m_GunFireDelay = 200.0f;
	S.m_World.m_GameTick = 60;
	S.m_Input.m_AttackTick = 55;
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.ArmGun();
	for(int Step = 0; Step < 4; ++Step)
		S.m_pCharacter->HandleWeapons();
	S.m_pCharacter->FireWeapon();
	ASSERT_EQ(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	S.m_pCharacter->HandleWeapons();
	S.m_pCharacter->FireWeapon();
	EXPECT_NE(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	EXPECT_EQ(S.m_pCharacter->GetAttackTick(), 60);
}

TEST(PredictionCharacterTiming, JetpackUsesHeldAimDuringReloadButNotWhenFrozenOrWithoutThrust)
{
	for(int Direction : {-1, 1})
	{
		CScenario S(100, WEAPON_GUN);
		S.m_World.TuningList()->m_JetpackStrength = 400.0f;
		S.m_pCharacter->Read(&S.m_Input, nullptr, true);
		S.ArmGun();
		auto Held = *S.m_pCharacter->LatestInput();
		Held.m_TargetX = Direction;
		S.m_pCharacter->RebaseInput(Held);
		S.m_pCharacter->SetReloadTimer(9);
		CCharacterInteractions Contacts;
		CGameWorld::CInteractionScope Observe(S.m_World, &Contacts);
		S.m_pCharacter->OnDirectInput(&Held);
		EXPECT_FALSE(Contacts.UsedActionAim(0));
		S.m_pCharacter->HandleWeapons();
		EXPECT_TRUE(Contacts.UsedActionAim(0));
		EXPECT_LT(S.m_pCharacter->Core()->m_Vel.x * Direction, 0.0f);

		Contacts.Reset();
		S.m_pCharacter->m_FreezeTime = 10;
		S.m_pCharacter->HandleWeapons();
		EXPECT_FALSE(Contacts.UsedActionAim(0));
		S.m_pCharacter->m_FreezeTime = 0;
		S.m_World.TuningList()->m_JetpackStrength = 0.0f;
		S.m_pCharacter->HandleWeapons();
		EXPECT_FALSE(Contacts.UsedActionAim(0));
		EXPECT_EQ(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	}
}

TEST(PredictionCharacterTiming, HeldGrenadeOnlyUsesLiveAimOnTheActualShot)
{
	for(bool SpecCam : {false, true})
	{
		CScenario S(100, WEAPON_GRENADE);
		S.ArmGun();
		auto Held = *S.m_pCharacter->LatestInput();
		S.m_pCharacter->RebaseInput(Held);
		S.m_pCharacter->SetReloadTimer(1);
		CCharacterInteractions Contacts;
		CGameWorld::CInteractionScope Observe(S.m_World, &Contacts);
		S.m_pCharacter->OnDirectInput(&Held);
		S.m_pCharacter->HandleWeapons();
		EXPECT_FALSE(Contacts.UsedActionAim(0));
		EXPECT_EQ(S.m_pCharacter->GetReloadTimer(), 0);
		S.m_pCharacter->SetWeaponAmmo(WEAPON_GRENADE, 0);
		S.m_pCharacter->OnDirectInput(&Held);
		EXPECT_FALSE(Contacts.UsedActionAim(0));
		S.m_pCharacter->SetWeaponAmmo(WEAPON_GRENADE, -1);

		Held.m_TargetX = -1;
		Held.m_PlayerFlags = SpecCam ? PLAYERFLAG_SPEC_CAM : PLAYERFLAG_PLAYING;
		S.m_pCharacter->OnDirectInput(&Held);
		EXPECT_EQ(Contacts.UsedActionAim(0), !SpecCam);
		const auto *pShot = static_cast<CProjectile *>(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next());
		ASSERT_NE(pShot, nullptr);
		EXPECT_FLOAT_EQ(pShot->GetDirection().x, SpecCam ? 1.0f : -1.0f);
	}
}

TEST(PredictionCharacterTiming, FreshWeaponHistoryAtUpperTickDoesNotReconstructReload)
{
	CScenario S(std::numeric_limits<int>::max() - 10, WEAPON_GUN);
	S.m_World.TuningList()->m_GunFireDelay = 200.0f;
	S.m_World.m_GameTick = std::numeric_limits<int>::max();
	S.m_Input.m_AttackTick = std::numeric_limits<int>::max();
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.ArmGun();
	S.m_pCharacter->FireWeapon();
	EXPECT_NE(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
}

TEST(PredictionCharacterTiming, ReloadReconstructionKeepsStrictHistoryThreshold)
{
	for(const auto &[Tick, CanFire] : {std::pair{50, true}, {51, false}})
	{
		SCOPED_TRACE(Tick);
		CScenario S(0, WEAPON_GUN);
		S.m_World.TuningList()->m_GunFireDelay = 200.0f;
		S.m_World.m_GameTick = Tick;
		S.m_Input.m_AttackTick = 100;
		S.m_pCharacter->Read(&S.m_Input, nullptr, true);
		S.ArmGun();
		S.m_pCharacter->FireWeapon();
		EXPECT_EQ(CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PROJECTILE).Next() != nullptr, CanFire);
	}
}

TEST(PredictionCharacterTiming, ReplayingTheSameFireInputReusesTheProjectileAfterRollback)
{
	CScenario Source(0, WEAPON_GUN);
	Source.m_World.m_GameTick = 60;
	Source.m_pCharacter->Read(&Source.m_Input, nullptr, true);
	Source.m_pCharacter->SetReloadTimer(0);
	Source.ArmGun();

	CPredictionTestWorld Prediction;
	ASSERT_TRUE(Prediction.CopyWorld(&Source.m_World));
	ASSERT_NE(Prediction.GetCharacterById(0), nullptr);
	Prediction.GetCharacterById(0)->FireWeapon();
	auto *pShot = CGameWorld::CEntityIterator(&Prediction, CGameWorld::ENTTYPE_PROJECTILE).Next();
	ASSERT_NE(pShot, nullptr);
	const void *pStorage = pShot;
	pShot->SetLastRenderTick(60);
	ASSERT_TRUE(Prediction.CopyWorld(&Source.m_World));
	EXPECT_EQ(CGameWorld::CEntityIterator(&Prediction, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	ASSERT_NE(Prediction.GetCharacterById(0), nullptr);
	size_t Attempts;
	{
		CPredictionAllocationFailure Count(std::numeric_limits<size_t>::max());
		Prediction.GetCharacterById(0)->FireWeapon();
		Attempts = Count.Attempts();
	}
	EXPECT_EQ(Attempts, 0u);
	auto *pReplayed = CGameWorld::CEntityIterator(&Prediction, CGameWorld::ENTTYPE_PROJECTILE).Next();
	ASSERT_NE(pReplayed, nullptr);
	EXPECT_EQ(static_cast<const void *>(pReplayed), pStorage);
	EXPECT_EQ(pReplayed->LastRenderTick(), -1);
	EXPECT_EQ(pReplayed->m_pParent, nullptr);
	EXPECT_EQ(pReplayed->NextEntity(), nullptr);
	EXPECT_EQ(static_cast<CProjectile *>(pReplayed)->GetOwner(), 0);
	EXPECT_EQ(static_cast<CProjectile *>(pReplayed)->GetStartTick(), 60);
}

TEST(PredictionCharacterTiming, WorldCopiesKeepWideReloadBlocking)
{
	CScenario S(0, WEAPON_GUN);
	S.m_World.TuningList()->m_GunFireDelay = 2000.0f;
	S.m_World.m_GameTick = 60;
	S.m_Input.m_AttackTick = std::numeric_limits<int>::max();
	S.m_pCharacter->Read(&S.m_Input, nullptr, true);
	S.ArmGun();
	CPredictionTestWorld Linked, Clean;
	ASSERT_TRUE(Linked.CopyWorld(&S.m_World));
	ASSERT_TRUE(Clean.CopyWorldClean(&S.m_World));
	for(CGameWorld *pWorld : {&Linked, &Clean})
	{
		auto *pCharacter = pWorld->GetCharacterById(0);
		ASSERT_NE(pCharacter, nullptr);
		pCharacter->FireWeapon();
		EXPECT_EQ(CGameWorld::CEntityIterator(pWorld, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
		EXPECT_EQ(pCharacter->GetAttackTick(), std::numeric_limits<int>::max());
	}
}

TEST(PredictionCharacterTiming, FreezePublishesNormalDurationAndDeadlineTogether)
{
	CScenario S;
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	ASSERT_TRUE(S.m_pCharacter->Freeze(2));
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 100);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, 100);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 200);
}

TEST(PredictionCharacterTiming, FreezeKeepsStrictCooldownThreshold)
{
	for(const auto &[Tick, Accepted] : {std::pair{50, false}, {51, true}})
	{
		CScenario S(Tick);
		S.m_World.m_WorldConfig.m_PredictFreeze = true;
		EXPECT_EQ(S.m_pCharacter->Freeze(1), Accepted);
		EXPECT_EQ(S.m_pCharacter->m_FreezeTime, Accepted ? 50 : 0);
	}
}

TEST(PredictionCharacterTiming, DDRaceFirstFreezeIsImmediateButRefreshKeepsStrictCooldown)
{
	for(int Tick : {0, 1, 49, 50, 51})
	{
		SCOPED_TRACE(Tick);
		CScenario S(Tick);
		S.m_World.m_WorldConfig.m_PredictFreeze = true;
		S.m_World.m_WorldConfig.m_PredictDDRace = true;
		ASSERT_TRUE(S.m_pCharacter->Freeze(3));
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, Tick);
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, Tick + 150);
		S.m_World.m_GameTick += SERVER_TICK_SPEED;
		EXPECT_FALSE(S.m_pCharacter->Freeze(3));
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, Tick + 150);
		++S.m_World.m_GameTick;
		EXPECT_TRUE(S.m_pCharacter->Freeze(3));
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, S.m_World.GameTick() + 150);
	}
}

TEST(PredictionCharacterTiming, DDRaceRefreezeAfterEarlyHammerWakeupClearsRescue)
{
	CScenario S(17);
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	S.m_World.m_WorldConfig.m_PredictDDRace = true;
	ASSERT_TRUE(S.m_pCharacter->Freeze(3));
	ASSERT_TRUE(S.m_pCharacter->Unfreeze(1));
	ASSERT_EQ(S.m_pCharacter->Rescuer(), 1);
	ASSERT_TRUE(S.m_pCharacter->Freeze(2));
	EXPECT_EQ(S.m_pCharacter->Rescuer(), -1);
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 100);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 117);
}

TEST(PredictionCharacterTiming, MinimumGameTickDoesNotWrapFreezeCooldownIntoTheFuture)
{
	CScenario S(std::numeric_limits<int>::min());
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	EXPECT_FALSE(S.m_pCharacter->Freeze(1));
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, 0);
}

TEST(PredictionCharacterTiming, UnrepresentableFreezeDeadlineKeepsExistingState)
{
	CScenario S(std::numeric_limits<int>::max() - 49);
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	S.m_pCharacter->m_FreezeTime = 10;
	EditCharacterCore(S.m_pCharacter, [](CCharacterCore &Core) { Core.m_FreezeEnd = 123; });
	EXPECT_FALSE(S.m_pCharacter->Freeze(1));
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 10);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 123);
}

TEST(PredictionCharacterTiming, ExactUpperFreezeDeadlineIsStillAccepted)
{
	CScenario S(std::numeric_limits<int>::max() - 50);
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	ASSERT_TRUE(S.m_pCharacter->Freeze(1));
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 50);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, std::numeric_limits<int>::max());
}

TEST(PredictionCharacterTiming, DeepFreezeKeepsInfiniteDeadlineAndWideLocalDuration)
{
	CScenario S;
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	EditCharacterCore(S.m_pCharacter, [](CCharacterCore &Core) { Core.m_DeepFrozen = true; });
	ASSERT_TRUE(S.m_pCharacter->Freeze(std::numeric_limits<int>::max()));
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 107374182350LL);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, -1);
}

TEST(PredictionCharacterTiming, StrongerExistingFreezeIsNotShortened)
{
	CScenario S;
	S.m_World.m_WorldConfig.m_PredictFreeze = true;
	S.m_pCharacter->m_FreezeTime = 150;
	EXPECT_FALSE(S.m_pCharacter->Freeze(2));
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 150);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, 0);
}

TEST(PredictionCharacterTiming, SnapshotFreezeRemainingTimeKeepsFullTickDifference)
{
	CScenario S;
	S.ReadFreezeEnd(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 4294967295LL);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, std::numeric_limits<int>::max());
}

TEST(PredictionCharacterTiming, AlreadyExpiredSnapshotKeepsOneRemainingStep)
{
	CScenario S;
	S.ReadFreezeEnd(200, 100);
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 1);
}

TEST(PredictionCharacterTiming, RefreezeDuringRescueTickDropsPreviousRescuerWithoutChangingTilePhysics)
{
	for(int Tile : {TILE_DFREEZE, TILE_LFREEZE})
	{
		SCOPED_TRACE(Tile);
		CPredictionCollisionMap Map;
		Map.SetGameTile(2, 2, Tile);
		CLayers Layers;
		Layers.Init(&Map, false);
		CCollision Collision;
		Collision.Init(&Layers);
		CScenario S(100, WEAPON_HAMMER, &Collision);
		S.m_World.m_WorldConfig.m_PredictDDRace = true;
		S.m_World.m_WorldConfig.m_PredictTiles = true;
		S.m_World.m_WorldConfig.m_PredictFreeze = true;
		S.m_Input.m_X = S.m_Input.m_Y = 80;
		S.m_pCharacter->Read(&S.m_Input, nullptr, true);
		S.m_pCharacter->m_PrevPos = vec2(80, 80);
		ASSERT_TRUE(S.m_pCharacter->Freeze(3));
		ASSERT_TRUE(S.m_pCharacter->Unfreeze(1));
		ASSERT_EQ(S.m_pCharacter->Rescuer(), 1);
		S.m_pCharacter->Tick();
		EXPECT_EQ(S.m_pCharacter->Core()->m_DeepFrozen, Tile == TILE_DFREEZE);
		EXPECT_EQ(S.m_pCharacter->Core()->m_LiveFrozen, Tile == TILE_LFREEZE);
		EXPECT_EQ(S.m_pCharacter->Rescuer(), -1);
		EditCharacterCore(S.m_pCharacter, [](CCharacterCore &Core) {
			Core.m_DeepFrozen = false;
			Core.m_LiveFrozen = false;
		});
		EXPECT_EQ(S.m_pCharacter->Rescuer(), -1);
	}
}

TEST(PredictionCharacterTiming, DeathClearsFreezeDeadlineAndCorrectionBeforeNextSnapshot)
{
	for(int Deadline : {150, -1})
	{
		SCOPED_TRACE(Deadline);
		CScenario S;
		S.ReadFreezeEnd(100, Deadline);
		S.m_pCharacter->m_FreezeAccumulation = 4;
		S.m_pCharacter->m_AliveAccumulation = -3;
		S.m_pCharacter->m_CanMoveInFreeze = true;
		ASSERT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, Deadline);
		S.m_pCharacter->ResetPrediction();
		EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, 0);
		EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 0);
		EXPECT_FALSE(S.m_pCharacter->Core()->m_DeepFrozen);
		EXPECT_FALSE(S.m_pCharacter->m_CanMoveInFreeze);
		EXPECT_EQ(S.m_pCharacter->m_FreezeAccumulation, 0);
		EXPECT_EQ(S.m_pCharacter->m_AliveAccumulation, 0);
	}
}

TEST(PredictionCharacterTiming, UnfreezeClearsWideCounterAndFiniteCoreDeadline)
{
	CScenario S;
	S.ReadFreezeEnd(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
	ASSERT_TRUE(S.m_pCharacter->Unfreeze());
	EXPECT_EQ(S.m_pCharacter->m_FreezeTime, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeStart, 0);
	EXPECT_EQ(S.m_pCharacter->Core()->m_FreezeEnd, 0);
}

TEST(PredictionCharacterTiming, WorldCopiesKeepWideFreezeCounterAndIntCoreDeadline)
{
	CScenario S;
	S.ReadFreezeEnd(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
	CPredictionTestWorld Linked, Clean;
	ASSERT_TRUE(Linked.CopyWorld(&S.m_World));
	ASSERT_TRUE(Clean.CopyWorldClean(&S.m_World));
	for(CGameWorld *pWorld : {&Linked, &Clean})
	{
		auto *pCharacter = pWorld->GetCharacterById(0);
		ASSERT_NE(pCharacter, nullptr);
		EXPECT_EQ(pCharacter->m_FreezeTime, 4294967295LL);
		EXPECT_EQ(pCharacter->Core()->m_FreezeEnd, std::numeric_limits<int>::max());
	}
}

namespace
{
	class PredictionLegacyHookOrder : public testing::Test
	{
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;

	protected:
		static constexpr int HOOKER = 1;
		static constexpr int TARGET = MAX_CLIENTS - 1;
		CPredictionTestWorld m_World;
		CTeamsCore m_Teams;
		CCharOrder m_Order;
		CNetObj_Character m_From{};
		CNetObj_Character m_To{};
		CNetObj_Character m_FromCur{};
		CNetObj_Character m_ToCur{};

		void SetUp() override
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_World.Init(&m_Collision, m_World.TuningList(), nullptr);
			m_Teams.Team(HOOKER, 1);
			m_Teams.Team(TARGET, 1);
			m_From.m_X = 80;
			m_To.m_X = 180;
			m_From.m_Y = m_To.m_Y = 128;
			m_From.m_HookState = HOOK_GRABBED;
			m_From.m_HookedPlayer = TARGET;
			m_From.m_HookX = m_To.m_X;
			m_From.m_HookY = m_To.m_Y;
			m_To.m_HookedPlayer = -1;
			m_FromCur = m_From;
			m_ToCur = m_To;

			m_World.NetObjBegin(m_Teams, HOOKER);
			m_World.NetCharAdd(HOOKER, &m_From, nullptr, 0, true, true);
			m_World.NetCharAdd(TARGET, &m_To, nullptr, 0, false, true);
			ASSERT_TRUE(m_World.NetObjEnd());
			ASSERT_NE(m_World.GetCharacterById(HOOKER), nullptr);
			ASSERT_NE(m_World.GetCharacterById(TARGET), nullptr);
			EditCharacterCore(m_World.GetCharacterById(HOOKER), [](CCharacterCore &Core) {
				Core.m_Tuning.m_Gravity = 0.0f;
				Core.m_Tuning.m_AirFriction = 1.0f;
				Core.m_Tuning.m_HookLength = 200.0f;
				Core.m_Tuning.m_HookDragAccel = 4.0f;
			});
			EditCharacterCore(m_World.GetCharacterById(TARGET), [](CCharacterCore &Core) {
				Core.m_Tuning.m_Gravity = 0.0f;
				Core.m_Tuning.m_AirFriction = 0.5f;
			});
		}

		void Sample(int TargetVelocity, int LocalId = HOOKER, int Tick = 100, int PrevTick = 99)
		{
			m_ToCur.m_VelX = TargetVelocity;
			m_Order.DetectStrongHook(m_World, m_Teams, LocalId, PrevTick, Tick,
				{HOOKER, m_From, m_FromCur}, {TARGET, m_To, m_ToCur});
		}
	};
}

TEST_F(PredictionLegacyHookOrder, IndividualTuningAndHookSurviveBothSimulations)
{
	// 相距 100，拉力为 3。目标后执行时空气摩擦把速度减半，先执行时速度保留为 -3。
	ASSERT_TRUE(m_Order.HasStrongAgainst(HOOKER, TARGET));
	Sample(-384);
	EXPECT_EQ(m_Order.m_Ids.front(), TARGET);
	Sample(-768, HOOKER, 112, 111);
	EXPECT_EQ(m_Order.m_Ids.back(), TARGET);
}

TEST_F(PredictionLegacyHookOrder, LocalTargetKeepsRelativeOrderWithBystanders)
{
	Sample(-384, TARGET);
	EXPECT_EQ(m_Order.m_Ids.front(), 0);
	EXPECT_EQ(m_Order.m_Ids.back(), HOOKER);
	Sample(-768, TARGET, 112, 111);
	EXPECT_EQ(m_Order.m_Ids.front(), HOOKER);
	EXPECT_EQ(m_Order.m_Ids.back(), TARGET);
}

TEST_F(PredictionLegacyHookOrder, ChangedInputAndDiscardedSnapshotDoNotConsumeSampleWindow)
{
	const auto Initial = m_Order.m_Ids;
	m_FromCur.m_HookedPlayer = 0;
	Sample(-384);
	m_FromCur.m_HookedPlayer = TARGET;
	m_ToCur.m_Direction = 1;
	Sample(-384);
	m_ToCur.m_Direction = 0;
	Sample(-384, HOOKER, 100, std::numeric_limits<int>::min());
	Sample(-384, HOOKER, 100, 101);
	EXPECT_EQ(m_Order.m_Ids, Initial);
	Sample(-384);
	EXPECT_EQ(m_Order.m_Ids.front(), TARGET);
}

TEST_F(PredictionLegacyHookOrder, RepeatedSnapshotKeepsOrderUntilCooldownOrReset)
{
	Sample(-384);
	Sample(-768, HOOKER, 111, 110);
	EXPECT_EQ(m_Order.m_Ids.front(), TARGET);
	m_Order.Reset();
	Sample(-384);
	EXPECT_EQ(m_Order.m_Ids.front(), TARGET);
}

TEST_F(PredictionLegacyHookOrder, CurrentTeamAndHookPermissionsConstrainThePair)
{
	const auto Initial = m_Order.m_Ids;
	m_Teams.Team(TARGET, 2);
	Sample(-384);
	EXPECT_EQ(m_Order.m_Ids, Initial);
	m_Teams.Team(TARGET, 1);
	m_Teams.SetSolo(TARGET, true);
	Sample(-384, HOOKER, 112, 111);
	EXPECT_EQ(m_Order.m_Ids, Initial);
	m_Teams.SetSolo(TARGET, false);
	EditCharacterCore(m_World.GetCharacterById(HOOKER), [](CCharacterCore &Core) { Core.m_HookHitDisabled = true; });
	Sample(-384, HOOKER, 124, 123);
	EXPECT_EQ(m_Order.m_Ids, Initial);
}

TEST_F(PredictionLegacyHookOrder, UncertainVelocityOrDisabledWeakHookPreservesOrder)
{
	const auto Initial = m_Order.m_Ids;
	m_World.m_WorldConfig.m_NoWeakHookAndBounce = true;
	Sample(-384);
	EXPECT_EQ(m_Order.m_Ids, Initial);
	m_World.m_WorldConfig.m_NoWeakHookAndBounce = false;
	Sample(-385, HOOKER, 112, 111);
	EXPECT_EQ(m_Order.m_Ids, Initial);
	EditCharacterCore(m_World.GetCharacterById(TARGET), [](CCharacterCore &Core) { Core.m_Tuning.m_AirFriction = 1.0f; });
	Sample(-768, HOOKER, 124, 123);
	EXPECT_EQ(m_Order.m_Ids, Initial);
}

TEST_F(PredictionLegacyHookOrder, ProbeDoesNotReleaseRealHooksOrPublishCollisions)
{
	const auto *pFrom = m_World.GetCharacterById(HOOKER);
	const auto *pTo = m_World.GetCharacterById(TARGET);
	ASSERT_TRUE(pTo->Core()->m_AttachedPlayers.contains(HOOKER));
	// 实际预测仍挂在远处。临时快照中双方贴身且目标也钩住本地玩家。
	m_To.m_X = 100;
	m_To.m_HookedPlayer = HOOKER;
	m_To.m_HookState = HOOK_GRABBED;
	m_ToCur = m_To;
	Sample(0);
	EXPECT_EQ(pFrom->Core()->HookedPlayer(), TARGET);
	EXPECT_EQ(pTo->Core()->HookedPlayer(), -1);
	EXPECT_TRUE(pTo->Core()->m_AttachedPlayers.contains(HOOKER));
	EXPECT_TRUE(pFrom->Core()->m_AttachedPlayers.empty());
	EXPECT_FALSE(pTo->IsInterfering());
	EXPECT_EQ(pTo->Core()->m_Pos, vec2(180, 128));
	EXPECT_EQ(pTo->Core()->m_Vel, vec2(0, 0));
}
