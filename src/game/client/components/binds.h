/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_BINDS_H
#define GAME_CLIENT_COMPONENTS_BINDS_H

#include <engine/console.h>
#include <engine/keys.h>
#include <engine/shared/qm_legacy_config.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/shortcut_held_bind.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

class IConfigManager;

namespace KeyModifier
{
	inline constexpr int32_t NONE = 0;
	inline constexpr int32_t CTRL = 1;
	inline constexpr int32_t ALT = 2;
	inline constexpr int32_t SHIFT = 3;
	inline constexpr int32_t GUI = 4;
	inline constexpr int32_t COUNT = 5;
	inline constexpr int32_t COMBINATION_COUNT = 1 << COUNT;
};

class CBindSlot
{
public:
	int m_Key;
	int m_ModifierMask;

	constexpr CBindSlot(int Key, int ModifierMask) :
		m_Key(Key),
		m_ModifierMask(ModifierMask)
	{
	}

	constexpr bool operator==(const CBindSlot &Other) const { return m_Key == Other.m_Key && m_ModifierMask == Other.m_ModifierMask; }
	constexpr bool operator!=(const CBindSlot &Other) const { return !(*this == Other); }
};

inline constexpr CBindSlot EMPTY_BIND_SLOT = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);

// 绑定存储与版本独立于客户端接口，编辑器刷新和行为测试共用生产状态。
class CBindStorage
{
	friend class CBinds;
	char *m_aapKeyBindings[KeyModifier::COMBINATION_COUNT][KEY_LAST]{};
	uint64_t m_Revision = 0;
	struct CFreeCommand
	{
		void operator()(char *pCommand) const noexcept { std::free(pCommand); }
	};
	using CCommand = std::unique_ptr<char, CFreeCommand>;

	static bool PrepareCommand(const char *pCommand, CCommand &Out, void *(*pAllocate)(size_t))
	{
		CCommand Candidate;
		if(pCommand[0])
		{
			try
			{
				const std::string Migrated = QmLegacyConfig::MigrateBindCommand(pCommand);
				if(Migrated.size() >= static_cast<size_t>(std::numeric_limits<int>::max()))
					return false;
				const int Size = static_cast<int>(Migrated.size()) + 1;
				Candidate.reset(static_cast<char *>(pAllocate(static_cast<size_t>(Size))));
				if(Candidate == nullptr)
					return false;
				str_copy(Candidate.get(), Migrated.c_str(), Size);
			}
			catch(const std::bad_alloc &)
			{
				return false;
			}
			catch(const std::length_error &)
			{
				return false;
			}
		}
		Out.swap(Candidate);
		return true;
	}

	void Commit(int Key, int Modifiers, CCommand Command) noexcept
	{
		free(m_aapKeyBindings[Modifiers][Key]);
		m_aapKeyBindings[Modifiers][Key] = Command.release();
		++m_Revision;
	}

public:
	CBindStorage() = default;
	CBindStorage(const CBindStorage &) = delete;
	CBindStorage &operator=(const CBindStorage &) = delete;
	~CBindStorage() { UnbindAll(); }
	uint64_t Revision() const { return m_Revision; }
	const char *Get(int Key, int Modifiers) const
	{
		dbg_assert(Key >= KEY_FIRST && Key < KEY_LAST, "Key invalid");
		dbg_assert(Modifiers >= KeyModifier::NONE && Modifiers < KeyModifier::COMBINATION_COUNT, "Modifiers invalid");
		return m_aapKeyBindings[Modifiers][Key] ? m_aapKeyBindings[Modifiers][Key] : "";
	}
	// 分配器返回的非空缓冲必须能够由 free 释放。
	bool Bind(int Key, const char *pCommand, bool FreeOnly = false, int Modifiers = KeyModifier::NONE, void *(*pAllocate)(size_t) = std::malloc)
	{
		if(FreeOnly && Get(Key, Modifiers)[0])
			return false;
		Get(Key, Modifiers);
		CCommand Command;
		if(!PrepareCommand(pCommand, Command, pAllocate))
			return false;
		Commit(Key, Modifiers, std::move(Command));
		return true;
	}

