// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "qmclient_utils.h"

#include "bounded_file_reader.h"
#include "qm_json_fields.h"
#include "qm_presence_prepare.h"

#include <base/mem.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/protocol.h>
#include <engine/storage.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace
{
	// 彩虹档的饱和度与明度：与既有名牌彩虹（以及开发者彩虹）保持同一观感。
	constexpr float QM_TITLE_RAINBOW_SATURATION = 0.8f;
	constexpr float QM_TITLE_RAINBOW_LIGHTNESS = 0.65f;

	int ParseLifecycleMarkerTime(std::string_view Value)
	{
		if(Value.ends_with('\r'))
			Value.remove_suffix(1);
		// 恢复上报使用 int 范围内的时间戳。
		int Timestamp = 0;
		const char *pEnd = Value.data() + Value.size();
		const auto [pAfter, Error] = std::from_chars(Value.data(), pEnd, Timestamp);
		if(Error != std::errc{} || pAfter != pEnd || Timestamp < 0)
			return 0;
		return Timestamp;
	}

	bool JsonReadBoolean(const json_value *pValue, bool &OutValue)
	{
		if(!pValue)
			return false;

		if(pValue->type == json_boolean)
		{
			OutValue = json_boolean_get(pValue) != 0;
			return true;
		}
		if(pValue->type == json_integer)
		{
			OutValue = pValue->u.integer != 0;
			return true;
		}
		if(pValue->type == json_double)
		{
			OutValue = pValue->u.dbl != 0.0;
			return true;
		}
		return false;
	}
	bool JsonReadInteger(const json_value *pValue, int64_t &OutValue)
	{
		if(!pValue || pValue->type != json_integer)
			return false;
		OutValue = pValue->u.integer;
		return true;
	}
	bool IsDeveloperPresenceValidAt(const SQmDeveloperPresence &Presence, int64_t Now)
	{
		return !Presence.m_DeveloperId.empty() &&
		       !Presence.m_ServerAddress.empty() &&
		       Presence.m_PlayerId >= 0 && Presence.m_PlayerId < MAX_CLIENTS &&
		       !Presence.m_PlayerName.empty() &&
		       Presence.m_IssuedAt <= Now && Now < Presence.m_ExpiresAt &&
		       Presence.m_StyleBucket >= 0 && Presence.m_StyleBucket < 100;
	}
	EClientBrand JsonReadClientBrand(const json_value *pEntry)
	{
		const json_value *pClientType = qm_json::Field(pEntry, "client_type");
		if(pClientType == &json_value_none)
			pClientType = qm_json::Field(pEntry, "type");
		if(!qm_json::Text(pClientType))
			return EClientBrand::QM;

		const char *pType = pClientType->u.string.ptr;
		if(str_comp_nocase(pType, "arg") == 0 || str_comp_nocase(pType, "arghena") == 0)
			return EClientBrand::ARG;
		if(str_comp_nocase(pType, "qm") == 0 || str_comp_nocase(pType, "qmclient") == 0 || str_comp_nocase(pType, "q1meng") == 0)
			return EClientBrand::QM;
		return EClientBrand::QM;
	}
} // namespace

bool QmReadLifecycleMarker(IStorage &Storage, int64_t &OutStartedAt, int64_t &OutLastSeenAt) noexcept
try
{
	OutStartedAt = 0;
	OutLastSeenAt = 0;
	void *pData = nullptr;
	unsigned Size = 0;
	const auto Result = Storage.ReadFileCheckedBounded(QMCLIENT_LIFECYCLE_MARKER_FILE, IStorage::TYPE_SAVE, &pData, &Size, QMCLIENT_LIFECYCLE_MARKER_MAX_BYTES);
	const std::unique_ptr<void, decltype(&free)> Data(pData, free);
	if(Result == IStorage::EReadFileResult::NOT_FOUND)
		return false;
	if(Result != IStorage::EReadFileResult::SUCCESS || !Data || Size > QMCLIENT_LIFECYCLE_MARKER_MAX_BYTES)
	{
		// 标记仍在时，沿用旧空标记的恢复路径。
		return Storage.FileExists(QMCLIENT_LIFECYCLE_MARKER_FILE, IStorage::TYPE_SAVE);
	}

	std::string_view Content(static_cast<const char *>(Data.get()), Size);
	if(mem_has_null(Content.data(), Content.size()))
		return true;

	constexpr std::string_view STARTED_AT = "started_at=";
	constexpr std::string_view LAST_SEEN_AT = "last_seen_at=";
	while(!Content.empty())
	{
		const size_t LineEnd = Content.find('\n');
		const std::string_view Line = Content.substr(0, LineEnd);
		if(Line.starts_with(STARTED_AT))
			OutStartedAt = ParseLifecycleMarkerTime(Line.substr(STARTED_AT.size()));
		else if(Line.starts_with(LAST_SEEN_AT))
			OutLastSeenAt = ParseLifecycleMarkerTime(Line.substr(LAST_SEEN_AT.size()));
		if(LineEnd == std::string_view::npos)
			break;
		Content.remove_prefix(LineEnd + 1);
	}
	return true;
}
catch(...)
{
	return false;
}

