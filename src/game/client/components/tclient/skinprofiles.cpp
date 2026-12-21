#include "skinprofiles.h"

#include <engine/config.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

static void CopyProfileText(char *pDst, const char *pSrc, int Size)
{
	str_copy(pDst, pSrc != nullptr ? pSrc : "", Size);
	// 用空格替换会破坏单行配置的控制字符，保留制表符。
	for(char *pChar = pDst; *pChar; ++pChar)
	{
		if(static_cast<unsigned char>(*pChar) < ' ' && *pChar != '\t')
			*pChar = ' ';
	}
}

CProfile::CProfile(int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan, const char *pLabel) :
	CProfile(ProfileFieldsFromLegacy(BodyColor, FeetColor, CountryFlag, Emote, pSkinName, pName, pClan),
		BodyColor >= 0 && FeetColor >= 0,
		BodyColor,
		FeetColor,
		CountryFlag,
		Emote,
		pSkinName,
		pName,
		pClan,
		pLabel)
{
}

CProfile::CProfile(unsigned Fields, bool UseCustomColors, int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan, const char *pLabel) :
	m_Fields(Fields & PROFILE_FIELD_ALL),
	m_UseCustomColors(UseCustomColors),
	m_BodyColor(BodyColor),
	m_FeetColor(FeetColor),
	m_CountryFlag(CountryFlag),
	m_Emote(Emote)
{
	CopyProfileText(m_SkinName, pSkinName, sizeof(m_SkinName));
	CopyProfileText(m_Name, pName, sizeof(m_Name));
	CopyProfileText(m_Clan, pClan, sizeof(m_Clan));
	CopyProfileText(m_Label, pLabel, sizeof(m_Label));
}

void CSkinProfiles::OnConsoleInit()
{
	IConfigManager *pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	if(pConfigManager)
		pConfigManager->RegisterCallback(ConfigSaveCallback, this, ConfigDomain::TCLIENTPROFILES);

	Console()->Register("add_profile", "i[body] i[feet] i[flag] i[emote] s[skin] s[name] s[clan]", CFGFLAG_CLIENT, ConAddProfile, this, "Add a profile");
	Console()->Register("add_profile_atomic", "i[fields] i[custom_colors] i[body] i[feet] i[flag] i[emote] s[label] s[skin] s[name] s[clan]", CFGFLAG_CLIENT, ConAddProfileAtomic, this, "Add an atomic profile");
	Console()->Register("qm_profile_queue", "i[index]", CFGFLAG_CLIENT, ConProfileQueue, this, "Apply a saved profile by 1-based index to the current tee");
	Console()->Register("qm_profile_clan", "?s[clan]", CFGFLAG_CLIENT, ConProfileClan, this, "Load an identity clan list entry");
}

void CSkinProfiles::ConProfileClan(IConsole::IResult *pResult, void *pUserData)
{
	auto *pSelf = static_cast<CSkinProfiles *>(pUserData);
	pSelf->m_ProfileClansInitialized = true;
	if(pResult->NumArguments() > 0)
		pSelf->AddProfileClan(pResult->GetString(0));
}

const std::vector<std::string> &CSkinProfiles::ProfileClans()
{
	if(!m_ProfileClansInitialized)
	{
		m_ProfileClansInitialized = true;
		AddProfileClan(g_Config.m_PlayerClan);
		AddProfileClan(g_Config.m_ClDummyClan);
		for(const CProfile &Profile : m_Profiles)
			if(Profile.Has(PROFILE_FIELD_CLAN) && !Profile.Has(PROFILE_FIELD_CLAN_CLEAR))
				AddProfileClan(Profile.m_Clan);
	}
	return m_vProfileClans;
}

void CSkinProfiles::AddProfileClan(const char *pClan)
{
	char aClan[MAX_CLAN_LENGTH];
	CopyProfileText(aClan, pClan, sizeof(aClan));
	if(aClan[0] == '\0')
		return;
	if(std::find(m_vProfileClans.begin(), m_vProfileClans.end(), aClan) != m_vProfileClans.end())
		return;
	m_vProfileClans.emplace_back(aClan);
}

void CSkinProfiles::RemoveProfileClan(size_t Index)
{
	if(Index < m_vProfileClans.size())
		m_vProfileClans.erase(m_vProfileClans.begin() + Index);
}

void CSkinProfiles::ConAddProfile(IConsole::IResult *pResult, void *pUserData)
{
	CSkinProfiles *pSelf = (CSkinProfiles *)pUserData;
	pSelf->AddProfile(pResult->GetInteger(0), pResult->GetInteger(1), pResult->GetInteger(2), pResult->GetInteger(3), pResult->GetString(4), pResult->GetString(5), pResult->GetString(6));
}

void CSkinProfiles::ConAddProfileAtomic(IConsole::IResult *pResult, void *pUserData)
{
	CSkinProfiles *pSelf = (CSkinProfiles *)pUserData;
	const unsigned Fields = (unsigned)pResult->GetInteger(0);
	// 参数顺序：fields custom_colors body feet flag emote label skin name clan。
	CProfile Profile(
		Fields,
		pResult->GetInteger(1) != 0,
		pResult->GetInteger(2),
		pResult->GetInteger(3),
		pResult->GetInteger(4),
		pResult->GetInteger(5),
		pResult->GetString(7),
		pResult->GetString(8),
		pResult->GetString(9),
		pResult->GetString(6));
	pSelf->AddProfile(Profile);
}

