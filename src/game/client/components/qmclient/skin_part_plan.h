#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PART_PLAN_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PART_PLAN_H

#include "skin7_descriptor_publication.h"

#include <game/client/components/skins7.h>

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <unordered_set>

// 扫描线程只使用提交时的名称快照。部件的最终地址必须等所有上传结束才能绑定。
class CQmSkinPartScan final : public CQmSkin7InfoJob
{
public:
	using TSelection = std::array<std::unordered_set<std::string>, protocol7::NUM_SKINPARTS>;
	struct SRequest
	{
		int m_Part;
		int m_StorageType;
		char m_aFile[protocol7::MAX_SKIN_ARRAY_SIZE + 4];
		char m_aName[24];
		bool m_Visible;
		std::weak_ptr<IJob> m_pQueued;
	};

private:
	static constexpr size_t MISSING = SIZE_MAX;
	struct SSlot
	{
		char m_aName[24] = "";
		size_t m_Published = MISSING;
		size_t m_Position = MISSING;
	};
	struct SDescriptor
	{
		CSkins7::CSkin m_Skin{};
		std::array<size_t, protocol7::NUM_SKINPARTS> m_aSlots{};
	};
	TSelection m_Selection;
	std::array<std::vector<SSlot>, protocol7::NUM_SKINPARTS> m_avSlots;
	std::vector<SRequest> m_vRequests;
	std::vector<SDescriptor> m_vDescriptors;
	bool m_Debug;

	size_t Slot(int Part, const char *pName) const
	{
		if(!pName)
			return MISSING;
		const auto &Slots = m_avSlots[Part];
		const auto It = std::lower_bound(Slots.begin(), Slots.end(), pName, [](const SSlot &Item, const char *pKey) {
			return str_comp(Item.m_aName, pKey) < 0;
		});
		return It == Slots.end() || str_comp(It->m_aName, pName) != 0 ? MISSING : static_cast<size_t>(It - Slots.begin());
	}

	void PrepareRequests()
	{
		const auto Parts = TakeParts();
		m_vRequests.reserve(Parts.size());
		// 两个可选部件由刷新请求预置空槽，空文件名必须命中它。
		for(int Part : {protocol7::SKINPART_MARKING, protocol7::SKINPART_DECORATION})
			m_avSlots[Part].emplace_back().m_Published = 0;
		for(const auto &Source : Parts)
		{
			if(State() == STATE_ABORTED)
				return;
			const char *pFile = Source.m_Name.c_str();
			size_t Bytes, Characters;
			str_utf8_stats(pFile, str_length(pFile) - str_length(".png") + 1, IO_MAX_PATH_LENGTH, &Bytes, &Characters);
			if(Bytes >= protocol7::MAX_SKIN_ARRAY_SIZE || Characters > protocol7::MAX_SKIN_LENGTH)
			{
				log_error("skins7", "Failed to load skin part '%s/%s': name too long", CSkins7::ms_apSkinPartNames[Source.m_Part], pFile);
				continue;
			}
			auto &Request = m_vRequests.emplace_back();
			Request.m_Part = Source.m_Part;
			Request.m_StorageType = Source.m_StorageType;
			str_copy(Request.m_aFile, pFile);
			str_copy(Request.m_aName, pFile, std::min(Bytes + 1, sizeof(Request.m_aName)));
			Request.m_Visible = str_comp(Request.m_aName, "standard") == 0 || m_Selection[Source.m_Part].contains(Request.m_aName);
			str_copy(m_avSlots[Source.m_Part].emplace_back().m_aName, Request.m_aName);
		}
		m_Selection = {};
		std::stable_partition(m_vRequests.begin(), m_vRequests.end(), [](const SRequest &Item) { return Item.m_Visible; });
		for(auto &Slots : m_avSlots)
		{
			std::stable_sort(Slots.begin(), Slots.end(), [](const SSlot &A, const SSlot &B) { return str_comp(A.m_aName, B.m_aName) < 0; });
			Slots.erase(std::unique(Slots.begin(), Slots.end(), [](const SSlot &A, const SSlot &B) { return str_comp(A.m_aName, B.m_aName) == 0; }), Slots.end());
		}
		for(size_t i = m_vRequests.size(); i > 0; --i)
		{
			const auto &Request = m_vRequests[i - 1];
			m_avSlots[Request.m_Part][Slot(Request.m_Part, Request.m_aName)].m_Position = i - 1;
		}
	}

