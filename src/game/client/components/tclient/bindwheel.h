#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_BINDWHEEL_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_BINDWHEEL_H

#include <base/str.h>

#include <engine/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/bind_menu_preview.h>
#include <game/client/components/qmclient/bindwheel_state.h>
#include <game/client/components/qmclient/practice_menu.h>
#include <game/client/components/qmclient/wheel_presets.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

class IConfigManager;

enum
{
	BINDWHEEL_MAX_NAME = 64,
	BINDWHEEL_MAX_CMD = 1024,
	BINDWHEEL_MAX_BINDS = 64,
	BINDWHEEL_MAX_MENUS = 32,
	BINDWHEEL_MAX_ID = 32,
};

class CBindWheel : public CComponent
{
	float m_RevealProgress = 0.0f;
	float m_RevealVelocity = 0.0f;

	CQmBindWheelState m_State;

	int m_SelectedBind = -1;
	int m_ListScroll = 0;
	bool m_JustOpened = false;
	qm_bind_menu_preview::SLayout m_LastLayout{};
	std::vector<int> m_vVisibleBindIndices;
	struct SResolvedBind
	{
		qm_bind_menu::EMenu m_Menu = qm_bind_menu::EMenu::CUSTOM;
		std::optional<qm_wheel_presets::SPreset> m_Preset;
		bool m_LegacyScript = false;
		bool m_KnownType = false;
	};
	std::map<std::string, SResolvedBind> m_ResolvedBinds;

	static void ConOpenBindwheel(IConsole::IResult *pResult, void *pUserData);
	static void ConOpenBindMenu(IConsole::IResult *pResult, void *pUserData);
	static void ConAddBindwheelLegacy(IConsole::IResult *pResult, void *pUserData);
	static void ConAddBindwheel(IConsole::IResult *pResult, void *pUserData);
	static void ConAddBindwheelMenu(IConsole::IResult *pResult, void *pUserData);
	static void ConAddBindwheelFor(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveBindwheel(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveAllBindwheelBinds(IConsole::IResult *pResult, void *pUserData);
	static void ConBindwheelExecuteHover(IConsole::IResult *pResult, void *pUserData);

	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);

public:
	class CWheel
	{
	public:
		char m_aId[BINDWHEEL_MAX_ID] = "";
		char m_aName[BINDWHEEL_MAX_NAME] = "";
		qm_bind_menu::EMenu m_Type = qm_bind_menu::EMenu::CUSTOM;
		EQmBindWheelLayout m_Layout = EQmBindWheelLayout::LIST;
	};

	class CBind
	{
	public:
		char m_aName[BINDWHEEL_MAX_NAME] = "EMPTY";
		char m_aCommand[BINDWHEEL_MAX_CMD] = "";
		// 空字符串代表旧版公共轮盘条目；非空时只归属对应轮盘。
		char m_aWheel[BINDWHEEL_MAX_ID] = "";

		bool operator==(const CBind &Other) const
		{
			return str_comp(m_aName, Other.m_aName) == 0 &&
			       str_comp(m_aCommand, Other.m_aCommand) == 0 &&
			       str_comp(m_aWheel, Other.m_aWheel) == 0;
		}
	};

	std::vector<CBind> m_vBinds;
	std::vector<CWheel> m_vWheels;

private:
	uint64_t m_WheelsRevision = 1;

public:
	CBindWheel();
	int Sizeof() const override { return sizeof(*this); }

	void OnReset() override;
	void OnRender() override;
	void OnConsoleInit() override;
	void OnRelease() override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	bool OnInput(const IInput::CEvent &Event) override;

	bool AddBind(const char *Name, const char *Command);
	bool SetBind(int Index, const char *pName, const char *pCommand);
	bool AddBindToWheel(const char *pWheelId, const char *pName, const char *pCommand);
	bool SetBindForWheel(const char *pWheelId, int Index, const char *pName, const char *pCommand);
	void RemoveBind(const char *Name, const char *Command);
	void RemoveBind(int Index);
	void RemoveAllBinds();
	int FindWheel(const char *pWheelId) const;
	int FindDefaultWheel(qm_bind_menu::EMenu Type) const;
	int AddWheel(const char *pName, qm_bind_menu::EMenu Type, EQmBindWheelLayout Layout);
	bool SetWheel(int Index, const char *pName, qm_bind_menu::EMenu Type, EQmBindWheelLayout Layout);
	bool RemoveWheel(int Index);
	bool IsBuiltinWheel(int Index) const;
	bool CanDeleteWheel(int Index) const;
	const char *WheelDisplayName(int Index) const;
	std::vector<int> VisibleBindIndices(int Wheel);
	const qm_wheel_presets::SPreset *FindChatShortcut(const char *pTitle, int IgnoreIndex = -1);
	bool HasDuplicateChatShortcut(const char *pTitle, int IgnoreIndex);
	const char *WheelIdForBind(int Index) const;
	// 预设栏（轮盘列表）每次增删改都递增，控制页绑定菜单卡片据此实时重建行与名称。
	uint64_t WheelsRevision() const { return m_WheelsRevision; }
	std::optional<qm_bind_menu::EMenu> ClassifyCommand(const char *pCommand);
	std::optional<std::string> ReadExecConfig(const char *pPath);

	void ExecuteHoveredBind();
	void ExecuteBind(int Bind);

	bool IsActive() const { return m_State.IsActive(); }
	qm_bind_menu::EMenu MenuForBind(int Index);
	const qm_wheel_presets::SPreset *PresetForBind(int Index);
	const qm_wheel_presets::SPreset *PresetForCommand(const char *pCommand);
	// 当前练习角色处于哪些开关状态（单人、深冻、各类武器等），用于菜单条目和预览显示主动作名。
	qm_practice_menu::TToggleMask PracticeMenuToggleMask() const;

private:
	// 练习菜单条目按当前上下文临时生成，不写入 bind 配置；只在 PRACTICE 菜单打开时使用。
	std::vector<CBind> m_vPracticeBinds;
	std::vector<const char *> m_vPracticeCategories;

	void OpenMenu(qm_bind_menu::EMenu Menu);
	void OpenWheel(int Wheel);
	void ReleaseActiveMenu();
	const SResolvedBind &ResolveBind(int Index);
	const std::vector<CBind> &ActiveBinds() const;
	const SResolvedBind &ResolveCommand(const char *pCommand);
	void UnbindWheelTrigger(const char *pWheelId);
	void RebuildPracticeBinds();
	bool InNormalPractice() const;
	void RebuildVisibleBinds();
	void ClampListScroll();
	int CurrentSelection() const;
	int CurrentSourceIndex() const;
	void EnsureDefaultWheels();
	qm_bind_menu::EMenu ActiveMenu() const;
	EQmBindWheelLayout ActiveLayout() const;
	const char *DefaultWheelId(qm_bind_menu::EMenu Type) const;
	const char *DefaultWheelName(qm_bind_menu::EMenu Type) const;
	static bool ValidWheelId(const char *pWheelId);
};

#endif
