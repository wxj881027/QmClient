/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "binds.h"

#include "binds_deepfly_mode.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/client/keyboard.h>
#include <engine/config.h>
#include <engine/console.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/linereader.h>
#include <engine/storage.h>

#include <game/client/components/chat.h>
#include <game/client/components/console.h>
#include <game/client/components/qmclient/online_replay_player.h>
#include <game/client/components/qmclient/playback_shortcuts.h>
#include <game/client/gameclient.h>

#include <string>

static constexpr LOG_COLOR BIND_PRINT_COLOR{255, 255, 204};

static bool ShouldAppendGoresPrevWeapon(const CGameClient *pGameClient)
{
	return pGameClient != nullptr && pGameClient->m_QmGores.ShouldAppendGoresPrevWeapon();
}

static bool IsExactDebugGraphToggleCommand(const char *pCommand)
{
	if(!pCommand || pCommand[0] == '\0')
		return false;

	char aNormalized[1024];
	NormalizeBindCommand(pCommand, aNormalized, sizeof(aNormalized));
	return str_comp_nocase(aNormalized, "toggle cl_show_perf 0 1") == 0 ||
	       str_comp_nocase(aNormalized, "toggle dbg_graphs 0 1") == 0;
}

static void ExecuteBindCommand(IConsole *pConsole, const char *pBind, const CGameClient *pGameClient, bool Stroke, int ClientId)
{
	if(pGameClient->ReplaySessionStatus().ViewMode() || pGameClient->Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		// 组合绑定逐条过滤，避免旁观键同时执行聊天、投票或自杀命令。
		const std::string Command(pBind ? pBind : "");
		ForEachReplayBindCommand(Command.c_str(), [&](const char *pCommand) {
			pConsole->ExecuteLineStroked(Stroke, pCommand, ClientId);
		});
		return;
	}
	CBinds::ExecuteCommand(pConsole, pBind, ShouldAppendGoresPrevWeapon(pGameClient), Stroke, ClientId);
}

bool CBinds::CBindsSpecial::OnInput(const IInput::CEvent &Event)
{
	if((Event.m_Flags & (IInput::FLAG_PRESS | IInput::FLAG_RELEASE)) == 0)
		return false;

	// only handle F and composed F binds
	// 菜单中保留 F5，绑定编辑器内只允许性能面板等明确放行的功能键绑定。
	if((Event.m_Key >= KEY_F1 && Event.m_Key <= KEY_F12) || (Event.m_Key >= KEY_F13 && Event.m_Key <= KEY_F24))
	{
		if(Event.m_Key == KEY_F5 && GameClient()->m_Menus.IsActive())
			return false;
		if(GameClient()->m_Menus.BindEditorWorkspaceActive())
		{
			const int ModifierMask = CBinds::GetModifierMask(GameClient()->Input());
			const char *pBound = m_pBinds->Get(Event.m_Key, ModifierMask);
			const bool IsPerfBind = pBound != nullptr && (str_find_nocase(pBound, "cl_show_perf") != nullptr || str_find_nocase(pBound, "qm_perf") != nullptr);
			if(!IsPerfBind)
				return false;
		}
		return m_pBinds->OnInput(Event);
	}

	const int KeyModifierMask = GetModifierMaskOfKey(Event.m_Key);
	const int ModifierMask = GetModifierMask(Input()) & ~KeyModifierMask;
	const char *pBind = m_pBinds->Get(Event.m_Key, ModifierMask);
	if(!pBind[0] && AllowsUnmodifiedFallback(Event.m_Key, ModifierMask))
		pBind = m_pBinds->Get(Event.m_Key, KeyModifier::NONE);
	if(!IsExactDebugGraphToggleCommand(pBind))
		return false;

	// 已按住的键仍按活动槽位处理，避免提前执行该槽位中的普通命令。
	const auto OtherActiveId = m_pBinds->m_ActiveBinds.Find([&](const CActiveBind &Bind) {
		return Bind.m_Key == Event.m_Key &&
		       !IsExactDebugGraphToggleCommand(Bind.m_ShortcutState.Command(m_pBinds->Get(Bind)));
	});
	return OtherActiveId == 0 && m_pBinds->OnInput(Event);
}

CBinds::CBinds()
{
	m_SpecialBinds.m_pBinds = this;
}

CBinds::~CBinds()
{
	UnbindAll();
}