bool QmWriteLifecycleMarker(IStorage &Storage, const char *pContent) noexcept
try
{
	const size_t Size = str_length(pContent);
	if(Size > QMCLIENT_LIFECYCLE_MARKER_MAX_BYTES)
		return false;
	char aTemporary[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTemporary, sizeof(aTemporary), QMCLIENT_LIFECYCLE_MARKER_FILE);
	qm_storage::EnsureFolder(&Storage, qm_storage::RUNTIME_DIR);
	IOHANDLE File = Storage.OpenFile(aTemporary, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
	if(!File)
	{
		// 原候选路径被占用时，写入独占的备用文件。
		static std::atomic<unsigned> s_NextCandidate{0};
		str_format(aTemporary, sizeof(aTemporary), "%s.%d.%u.tmp", QMCLIENT_LIFECYCLE_MARKER_FILE, pid(), s_NextCandidate.fetch_add(1, std::memory_order_relaxed));
		File = Storage.OpenFile(aTemporary, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
	}
	if(!File)
		return false;

	const bool Complete = io_write(File, pContent, static_cast<unsigned>(Size)) == Size && io_sync(File) == 0 && io_error(File) == 0;
	const bool Closed = io_close(File) == 0;
	try
	{
		if(Complete && Closed && Storage.RenameFile(aTemporary, QMCLIENT_LIFECYCLE_MARKER_FILE, IStorage::TYPE_SAVE, false))
			return true;
	}
	catch(...)
	{
		// 目录替换失败时仍尝试清理候选文件。
	}
	Storage.RemoveFile(aTemporary, IStorage::TYPE_SAVE);
	return false;
}
catch(...)
{
	return false;
}

bool QmLoadNewsDraft(IStorage &Storage, std::string &Output) noexcept
try
{
	Output.clear();
	CQmCheckedFileData Data;
	if(!Data.Read(Storage, QMCLIENT_NEWS_DRAFT_FILE, IStorage::TYPE_SAVE, QMCLIENT_NEWS_MAX_BYTES))
		return false;
	const char *pText = static_cast<const char *>(Data.Data());
	if(mem_has_null(pText, Data.Size()) || !str_utf8_check(pText))
		return false;
	Output.assign(pText, Data.Size());
	return true;
}
catch(...)
{
	return false;
}

std::string NormalizeQmServerAddress(const char *pServerAddress)
{
	try
	{
		std::string_view Input = pServerAddress ? pServerAddress : "";
		while(!Input.empty() && std::isspace(static_cast<unsigned char>(Input.front())))
			Input.remove_prefix(1);
		while(!Input.empty() && std::isspace(static_cast<unsigned char>(Input.back())))
			Input.remove_suffix(1);
		std::string Address(Input);
		std::transform(Address.begin(), Address.end(), Address.begin(), [](unsigned char Character) { return (char)std::tolower(Character); });
		const size_t Scheme = Address.find("://");
		if(Scheme != std::string::npos)
			Address.erase(0, Scheme + 3);
		while(!Address.empty() && Address.back() == '/')
			Address.pop_back();
		if(Address.empty())
			return {};
		std::string Host = Address;
		std::string Port;
		if(Address.front() == '[')
		{
			const size_t Close = Address.find(']');
			if(Close == std::string::npos)
				return {};
			Host = Address.substr(1, Close - 1);
			if(Close + 1 < Address.size() && Address[Close + 1] == ':')
				Port = Address.substr(Close + 2);
		}
		else if(std::count(Address.begin(), Address.end(), ':') == 1)
		{
			const size_t Separator = Address.rfind(':');
			Host = Address.substr(0, Separator);
			Port = Address.substr(Separator + 1);
		}
		while(!Host.empty() && Host.back() == '.')
			Host.pop_back();
		if(Host.empty() || (!Port.empty() && !std::all_of(Port.begin(), Port.end(), [](unsigned char Character) { return std::isdigit(Character) != 0; })))
			return {};
		if(!Port.empty())
		{
			try
			{
				const unsigned long NumericPort = std::stoul(Port);
				if(NumericPort < 1 || NumericPort > 65535)
					return {};
				Port = std::to_string(NumericPort);
			}
			catch(...)
			{
				return {};
			}
		}
		return Host.find(':') != std::string::npos ? "[" + Host + "]" + (Port.empty() ? "" : ":" + Port) : Host + (Port.empty() ? "" : ":" + Port);
	}
	catch(const std::bad_alloc &)
	{
		return {};
	}
}

bool SQmClientDistributionSnapshot::Apply(SQmClientUsersParseResult &Result, int64_t ExpireTick)
{
	if(!Result.m_Parsed)
		return false;
	if(!Result.m_KeepPublishedServers)
		m_vServers = std::move(Result.m_vServerDistribution);
	m_OnlineUserCount = Result.m_OnlineUserCount;
	m_OnlineDummyCount = Result.m_OnlineDummyCount;
	m_ExpireTick = ExpireTick;
	return true;
}

bool IsQmClientUsersSnapshotForContext(const json_value *pRoot, const char *pCurrentServerAddress)
{
	if(!pRoot || pRoot->type != json_object)
		return false;

	const json_value *pAddress = qm_json::Field(pRoot, "server_address");
	const json_value *pUsers = qm_json::Field(pRoot, "users");
	if(!qm_json::Text(pAddress) || pUsers->type != json_array)
		return false;

	if(str_comp(pAddress->u.string.ptr, QMCLIENT_REALTIME_USERS_GLOBAL) == 0)
		return true;

	return pCurrentServerAddress != nullptr && pCurrentServerAddress[0] != '\0' &&
	       str_comp(pAddress->u.string.ptr, pCurrentServerAddress) == 0;
}

void CQmClientBrandLookup::SNameIndex::Insert(int Id, const char *pName)
{
	int &First = m_aFirst[Bucket(pName)];
	m_aNext[Id] = First;
	First = Id;
}

void CQmClientBrandLookup::SetServerBrands(const char (&aaNames)[MAX_CLIENTS][MAX_NAME_LENGTH], const EClientBrand (&aBrands)[MAX_CLIENTS], int Count)
{
	if(Count < 0 || Count > MAX_CLIENTS)
		return;

	ClearServerBrands();
	// 解包时已合并同名记录。超长名称截断后仍可能相同，保持原表首项优先。
	for(int Id = Count - 1; Id >= 0; --Id)
	{
		if(aBrands[Id] == EClientBrand::NONE)
			continue;
		str_copy(m_aaServerNames[Id], aaNames[Id]);
		m_aServerBrands[Id] = aBrands[Id];
		m_Server.Insert(Id, m_aaServerNames[Id]);
	}
}

void CQmClientBrandLookup::ClearSyncMarks()
{
	std::fill(std::begin(m_aSyncUntil), std::end(m_aSyncUntil), 0);
	m_LastSyncExpiry = 0;
	m_SyncReady = false;
}

bool CQmClientBrandLookup::MarkSyncClient(int ClientId, int64_t ExpireTick, EClientBrand Brand)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || ExpireTick <= 0)
		return false;

	m_aSyncUntil[ClientId] = std::max(m_aSyncUntil[ClientId], ExpireTick);
	m_aSyncBrands[ClientId] = Brand == EClientBrand::NONE ? EClientBrand::QM : Brand;
	m_LastSyncExpiry = std::max(m_LastSyncExpiry, ExpireTick);
	m_SyncReady = false;
	return true;
}

