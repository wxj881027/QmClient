#include "bindwheel.h"

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/protocol.h>

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/components/binds.h>
#include <game/client/components/ghost.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_menu.h>
#include <game/client/components/qmclient/bind_menu_preview.h>
#include <game/client/components/qmclient/bounded_file_reader.h>
#include <game/client/components/qmclient/chat_wheel_shortcuts.h>
#include <game/client/components/qmclient/practice_menu.h>
#include <game/client/components/qmclient/wheel_presets.h>
#include <game/client/components/tclient/fast_practice.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

CBindWheel::CBindWheel()
{
	EnsureDefaultWheels();
	OnReset();
}

void CBindWheel::ConBindwheelExecuteHover(IConsole::IResult *pResult, void *pUserData)
{
	CBindWheel *pThis = (CBindWheel *)pUserData;
	if(pResult->GetInteger(0) != 0 && !pThis->GameClient()->QmInputDispatchRepeat())
		pThis->ExecuteHoveredBind();
}

void CBindWheel::ConOpenBindwheel(IConsole::IResult *pResult, void *pUserData)
{
	CBindWheel *pThis = (CBindWheel *)pUserData;
	const bool Pressed = pResult->GetInteger(0) != 0;
	if(!Pressed)
	{
		// 松开触发键必须无条件收尾，不能依赖菜单参数或当前菜单名。
		pThis->ReleaseActiveMenu();
		return;
	}
	// 点击条目后菜单会先收起；按住触发键的自动重复不能把它立刻重新打开。
	if(pThis->GameClient()->QmInputDispatchRepeat())
		return;
	if(pThis->Client()->State() != IClient::STATE_ONLINE)
	{
		pThis->OnRelease();
		return;
	}
	// 按键类浮层互斥：打开绑定菜单时取消表情轮盘，但不提交当前悬停表情。
	if(pThis->GameClient()->m_Emoticon.IsActive())
		pThis->GameClient()->m_Emoticon.Cancel();
	if(!pThis->IsActive())
		pThis->GameClient()->m_Emoticon.m_TouchPressedOutside = false;
	if(!pThis->IsActive())
	{
		if(pThis->GameClient()->m_FastPractice.Enabled() || pThis->InNormalPractice())
			pThis->OpenMenu(qm_bind_menu::EMenu::PRACTICE);
		else
		{
			const bool HasLegacyBinds = std::any_of(pThis->m_vBinds.begin(), pThis->m_vBinds.end(), [](const CBind &Bind) { return Bind.m_aWheel[0] == '\0'; });
			if(HasLegacyBinds)
				pThis->OpenWheel(-1);
			else
			{
				const int CustomWheel = pThis->FindDefaultWheel(qm_bind_menu::EMenu::CUSTOM);
				pThis->OpenWheel(CustomWheel >= 0 ? CustomWheel : -1);
			}
		}
	}
}

void CBindWheel::ConOpenBindMenu(IConsole::IResult *pResult, void *pUserData)
{
	CBindWheel *pThis = (CBindWheel *)pUserData;
	// 控制台会先为 + 命令写入 stroke，再解析绑定参数：0 = 按下/释放，1 = 菜单名。
	const bool Pressed = pResult->GetInteger(0) != 0;
	if(!Pressed)
	{
		// 任何释放都必须收尾当前菜单，避免 BindWheel 永久 Active 后挡住 +emote。
		pThis->ReleaseActiveMenu();
		return;
	}
	// 点击条目后菜单会先收起；按住触发键的自动重复不能把它立刻重新打开。
	if(pThis->GameClient()->QmInputDispatchRepeat())
		return;
	const char *pWheelId = pResult->GetString(1);
	const bool Practice = str_comp_nocase(pWheelId, "practice") == 0;
	const int Wheel = Practice ? -1 : pThis->FindWheel(pWheelId);
	if(!Practice && Wheel < 0)
		return;
	if(pThis->Client()->State() != IClient::STATE_ONLINE)
	{
		pThis->OnRelease();
		return;
	}
	// 普通对局按练习菜单触发键应当完全无效果，不能先取消表情轮盘再因空菜单返回。
	if(Practice && !pThis->GameClient()->m_FastPractice.Enabled() && !pThis->InNormalPractice())
		return;
	if(pThis->GameClient()->m_Emoticon.IsActive())
		pThis->GameClient()->m_Emoticon.Cancel();
	if(!pThis->IsActive())
		pThis->GameClient()->m_Emoticon.m_TouchPressedOutside = false;
	if(Practice)
		pThis->OpenMenu(qm_bind_menu::EMenu::PRACTICE);
	else
		pThis->OpenWheel(Wheel);
}

void CBindWheel::ConAddBindwheelLegacy(IConsole::IResult *pResult, void *pUserData)
{
	int BindPos = pResult->GetInteger(0);
	if(BindPos < 0 || BindPos >= BINDWHEEL_MAX_BINDS)
		return;

	const char *aName = pResult->GetString(1);
	const char *aCommand = pResult->GetString(2);

	CBindWheel *pThis = static_cast<CBindWheel *>(pUserData);
	CBind Bind;
	str_copy(Bind.m_aName, aName);
	str_copy(Bind.m_aCommand, aCommand);
	pThis->m_State.TryChangeBinds([&] {
		std::vector<size_t> vLegacyIndices;
		for(size_t Index = 0; Index < pThis->m_vBinds.size(); ++Index)
		{
			if(pThis->m_vBinds[Index].m_aWheel[0] == '\0')
				vLegacyIndices.push_back(Index);
		}
		if(static_cast<size_t>(BindPos) < vLegacyIndices.size())
			pThis->m_vBinds[vLegacyIndices[BindPos]] = Bind;
		else
		{
			while(vLegacyIndices.size() < static_cast<size_t>(BindPos))
			{
				pThis->m_vBinds.push_back(CBind{});
				vLegacyIndices.push_back(pThis->m_vBinds.size() - 1);
			}
			pThis->m_vBinds.push_back(Bind);
		}
		pThis->m_ResolvedBinds.clear();
	});
}

void CBindWheel::ConAddBindwheel(IConsole::IResult *pResult, void *pUserData)
{
	const char *aName = pResult->GetString(0);
	const char *aCommand = pResult->GetString(1);

	CBindWheel *pThis = static_cast<CBindWheel *>(pUserData);
	pThis->AddBind(aName, aCommand);
}

void CBindWheel::ConAddBindwheelMenu(IConsole::IResult *pResult, void *pUserData)
{
	CBindWheel *pThis = static_cast<CBindWheel *>(pUserData);
	const char *pId = pResult->GetString(0);
	const char *pName = pResult->GetString(1);
	const auto Type = qm_bind_menu::Parse(pResult->GetString(2));
	if(!ValidWheelId(pId) || !Type || *Type == qm_bind_menu::EMenu::PRACTICE)
		return;
	const auto Layout = static_cast<EQmBindWheelLayout>(std::clamp(pResult->GetInteger(3), 0, 1));

	int Index = pThis->FindWheel(pId);
	if(Index < 0)
	{
		if(pThis->m_vWheels.size() >= BINDWHEEL_MAX_MENUS)
			return;
		if(pThis->m_State.TryChangeBinds([&] {
			   CWheel Wheel;
			   str_copy(Wheel.m_aId, pId);
			   str_copy(Wheel.m_aName, pName[0] ? pName : pId);
			   Wheel.m_Type = *Type;
			   Wheel.m_Layout = Layout;
			   pThis->m_vWheels.push_back(Wheel);
		   }))
			++pThis->m_WheelsRevision;
		return;
	}
	pThis->SetWheel(Index, pName[0] ? pName : pId, *Type, Layout);
}