void CBinds::Bind(int KeyId, const char *pStr, bool FreeOnly, int ModifierCombination)
{
	if(!m_Storage.Bind(KeyId, pStr, FreeOnly, ModifierCombination))
		return;
	OnBindChanged(KeyId, ModifierCombination);
}

bool CBinds::Rebind(const CBindSlot &Old, const CBindSlot &Target, const char *pCommand)
{
	return m_Storage.Rebind(Old, Target, pCommand, [this](const CBindSlot &Slot) noexcept {
		OnBindChanged(Slot.m_Key, Slot.m_ModifierMask);
	});
}

bool CBinds::ApplyChanges(const std::vector<CBindStorage::SChange> &vChanges, bool Undo)
{
	if(!m_Storage.ApplyChanges(vChanges, Undo))
		return false;
	for(const auto &Change : vChanges)
		if(Change.m_Before != Change.m_After)
			m_ActiveBinds.BindingChanged(Change.m_Slot);
	g_Config.m_QmDeepflyMode = DetectDeepflyModeFromAllBinds();
	return true;
}

void CBinds::OnBindChanged(int KeyId, int ModifierCombination) noexcept
{
	m_ActiveBinds.BindingChanged({KeyId, ModifierCombination});
	char aBindName[128];
	GetKeyBindName(KeyId, ModifierCombination, aBindName, sizeof(aBindName));
	const char *pStored = m_Storage.Get(KeyId, ModifierCombination);
	if(!pStored[0])
		log_info_color(BIND_PRINT_COLOR, "binds", "unbound %s", aBindName);
	else
		log_info_color(BIND_PRINT_COLOR, "binds", "bound %s = %s", aBindName, pStored);
	g_Config.m_QmDeepflyMode = DetectDeepflyModeFromAllBinds();
}

int CBinds::GetModifierMask(IInput *pInput)
{
	int Mask = 0;
	static const auto s_aModifierKeys = {
		KEY_LSHIFT,
		KEY_RSHIFT,
		KEY_LCTRL,
		KEY_RCTRL,
		KEY_LALT,
		KEY_RALT,
		KEY_LGUI,
		KEY_RGUI,
	};
	for(const auto Key : s_aModifierKeys)
	{
		if(pInput->KeyIsPressed(Key))
		{
			Mask |= GetModifierMaskOfKey(Key);
		}
	}

	return Mask;
}

int CBinds::GetModifierMaskOfKey(int Key)
{
	switch(Key)
	{
	case KEY_LSHIFT:
	case KEY_RSHIFT:
		return 1 << KeyModifier::SHIFT;
	case KEY_LCTRL:
	case KEY_RCTRL:
		return 1 << KeyModifier::CTRL;
	case KEY_LALT:
	case KEY_RALT:
		return 1 << KeyModifier::ALT;
	case KEY_LGUI:
	case KEY_RGUI:
		return 1 << KeyModifier::GUI;
	default:
		return KeyModifier::NONE;
	}
}

