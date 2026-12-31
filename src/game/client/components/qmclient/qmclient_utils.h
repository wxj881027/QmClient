// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QMCLIENT_UTILS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QMCLIENT_UTILS_H

#include "qm_title_appearance.h"
#include "sponsor_chat_style.h"

#include <base/color.h>
#include <base/str.h>

#include <engine/shared/client_brand.h>
#include <engine/shared/protocol.h>
#include <engine/shared/qm_storage_layout.h>

#include <game/client/QmUi/UiTokens.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class IStorage;
typedef struct _json_value json_value;

inline constexpr const char *QMCLIENT_LIFECYCLE_MARKER_FILE = qm_storage::LIFECYCLE_MARKER_FILE;
inline constexpr unsigned QMCLIENT_LIFECYCLE_MARKER_MAX_BYTES = 383;
inline constexpr const char *QMCLIENT_NEWS_DRAFT_FILE = qm_storage::NEWS_DRAFT_FILE;
inline constexpr std::size_t QMCLIENT_NEWS_MAX_BYTES = 64 * 1024;

// 返回是否有待恢复标记。标记内容不可用时，两个时间都为 0。
bool QmReadLifecycleMarker(IStorage &Storage, int64_t &OutStartedAt, int64_t &OutLastSeenAt) noexcept;
// 调用方串行提交标记。提交失败时保留上次完整写入的文件。
bool QmWriteLifecycleMarker(IStorage &Storage, const char *pContent) noexcept;
bool QmLoadNewsDraft(IStorage &Storage, std::string &Output) noexcept;

// 地址标准化失败或分配失败返回空串。
std::string NormalizeQmServerAddress(const char *pServerAddress);

struct SQmTitlePresence
{
	int m_PlayerId = -1;
	std::string m_PlayerName;
	std::string m_Title;
	std::string m_Style;
	int64_t m_RemainingSeconds = 0;
	EQmSponsorChatStyle m_ChatStyle = EQmSponsorChatStyle::NONE;
	SQmTitleAppearance m_Appearance;
};

struct SQmTitlePresenceParseResult
{
	bool m_Parsed = false;
	int64_t m_ServerTime = 0;
	std::vector<SQmTitlePresence> m_vPresences;
};

// 成功空快照与解析失败分开；失败不发布时间或部分记录。
bool ParseQmTitlePresencesJson(const json_value *pRoot, const char *pServerAddress, SQmTitlePresenceParseResult &OutResult);
bool IsValidQmTitle(const char *pTitle);
// 缺字段兼容旧服务；不完整或非法的新外观整体回退，避免半份资料。
class CJsonWriter;
bool ParseQmTitleAppearance(const json_value *pValue, SQmTitleAppearance &Out, bool *pTextStyleSupported = nullptr, bool *pExtendedSupported = nullptr);
void WriteQmTitleAppearance(CJsonWriter &Writer, const SQmTitleAppearance &Appearance, bool TextStyleSupported, bool ExtendedSupported);

// 后端使用该标记表示包含多服分布的全局 USERS 快照。
inline constexpr const char *QMCLIENT_REALTIME_USERS_GLOBAL = "users";

// 全局快照可在菜单态使用，定向快照必须匹配当前服务器。
bool IsQmClientUsersSnapshotForContext(const json_value *pRoot, const char *pCurrentServerAddress);

struct SQmClientServerDistribution
{
	std::string m_ServerAddress;
	int m_UserCount = 0;
	int m_DummyCount = 0;
};

struct SQmClientRecognitionMark
{
	std::string m_Name;
	bool m_FootParticlesEnabled = false;
	bool m_RemoteParticlesEnabled = false;
	bool m_VoiceSupported = false;
	EClientBrand m_ClientBrand = EClientBrand::QM;
	std::string m_Qid;
};

class CQmClientBrandLookup
{
	// 只索引槽位。哈希冲突和重名都沿链逐个核对，不保存玩家对象指针。
	struct SNameIndex
	{
		std::array<int, MAX_CLIENTS * 2> m_aFirst;
		int m_aNext[MAX_CLIENTS] = {};

		SNameIndex() { Clear(); }
		void Clear() { m_aFirst.fill(-1); }
		size_t Bucket(const char *pName) const { return str_quickhash(pName) % m_aFirst.size(); }
		void Insert(int Id, const char *pName);
	};

	SNameIndex m_Server;
	char m_aaServerNames[MAX_CLIENTS][MAX_NAME_LENGTH] = {};
	EClientBrand m_aServerBrands[MAX_CLIENTS] = {};

	int64_t m_aSyncUntil[MAX_CLIENTS] = {};
	EClientBrand m_aSyncBrands[MAX_CLIENTS] = {};
	int64_t m_LastSyncExpiry = 0;
	mutable SNameIndex m_Sync;
	mutable bool m_SyncReady = false;

public:
	void SetServerBrands(const char (&aaNames)[MAX_CLIENTS][MAX_NAME_LENGTH], const EClientBrand (&aBrands)[MAX_CLIENTS], int Count);
	void ClearServerBrands() { m_Server.Clear(); }
	void ClearSyncMarks();
	bool MarkSyncClient(int ClientId, int64_t ExpireTick, EClientBrand Brand);
	bool IsRecognized(int ClientId, int64_t Now) const;
	void InvalidateNames() { m_SyncReady = false; }