	// 先准备新命令，再保留原来的解绑/写入与通知阶段；通知不能中断提交。
	template<typename F>
	bool Rebind(CBindSlot Old, CBindSlot Target, const char *pCommand, F &&OnChanged, void *(*pAllocate)(size_t) = std::malloc)
	{
		static_assert(std::is_nothrow_invocable_v<F &, const CBindSlot &>);
		if(Old.m_Key != KEY_UNKNOWN)
			Get(Old.m_Key, Old.m_ModifierMask);
		if(Target.m_Key != KEY_UNKNOWN)
			Get(Target.m_Key, Target.m_ModifierMask);
		CCommand Command;
		if(Target.m_Key != KEY_UNKNOWN && !PrepareCommand(pCommand, Command, pAllocate))
			return false;
		if(Old.m_Key != KEY_UNKNOWN)
		{
			Commit(Old.m_Key, Old.m_ModifierMask, {});
			OnChanged(Old);
		}
		if(Target.m_Key != KEY_UNKNOWN)
		{
			Commit(Target.m_Key, Target.m_ModifierMask, std::move(Command));
			OnChanged(Target);
		}
		return true;
	}

	struct SChange
	{
		CBindSlot m_Slot;
		std::string m_Before;
		std::string m_After;
	};

	// 撤销换键或整页重置时，先检查外部修改并准备全部命令，避免只恢复一部分。
	bool ApplyChanges(const std::vector<SChange> &vChanges, bool Undo, void *(*pAllocate)(size_t) = std::malloc)
	{
		std::vector<CCommand> vPrepared;
		try
		{
			vPrepared.resize(vChanges.size());
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		for(size_t i = 0; i < vChanges.size(); ++i)
		{
			const auto &[Slot, Before, After] = vChanges[i];
			if((Undo ? After : Before) != Get(Slot.m_Key, Slot.m_ModifierMask) ||
				!PrepareCommand((Undo ? Before : After).c_str(), vPrepared[i], pAllocate))
				return false;
		}
		for(size_t i = 0; i < vChanges.size(); ++i)
		{
			const CBindSlot &Slot = vChanges[i].m_Slot;
			Commit(Slot.m_Key, Slot.m_ModifierMask, std::move(vPrepared[i]));
		}
		return true;
	}

	void UnbindAll()
	{
		for(auto &apBindings : m_aapKeyBindings)
			for(auto &pBinding : apBindings)
			{
				free(pBinding);
				pBinding = nullptr;
			}
		++m_Revision;
	}
};

// 回调可以重置组件；当前调用持有记录所有权，并以单调身份重新定位容器条目。
class CActiveBindStorage
{
public:
	using CId = uint64_t;
	struct CActiveBind : CBindSlot
	{
		enum class EState
		{
			ACTIVE,
			RELEASE_ONLY,
			MENU_HELD,
		};

		const CId m_Id;
		CGameplayBindRelease m_Gameplay;
		EState m_State = EState::ACTIVE;
		CQmShortcutHeldBind m_ShortcutState;
		CActiveBind(int Key, int ModifierMask, CId Id) noexcept :
			CBindSlot(Key, ModifierMask), m_Id(Id) {}

		bool CanRepeat() const { return m_State == EState::ACTIVE; }
		bool MenuHeld() const { return m_State == EState::MENU_HELD; }
		void RetainRelease()
		{
			if(CanRepeat())
				m_State = EState::RELEASE_ONLY;
		}

		CGameplayBindRelease TakeMenuReleases(int ReleasedKey, int Slot)
		{
			if(MenuHeld())
				return {};
			auto Releases = std::exchange(m_Gameplay, CGameplayBindRelease{});
			if(CanRepeat() && ReleasedKey == m_Key && m_Key >= KEY_MOUSE_1 && m_Key <= KEY_MOUSE_9)
			{
				m_Gameplay = Releases.TakeHeldButtons(Slot);
				if(m_Gameplay.Pending())
					m_State = EState::MENU_HELD;
			}
			return Releases;
		}

		// 回到游戏后重新按下只接管松键，重放按下会让开火计数多走一次。
		bool ResumeMenuHold(int Slot)
		{
			if(!MenuHeld() || !m_Gameplay.HoldsButtons(Slot))
				return false;
			m_State = EState::RELEASE_ONLY;
			return true;
		}
	};

private:
	std::vector<std::shared_ptr<CActiveBind>> m_vBinds;
	// 按下回调可以重入并改写外层键位。只在回调执行期间保留这条栈链。
	struct SPress
	{
		CActiveBind &m_Bind;
		SPress *m_pPrevious;
	};
	SPress *m_pPressing = nullptr;
	CId m_LastId = 0;
	size_t m_PendingAdmissions = 0;

