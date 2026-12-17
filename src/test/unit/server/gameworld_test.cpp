// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <base/logger.h>
#include <base/types.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/kernel.h>
#include <engine/server/databases/connection.h>
#include <engine/server/databases/connection_pool.h>
#include <engine/server/register.h>
#include <engine/server/server.h>
#include <engine/server/server_logger.h>
#include <engine/shared/assertion_logger.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/server/entities/character.h>
#include <game/server/entities/laser.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>
#include <game/server/save.h>
#include <game/version.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <limits>
#include <memory>
#include <thread>
#include <vector>

bool IsInterrupted()
{
	return false;
}

std::vector<std::string> FakeQueue;
std::vector<std::string> FetchAndroidServerCommandQueue()
{
	return FakeQueue;
}

class CTestGameWorld : public ::testing::Test
{
public:
	IGameServer *m_pGameServer = nullptr;
	CServer *m_pServer = nullptr;
	std::unique_ptr<IKernel> m_pKernel;
	CTestInfo m_TestInfo;
	std::unique_ptr<IStorage> m_pStorage;
	IEngineHttp *m_pEngineHttp = nullptr;

	CGameContext *GameServer()
	{
		return (CGameContext *)m_pGameServer;
	}

	CTestGameWorld()
	{
		CServer *pServer = CreateServer();
		m_pServer = pServer;

		m_pKernel = std::unique_ptr<IKernel>(IKernel::Create());
		m_pKernel->RegisterInterface(m_pServer);
		m_pEngineHttp = CreateEngineHttp();
		m_pKernel->RegisterInterface(m_pEngineHttp);
		m_pKernel->RegisterInterface(static_cast<IHttp *>(m_pEngineHttp), false);

		IEngine *pEngine = CreateTestEngine(GAME_NAME);
		m_pKernel->RegisterInterface(pEngine);

		m_TestInfo.m_DeleteTestStorageFilesOnSuccess = true;
		m_pStorage = m_TestInfo.CreateTestStorage();
		EXPECT_NE(m_pStorage, nullptr);
		m_pKernel->RegisterInterface(m_pStorage.get(), false);

		IConsole *pConsole = CreateConsole(CFGFLAG_SERVER | CFGFLAG_ECON).release();
		m_pKernel->RegisterInterface(pConsole);

		IConfigManager *pConfigManager = CreateConfigManager();
		m_pKernel->RegisterInterface(pConfigManager);

		IEngineMap *pEngineMap = CreateEngineMap();
		m_pKernel->RegisterInterface(pEngineMap);
		m_pKernel->RegisterInterface(static_cast<IMap *>(pEngineMap), false);

		IEngineAntibot *pEngineAntibot = CreateEngineAntibot();
		m_pKernel->RegisterInterface(pEngineAntibot);
		m_pKernel->RegisterInterface(static_cast<IAntibot *>(pEngineAntibot), false);

		m_pGameServer = CreateGameServer();
		m_pKernel->RegisterInterface(m_pGameServer);

		pEngine->Init();
		pConsole->Init();
		pConfigManager->Init();

		m_pServer->RegisterCommands();

		EXPECT_NE(m_pServer->LoadMap("coverage"), 0);

		m_pServer->m_RunServer = CServer::RUNNING;

		m_pServer->m_AuthManager.Init();

		{
			int Size = GameServer()->PersistentClientDataSize();
			for(auto &Client : m_pServer->m_aClients)
			{
				Client.m_HasPersistentData = false;
				Client.m_pPersistentData = malloc(Size);
			}
		}
		m_pServer->m_pPersistentData = malloc(GameServer()->PersistentDataSize());
		EXPECT_NE(m_pServer->LoadMap("coverage"), 0);

		EXPECT_TRUE(m_pEngineHttp->Init(std::chrono::seconds{2})) << "Failed to initialize the HTTP client";

		pServer->m_NetServer.SetCallbacks(
			CServer::NewClientCallback,
			CServer::NewClientNoAuthCallback,
			CServer::ClientRejoinCallback,
			CServer::DelClientCallback, pServer);

		pServer->m_Econ.Init(pServer->Config(), pServer->Console(), &pServer->m_ServerBan);

		pServer->m_Fifo.Init(pServer->Console(), pServer->Config()->m_SvInputFifo, CFGFLAG_SERVER);
		m_pServer->Antibot()->Init();
		GameServer()->OnInit(nullptr);
		pServer->ReadAnnouncementsFile();
		pServer->InitMaplist();
	}