void CBindWheel::ConAddBindwheelFor(IConsole::IResult *pResult, void *pUserData)
{
	CBindWheel *pThis = static_cast<CBindWheel *>(pUserData);
	pThis->AddBindToWheel(pResult->GetString(0), pResult->GetString(1), pResult->GetString(2));
}

void CBindWheel::ConRemoveBindwheel(IConsole::IResult *pResult, void *pUserData)
{
	const char *aName = pResult->GetString(0);
	const char *aCommand = pResult->GetString(1);

	CBindWheel *pThis = static_cast<CBindWheel *>(pUserData);
	pThis->RemoveBind(aName, aCommand);
}

void CBindWheel::ConRemoveAllBindwheelBinds(IConsole::IResult *pResult, void *pUserData)
{
	CBindWheel *pThis = static_cast<CBindWheel *>(pUserData);
	pThis->RemoveAllBinds();
}

bool CBindWheel::AddBind(const char *pName, const char *pCommand)
{
	const size_t LegacyCount = std::count_if(m_vBinds.begin(), m_vBinds.end(), [](const CBind &Bind) { return Bind.m_aWheel[0] == '\0'; });
	if((pName[0] == '\0' && pCommand[0] == '\0') || LegacyCount >= BINDWHEEL_MAX_BINDS)
		return false;

	CBind Bind;
	str_copy(Bind.m_aName, pName);
	str_copy(Bind.m_aCommand, pCommand);
	return m_State.TryChangeBinds([&] {
		m_vBinds.push_back(Bind);
		m_ResolvedBinds.clear();
	});
}

bool CBindWheel::AddBindToWheel(const char *pWheelId, const char *pName, const char *pCommand)
{
	const int Wheel = FindWheel(pWheelId);
	if(Wheel < 0 || (pName[0] == '\0' && pCommand[0] == '\0'))
		return false;
	const size_t Count = std::count_if(m_vBinds.begin(), m_vBinds.end(), [&](const CBind &Bind) {
		return str_comp(Bind.m_aWheel, pWheelId) == 0;
	});
	if(Count >= BINDWHEEL_MAX_BINDS)
		return false;
	CBind Bind;
	str_copy(Bind.m_aName, pName);
	str_copy(Bind.m_aCommand, pCommand);
	str_copy(Bind.m_aWheel, pWheelId);
	return m_State.TryChangeBinds([&] {
		m_vBinds.push_back(Bind);
		m_ResolvedBinds.clear();
	});
}

bool CBindWheel::SetBindForWheel(const char *pWheelId, int Index, const char *pName, const char *pCommand)
{
	const int Wheel = FindWheel(pWheelId);
	if(Wheel < 0 || Index < -1 || Index >= static_cast<int>(m_vBinds.size()) ||
		pName[0] == '\0' || pCommand[0] == '\0' ||
		str_length(pName) >= BINDWHEEL_MAX_NAME || str_length(pCommand) >= BINDWHEEL_MAX_CMD)
		return false;
	if(Index == -1)
		return AddBindToWheel(pWheelId, pName, pCommand);
	// 旧版公共条目在设置页被编辑时仍保持公共身份，避免编辑一次就从 +bindwheel 消失。
	const bool KeepLegacyOwner = m_vBinds[Index].m_aWheel[0] == '\0';
	const size_t CurrentOwnerCount = std::count_if(m_vBinds.begin(), m_vBinds.end(), [&](const CBind &Bind) {
		return str_comp(Bind.m_aWheel, pWheelId) == 0;
	});
	if(!KeepLegacyOwner && str_comp(m_vBinds[Index].m_aWheel, pWheelId) != 0 && CurrentOwnerCount >= BINDWHEEL_MAX_BINDS)
		return false;
	return m_State.TryChangeBinds([&] {
		str_copy(m_vBinds[Index].m_aName, pName);
		str_copy(m_vBinds[Index].m_aCommand, pCommand);
		if(!KeepLegacyOwner)
			str_copy(m_vBinds[Index].m_aWheel, pWheelId);
		m_ResolvedBinds.clear();
	});
}

void CBindWheel::RemoveBind(const char *pName, const char *pCommand)
{
	auto Iter = std::find_if(m_vBinds.begin(), m_vBinds.end(), [&](const CBind &Bind) {
		return Bind.m_aWheel[0] == '\0' && str_comp(Bind.m_aName, pName) == 0 && str_comp(Bind.m_aCommand, pCommand) == 0;
	});
	if(Iter != m_vBinds.end())
	{
		m_vBinds.erase(Iter);
		m_ResolvedBinds.clear();
		m_State.InvalidateSelection();
	}
}

bool CBindWheel::SetBind(int Index, const char *pName, const char *pCommand)
{
	if(Index < -1 || Index >= static_cast<int>(m_vBinds.size()) || pName[0] == '\0' || pCommand[0] == '\0' ||
		str_length(pName) >= BINDWHEEL_MAX_NAME || str_length(pCommand) >= BINDWHEEL_MAX_CMD ||
		(Index == -1 && std::count_if(m_vBinds.begin(), m_vBinds.end(), [](const CBind &Bind) { return Bind.m_aWheel[0] == '\0'; }) >= BINDWHEEL_MAX_BINDS))
		return false;
	CBind Bind;
	str_copy(Bind.m_aName, pName);
	str_copy(Bind.m_aCommand, pCommand);
	return m_State.TryChangeBinds([&] {
		if(Index == -1)
			m_vBinds.push_back(Bind);
		else
		{
			str_copy(m_vBinds[Index].m_aName, pName);
			str_copy(m_vBinds[Index].m_aCommand, pCommand);
		}
		m_ResolvedBinds.clear();
	});
}

void CBindWheel::RemoveBind(int Index)
{
	if(Index >= static_cast<int>(m_vBinds.size()) || Index < 0)
		return;
	auto Pos = m_vBinds.begin() + Index;
	m_vBinds.erase(Pos);
	m_ResolvedBinds.clear();
	m_State.InvalidateSelection();
}

void CBindWheel::RemoveAllBinds()
{
	// 旧脚本的 delete_all_bindwheel_binds 只清理旧版公共条目；
	// 新版按轮盘持久化的条目由各自轮盘管理，不能被旧键位顺手清空。
	m_vBinds.erase(std::remove_if(m_vBinds.begin(), m_vBinds.end(), [](const CBind &Bind) {
		return Bind.m_aWheel[0] == '\0';
	}),
		m_vBinds.end());
	m_ResolvedBinds.clear();
	m_State.InvalidateSelection();
}