	auto FindId(CId Id)
	{
		return std::find_if(m_vBinds.begin(), m_vBinds.end(), [&](const auto &pBind) { return pBind->m_Id == Id; });
	}

public:
	CActiveBindStorage() = default;
	CActiveBindStorage(const CActiveBindStorage &) = delete;
	CActiveBindStorage &operator=(const CActiveBindStorage &) = delete;

	CGameplayBindRelease *Pressing() { return m_pPressing ? &m_pPressing->m_Bind.m_Gameplay : nullptr; }

	// 已按下的键被替换后，只能归还旧绑定真正接管的动作，不能向新命令发送松键。
	// 组合命令可能先解绑再按下，正在执行的记录留到回调结束再判断是否需要松键。
	void BindingChanged(CBindSlot Slot = EMPTY_BIND_SLOT) noexcept
	{
		const auto Matches = [&](const CActiveBind &Bind) {
			return Slot == EMPTY_BIND_SLOT || Slot == Bind;
		};
		for(const auto &pBind : m_vBinds)
			if(Matches(*pBind) && !pBind->m_ShortcutState.Restricted() && pBind->m_Gameplay.Pending())
				pBind->RetainRelease();
		for(auto *pPress = m_pPressing; pPress; pPress = pPress->m_pPrevious)
			if(Matches(pPress->m_Bind))
				pPress->m_Bind.RetainRelease();
	}

	// 浮层关闭后保留松键责任。菜单卡住的鼠标键还要等游戏内再次按下，不能被菜单点击松开。
	void RetainReleases()
	{
		std::erase_if(m_vBinds, [](const auto &pBind) {
			if(pBind->m_ShortcutState.Restricted() || !pBind->m_Gameplay.Pending())
				return true;
			pBind->RetainRelease();
			return false;
		});
	}

	template<typename FGet, typename FRelease>
	void FocusLost(FGet &&Get, FRelease &&Release)
	{
		// 先让真实松键完成，只有平台没交付松开的按键才需要兜底。
		Visit([&](const CActiveBind &Active) {
			if(!Active.m_Gameplay.Pending() || Active.m_ShortcutState.Restricted())
				return;
			Update(Active.m_Id, [&](CActiveBind &Bind) {
				const bool KeepPanel = Bind.CanRepeat() && Bind.m_ShortcutState.ReleaseWhileUnfocused(Get(Bind), [](const char *) {});
				Release(Bind);
				return KeepPanel;
			});
		});
	}

	bool CanRepeat(int Key) const
	{
		return Find([&](const CActiveBind &Bind) { return Bind.m_Key == Key && Bind.CanRepeat(); }) != 0;
	}

	void Clear() noexcept
	{
		m_vBinds.clear();
	}

	template<typename F>
	void EndSession(F &&Release)
	{
		// 断开或换图时控制器自己清按键。只归还仍由按键临时接管的配置，不能带到下一局。
		const CId Last = m_LastId;
		for(auto *pPress = m_pPressing; pPress; pPress = pPress->m_pPrevious)
			if(pPress->m_Bind.m_Gameplay.Pending())
				Release(pPress->m_Bind.m_Gameplay);
		while(!m_vBinds.empty() && m_vBinds.front()->m_Id <= Last)
		{
			auto pBind = std::move(m_vBinds.front());
			m_vBinds.erase(m_vBinds.begin());
			if(!pBind->m_ShortcutState.Restricted() && pBind->m_Gameplay.Pending())
				Release(pBind->m_Gameplay);
		}
	}

	template<typename F>
	CId Find(F &&Matches) const
	{
		const auto It = std::find_if(m_vBinds.begin(), m_vBinds.end(), [&](const auto &pBind) { return Matches(static_cast<const CActiveBind &>(*pBind)); });
		return It == m_vBinds.end() ? 0 : (*It)->m_Id;
	}

	bool Erase(CId Id)
	{
		const auto It = FindId(Id);
		if(It == m_vBinds.end())
			return false;
		m_vBinds.erase(It);
		return true;
	}