	template<typename TClient, size_t NumLocalIds>
	EClientBrand Find(const char *pName, const TClient (&aClients)[MAX_CLIENTS], const int (&aLocalIds)[NumLocalIds], int64_t Now) const
	{
		if(!pName || !pName[0])
			return EClientBrand::NONE;

		const size_t Bucket = m_Server.Bucket(pName);
		for(int Id = m_Server.m_aFirst[Bucket]; Id >= 0; Id = m_Server.m_aNext[Id])
		{
			if(str_comp(m_aaServerNames[Id], pName) == 0)
				return m_aServerBrands[Id];
		}

		if(m_LastSyncExpiry > Now)
		{
			if(!m_SyncReady)
			{
				m_Sync.Clear();
				// 快照或同步名单变化后首次使用时才读玩家名。逆序头插使重名时小编号优先。
				for(int Id = MAX_CLIENTS - 1; Id >= 0; --Id)
				{
					if(m_aSyncUntil[Id] > Now && aClients[Id].m_Active)
						m_Sync.Insert(Id, aClients[Id].m_aName);
				}
				m_SyncReady = true;
			}
			for(int Id = m_Sync.m_aFirst[Bucket]; Id >= 0; Id = m_Sync.m_aNext[Id])
			{
				if(m_aSyncUntil[Id] > Now && aClients[Id].m_Active && str_comp(aClients[Id].m_aName, pName) == 0)
					return m_aSyncBrands[Id];
			}
		}

		for(int Id : aLocalIds)
		{
			if(Id >= 0 && Id < MAX_CLIENTS && aClients[Id].m_Active && str_comp(aClients[Id].m_aName, pName) == 0)
				return EClientBrand::QM;
		}
		return EClientBrand::NONE;
	}
};

struct SQmClientUsersParseResult
{
	bool m_Parsed = false;
	std::vector<SQmClientServerDistribution> m_vServerDistribution;
	std::vector<SQmClientRecognitionMark> m_vLocalServerMarks;
	int m_OnlineUserCount = 0;
	int m_OnlineDummyCount = 0;
	// 同源续租和仅含玩家的增量不再重发服务器数组，计数与本服身份仍按本次消息更新。
	bool m_KeepPublishedServers = false;
};

bool ParseQmClientUsersJson(const json_value *pRoot, const char *pServerAddress, SQmClientUsersParseResult &OutResult);

// 展示沿用最近一次有效分布；租约到期只标记需要同步，不清空列表与计数。
struct SQmClientDistributionSnapshot
{
	std::vector<SQmClientServerDistribution> m_vServers;
	int m_OnlineUserCount = 0;
	int m_OnlineDummyCount = 0;
	int64_t m_ExpireTick = 0;

	bool Apply(SQmClientUsersParseResult &Result, int64_t ExpireTick);
	bool IsStale(int64_t NowTick) const { return m_ExpireTick > 0 && NowTick >= m_ExpireTick; }
};

enum class EQmDeveloperBadgeStyle
{
	BLACK,
	RAINBOW,
};

struct SQmDeveloperPresence
{
	std::string m_DeveloperId;
	std::string m_ServerAddress;
	int m_PlayerId = -1;
	std::string m_PlayerName;
	bool m_Dummy = false;
	int64_t m_IssuedAt = 0;
	int64_t m_ExpiresAt = 0;
	int m_StyleBucket = 0;
};

struct SQmDeveloperPresenceParseResult
{
	bool m_Parsed = false;
	int64_t m_ServerTime = 0;
	std::vector<SQmDeveloperPresence> m_vPresences;
};

bool ParseQmDeveloperPresencesJson(const json_value *pRoot, const char *pServerAddress, SQmDeveloperPresenceParseResult &OutResult);
const SQmDeveloperPresence *FindQmDeveloperPresence(const std::vector<SQmDeveloperPresence> &vPresences, const char *pServerAddress, int PlayerId, const char *pPlayerName, int64_t Now);
EQmDeveloperBadgeStyle QmDeveloperBadgeStyleFromBucket(int StyleBucket);
bool ShouldShowQmDeveloperBadge(bool Authenticated, bool ShowName, bool HideIdentity);
bool IsQmDeveloperMarkCurrent(bool Active, const char *pMarkedName, const char *pCurrentName, int64_t ExpireTick, int64_t NowTick);

// [] 内头衔的本地配色方式。默认档保持既有表现：聊天沿用玩家名色，名牌沿用服务器下发的彩虹样式。
enum class EQmTitleColorMode
{
	FOLLOW_SERVER = 0,
	SINGLE = 1,
	RAINBOW = 2,
};

struct SQmTitleColorStyle
{
	EQmTitleColorMode m_Mode = EQmTitleColorMode::FOLLOW_SERVER;
	// 最终是否按彩虹渲染：彩虹档恒为 true；跟随服务器档取决于服务器样式。
	bool m_Rainbow = false;
	// 单色档的填充色，透明度已并入；跟随服务器档不使用该字段。
	ColorRGBA m_Color = ui_token::color::NEUTRAL_WHITE;
	// 本地配置的透明度，仅单色/彩虹档生效。
	float m_Alpha = 1.0f;

	bool operator==(const SQmTitleColorStyle &Other) const
	{
		return m_Mode == Other.m_Mode && m_Rainbow == Other.m_Rainbow && m_Color == Other.m_Color && m_Alpha == Other.m_Alpha;
	}
	bool operator!=(const SQmTitleColorStyle &Other) const { return !(*this == Other); }
};

SQmTitleColorStyle ResolveQmTitleColorStyle(int Mode, unsigned int PackedColor, int Opacity, bool ServerRainbow);
ColorRGBA QmTitleRainbowColor(int CharIndex, int CharCount, float Alpha);

// 与 qm_title_opacity 的配置默认值保持一致，供设置页重置按钮使用。
inline constexpr int QM_TITLE_OPACITY_DEFAULT = 100;

#endif