bool CBinds::OnInput(const IInput::CEvent &Event)
{
	if((Event.m_Flags & (IInput::FLAG_PRESS | IInput::FLAG_RELEASE)) == 0)
		return false;

	// 聊天框里开始的长按可能在回到游戏后继续产生系统重复事件，不能凭它新建操作。
	if((Event.m_Flags & (IInput::FLAG_RELEASE | IInput::FLAG_REPEAT)) == IInput::FLAG_REPEAT && !m_ActiveBinds.CanRepeat(Event.m_Key))
		return false;

	// 回放控制优先于绑定，按键松开仍交由活动绑定清理。
	const bool PlaybackDirectionClaim = QmPlaybackDirectionKey(Event.m_Key) && GameClient()->m_Menus.PlaybackDirectionShortcutsActive();
	const bool ViewMode = GameClient()->ReplaySessionStatus().ViewMode();
	const bool DemoPlayback = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool PlaybackClaimsKey = ViewMode ? (GameClient()->m_Menus.PlaybackShortcutsActive() || PlaybackDirectionClaim) :
						  (DemoPlayback && PlaybackDirectionClaim);
	const bool PlaybackKey = ViewMode ? QmOnlineReplayShortcutKey(Event.m_Key) : QmPlaybackShortcutKey(Event.m_Key);
	if((Event.m_Flags & IInput::FLAG_PRESS) != 0 && PlaybackKey && PlaybackClaimsKey &&
		!(ViewMode && GameClient()->m_Menus.ClaimOnlineReplaySpectatorBind(Event.m_Key)))
		return false;

	const int KeyModifierMask = GetModifierMaskOfKey(Event.m_Key);
	const int ModifierMask = GetModifierMask(Input()) & ~KeyModifierMask;

	// Ctrl/GUI+Shift+G 由 CClient::Run 在主循环里全局处理（菜单、编辑器、游戏内一致）。
	// 只拦截按下。先按住 G 再加修饰键时，原按键仍须正常松开。
	if(IsFixedPerfGraphShortcut(Event.m_Key, ModifierMask) && (Event.m_Flags & IInput::FLAG_PRESS))
		return true;

	bool Handled = false;

	if(Event.m_Flags & IInput::FLAG_PRESS)
	{
		if(KeyModifierMask != KeyModifier::NONE)
		{
			while(true)
			{
				const auto Id = m_ActiveBinds.Find([&](const CActiveBind &Bind) {
					return Bind.CanRepeat() && !Bind.m_ShortcutState.Restricted() && ShouldRestrictUnmodifiedShiftBindOnModifierPress(Bind, KeyModifierMask);
				});
				if(Id == 0)
					break;

				m_ActiveBinds.Update(Id, [&](CActiveBind &Bind) {
					return Bind.m_ShortcutState.Restrict(Get(Bind), [&](const char *pCommand) {
						ExecuteBindCommand(Console(), pCommand, GameClient(), false, IConsole::CLIENT_ID_UNSPECIFIED);
					});
				});
			}
		}

		auto ActiveId = m_ActiveBinds.Find([&](const CActiveBind &Bind) {
			return Event.m_Key == Bind.m_Key;
		});
		// 上次按键的松开可能在窗口交接中丢失。新的真实按下先结束旧记录。
		if(ActiveId && !(Event.m_Flags & IInput::FLAG_REPEAT) && !m_ActiveBinds.CanRepeat(Event.m_Key))
		{
			m_ActiveBinds.Update(ActiveId, [&](CActiveBind &Bind) {
				if(Bind.ResumeMenuHold(g_Config.m_ClDummy))
					return true;
				ActiveId = 0;
				ReleaseGameplay(Bind);
				return false;
			});
		}
		if(ActiveId == 0)
		{
			const auto &&OnKeyPress = [&](int Mask) {
				m_ActiveBinds.Press(Event.m_Key, Mask, [&]() {
					const char *pBind = m_Storage.m_aapKeyBindings[Mask][Event.m_Key];
					ExecuteBindCommand(Console(), pBind, GameClient(), true, IConsole::CLIENT_ID_UNSPECIFIED);
				});
			};

			if(m_Storage.m_aapKeyBindings[ModifierMask][Event.m_Key])
			{
				OnKeyPress(ModifierMask);
				Handled = true;
			}
			else if(m_Storage.m_aapKeyBindings[KeyModifier::NONE][Event.m_Key] &&
				AllowsUnmodifiedFallback(Event.m_Key, ModifierMask))
			{
				OnKeyPress(KeyModifier::NONE);
				Handled = true;
			}
		}
		else
		{
			// Repeat active bind while key is held down
			// Have to check for nullptr again because the previous execute can unbind itself
			m_ActiveBinds.Update(ActiveId, [&](CActiveBind &Bind) {
				if(Bind.CanRepeat() && m_Storage.m_aapKeyBindings[Bind.m_ModifierMask][Bind.m_Key])
					ExecuteBindCommand(Console(), Bind.m_ShortcutState.Command(Get(Bind)), GameClient(), true, IConsole::CLIENT_ID_UNSPECIFIED);
				return true;
			});
			Handled = true;
		}
	}

	if(Event.m_Flags & IInput::FLAG_RELEASE)
	{
		IEngineGraphics *pEngineGraphics = Kernel()->RequestInterface<IEngineGraphics>();
		const bool WindowActive = pEngineGraphics == nullptr || pEngineGraphics->WindowActive() != 0;
		const auto &&OnKeyRelease = [&](CActiveBind &Bind) {
			// 菜单内点击也会转发松键，只有游戏收到下一次按下后才允许它结束卡键。
			if(Bind.MenuHeld() && WindowActive)
				return true;
			if(!Bind.CanRepeat())
			{
				ReleaseGameplay(Bind);
				return false;
			}
			if(!WindowActive && Bind.m_ShortcutState.ReleaseWhileUnfocused(Get(Bind), [&](const char *pCommand) {
				   ExecuteBindCommand(Console(), pCommand, GameClient(), false, IConsole::CLIENT_ID_UNSPECIFIED);
			   }))
				return true;
			if(!WindowActive)
				return false;
			// 浮层接管时只结清这次按下的游戏动作，不能执行新绑定或连带触发界面命令。
			// 菜单收起期间输入已经交回游戏，后续的新绑定仍走正常释放。
			const bool TextInput = GameClient()->m_Chat.IsActive() ||
					       (GameClient()->m_GameConsole.IsActive() && !GameClient()->m_GameConsole.IsClosing());
			if(TextInput || (GameClient()->m_Menus.IsActive() && !GameClient()->m_Menus.IsClosing()))
			{
				if(Bind.m_ShortcutState.Restricted())
					return false;
				// 只有沿用 DDRace 菜单输入的对局会保留按住的动作，普通对局仍由控制器重置。
				if(!TextInput && Client()->State() == IClient::STATE_ONLINE && GameClient()->m_GameInfo.m_BugDDRaceInput && !ViewMode)
				{
					auto Releases = Bind.TakeMenuReleases(Event.m_Key, g_Config.m_ClDummy);
					Releases.ReleaseToConsole(g_Config.m_ClDummy, Console());
					return Bind.MenuHeld();
				}
				ReleaseGameplay(Bind);
				return false;
			}
			if(const char *pBind = Bind.m_ShortcutState.Command(m_Storage.m_aapKeyBindings[Bind.m_ModifierMask][Bind.m_Key]))
				ExecuteBindCommand(Console(), pBind, GameClient(), false, IConsole::CLIENT_ID_UNSPECIFIED);
			else
				ReleaseGameplay(Bind);
			return false;
		};

		// Release active bind that uses this primary key
		const auto ActiveId = m_ActiveBinds.Find([&](const CActiveBind &Bind) {
			return Event.m_Key == Bind.m_Key;
		});
		if(ActiveId != 0)
		{
			m_ActiveBinds.Update(ActiveId, OnKeyRelease);
			Handled = true;
		}

		// Release all active binds that use this modifier key
		if(KeyModifierMask != KeyModifier::NONE)
		{
			while(true)
			{
				const auto Id = m_ActiveBinds.Find([&](const CActiveBind &Bind) {
					return !Bind.MenuHeld() && !Bind.m_ShortcutState.WaitingForFocusReturn() && (Bind.m_ModifierMask & KeyModifierMask) != 0;
				});
				if(Id == 0)
					break;
				m_ActiveBinds.Update(Id, OnKeyRelease);
				Handled = true;
			}
		}
	}

	return Handled;
}