bool CQmClientBrandLookup::IsRecognized(int ClientId, int64_t Now) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aSyncUntil[ClientId] > Now;
}

bool ParseQmClientUsersJson(const json_value *pRoot, const char *pServerAddress, SQmClientUsersParseResult &OutResult)
{
	OutResult = SQmClientUsersParseResult();
	if(!pRoot)
		return false;

	const json_value *pUsers = pRoot;
	if(pUsers->type == json_object)
	{
		const json_value *pUsersField = qm_json::Field(pUsers, "users");
		if(pUsersField != &json_value_none)
			pUsers = pUsersField;
	}

	if(pUsers->type != json_array)
		return false;

	OutResult.m_Parsed = true;
	std::unordered_map<std::string, size_t> ServerIndexByAddress;
	ServerIndexByAddress.reserve(pUsers->u.array.length);
	OutResult.m_vServerDistribution.reserve(pUsers->u.array.length);

	const char *pLocalServerAddress = pServerAddress ? pServerAddress : "";
	for(unsigned Index = 0; Index < pUsers->u.array.length; ++Index)
	{
		const json_value *pEntry = pUsers->u.array.values[Index];
		if(!pEntry || pEntry->type != json_object)
			continue;

		const json_value *pServerAddressField = qm_json::Field(pEntry, "server_address");
		if(pServerAddressField == &json_value_none)
			pServerAddressField = qm_json::Field(pEntry, "server");
		if(!qm_json::Text(pServerAddressField))
			continue;

		const json_value *pPlayerName = qm_json::Field(pEntry, "player_name");
		if(pPlayerName == &json_value_none)
			pPlayerName = qm_json::Field(pEntry, "name");
		if(!qm_json::Text(pPlayerName, false))
			continue;

		bool Dummy = false;
		const json_value *pDummy = qm_json::Field(pEntry, "dummy");
		if(pDummy != &json_value_none)
			JsonReadBoolean(pDummy, Dummy);

		const std::string ServerAddress(pServerAddressField->u.string.ptr, pServerAddressField->u.string.length);
		const auto ItServer = ServerIndexByAddress.find(ServerAddress);
		if(ItServer == ServerIndexByAddress.end())
		{
			ServerIndexByAddress[ServerAddress] = OutResult.m_vServerDistribution.size();
			OutResult.m_vServerDistribution.push_back({ServerAddress, 0, 0});
		}
		SQmClientServerDistribution &ServerDistribution = OutResult.m_vServerDistribution[ServerIndexByAddress[ServerAddress]];
		if(Dummy)
		{
			++ServerDistribution.m_DummyCount;
			++OutResult.m_OnlineDummyCount;
		}
		else
		{
			++ServerDistribution.m_UserCount;
			++OutResult.m_OnlineUserCount;
		}

		if(str_comp(ServerAddress.c_str(), pLocalServerAddress) != 0)
			continue;

		SQmClientRecognitionMark &Mark = OutResult.m_vLocalServerMarks.emplace_back();
		Mark.m_Name.assign(pPlayerName->u.string.ptr, pPlayerName->u.string.length);
		Mark.m_ClientBrand = JsonReadClientBrand(pEntry);

		const json_value *pQidField = qm_json::Field(pEntry, "qid");
		if(qm_json::Text(pQidField))
			Mark.m_Qid.assign(pQidField->u.string.ptr, pQidField->u.string.length);

		const json_value *pFootParticlesEnabled = qm_json::Field(pEntry, "foot_particles_enabled");
		JsonReadBoolean(pFootParticlesEnabled, Mark.m_FootParticlesEnabled);

		const json_value *pRemoteParticlesEnabled = qm_json::Field(pEntry, "remote_particles_enabled");
		JsonReadBoolean(pRemoteParticlesEnabled, Mark.m_RemoteParticlesEnabled);

		Mark.m_VoiceSupported = true;
		const json_value *pVoiceSupported = qm_json::Field(pEntry, "voice_supported");
		if(pVoiceSupported != &json_value_none)
			JsonReadBoolean(pVoiceSupported, Mark.m_VoiceSupported);
	}

	std::sort(OutResult.m_vServerDistribution.begin(), OutResult.m_vServerDistribution.end(), [](const SQmClientServerDistribution &Left, const SQmClientServerDistribution &Right) {
		if(Left.m_UserCount != Right.m_UserCount)
			return Left.m_UserCount > Right.m_UserCount;
		if(Left.m_DummyCount != Right.m_DummyCount)
			return Left.m_DummyCount > Right.m_DummyCount;
		return str_comp(Left.m_ServerAddress.c_str(), Right.m_ServerAddress.c_str()) < 0;
	});
	return true;
}

