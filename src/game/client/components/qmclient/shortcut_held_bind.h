#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SHORTCUT_HELD_BIND_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SHORTCUT_HELD_BIND_H

#include <base/str.h>

#include <engine/console.h>

#include <game/client/components/binds_deepfly_mode.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>

// 只登记按下回调真正执行过的动作。浮层接走键盘、玩家重绑按键后仍能单独松键，
// 不需要重放原绑定中的切号、断开、聊天等命令，也不保存指向绑定字符串的指针。
class CGameplayBindRelease
{
public:
	enum class EButton : uint8_t
	{
		LEFT,
		RIGHT,
		JUMP,
		HOOK,
		FIRE,
		NEXT,
		PREV,
	};

private:
	static constexpr const char *ms_apButtons[] = {"+left", "+right", "+jump", "+hook", "+fire", "+nextweapon", "+prevweapon"};
	static constexpr const char *ms_apDummy[] = {"cl_dummy_control", "cl_dummy_jump", "cl_dummy_fire", "cl_dummy_hook", "cl_dummy_hammer"};
	enum class EToggle : uint8_t
	{
		NONE,
		OFF,
		ON,
		RESTORE,
	};

	int m_Slot = -1;
	unsigned m_Buttons = 0;
	std::array<EToggle, std::size(ms_apDummy)> m_aDummy{};

public:
	void Button(int Slot, EButton Action, bool Pressed)
	{
		// 一个组合键内也可以切换主控，之前槽位的按键由切号策略接管。
		if(m_Slot != Slot)
		{
			m_Slot = Slot;
			m_Buttons = 0;
		}
		const unsigned Mask = 1u << static_cast<unsigned>(Action);
		if(Pressed)
			m_Buttons |= Mask;
		else
			m_Buttons &= ~Mask;
	}

	void Toggle(const char *pName, bool Pressed, bool Restore, int ReleasedValue)
	{
		for(size_t i = 0; i < m_aDummy.size(); ++i)
			if(str_comp(pName, ms_apDummy[i]) == 0)
			{
				if(!Pressed)
					m_aDummy[i] = EToggle::NONE;
				else if(Restore)
					m_aDummy[i] = EToggle::RESTORE;
				else
					m_aDummy[i] = ReleasedValue > 0 ? EToggle::ON : EToggle::OFF;
				return;
			}
	}

	void Toggle(const IConsole::IResult &Result)
	{
		// 两个命令均带着第一位按下/松开参数。restore 的松开值由配置管理器保管。
		const bool Restore = Result.NumArguments() == 3;
		if(Restore || Result.NumArguments() == 4)
			Toggle(Result.GetString(1), Result.GetInteger(0) != 0, Restore, Restore ? 0 : Result.GetInteger(3));
	}

	bool Pending() const
	{
		return m_Buttons || std::any_of(m_aDummy.begin(), m_aDummy.end(), [](EToggle State) { return State != EToggle::NONE; });
	}

	bool HoldsButtons(int Slot) const { return m_Slot == Slot && m_Buttons != 0; }

	// 切枪计数和临时配置必须在菜单收到松键时结清，不能跟随卡锤、卡钩一起保留。
	CGameplayBindRelease TakeHeldButtons(int Slot)
	{
		CGameplayBindRelease Held;
		if(HoldsButtons(Slot))
		{
			Held.m_Slot = Slot;
			for(const auto Action : {EButton::LEFT, EButton::RIGHT, EButton::JUMP, EButton::HOOK, EButton::FIRE})
				Held.m_Buttons |= m_Buttons & (1u << static_cast<unsigned>(Action));
			m_Buttons &= ~Held.m_Buttons;
		}
		return Held;
	}

	void ReleaseToConsole(int Slot, IConsole *pConsole)
	{
		Release(Slot, [&](const char *pCommand) {
			// 直接发出单个松键，不追加 Gores 切枪，也不解析组合命令。
			pConsole->ExecuteLineStroked(false, pCommand, IConsole::CLIENT_ID_UNSPECIFIED, false);
		});
	}

	template<typename F>
	void Release(int Slot, F &&Send)
	{
		// 先退出持有状态，再进入控制台。回调重置组件或触发新的按键时不能二次释放。
		const auto Held = std::exchange(*this, CGameplayBindRelease{});
		if(Held.m_Slot == Slot)
			for(size_t i = 0; i < std::size(ms_apButtons); ++i)
				if(Held.m_Buttons & (1u << i))
					Send(ms_apButtons[i]);
		for(size_t i = 0; i < Held.m_aDummy.size(); ++i)
		{
			const auto State = Held.m_aDummy[i];
			if(State == EToggle::NONE)
				continue;
			char aCommand[64];
			if(State == EToggle::RESTORE)
				str_format(aCommand, sizeof(aCommand), "+toggle_restore %s 0", ms_apDummy[i]);
			else
				str_format(aCommand, sizeof(aCommand), "+toggle %s 0 %d", ms_apDummy[i], State == EToggle::ON ? 1 : 0);
			Send(aCommand);
		}
	}
};

// 修饰键介入后只保留已按住的展示面板，其他命令释放一次；重复按键不能重新打开轮盘。
class CQmShortcutHeldBind
{
	bool m_Restricted = false;
	bool m_ReleaseOnFocusReturn = false;
	std::string m_HeldPanelCommands;

public:
	// 失焦时 SDL 的释放事件结束真实输入，但展示面板延迟到焦点返回再收起，供系统截图捕获。
	// 只保留 Restrict 筛出的面板命令，移动、开火、轮盘仍立即释放。
	template<typename F>
	bool ReleaseWhileUnfocused(const char *pOriginal, F &&Release)
	{
		m_ReleaseOnFocusReturn = Restrict(pOriginal, Release);
		return m_ReleaseOnFocusReturn;
	}
	bool ReleaseOnFocusReturn(bool WindowActive) const { return WindowActive && m_ReleaseOnFocusReturn; }
	bool WaitingForFocusReturn() const { return m_ReleaseOnFocusReturn; }

	bool Restricted() const { return m_Restricted; }
	const char *Command(const char *pOriginal) const { return m_Restricted ? m_HeldPanelCommands.c_str() : pOriginal; }

	template<typename F>
	bool Restrict(const char *pOriginal, F &&Release)
	{
		if(m_Restricted)
			return !m_HeldPanelCommands.empty();
		// 回调可能改写或删除绑定，先保留待解析的命令。
		const std::string Original = pOriginal != nullptr ? pOriginal : "";
		const auto IsHeldPanel = [](const char *pCommand) {
			return str_comp_nocase(pCommand, "+scoreboard") == 0 ||
			       str_comp_nocase(pCommand, "+spectate") == 0 ||
			       str_comp_nocase(pCommand, "+statboard") == 0;
		};
		std::string HeldPanelCommands;
		ForEachTopLevelBindCommand(Original.c_str(), [&](const char *pCommand) {
			if(IsHeldPanel(pCommand))
			{
				if(!HeldPanelCommands.empty())
					HeldPanelCommands += ';';
				HeldPanelCommands += pCommand;
			}
		});
		m_HeldPanelCommands.swap(HeldPanelCommands);
		m_Restricted = true;
		ForEachTopLevelBindCommand(Original.c_str(), [&](const char *pCommand) {
			if(pCommand[0] == '+' && !IsHeldPanel(pCommand))
				Release(pCommand);
		});
		return !m_HeldPanelCommands.empty();
	}
};

#endif