void CBinds::ReleaseGameplay(CActiveBind &Bind)
{
	Bind.m_Gameplay.ReleaseToConsole(g_Config.m_ClDummy, Console());
}

void CBinds::OnReset()
{
	m_ActiveBinds.EndSession([&](CGameplayBindRelease &Held) { Held.ReleaseToConsole(-1, Console()); });
}

void CBinds::OnFocusLost()
{
	m_ActiveBinds.FocusLost([&](const CActiveBind &Bind) { return Get(Bind); },
		[&](CActiveBind &Bind) { ReleaseGameplay(Bind); });
}

void CBinds::OnRender()
{
	IEngineGraphics *pEngineGraphics = Kernel()->RequestInterface<IEngineGraphics>();
	const bool WindowActive = pEngineGraphics == nullptr || pEngineGraphics->WindowActive() != 0;
	while(true)
	{
		const auto Id = m_ActiveBinds.Find([&](const CActiveBind &Bind) { return Bind.m_ShortcutState.ReleaseOnFocusReturn(WindowActive); });
		if(Id == 0)
			break;
		// 切回游戏先结束被冻结的显示状态，新的按键事件可重新打开；不恢复任何玩家输入。
		m_ActiveBinds.Update(Id, [&](CActiveBind &Bind) {
			const std::string Command = Bind.m_ShortcutState.Command(Get(Bind));
			m_ActiveBinds.Erase(Id);
			ExecuteBindCommand(Console(), Command.c_str(), GameClient(), false, IConsole::CLIENT_ID_UNSPECIFIED);
			return false;
		});
	}
}