bool CBindWheel::ValidWheelId(const char *pWheelId)
{
	if(pWheelId == nullptr || pWheelId[0] == '\0' || str_length(pWheelId) >= BINDWHEEL_MAX_ID)
		return false;
	for(const char *p = pWheelId; *p; ++p)
	{
		if(!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
			   (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
			return false;
	}
	return true;
}

const char *CBindWheel::DefaultWheelId(qm_bind_menu::EMenu Type) const
{
	switch(Type)
	{
	case qm_bind_menu::EMenu::IDENTITY: return "identity";
	case qm_bind_menu::EMenu::CHAT: return "chat";
	case qm_bind_menu::EMenu::ASSETS: return "assets";
	case qm_bind_menu::EMenu::CUSTOM: return "custom";
	default: return "";
	}
}

const char *CBindWheel::DefaultWheelName(qm_bind_menu::EMenu Type) const
{
	switch(Type)
	{
	case qm_bind_menu::EMenu::IDENTITY: return "Identity";
	case qm_bind_menu::EMenu::CHAT: return "Chat";
	case qm_bind_menu::EMenu::ASSETS: return "Assets";
	case qm_bind_menu::EMenu::CUSTOM: return "Custom";
	default: return "Wheel";
	}
}

void CBindWheel::EnsureDefaultWheels()
{
	// Identity, Chat and Assets are protected factory wheels. Custom is the
	// editable factory wheel, so it follows the same deletion rules as user wheels.
	for(const qm_bind_menu::EMenu Type : {qm_bind_menu::EMenu::IDENTITY, qm_bind_menu::EMenu::CHAT, qm_bind_menu::EMenu::ASSETS})
	{
		if(FindWheel(DefaultWheelId(Type)) >= 0)
			continue;
		CWheel Wheel;
		str_copy(Wheel.m_aId, DefaultWheelId(Type));
		str_copy(Wheel.m_aName, DefaultWheelName(Type));
		Wheel.m_Type = Type;
		Wheel.m_Layout = EQmBindWheelLayout::LIST;
		m_vWheels.push_back(Wheel);
		++m_WheelsRevision;
	}
}

int CBindWheel::FindWheel(const char *pWheelId) const
{
	if(pWheelId == nullptr)
		return -1;
	for(size_t Index = 0; Index < m_vWheels.size(); ++Index)
	{
		if(str_comp(m_vWheels[Index].m_aId, pWheelId) == 0)
			return static_cast<int>(Index);
	}
	return -1;
}

int CBindWheel::FindDefaultWheel(qm_bind_menu::EMenu Type) const
{
	return FindWheel(DefaultWheelId(Type));
}

int CBindWheel::AddWheel(const char *pName, qm_bind_menu::EMenu Type, EQmBindWheelLayout Layout)
{
	if(m_vWheels.size() >= BINDWHEEL_MAX_MENUS)
		return -1;
	const char *pBase = DefaultWheelId(Type);
	if(pBase[0] == '\0')
		pBase = "wheel";
	char aId[BINDWHEEL_MAX_ID];
	str_copy(aId, pBase);
	int Suffix = 2;
	while(FindWheel(aId) >= 0 && Suffix < 1000)
	{
		str_format(aId, sizeof(aId), "%s-%d", pBase, Suffix++);
	}
	if(FindWheel(aId) >= 0)
		return -1;

	CWheel Wheel;
	str_copy(Wheel.m_aId, aId);
	str_copy(Wheel.m_aName, pName[0] ? pName : DefaultWheelName(Type));
	Wheel.m_Type = Type;
	Wheel.m_Layout = Layout;
	if(!m_State.TryChangeBinds([&] { m_vWheels.push_back(Wheel); }))
		return -1;
	++m_WheelsRevision;
	return static_cast<int>(m_vWheels.size()) - 1;
}

bool CBindWheel::SetWheel(int Index, const char *pName, qm_bind_menu::EMenu Type, EQmBindWheelLayout Layout)
{
	if(Index < 0 || Index >= static_cast<int>(m_vWheels.size()) || pName[0] == '\0' ||
		Type == qm_bind_menu::EMenu::PRACTICE)
		return false;
	const bool Changed = m_State.TryChangeBinds([&] {
		str_copy(m_vWheels[Index].m_aName, pName);
		m_vWheels[Index].m_Type = Type;
		m_vWheels[Index].m_Layout = Layout;
		m_ResolvedBinds.clear();
	});
	if(Changed)
		++m_WheelsRevision;
	return Changed;
}

bool CBindWheel::IsBuiltinWheel(int Index) const
{
	if(Index < 0 || Index >= static_cast<int>(m_vWheels.size()))
		return false;
	for(const qm_bind_menu::EMenu Type : {qm_bind_menu::EMenu::IDENTITY, qm_bind_menu::EMenu::CHAT, qm_bind_menu::EMenu::ASSETS, qm_bind_menu::EMenu::CUSTOM})
	{
		if(str_comp(m_vWheels[Index].m_aId, DefaultWheelId(Type)) == 0)
			return true;
	}
	return false;
}

bool CBindWheel::CanDeleteWheel(int Index) const
{
	if(Index < 0 || Index >= static_cast<int>(m_vWheels.size()))
		return false;
	// 身份、聊天和资源预设受保护；自定义预设允许删除。
	return str_comp(m_vWheels[Index].m_aId, DefaultWheelId(qm_bind_menu::EMenu::IDENTITY)) != 0 &&
	       str_comp(m_vWheels[Index].m_aId, DefaultWheelId(qm_bind_menu::EMenu::CHAT)) != 0 &&
	       str_comp(m_vWheels[Index].m_aId, DefaultWheelId(qm_bind_menu::EMenu::ASSETS)) != 0;
}

const char *CBindWheel::WheelDisplayName(int Index) const
{
	if(Index < 0 || Index >= static_cast<int>(m_vWheels.size()))
		return "";
	const char *pName = m_vWheels[Index].m_aName;
	// 内置轮盘和新建轮盘的默认名保存英文 key，显示时跟随语言；用户自定义名字原样显示。
	if(IsBuiltinWheel(Index) || str_comp(pName, "New wheel") == 0 || str_comp(pName, "Wheel") == 0)
		return Localize(pName);
	return pName;
}

bool CBindWheel::RemoveWheel(int Index)
{
	if(Index < 0 || Index >= static_cast<int>(m_vWheels.size()) || !CanDeleteWheel(Index))
		return false;
	const std::string WheelId = m_vWheels[Index].m_aId;
	const bool Changed = m_State.TryChangeBinds([&] {
		m_vBinds.erase(std::remove_if(m_vBinds.begin(), m_vBinds.end(), [&](const CBind &Bind) {
			return str_comp(Bind.m_aWheel, WheelId.c_str()) == 0;
		}),
			m_vBinds.end());
		m_vWheels.erase(m_vWheels.begin() + Index);
		m_ResolvedBinds.clear();
	});
	if(Changed)
	{
		++m_WheelsRevision;
		UnbindWheelTrigger(WheelId.c_str());
	}
	return Changed;
}

const char *CBindWheel::WheelIdForBind(int Index) const
{
	if(Index < 0 || Index >= static_cast<int>(m_vBinds.size()))
		return "";
	return m_vBinds[Index].m_aWheel;
}

std::vector<int> CBindWheel::VisibleBindIndices(int Wheel)
{
	std::vector<int> vIndices;
	if(Wheel < -1 || Wheel >= static_cast<int>(m_vWheels.size()))
		return vIndices;
	const auto AddVisible = [&](int Index) {
		// 内置样式会同时容纳旧版公共条目和新版归属条目，单边容量叠加后仍不能超过列表上限。
		if(vIndices.size() < BINDWHEEL_MAX_BINDS)
			vIndices.push_back(Index);
	};
	if(Wheel == -1)
	{
		vIndices.reserve(std::min(m_vBinds.size(), static_cast<size_t>(BINDWHEEL_MAX_BINDS)));
		for(int Index = 0; Index < static_cast<int>(m_vBinds.size()); ++Index)
		{
			if(m_vBinds[Index].m_aWheel[0] == '\0')
				AddVisible(Index);
		}
		return vIndices;
	}

	const CWheel &Entry = m_vWheels[Wheel];
	const bool Builtin = IsBuiltinWheel(Wheel);
	for(int Index = 0; Index < static_cast<int>(m_vBinds.size()); ++Index)
	{
		const char *pOwner = m_vBinds[Index].m_aWheel;
		if(pOwner[0] != '\0' && str_comp(pOwner, Entry.m_aId) == 0)
			AddVisible(Index);
	}
	if(Builtin)
	{
		// 新版归属条目优先；旧版公共条目只填充剩余位置，避免迁移前就被挤出列表。
		for(int Index = 0; Index < static_cast<int>(m_vBinds.size()) && vIndices.size() < BINDWHEEL_MAX_BINDS; ++Index)
		{
			if(m_vBinds[Index].m_aWheel[0] == '\0' && MenuForBind(Index) == Entry.m_Type)
				AddVisible(Index);
		}
	}
	return vIndices;
}

const qm_wheel_presets::SPreset *CBindWheel::FindChatShortcut(const char *pTitle, int IgnoreIndex)
{
	return qm_chat_wheel_shortcuts::FindFirst(pTitle, IgnoreIndex, [&](const auto &Match) {
		for(int Wheel = 0; Wheel < static_cast<int>(m_vWheels.size()); ++Wheel)
		{
			if(m_vWheels[Wheel].m_Type != qm_bind_menu::EMenu::CHAT)
				continue;
			for(int Index : VisibleBindIndices(Wheel))
				if(Match(Index, m_vBinds[Index].m_aName, [&] { return PresetForBind(Index); }))
					return;
		}
	});
}

bool CBindWheel::HasDuplicateChatShortcut(const char *pTitle, int IgnoreIndex)
{
	return FindChatShortcut(qm_chat_wheel_shortcuts::NormalizeTitle(pTitle).c_str(), IgnoreIndex) != nullptr;
}

void CBindWheel::UnbindWheelTrigger(const char *pWheelId)
{
	CGameClient *pGameClient = GameClient();
	if(pGameClient == nullptr || pWheelId == nullptr || pWheelId[0] == '\0')
		return;
	char aTrigger[64];
	str_format(aTrigger, sizeof(aTrigger), "+bindmenu %s", pWheelId);
	CBinds &Binds = pGameClient->m_Binds;
	for(int Modifier = KeyModifier::NONE; Modifier < KeyModifier::COMBINATION_COUNT; ++Modifier)
	{
		for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
		{
			const char *pCommand = Binds.Get(Key, Modifier);
			if(pCommand[0] == '\0')
				continue;
			const auto Commands = qm_bind_editor::SplitCommands(pCommand);
			if(!Commands.m_Complete)
				continue;
			std::vector<std::string> vRemaining;
			bool Removed = false;
			for(const std::string &Command : Commands.m_vCommands)
			{
				std::string Trimmed = Command;
				const size_t Last = Trimmed.find_last_not_of(" \t\r\n");
				if(Last == std::string::npos)
					continue;
				Trimmed.erase(Last + 1);
				if(str_comp_nocase(Trimmed.c_str(), aTrigger) == 0)
				{
					Removed = true;
					continue;
				}
				vRemaining.push_back(Command);
			}
			if(!Removed)
				continue;
			const CBindSlot Old(Key, Modifier);
			if(vRemaining.empty())
				Binds.Rebind(Old, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE), "");
			else
			{
				const std::string Joined = qm_bind_editor::JoinCommands(vRemaining);
				Binds.Rebind(Old, Old, Joined.c_str());
			}
		}
	}
}

void CBindWheel::OnConsoleInit()
{
	IConfigManager *pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	if(pConfigManager)
		pConfigManager->RegisterCallback(ConfigSaveCallback, this, ConfigDomain::QMCLIENT);

	Console()->Register("+bindwheel", "", CFGFLAG_CLIENT, ConOpenBindwheel, this, "Open the legacy bind wheel containing all entries");
	Console()->Register("+bindmenu", "s[menu]", CFGFLAG_CLIENT, ConOpenBindMenu, this, "Open a bind wheel by id");
	Console()->Register("+bindwheel_execute_hover", "", CFGFLAG_CLIENT, ConBindwheelExecuteHover, this, "Execute hovered bindwheel bind");

	Console()->Register("bindwheel", "i[index] s[name] s[command]", CFGFLAG_CLIENT, ConAddBindwheelLegacy, this, "DONT USE THIS! USE add_bindwheel INSTEAD!");
	Console()->Register("add_bindwheel", "s[name] s[command]", CFGFLAG_CLIENT, ConAddBindwheel, this, "Add a bind to the bindwheel");
	Console()->Register("add_bindwheel_menu", "s[id] s[name] s[type] i[layout]", CFGFLAG_CLIENT, ConAddBindwheelMenu, this, "Add or update a bind wheel");
	Console()->Register("add_bindwheel_for", "s[id] s[name] s[command]", CFGFLAG_CLIENT, ConAddBindwheelFor, this, "Add an entry to a specific bind wheel");
	Console()->Register("remove_bindwheel", "s[name] s[command]", CFGFLAG_CLIENT, ConRemoveBindwheel, this, "Remove a bind from the bindwheel");
	Console()->Register("delete_all_bindwheel_binds", "", CFGFLAG_CLIENT, ConRemoveAllBindwheelBinds, this, "Removes all bindwheel binds");
}

void CBindWheel::OnReset()
{
	m_State.Cancel();
	m_RevealProgress = 0.0f;
	m_RevealVelocity = 0.0f;
	m_SelectedBind = -1;
	m_ListScroll = 0;
	m_JustOpened = false;
	m_LastLayout = {};
	m_vVisibleBindIndices.clear();
	m_vPracticeBinds.clear();
	m_ResolvedBinds.clear();
	qm_bind_menu_preview::ResetMotion();
}

void CBindWheel::OnRelease()
{
	m_State.Cancel();
	m_RevealProgress = 0.0f;
	m_RevealVelocity = 0.0f;
	if(g_Config.m_QmResetBindWheelMouse && !GameClient()->m_Emoticon.IsActive())
		GameClient()->m_Emoticon.m_SelectorMouse = vec2(0.0f, 0.0f);
}

bool CBindWheel::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(!IsActive())
		return false;

	// 轮盘与面板共用游戏内灵敏度，避免同一按键在两个布局下手感不同。
	const float Factor = CursorType == IInput::CURSOR_JOYSTICK ? g_Config.m_InpControllerSens / 100.0f :
								     g_Config.m_InpMousesens / 100.0f;
	x *= Factor;
	y *= Factor;
	GameClient()->m_Emoticon.m_SelectorMouse = CQmBindWheelState::AdvanceCursor(GameClient()->m_Emoticon.m_SelectorMouse, vec2(x, y));
	return true;
}

