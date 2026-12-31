// RankGhost 状态机测试的边界桩：只替换查看模式、CGhost 菜单/渲染和客户端外壳；
// 下载、解析、写盘、读盘、清单与队列全部走生产实现。
#include <game/client/QmUi/QmToast.h>
#include <game/client/components/chat.h>
#include <game/client/components/ghost.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/rank_ghost.h>
#include <game/client/components/qmclient/rank_ghost_parse.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/gameworld.h>

void CGhost::GetGhostCharacter(CGhostCharacter *pGhostChar, const CNetObj_Character *pChar, const CNetObj_DDNetCharacter *pDDnetChar)
{
	mem_zero(pGhostChar, sizeof(*pGhostChar));
	pGhostChar->m_X = pChar->m_X;
	pGhostChar->m_Y = pChar->m_Y;
	pGhostChar->m_VelX = pChar->m_VelX;
	pGhostChar->m_Angle = pChar->m_Angle;
	pGhostChar->m_Direction = pChar->m_Direction;
	pGhostChar->m_Weapon = pChar->m_Weapon;
	pGhostChar->m_HookState = pChar->m_HookState;
	pGhostChar->m_HookX = pChar->m_HookX;
	pGhostChar->m_HookY = pChar->m_HookY;
	pGhostChar->m_AttackTick = pChar->m_AttackTick;
	pGhostChar->m_Tick = pChar->m_Tick;
	(void)pDDnetChar;
}

int CGhost::FreeSlots() const { return 0; }
void CGhost::StartRender(int Tick) { (void)Tick; }
void CGhost::ManualSetSpeed(float Speed) { (void)Speed; }
int CGhost::ManualPlaybackTick() const { return 0; }
void CGhost::ManualSetPlaying(bool Playing) { (void)Playing; }
void CGhost::ManualSeek(int RelativeTick) { (void)RelativeTick; }
int CGhost::Load(const char *pFilename)
{
	(void)pFilename;
	return -1;
}
bool CGhost::ReadTrackFile(IStorage *pStorage, const char *pFilename, const char *pMap, const SHA256_DIGEST &MapSha, unsigned MapCrc, CGhostItem &Candidate)
{
	(void)pMap;
	(void)MapSha;
	(void)MapCrc;
	if(pStorage == nullptr || pFilename == nullptr || !pStorage->FileExists(pFilename, IStorage::TYPE_SAVE))
		return false;
	Candidate.Reset();
	str_copy(Candidate.m_aFilename, pFilename, sizeof(Candidate.m_aFilename));
	return true;
}
int CGhost::PublishPreparedTrack(CGhostItem &Candidate)
{
	(void)Candidate;
	return -1;
}
int CGhost::LoadPrepared(const char *pFilename, const char *pOwner, const CGhostSkin &Skin, int StartTick, CGhostPath &&Path)
{
	(void)pFilename;
	(void)pOwner;
	(void)Skin;
	(void)StartTick;
	(void)Path;
	return -1;
}
bool CGhost::CanLoad(const char *pFilename)
{
	(void)pFilename;
	return false;
}
void CGhost::Unload(int Slot) { (void)Slot; }

void CMenus::GhostlistPopulate() {}

int CGameClient::LastRaceTick() const { return -1; }

void CChat::Echo(const char *pString) { (void)pString; }

// 查看模式在这里始终返回空世界。释放空槽数组也只需要析构符号，不链接实体模拟。
CGameWorld::SSlots::~SSlots() = default;
CGameWorld::~CGameWorld() = default;

void qm_ui::Toast(EQmToastKind Kind, const char *pText, const SToastOptions &Options)
{
	(void)Kind;
	(void)pText;
	(void)Options;
}

// ===== 查看模式边界 =====

void CRankGhost::SParseState::PrepareTimeline() {}
void CRankGhost::SParseState::RecordViewTimeline(const CSnapshot *pSnapshot, int RelTick, int SwitchTeam)
{
	(void)pSnapshot;
	(void)RelTick;
	(void)SwitchTeam;
}
void CRankGhost::AdoptTimeline(SParseState &Prepared) { (void)Prepared; }
void CRankGhost::UpdateRunNeighbors() {}
void CRankGhost::CancelRunSwitch() {}
void CRankGhost::EnterViewMode() {}
bool CRankGhost::IsViewModeActive() const { return false; }
bool CRankGhost::ViewIsRankReplay() const { return false; }
void CRankGhost::EndViewSessionState() {}
void CRankGhost::UpdateViewTimeline() {}
void CRankGhost::DispatchViewEvent(const SViewEvent &Event) { (void)Event; }
void CRankGhost::DispatchViewMessage(const SViewMessage &Msg) { (void)Msg; }
void CRankGhost::ApplyViewSwitchState(const SViewSwitchState &State) { (void)State; }
bool CRankGhost::LoadViewTimeline() { return false; }
bool CRankGhost::ViewTimelinePath(char *pBuf, size_t BufSize) const
{
	(void)pBuf;
	(void)BufSize;
	return false;
}
void CRankGhost::KickViewTimelineRebuild() {}
bool CRankGhost::GetViewState(SViewState &Out) const
{
	(void)Out;
	return false;
}
void CRankGhost::ViewStop() {}
bool CRankGhost::ViewPracticeGroup(const char *pGroupDir)
{
	(void)pGroupDir;
	return false;
}
bool CRankGhost::ViewGhostFile(const char *pFilename)
{
	(void)pFilename;
	return false;
}
CGameWorld *CRankGhost::ViewMechanismWorld() const { return nullptr; }
bool CRankGhost::ViewDraggerTarget(vec2 Pos, vec2 *pTarget, bool IgnoreWalls) const
{
	(void)Pos;
	(void)pTarget;
	(void)IgnoreWalls;
	return false;
}
void CRankGhost::ViewSelectMember(int Index) { (void)Index; }
void CRankGhost::ViewSetCameraMode(EViewCameraMode Mode) { (void)Mode; }
void CRankGhost::ViewAdjustZoomPersonal(float DeltaSteps) { (void)DeltaSteps; }
void CRankGhost::ViewSetZoomPersonal(float Steps) { (void)Steps; }
bool CRankGhost::ViewFocusAllMembers(vec2 *pCenter, vec2 *pSize) const
{
	(void)pCenter;
	(void)pSize;
	return false;
}
bool CRankGhost::ViewFreeCameraCenter(vec2 *pOut) const
{
	(void)pOut;
	return false;
}
void CRankGhost::ViewFreeCameraPan(float Dx, float Dy)
{
	(void)Dx;
	(void)Dy;
}
bool CRankGhost::ViewMemberName(int Index, char *pBuf, size_t BufSize) const
{
	(void)Index;
	(void)pBuf;
	(void)BufSize;
	return false;
}
bool CRankGhost::ViewMemberTeam(int Index, int *pTeam) const
{
	(void)Index;
	(void)pTeam;
	return false;
}
bool CRankGhost::ViewFocus(vec2 *pOut) const
{
	(void)pOut;
	return false;
}