void CBinds::RefreshActiveBinds()
{
	m_ActiveBinds.Visit([&](const CActiveBind &Bind) {
		if(!Bind.CanRepeat() || Bind.m_ShortcutState.WaitingForFocusReturn())
			return;
		const char *pBind = Bind.m_ShortcutState.Command(Get(Bind));
		if(GameClient()->ReplaySessionStatus().ViewMode() || Client()->State() == IClient::STATE_DEMOPLAYBACK)
		{
			ForEachReplayBindCommand(pBind, [&](const char *pCommand) {
				if(pCommand[0] == '+')
					RefreshCommand(Console(), pCommand, IConsole::CLIENT_ID_UNSPECIFIED);
			});
			return;
		}
		RefreshCommand(Console(), pBind, IConsole::CLIENT_ID_UNSPECIFIED);
	});
}

void CBinds::UnbindAll()
{
	m_Storage.UnbindAll();
	m_ActiveBinds.BindingChanged();
	g_Config.m_QmDeepflyMode = DetectDeepflyModeFromAllBinds();
}

static bool ResolveDeepflyExecFile(void *pUserData, const char *pFilename, std::string &OutContent)
{
	IStorage *pStorage = static_cast<IStorage *>(pUserData);
	if(pStorage == nullptr || pFilename == nullptr || pFilename[0] == '\0')
		return false;

	// 与控制台 exec 一致：先按 TYPE_ALL 搜索，找不到再读程序目录旁的文件。
	char aExecutableFile[IO_MAX_PATH_LENGTH];
	const char *pPath = pFilename;
	int StorageType = IStorage::TYPE_ALL;
	if(!pStorage->FileExists(pFilename, IStorage::TYPE_ALL) && pStorage->GetExecutablePath(pFilename, aExecutableFile, sizeof(aExecutableFile)))
	{
		pPath = aExecutableFile;
		StorageType = IStorage::TYPE_ABSOLUTE;
	}

	CLineReader Reader;
	constexpr unsigned MAX_EXEC_SCRIPT_BYTES = 64 * 1024;
	if(!Reader.OpenFileWithBudget(pStorage->OpenFile(pPath, IOFLAG_READ, StorageType), MAX_EXEC_SCRIPT_BYTES, true))
		return false;

	OutContent.clear();
	while(const char *pLine = Reader.Get())
	{
		OutContent.append(pLine);
		OutContent.push_back('\n');
	}
	return true;
}

int CBinds::DetectDeepflyModeFromAllBinds() const
{
	std::vector<SDeepflyBinding> vBindings;
	vBindings.reserve(64);
	for(int Modifier = KeyModifier::NONE; Modifier < KeyModifier::COMBINATION_COUNT; Modifier++)
	{
		for(int KeyId = KEY_FIRST; KeyId < KEY_LAST; KeyId++)
		{
			const char *pBind = Get(KeyId, Modifier);
			if(!pBind[0])
				continue;
			vBindings.push_back({KeyId, pBind});
		}
	}

	IStorage *pStorage = InterfacesInitialized() ? GameClient()->Storage() : nullptr;
	return DetectDeepflyModeFromBindings(vBindings.data(), vBindings.size(), ResolveDeepflyExecFile, pStorage);
}

const char *CBinds::Get(int KeyId, int ModifierCombination) const
{
	return m_Storage.Get(KeyId, ModifierCombination);
}

const char *CBinds::Get(const CBindSlot &BindSlot) const
{
	return Get(BindSlot.m_Key, BindSlot.m_ModifierMask);
}

void CBinds::GetKey(const char *pBindStr, char *pBuf, size_t BufSize) const
{
	pBuf[0] = '\0';
	bool FoundCompound = false;
	for(int Modifier = KeyModifier::NONE; Modifier < KeyModifier::COMBINATION_COUNT; Modifier++)
	{
		for(int KeyId = KEY_FIRST; KeyId < KEY_LAST; KeyId++)
		{
			const char *pBind = Get(KeyId, Modifier);
			if(!pBind[0])
				continue;

			if(str_comp(pBind, pBindStr) == 0)
			{
				GetKeyBindName(KeyId, Modifier, pBuf, BufSize);
				return;
			}
			// 组合绑定（如 mouse3 的 "toggle_scoreboard_cursor; +spectate"）也执行该命令，
			// 只有找不到单独绑定的按键时才回退显示组合里的首个按键。
			if(!FoundCompound && BindContainsCommand(pBind, pBindStr))
			{
				FoundCompound = true;
				GetKeyBindName(KeyId, Modifier, pBuf, BufSize);
			}
		}
	}
}

