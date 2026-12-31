#include <game/client/client_scene.h>
#include <game/client/prediction/render_frame.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

#include <limits>
#include <numbers>

namespace
{
	class CCharacterPublication : public testing::Test
	{
	protected:
		using ESource = CClientScene::ESource;
		struct SSnapshot
		{
			CNetObj_Character m_Prev{};
			CNetObj_Character m_Cur{};
		};
		struct SCore
		{
			int m_X;
			int m_Angle;
			void Write(CNetObj_CharacterCore *pOut) const
			{
				pOut->m_X = m_X;
				pOut->m_Angle = m_Angle;
			}
		};
		struct SPlayer
		{
			SCore m_PrevPredicted{10, 100};
			SCore m_Predicted{20, 200};
		};

		CClientScene m_Scene;
		SSnapshot m_Snapshot;
		SPlayer m_Player;
		int m_Initializations = 0;

		CClientScene::SCharacter &Publish(int Id, ESource Source, bool Transient = false, const CNetObj_CharacterCore *pAhead = nullptr, const CPoseHistory::SPair &Pose = {})
		{
			return m_Scene.PrepareCharacter(Id, Source, Transient, m_Snapshot, m_Player.m_PrevPredicted, m_Player.m_Predicted, [&](auto &Frame) {
				++m_Initializations;
				Frame.m_Prev = m_Snapshot.m_Prev;
				Frame.m_Cur = m_Snapshot.m_Cur; }, pAhead, Pose);
		}
	};
}

TEST(PlayerPredictions, PreviousKeepsFractionalMotionAndOnlyRoundsWhenWritingTheFrame)
{
	CCharacterCore Core{};
	Core.Reset();
	Core.m_Pos = vec2(64.25f, -13.75f);
	Core.m_Vel = vec2(0.125f, -1.125f);
	Core.m_HookPos = vec2(-12.75f, 8.125f);
	Core.m_HookDir = vec2(0.75f, -0.125f);
	Core.m_HookTick = 19;
	Core.m_HookState = HOOK_GRABBED;
	Core.SetHookedPlayer(MAX_CLIENTS - 1);
	Core.m_Jumped = 2;
	Core.m_Direction = -1;
	Core.m_Angle = 379;
	auto Previous = SPreviousPrediction::Capture(Core);
	Core.Reset();

	EXPECT_EQ(Previous.m_Pos, vec2(64.25f, -13.75f));
	EXPECT_EQ(Previous.m_HookPos, vec2(-12.75f, 8.125f));
	CNetObj_Character Frame{};
	Frame.m_Tick = 837;
	Frame.m_Weapon = WEAPON_GUN;
	Previous.Write(&Frame);
	EXPECT_EQ(Frame.m_Tick, 837);
	EXPECT_EQ(Frame.m_Weapon, WEAPON_GUN);
	EXPECT_EQ(Frame.m_X, 64);
	EXPECT_EQ(Frame.m_Y, -14);
	EXPECT_EQ(Frame.m_VelX, 32);
	EXPECT_EQ(Frame.m_VelY, -288);
	EXPECT_EQ(Frame.m_HookX, -13);
	EXPECT_EQ(Frame.m_HookY, 8);
	EXPECT_EQ(Frame.m_HookDx, 192);
	EXPECT_EQ(Frame.m_HookDy, -32);
	EXPECT_EQ(Frame.m_HookTick, 19);
	EXPECT_EQ(Frame.m_HookState, HOOK_GRABBED);
	EXPECT_EQ(Frame.m_HookedPlayer, MAX_CLIENTS - 1);
	EXPECT_EQ(Frame.m_Jumped, 2);
	EXPECT_EQ(Frame.m_Direction, -1);
	EXPECT_EQ(Frame.m_Angle, 379);
}

TEST(PlayerPredictions, PausedMotionPreservesTheWeaponSetAndRejectsAnInvalidHookTarget)
{
	CCharacterCore Core{};
	Core.m_aWeapons[WEAPON_GRENADE].m_Got = true;
	Core.SetHookedPlayer(8);
	auto Previous = SPreviousPrediction::Capture(Core);
	Core.m_aWeapons[WEAPON_GRENADE].m_Got = false;

	CNetObj_Character Frame{};
	Frame.m_X = -30;
	Frame.m_VelY = 96;
	Frame.m_HookedPlayer = MAX_CLIENTS;
	Frame.m_Weapon = WEAPON_LASER;
	Previous.ReadPaused(Frame);
	EXPECT_EQ(Previous.m_Pos, vec2(-30, 0));
	EXPECT_EQ(Previous.m_Vel, vec2(0, 0.375f));
	EXPECT_EQ(Previous.HookedPlayer(), -1);
	EXPECT_TRUE(Previous.m_aHasWeapon[WEAPON_GRENADE]);
	EXPECT_FALSE(Previous.m_aHasWeapon[WEAPON_LASER]);
}

TEST(PlayerPredictions, SameTickReplacesTheEndOnlyAndDiscontinuitiesDiscardTheOldStart)
{
	using EHistory = CPlayerPredictions::EHistory;
	CPlayerPredictions Predictions;
	CCharacterCore Core{};
	Core.m_Pos = vec2(4.25f, 0);
	Core.m_aWeapons[WEAPON_LASER].m_Got = true;
	Predictions.PublishSnapshot(5, Core, EHistory::RESET);
	Core.m_Pos.x = 12.25f;
	Core.m_aWeapons[WEAPON_LASER].m_Got = false;
	Predictions.PublishSnapshot(5, Core, EHistory::SHIFT);
	EXPECT_EQ(Predictions.Interpolate(5, 0.5f), vec2(8.25f, 0));
	Core.m_Pos.x = 20.25f;
	Core.m_FreezeEnd = 127;
	Predictions.PublishSnapshot(5, Core, EHistory::KEEP);
	EXPECT_EQ(Predictions.Interpolate(5, 0.5f), vec2(12.25f, 0));
	EXPECT_TRUE(Predictions.Previous(5).m_aHasWeapon[WEAPON_LASER]);
	EXPECT_EQ(Predictions.Regular(5).m_FreezeEnd, 127);
	Predictions.Current(5).m_Pos = vec2(38, 40);
	EXPECT_EQ(Predictions.Regular(5).m_Pos, vec2(20.25f, 0));

	Core.m_Pos = vec2(1024, 444);
	Predictions.PublishSnapshot(5, Core, EHistory::RESET);
	EXPECT_EQ(Predictions.Interpolate(5, 0.0f), Core.m_Pos);
	EXPECT_FALSE(Predictions.Previous(5).m_aHasWeapon[WEAPON_LASER]);
}

