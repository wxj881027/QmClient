#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_COMMUNITY_ICON_STORE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_COMMUNITY_ICON_STORE_H

#include "community_icon_limits.h"

#include <base/borrowed_allocator.h>
#include <base/hash.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/serverbrowser.h>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace qm_community_icons
{
	class CStore;
}

class CCommunityIcon
{
	friend class qm_community_icons::CStore;

	char m_aCommunityId[CServerInfo::MAX_COMMUNITY_ID_LENGTH] = {};
	SHA256_DIGEST m_Sha256 = {};
	IGraphics::CTextureHandle m_OrgTexture;
	IGraphics::CTextureHandle m_GreyTexture;

public:
	// 新纹理发布后的国旗式弹性入场起点；mutable 因 Render 持 const 引用。
	mutable int64_t m_AnimStart = 0;
	mutable int64_t m_LastRenderTimestamp = 0;
	// 原色和灰度逐字节相同的图标只拥有原色句柄。
	IGraphics::CTextureHandle Texture(bool Active) const { return Active || !m_GreyTexture.IsValid() ? m_OrgTexture : m_GreyTexture; }
};

namespace qm_community_icons
{
	enum class EPublishResult
	{
		PUBLISHED,
		DEFERRED,
		FAILED,
		BUDGET_EXCEEDED,
	};

	// 主线程持有图标纹理。释放失败的句柄保留到后续Update，析构不调用设备。
	class CStore
	{
		struct SEntry
		{
			CCommunityIcon m_Icon;
			bool m_Published = true;
			bool m_Kept = false;
			std::array<std::size_t, 2> m_aPixelBytes{};
		};
		static_assert(std::is_nothrow_move_constructible_v<SEntry> && std::is_nothrow_move_assignable_v<SEntry>);
		std::vector<SEntry, CBorrowedAllocator<SEntry>> m_vEntries;
		// 上传期间持有候选对，替换后持有旧对，均不需要再次分配。
		std::array<IGraphics::CTextureHandle, 2> m_aRetired;
		std::array<std::size_t, 2> m_aRetiredPixelBytes{};
		std::size_t m_PixelByteLimit;
		// 成功交回后端删除后扣减，非驱动即时用量。
		std::size_t m_HeldTexturePixelBytes = 0;
		bool m_RetiredPending = false;
		bool m_RemovalsPending = false;

		// 服务器列表每行都可能查询。发布时保持 ID 有序，读取与社区清理共用一次二分查找。
		std::size_t LowerBound(const char *pId) const
		{
			const auto It = std::lower_bound(m_vEntries.begin(), m_vEntries.end(), pId, [](const SEntry &Entry, const char *pKey) {
				return str_comp(Entry.m_Icon.m_aCommunityId, pKey) < 0;
			});
			return static_cast<std::size_t>(It - m_vEntries.begin());
		}

		bool Matches(std::size_t Index, const char *pId) const
		{
			return Index < m_vEntries.size() && str_comp(m_vEntries[Index].m_Icon.m_aCommunityId, pId) == 0;
		}

		static std::optional<std::size_t> TexturePixelBytes(const CImageInfo &Image) noexcept
		{
			std::size_t BaseBytes = 0;
			if(!Image.m_pData || Image.m_Format != CImageInfo::FORMAT_RGBA || !Image.m_Width || !Image.m_Height || !Image.DataSize(BaseBytes))
				return std::nullopt;
			std::size_t Width = Image.m_Width, Height = Image.m_Height, Total = 0;
			for(;;)
			{
				// 基层DataSize已经校验，后续每层只缩小；累计仍需防溢出。
				const auto LevelBytes = Width * Height * 4;
				if(LevelBytes > std::numeric_limits<std::size_t>::max() - Total)
					return std::nullopt;
				Total += LevelBytes;
				if(Width == 1 && Height == 1)
					return Total;
				Width = std::max<std::size_t>(1, Width / 2);
				Height = std::max<std::size_t>(1, Height / 2);
			}
		}

