#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_REQUESTS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_REQUESTS_H

#include <engine/graphics.h>

#include <game/mapitems.h>

#include <array>
#include <bitset>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

class CLayers;
class CMapImageDecodeJob;
class IJob;

// 地图采用前可在工作线程填充。只保存值，不持有原地图的组、图层或数据块指针。
struct SMapImageUsage
{
	enum
	{
		TILE = 1,
		QUAD = 2,
	};
	enum class EMode
	{
		MAP,
		PREVIEW,
	};
	int m_Start = 0;
	int m_Count = -1;
	bool m_ShowWarning = false;
	std::array<unsigned char, MAX_MAPIMAGES> m_aFlags{};

	bool Collect(const CLayers &Layers, bool BackgroundOnly = false, const IJob *pPrefetch = nullptr, EMode Mode = EMode::MAP);
};

struct SMapImageDecodeStart
{
	enum class EResult
	{
		NO_JOB,
		RESOURCE_FAILED,
		REJECTED,
		STARTED,
	};

	EResult m_Result = EResult::NO_JOB;
	std::shared_ptr<CMapImageDecodeJob> m_pJob;
};

// 只有队列接纳后才交出在途作业。
template<typename TPrepare, typename TSubmit>
SMapImageDecodeStart TryStartMapImageDecode(TPrepare &&Prepare, TSubmit &&Submit)
{
	using EResult = SMapImageDecodeStart::EResult;
	try
	{
		auto pJob = std::forward<TPrepare>(Prepare)();
		if(!pJob)
			return {};
		if(!std::forward<TSubmit>(Submit)(pJob))
			return {EResult::REJECTED, nullptr};
		return {EResult::STARTED, std::move(pJob)};
	}
	catch(const std::bad_alloc &)
	{
		return {EResult::RESOURCE_FAILED, nullptr};
	}
	catch(const std::length_error &)
	{
		return {EResult::RESOURCE_FAILED, nullptr};
	}
}

// 两次构造都从只读条目取材，拒收的作业可能已被任务池取消，不能直接运行。
template<typename TPrepare, typename TSubmit>
SMapImageDecodeStart StartMapImageDecodeOrInline(TPrepare &&Prepare, TSubmit &&Submit)
{
	auto Start = TryStartMapImageDecode(Prepare, std::forward<TSubmit>(Submit));
	if(Start.m_Result != SMapImageDecodeStart::EResult::REJECTED)
		return Start;
	return TryStartMapImageDecode(Prepare, [](const auto &pRetry) {
		pRetry->DecodeInline();
		return true;
	});
}

// 只在一次加载的协程内有效。外部资源按经过协议映射的实际路径逐字节比较；内嵌块按原始像素布局区分。
class CMapImageRequests
{
	struct SKey
	{
		int m_DataIndex;
		int m_Width;
		int m_Height;
		int m_Flags;
		int m_MaxDimension;
		bool operator==(const SKey &) const = default;
	};
	struct SEntry
	{
		SKey m_Key;
		std::string m_Path;
		int m_Index;
	};
	std::array<SEntry, MAX_MAPIMAGES> m_aEntries;
	size_t m_Count = 0;

public:
	// 返回上次请求的条目。若其上传失败，调用方仍按当前条目重试，下一次查找使用重试结果。
	int Previous(int Index, const CMapItemImage_v2 &Image, const char *pPath, int Flags, int MaxDimension)
	{
		const SKey Key{Image.m_External ? -1 : Image.m_ImageData, Image.m_External ? 0 : Image.m_Width,
			Image.m_External ? 0 : Image.m_Height, Flags, MaxDimension};
		const std::string_view Path = Image.m_External ? pPath : "";
		for(size_t i = 0; i < m_Count; ++i)
		{
			if(m_aEntries[i].m_Key == Key && m_aEntries[i].m_Path == Path)
				return std::exchange(m_aEntries[i].m_Index, Index);
		}
		if(m_Count < m_aEntries.size())
		{
			try
			{
				m_aEntries[m_Count] = {Key, std::string(Path), Index};
				++m_Count;
			}
			catch(const std::bad_alloc &)
			{
				// 路径缓存可选，分配失败仍按单独图片加载。
			}
		}
		return -1;
	}
};

// 读取端仍只索引一次句柄。别名不拥有 GPU 资源，切图时只卸载原槽，所有槽同时失效。
class CMapImageTextures
{
	std::array<IGraphics::CTextureHandle, MAX_MAPIMAGES> m_aTextures;
	std::bitset<MAX_MAPIMAGES> m_Aliases;

public:
	IGraphics::CTextureHandle &operator[](int Index) { return m_aTextures[Index]; }
	IGraphics::CTextureHandle operator[](int Index) const { return m_aTextures[Index]; }

	bool Reuse(int Index, int Previous)
	{
		if(Previous < 0 || Previous >= Index || !m_aTextures[Previous].IsValid() || m_aTextures[Previous].IsNullTexture())
			return false;
		m_aTextures[Index] = m_aTextures[Previous];
		m_Aliases[Index] = true;
		return true;
	}

	void Unload(IGraphics &Graphics, int Count)
	{
		for(int Index = 0; Index < Count; ++Index)
		{
			auto &Texture = m_aTextures[Index];
			if(!m_Aliases[Index] && Texture.IsValid() && !Texture.IsNullTexture())
				Graphics.UnloadTexture(&Texture);
			Texture.Invalidate();
		}
		m_Aliases.reset();
	}
};

#endif