TEST(PlayerPredictions, ResetForReuseOnlyClearsTheDepartingSlotAndNeverModifiesTheSimulatedWorld)
{
	CWorldCore World{};
	CCharacterCore Core{};
	CCharacterCore Target{};
	constexpr int Id = MAX_CLIENTS - 1;
	Core.Init(&World, nullptr);
	Core.m_Id = Id;
	World.m_apCharacters[2] = &Target;
	Core.SetHookedPlayer(2);
	Core.m_aWeapons[WEAPON_SHOTGUN].m_Got = true;
	Core.m_FreezeEnd = 105;
	Core.m_Pos = vec2(40, 90);

	CPlayerPredictions Predictions;
	Predictions.PublishSnapshot(Id, Core, CPlayerPredictions::EHistory::RESET);
	Predictions.PublishSnapshot(2, Core, CPlayerPredictions::EHistory::RESET);
	Predictions.Current(Id).SetHookedPlayer(-1);
	ASSERT_TRUE(Target.m_AttachedPlayers.contains(Id));
	Predictions.Reset(Id);
	EXPECT_EQ(Predictions.Previous(Id).HookedPlayer(), -1);
	EXPECT_FALSE(Predictions.Previous(Id).m_aHasWeapon[WEAPON_SHOTGUN]);
	EXPECT_FALSE(Predictions.Current(Id).m_aWeapons[WEAPON_SHOTGUN].m_Got);
	EXPECT_EQ(Predictions.Regular(Id).m_FreezeEnd, 0);
	EXPECT_EQ(Predictions.Interpolate(Id, 0.5f), vec2(0, 0));
	EXPECT_EQ(Predictions.Previous(2).HookedPlayer(), 2);
	EXPECT_TRUE(Predictions.Current(2).m_aWeapons[WEAPON_SHOTGUN].m_Got);
	EXPECT_EQ(Predictions.Regular(2).m_FreezeEnd, 105);
}

TEST(ClientScene, SpectatorsKeepLastKnownPositionsButNeverDisplayStaleOutlines)
{
	CClientScene Scene;
	constexpr int Last = MAX_CLIENTS - 1;
	Scene.SetSpectator(Last, vec2(23, 67), true);
	Scene.SetSpectator(1, vec2(70, 12), true);
	Scene.SetSpectator(Last, vec2(35, 99), true);
	ASSERT_EQ(Scene.SpectatorCharacters().Size(), 2);
	EXPECT_EQ(*Scene.SpectatorCharacters().begin(), 1);
	Scene.PublishPracticeSpectator(1, false, vec2(0, 0));
	Scene.PublishPracticeSpectator(Last, true, vec2(85, 70));
	EXPECT_FALSE(Scene.SpectatorCharacters().Contains(1));
	EXPECT_EQ(Scene.SpectatorPosition(Last), vec2(85, 70));
	Scene.RestorePracticeSpectators();
	EXPECT_EQ(Scene.SpectatorCharacters().Size(), 2);
	EXPECT_EQ(Scene.SpectatorPosition(Last), vec2(35, 99));
	Scene.Invalidate();
	EXPECT_TRUE(Scene.SpectatorCharacters().Empty());
	EXPECT_EQ(Scene.SpectatorPosition(Last), vec2(35, 99));
	Scene.ResetCharacter(Last);
	EXPECT_EQ(Scene.SpectatorPosition(Last), vec2(0, 0));
}

TEST_F(CCharacterPublication, PracticeSpectatorReplacesBodyAndHookOnlyForThisFrame)
{
	m_Scene.BeginFrame();
	for(const int Id : {2, 64})
	{
		Publish(Id, ESource::PREDICTED_LOCAL, true).m_Cur.m_HookState = HOOK_FLYING;
		const vec2 Pos(Id, 42);
		m_Scene.PublishPracticeSpectator(Id, true, Pos);
		m_Scene.PublishPosition(Id, Pos, true);
		EXPECT_TRUE(m_Scene.SpectatorCharacters().Contains(Id));
		EXPECT_FALSE(m_Scene.Bodies().Contains(Id));
		EXPECT_FALSE(m_Scene.Hooks().Contains(Id));
		EXPECT_EQ(m_Scene.SpectatorPosition(Id), Pos);
	}

	m_Scene.RestorePracticeSpectators();
	m_Scene.BeginFrame();
	for(const int Id : {2, 64})
	{
		Publish(Id, ESource::PREDICTED_LOCAL, true).m_Cur.m_HookState = HOOK_FLYING;
		m_Scene.PublishPracticeSpectator(Id, false, vec2(9, 9));
		m_Scene.PublishPosition(Id, vec2(9, 9), true);
		EXPECT_FALSE(m_Scene.SpectatorCharacters().Contains(Id));
		EXPECT_TRUE(m_Scene.Bodies().Contains(Id));
		EXPECT_TRUE(m_Scene.Hooks().Contains(Id));
		EXPECT_EQ(m_Scene.SpectatorPosition(Id), vec2(0, 0));
	}
}

TEST_F(CCharacterPublication, HookAndBodyUseThePublishedGhostOnlyForThisViewAndFrame)
{
	m_Scene.BeginFrame();
	Publish(7, ESource::PREDICTED_REMOTE);
	const vec2 Predicted(100, 50);
	const vec2 Server(80, 50);
	const vec2 Smoothed(97, 50);
	m_Scene.PublishPosition(7, Predicted, true);
	EXPECT_FALSE(m_Scene.Ghost(7));
	EXPECT_EQ(m_Scene.BodyPosition(7), Predicted);
	m_Scene.PublishImages(7, Server, {Smoothed, 0.5f, true, true});
	ASSERT_NE(m_Scene.Ghost(7), nullptr);
	EXPECT_TRUE(m_Scene.Ghost(7)->m_Circle);
	EXPECT_EQ(m_Scene.Position(7), Predicted);
	EXPECT_EQ(m_Scene.BodyPosition(7), Server);
	EXPECT_EQ(m_Scene.HookTargetPosition(7, false), Predicted);
	EXPECT_EQ(m_Scene.HookTargetPosition(7, true), Smoothed);
	m_Scene.BeginFrame();
	m_Scene.PublishPosition(7, vec2(110, 50), true);
	EXPECT_FALSE(m_Scene.Ghost(7));
	EXPECT_EQ(m_Scene.BodyPosition(7), vec2(110, 50));
	EXPECT_EQ(m_Scene.HookTargetPosition(7, true), vec2(110, 50));
}