void CBinds::SetDefaults()
{
	UnbindAll();

	Bind(KEY_F1, "toggle_local_console");
	Bind(KEY_F2, "toggle_remote_console");
	Bind(KEY_TAB, "+scoreboard");
	Bind(KEY_EQUALS, "+statboard");
	Bind(KEY_F10, "screenshot");

	Bind(KEY_A, "+left");
	Bind(KEY_D, "+right");

	Bind(KEY_SPACE, "+jump");
	Bind(KEY_MOUSE_1, "+fire");
	Bind(KEY_MOUSE_2, "+hook");
	Bind(KEY_LSHIFT, "+emote");
	Bind(KEY_Q, "+bindwheel");
	Bind(KEY_RETURN, "+show_chat; chat all");
	Bind(KEY_RIGHT, "spectate_next");
	Bind(KEY_LEFT, "spectate_previous");
	Bind(KEY_RSHIFT, "+spectate");

	Bind(KEY_1, "+weapon1");
	Bind(KEY_2, "+weapon2");
	Bind(KEY_3, "+weapon3");
	Bind(KEY_4, "+weapon4");
	Bind(KEY_5, "+weapon5");

	Bind(KEY_MOUSE_WHEEL_UP, "+prevweapon");
	Bind(KEY_MOUSE_WHEEL_DOWN, "+nextweapon");

	Bind(KEY_T, "+show_chat; chat all");
	Bind(KEY_Y, "+show_chat; chat team");
	Bind(KEY_U, "+show_chat");
	Bind(KEY_I, "+show_chat; chat all /c ");

	Bind(KEY_F3, "vote yes");
	Bind(KEY_F4, "vote no");
	Bind(KEY_K, "kill");
	Bind(KEY_Q, "say /spec");
	Bind(KEY_P, "say /pause");

	g_Config.m_ClDDRaceBindsSet = 0;
	SetDDRaceBinds(false);
}

void CBinds::ConchainToggle(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	auto *pSelf = static_cast<CBinds *>(pUserData);
	// 仅记录实际进入回调的临时分身开关。普通 toggle、手动留钩和切号不属于按住操作。
	if(auto *pPress = pSelf->Pressing())
		pPress->Toggle(*pResult);
	pfnCallback(pResult, pCallbackUserData);
}

void CBinds::OnConsoleInit()
{
	Console()->Chain("+toggle", ConchainToggle, this);
	Console()->Chain("+toggle_restore", ConchainToggle, this);
	ConfigManager()->RegisterCallback(ConfigSaveCallback, this);

	Console()->Register("bind", "s[key] ?r[command]", CFGFLAG_CLIENT, ConBind, this, "Bind key to execute a command or view keybindings");
	Console()->Register("binds", "?s[key]", CFGFLAG_CLIENT, ConBinds, this, "Print command executed by this keybinding or all binds");
	Console()->Register("unbind", "s[key]", CFGFLAG_CLIENT, ConUnbind, this, "Unbind key");
	Console()->Register("unbindall", "", CFGFLAG_CLIENT, ConUnbindAll, this, "Unbind all keys");

	SetDefaults();
}

void CBinds::ConBind(IConsole::IResult *pResult, void *pUserData)
{
	CBinds *pBinds = (CBinds *)pUserData;
	const char *pBindStr = pResult->GetString(0);
	const CBindSlot BindSlot = pBinds->GetBindSlot(pBindStr);

	if(!BindSlot.m_Key)
	{
		log_info_color(BIND_PRINT_COLOR, "binds", "key %s not found", pBindStr);
		return;
	}

	if(pResult->NumArguments() == 1)
	{
		ConBinds(pResult, pUserData);
		return;
	}

	const char *pCommand = pResult->GetString(1);
	pBinds->Bind(BindSlot.m_Key, pCommand, false, BindSlot.m_ModifierMask);
}