bool ParseQmDeveloperPresencesJson(const json_value *pRoot, const char *pServerAddress, SQmDeveloperPresenceParseResult &OutResult)
{
	return TryPrepareQmPresenceResult(OutResult, [&](auto &Candidate) {
		if(!pRoot || pRoot->type != json_object)
			return false;

		int64_t ServerTime;
		if(!JsonReadInteger(qm_json::Field(pRoot, "server_time"), ServerTime) || ServerTime <= 0)
			return false;
		const json_value *pPresences = qm_json::Field(pRoot, "presences");

		if(pPresences->type != json_array)
			return false;

		Candidate.m_Parsed = true;
		Candidate.m_ServerTime = ServerTime;
		const char *pLocalServerAddress = pServerAddress ? pServerAddress : "";
		if(pLocalServerAddress[0] == '\0')
			return true;

		Candidate.m_vPresences.reserve(std::min<size_t>(pPresences->u.array.length, MAX_CLIENTS));
		for(unsigned Index = 0; Index < pPresences->u.array.length; ++Index)
		{
			const json_value *pEntry = pPresences->u.array.values[Index];
			if(!pEntry || pEntry->type != json_object)
				continue;

			const json_value *pDeveloperId = qm_json::Field(pEntry, "developer_id");
			const json_value *pEntryServerAddress = qm_json::Field(pEntry, "server_address");
			const json_value *pPlayerName = qm_json::Field(pEntry, "player_name");
			const json_value *pDummy = qm_json::Field(pEntry, "dummy");
			if(!qm_json::Text(pDeveloperId, false) || !qm_json::Text(pEntryServerAddress, false) || !qm_json::Text(pPlayerName, false) ||
				pDummy == &json_value_none || pDummy->type != json_boolean)
			{
				continue;
			}

			if(!qm_json::TextEquals(pEntryServerAddress, pLocalServerAddress))
				continue;

			int64_t PlayerId;
			int64_t IssuedAt;
			int64_t ExpiresAt;
			int64_t StyleBucket;
			if(!JsonReadInteger(qm_json::Field(pEntry, "player_id"), PlayerId) ||
				!JsonReadInteger(qm_json::Field(pEntry, "issued_at"), IssuedAt) ||
				!JsonReadInteger(qm_json::Field(pEntry, "expires_at"), ExpiresAt) ||
				!JsonReadInteger(qm_json::Field(pEntry, "style_bucket"), StyleBucket) ||
				PlayerId < 0 || PlayerId >= MAX_CLIENTS ||
				StyleBucket < 0 || StyleBucket >= 100)
			{
				continue;
			}

			SQmDeveloperPresence Presence;
			Presence.m_DeveloperId = pDeveloperId->u.string.ptr;
			Presence.m_ServerAddress = pEntryServerAddress->u.string.ptr;
			Presence.m_PlayerId = (int)PlayerId;
			Presence.m_PlayerName = pPlayerName->u.string.ptr;
			Presence.m_Dummy = json_boolean_get(pDummy) != 0;
			Presence.m_IssuedAt = IssuedAt;
			Presence.m_ExpiresAt = ExpiresAt;
			Presence.m_StyleBucket = (int)StyleBucket;
			if(IsDeveloperPresenceValidAt(Presence, ServerTime))
				Candidate.m_vPresences.push_back(std::move(Presence));
		}

		return true;
	});
}

