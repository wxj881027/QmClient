#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/render_frame.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_world.h>

namespace
{
	CProjectile *AddShot(CGameWorld &World, int Owner, int X)
	{
		CProjectileData Data{};
		Data.m_ExtraInfo = true;
		Data.m_Owner = Owner;
		Data.m_StartPos = vec2(X, 80);
		Data.m_StartVel = vec2(1, 0);
		Data.m_StartTick = World.GameTick() - 1;
		Data.m_Type = WEAPON_GUN;
		auto *pShot = new CProjectile(&World, -1, &Data);
		World.InsertEntity(pShot);
		return pShot;
	}

	std::vector<int> Shots(const CPredictionRenderFrame &Frame, int Tick, bool Ahead, int Owner, bool Projectiles = true)
	{
		std::vector<int> vOutput;
		const auto Select = [&](int Id) {
			return Id == Owner ? (Ahead ? EShotPhase::AHEAD : EShotPhase::REGULAR) : EShotPhase::BASE;
		};
		Frame.VisitShots(Tick, Ahead, Projectiles, Select, [&](const auto &Shot) { vOutput.push_back(int(Shot.m_Data.m_StartPos.x) + Shot.m_Data.m_Bouncing); }, [&](const CLaserData &Laser) { vOutput.push_back(int(Laser.m_From.x)); });
		return vOutput;
	}

	TEST(PredictionShots, ConfirmedWorldSkipsTheRegularStepAndReplacesOnlyPreviewShots)
	{
		CPredictionTestWorld Snapshot, Fast;
		CPredictionRenderFrame Frame;
		AddShot(Snapshot, 1, 5);
		const int Tick = Snapshot.GameTick();
		ASSERT_TRUE(Snapshot.CaptureRenderFrame(Frame, false, true));
		Frame.UseSnapshotBase();
		ASSERT_TRUE(Frame.CanRetainPrevious(Tick));
		for(int X : {10, 20})
		{
			ASSERT_TRUE(Fast.ForkFastInput(Snapshot));
			++Fast.m_GameTick;
			AddShot(Fast, 1, X);
			Fast.CaptureDirectShots(Frame, true);
			EXPECT_EQ(Shots(Frame, Tick, false, 1), (std::vector<int>{5}));
			EXPECT_EQ(Shots(Frame, Tick, true, 1), (std::vector<int>{X, 5}));
			EXPECT_EQ(Shots(Frame, Tick, true, 2), (std::vector<int>{5}));
			EXPECT_EQ(Shots(Frame, Tick + 1, true, 1), (std::vector<int>{5}));
			EXPECT_EQ(Shots(Frame, Tick, true, 1, false), (std::vector<int>{5}));
			EXPECT_EQ(Snapshot.GameTick(), Tick);
		}
		Frame.BeginViewChange();
		EXPECT_FALSE(Frame.CanRetainPrevious(Tick));
	}

	TEST(PredictionShots, SameNetworkIdDoesNotConflateDifferentBulletsOrOwners)
	{
		CPredictionTestWorld Regular, FastInput;
		CPredictionRenderFrame Frame;
		auto *pRemoved = AddShot(Regular, 1, 10);
		auto *pBounce = AddShot(Regular, 1, 20);
		AddShot(Regular, 2, 30);
		ASSERT_TRUE(Regular.CaptureRenderFrame(Frame, false, true));
		++Regular.m_GameTick;
		AddShot(Regular, 1, 40);
		Regular.CaptureDirectShots(Frame, false);
		pRemoved->Destroy();
		pBounce->SetBouncing(1);
		Regular.CaptureAdvancedShots(Frame);
		ASSERT_TRUE(FastInput.ForkFastInput(Regular));
		++FastInput.m_GameTick;
		AddShot(FastInput, 1, 50);
		FastInput.CaptureDirectShots(Frame, true);
		EXPECT_EQ(Shots(Frame, 101, false, 1), (std::vector<int>{40, 30, 20, 10}));
		EXPECT_EQ(Shots(Frame, 101, true, 1), (std::vector<int>{50, 40, 30, 21}));
		EXPECT_EQ(Shots(Frame, 101, true, 2), (std::vector<int>{30, 20, 10}));
		EXPECT_EQ(Shots(Frame, 100, true, 1), (std::vector<int>{30, 20, 10}));
		EXPECT_EQ(Shots(Frame, 101, true, 1, false), (std::vector<int>{30, 20, 10}));

		ASSERT_TRUE(FastInput.ForkFastInput(Regular));
		++FastInput.m_GameTick;
		AddShot(FastInput, 1, 60);
		FastInput.CaptureDirectShots(Frame, true);
		EXPECT_EQ(Shots(Frame, 101, true, 1), (std::vector<int>{60, 40, 30, 21}));
		Frame.Clear();
		EXPECT_TRUE(Shots(Frame, 101, true, 1).empty());
	}