	template<typename F>
	bool Press(int Key, int ModifierMask, F &&Execute)
	{
		const size_t Limit = m_vBinds.max_size();
		if(m_LastId == std::numeric_limits<CId>::max() || m_PendingAdmissions >= Limit - m_vBinds.size())
			throw std::length_error("active bind capacity exceeded");
		// 嵌套按键也为外层尚未发布的记录保留空间。
		const size_t Required = m_vBinds.size() + m_PendingAdmissions + 1;
		if(Required > m_vBinds.capacity())
		{
			const size_t Capacity = m_vBinds.capacity();
			const size_t Growth = std::min(std::max(Capacity / 2, size_t{1}), Limit - Capacity);
			m_vBinds.reserve(std::max(Required, Capacity + Growth));
		}
		const CId Id = ++m_LastId;
		auto pBind = std::make_shared<CActiveBind>(Key, ModifierMask, Id);
		++m_PendingAdmissions;
		SPress Pending{*pBind, m_pPressing};
		m_pPressing = &Pending;
		try
		{
			Execute();
		}
		catch(...)
		{
			m_pPressing = Pending.m_pPrevious;
			--m_PendingAdmissions;
			throw;
		}
		m_pPressing = Pending.m_pPrevious;
		--m_PendingAdmissions;
		if(!pBind->CanRepeat() && !pBind->m_Gameplay.Pending())
			pBind->m_State = CActiveBind::EState::ACTIVE;
		m_vBinds.push_back(std::move(pBind));
		return true;
	}

	template<typename F>
	bool Update(CId Id, F &&Process)
	{
		auto It = FindId(Id);
		if(It == m_vBinds.end())
			return false;
		const auto pBind = *It;
		const bool Keep = Process(*pBind);
		// Clear、删除和重新按下后，即便键位相同，也不能删除新记录。
		It = FindId(Id);
		if(!Keep && It != m_vBinds.end())
			m_vBinds.erase(It);
		return true;
	}

	template<typename F>
	void Visit(F &&Process)
	{
		std::vector<CId> vIds;
		vIds.reserve(m_vBinds.size());
		for(const auto &pBind : m_vBinds)
			vIds.push_back(pBind->m_Id);
		for(CId Id : vIds)
		{
			const auto It = FindId(Id);
			if(It == m_vBinds.end())
				continue;
			const auto pBind = *It;
			Process(static_cast<const CActiveBind &>(*pBind));
		}
	}
};

class CBinds : public CComponent
{
	static void ConBind(IConsole::IResult *pResult, void *pUserData);
	static void ConBinds(IConsole::IResult *pResult, void *pUserData);
	static void ConUnbind(IConsole::IResult *pResult, void *pUserData);
	static void ConUnbindAll(IConsole::IResult *pResult, void *pUserData);

	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);

	int DetectDeepflyModeFromAllBinds() const;
	void OnBindChanged(int Key, int Modifiers) noexcept;

	std::optional<std::string> GetKeyBindCommand(const CBindSlot &Slot, size_t MaxBytes = qm_bind_editor::MAX_CONFIG_LINE_BYTES) const;

public:
	CBinds();
	~CBinds() override;
	int Sizeof() const override { return sizeof(*this); }

	class CBindsSpecial : public CComponent
	{
	public:
		CBinds *m_pBinds;
		int Sizeof() const override { return sizeof(*this); }
		bool OnInput(const IInput::CEvent &Event) override;
	};

	// 仅新按下命令的回调期间可登记动作和子 tick 瞄准。
	CGameplayBindRelease *Pressing() { return m_ActiveBinds.Pressing(); }
	void OnFocusLost();

	CBindsSpecial m_SpecialBinds;