const SQmDeveloperPresence *FindQmDeveloperPresence(const std::vector<SQmDeveloperPresence> &vPresences, const char *pServerAddress, int PlayerId, const char *pPlayerName, int64_t Now)
{
	const char *pExpectedServerAddress = pServerAddress ? pServerAddress : "";
	const char *pExpectedPlayerName = pPlayerName ? pPlayerName : "";
	for(const SQmDeveloperPresence &Presence : vPresences)
	{
		if(IsDeveloperPresenceValidAt(Presence, Now) &&
			Presence.m_PlayerId == PlayerId &&
			Presence.m_ServerAddress == pExpectedServerAddress &&
			Presence.m_PlayerName == pExpectedPlayerName)
		{
			return &Presence;
		}
	}
	return nullptr;
}

EQmDeveloperBadgeStyle QmDeveloperBadgeStyleFromBucket(int StyleBucket)
{
	if(StyleBucket >= 0 && StyleBucket < 20)
		return EQmDeveloperBadgeStyle::RAINBOW;
	return EQmDeveloperBadgeStyle::BLACK;
}

bool ShouldShowQmDeveloperBadge(bool Authenticated, bool ShowName, bool HideIdentity)
{
	return Authenticated && ShowName && !HideIdentity;
}

bool IsQmDeveloperMarkCurrent(bool Active, const char *pMarkedName, const char *pCurrentName, int64_t ExpireTick, int64_t NowTick)
{
	return Active &&
	       pMarkedName && pMarkedName[0] != '\0' &&
	       pCurrentName && str_comp(pMarkedName, pCurrentName) == 0 &&
	       ExpireTick > NowTick;
}