	~CTestGameWorld() override
	{
		m_pServer->m_Econ.Shutdown();
		m_pServer->m_Fifo.Shutdown();
		m_pEngineHttp->Shutdown();
		m_pGameServer->OnShutdown(nullptr);
		m_pServer->m_pMap->Unload();
		m_pServer->DbPool()->OnShutdown();
	}
};

static bool FindTuneZone(const CCollision *pCollision, int &OutZone, vec2 &OutPos)
{
	for(int Index = 0; Index < pCollision->GetWidth() * pCollision->GetHeight(); Index++)
	{
		if(pCollision->IsTune(Index) != 0)
		{
			OutZone = pCollision->IsTune(Index);
			OutPos = vec2((Index % pCollision->GetWidth() + 0.5f) * 32.0f, (Index / pCollision->GetWidth() + 0.5f) * 32.0f);
			return true;
		}
	}
	return false;
}

TEST_F(CTestGameWorld, ExplosionStrengthDoesNotFollowSpectatorCamera)
{
	const CCollision *pCollision = GameServer()->Collision();
	int TuneZone = 0;
	vec2 TuneZonePos(0.0f, 0.0f);
	ASSERT_TRUE(FindTuneZone(pCollision, TuneZone, TuneZonePos));

	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "tune_zone %d explosion_strength 60", TuneZone);
	GameServer()->Console()->ExecuteLine(aBuf, IConsole::CLIENT_ID_UNSPECIFIED);

	g_Config.m_DbgDummies = 1;
	m_pServer->UpdateDebugDummies(false);
	GameServer()->OnTick();
	const int OwnerId = m_pServer->MaxClients() - 1;
	CPlayer *pOwner = GameServer()->m_apPlayers[OwnerId];
	CCharacter *pChr = GameServer()->GetPlayerChar(OwnerId);
	ASSERT_NE(pChr, nullptr);
	ASSERT_EQ(pCollision->IsTune(pCollision->GetMapIndex(pChr->m_Pos)), 0);

	// paused with the spectator camera inside the tune zone, the character is still in the world
	pOwner->Pause(CPlayer::PAUSE_PAUSED, true);
	CNetObj_PlayerInput Input = {};
	Input.m_TargetX = round_to_int(TuneZonePos.x);
	Input.m_TargetY = round_to_int(TuneZonePos.y);
	Input.m_PlayerFlags = PLAYERFLAG_PLAYING | PLAYERFLAG_SPEC_CAM;
	GameServer()->OnClientDirectInput(OwnerId, &Input);
	GameServer()->OnTick();
	ASSERT_EQ(pOwner->m_TuneZone, TuneZone);

	// within the inner radius the force is twice the explosion strength
	const float VelBefore = pChr->GetCore().m_Vel.y;
	GameServer()->CreateExplosion(pChr->m_Pos + vec2(0.0f, 16.0f), OwnerId, WEAPON_GRENADE, false, -1);
	EXPECT_NEAR(VelBefore - pChr->GetCore().m_Vel.y, 2 * GameServer()->GlobalTuning()->m_ExplosionStrength, 0.01f);
}