bool CBindWheel::OnInput(const IInput::CEvent &Event)
{
	if(!m_State.CapturesMousePress(Event))
		return false;

	if((Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN) && ActiveLayout() == EQmBindWheelLayout::LIST)
	{
		const int Direction = Event.m_Key == KEY_MOUSE_WHEEL_UP ? -1 : 1;
		m_ListScroll = std::max(0, m_ListScroll + Direction * ui_token::bind_menu::PANEL_SCROLL_ROWS_PER_STEP);
		ClampListScroll();
	}
	return true;
}

void CBindWheel::OpenMenu(qm_bind_menu::EMenu Menu)
{
	// 练习菜单只在普通练习/快速练习模式下有内容；正常对局按触发键不做任何事，也不弹空面板。
	if(Menu == qm_bind_menu::EMenu::PRACTICE && !GameClient()->m_FastPractice.Enabled() && !InNormalPractice())
		return;
	if(Menu != qm_bind_menu::EMenu::PRACTICE)
	{
		const int Wheel = FindDefaultWheel(Menu);
		if(Wheel >= 0)
		{
			OpenWheel(Wheel);
			return;
		}
	}
	const bool WasOpen = IsActive() && m_State.Menu() == Menu && m_State.Wheel() == -1;
	if(WasOpen)
		return;
	m_State.Open(-1, Menu);
	m_LastLayout = {};
	if(Menu == qm_bind_menu::EMenu::PRACTICE)
		RebuildPracticeBinds();
	RebuildVisibleBinds();
	m_ListScroll = 0;
	m_JustOpened = true;
}