		bool Release(IGraphics *pGraphics, IGraphics::CTextureHandle &Texture, std::size_t &PixelBytes) noexcept
		{
			if(!Texture.IsValid())
			{
				m_HeldTexturePixelBytes -= PixelBytes;
				PixelBytes = 0;
				return true;
			}
			if(Texture.IsNullTexture())
			{
				Texture.Invalidate();
				m_HeldTexturePixelBytes -= PixelBytes;
				PixelBytes = 0;
				return true;
			}
			if(!pGraphics)
				return false;
			try
			{
				pGraphics->UnloadTexture(&Texture);
				Texture.Invalidate();
				m_HeldTexturePixelBytes -= PixelBytes;
				PixelBytes = 0;
				return true;
			}
			catch(...)
			{
				return false;
			}
		}

	public:
		explicit CStore(IAllocationResource *pMemory = nullptr, std::size_t PixelByteLimit = MAX_STORE_TEXTURE_PIXEL_BYTES) :
			m_vEntries(pMemory), m_PixelByteLimit(PixelByteLimit)
		{
		}
		CStore(const CStore &) = delete;
		CStore &operator=(const CStore &) = delete;
		std::size_t HeldTexturePixelBytes() const { return m_HeldTexturePixelBytes; }

		const CCommunityIcon *Find(const char *pId) const
		{
			const auto Index = LowerBound(pId);
			return Matches(Index, pId) && m_vEntries[Index].m_Published ? &m_vEntries[Index].m_Icon : nullptr;
		}

		bool IsCurrent(const char *pId, const SHA256_DIGEST &Sha256) const
		{
			const auto *pIcon = Find(pId);
			return pIcon && pIcon->m_Sha256 == Sha256;
		}

		bool Drain(IGraphics *pGraphics) noexcept
		{
			if(m_RetiredPending)
			{
				m_RetiredPending = false;
				for(std::size_t Index = 0; Index < m_aRetired.size(); ++Index)
					if(!Release(pGraphics, m_aRetired[Index], m_aRetiredPixelBytes[Index]))
						m_RetiredPending = true;
			}
			if(m_RemovalsPending)
			{
				// 批量淘汰只搬移一次幸存项。释放失败的图标继续隐藏，下一次只重试仍持有的句柄。
				m_RemovalsPending = false;
				auto Out = m_vEntries.begin();
				for(auto It = m_vEntries.begin(); It != m_vEntries.end(); ++It)
				{
					if(!It->m_Published)
					{
						const bool OrgReleased = Release(pGraphics, It->m_Icon.m_OrgTexture, It->m_aPixelBytes[0]);
						const bool GreyReleased = Release(pGraphics, It->m_Icon.m_GreyTexture, It->m_aPixelBytes[1]);
						if(OrgReleased && GreyReleased)
							continue;
						m_RemovalsPending = true;
					}
					if(Out != It)
						*Out = std::move(*It);
					++Out;
				}
				m_vEntries.erase(Out, m_vEntries.end());
			}
			return !m_RetiredPending && !m_RemovalsPending;
		}