void CBinds::ConBinds(IConsole::IResult *pResult, void *pUserData)
{
	CBinds *pBinds = (CBinds *)pUserData;
	const auto PrintBinding = [pBinds](const CBindSlot &Slot) {
		const auto Line = pBinds->GetKeyBindCommand(Slot, std::string::npos);
		if(Line)
			log_info_color(BIND_PRINT_COLOR, "binds", "%s", Line->c_str());
		else
			log_error("binds", "could not format binding");
	};
	if(pResult->NumArguments() == 1)
	{
		const char *pKeyName = pResult->GetString(0);
		const CBindSlot BindSlot = pBinds->GetBindSlot(pKeyName);
		if(!BindSlot.m_Key)
		{
			log_info_color(BIND_PRINT_COLOR, "binds", "key '%s' not found", pKeyName);
		}
		else
		{
			if(!pBinds->m_Storage.m_aapKeyBindings[BindSlot.m_ModifierMask][BindSlot.m_Key])
			{
				log_info_color(BIND_PRINT_COLOR, "binds", "%s is not bound", pKeyName);
			}
			else
			{
				PrintBinding(BindSlot);
			}
		}
	}
	else
	{
		for(int Modifier = KeyModifier::NONE; Modifier < KeyModifier::COMBINATION_COUNT; Modifier++)
		{
			for(int Key = KEY_FIRST; Key < KEY_LAST; Key++)
			{
				if(!pBinds->m_Storage.m_aapKeyBindings[Modifier][Key])
					continue;
				PrintBinding(CBindSlot(Key, Modifier));
			}
		}
	}
}

void CBinds::ConUnbind(IConsole::IResult *pResult, void *pUserData)
{
	CBinds *pBinds = (CBinds *)pUserData;
	const char *pKeyName = pResult->GetString(0);
	const CBindSlot BindSlot = pBinds->GetBindSlot(pKeyName);

	if(!BindSlot.m_Key)
	{
		log_info_color(BIND_PRINT_COLOR, "binds", "key %s not found", pKeyName);
		return;
	}

	pBinds->Bind(BindSlot.m_Key, "", false, BindSlot.m_ModifierMask);
}

void CBinds::ConUnbindAll(IConsole::IResult *pResult, void *pUserData)
{
	CBinds *pBinds = (CBinds *)pUserData;
	pBinds->UnbindAll();
}

CBindSlot CBinds::GetBindSlot(const char *pBindString) const
{
	int ModifierMask = KeyModifier::NONE;
	char aMod[32];
	aMod[0] = '\0';
	const char *pKey = str_next_token(pBindString, "+", aMod, sizeof(aMod));
	while(aMod[0] && *(pKey))
	{
		if(!str_comp_nocase(aMod, "shift"))
			ModifierMask |= (1 << KeyModifier::SHIFT);
		else if(!str_comp_nocase(aMod, "ctrl"))
			ModifierMask |= (1 << KeyModifier::CTRL);
		else if(!str_comp_nocase(aMod, "alt"))
			ModifierMask |= (1 << KeyModifier::ALT);
		else if(!str_comp_nocase(aMod, "gui"))
			ModifierMask |= (1 << KeyModifier::GUI);
		else
			return EMPTY_BIND_SLOT;

		if(str_find(pKey + 1, "+"))
		{
			pKey = str_next_token(pKey + 1, "+", aMod, sizeof(aMod));
			// 分词可能跳过段首的 '+'，下一段修饰键仍须以 '+' 结束。
			if(pKey == nullptr || *pKey != '+')
				return EMPTY_BIND_SLOT;
		}
		else
			break;
	}
	int Key = Input()->FindKeyByName(ModifierMask == KeyModifier::NONE ? aMod : pKey + 1);
	if(Key == KEY_ESCAPE)
	{
		// Binding to Escape key is not supported
		Key = KEY_UNKNOWN;
	}
	return {Key, ModifierMask};
}

const char *CBinds::GetModifierName(int Modifier)
{
	switch(Modifier)
	{
	case KeyModifier::SHIFT:
		return "shift";
	case KeyModifier::CTRL:
		return "ctrl";
	case KeyModifier::ALT:
		return "alt";
	case KeyModifier::GUI:
		return "gui";
	default:
		dbg_assert_failed("Modifier invalid: %d", Modifier);
	}
}

void CBinds::GetKeyBindName(int Key, int ModifierMask, char *pBuf, size_t BufSize) const
{
	pBuf[0] = '\0';
	for(int Modifier = KeyModifier::CTRL; Modifier < KeyModifier::COUNT; Modifier++)
	{
		if(ModifierMask & (1 << Modifier))
		{
			str_append(pBuf, GetModifierName(Modifier), BufSize);
			str_append(pBuf, "+", BufSize);
		}
	}
	str_append(pBuf, KeyName(Key), BufSize);
}