void CBindWheel::OpenWheel(int Wheel)
{
	if(Wheel < -1 || Wheel >= static_cast<int>(m_vWheels.size()))
		return;
	const qm_bind_menu::EMenu Menu = Wheel < 0 ? qm_bind_menu::EMenu::CUSTOM : m_vWheels[Wheel].m_Type;
	const bool WasOpen = IsActive() && m_State.Menu() == Menu && m_State.Wheel() == Wheel;
	m_State.Open(Wheel, Menu);
	m_LastLayout = {};
	RebuildVisibleBinds();
	if(!WasOpen)
	{
		m_ListScroll = 0;
		m_JustOpened = true;
	}
}

void CBindWheel::ReleaseActiveMenu()
{
	if(!IsActive())
		return;
	m_State.ReleaseActive(CurrentSourceIndex());
}

const CBindWheel::SResolvedBind &CBindWheel::ResolveCommand(const char *pCommand)
{
	static const SResolvedBind s_Empty;
	if(pCommand == nullptr)
		return s_Empty;
	const std::string Command = pCommand;
	const auto Cached = m_ResolvedBinds.find(Command);
	if(Cached != m_ResolvedBinds.end())
		return Cached->second;

	SResolvedBind Resolved;
	if(const auto Preset = qm_wheel_presets::ParseCommand(Command))
	{
		Resolved.m_Menu = qm_wheel_presets::MenuForType(Preset->m_Type);
		Resolved.m_Preset = Preset;
		Resolved.m_KnownType = true;
	}
	else if(const auto Path = qm_wheel_presets::ExecPath(Command))
	{
		Resolved.m_LegacyScript = true;
		if(const auto Text = ReadExecConfig(Path->c_str()))
		{
			if(const auto Legacy = qm_wheel_presets::ParseLegacyConfig(*Text))
			{
				Resolved.m_Menu = qm_wheel_presets::MenuForType(Legacy->m_Type);
				Resolved.m_Preset = Legacy;
				Resolved.m_KnownType = true;
			}
		}
	}
	return m_ResolvedBinds.emplace(Command, std::move(Resolved)).first->second;
}

const CBindWheel::SResolvedBind &CBindWheel::ResolveBind(int Index)
{
	static const SResolvedBind s_Empty;
	const std::vector<CBind> &Binds = ActiveBinds();
	if(Index < 0 || Index >= (int)Binds.size())
		return s_Empty;
	return ResolveCommand(Binds[Index].m_aCommand);
}

std::optional<std::string> CBindWheel::ReadExecConfig(const char *pPath)
{
	if(pPath == nullptr || pPath[0] == '\0')
		return std::nullopt;
	std::vector<std::string> vCandidates{pPath};
	const std::string Path = pPath;
	if(Path.size() > 6 && str_comp_nocase_num(Path.c_str(), "Binds\\", 6) == 0)
		vCandidates.push_back("Bind" + Path.substr(5));
	else if(Path.size() > 6 && str_comp_nocase_num(Path.c_str(), "Binds/", 6) == 0)
		vCandidates.push_back("Bind" + Path.substr(5));
	for(const std::string &Candidate : vCandidates)
	{
		std::string Text;
		if(QmReadFileBounded(Storage()->OpenFile(Candidate.c_str(), IOFLAG_READ, IStorage::TYPE_ALL_OR_ABSOLUTE), 256 * 1024, Text))
			return Text;
	}
	return std::nullopt;
}

qm_bind_menu::EMenu CBindWheel::MenuForBind(int Index)
{
	const std::vector<CBind> &Binds = m_vBinds;
	if(Index < 0 || Index >= (int)Binds.size())
		return qm_bind_menu::EMenu::CUSTOM;
	if(Binds[Index].m_aWheel[0] != '\0')
	{
		const int Wheel = FindWheel(Binds[Index].m_aWheel);
		if(Wheel >= 0)
			return m_vWheels[Wheel].m_Type;
	}
	return ResolveBind(Index).m_Menu;
}

std::optional<qm_bind_menu::EMenu> CBindWheel::ClassifyCommand(const char *pCommand)
{
	const SResolvedBind &Resolved = ResolveCommand(pCommand);
	if(!Resolved.m_KnownType)
		return std::nullopt;
	return Resolved.m_Menu;
}

const qm_wheel_presets::SPreset *CBindWheel::PresetForBind(int Index)
{
	const auto &Resolved = ResolveBind(Index);
	return Resolved.m_Preset ? &*Resolved.m_Preset : nullptr;
}