TEST_F(CTestGameWorld, ExplosionStrengthOfOwnerWithoutCharacter)
{
	const CCollision *pCollision = GameServer()->Collision();
	int TuneZone = 0;
	vec2 TuneZonePos(0.0f, 0.0f);
	ASSERT_TRUE(FindTuneZone(pCollision, TuneZone, TuneZonePos));

	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "tune_zone %d explosion_strength 60", TuneZone);
	GameServer()->Console()->ExecuteLine(aBuf, IConsole::CLIENT_ID_UNSPECIFIED);

	g_Config.m_DbgDummies = 2;
	m_pServer->UpdateDebugDummies(false);
	GameServer()->OnTick();
	const int OwnerId = m_pServer->MaxClients() - 1;
	CPlayer *pOwner = GameServer()->m_apPlayers[OwnerId];
	CCharacter *pTarget = GameServer()->GetPlayerChar(m_pServer->MaxClients() - 2);
	ASSERT_NE(pOwner->GetCharacter(), nullptr);
	ASSERT_NE(pTarget, nullptr);

	// the owner dies inside the tune zone, its explosions keep using that zone
	pOwner->GetCharacter()->m_Pos = TuneZonePos;
	pOwner->Tick();
	pOwner->KillCharacter(WEAPON_GAME, false);
	ASSERT_EQ(pOwner->GetCharacter(), nullptr);

	const float VelBefore = pTarget->GetCore().m_Vel.y;
	GameServer()->CreateExplosion(pTarget->m_Pos + vec2(0.0f, 16.0f), OwnerId, WEAPON_GRENADE, false, -1);
	EXPECT_NEAR(VelBefore - pTarget->GetCore().m_Vel.y, 2 * GameServer()->TuningList()[TuneZone].m_ExplosionStrength, 0.01f);
}

TEST_F(CTestGameWorld, ClosestCharacter)
{
	CNetObj_PlayerInput Input = {};
	CCharacter *pChr1 = new(0) CCharacter(&GameServer()->m_World, Input);
	pChr1->m_Pos = vec2(0, 0);
	GameServer()->m_World.InsertEntity(pChr1);

	CCharacter *pChr2 = new(1) CCharacter(&GameServer()->m_World, Input);
	pChr2->m_Pos = vec2(10, 10);
	GameServer()->m_World.InsertEntity(pChr2);

	CCharacter *pClosest = GameServer()->m_World.ClosestCharacter(vec2(1, 1), 20, nullptr);
	EXPECT_EQ(pClosest, pChr1);
}

// 找一段水平方向没有墙、传送与传送武器的空地图段，用作激光测试的固定发射位置。
static bool FindFreeHorizontalSegment(const CCollision *pCollision, float Length, vec2 &OutFrom)
{
	for(int y = 2; y < pCollision->GetHeight() - 2; y++)
	{
		for(int x = 2; x < pCollision->GetWidth() - 2; x++)
		{
			const vec2 From((x + 0.5f) * 32.0f, (y + 0.5f) * 32.0f);
			if(pCollision->IntersectLine(From, From + vec2(Length, 0.0f), nullptr, nullptr) != 0)
				continue;
			bool Free = true;
			for(float Offset = 0.0f; Offset <= Length && Free; Offset += 16.0f)
			{
				const int Index = pCollision->GetPureMapIndex(From + vec2(Offset, 0.0f));
				Free = pCollision->GetTileIndex(Index) == 0 && pCollision->GetFrontTileIndex(Index) == 0 &&
				       pCollision->IsTeleport(Index) == 0 && pCollision->IsTeleportWeapon(Index) == 0;
			}
			if(Free)
			{
				OutFrom = From;
				return true;
			}
		}
	}
	return false;
}

TEST_F(CTestGameWorld, LaserOfPlayerWithoutCharacterHitsOthers)
{
	vec2 From;
	ASSERT_TRUE(FindFreeHorizontalSegment(GameServer()->Collision(), 200.0f, From));
	g_Config.m_SvHit = 1;

	// 发射者先进入服务器再死亡（没有角色），激光仍应能命中其他玩家。
	g_Config.m_DbgDummies = 1;
	m_pServer->UpdateDebugDummies(false);
	GameServer()->OnTick();
	CCharacter *pTarget = GameServer()->GetPlayerChar(m_pServer->MaxClients() - 1);
	ASSERT_NE(pTarget, nullptr);
	pTarget->m_Pos = From + vec2(150.0f, 0.0f);
	pTarget->Freeze(10);
	ASSERT_NE(pTarget->m_FreezeTime, 0);

	g_Config.m_DbgDummies = 2;
	m_pServer->UpdateDebugDummies(false);
	const int OwnerId = m_pServer->MaxClients() - 2;
	ASSERT_EQ(GameServer()->GetPlayerChar(OwnerId), nullptr);

	new CLaser(&GameServer()->m_World, From, vec2(1.0f, 0.0f), 800.0f, OwnerId, WEAPON_LASER);

	EXPECT_EQ(pTarget->m_FreezeTime, 0); // NOLINT(clang-analyzer-unix.Malloc)
}