	void Bind(int KeyId, const char *pStr, bool FreeOnly = false, int ModifierCombination = KeyModifier::NONE);
	bool Rebind(const CBindSlot &Old, const CBindSlot &Target, const char *pCommand);
	bool ApplyChanges(const std::vector<CBindStorage::SChange> &vChanges, bool Undo);
	void SetDefaults();
	void UnbindAll();
	uint64_t Revision() const { return m_Storage.Revision(); }
	// 只读访问绑定表本体：命令索引按 Revision 重建，需要遍历全部按键槽位。
	const CBindStorage &Storage() const { return m_Storage; }
	const char *Get(int KeyId, int ModifierCombination) const;
	const char *Get(const CBindSlot &BindSlot) const;
	void GetKey(const char *pBindStr, char *pBuf, size_t BufSize) const;
	CBindSlot GetBindSlot(const char *pBindString) const;
	static int GetModifierMask(IInput *pInput);
	static int GetModifierMaskOfKey(int Key);
	static bool IsReservedShortcutChord(int ModifierMask)
	{
		return ModifierMask == ((1 << KeyModifier::CTRL) | (1 << KeyModifier::SHIFT)) ||
		       ModifierMask == ((1 << KeyModifier::ALT) | (1 << KeyModifier::SHIFT)) ||
		       ModifierMask == ((1 << KeyModifier::GUI) | (1 << KeyModifier::SHIFT));
	}
	static bool IsFixedPerfGraphShortcut(int Key, int ModifierMask)
	{
		return Key == KEY_G &&
		       (ModifierMask == ((1 << KeyModifier::CTRL) | (1 << KeyModifier::SHIFT)) ||
			       ModifierMask == ((1 << KeyModifier::GUI) | (1 << KeyModifier::SHIFT)));
	}
	static bool AllowsUnmodifiedFallback(int Key, int ModifierMask)
	{
		if(IsReservedShortcutChord(ModifierMask))
			return false;

		if((Key == KEY_LSHIFT || Key == KEY_RSHIFT) &&
			(ModifierMask & ((1 << KeyModifier::CTRL) | (1 << KeyModifier::ALT) | (1 << KeyModifier::GUI))) != 0)
			return false;

		return true;
	}
	static bool ShouldRestrictUnmodifiedShiftBindOnModifierPress(const CBindSlot &ActiveBind, int PressedKeyModifierMask)
	{
		return ActiveBind.m_ModifierMask == KeyModifier::NONE &&
		       (ActiveBind.m_Key == KEY_LSHIFT || ActiveBind.m_Key == KEY_RSHIFT) &&
		       (PressedKeyModifierMask == (1 << KeyModifier::CTRL) ||
			       PressedKeyModifierMask == (1 << KeyModifier::ALT) ||
			       PressedKeyModifierMask == (1 << KeyModifier::GUI));
	}
	static const char *GetModifierName(int Modifier);
	void GetKeyBindName(int Key, int ModifierMask, char *pBuf, size_t BufSize) const;
	void RefreshActiveBinds();
	static std::optional<std::string> FormatBindLine(std::string_view KeyName, std::string_view Command, size_t MaxBytes = qm_bind_editor::MAX_CONFIG_LINE_BYTES)
	{
		if(Command.size() > MaxBytes)
			return std::nullopt;
		try
		{
			std::string Line = qm_bind_editor::BindCommand(KeyName, Command);
			if(Line.size() <= MaxBytes)
				return Line;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		return std::nullopt;
	}

	static void ExecuteCommand(IConsole *pConsole, const char *pBind, bool AppendGoresPrevWeapon, bool Stroke, int ClientId)
	{
		if(pBind == nullptr)
			return;
		// 命令回调可能重绑或清空原槽位，控制台解析后续分号时必须继续持有副本。
		std::string Command(pBind);
		if(AppendGoresPrevWeapon && str_find(Command.c_str(), "+fire") != nullptr && str_find(Command.c_str(), "+prevweapon") == nullptr)
			Command += ";+prevweapon";
		pConsole->ExecuteLineStroked(Stroke, Command.c_str(), ClientId);
	}
	static void RefreshCommand(IConsole *pConsole, const char *pBind, int ClientId)
	{
		if(pBind == nullptr || pBind[0] == '\0')
			return;
		const std::string Command(pBind);
		ForEachTopLevelBindCommand(Command.c_str(), [&](const char *pCommand) {
			if(pCommand[0] == '+')
				pConsole->ExecuteLineStroked(true, pCommand, ClientId);
		});
	}

	void OnConsoleInit() override;
	void OnRender() override;
	void OnReset() override;
	void OnRelease() override { m_ActiveBinds.RetainReleases(); }
	bool OnInput(const IInput::CEvent &Event) override;

	// DDRace

	void SetDDRaceBinds(bool FreeOnly);

private:
	CBindStorage m_Storage;
	using CActiveBind = CActiveBindStorage::CActiveBind;
	void ReleaseGameplay(CActiveBind &Bind);
	static void ConchainToggle(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	CActiveBindStorage m_ActiveBinds;
};
#endif