TEST_F(CCharacterPublication, FirstFlyingHookContactTracksTheMovingPartnerUntilCommit)
{
	m_Scene.BeginFrame();
	CNetObj_CharacterCore Ahead{};
	Ahead.m_HookState = HOOK_GRABBED;
	Ahead.m_HookedPlayer = 7;
	auto &Owner = Publish(1, ESource::PREDICTED_LOCAL, false, &Ahead);
	Owner.m_Prev.m_HookState = HOOK_FLYING;
	Owner.m_Prev.m_HookedPlayer = -1;
	Owner.m_Prev.m_HookX = 100;
	Owner.m_Prev.m_HookY = 60;
	auto &Partner = Publish(7, ESource::PREDICTED_LOCAL, false, &Ahead);
	Partner.m_Prev.m_X = 160;
	Partner.m_Prev.m_Y = 60;
	m_Scene.PublishQpi(1, true, nullptr);
	m_Scene.PublishQpi(7, true, nullptr);
	m_Scene.PublishPosition(1, vec2(20, 60), true);
	const auto Draw = [&](float Intra, float Lead, vec2 PartnerPosition) {
		m_Scene.PublishTime({50, 0.0f, 54, Intra, 54, 50, true, false, true}, Lead);
		m_Scene.PublishPosition(7, PartnerPosition, true);
		return m_Scene.HookTargetPosition(7, true, 1);
	};
	EXPECT_EQ(Draw(0.25f, 0.75f, vec2(160, 60)), vec2(100, 60));
	EXPECT_EQ(Draw(0.625f, 0.75f, vec2(164, 62)), vec2(134, 62));
	EXPECT_EQ(Draw(1.0f, 0.75f, vec2(168, 64)), vec2(168, 64));
	Owner.m_Prev.m_HookState = HOOK_GRABBED;
	EXPECT_EQ(Draw(0.5f, 1.0f, vec2(170, 64)), vec2(170, 64));
	Owner.m_Prev.m_HookState = HOOK_IDLE;
	EXPECT_EQ(Draw(0.5f, 1.0f, vec2(170, 64)), vec2(170, 64));
	Owner.m_Prev.m_HookState = HOOK_FLYING;
	m_Scene.PublishQpi(7, false, nullptr);
	EXPECT_EQ(Draw(0.5f, 1.0f, vec2(170, 64)), vec2(170, 64));
}

TEST_F(CCharacterPublication, UnswappedServerGhostKeepsTheFlyingHookOnItsWayToThePartner)
{
	m_Scene.BeginFrame();
	m_Scene.PublishTime({50, 0.0f, 54, 0.625f, 54, 50, true, false, true}, 0.75f);
	CNetObj_CharacterCore Ahead{};
	Ahead.m_HookState = HOOK_GRABBED;
	Ahead.m_HookedPlayer = 7;
	auto &Owner = Publish(1, ESource::PREDICTED_LOCAL, false, &Ahead);
	Owner.m_Prev.m_HookState = HOOK_FLYING;
	Owner.m_Prev.m_HookedPlayer = -1;
	Owner.m_Prev.m_HookX = 100;
	Owner.m_Prev.m_HookY = 60;
	Ahead.m_HookState = HOOK_IDLE;
	Ahead.m_HookedPlayer = -1;
	auto &Partner = Publish(7, ESource::PREDICTED_LOCAL, false, &Ahead);
	Partner.m_Prev.m_X = 160;
	Partner.m_Prev.m_Y = 60;
	m_Scene.PublishQpi(1, true, nullptr);
	m_Scene.PublishQpi(7, true, nullptr);
	m_Scene.PublishPosition(1, vec2(20, 60), true);
	const vec2 Body(164, 62);
	const vec2 Server(140, 50);
	m_Scene.PublishPosition(7, Body, true);
	ASSERT_EQ(m_Scene.HookTargetPosition(7, true, 1), vec2(134, 62));
	m_Scene.PublishImages(7, Body, {Server, 0.5f, false, false});
	EXPECT_EQ(m_Scene.HookTargetPosition(7, true, 1), vec2(134, 62));
	m_Scene.PublishImages(7, Server, {Body, 0.5f, false, false});
	EXPECT_EQ(m_Scene.HookTargetPosition(7, true, 1), Server);
	m_Scene.PublishImages(7, Server, {Body, 0.5f, false, true});
	EXPECT_EQ(m_Scene.HookTargetPosition(7, true, 1), Body);
	m_Scene.PublishImages(7, Body, {Server, 0.0f, false, true});
	EXPECT_EQ(m_Scene.HookTargetPosition(7, true, 1), Body);
}

TEST_F(CCharacterPublication, InvisibleOrUnswappedImagesKeepTheHookAtTheVisibleBody)
{
	m_Scene.BeginFrame();
	const vec2 Main(10, 20);
	const vec2 Other(20, 20);
	m_Scene.PublishPosition(3, Main, true);
	m_Scene.PublishImages(3, Main, {Other, 0.7f, false, false});
	ASSERT_NE(m_Scene.Ghost(3), nullptr);
	EXPECT_EQ(m_Scene.HookTargetPosition(3, true), Main);
	m_Scene.PublishImages(3, Other, {Main, 0.0f, false, true});
	EXPECT_FALSE(m_Scene.Ghost(3));
	EXPECT_EQ(m_Scene.HookTargetPosition(3, true), Other);
	m_Scene.ResetCharacter(3);
	EXPECT_EQ(m_Scene.BodyPosition(3), vec2(0, 0));
	EXPECT_EQ(m_Scene.HookTargetPosition(3, true), vec2(0, 0));
}