TEST_F(CTestGameWorld, IntersectEntity)
{
	CNetObj_PlayerInput Input = {};
	CCharacter *pChrLeft = new(0) CCharacter(&GameServer()->m_World, Input);
	pChrLeft->m_Pos = vec2(15, 10);
	GameServer()->m_World.InsertEntity(pChrLeft);

	CCharacter *pChrRight = new(1) CCharacter(&GameServer()->m_World, Input);
	pChrRight->m_Pos = vec2(16, 10);
	GameServer()->m_World.InsertEntity(pChrRight);

	float Radius = 5.0f;
	vec2 IntersectAt;
	CCharacter *pIntersectedChar;

	// both tees are exactly on the line
	// if we go intersect left to right we find the left one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(10, 10), // intersect from
		vec2(20, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrLeft);

	// if we intersect right to left we find the right one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrRight);

	// but not if we ignore the right one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		pChrRight, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrLeft);

	// or we force find the left one

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		pChrLeft /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrLeft);

	// pNotThis == pThisOnly => nullptr

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(20, 10), // intersect from
		vec2(10, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		pChrLeft, // pNotThis
		-1, // CollideWith
		pChrLeft /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, nullptr);

	// the tee closer to the start of the intersection line
	// will not be matched if it is further than Radius away
	// from the line

	vec2 CloserToFromButTooFarFromLine = vec2(11, 11 + Radius + pChrLeft->GetProximityRadius());
	pChrLeft->SetPosition(CloserToFromButTooFarFromLine);
	pChrLeft->m_Pos = CloserToFromButTooFarFromLine;

	pIntersectedChar = (CCharacter *)GameServer()->m_World.IntersectEntity(
		vec2(10, 10), // intersect from
		vec2(20, 10), // intersect to
		Radius,
		CGameWorld::ENTTYPE_CHARACTER,
		IntersectAt,
		nullptr, // pNotThis
		-1, // CollideWith
		nullptr /* pThisOnly */);
	EXPECT_EQ(pIntersectedChar, pChrRight);
}

TEST_F(CTestGameWorld, BasicTick)
{
	int ClientId = 0;
	bool Afk = true;
	int LastWhisperTo = -1;
	const int StartTeam = GameServer()->m_pController->GetAutoTeam(ClientId);
	GameServer()->CreatePlayer(ClientId, StartTeam, Afk, LastWhisperTo);

	GameServer()->OnTick();
}

TEST_F(CTestGameWorld, CharacterEmote)
{
	int ClientId = 0;
	bool Afk = true;
	int LastWhisperTo = -1;
	GameServer()->CreatePlayer(ClientId, TEAM_GAME, Afk, LastWhisperTo);
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	pPlayer->ForceSpawn(vec2(0, 0));
	CCharacter *pChr = pPlayer->GetCharacter();
	ASSERT_NE(pChr, nullptr);

	// afk
	pPlayer->SetAfk(true);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_BLINK);

	// not afk
	pPlayer->SetAfk(false);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_NORMAL);

	// frozen
	pChr->Freeze(10);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_BLINK);

	// frozen and paused
	pPlayer->Pause(CPlayer::PAUSE_PAUSED, true);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_NORMAL);

	// ninja jetpack
	pPlayer->Pause(CPlayer::PAUSE_NONE, true);
	pChr->Unfreeze();
	pPlayer->m_NinjaJetpack = true;
	pChr->m_NinjaJetpack = true;
	pChr->SetJetpack(true);
	pChr->SetActiveWeapon(WEAPON_GUN);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_HAPPY);

	// /emote angry 3 chat command
	pChr->SetEmote(EMOTE_ANGRY, GameServer()->Server()->Tick() + GameServer()->Server()->TickSpeed() * 3);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_ANGRY);

	// /emote angry 3 chat command and frozen
	pChr->Freeze(10);
	ASSERT_EQ(pChr->DetermineEyeEmote(), EMOTE_ANGRY);
}

TEST_F(CTestGameWorld, CharacterHandlesEmptySnapshotIdPool)
{
	std::vector<int> vIds;
	while(const std::optional<int> Id = m_pServer->SnapNewId())
	{
		vIds.push_back(*Id);
	}

	CNetObj_PlayerInput Input = {};
	CCharacter Character(&GameServer()->m_World, Input);

	for(const int Id : vIds)
	{
		m_pServer->SnapFreeId(Id);
	}
}

