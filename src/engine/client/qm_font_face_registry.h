#ifndef ENGINE_CLIENT_QM_FONT_FACE_REGISTRY_H
#define ENGINE_CLIENT_QM_FONT_FACE_REGISTRY_H

#include "qm_font_names.h"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

// 只借用 collection 持有的字体面；名称与预览标记必须和 face 列表一起发布。
class CQmFontFaceRegistry
{
	std::vector<FT_Face> m_vFaces;
	std::vector<FT_Face> m_vPreviewFaces;
	std::unordered_map<FT_Face, SQmFontFaceNames> m_Names;

	static void ReserveFaces(std::vector<FT_Face> &vFaces, size_t Count)
	{
		if(Count > vFaces.max_size() - vFaces.size())
			throw std::length_error("font face registry is full");
		const size_t Required = vFaces.size() + Count;
		if(Required <= vFaces.capacity())
			return;
		// 成批发布前留足空间，同时保留摊销增长，避免每个文件都复制整个列表。
		const size_t Grown = vFaces.capacity() > vFaces.max_size() / 2 ? vFaces.max_size() : vFaces.capacity() * 2;
		vFaces.reserve(std::max(Required, Grown));
	}

public:
	const std::vector<FT_Face> &Faces() const { return m_vFaces; }
	const std::unordered_map<FT_Face, SQmFontFaceNames> &Names() const { return m_Names; }
	bool IsPreview(FT_Face Face) const { return std::find(m_vPreviewFaces.begin(), m_vPreviewFaces.end(), Face) != m_vPreviewFaces.end(); }

	template<typename TGetNames>
	void AddCollection(const std::vector<FT_Face> &vNewFaces, bool Preview, TGetNames &&GetNames)
	{
		const size_t OldCount = m_vFaces.size();
		const size_t OldPreviewCount = m_vPreviewFaces.size();
		ReserveFaces(m_vFaces, vNewFaces.size());
		if(Preview)
			ReserveFaces(m_vPreviewFaces, vNewFaces.size());
		try
		{
			for(FT_Face Face : vNewFaces)
			{
				if(Face == nullptr || m_Names.count(Face))
					continue;
				m_Names.emplace(Face, GetNames(Face));
				// 两个指针数组已留足空间，名称登记成功后不会再分配。
				m_vFaces.push_back(Face);
				if(Preview)
					m_vPreviewFaces.push_back(Face);
			}
		}
		catch(...)
		{
			while(m_vFaces.size() > OldCount)
			{
				m_Names.erase(m_vFaces.back());
				m_vFaces.pop_back();
			}
			m_vPreviewFaces.resize(OldPreviewCount);
			throw;
		}
	}

	void AddCollection(const std::vector<FT_Face> &vNewFaces, bool Preview)
	{
		AddCollection(vNewFaces, Preview, QmFontFaceNames);
	}
};

// 字体面按加载顺序追加。展示沿用首个拼写和原顺序，查重采用与旧列表相同的大小写规则。
class CQmFontFamilyList
{
	struct SLess
	{
		bool operator()(const std::string &A, const std::string &B) const
		{
			return str_comp_nocase(A.c_str(), B.c_str()) < 0;
		}
	};
	std::set<std::string, SLess> m_Seen;
	std::vector<std::string> m_vNames;
	size_t m_Processed = 0;

public:
	std::vector<std::string> &Names() { return m_vNames; }

	void Clear()
	{
		m_Seen.clear();
		m_vNames.clear();
		m_Processed = 0;
	}

	template<typename TFamily>
	void Append(const std::vector<FT_Face> &vFaces, TFamily &&Family)
	{
		const size_t OldSize = m_vNames.size();
		try
		{
			for(size_t i = m_Processed; i < vFaces.size(); ++i)
			{
				const char *pFamily = Family(vFaces[i]);
				if(!pFamily || !pFamily[0])
					continue;
				char aFamily[256];
				str_copy(aFamily, pFamily);
				std::string Name = aFamily;
				std::replace(Name.begin(), Name.end(), '-', ' ');
				if(Name.empty() || str_find_nocase(Name.c_str(), "Phosphor") || m_Seen.contains(Name))
					continue;
				m_vNames.push_back(std::move(Name));
				m_Seen.insert(m_vNames.back());
			}
			m_Processed = vFaces.size();
		}
		catch(...)
		{
			// 本批未完整发布，下次仍从原位置重试。
			while(m_vNames.size() > OldSize)
			{
				m_Seen.erase(m_vNames.back());
				m_vNames.pop_back();
			}
			throw;
		}
	}
};

#endif
