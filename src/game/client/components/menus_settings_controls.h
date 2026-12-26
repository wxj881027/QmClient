/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_MENUS_SETTINGS_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_MENUS_SETTINGS_CONTROLS_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/component.h>
#include <game/client/components/binds.h>
#include <game/client/components/qmclient/bind_overview.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <cstdint>
#include <memory>
#include <vector>

struct SSettingsCardDefinition;
class CSettingsContentLayoutFlow;
namespace qm_card_catalog
{
	struct SQmCardBuildContext;
	struct QmCardRenderHook;
}

class CBindSlotUiElement
{
public:
	CBindSlot m_Bind;
	CButtonContainer m_KeyReaderButton;
	CButtonContainer m_KeyResetButton;
	bool m_ToBeDeleted = false;

	CBindSlotUiElement(const CBindSlot &Bind) :
		m_Bind(Bind) {}

	bool operator<(const CBindSlotUiElement &Other) const;
};

class CBindOption
{
public:
	EBindOptionGroup m_Group;
	const char *m_pLabel;
	std::string m_Command;
	// 控制页悬浮 Tips 的详细说明（Localize key）；nullptr = 只显示命令串。
	// 放在 m_Command 之后，避免打乱已有的 {Group, Label, Command} 聚合初始化。
	const char *m_pDescription = nullptr;
	const char *m_pLabelContext = nullptr;
	// 动态分组（绑定菜单预设）的行名：来自预设栏轮盘名，随轮盘改名重建。
	std::string m_LabelOverride;
	std::vector<CBindSlotUiElement> m_vCurrentBinds;
	CButtonContainer m_AddBindButtonContainer;
	// 左侧说明文本：点击把该行命令复制到剪贴板。
	CButtonContainer m_CopyCommandButton;
	char m_TooltipButtonId;
	// 新增键由独立的空槽录入，列表排序、扩容时录入控件的地址也保持稳定。
	std::unique_ptr<CBindSlotUiElement> m_pEmptyBind = std::make_unique<CBindSlotUiElement>(EMPTY_BIND_SLOT);

	std::vector<CBindSlotUiElement>::iterator GetBindSlotElement(const CBindSlot &BindSlot);
	const char *LabelText() const;
	bool MatchesSearch(const char *pSearch) const;
};

class CMenusSettingsControls : public CComponentInterfaces
{
public:
	// 控制页签移除了已升级为独立 3D 编辑页面的「绑定」，保留「控制 / 指令工坊 / CFG」三栏。
	enum class ETab
	{
		CONTROLS,
		CONFIGS,
		WORKSHOP,
		// CFG 文本编辑器：编辑 qm_bind/ 下的 cfg 脚本，可运行、可绑定 exec（取代旧的蓝图页签）。
		CFG_EDITOR,
		NUM,
	};

	void OnInterfacesInit(CGameClient *pClient) override;
	void Render(CUIRect MainView);
	void SetTab(ETab Tab);

private:
	friend class CMenus;
	friend struct qm_card_catalog::QmCardRenderHook;
	SSettingsContentMetrics m_CardMetrics{};
	ETab m_Tab = ETab::CONTROLS;
	CScrollRegion *m_pCardScrollRegion = nullptr;
	void PrepareSettingsCards(const SSettingsContentMetrics &Metrics, bool ReadOnly, CScrollRegion *pScrollRegion);
	uint64_t SettingsCardsRevision(bool ReadOnly) const;
	bool BuildSettingsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, SSettingsCardDefinition &Out);
	static const char *BindGroupCardStableId(EBindOptionGroup Group);
	static void SyncBindGroupExpanded(bool *pExpanded);
	bool m_aBindGroupExpanded[(int)EBindOptionGroup::NUM];
	CButtonContainer m_aBindGroupExpandButtons[(int)EBindOptionGroup::NUM];
	std::vector<CBindOption> m_vBindOptions;
	size_t m_NumPredefinedBindOptions = 0;
	size_t m_PracticeHudBindOptionIndex = static_cast<size_t>(-1);
	bool m_BindOptionsDirty = true;
	uint64_t m_BindOptionsRevision = 0;
	uint64_t m_BindWheelRevision = 0;
	uint64_t m_BindLayoutRevision = 1;
	void UpdateBindOptions();
	// 绑定菜单卡片行跟随预设栏轮盘：重建静态动作之后的动态段（轮盘 + 练习 HUD）。
	void RebuildDynamicBindOptions();

	CScrollRegion m_SettingsScrollRegion;
	CButtonContainer m_UndoButton;
	CButtonContainer m_RedoButton;
	CButtonContainer m_ResetToDefaultButton;
	CLineInputBuffered<128> m_FilterInput;
	int m_CurrentSearchMatch = 0;
	std::vector<int> m_vSearchMatches;
	bool m_SearchMatchReveal = false;
	void UpdateSearchMatches(bool ExpandMatches = true);

	void RenderSettingsBinds(EBindOptionGroup Group, CUIRect View, bool ReadOnly);
	void RenderFastPracticeSettings(CSettingsContentLayoutFlow &Flow, bool ReadOnly);

	void RenderSettingsMouse(CUIRect View);
	std::vector<CButtonContainer> m_vJoystickIngameModeButtonContainers = {{}, {}};
	char m_aaJoystickAxisCheckboxIds[NUM_JOYSTICK_AXES][2]; // 2 for X and Y buttons
	CScrollRegion m_JoystickDropDownScrollRegion;
	CUi::SDropDownState m_JoystickDropDownState;

	void RenderSettingsJoystick(CUIRect View, bool ReadOnly);
	void RenderMobileSpectator(CUIRect View, bool ReadOnly);
	void RenderJoystickAxisPicker(CUIRect View, bool ReadOnly);
	void RenderJoystickBar(const CUIRect *pRect, float Current, float Tolerance, bool Active);
	bool DoSettingsControlsNumericField(const char *pTextId, const void *pId, int *pOption, const CUIRect &Rect, const char *pLabel, int Min, int Max, const IScrollbarScale *pScale = &CUi::ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "");

	void DoSettingsControlsLabel(const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps = {}) const;
	void DoSettingsControlsMenuLabel(const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &Props = {}, int MaxWidth = -1) const;
	int DoSettingsControlsToggle(const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, bool ProcessInput = true) const;
};

#endif
