#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_SKINPROFILES_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_SKINPROFILES_H

#include <base/system.h>

#include <engine/console.h>
#include <engine/keys.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>

#include <string>
#include <vector>

// 身份由若干可组合的原子字段构成：只有显式包含的字段才会在加载时应用。
// 启用的空战队会清除战队，启用的空皮肤使用 default。旧的显式清空位仍可读取。
enum EProfileField : unsigned int
{
	PROFILE_FIELD_NONE = 0,
	PROFILE_FIELD_NAME = 1u << 0,
	PROFILE_FIELD_CLAN = 1u << 1,
	PROFILE_FIELD_CLAN_CLEAR = 1u << 2,
	PROFILE_FIELD_SKIN = 1u << 3,
	// 颜色属于皮肤原子：该位表示这份身份同时决定“是否使用自定义颜色”。
	PROFILE_FIELD_COLORS = 1u << 4,
	PROFILE_FIELD_FLAG = 1u << 5,
	PROFILE_FIELD_EMOTE = 1u << 6,
	PROFILE_FIELD_ALL = PROFILE_FIELD_NAME | PROFILE_FIELD_CLAN | PROFILE_FIELD_CLAN_CLEAR |
		PROFILE_FIELD_SKIN | PROFILE_FIELD_COLORS | PROFILE_FIELD_FLAG | PROFILE_FIELD_EMOTE,
};

constexpr int PROFILE_LABEL_LENGTH = 64;

// 旧配置行 add_profile 用哨兵值表达缺省字段；映射成新的字段位。
inline unsigned ProfileFieldsFromLegacy(int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan)
{
	unsigned Fields = PROFILE_FIELD_NONE;
	if(pName != nullptr && pName[0] != '\0')
		Fields |= PROFILE_FIELD_NAME;
	if(pClan != nullptr && pClan[0] != '\0')
		Fields |= PROFILE_FIELD_CLAN;
	if(pSkinName != nullptr && pSkinName[0] != '\0')
		Fields |= PROFILE_FIELD_SKIN;
	if(BodyColor >= 0 && FeetColor >= 0)
		Fields |= PROFILE_FIELD_COLORS;
	if(CountryFlag != -2)
		Fields |= PROFILE_FIELD_FLAG;
	if(Emote >= 0)
		Fields |= PROFILE_FIELD_EMOTE;
	return Fields;
}

class CProfile
{
public:
	unsigned m_Fields = PROFILE_FIELD_NONE;
	bool m_UseCustomColors = false;
	int m_BodyColor = -1;
	int m_FeetColor = -1;
	int m_CountryFlag = -2;
	int m_Emote = -1;
	char m_SkinName[24] = "";
	char m_Name[MAX_NAME_LENGTH] = "";
	char m_Clan[MAX_CLAN_LENGTH] = "";
	char m_Label[PROFILE_LABEL_LENGTH] = "";

	CProfile() = default;
	// 旧签名：按哨兵值推断字段，保留给 add_profile 控制台命令与旧配置。
	CProfile(int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan, const char *pLabel = "");
	CProfile(unsigned Fields, bool UseCustomColors, int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan, const char *pLabel);

	bool Has(unsigned int Field) const { return (m_Fields & Field) != 0; }
	void Set(unsigned int Field, bool Enabled)
	{
		if(Enabled)
			m_Fields |= Field;
		else
			m_Fields &= ~Field;
	}
	bool HasSkinAtom() const { return Has(PROFILE_FIELD_SKIN) || Has(PROFILE_FIELD_COLORS); }
	const char *AppliedClan() const { return Has(PROFILE_FIELD_CLAN_CLEAR) ? "" : Has(PROFILE_FIELD_CLAN) ? m_Clan :
														nullptr; }
	const char *AppliedSkin() const { return Has(PROFILE_FIELD_SKIN) ? (m_SkinName[0] ? m_SkinName : "default") : nullptr; }
	void SetClanClear(bool Clear)
	{
		Set(PROFILE_FIELD_CLAN_CLEAR, Clear);
		if(Clear)
			Set(PROFILE_FIELD_CLAN, false);
	}
};

inline const char *ProfileDisplayTitle(const CProfile &Profile, const char *pFallback)
{
	if(Profile.m_Label[0] != '\0')
		return Profile.m_Label;
	return Profile.Has(PROFILE_FIELD_NAME) && Profile.m_Name[0] != '\0' ? Profile.m_Name : pFallback;
}

enum class EProfileAtom : int
{
	NAME = 0,
	CLAN,
	SKIN,
	FLAG,
	EMOTE,
};

// 原子开关只表达“应用 / 不应用”，绝不从当前 Tee 抓值回填。
// 空字段在应用时会被跳过，因此反复开关不会把身份内容改成当前外观。
inline void SetProfileAtomEnabled(CProfile &Profile, const EProfileAtom Atom, const bool Enabled)
{
	switch(Atom)
	{
	case EProfileAtom::NAME:
		Profile.Set(PROFILE_FIELD_NAME, Enabled);
		break;
	case EProfileAtom::CLAN:
		Profile.Set(PROFILE_FIELD_CLAN, Enabled);
		if(!Enabled)
			Profile.SetClanClear(false);
		break;
	case EProfileAtom::SKIN:
		if(Enabled)
		{
			Profile.Set(PROFILE_FIELD_SKIN, true);
			// 配色是皮肤原子的内部配置：仅当身份确实保存过皮肤或配色时
			// 才一起恢复，避免空身份打开皮肤开关就顺带覆盖当前配色。
			if(Profile.m_SkinName[0] != '\0' || (Profile.m_BodyColor >= 0 && Profile.m_FeetColor >= 0))
				Profile.Set(PROFILE_FIELD_COLORS, true);
		}
		else
		{
			Profile.Set(PROFILE_FIELD_SKIN, false);
			Profile.Set(PROFILE_FIELD_COLORS, false);
		}
		break;
	case EProfileAtom::FLAG:
		Profile.Set(PROFILE_FIELD_FLAG, Enabled);
		break;
	case EProfileAtom::EMOTE:
		Profile.Set(PROFILE_FIELD_EMOTE, Enabled);
		break;
	}
}

class CSkinProfiles : public CComponent
{
	static void ConAddProfile(IConsole::IResult *pResult, void *pUserData);
	static void ConAddProfileAtomic(IConsole::IResult *pResult, void *pUserData);
	static void ConProfileClan(IConsole::IResult *pResult, void *pUserData);
	static void ConProfileQueue(IConsole::IResult *pResult, void *pUserData);

	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);

	bool m_ProfileClansInitialized = false;
	std::vector<std::string> m_vProfileClans;

public:
	std::vector<CProfile> m_Profiles;
	const std::vector<std::string> &ProfileClans();
	void AddProfileClan(const char *pClan);
	void RemoveProfileClan(size_t Index);
	void AddProfile(const CProfile &Profile);
	void AddProfile(int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan);
	void ApplyProfile(int Dummy, const CProfile &Profile);

	int Sizeof() const override { return sizeof(*this); }

	void OnConsoleInit() override;
};
#endif