TEST_F(CCharacterPublication, StaticCoresKeepInterpolatingUntilPredictionChangesWithinTheSameTick)
{
	m_Snapshot.m_Cur.m_X = 4;
	m_Snapshot.m_Cur.m_Angle = 42;
	for(int Step = 1; Step <= 40; ++Step)
	{
		m_Scene.BeginFrame();
		const auto &Frame = Publish(0, ESource::PREDICTED_REMOTE);
		EXPECT_EQ(Frame.m_Cur.m_Angle, 42);
		EXPECT_EQ(Frame.m_Cur.m_X, 20);
		m_Scene.PublishPosition(0, vec2(10 + Step * 0.25f, 0), false);
		Publish(1, ESource::SNAPSHOT);
		EXPECT_EQ(m_Scene.Positions()[0], vec2(10 + Step * 0.25f, 0));
	}
	EXPECT_EQ(m_Initializations, 2);
	m_Player.m_Predicted.m_X = 18;
	m_Scene.InvalidatePredictions();
	EXPECT_EQ(Publish(0, ESource::PREDICTED_REMOTE).m_Cur.m_X, 18);
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, 4);
	EXPECT_EQ(m_Initializations, 3);
	m_Scene.Invalidate();
	m_Snapshot.m_Cur.m_X = 9;
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, 9);
}

TEST_F(CCharacterPublication, ChangingOwnersRestoresAimAndWeaponWithoutWaitingForSnapshot)
{
	m_Snapshot.m_Cur.m_Angle = 3;
	m_Snapshot.m_Prev.m_Angle = 2;
	m_Snapshot.m_Cur.m_Weapon = 1;
	m_Snapshot.m_Cur.m_AttackTick = 51;
	auto &Local = Publish(7, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(Local.m_Cur.m_Angle, 200);
	Local.m_Cur.m_AttackTick = 52;
	Local.m_Cur.m_Weapon = 2;
	Local.m_PredictedDead = true;
	const auto &Restored = Publish(7, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(Restored.m_Cur.m_AttackTick, 51);
	EXPECT_EQ(Restored.m_Cur.m_Weapon, 1);
	EXPECT_FALSE(Restored.m_PredictedDead);
	const auto &Remote = Publish(7, ESource::PREDICTED_REMOTE);
	EXPECT_EQ(Remote.m_Prev.m_Angle, 2);
	EXPECT_EQ(Remote.m_Cur.m_Angle, 3);
	EXPECT_EQ(Publish(7, ESource::PREDICTED_LOCAL).m_Prev.m_Angle, 100);
	EXPECT_EQ(Publish(7, ESource::SNAPSHOT).m_Cur.m_X, 0);
}

TEST_F(CCharacterPublication, TransientWorldAndSlotReuseCannotLeakIntoStableFrames)
{
	m_Snapshot.m_Cur.m_X = 7;
	Publish(1, ESource::SNAPSHOT);
	Publish(1, ESource::SNAPSHOT, true).m_Cur.m_X = 12;
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT, true).m_Cur.m_X, 7);
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, 7);
	EXPECT_EQ(m_Initializations, 4);
	Publish(1, ESource::PREDICTED_LOCAL);
	m_Scene.PublishPosition(1, vec2(42, 9), true);
	m_Scene.DiscardPredictionView();
	EXPECT_FALSE(m_Scene.Character(1).m_IsPredictedLocal);
	EXPECT_EQ(m_Scene.Position(1), vec2(42, 9));
	m_Scene.ResetCharacter(1);
	EXPECT_EQ(m_Scene.Position(1), vec2(0, 0));
	EXPECT_EQ(m_Scene.Character(1).m_Cur.m_Tick, -1);
	EXPECT_EQ(m_Scene.Character(1).m_Prev.m_Tick, -1);
	m_Snapshot.m_Cur.m_X = -30;
	EXPECT_EQ(Publish(1, ESource::SNAPSHOT).m_Cur.m_X, -30);
}