void CSkinProfiles::ConProfileQueue(IConsole::IResult *pResult, void *pUserData)
{
	CSkinProfiles *pSelf = (CSkinProfiles *)pUserData;
	const int ProfileCount = (int)pSelf->m_Profiles.size();
	if(ProfileCount <= 0)
	{
		pSelf->GameClient()->Echo(Localize("No saved profiles available yet. Save one first."));
		return;
	}

	const int OneBasedIndex = pResult->GetInteger(0);
	if(OneBasedIndex <= 0 || OneBasedIndex > ProfileCount)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), Localize("qm_profile_queue: index must be between 1 and %d"), ProfileCount);
		pSelf->GameClient()->Echo(aBuf);
		return;
	}

	int Dummy = g_Config.m_ClDummy != 0 ? 1 : 0;
	if(Dummy == 1 && !pSelf->Client()->DummyConnected())
		Dummy = 0;

	pSelf->ApplyProfile(Dummy, pSelf->m_Profiles[OneBasedIndex - 1]);
}

void CSkinProfiles::AddProfile(const CProfile &Profile)
{
	m_Profiles.push_back(Profile);
}

void CSkinProfiles::AddProfile(int BodyColor, int FeetColor, int CountryFlag, int Emote, const char *pSkinName, const char *pName, const char *pClan)
{
	AddProfile(CProfile(BodyColor, FeetColor, CountryFlag, Emote, pSkinName, pName, pClan));
}

namespace
{
	bool ValidProfileColor(int Color)
	{
		return Color >= 0 && Color <= 0xFFFFFF;
	}
}

void CSkinProfiles::ApplyProfile(int Dummy, const CProfile &Profile)
{
	if(const char *pSkin = Profile.AppliedSkin())
		str_copy(Dummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin, pSkin);
	if(Profile.Has(PROFILE_FIELD_COLORS))
	{
		const bool CustomColors = Profile.m_UseCustomColors && ValidProfileColor(Profile.m_BodyColor) && ValidProfileColor(Profile.m_FeetColor);
		(Dummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor) = CustomColors ? 1 : 0;
		if(CustomColors)
		{
			(Dummy ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody) = Profile.m_BodyColor;
			(Dummy ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet) = Profile.m_FeetColor;
		}
	}
	if(Profile.Has(PROFILE_FIELD_EMOTE) && Profile.m_Emote >= EMOTE_NORMAL && Profile.m_Emote < NUM_EMOTES)
	{
		(Dummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes) = Profile.m_Emote;
		// 默认眼睛只在进服时读取；应用身份时顺带发送 /emote，让当前 Tee 立即切换。
		if(GameClient()->ClientStateOnline())
			GameClient()->m_Emoticon.EyeEmote(Profile.m_Emote, Dummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN);
	}
	if(Profile.Has(PROFILE_FIELD_NAME) && Profile.m_Name[0] != '\0')
		str_copy(Dummy ? g_Config.m_ClDummyName : g_Config.m_PlayerName, Profile.m_Name); // TODO m_ClPlayerName
	if(const char *pClan = Profile.AppliedClan())
		str_copy(Dummy ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan, pClan);
	if(Profile.Has(PROFILE_FIELD_FLAG) && Profile.m_CountryFlag >= -999 && Profile.m_CountryFlag <= 999)
		(Dummy ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry) = Profile.m_CountryFlag;
	GameClient()->m_Skins.m_SkinList.ForceRefresh(); // Prevent segfault
	if(Dummy)
		GameClient()->SendDummyInfo(false);
	else
		GameClient()->SendInfo(false);
}

void CSkinProfiles::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	CSkinProfiles *pThis = (CSkinProfiles *)pUserData;
	if(pThis->m_ProfileClansInitialized)
	{
		pConfigManager->WriteLine("qm_profile_clan", ConfigDomain::TCLIENTPROFILES);
		for(const std::string &Clan : pThis->m_vProfileClans)
		{
			const std::string Line = "qm_profile_clan " + qm_bind_editor::QuoteArgument(Clan);
			pConfigManager->WriteLine(Line.c_str(), ConfigDomain::TCLIENTPROFILES);
		}
	}
	for(const CProfile &Profile : pThis->m_Profiles)
	{
		char aPrefix[128];
		str_format(aPrefix, sizeof(aPrefix), "add_profile_atomic %u %d %d %d %d %d",
			Profile.m_Fields, Profile.m_UseCustomColors ? 1 : 0, Profile.m_BodyColor,
			Profile.m_FeetColor, Profile.m_CountryFlag, Profile.m_Emote);
		std::string Line = aPrefix;
		for(const char *pValue : {Profile.m_Label, Profile.m_SkinName, Profile.m_Name, Profile.m_Clan})
		{
			Line += ' ';
			Line += qm_bind_editor::QuoteArgument(pValue);
		}
		pConfigManager->WriteLine(Line.c_str(), ConfigDomain::TCLIENTPROFILES);
	}
}