std::optional<std::string> CBinds::GetKeyBindCommand(const CBindSlot &Slot, size_t MaxBytes) const
{
	char aBindName[128];
	GetKeyBindName(Slot.m_Key, Slot.m_ModifierMask, aBindName, sizeof(aBindName));
	return FormatBindLine(aBindName, Get(Slot), MaxBytes);
}

void CBinds::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	CBinds *pSelf = (CBinds *)pUserData;

	pConfigManager->WriteLine("unbindall");
	for(int Modifier = KeyModifier::NONE; Modifier < KeyModifier::COMBINATION_COUNT; Modifier++)
	{
		for(int Key = KEY_FIRST; Key < KEY_LAST; Key++)
		{
			if(!pSelf->m_Storage.m_aapKeyBindings[Modifier][Key])
				continue;
			const CBindSlot Slot(Key, Modifier);
			const auto Line = pSelf->GetKeyBindCommand(Slot);
			// 配置读取器按物理行切分，带换行的绑定无法原样读回。
			if(!Line || Line->find_first_of("\r\n") != std::string::npos)
			{
				pConfigManager->MarkSaveFailed();
				char aBindName[128];
				pSelf->GetKeyBindName(Key, Modifier, aBindName, sizeof(aBindName));
				log_error("binds", "could not serialize binding %s", aBindName);
				return;
			}
			pConfigManager->WriteLine(Line->c_str());
		}
	}
}

// DDRace

void CBinds::SetDDRaceBinds(bool FreeOnly)
{
	if(g_Config.m_ClDDRaceBindsSet < 1)
	{
		Bind(KEY_KP_PLUS, "zoom+", FreeOnly);
		Bind(KEY_KP_MINUS, "zoom-", FreeOnly);
		Bind(KEY_KP_MULTIPLY, "zoom", FreeOnly);
		Bind(KEY_PAUSE, "say /pause", FreeOnly);
		Bind(KEY_UP, "+jump", FreeOnly);
		Bind(KEY_LEFT, "+left", FreeOnly);
		Bind(KEY_RIGHT, "+right", FreeOnly);
		Bind(KEY_LEFTBRACKET, "+prevweapon", FreeOnly);
		Bind(KEY_RIGHTBRACKET, "+nextweapon", FreeOnly);
		Bind(KEY_C, "say /rank", FreeOnly);
		Bind(KEY_V, "say /info", FreeOnly);
		Bind(KEY_B, "say /top5", FreeOnly);
		Bind(KEY_S, "+showhookcoll", FreeOnly);
		Bind(KEY_X, "toggle cl_dummy 0 1", FreeOnly);
		Bind(KEY_H, "toggle cl_dummy_hammer 0 1", FreeOnly);
		Bind(KEY_SLASH, "+show_chat; chat all /", FreeOnly);
		Bind(KEY_KP_0, "say /emote normal 999999", FreeOnly);
		Bind(KEY_KP_1, "say /emote happy 999999", FreeOnly);
		Bind(KEY_KP_2, "say /emote angry 999999", FreeOnly);
		Bind(KEY_KP_3, "say /emote pain 999999", FreeOnly);
		Bind(KEY_KP_4, "say /emote surprise 999999", FreeOnly);
		Bind(KEY_KP_5, "say /emote blink 999999", FreeOnly);
		Bind(KEY_MINUS, "spectate_previous", FreeOnly);
		Bind(KEY_EQUALS, "spectate_next", FreeOnly);
	}

	// 旧配置的等级可能已到 2/3 却没有这两个默认绑定（例如来自其它客户端或旧分支），
	// 升级到新等级时补一次；FreeOnly 保证不覆盖用户已有的按键。
	if(g_Config.m_ClDDRaceBindsSet < 4)
	{
		const bool DontModifySpectate = FreeOnly && str_comp(Get(KEY_MOUSE_3, KeyModifier::NONE), "+spectate") != 0;
		Bind(KEY_MOUSE_3, "toggle_scoreboard_cursor; +spectate", DontModifySpectate);
		Bind(KEY_LALT, "toggle_scoreboard_cursor", FreeOnly);
	}

	if(g_Config.m_ClDDRaceBindsSet < 3)
	{
		Bind(KEY_W, "+jump", FreeOnly);
	}

	g_Config.m_ClDDRaceBindsSet = 4;
}