bool IsValidQmTitle(const char *pTitle)
{
	if(!pTitle)
		return false;
	if(!pTitle[0])
		return true;
	// 与中心服 ValidateTitle 的单行规则及首尾空白检查一致。
	const auto IsEdgeSpace = [](int Code) {
		return Code == ' ' || Code == 0x00a0 || Code == 0x1680 || (Code >= 0x2000 && Code <= 0x200a) ||
		       Code == 0x202f || Code == 0x205f || Code == 0x3000;
	};
	int Count = 0;
	int Code = 0;
	while(*pTitle)
	{
		Code = str_utf8_decode(&pTitle);
		if(Code < 0x20 || (Code >= 0x7f && Code <= 0x9f) ||
			Code == 0x061c || Code == 0x200e || Code == 0x200f ||
			(Code >= 0x2028 && Code <= 0x202e) || (Code >= 0x2066 && Code <= 0x206f) ||
			Code == 0xfeff || (Count == 0 && IsEdgeSpace(Code)))
			return false;
		if(++Count > QM_TITLE_MAX_CODEPOINTS)
			return false;
	}
	return !IsEdgeSpace(Code);
}

bool ParseQmTitleAppearance(const json_value *pValue, SQmTitleAppearance &Out, bool *pTextStyleSupported, bool *pExtendedSupported)
{
	Out = {};
	if(pTextStyleSupported)
		*pTextStyleSupported = false;
	if(pExtendedSupported)
		*pExtendedSupported = false;

	const auto Field = [&](const char *pName) { return qm_json::Field(pValue, pName); };
	const auto ReadBool = [&](const char *pName, bool &Value) {
		const json_value *pField = Field(pName);
		return pField == &json_value_none || (pField->type == json_boolean && JsonReadBoolean(pField, Value));
	};
	const auto ReadId = [](const json_value *pField, const auto &Ids) {
		for(size_t Index = 0; Index < Ids.size(); ++Index)
		{
			if(qm_json::TextEquals(pField, Ids[Index]))
				return static_cast<int>(Index);
		}
		return -1;
	};
	int Style = -1;
	for(size_t Index = 0; Index < QM_TITLE_BADGE_THEMES.size(); ++Index)
	{
		if(qm_json::TextEquals(Field("style"), QM_TITLE_BADGE_THEMES[Index].m_pId))
			Style = static_cast<int>(Index);
	}

	const json_value *pTextStyle = Field("text_style");
	const json_value *pMode = Field("text_color_mode");
	const json_value *pShape = Field("backdrop_shape");
	const json_value *pTextColor = Field("text_color");
	int64_t Color, Opacity, TextStyle = 0, TextColor = 0xffffff;
	if(Style < 0 ||
		!JsonReadInteger(Field("color"), Color) || Color < 0 || Color > 0xffffff ||
		!JsonReadInteger(Field("opacity"), Opacity) || Opacity < 0 || Opacity > 100 ||
		(pTextStyle != &json_value_none && (!JsonReadInteger(pTextStyle, TextStyle) || TextStyle < 0 || TextStyle > 5)) ||
		(pTextColor != &json_value_none && (!JsonReadInteger(pTextColor, TextColor) || TextColor < 0 || TextColor > 0xffffff)))
		return false;

	auto Appearance = QmLegacyTitleAppearance({static_cast<EQmTitleBadgeStyle>(Style), static_cast<unsigned>(Color),
		static_cast<int>(Opacity), static_cast<int>(TextStyle)});
	const int Mode = pMode == &json_value_none ? static_cast<int>(Appearance.m_TextColorMode) : ReadId(pMode, QM_TITLE_TEXT_COLOR_IDS);
	const int Shape = pShape == &json_value_none ? 0 : ReadId(pShape, QM_TITLE_BACKDROP_IDS);
	if(Mode < 0 || Shape < 0 || (Mode == static_cast<int>(EQmTitleTextColorMode::CLASSIC)) != (TextStyle > 0) ||
		!ReadBool("backdrop_enabled", Appearance.m_BackdropEnabled) ||
		!ReadBool("show_logo", Appearance.m_ShowLogo) ||
		!ReadBool("text_brackets", Appearance.m_TextBrackets) ||
		!ReadBool("text_shimmer", Appearance.m_TextShimmer))
		return false;

	Appearance.m_TextColorMode = static_cast<EQmTitleTextColorMode>(Mode);
	Appearance.m_BackdropShape = static_cast<EQmTitleBackdropShape>(Shape);
	Appearance.m_TextColor = static_cast<unsigned>(TextColor);
	Out = Appearance;
	if(pTextStyleSupported)
		*pTextStyleSupported = pTextStyle != &json_value_none;
	if(pExtendedSupported)
		*pExtendedSupported = Field("backdrop_enabled") != &json_value_none;
	return true;
}