TEST_F(CCharacterPublication, MotionSeparatesServerSamplesFromPredictionAndSpectatorViews)
{
	m_Snapshot.m_Cur.m_X = 3;
	m_Snapshot.m_Cur.m_Y = 4;
	m_Snapshot.m_Prev.m_VelX = -512;
	m_Snapshot.m_Cur.m_VelY = 256;
	const auto Motion = m_Scene.ServerMotion(7, m_Snapshot);
	EXPECT_EQ(Motion.m_Travel, 5.0f);
	EXPECT_EQ(Motion.m_MaxSpeed, 2.0f);
	EXPECT_EQ(m_Scene.ServerPosition(7, m_Snapshot, 0.5f), vec2(1.5f, 2.0f));
	EXPECT_EQ(m_Scene.ServerPosition(7, m_Snapshot, 0.75f), vec2(2.25f, 3.0f));

	Publish(7, ESource::SNAPSHOT);
	EXPECT_EQ(m_Scene.RenderTravel(7), 5.0f);
	m_Snapshot.m_Cur.m_Y = 0;
	Publish(7, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(m_Scene.RenderTravel(7), 10.0f);
	m_Player.m_Predicted.m_X = -2;
	m_Scene.InvalidatePredictions();
	Publish(7, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(m_Scene.RenderTravel(7), 12.0f);
	Publish(7, ESource::SNAPSHOT, true).m_Cur.m_X = 23;
	EXPECT_EQ(m_Scene.RenderTravel(7), 23.0f);
	m_Scene.ResetCharacter(7);
	EXPECT_EQ(m_Scene.RenderTravel(7), 0.0f);
}

TEST(ClientScene, LocalSelectionKeepsStableOrderAcrossSwapsAndMissingSlots)
{
	CClientScene::CIds Characters, Local;
	Characters.Add(2);
	Characters.Add(11);
	Local.SelectLocal(Characters, 11, 2);
	ASSERT_EQ(Local.Size(), 2);
	EXPECT_EQ(Local.begin()[0], 2);
	EXPECT_EQ(Local.begin()[1], 11);
	Local.SelectLocal(Characters, 11, 11);
	ASSERT_EQ(Local.Size(), 1);
	EXPECT_EQ(Local.begin()[0], 11);
	Local.SelectLocal(Characters, -1, 7);
	EXPECT_TRUE(Local.Empty());
}

TEST_F(CCharacterPublication, QpiHookAndTeeChangeIntervalTogetherWithoutLosingRemoteAim)
{
	m_Snapshot.m_Cur.m_Angle = 37;
	CNetObj_CharacterCore Next{};
	Next.m_X = 30;
	Next.m_HookX = 99;
	Next.m_Angle = 24;
	Publish(1, ESource::PREDICTED_REMOTE);
	auto &Ahead = Publish(1, ESource::PREDICTED_REMOTE, false, &Next);
	EXPECT_EQ(Ahead.m_Prev.m_X, 20);
	EXPECT_EQ(Ahead.m_Cur.m_X, 30);
	EXPECT_EQ(Ahead.m_Cur.m_HookX, 99);
	EXPECT_EQ(Ahead.m_Cur.m_Angle, 37);
	Publish(1, ESource::PREDICTED_REMOTE, false, &Next);
	EXPECT_EQ(m_Initializations, 2);
	auto &Regular = Publish(1, ESource::PREDICTED_REMOTE);
	EXPECT_EQ(Regular.m_Prev.m_X, 10);
	EXPECT_EQ(Regular.m_Cur.m_X, 20);
	EXPECT_EQ(Regular.m_Cur.m_HookX, 0);
	EXPECT_EQ(m_Initializations, 3);
}

TEST(ClientSceneTime, PredictedHammerAndProjectileUseTheSameFractionAcrossTickBoundaries)
{
	CClientSceneTime Time;
	CClientSceneTime::SSample Sample{2147483100, 0.01f, 2147483110, 0.125f, 2147483110, 50, true, false, true};
	Time.Publish(Sample, 0.75f);
	const int AttackTick = Sample.m_PredTick - 1;
	EXPECT_FLOAT_EQ(Time.Attack(AttackTick, true, true).m_Time, 0.875f / 50);
	EXPECT_FLOAT_EQ(Time.Projectile(AttackTick, Time.Phase(true), false), 0.875f / 50);
	Sample.m_PredIntra = 0.375f;
	Time.Publish(Sample, 0.75f);
	EXPECT_FLOAT_EQ(Time.Attack(AttackTick, true, true).m_Time, 1.125f / 50);
	EXPECT_FLOAT_EQ(Time.Projectile(AttackTick, Time.Phase(true), false), 1.125f / 50);
	EXPECT_FLOAT_EQ(Time.Projectile(AttackTick, Time.Phase(false), false), 0.375f / 50);
	EXPECT_FLOAT_EQ(Time.Attack(AttackTick, true, false).m_Time, 0.375f / 50);
	EXPECT_FLOAT_EQ(Time.Projectile(Sample.m_PrevTick, Time.Phase(true), true), 0.01f);
}

TEST(ClientSceneTime, PauseKeepsTheLastAnimationAndOtherTeamsUseTheServerClock)
{
	CClientSceneTime Time;
	CClientSceneTime::SSample Sample{408, 0.011f, 411, 0.875f, 410, 50, true, false, true};
	Time.Publish(Sample, 0.25f);
	const auto Before = Time.Attack(410, true, true);
	Sample.m_Paused = true;
	Sample.m_GameTime = 0.012f;
	Sample.m_PredIntra = 0.95f;
	Time.Publish(Sample, 0.25f);
	EXPECT_FLOAT_EQ(Time.Attack(410, true, true).m_AnimationTime, Before.m_AnimationTime);
	EXPECT_FLOAT_EQ(Time.Attack(408, false, false).m_AnimationTime, 0.011f);
	EXPECT_FLOAT_EQ(Time.Projectile(408, Time.Phase(true), true), 0.011f);
	EXPECT_LT(Time.Projectile(409, Time.Phase(true), true), 0.0f);
	EXPECT_FLOAT_EQ(Time.ClampProjectile(-0.004f), 0.0f);
	EXPECT_FALSE(Time.Attack(408, false, true).m_Predicted);
}

TEST_F(CCharacterPublication, LeavingAdvancedIntervalRestoresFrozenEffectsWithoutChangingTheRegularCore)
{
	SSceneCharacterEffects Regular{82, 232, true, true, false};
	CNetObj_CharacterCore Ahead{};
	auto &Frame = Publish(0, ESource::PREDICTED_LOCAL, false, &Ahead);
	Frame.m_UsesQpi = true;
	Frame.m_AheadEffects = {0, 0, false, false, true};
	EXPECT_EQ(Frame.Effects(Regular).m_FreezeEnd, 0);
	EXPECT_TRUE(Frame.Effects(Regular).m_Invincible);
	const auto &Restored = Publish(0, ESource::PREDICTED_LOCAL);
	EXPECT_FALSE(Restored.m_UsesQpi);
	EXPECT_EQ(Restored.Effects(Regular).m_FreezeEnd, 232);
	EXPECT_TRUE(Restored.Effects(Regular).m_IsInFreeze);
	EXPECT_FALSE(Restored.Effects(Regular).m_Invincible);
}

TEST_F(CCharacterPublication, VelocityUsesTheDisplayedIntervalAndRejectsReplacedSamplesAtTheSamePhase)
{
	m_Snapshot.m_Prev.m_VelX = -512;
	m_Snapshot.m_Cur.m_VelX = 256;
	m_Scene.BeginFrame();
	Publish(3, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(-0.5f, 0));
	EXPECT_EQ(m_Scene.CameraVelocity(3, vec2(4, 2)), vec2(4, 2));
	CNetObj_CharacterCore Next{};
	Next.m_VelX = 1024;
	Next.m_VelY = 256;
	m_Snapshot.m_Prev.m_VelX = 256;
	Publish(3, ESource::PREDICTED_LOCAL, false, &Next);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(2.5f, 0.5f));
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.75f), vec2(3.25f, 0.75f));
	m_Scene.InvalidatePredictions();
	Next.m_VelX = -1024;
	Publish(3, ESource::PREDICTED_LOCAL, false, &Next);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.75f), vec2(-2.75f, 0.75f));
	m_Scene.ResetCharacter(3);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.75f), vec2(0, 0));
}

