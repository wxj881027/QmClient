#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FREEZE_WAKEUP_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FREEZE_WAKEUP_COMPONENT_H

#include <engine/client/enums.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/hammer_hit_detection.h>

#include <array>

class CGameClient;

// 锤子唤醒来源：GoRes 自动切锤与弹窗/自动操作共用同一判定。
enum class EFreezeWakeupType
{
	NONE,
	LOCAL_HAMMER,
	EXTERNAL_HAMMER,
};

EFreezeWakeupType DetectFreezeWakeupType(CGameClient *pGameClient, int ClientId, int SnapshotTick);

// 冻结表情提醒、解冻弹窗、锤子唤醒后的自动操作（取消观战/切连接/关闭聊天）。
class CQmFreezeWakeup : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnNewSnapshot() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnWindowResize() override;
	void OnShutdown() override;

	bool HasFreezeWakeupPopups() const;
	void RenderFreezeWakeupPopups();
	void UnloadTextPopupCaches();
	void ClearFreezeWakeupPopups();

private:
	struct SFreezeWakeupPopup
	{
		bool m_Active = false;
		int m_AnchorClientId = -1;
		int m_TextType = 0;
		float m_StartTime = 0.0f;
		float m_HorizontalSign = 1.0f;
		float m_ColorPhase = 0.0f;
		bool m_UseRollingColor = false;
		ColorRGBA m_Color = ui_token::color::NEUTRAL_WHITE;
	};
	static constexpr int FREEZE_WAKEUP_POPUP_MAX = 8;
	static constexpr int TEXT_POPUP_TEXTURE_MAX = 1;
	struct STextPopupCache
	{
		STextContainerIndex m_TextContainerIndex;
		vec2 m_TextSize = vec2(0.0f, 0.0f);
	};
	SFreezeWakeupPopup m_aFreezeWakeupPopups[FREEZE_WAKEUP_POPUP_MAX];
	STextPopupCache m_aTextPopupCaches[TEXT_POPUP_TEXTURE_MAX];
	char m_aTextPopupFont[256] = "";
	CQmHammerWakeupActionTracker m_HammerWakeupActionTracker;
	bool m_aWasInFreeze[NUM_DUMMIES] = {false, false};
	int64_t m_aLastFreezeEmoteTime[NUM_DUMMIES] = {0, 0};
	int m_aLastGameplayLogicTick[NUM_DUMMIES] = {-1, -1};

	void CheckFreeze();
	void CheckHammerWakeupActions();
	void AddFreezeWakeupPopup(int WokenDummy);
	bool EnsureTextPopupCache(int TextType);
	bool AddTextPopup(int AnchorClientId, int TextType, bool UseRollingColor, ColorRGBA Color);
};

#endif