const qm_wheel_presets::SPreset *CBindWheel::PresetForCommand(const char *pCommand)
{
	const auto &Resolved = ResolveCommand(pCommand);
	return Resolved.m_Preset ? &*Resolved.m_Preset : nullptr;
}

void CBindWheel::RebuildVisibleBinds()
{
	m_vVisibleBindIndices.clear();
	if(m_State.Menu() == qm_bind_menu::EMenu::PRACTICE)
	{
		for(int Index = 0; Index < static_cast<int>(m_vPracticeBinds.size()); ++Index)
			m_vVisibleBindIndices.push_back(Index);
		return;
	}
	m_vVisibleBindIndices = VisibleBindIndices(m_State.Wheel());
}

const std::vector<CBindWheel::CBind> &CBindWheel::ActiveBinds() const
{
	return m_State.Menu() == qm_bind_menu::EMenu::PRACTICE ? m_vPracticeBinds : m_vBinds;
}

qm_bind_menu::EMenu CBindWheel::ActiveMenu() const
{
	if(m_State.Wheel() < 0 || m_State.Wheel() >= static_cast<int>(m_vWheels.size()))
		return m_State.Menu();
	return m_vWheels[m_State.Wheel()].m_Type;
}

EQmBindWheelLayout CBindWheel::ActiveLayout() const
{
	if(m_State.Menu() == qm_bind_menu::EMenu::PRACTICE)
		return EQmBindWheelLayout::LIST;
	if(m_State.Wheel() < 0 || m_State.Wheel() >= static_cast<int>(m_vWheels.size()))
		return static_cast<EQmBindWheelLayout>(std::clamp(g_Config.m_QmBindWheelLayout, 0, 1));
	return m_vWheels[m_State.Wheel()].m_Layout;
}

qm_practice_menu::TToggleMask CBindWheel::PracticeMenuToggleMask() const
{
	using namespace qm_practice_menu;
	TToggleMask Mask = 0;
	CGameClient *pGameClient = GameClient();
	const bool FastPractice = pGameClient->m_FastPractice.Enabled();
	if(FastPractice)
		Mask |= static_cast<TToggleMask>(EToggle::FAST_PRACTICE);
	const int LocalId = FastPractice ? pGameClient->m_FastPractice.CurrentLocalPracticeClientId() :
					   pGameClient->m_Snap.m_LocalClientId;
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
		return Mask;

	if(FastPractice)
	{
		// 快速练习的开关状态以分支世界为准；快照属于服务器主世界时间线，不能用。
		const CCharacterCore *pCore = nullptr;
		int CoreTick = 0;
		if(pGameClient->m_FastPractice.ResolvePracticeCharacterCore(LocalId, &pCore, CoreTick) && pCore != nullptr)
		{
			if(pCore->m_Solo)
				Mask |= static_cast<TToggleMask>(EToggle::SOLO);
			if(pCore->m_DeepFrozen || pCore->m_FreezeEnd == -1)
				Mask |= static_cast<TToggleMask>(EToggle::DEEP_FROZEN);
			if(pCore->m_LiveFrozen)
				Mask |= static_cast<TToggleMask>(EToggle::LIVE_FROZEN);
			if(pCore->m_EndlessHook)
				Mask |= static_cast<TToggleMask>(EToggle::ENDLESS_HOOK);
			if(pCore->m_EndlessJump)
				Mask |= static_cast<TToggleMask>(EToggle::ENDLESS_JUMP);
			if(pCore->m_Invincible)
				Mask |= static_cast<TToggleMask>(EToggle::INVINCIBLE);
			if(pCore->m_Jetpack)
				Mask |= static_cast<TToggleMask>(EToggle::JETPACK);
			if(pCore->m_aWeapons[WEAPON_SHOTGUN].m_Got)
				Mask |= static_cast<TToggleMask>(EToggle::SHOTGUN);
			if(pCore->m_aWeapons[WEAPON_GRENADE].m_Got)
				Mask |= static_cast<TToggleMask>(EToggle::GRENADE);
			if(pCore->m_aWeapons[WEAPON_LASER].m_Got)
				Mask |= static_cast<TToggleMask>(EToggle::LASER);
			if(pCore->m_aWeapons[WEAPON_NINJA].m_Got)
				Mask |= static_cast<TToggleMask>(EToggle::NINJA);
			if(pCore->m_aWeapons[WEAPON_SHOTGUN].m_Got && pCore->m_aWeapons[WEAPON_GRENADE].m_Got &&
				pCore->m_aWeapons[WEAPON_LASER].m_Got)
				Mask |= static_cast<TToggleMask>(EToggle::ALL_WEAPONS);
		}
		return Mask;
	}

	const auto &Info = pGameClient->m_Snap.m_aCharacters[LocalId];
	if(Info.m_HasExtendedData)
	{
		const auto &Data = Info.m_ExtendedData;
		if(Data.m_Flags & CHARACTERFLAG_SOLO)
			Mask |= static_cast<TToggleMask>(EToggle::SOLO);
		if(Data.m_FreezeEnd == -1)
			Mask |= static_cast<TToggleMask>(EToggle::DEEP_FROZEN);
		if((Data.m_Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) && Data.m_FreezeEnd != -1)
			Mask |= static_cast<TToggleMask>(EToggle::LIVE_FROZEN);
		if(Data.m_Flags & CHARACTERFLAG_ENDLESS_HOOK)
			Mask |= static_cast<TToggleMask>(EToggle::ENDLESS_HOOK);
		if(Data.m_Flags & CHARACTERFLAG_ENDLESS_JUMP)
			Mask |= static_cast<TToggleMask>(EToggle::ENDLESS_JUMP);
		if(Data.m_Flags & CHARACTERFLAG_INVINCIBLE)
			Mask |= static_cast<TToggleMask>(EToggle::INVINCIBLE);
		if(Data.m_Flags & CHARACTERFLAG_JETPACK)
			Mask |= static_cast<TToggleMask>(EToggle::JETPACK);
		const bool Shotgun = (Data.m_Flags & CHARACTERFLAG_WEAPON_SHOTGUN) != 0;
		const bool Grenade = (Data.m_Flags & CHARACTERFLAG_WEAPON_GRENADE) != 0;
		const bool Laser = (Data.m_Flags & CHARACTERFLAG_WEAPON_LASER) != 0;
		if(Shotgun)
			Mask |= static_cast<TToggleMask>(EToggle::SHOTGUN);
		if(Grenade)
			Mask |= static_cast<TToggleMask>(EToggle::GRENADE);
		if(Laser)
			Mask |= static_cast<TToggleMask>(EToggle::LASER);
		if(Shotgun && Grenade && Laser)
			Mask |= static_cast<TToggleMask>(EToggle::ALL_WEAPONS);
		if(Data.m_Flags & CHARACTERFLAG_WEAPON_NINJA)
			Mask |= static_cast<TToggleMask>(EToggle::NINJA);
	}
	return Mask;
}

bool CBindWheel::InNormalPractice() const
{
	const int LocalId = GameClient()->m_Snap.m_LocalClientId;
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
		return false;
	const auto &Character = GameClient()->m_Snap.m_aCharacters[LocalId];
	return Character.m_HasExtendedDisplayInfo && (Character.m_ExtendedData.m_Flags & CHARACTERFLAG_PRACTICE_MODE) != 0;
}