TEST_F(CCharacterPublication, CameraAndCharacterKeepThePublishedFlightVelocityAcrossOtherPhaseQueries)
{
	struct
	{
		int m_LocalClientId = 3;
		struct
		{
			bool m_Active = false;
			int m_SpectatorId = SPEC_FREEVIEW;
		} m_SpecInfo;
		struct
		{
			bool m_Active = false;
			bool m_HasExtendedData = false;
			bool m_HasExtendedDisplayInfo = false;
			CNetObj_DDNetCharacter m_ExtendedData{};
		} m_aCharacters[MAX_CLIENTS]{};
		const CNetObj_PlayerInfo *m_apPlayerInfos[MAX_CLIENTS]{};
		const CNetObj_PlayerInfo *m_apPrevPlayerInfos[MAX_CLIENTS]{};
	} Snap;
	struct
	{
		bool m_Active = false;
		bool m_Solo = false;
	} aClients[MAX_CLIENTS]{};
	Snap.m_aCharacters[3].m_Active = aClients[3].m_Active = true;
	m_Scene.Publish(Snap, aClients, CTeamsCore{});
	m_Scene.BeginFrame();
	m_Scene.PublishTime({50, 0.0f, 54, 0.5f, 54, 50, true, false, true}, 0.75f);
	m_Snapshot.m_Prev.m_VelX = -512;
	m_Snapshot.m_Prev.m_VelY = 256;
	CNetObj_CharacterCore Ahead{};
	Ahead.m_VelX = 512;
	Ahead.m_VelY = -768;
	Publish(3, ESource::PREDICTED_LOCAL, false, &Ahead);
	m_Scene.PublishQpi(3, true, nullptr);
	const float Intra = m_Scene.MotionIntra(3);
	const vec2 Regular(7, 8);
	const vec2 Flight(1.125f, -3.5f);
	ASSERT_EQ(Intra, 0.25f);
	ASSERT_EQ(m_Scene.CameraVelocity(3, Regular), vec2(-1, 0));
	m_Scene.PublishFlightVelocity(3, Intra, Flight);
	m_Scene.PublishPosition(3, vec2(24, 50), false);
	EXPECT_EQ(m_Scene.RenderVelocity(3, Intra), Flight);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.75f), vec2(1, -2));
	EXPECT_EQ(m_Scene.CameraVelocity(3, Regular), Flight);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 1.0f), vec2(2, -3));
	EXPECT_EQ(m_Scene.RenderVelocity(3, Intra), Flight);
	m_Scene.PublishFlightVelocity(3, Intra, vec2(-4, 2));
	EXPECT_EQ(m_Scene.CameraVelocity(3, Regular), vec2(-4, 2));
	m_Scene.PublishQpi(3, false, nullptr);
	EXPECT_EQ(m_Scene.CameraVelocity(3, Regular), Regular);
	EXPECT_EQ(m_Scene.RenderVelocity(3, Intra), vec2(-1, 0));
}

TEST_F(CCharacterPublication, FlightVelocityExpiresWithTheFrameAndThePublishedCharacter)
{
	m_Snapshot.m_Cur.m_VelX = 1024;
	m_Scene.BeginFrame();
	const auto Anchor = [&](int Id) {
		Publish(Id, ESource::PREDICTED_LOCAL);
		m_Scene.PublishQpi(Id, true, nullptr);
		m_Scene.PublishFlightVelocity(Id, 0.5f, vec2(9, -3));
		EXPECT_EQ(m_Scene.RenderVelocity(Id, 0.5f), vec2(9, -3));
	};
	Anchor(3);
	Anchor(7);
	m_Scene.ResetCharacter(7);
	EXPECT_EQ(m_Scene.RenderVelocity(7, 0.5f), vec2(0, 0));
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(9, -3));
	m_Scene.BeginFrame();
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(2, 0));

	Anchor(3);
	m_Scene.InvalidatePredictions();
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(2, 0));
	Anchor(3);
	m_Scene.DiscardPredictionView();
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(2, 0));
	Anchor(3);
	m_Snapshot.m_Cur.m_VelX = -512;
	Publish(3, ESource::SNAPSHOT);
	EXPECT_EQ(m_Scene.RenderVelocity(3, 0.5f), vec2(-1, 0));
}

TEST_F(CCharacterPublication, ReleasingDummySwingsAtItsOwnProjectileTimeAndKeepsAnimationOnPause)
{
	CClientSceneTime::SSample Sample{50, 0.01f, 54, 0.4f, 54, 50, true, false, true};
	m_Scene.PublishTime(Sample, 1.0f);
	Publish(3, ESource::PREDICTED_LOCAL);
	CClientSceneTime::SPhase Release{0.75f, false};
	m_Scene.PublishQpi(3, true, &Release);
	const auto Swing = m_Scene.Attack(3, 53);
	EXPECT_TRUE(Swing.m_Predicted);
	EXPECT_FLOAT_EQ(Swing.m_Time, 0.75f / 50);
	EXPECT_FLOAT_EQ(Swing.m_AnimationTime, m_Scene.Time().Projectile(53, m_Scene.Phase(3), false));

	Sample.m_Paused = true;
	m_Scene.PublishTime(Sample, 1.0f);
	CNetObj_CharacterCore Ahead{};
	Publish(3, ESource::PREDICTED_LOCAL, false, &Ahead);
	Release = {0.1f, true};
	m_Scene.PublishQpi(3, true, &Release);
	EXPECT_FLOAT_EQ(m_Scene.Attack(3, 53).m_Time, 1.1f / 50);
	EXPECT_FLOAT_EQ(m_Scene.Attack(3, 53).m_AnimationTime, Swing.m_AnimationTime);
	Sample.m_Paused = false;
	m_Scene.PublishTime(Sample, 1.0f);
	m_Scene.PublishQpi(3, true, &Release);
	EXPECT_FLOAT_EQ(m_Scene.Attack(3, 53).m_AnimationTime, 1.1f / 50);
	Publish(3, ESource::PREDICTED_REMOTE, false, &Ahead);
	m_Scene.PublishQpi(3, true, &Release);
	EXPECT_FALSE(m_Scene.Attack(3, 53).m_Predicted);
	EXPECT_FALSE(m_Scene.Attack(-1, 53).m_Predicted);
}

TEST_F(CCharacterPublication, ReleasedActorUsesItsOwnPhaseOnlyUntilTheNextPublication)
{
	m_Scene.PublishTime({50, 0.01f, 54, 0.4f, 54, 50, true, false, true}, 1.0f);
	auto &Remote = Publish(3, ESource::PREDICTED_REMOTE);
	Remote.m_UsesQpi = true;
	Remote.m_ReleaseIntra = 0.75f;
	EXPECT_FALSE(m_Scene.Phase(3).m_Ahead);
	EXPECT_FLOAT_EQ(m_Scene.Phase(3).m_Intra, 0.75f);
	CNetObj_CharacterCore Ahead{};
	auto &Linked = Publish(3, ESource::PREDICTED_REMOTE, false, &Ahead);
	Linked.m_UsesQpi = true;
	EXPECT_TRUE(m_Scene.Phase(3).m_Ahead);
	EXPECT_FLOAT_EQ(m_Scene.Phase(3).m_Intra, 0.4f);
	Publish(3, ESource::SNAPSHOT);
	EXPECT_FALSE(m_Scene.Phase(3).m_Ahead);
	EXPECT_FLOAT_EQ(m_Scene.Phase(3).m_Intra, 0.4f);
}

