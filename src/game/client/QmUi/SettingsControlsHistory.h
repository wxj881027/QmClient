#ifndef GAME_CLIENT_QMUI_SETTINGSCONTROLSHISTORY_H
#define GAME_CLIENT_QMUI_SETTINGSCONTROLSHISTORY_H

#include "QmUndo.h"

#include <base/str.h>

#include <engine/shared/config.h>

#include <game/client/components/binds.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace qm_controls_history
{
	// 历史仅保存本次写过的槽位和设置，不持有会随列表更新失效的行指针。
	class CEdit
	{
		struct SSetting
		{
			int CConfig::*m_pField;
			int m_Before;
			int m_After;
		};
		std::vector<CBindStorage::SChange> m_vBinds;
		std::vector<SSetting> m_vSettings;
		std::string m_GuidBefore;
		std::string m_GuidAfter;

	public:
		template<typename F>
		static CEdit RecordRebind(const CBindStorage &Storage, CBindSlot Old, CBindSlot Target, const char *pDefaultCommand, F &&Rebind)
		{
			CEdit Edit;
			if(Old == Target)
				return Edit;
			// 移动已有按键保留原命令，包括自定义空白、顺序和表情。只有追加才使用卡片预设。
			const char *pCommand = Old == EMPTY_BIND_SLOT ? pDefaultCommand : Storage.Get(Old.m_Key, Old.m_ModifierMask);
			if(!pCommand[0])
				return Edit;
			if(Old != EMPTY_BIND_SLOT)
				Edit.m_vBinds.push_back({Old, pCommand, ""});
			if(Target != EMPTY_BIND_SLOT)
			{
				const char *pPrevious = Storage.Get(Target.m_Key, Target.m_ModifierMask);
				if(str_comp(pPrevious, pCommand) == 0)
					return {};
				Edit.m_vBinds.push_back({Target, pPrevious, pCommand});
			}
			if(!Rebind(pCommand))
				return {};
			return Edit;
		}

		template<typename F>
		static CEdit Reset(const CBindStorage &Storage, CConfig &Config, F &&ResetBinds)
		{
			CEdit Edit;
			// 只在确认重置时遍历全部修饰键组合，快照只保留被占用的键。
			std::map<std::pair<int, int>, std::string> Before;
			const auto Visit = [&](const auto &Fn) {
				for(int Mod = KeyModifier::NONE; Mod < KeyModifier::COMBINATION_COUNT; ++Mod)
					for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
						Fn(Key, Mod, Storage.Get(Key, Mod));
			};
			Visit([&](int Key, int Mod, const char *pCommand) {
				if(pCommand[0])
					Before.emplace(std::make_pair(Key, Mod), pCommand);
			});
			const int PreviousLevel = Config.m_ClDDRaceBindsSet;
			ResetBinds();
			if(Config.m_ClDDRaceBindsSet != PreviousLevel)
				Edit.m_vSettings.push_back({&CConfig::m_ClDDRaceBindsSet, PreviousLevel, Config.m_ClDDRaceBindsSet});

			Visit([&](int Key, int Mod, const char *pCommand) {
				const auto It = Before.find({Key, Mod});
				const char *pPrevious = It == Before.end() ? "" : It->second.c_str();
				if(str_comp(pPrevious, pCommand) != 0)
					Edit.m_vBinds.push_back({{Key, Mod}, pPrevious, pCommand});
			});

			// 在同一处声明重置范围并记录差异，避免添加设置时漏掉撤销。
			const auto ResetSetting = [&](int CConfig::*pField, int Value) {
				if(Config.*pField != Value)
				{
					Edit.m_vSettings.push_back({pField, Config.*pField, Value});
					Config.*pField = Value;
				}
			};
			ResetSetting(&CConfig::m_InpMousesens, CConfig::ms_InpMousesens);
			ResetSetting(&CConfig::m_UiMousesens, CConfig::ms_UiMousesens);
			ResetSetting(&CConfig::m_ClMouseMinDistance, CConfig::ms_ClMouseMinDistance);
			ResetSetting(&CConfig::m_ClMouseMaxDistance, CConfig::ms_ClMouseMaxDistance);
			ResetSetting(&CConfig::m_InpControllerEnable, CConfig::ms_InpControllerEnable);
			ResetSetting(&CConfig::m_InpControllerAbsolute, CConfig::ms_InpControllerAbsolute);
			ResetSetting(&CConfig::m_InpControllerSens, CConfig::ms_InpControllerSens);
			ResetSetting(&CConfig::m_InpControllerX, CConfig::ms_InpControllerX);
			ResetSetting(&CConfig::m_InpControllerY, CConfig::ms_InpControllerY);
			ResetSetting(&CConfig::m_InpControllerTolerance, CConfig::ms_InpControllerTolerance);
			ResetSetting(&CConfig::m_UiControllerSens, CConfig::ms_UiControllerSens);
			Edit.m_GuidBefore = Config.m_InpControllerGUID;
			Edit.m_GuidAfter = CConfig::ms_pInpControllerGUID;
			str_copy(Config.m_InpControllerGUID, Edit.m_GuidAfter.c_str());
			return Edit;
		}

		bool Empty() const { return m_vBinds.empty() && m_vSettings.empty() && m_GuidBefore == m_GuidAfter; }

		template<typename TBinds>
		bool Apply(TBinds &Binds, CConfig &Config, bool Undo) const
		{
			if(Empty() || (!m_vBinds.empty() && !Binds.ApplyChanges(m_vBinds, Undo)))
				return false;
			// 单独修改灵敏度等设置不进历史，也不能被稍后的撤销覆盖。
			for(const auto &[pField, Before, After] : m_vSettings)
				if(Config.*pField == (Undo ? After : Before))
					Config.*pField = Undo ? Before : After;
			if(m_GuidBefore != m_GuidAfter && (Undo ? m_GuidAfter : m_GuidBefore) == Config.m_InpControllerGUID)
				str_copy(Config.m_InpControllerGUID, (Undo ? m_GuidBefore : m_GuidAfter).c_str());
			return true;
		}

		template<typename TBinds>
		void Push(const char *pLabel, TBinds &Binds, CConfig &Config) &&
		{
			if(Empty())
				return;
			const auto pEdit = std::make_shared<CEdit>(std::move(*this));
			qm_ui_undo::Push(pLabel,
				[pEdit, &Binds, &Config] { return pEdit->Apply(Binds, Config, true); },
				[pEdit, &Binds, &Config] { return pEdit->Apply(Binds, Config, false); });
		}
	};
}

#endif