	TEST(PredictionShots, LaserVisibilityChangesAtTheSameBoundaryAsItsOwner)
	{
		CPredictionTestWorld Regular, Fast;
		CPredictionRenderFrame Frame;
		CLaserData Data{};
		Data.m_StartTick = 99;
		Data.m_From = vec2(16, 48);
		Data.m_To = vec2(80, 64);
		Data.m_Type = LASERTYPE_RIFLE;
		auto *pBeam = new CLaser(&Regular, 14, &Data);
		Regular.InsertEntity(pBeam);
		const int Owner = pBeam->GetData().m_Owner;
		ASSERT_TRUE(Regular.CaptureRenderFrame(Frame, false, true));
		++Regular.m_GameTick;
		Regular.CaptureDirectShots(Frame, false);
		pBeam->Destroy();
		Regular.CaptureAdvancedShots(Frame);
		ASSERT_TRUE(Fast.ForkFastInput(Regular));
		++Fast.m_GameTick;
		Fast.CaptureDirectShots(Frame, true);
		EXPECT_EQ(Shots(Frame, 101, false, Owner), (std::vector<int>{16}));
		EXPECT_TRUE(Shots(Frame, 101, true, Owner).empty());
		EXPECT_EQ(Shots(Frame, 101, true, Owner + 1), (std::vector<int>{16}));
	}

	TEST(PredictionShots, ExpiringTailKeepsTheSelectedViewWhenNoHistoryAllocationIsAvailable)
	{
		CPredictionTestWorld World;
		CPredictionRenderFrame Frame;
		std::vector<CProjectile *> vExpired;
		for(int X = 1; X <= 64; ++X)
			vExpired.push_back(AddShot(World, X % 2, X));
		AddShot(World, 1, 100);
		ASSERT_TRUE(World.CaptureRenderFrame(Frame, false, true));
		++World.m_GameTick;
		World.CaptureDirectShots(Frame, false);
		for(auto *pExpired : vExpired)
			pExpired->Destroy();
		bool Allocated;
		{
			CPredictionAllocationFailure Failure;
			World.CaptureAdvancedShots(Frame);
			++World.m_GameTick;
			World.CaptureDirectShots(Frame, true);
			Allocated = Failure.Triggered();
		}
		EXPECT_FALSE(Allocated);
		EXPECT_EQ(Shots(Frame, 101, false, 1).size(), 65u);
		auto vPreview = Shots(Frame, 101, true, 1);
		ASSERT_EQ(vPreview.size(), 33u);
		EXPECT_EQ(vPreview.front(), 100);
		EXPECT_EQ(vPreview[1], 64);
		EXPECT_EQ(vPreview.back(), 2);
		vPreview = Shots(Frame, 101, true, 0);
		ASSERT_EQ(vPreview.size(), 33u);
		EXPECT_EQ(vPreview.front(), 100);
		EXPECT_EQ(vPreview[1], 63);
		EXPECT_EQ(vPreview.back(), 1);
	}

	TEST(PredictionShots, SingleInteriorGapCanKeepBothNeighborsWithOneAllocation)
	{
		CPredictionTestWorld World;
		CPredictionRenderFrame Frame;
		AddShot(World, 1, 10);
		std::vector<CProjectile *> vExpired;
		for(int X = 20; X < 120; ++X)
			vExpired.push_back(AddShot(World, 1, X));
		AddShot(World, 1, 120);
		ASSERT_TRUE(World.CaptureRenderFrame(Frame, false, true));
		++World.m_GameTick;
		World.CaptureDirectShots(Frame, false);
		for(auto *pExpired : vExpired)
			pExpired->Destroy();
		bool Triggered;
		{
			CPredictionAllocationFailure Failure(1);
			World.CaptureAdvancedShots(Frame);
			Triggered = Failure.Triggered();
		}
		EXPECT_FALSE(Triggered);
		++World.m_GameTick;
		World.CaptureDirectShots(Frame, true);
		EXPECT_EQ(Shots(Frame, 101, true, 1), (std::vector<int>{120, 10}));
		EXPECT_EQ(Shots(Frame, 101, true, 0).size(), 102u);
	}

	TEST(PredictionShots, OptionalAllocationFailureRetainsThePublishedBase)
	{
		CPredictionTestWorld World;
		CPredictionRenderFrame Frame;
		AddShot(World, 3, 10);
		ASSERT_TRUE(World.CaptureRenderFrame(Frame, false, true));
		++World.m_GameTick;
		AddShot(World, 3, 20);
		bool Triggered;
		{
			CPredictionAllocationFailure Failure;
			World.CaptureDirectShots(Frame, false);
			Triggered = Failure.Triggered();
		}
		ASSERT_TRUE(Triggered);
		World.CaptureAdvancedShots(Frame);
		++World.m_GameTick;
		World.CaptureDirectShots(Frame, true);
		EXPECT_EQ(Shots(Frame, 101, false, 3), (std::vector<int>{10}));
		EXPECT_EQ(Shots(Frame, 101, true, 3), (std::vector<int>{10}));
	}
}