void CBindWheel::RebuildPracticeBinds()
{
	// 按当前上下文生成只读条目：快速练习是普通练习的父集，普通练习只显示通用条目。
	m_vPracticeBinds.clear();
	m_vPracticeCategories.clear();
	const bool FastPractice = GameClient()->m_FastPractice.Enabled();
	if(FastPractice || InNormalPractice())
	{
		const unsigned Hidden = static_cast<unsigned>(g_Config.m_QmPracticeMenuHidden);
		const qm_practice_menu::TToggleMask ToggleMask = PracticeMenuToggleMask();
		m_vPracticeBinds.reserve(qm_practice_menu::NUM_OPTIONS);
		m_vPracticeCategories.reserve(qm_practice_menu::NUM_OPTIONS);
		for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS && m_vPracticeBinds.size() < BINDWHEEL_MAX_BINDS; ++Index)
		{
			if(!qm_practice_menu::IsOptionAvailable(Index, FastPractice, Hidden))
				continue;
			const auto &Entry = qm_practice_menu::s_aOptions[Index];
			CBind Bind;
			str_copy(Bind.m_aName, Localize(qm_practice_menu::DisplayName(Entry, ToggleMask)));
			str_copy(Bind.m_aCommand, qm_practice_menu::Command(Entry, ToggleMask));
			m_vPracticeBinds.push_back(Bind);
			m_vPracticeCategories.push_back(Localize(qm_practice_menu::CategoryName(Entry.m_Category)));
		}
	}
	std::vector<CGhost::SPracticeGroup> vGroups;
	GameClient()->m_Ghost.ListPracticeGroups(vGroups);
	for(const auto &Group : vGroups)
	{
		if(m_vPracticeBinds.size() >= BINDWHEEL_MAX_BINDS)
			break;
		const std::string Command = "practice_view_ghost " + qm_bind_editor::QuoteArgument(Group.m_aDir);
		if(Command.size() >= BINDWHEEL_MAX_CMD)
			continue;
		char aTime[32];
		str_time(std::max(Group.m_Time, 0) / 10, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
		CBind Bind;
		str_format(Bind.m_aName, sizeof(Bind.m_aName), "%s %s", Group.m_aOwner, aTime);
		str_copy(Bind.m_aCommand, Command.c_str());
		m_vPracticeBinds.push_back(Bind);
		m_vPracticeCategories.push_back(Localize(qm_practice_menu::CategoryName(qm_practice_menu::ECategory::RECORDING)));
	}
}

void CBindWheel::ClampListScroll()
{
	const int Count = static_cast<int>(m_vVisibleBindIndices.size());
	const int TotalRows = std::max(1, m_LastLayout.m_TotalRows > 0 ? m_LastLayout.m_TotalRows : Count);
	const int VisibleRows = std::max(1, m_LastLayout.m_VisibleRows);
	m_ListScroll = std::clamp(m_ListScroll, 0, std::max(0, TotalRows - VisibleRows));
}

int CBindWheel::CurrentSelection() const
{
	if(m_JustOpened)
		return -1;
	const CUIRect Screen = *Ui()->Screen();
	const vec2 Mouse = Screen.Center() + GameClient()->m_Emoticon.m_SelectorMouse;
	return qm_bind_menu_preview::HitTest(m_LastLayout, Mouse, (int)m_vVisibleBindIndices.size(), m_ListScroll);
}

int CBindWheel::CurrentSourceIndex() const
{
	const int Selected = CurrentSelection();
	if(Selected < 0 || Selected >= (int)m_vVisibleBindIndices.size())
		return -1;
	return m_vVisibleBindIndices[Selected];
}