TEST(Tunings, OutOfRangeBecomesIntMin)
{
	const float IntMin = std::numeric_limits<int>::min() / 100.0f;
	CTuneParam Param;
	EXPECT_EQ((float)(Param = 555555555555555.0f), IntMin);
	EXPECT_EQ((float)(Param = -555555555555555.0f), IntMin);
	EXPECT_EQ((float)(Param = std::numeric_limits<float>::quiet_NaN()), IntMin);
	EXPECT_EQ((float)(Param = 0.5f), 0.5f);
}

TEST_F(CTestGameWorld, SaveTeeStringRoundTrip)
{
	const int ClientId = 0;
	GameServer()->CreatePlayer(ClientId, TEAM_GAME, false, -1);

	// ClientName() only reports the real name once the client is known to the game.
	str_copy(m_pServer->m_aClients[ClientId].m_aName, "TestTee");
	m_pServer->m_aClients[ClientId].m_State = CServer::CClient::STATE_INGAME;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	ASSERT_NE(pPlayer, nullptr);
	CCharacter *pChr = pPlayer->ForceSpawn(vec2(100, 200));
	ASSERT_NE(pChr, nullptr);

	CSaveTee Saved;
	Saved.Save(pChr);

	char aSerialized[MAX_SAVE_TEE_STRING_LENGTH];
	Saved.GetString(nullptr, aSerialized, sizeof(aSerialized));
	ASSERT_GT(str_length(aSerialized), 0);

	CSaveTee Restored;
	ASSERT_TRUE(Restored.FromString(aSerialized, 1));
	EXPECT_STREQ(Restored.GetName(), "TestTee");

	// Re-serializing the parsed tee has to yield the exact same string,
	// otherwise the format silently loses data on a savegame round trip.
	char aReserialized[MAX_SAVE_TEE_STRING_LENGTH];
	Restored.GetString(nullptr, aReserialized, sizeof(aReserialized));
	EXPECT_STREQ(aReserialized, aSerialized);
}

TEST_F(CTestGameWorld, SaveTeamStringRoundTrip)
{
	const int ClientId = 0;
	GameServer()->CreatePlayer(ClientId, TEAM_GAME, false, -1);

	// ClientName() only reports the real name once the client is known to the game.
	str_copy(m_pServer->m_aClients[ClientId].m_aName, "TestTee");
	m_pServer->m_aClients[ClientId].m_State = CServer::CClient::STATE_INGAME;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	ASSERT_NE(pPlayer, nullptr);
	ASSERT_NE(pPlayer->ForceSpawn(vec2(100, 200)), nullptr);

	// Put the player on a real DDRace team. Team 0 (TEAM_FLOCK) is also the
	// default for every empty slot, so it would count all clients.
	const int Team = 1;
	GameServer()->m_pController->Teams().m_Core.Team(ClientId, Team);

	CSaveTeam SavedTeam;
	// Force to serialize the team even before it is in the started state.
	ASSERT_EQ(SavedTeam.Save(GameServer(), Team, false, true), ESaveResult::SUCCESS);

	char aTiny[2];
	EXPECT_EQ(SavedTeam.GetString(aTiny, sizeof(aTiny)), nullptr);
	char aSerialized[MAX_SAVE_STRING_LENGTH];
	const char *pSerialized = SavedTeam.GetString(aSerialized, sizeof(aSerialized));
	ASSERT_NE(pSerialized, nullptr);
	EXPECT_GT(str_length(aSerialized), 0);

	CSaveTeam RestoredTeam;
	ASSERT_EQ(RestoredTeam.FromString(aSerialized), 0);
	EXPECT_EQ(RestoredTeam.GetMembersCount(), 1);

	// Re-serializing the parsed team has to yield the exact same string,
	// otherwise the format silently loses data on a savegame round trip.
	char aReserialized[MAX_SAVE_STRING_LENGTH];
	const char *pReserialized = RestoredTeam.GetString(aReserialized, sizeof(aReserialized));
	ASSERT_NE(pReserialized, nullptr);
	EXPECT_STREQ(aReserialized, aSerialized);
}