TEST_F(CCharacterPublication, OnlyAliveLinkedRemoteRescuesReleaseConfirmedTimedFreezeAndReuseClearsTheOverride)
{
	auto &Remote = Publish(3, ESource::PREDICTED_REMOTE);
	Remote.PublishRescue(260, 0, WEAPON_GUN);
	EXPECT_EQ(Remote.m_RescueWeapon, -1);
	Remote.m_UsesQpi = true;
	Remote.PublishRescue(-1, 0, WEAPON_GUN);
	Remote.PublishRescue(260, 300, WEAPON_GUN);
	Remote.PublishRescue(260, 0, NUM_WEAPONS);
	EXPECT_EQ(Remote.m_RescueWeapon, -1);
	Remote.m_PredictedDead = true;
	Remote.PublishRescue(260, 0, WEAPON_GUN);
	EXPECT_EQ(Remote.m_RescueWeapon, -1);
	Remote.m_PredictedDead = false;
	Remote.PublishRescue(260, 0, WEAPON_HAMMER);
	Remote.m_AheadTuneZone = 6;
	EXPECT_EQ(Remote.m_RescueWeapon, WEAPON_HAMMER);

	const auto &Reused = Publish(3, ESource::PREDICTED_REMOTE);
	EXPECT_EQ(m_Initializations, 1);
	EXPECT_EQ(Reused.m_RescueWeapon, -1);
	EXPECT_EQ(Reused.m_AheadTuneZone, -1);
	auto &Local = Publish(0, ESource::PREDICTED_LOCAL);
	Local.m_UsesQpi = true;
	Local.PublishRescue(260, 0, WEAPON_GUN);
	EXPECT_EQ(Local.m_RescueWeapon, -1);
}

TEST_F(CCharacterPublication, DelayedPoseKeepsHookAndMotionTogetherWithoutRewindingShots)
{
	m_Scene.PublishTime({99, 0.01f, 105, 0.83f, 105, 50, true, false, true}, 0.0f);
	m_Snapshot.m_Cur.m_Weapon = WEAPON_HAMMER;
	m_Snapshot.m_Cur.m_AttackTick = 103;
	m_Snapshot.m_Cur.m_Tick = 101;
	CNetObj_CharacterCore Prev{}, Cur{};
	Prev.m_X = 6;
	Prev.m_HookX = 12;
	Cur.m_X = 12;
	Cur.m_HookX = 18;
	Cur.m_HookState = 4;
	Cur.m_VelX = 1024;
	const CPoseHistory::SPair Pose{&Prev, &Cur, 103, 0.25f};
	auto &Frame = Publish(3, ESource::PREDICTED_LOCAL, false, nullptr, Pose);
	EXPECT_EQ(Frame.m_Prev.m_X, 6);
	EXPECT_EQ(Frame.m_Cur.m_X, 12);
	EXPECT_EQ(Frame.m_Prev.m_HookX, 12);
	EXPECT_EQ(Frame.m_Cur.m_HookX, 18);
	EXPECT_EQ(Frame.m_Cur.m_HookState, 4);
	EXPECT_EQ(Frame.m_Cur.m_Weapon, WEAPON_HAMMER);
	EXPECT_EQ(Frame.m_Cur.m_AttackTick, 103);
	EXPECT_EQ(Frame.m_Cur.m_Tick, 101);
	EXPECT_FLOAT_EQ(m_Scene.MotionIntra(3), 0.25f);
	EXPECT_EQ(m_Scene.RenderVelocity(3, m_Scene.MotionIntra(3)), vec2(1, 0));
	EXPECT_FLOAT_EQ(m_Scene.Phase(3).m_Intra, 0.83f);
	EXPECT_FALSE(m_Scene.Phase(3).m_Ahead);

	m_Scene.BeginFrame();
	Publish(3, ESource::PREDICTED_LOCAL, false, nullptr, {&Prev, &Cur, 103, 0.75f});
	EXPECT_EQ(m_Initializations, 1);
	EXPECT_EQ(m_Scene.RenderVelocity(3, m_Scene.MotionIntra(3)), vec2(3, 0));
	Publish(3, ESource::PREDICTED_LOCAL, false, nullptr, {&Cur, &Prev, 104, 0.25f});
	EXPECT_EQ(m_Initializations, 2);
	EXPECT_EQ(Frame.m_Cur.m_HookX, 12);
	EXPECT_EQ(m_Scene.RenderVelocity(3, m_Scene.MotionIntra(3)), vec2(3, 0));

	const auto &Thawed = Publish(3, ESource::PREDICTED_LOCAL);
	EXPECT_EQ(m_Initializations, 3);
	EXPECT_EQ(Thawed.m_PoseTick, -1);
	EXPECT_EQ(Thawed.m_Cur.m_X, 20);
	EXPECT_EQ(Thawed.m_Cur.m_HookState, 0);
	EXPECT_FLOAT_EQ(m_Scene.MotionIntra(3), 0.83f);
}

TEST_F(CCharacterPublication, DelayedPeerKeepsServerAimAndYieldsToAnAheadOrSnapshotSource)
{
	m_Snapshot.m_Cur.m_Angle = 25;
	m_Snapshot.m_Cur.m_X = 2;
	CNetObj_CharacterCore Prev{}, Cur{}, Next{};
	Cur.m_X = 40;
	Cur.m_Angle = 96;
	Next.m_X = 80;
	const CPoseHistory::SPair Pose{&Prev, &Cur, 94, 0.5f};
	const auto &Remote = Publish(1, ESource::PREDICTED_REMOTE, false, nullptr, Pose);
	EXPECT_EQ(Remote.m_Cur.m_X, 40);
	EXPECT_EQ(Remote.m_Cur.m_Angle, 25);
	const auto &Ahead = Publish(1, ESource::PREDICTED_REMOTE, false, &Next, Pose);
	EXPECT_EQ(Ahead.m_Cur.m_X, 80);
	EXPECT_EQ(Ahead.m_PoseTick, -1);
	const auto &Snap = Publish(1, ESource::SNAPSHOT, false, nullptr, Pose);
	EXPECT_EQ(Snap.m_Cur.m_X, 2);
	EXPECT_EQ(Snap.m_PoseTick, -1);
}

