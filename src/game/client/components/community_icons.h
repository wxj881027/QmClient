#ifndef GAME_CLIENT_COMPONENTS_COMMUNITY_ICONS_H
#define GAME_CLIENT_COMPONENTS_COMMUNITY_ICONS_H

#include <base/hash.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/http_response_validation.h>
#include <engine/image.h>
#include <engine/serverbrowser.h>
#include <engine/shared/jobs.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/community_icon_scan.h>
#include <game/client/components/qmclient/community_icon_store.h>
#include <game/client/ui_rect.h>

#include <array>
#include <deque>
#include <optional>
#include <utility>

namespace qm_community_icons
{
	// 同一帧的服务器行、好友和标签经常引用同一社区。只借用当前已发布的结果，
	// 包括尚未下载的空结果；下一次主线程更新可能移动图标存储，必须先解除借用。
	class CFrameLookup
	{
		struct SEntry
		{
			char m_aId[CServerInfo::MAX_COMMUNITY_ID_LENGTH]{};
			const CCommunityIcon *m_pIcon = nullptr;
			bool m_Valid = false;
		};
		std::array<SEntry, 16> m_aEntries{};
		bool m_Used = false;

	public:
		template<typename F>
		const CCommunityIcon *Find(const char *pId, F &&Lookup)
		{
			if(!pId)
				return nullptr;
			auto &Entry = m_aEntries[str_quickhash(pId) % m_aEntries.size()];
			if(Entry.m_Valid && str_comp(Entry.m_aId, pId) == 0)
				return Entry.m_pIcon;
			const auto *pIcon = Lookup(pId);
			if(str_length(pId) < CServerInfo::MAX_COMMUNITY_ID_LENGTH)
			{
				str_copy(Entry.m_aId, pId);
				Entry.m_pIcon = pIcon;
				Entry.m_Valid = true;
				m_Used = true;
			}
			return pIcon;
		}

		void Reset()
		{
			if(m_Used)
				m_aEntries = {};
			m_Used = false;
		}
	};
}

class CCommunityIcons : public CComponentInterfaces
{
public:
	const CCommunityIcon *Find(const char *pCommunityId);
	void Render(const CCommunityIcon *pIcon, CUIRect Rect, bool Active, float AlphaMul = 1.0f, int64_t CustomStartTime = 0);
	void Load();
	void Update();
	void Shutdown();

	static bool AcceptLoadResult(bool Decoded, IHttpRequest *pResponse, bool InfoAvailable, const CCommunity *pCommunity, const SHA256_DIGEST &Sha256)
	{
		const bool Accepted = Decoded && qm_community_icons::AcceptsResult(InfoAvailable, pCommunity, Sha256);
		if(!pResponse)
			return Accepted;

		CHttpResponseValidation Validation(*pResponse);
		return Accepted && InfoAvailable && pCommunity != nullptr && pCommunity->IconSha256().has_value() && Validation.Commit();
	}

private:
	class CAbstractCommunityIconJob
	{
	protected:
		IStorage *m_pStorage;
		char m_aCommunityId[CServerInfo::MAX_COMMUNITY_ID_LENGTH];
		int m_StorageType;
		bool m_Success = false;
		SHA256_DIGEST m_Sha256{};

		CAbstractCommunityIconJob(IStorage *pStorage, const char *pCommunityId, int StorageType);

	public:
		const char *CommunityId() const { return m_aCommunityId; }
		bool Success() const { return m_Success; }
		const SHA256_DIGEST &Sha256() const { return m_Sha256; }
		virtual ~CAbstractCommunityIconJob() = default;
	};

	class CCommunityIconLoadJob : public IJob, public CAbstractCommunityIconJob // NOLINT(misc-multiple-inheritance): IJob provides queue state; the shared base stores icon metadata.
	{
		COwnedImage m_ImageInfo;
		COwnedImage m_ImageInfoGrayscale;
		std::shared_ptr<IHttpRequest> m_pResponse;
		bool m_Shared = false;

		bool LoadFile();

	protected:
		void Run() override;

	public:
		CCommunityIconLoadJob(IStorage *pStorage, const char *pCommunityId, int StorageType, std::shared_ptr<IHttpRequest> pResponse);
		std::shared_ptr<CCommunityIconLoadJob> Retry() const;
		std::shared_ptr<IHttpRequest> TakeResponse() { return std::exchange(m_pResponse, nullptr); }
		CImageInfo &ImageInfo() { return m_ImageInfo.Image(); }
		CImageInfo &ImageInfoGrayscale() { return m_Shared ? ImageInfo() : m_ImageInfoGrayscale.Image(); }
	};

	class CCommunityIconDownloadJob : public CAbstractCommunityIconJob
	{
		std::shared_ptr<IHttpRequest> m_pHttpRequest;

	public:
		CCommunityIconDownloadJob(IStorage *pStorage, const char *pCommunityId, const char *pUrl, const SHA256_DIGEST &Sha256);
		std::shared_ptr<IHttpRequest> HttpRequest() { return m_pHttpRequest; }
	};

	qm_community_icons::CStore m_Icons;
	qm_community_icons::CFrameLookup m_FrameLookup;
	qm_community_icons::CLoadQueue<CCommunityIconLoadJob> m_CommunityIconLoadJobs;
	std::deque<std::shared_ptr<CCommunityIconDownloadJob>> m_CommunityIconDownloadJobs;
	qm_community_icons::CScan m_IconScan;
	bool m_ScanPreparationFailed = false;
	bool m_CleanupFailed = false;
	bool QueueLoadJob(const char *pCommunityId, int StorageType, std::shared_ptr<IHttpRequest> pResponse = nullptr);
	static int FileScan(const char *pName, int IsDir, int DirType, void *pUser);
	void CancelPending();
	bool LoadFinish(const char *pCommunityId, CImageInfo &Info, CImageInfo &InfoGrayscale, const SHA256_DIGEST &Sha256);
};

#endif
