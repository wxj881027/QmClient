#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WHEEL_PRESETS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WHEEL_PRESETS_H

#include "bind_menu.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class CProfile;

namespace qm_wheel_presets
{

	enum class EType
	{
		NAME,
		IDENTITY,
		CHAT,
		ASSETS,
	};

	enum EIdentityField
	{
		NAME,
		CLAN,
		SKIN,
		CUSTOM_COLORS,
		BODY_COLOR,
		FEET_COLOR,
		COUNTRY,
		EYES,
		NUM_IDENTITY_FIELDS,
	};

	inline constexpr int NUM_ASSETS = 9;
	inline constexpr size_t COMMAND_CAPACITY = 1024;

	struct SIdentity
	{
		// 空 optional 表示保持原值；空字符串仍可用于清空战队。
		std::array<std::optional<std::string>, NUM_IDENTITY_FIELDS> m_aValues;

		const char *FixedName() const { return m_aValues[NAME] ? m_aValues[NAME]->c_str() : ""; }
	};

	struct SPreset
	{
		EType m_Type = EType::NAME;
		std::array<SIdentity, 2> m_aTees;
		std::string m_Chat;
		bool m_TeamChat = false;
		std::array<std::string, NUM_ASSETS> m_aAssets;
	};

	struct SLegacyWheelEntry
	{
		std::string m_Name;
		std::string m_Command;
	};

	struct SLegacyWheelConfig
	{
		std::vector<SLegacyWheelEntry> m_vEntries;
		bool m_HasDeleteAll = false;
	};

	const char *IdentityCommand(int Tee, int Field);
	const char *AssetCommand(int Index);
	const char *AssetCategoryId(int Index);
	const char *AssetCategoryName(int Index);
	qm_bind_menu::EMenu MenuForType(EType Type);
	std::optional<qm_bind_menu::EMenu> MenuForCommand(std::string_view Command);
	bool BuildCommand(const SPreset &Preset, std::string &Command);
	std::optional<SPreset> ParseCommand(std::string_view Command);
	// 旧版轮盘条目常把身份、皮肤和资源写进独立 cfg，再由 exec 调用。
	// 只读取可识别的配置行用于预览，不改变原 exec 命令的执行方式。
	std::optional<SPreset> ParseLegacyConfig(std::string_view Text);
	std::optional<std::string> ExecPath(std::string_view Command);
	// 迁移用：只收集 add_bindwheel 条目，不执行脚本，也不改写源文件。
	std::optional<SLegacyWheelConfig> ParseLegacyWheelConfig(std::string_view Text);
	// 旧按键形如 "exec 加载改名字轮盘.cfg; +bindwheel"。
	std::optional<std::string> LegacyWheelExecPath(std::string_view BindCommand);
	// 迁移按键时保留同一键位上的其它动作，只替换旧 exec/触发命令。
	std::optional<std::string> MigrateLegacyWheelCommand(std::string_view BindCommand, std::string_view SourcePath, std::string_view WheelId);
	// 身份轮盘与个人身份（Profiles）联动：把 Profile 中显式包含的原子字段写进指定 Tee 的身份字段。
	// 只改内存中的预设，由调用方决定何时 BuildCommand 落盘。
	void ApplyProfileToIdentity(const CProfile &Profile, int Tee, SPreset &Preset);
	// 优先匹配字段集合完全一致的身份，兼容只保存了部分字段的旧轮盘条目。
	std::optional<int> MatchProfile(const SIdentity &Identity, const std::vector<CProfile> &vProfiles);
	const char *DefaultIdentityTitle(const SPreset &Preset, const std::vector<CProfile> &vProfiles, const char *pFallback);

} // namespace qm_wheel_presets

#endif
