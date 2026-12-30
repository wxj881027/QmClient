#ifndef GAME_CLIENT_COMPONENTS_NAMEPLATES_H
#define GAME_CLIENT_COMPONENTS_NAMEPLATES_H

#include <base/color.h>
#include <base/vmath.h>

#include <game/client/component.h>

#include <cstdint>

inline bool QmNameplateUsesPhysicalPixelAlignment(const float HiDpiScale, const bool IsMacos)
{
	return IsMacos && HiDpiScale > 1.0f;
}

struct CNetObj_PlayerInfo;
struct SQmChatEmojiMessage;
class CUIRect;

inline constexpr int QM_NAMEPLATE_VIEW_SLOT_COUNT = 256;

// Rank 1 / 影子查看模式复用客户端真实名牌排版：名字行、强弱钩、方向键与自由移动偏移
// 都按当前客户端配置计算，不再由查看器另写一套坐标。
struct SQmNamePlateView
{
	vec2 m_PositionBottomMiddle = vec2(0.0f, 0.0f);
	const char *m_pName = nullptr;
	int m_Slot = -1;
	bool m_Dummy = false;
	bool m_ShowName = true;
	bool m_ShowDirection = false;
	bool m_DirLeft = false;
	bool m_DirJump = false;
	bool m_DirRight = false;
	bool m_ShowHookStrongWeak = false;
	bool m_ShowHookStrongWeakId = false;
	int m_HookStrongWeakRelation = 0; // 1 = 强钩，-1 = 弱钩，0 = 中性
	int m_HookStrongWeakId = 0;
};
namespace qm_chat_bubble
{
	struct SLayout;
	struct SPalette;
}

class CNamePlates : public CComponent
{
private:
	class CNamePlatesData;
	CNamePlatesData *m_pData;
	void ResetChatBubbleAnimState(int ClientId, bool IsDestructing = false);
	void UpdateCoordXAlignFrameState();

	struct SView;
	void RenderNamePlateGame(const SView &View, vec2 Position, const CNetObj_PlayerInfo *pPlayerInfo, float Alpha, bool SpectatorChar = false);
	void RenderChatBubble(const SView &View, vec2 Position, int ClientId, float Alpha);

public:
	void SetChatBubble(int ClientId, const char *pText, const SQmChatEmojiMessage &Emoji, int64_t Start);
	float MeasurePreviewAreaHeight() const;
	void RenderNamePlatePreview(const CUIRect &PreviewArea, int Dummy);
	// 设置页预览标签：复用游戏内名牌排版与文字效果，只画名字行。
	void RenderNamePlateTextPreview(vec2 PositionBottomMiddle, const char *pText, int Slot);
	void BeginNamePlateViewFrame();
	void RenderNamePlateView(const SQmNamePlateView &View);
	void ClearChatBubble(int ClientId);
	void RenderCloudBubble(const qm_chat_bubble::SLayout &Layout, const qm_chat_bubble::SPalette &Colors, float Assembly = 1.0f);
	void ResetNamePlates();
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnGraphicsResourcesReset();
	void OnShutdown() override;
	void OnWindowResize() override;
	void OnRender() override;
	CNamePlates();
	~CNamePlates() override;
};

#endif