void WriteQmTitleAppearance(CJsonWriter &Writer, const SQmTitleAppearance &Appearance, bool TextStyleSupported, bool ExtendedSupported)
{
	Writer.BeginObject();
	Writer.WriteAttribute("style");
	Writer.WriteStrValue(QmTitleBadgeStyleId(Appearance.m_Style));
	Writer.WriteAttribute("color");
	Writer.WriteIntValue(Appearance.m_Color & 0xffffff);
	Writer.WriteAttribute("opacity");
	Writer.WriteIntValue(std::clamp(Appearance.m_Opacity, 0, 100));
	if(TextStyleSupported || ExtendedSupported)
	{
		Writer.WriteAttribute("text_style");
		Writer.WriteIntValue(Appearance.m_TextColorMode == EQmTitleTextColorMode::CLASSIC ? Appearance.m_TextStyle : 0);
	}
	if(ExtendedSupported)
	{
		Writer.WriteAttribute("backdrop_enabled");
		Writer.WriteBoolValue(Appearance.m_BackdropEnabled);
		Writer.WriteAttribute("backdrop_shape");
		Writer.WriteStrValue(QM_TITLE_BACKDROP_IDS[static_cast<int>(Appearance.m_BackdropShape)]);
		Writer.WriteAttribute("show_logo");
		Writer.WriteBoolValue(Appearance.m_ShowLogo);
		Writer.WriteAttribute("text_color_mode");
		Writer.WriteStrValue(QM_TITLE_TEXT_COLOR_IDS[static_cast<int>(Appearance.m_TextColorMode)]);
		Writer.WriteAttribute("text_color");
		Writer.WriteIntValue(Appearance.m_TextColor & 0xffffff);
		Writer.WriteAttribute("text_brackets");
		Writer.WriteBoolValue(Appearance.m_TextBrackets);
		Writer.WriteAttribute("text_shimmer");
		Writer.WriteBoolValue(Appearance.m_TextShimmer);
	}
	Writer.EndObject();
}