		// 两种状态共用像素时传入同一个 CImageInfo。发布时只转移一次所有权。
		EPublishResult Publish(IGraphics *pGraphics, const char *pId, const SHA256_DIGEST &Sha256, CImageInfo &Info, CImageInfo &Grayscale)
		{
			if(!pGraphics || !Drain(pGraphics))
				return EPublishResult::DEFERRED;
			const bool Shared = &Info == &Grayscale;
			const auto OrgBytes = TexturePixelBytes(Info);
			const auto GreyBytes = Shared ? std::optional<std::size_t>(0) : TexturePixelBytes(Grayscale);
			if(!OrgBytes || !GreyBytes || !pId || str_length(pId) >= CServerInfo::MAX_COMMUNITY_ID_LENGTH)
				return EPublishResult::FAILED;

			const auto Index = LowerBound(pId);
			const bool Replace = Matches(Index, pId);
			if(Replace)
			{
				auto &Icon = m_vEntries[Index].m_Icon;
				// 多个存储根可能命中同一份文件。失效的设备代际和占位纹理仍需重新上传。
				const auto Live = [pGraphics](IGraphics::CTextureHandle Handle) {
					return Handle.IsValid() && !Handle.IsNullTexture() && pGraphics->IsTextureHandleAllocated(Handle);
				};
				if(Icon.m_Sha256 == Sha256 && Live(Icon.m_OrgTexture) && (!Icon.m_GreyTexture.IsValid() || Live(Icon.m_GreyTexture)))
				{
					Info.Free();
					if(!Shared)
						Grayscale.Free();
					Icon.m_AnimStart = 0;
					Icon.m_LastRenderTimestamp = 0;
					return EPublishResult::PUBLISHED;
				}
			}
			const auto Available = m_PixelByteLimit - m_HeldTexturePixelBytes;
			if(*OrgBytes > Available || *GreyBytes > Available - *OrgBytes)
				return EPublishResult::BUDGET_EXCEEDED;
			if(!Replace && m_vEntries.size() == m_vEntries.capacity())
			{
				try
				{
					const auto Capacity = m_vEntries.capacity();
					if(Capacity == m_vEntries.max_size())
						return EPublishResult::DEFERRED;
					m_vEntries.reserve(Capacity == 0 ? 1 : Capacity + std::min(Capacity, m_vEntries.max_size() - Capacity));
				}
				catch(...)
				{
					return EPublishResult::DEFERRED;
				}
			}
			m_RetiredPending = true;
			try
			{
				m_aRetired[0] = pGraphics->LoadTextureRawMove(Info, 0, pId);
				if(m_aRetired[0].IsValid() && !m_aRetired[0].IsNullTexture())
				{
					m_aRetiredPixelBytes[0] = *OrgBytes;
					m_HeldTexturePixelBytes += *OrgBytes;
				}
				if(!Shared && m_aRetired[0].IsValid())
				{
					m_aRetired[1] = pGraphics->LoadTextureRawMove(Grayscale, 0, pId);
					if(m_aRetired[1].IsValid() && !m_aRetired[1].IsNullTexture())
					{
						m_aRetiredPixelBytes[1] = *GreyBytes;
						m_HeldTexturePixelBytes += *GreyBytes;
					}
				}
			}
			catch(...)
			{
				Drain(pGraphics);
				return EPublishResult::FAILED;
			}
			if(!m_aRetired[0].IsValid() || (!Shared && !m_aRetired[1].IsValid()))
			{
				Drain(pGraphics);
				return EPublishResult::FAILED;
			}
			if(!Replace)
				m_vEntries.insert(m_vEntries.begin() + Index, SEntry{}); // 容量已准备，固定大小成员的移动不抛异常。
			auto &Icon = m_vEntries[Index].m_Icon;
			std::swap(Icon.m_OrgTexture, m_aRetired[0]);
			std::swap(Icon.m_GreyTexture, m_aRetired[1]);
			m_vEntries[Index].m_aPixelBytes.swap(m_aRetiredPixelBytes);
			str_copy(Icon.m_aCommunityId, pId);
			Icon.m_Sha256 = Sha256;
			Icon.m_AnimStart = 0;
			Icon.m_LastRenderTimestamp = 0;
			Drain(pGraphics);
			return EPublishResult::PUBLISHED;
		}

		bool Prune(std::span<const CCommunity> Communities, IGraphics *pGraphics) noexcept
		{
			for(const auto &Community : Communities)
			{
				const auto Index = LowerBound(Community.Id());
				if(Matches(Index, Community.Id()))
					m_vEntries[Index].m_Kept = true;
			}
			for(auto &Entry : m_vEntries)
			{
				if(!std::exchange(Entry.m_Kept, false) && Entry.m_Published)
				{
					Entry.m_Published = false;
					m_RemovalsPending = true;
				}
			}
			return Drain(pGraphics);
		}

		bool Clear(IGraphics *pGraphics) noexcept
		{
			for(auto &Entry : m_vEntries)
				Entry.m_Published = false;
			m_RemovalsPending = true;
			return Drain(pGraphics);
		}
	};
}

#endif