	void PrepareDescriptors()
	{
		auto Entries = TakeEntries();
		m_vDescriptors.reserve(Entries.size());
		std::vector<CSkins7::CSkin> Single;
		// 原发布逻辑使用 lower_bound，相同名称的后到项排在前面。
		for(auto It = Entries.rbegin(); It != Entries.rend() && State() != STATE_ABORTED; ++It)
		{
			const char *pName = It->m_Name.c_str();
			const bool Special = str_startswith(pName, "x_") != nullptr;
			const int Flags = (Special ? CSkins7::SKINFLAG_SPECIAL : 0) | (It->m_StorageType != IStorage::TYPE_SAVE ? CSkins7::SKINFLAG_STANDARD : 0);
			SDescriptor Descriptor;
			const auto Lookup = [&](int Part, const char *pFilename, bool) -> const CSkins7::CSkinPart * {
				Descriptor.m_aSlots[Part] = Slot(Part, pFilename);
				return nullptr;
			};
			const auto Diagnose = [&](qm_skin7_descriptor::SStatus Status) {
				using EError = qm_skin7_descriptor::EError;
				if(Status.m_Error == EError::PART_OBJECT)
					log_error("skins7", "Failed to parse skin json file 'skins7/%s.json': attribute '%s' must specify an object", pName, CSkins7::ms_apSkinPartNames[Status.m_Part]);
				else if(Status.m_Error == EError::FILENAME_STRING)
					log_error("skins7", "Failed to parse skin json file 'skins7/%s.json': part '%s' attribute 'filename' must specify a string", pName, CSkins7::ms_apSkinPartNames[Status.m_Part]);
				else if(m_Debug)
					log_trace("skins7", "Prepared skin '%s'", pName);
			};
			if(qm_skin7_descriptor::Publish(Single, pName, Flags, Special, *It->m_pInfo, CSkins7::ms_apSkinPartNames, CSkins7::ms_apColorComponents, Lookup, Diagnose))
			{
				Descriptor.m_Skin = Single.back();
				Single.clear();
				m_vDescriptors.push_back(Descriptor);
			}
			It->m_pInfo.reset();
		}
		if(State() != STATE_ABORTED)
			std::stable_sort(m_vDescriptors.begin(), m_vDescriptors.end(), [](const SDescriptor &A, const SDescriptor &B) {
				return str_comp_nocase(A.m_Skin.m_aName, B.m_Skin.m_aName) < 0;
			});
	}

	void Run() override
	{
		CQmSkin7InfoJob::Run();
		if(State() != STATE_ABORTED)
			PrepareRequests();
		if(State() != STATE_ABORTED)
			PrepareDescriptors();
	}

public:
	CQmSkinPartScan(IStorage *pStorage, TSelection Selection, bool Debug) :
		CQmSkin7InfoJob(pStorage), m_Selection(std::move(Selection)), m_Debug(Debug) {}

	const auto &Requests() const { return m_vRequests; }
	size_t DescriptorCount() const { return m_vDescriptors.size(); }

	void TrackQueued(size_t Position, const std::shared_ptr<CQmSkin7PartLoadJob> &pJob)
	{
		if(!m_vRequests[Position].m_Visible)
			m_vRequests[Position].m_pQueued = pJob;
	}

	// 连接时扫描可能早于第一份角色信息。已排队的部件只提权一次，不重启解码。
	std::shared_ptr<IJob> Prioritize(int Part, const char *pName, size_t Next)
	{
		const size_t Target = Slot(Part, pName);
		if(Target == MISSING)
			return {};
		auto &Item = m_avSlots[Part][Target];
		if(Item.m_Position >= m_vRequests.size())
			return {};
		auto &Request = m_vRequests[Item.m_Position];
		if(Request.m_Visible)
			return {};
		if(Item.m_Position < Next)
		{
			auto pJob = Request.m_pQueued.lock();
			Request.m_pQueued.reset();
			if(pJob && pJob->State() == IJob::STATE_QUEUED)
				return pJob;
			return {};
		}
		Request.m_Visible = true;
		while(Next < Item.m_Position && m_vRequests[Next].m_Visible)
			++Next;
		if(Next == Item.m_Position)
			return {};
		auto &Other = m_vRequests[Next];
		auto &OtherSlot = m_avSlots[Other.m_Part][Slot(Other.m_Part, Other.m_aName)];
		if(OtherSlot.m_Position == Next)
			OtherSlot.m_Position = Item.m_Position;
		std::swap(Other, Request);
		Item.m_Position = Next;
		return {};
	}

	void Record(int Part, const char *pName, size_t Index)
	{
		const size_t Target = Slot(Part, pName);
		if(Target == MISSING)
			return;
		auto &Item = m_avSlots[Part][Target];
		if(Item.m_Published == MISSING)
			Item.m_Published = Index;
		if(Item.m_Position < m_vRequests.size())
			m_vRequests[Item.m_Position].m_pQueued.reset();
	}

	size_t Published(int Part, const char *pName) const
	{
		const size_t Target = Slot(Part, pName);
		return Target == MISSING ? MISSING : m_avSlots[Part][Target].m_Published;
	}

	template<typename TDefault>
	CSkins7::CSkin Bind(size_t Index, const std::vector<CSkins7::CSkinPart> (&Parts)[protocol7::NUM_SKINPARTS], TDefault &&Default) const
	{
		const auto &Descriptor = m_vDescriptors[Index];
		auto Skin = Descriptor.m_Skin;
		for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
		{
			const size_t Key = Descriptor.m_aSlots[Part];
			const size_t PublishedIndex = Key == MISSING ? MISSING : m_avSlots[Part][Key].m_Published;
			const auto *pPart = PublishedIndex < Parts[Part].size() ? &Parts[Part][PublishedIndex] : nullptr;
			if(!pPart || ((pPart->m_Flags & CSkins7::SKINFLAG_SPECIAL) && !(Skin.m_Flags & CSkins7::SKINFLAG_SPECIAL)))
				pPart = Default(Part);
			Skin.m_apParts[Part] = pPart;
		}
		return Skin;
	}

	void FinishBinding()
	{
		// 只有名称到已发布下标的索引需要跨帧保留。
		std::vector<SRequest>().swap(m_vRequests);
		std::vector<SDescriptor>().swap(m_vDescriptors);
	}
};

#endif