void CBindWheel::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		if(IsActive() || m_RevealProgress > 0.0f)
			OnReset();
		else
			m_State.Cancel();
		return;
	}
	// 其它浮层接管输入时立即收尾，避免触发键在浮层切换或窗口失焦时
	// 没有收到释放事件而把 BindWheel 永久留在 Active 状态。
	const bool CompetingOverlay = GameClient()->m_Emoticon.IsActive() || GameClient()->m_Menus.IsActive() ||
				      GameClient()->m_Chat.IsActive() || GameClient()->m_GameConsole.IsActive() ||
				      GameClient()->m_PieMenu.IsActive() || GameClient()->m_KeyBinder.IsActive();
	IEngineGraphics *pEngineGraphics = Kernel()->RequestInterface<IEngineGraphics>();
	const bool WindowActive = pEngineGraphics == nullptr || pEngineGraphics->WindowActive() != 0;
	if(CompetingOverlay || !WindowActive)
	{
		if(IsActive() || m_RevealProgress > 0.0f)
			OnReset();
		else
			m_State.Cancel();
		return;
	}

	const bool PracticeMenu = m_State.Menu() == qm_bind_menu::EMenu::PRACTICE;
	if(PracticeMenu && IsActive() && !GameClient()->m_FastPractice.Enabled() && !InNormalPractice())
	{
		OnReset();
		return;
	}
	if(PracticeMenu && IsActive())
		RebuildPracticeBinds();
	RebuildVisibleBinds();
	const auto PendingBind = m_State.TakePendingBind();
	if(PendingBind.has_value())
	{
		if(g_Config.m_QmResetBindWheelMouse)
			GameClient()->m_Emoticon.m_SelectorMouse = vec2(0.0f, 0.0f);
		if(*PendingBind >= 0)
			ExecuteBind(*PendingBind);
		if(PracticeMenu && IsActive())
		{
			if(!GameClient()->m_FastPractice.Enabled() && !InNormalPractice())
			{
				OnReset();
				return;
			}
			RebuildPracticeBinds();
			RebuildVisibleBinds();
		}
	}

	const float Dt = GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt;
	qm_bind_menu_preview::AdvanceBindWheelReveal(m_RevealProgress, m_RevealVelocity, IsActive(), g_Config.m_QmAnimateWheelTime, g_Config.m_QmUiMotionLevel, Dt);
	if(!IsActive() && m_RevealProgress <= 0.0f)
	{
		qm_bind_menu_preview::ResetMotion();
		return;
	}

	const CUIRect Screen = *Ui()->Screen();
	const EQmBindWheelLayout WheelLayout = ActiveLayout();
	const qm_bind_menu::EMenu Menu = ActiveMenu();
	const qm_bind_menu::ELayout LayoutKind = WheelLayout == EQmBindWheelLayout::LIST ? qm_bind_menu::ELayout::PANEL : qm_bind_menu::ELayout::WHEEL;
	const float UiScale = std::max(0.75f, ResolveSettingsUiScale(Screen.w));
	const int OptionCount = (int)m_vVisibleBindIndices.size();

	const bool WasTouchPressed = GameClient()->m_Emoticon.m_TouchState.m_AnyPressed;
	Ui()->UpdateTouchState(GameClient()->m_Emoticon.m_TouchState, false);
	if(GameClient()->m_Emoticon.m_TouchState.m_AnyPressed)
	{
		GameClient()->m_Emoticon.m_SelectorMouse = (GameClient()->m_Emoticon.m_TouchState.m_PrimaryPosition - vec2(0.5f, 0.5f)) * Screen.Size();
	}
	else if(WasTouchPressed)
	{
		if(IsActive())
			m_State.TriggerRelease(m_State.Menu(), CurrentSourceIndex());
	}

	const float Alpha = std::clamp(m_RevealProgress, 0.0f, 1.0f);

	if(!std::isfinite(GameClient()->m_Emoticon.m_SelectorMouse.x) || !std::isfinite(GameClient()->m_Emoticon.m_SelectorMouse.y))
		GameClient()->m_Emoticon.m_SelectorMouse = vec2(0, 0);
	if(WheelLayout == EQmBindWheelLayout::WHEEL)
	{
		const float MouseLimit = std::max(1.0f, std::min(Screen.w, Screen.h) * 0.48f);
		if(length(GameClient()->m_Emoticon.m_SelectorMouse) > MouseLimit)
			GameClient()->m_Emoticon.m_SelectorMouse = normalize(GameClient()->m_Emoticon.m_SelectorMouse) * MouseLimit;
	}
	else
	{
		// 面板仍然可以移出面板外取消，但不能让光标甩出屏幕后找不回来。
		const float Margin = std::max(1.0f, UiScale * ui_token::spacing::SM);
		const vec2 Limit = Screen.Size() * 0.5f - vec2(Margin, Margin);
		GameClient()->m_Emoticon.m_SelectorMouse.x = std::clamp(GameClient()->m_Emoticon.m_SelectorMouse.x, -Limit.x, Limit.x);
		GameClient()->m_Emoticon.m_SelectorMouse.y = std::clamp(GameClient()->m_Emoticon.m_SelectorMouse.y, -Limit.y, Limit.y);
	}

	std::vector<qm_bind_menu_preview::SOption> vOptions;
	std::vector<const char *> vOptionCategories;
	vOptions.reserve(m_vVisibleBindIndices.size());
	vOptionCategories.reserve(m_vVisibleBindIndices.size());
	const std::vector<CBind> &Binds = ActiveBinds();
	for(const int SourceIndex : m_vVisibleBindIndices)
	{
		const auto &Bind = Binds[SourceIndex];
		const char *pCategory = Menu == qm_bind_menu::EMenu::PRACTICE && SourceIndex >= 0 &&
							(size_t)SourceIndex < m_vPracticeCategories.size() ?
						m_vPracticeCategories[SourceIndex] :
						nullptr;
		vOptions.push_back({Bind.m_aName, Bind.m_aCommand, PresetForBind(SourceIndex), ResolveBind(SourceIndex).m_LegacyScript, pCategory});
		vOptionCategories.push_back(pCategory);
	}
	const char *const *ppCategories = Menu == qm_bind_menu::EMenu::PRACTICE && !vOptionCategories.empty() ? vOptionCategories.data() : nullptr;

	m_LastLayout = qm_bind_menu_preview::BuildLayout(Screen, LayoutKind, OptionCount, m_ListScroll, UiScale, true, Menu, ppCategories);
	ClampListScroll();
	m_LastLayout = qm_bind_menu_preview::BuildLayout(Screen, LayoutKind, OptionCount, m_ListScroll, UiScale, true, Menu, ppCategories);
	if(IsActive() && m_JustOpened && LayoutKind == qm_bind_menu::ELayout::PANEL)
		// 打开瞬间把光标放在标题区而不是条目区：直接点按触发键松开只关闭，不会误应用中间条目。
		GameClient()->m_Emoticon.m_SelectorMouse = m_LastLayout.m_Title.Center() - Screen.Center();

	const vec2 Mouse = Screen.Center() + GameClient()->m_Emoticon.m_SelectorMouse;
	m_SelectedBind = qm_bind_menu_preview::HitTest(m_LastLayout, Mouse, OptionCount, m_ListScroll);

	if(IsActive() && m_JustOpened)
		m_JustOpened = false;
	else if(IsActive() && Input()->KeyPress(KEY_MOUSE_1))
	{
		if(m_SelectedBind >= 0)
			m_State.ApplyClick(CurrentSourceIndex());
		else
			m_State.Cancel();
	}

	if(IsActive() || m_RevealProgress > 0.0f)
	{
		const char *pWheelName = m_State.Wheel() >= 0 && m_State.Wheel() < (int)m_vWheels.size() ?
						 WheelDisplayName(m_State.Wheel()) :
						 nullptr;
		const CUiScopedGaussianBlur BlurScope(Ui(), Alpha);
		qm_bind_menu_preview::Render(Ui(), GameClient(), m_LastLayout, Menu, vOptions.data(), (int)vOptions.size(),
			m_SelectedBind, m_ListScroll, UiScale, Alpha, pWheelName, m_RevealProgress);
	}

	RenderTools()->RenderCursor(Screen.Center() + GameClient()->m_Emoticon.m_SelectorMouse, 24.0f, Alpha);
}

void CBindWheel::ExecuteBind(int Bind)
{
	const std::vector<CBind> &Binds = ActiveBinds();
	if(Bind < 0 || Bind >= static_cast<int>(Binds.size()))
		return;
	// 命令可以删除自己的条目，执行期间不能借用 vector 内的字符串。
	char aCommand[BINDWHEEL_MAX_CMD];
	str_copy(aCommand, Binds[Bind].m_aCommand);
	Console()->ExecuteLine(aCommand);
}

void CBindWheel::ExecuteHoveredBind()
{
	if(IsActive())
		ExecuteBind(CurrentSourceIndex());
}

void CBindWheel::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	CBindWheel *pThis = (CBindWheel *)pUserData;

	for(const CWheel &Wheel : pThis->m_vWheels)
	{
		std::string Line = "add_bindwheel_menu ";
		Line += qm_bind_editor::QuoteArgument(Wheel.m_aId);
		Line += " ";
		Line += qm_bind_editor::QuoteArgument(Wheel.m_aName);
		Line += " ";
		Line += qm_bind_editor::QuoteArgument(qm_bind_menu::Name(Wheel.m_Type));
		Line += " ";
		Line += std::to_string(static_cast<int>(Wheel.m_Layout));
		pConfigManager->WriteLine(Line.c_str(), ConfigDomain::QMCLIENT);
	}
	for(const CBind &Bind : pThis->m_vBinds)
	{
		std::string Line;
		if(Bind.m_aWheel[0] != '\0')
		{
			Line = "add_bindwheel_for ";
			Line += qm_bind_editor::QuoteArgument(Bind.m_aWheel);
			Line += " ";
			Line += qm_bind_editor::QuoteArgument(Bind.m_aName);
			Line += " ";
			Line += qm_bind_editor::QuoteArgument(Bind.m_aCommand);
		}
		else
		{
			Line = qm_bind_editor::WheelConfigLine(Bind.m_aName, Bind.m_aCommand);
		}
		pConfigManager->WriteLine(Line.c_str(), ConfigDomain::QMCLIENT);
	}
}