bool ParseQmTitlePresencesJson(const json_value *pRoot, const char *pServerAddress, SQmTitlePresenceParseResult &OutResult)
{
	return TryPrepareQmPresenceResult(OutResult, [&](auto &Candidate) {
		int64_t Now;
		if(!pServerAddress || !JsonReadInteger(qm_json::Field(pRoot, "server_time"), Now) || Now <= 0)
			return false;
		const json_value *pEntries = qm_json::Field(pRoot, "presences");
		if(pEntries->type != json_array)
			return false;
		Candidate.m_Parsed = true;
		Candidate.m_ServerTime = Now;
		for(unsigned i = 0; i < pEntries->u.array.length; ++i)
		{
			const json_value *pEntry = pEntries->u.array.values[i];
			const json_value *pServer = qm_json::Field(pEntry, "server_address");
			const json_value *pName = qm_json::Field(pEntry, "player_name");
			const json_value *pTitle = qm_json::Field(pEntry, "title");
			const json_value *pStyle = qm_json::Field(pEntry, "style");
			const json_value *pChatStyle = qm_json::Field(pEntry, "chat_style");
			int64_t Id, Issued, Expires;
			if(!qm_json::TextEquals(pServer, pServerAddress) ||
				pName->type != json_string || pName->u.string.length >= MAX_NAME_LENGTH || !qm_json::Text(pName, false) ||
				!qm_json::Text(pTitle) || !IsValidQmTitle(pTitle->u.string.ptr) ||
				!JsonReadInteger(qm_json::Field(pEntry, "player_id"), Id) || Id < 0 || Id >= MAX_CLIENTS ||
				!JsonReadInteger(qm_json::Field(pEntry, "issued_at"), Issued) || Issued > Now ||
				!JsonReadInteger(qm_json::Field(pEntry, "expires_at"), Expires) || Expires <= Now)
				continue;
			Candidate.m_vPresences.push_back({static_cast<int>(Id), pName->u.string.ptr, pTitle->u.string.ptr, qm_json::Text(pStyle) ? pStyle->u.string.ptr : "", std::min<int64_t>(Expires - Now, 15),
				QmSponsorChatStyleFromId(qm_json::Text(pChatStyle) ? pChatStyle->u.string.ptr : ""), {}});
			ParseQmTitleAppearance(qm_json::Field(pEntry, "appearance"), Candidate.m_vPresences.back().m_Appearance);
		}
		return true;
	});
}

SQmTitleColorStyle ResolveQmTitleColorStyle(const int Mode, const unsigned int PackedColor, const int Opacity, const bool ServerRainbow)
{
	SQmTitleColorStyle Style;
	if(Mode == (int)EQmTitleColorMode::SINGLE)
		Style.m_Mode = EQmTitleColorMode::SINGLE;
	else if(Mode == (int)EQmTitleColorMode::RAINBOW)
		Style.m_Mode = EQmTitleColorMode::RAINBOW;
	else
		Style.m_Mode = EQmTitleColorMode::FOLLOW_SERVER;

	if(Style.m_Mode == EQmTitleColorMode::FOLLOW_SERVER)
	{
		// 跟随服务器档不读取本地颜色与透明度，调用方继续使用自己解析出的颜色。
		Style.m_Rainbow = ServerRainbow;
		return Style;
	}

	Style.m_Alpha = std::clamp(Opacity, 0, 100) / 100.0f;
	Style.m_Rainbow = Style.m_Mode == EQmTitleColorMode::RAINBOW;
	Style.m_Color = color_cast<ColorRGBA>(ColorHSLA(PackedColor).WithAlpha(Style.m_Alpha));
	return Style;
}

ColorRGBA QmTitleRainbowColor(const int CharIndex, const int CharCount, const float Alpha)
{
	const float Hue = CharCount > 0 ? (float)CharIndex / (float)CharCount : 0.0f;
	return color_cast<ColorRGBA>(ColorHSLA(Hue, QM_TITLE_RAINBOW_SATURATION, QM_TITLE_RAINBOW_LIGHTNESS).WithAlpha(std::clamp(Alpha, 0.0f, 1.0f)));
}