TEST(ClientSceneAnimation, ViewsAndConnectionChangesShareOneClockWithoutMovingSnapshotTime)
{
	CClientScene Scene;
	constexpr int64_t Start = 43200000000000LL;
	Scene.BeginPresentation(0, Start, 1.0f, std::nullopt);
	EXPECT_EQ(Scene.Animation().Delta(), 0.0f);
	EXPECT_TRUE(Scene.Animation().Pulses().m_Hz5);
	Scene.BeginPresentation(0, Start + 250000, 1.0f, std::nullopt);
	EXPECT_FLOAT_EQ(Scene.Animation().Delta(), 0.00025f);
	EXPECT_EQ(Scene.PresentationTime().count(), Start + 250000);
	Scene.Invalidate();
	Scene.ResetTime();
	Scene.BeginPresentation(1, Start + 500000, 1.0f, std::nullopt);
	EXPECT_DOUBLE_EQ(Scene.Animation().Seconds(), 0.0005);
	EXPECT_FALSE(Scene.Animation().Pulses().m_Hz100);
	Scene.ResetAnimation();
	Scene.BeginPresentation(1, Start + 4000000000LL, 1.0f, std::nullopt);
	EXPECT_DOUBLE_EQ(Scene.Animation().Seconds(), 0.0);
	EXPECT_EQ(Scene.Animation().Delta(), 0.0f);
}

TEST(ClientSceneAnimation, PulsesKeepRemainderAtUnevenFrameRatesAndNeverDuplicate)
{
	for(int Fps : {144, 241, 1000, 6000})
	{
		CSceneAnimationTime Clock;
		Clock.Publish(0, 1.0f);
		int Rare = 0, Normal = 0, Fast = 0;
		for(int Frame = 1; Frame <= Fps; ++Frame)
		{
			const int64_t Now = Frame * 1000000000LL / Fps;
			Clock.Publish(Now, 1.0f);
			Rare += Clock.Pulses().m_Hz5;
			Normal += Clock.Pulses().m_Hz50;
			Fast += Clock.Pulses().m_Hz100;
			Clock.Publish(Now, 1.0f);
			ASSERT_FALSE(Clock.Pulses().m_Hz100);
		}
		EXPECT_DOUBLE_EQ(Clock.Seconds(), 1.0);
		EXPECT_EQ(Rare, 5);
		EXPECT_EQ(Normal, 50);
		EXPECT_EQ(Fast, 100);
	}
}

TEST(ClientSceneAnimation, DemoSpeedAndPauseDoNotAdvancePreviewOrGameOnTheWrongTimeline)
{
	CSceneAnimationTime Clock;
	Clock.Publish(0, 0.5f);
	Clock.Publish(20000000, 0.5f);
	EXPECT_TRUE(Clock.Pulses().m_Hz100);
	EXPECT_FALSE(Clock.Pulses().m_Hz50);
	EXPECT_TRUE(Clock.Pulses(true).m_Hz50);
	Clock.Publish(500000000, 0.0f);
	EXPECT_TRUE(Clock.Pulses(true).m_Hz5);
	EXPECT_FALSE(Clock.Pulses().m_Hz100);
	Clock.Publish(7500000000LL, 2.0f);
	EXPECT_DOUBLE_EQ(Clock.Seconds(), 0.01);
	EXPECT_EQ(Clock.Delta(), 0.0f);
	Clock.Publish(7505000000LL, 2.0f);
	EXPECT_DOUBLE_EQ(Clock.Seconds(), 0.02);
	EXPECT_TRUE(Clock.Pulses().m_Hz50);
	EXPECT_FLOAT_EQ(Clock.Delta(), 0.01f);
}

TEST(ClientSceneAnimation, RecorderSwitchAndRewindKeepParticlesAndCameraOnTheSameFrame)
{
	CSceneAnimationTime Clock;
	Clock.Publish(4000000000LL, 1.0f);
	Clock.Publish(5000000000LL, 1.0f, 20000000);
	EXPECT_EQ(Clock.Delta(), 0.0f);
	Clock.Publish(6000000000LL, 1.0f, 25000000);
	EXPECT_FLOAT_EQ(Clock.PresentationDelta(1.0f), 0.005f);
	EXPECT_FLOAT_EQ(Clock.Delta(), 0.005f);
	Clock.Publish(7000000000LL, 1.0f, 100);
	EXPECT_EQ(Clock.Delta(), 0.0f);
	Clock.Publish(8000000000LL, 1.0f);
	EXPECT_EQ(Clock.PresentationDelta(0.25f), 0.25f);
	EXPECT_DOUBLE_EQ(Clock.Seconds(), 0.005);
	Clock.Publish(8200000000LL, -1.0f);
	EXPECT_EQ(Clock.Speed(), 0.0f);
	Clock.Publish(8500000000LL, std::numeric_limits<float>::quiet_NaN());
	EXPECT_DOUBLE_EQ(Clock.Seconds(), 0.005);
}

TEST(ClientSceneAnimation, GrenadesAndPickupsUseIndependentOriginsAcrossViews)
{
	CSceneAnimationTime::CPhase Spin(4.0 * std::numbers::pi), Bob(2);
	EXPECT_EQ(Spin.Angle(100.0), 0.0f);
	EXPECT_EQ(Bob.Angle(100.125), 0.0f);
	EXPECT_FLOAT_EQ(Spin.Angle(100.125), static_cast<float>(std::numbers::pi / 2));
	EXPECT_FLOAT_EQ(Spin.Angle(43300.125), static_cast<float>(std::numbers::pi / 2));
	const float Previous = Spin.Angle(43300.125);
	EXPECT_GT(Spin.Angle(43300.12525), Previous);
	EXPECT_FLOAT_EQ(Bob.Angle(100.25), 0.25f);
	EXPECT_FLOAT_EQ(Bob.Angle(100.25), 0.25f);
	Spin.Reset();
	EXPECT_EQ(Spin.Angle(43300.25), 0.f);
	EXPECT_EQ(Bob.Angle(0.0), 0.f);
}
