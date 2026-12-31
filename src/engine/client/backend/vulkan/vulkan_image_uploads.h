#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_IMAGE_UPLOADS_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_IMAGE_UPLOADS_H

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vulkan_memory
{
	struct SImageTarget
	{
		VkImage m_Image;
		uint32_t m_Width;
		uint32_t m_Height;
		uint32_t m_Levels;
		uint32_t m_Layers;

		VkImageMemoryBarrier Transition(uint32_t First, uint32_t Count, VkImageLayout From, VkImageLayout To, VkAccessFlags Before, VkAccessFlags After) const
		{
			VkImageMemoryBarrier Barrier{};
			Barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			Barrier.srcAccessMask = Before;
			Barrier.dstAccessMask = After;
			Barrier.oldLayout = From;
			Barrier.newLayout = To;
			Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			Barrier.image = m_Image;
			Barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, First, Count, 0, m_Layers};
			return Barrier;
		}

		VkImageBlit Downsample(uint32_t Level) const
		{
			const auto Extent = [&](uint32_t Index) -> VkOffset3D {
				return {static_cast<int32_t>(std::max(1u, m_Width >> Index)), static_cast<int32_t>(std::max(1u, m_Height >> Index)), 1};
			};
			VkImageBlit Blit{};
			Blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, Level - 1, 0, m_Layers};
			Blit.srcOffsets[1] = Extent(Level - 1);
			Blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, Level, 0, m_Layers};
			Blit.dstOffsets[1] = Extent(Level);
			return Blit;
		}
	};

	inline VkBufferImageCopy ImageRegion(VkDeviceSize Offset, int32_t X, int32_t Y, uint32_t Width, uint32_t Height, uint32_t Layers)
	{
		VkBufferImageCopy Copy{};
		Copy.bufferOffset = Offset;
		Copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, Layers};
		Copy.imageOffset = {X, Y, 0};
		Copy.imageExtent = {Width, Height, 1};
		return Copy;
	}

	// 普通纹理与地砖数组共用一份行优先像素。每层从原图对应子矩形读取，无需重新排布像素。
	using TTileRegions = std::array<VkBufferImageCopy, 16 * 16>;
	inline bool TileRegions(TTileRegions &aRegions, VkDeviceSize Offset, uint32_t Width, uint32_t Height, size_t PixelSize)
	{
		if(!Width || !Height || Width % 16 || Height % 16 || (PixelSize != 1 && PixelSize != 2 && PixelSize != 4))
			return false;
		const uint32_t TileWidth = Width / 16;
		const uint32_t TileHeight = Height / 16;
		const VkDeviceSize RowBytes = static_cast<VkDeviceSize>(TileWidth) * PixelSize;
		if((Offset & 3) || (RowBytes & 3))
			return false;
		for(uint32_t Layer = 0; Layer < aRegions.size(); ++Layer)
		{
			const VkDeviceSize Row = (Layer / 16) * TileHeight;
			const VkDeviceSize Start = Offset + Row * Width * PixelSize + (Layer % 16) * RowBytes;
			auto &Copy = aRegions[Layer];
			Copy = ImageRegion(Start, 0, 0, TileWidth, TileHeight, 1);
			Copy.bufferRowLength = Width;
			Copy.imageSubresource.baseArrayLayer = Layer;
		}
		return true;
	}

	// 上传命令在绘制前执行。批内只保存设备句柄和区域值，不引用可重分配的纹理表或前端命令。
	class CImageUploads
	{
		static constexpr size_t MAX_IMAGES = 16;
		static constexpr size_t MAX_WRITES = 64;
		struct SImage
		{
			SImageTarget m_Target;
			bool m_Fresh;
		};
		struct SWrite
		{
			VkBuffer m_Buffer;
			size_t m_Target;
			size_t m_First;
			size_t m_Count;
			bool m_Overwrite;
		};
		std::array<SImage, MAX_IMAGES> m_aImages{};
		std::array<SWrite, MAX_WRITES> m_aWrites{};
		std::vector<VkBufferImageCopy> m_vRegions;
		size_t m_Images = 0;
		size_t m_Writes = 0;
		uint32_t m_Levels = 0;

	public:
		template<typename F>
		void Append(SImageTarget Target, bool Fresh, VkBuffer Source, std::span<const VkBufferImageCopy> Regions, F &&Drain)
		{
			if(Regions.empty())
				return;
			if(m_Writes == MAX_WRITES || m_vRegions.size() + Regions.size() > 1024)
				Drain();
			size_t Index = 0;
			if(!Fresh)
				while(Index < m_Images && m_aImages[Index].m_Target.m_Image != Target.m_Image)
					++Index;
			else
				Index = m_Images;
			if(Index == MAX_IMAGES)
			{
				Drain();
				Index = 0;
			}
			const bool Overwrite = Index < m_Images;
			const size_t First = m_vRegions.size();
			m_vRegions.insert(m_vRegions.end(), Regions.begin(), Regions.end());
			if(!Overwrite)
			{
				m_aImages[m_Images++] = {Target, Fresh};
				m_Levels = std::max(m_Levels, Target.m_Levels);
			}
			m_aWrites[m_Writes++] = {Source, Index, First, Regions.size(), Overwrite};
		}

		template<typename TBarrier, typename TCopy, typename TBlit>
		void Flush(TBarrier &&Barrier, TCopy &&Copy, TBlit &&Blit)
		{
			if(!m_Writes)
				return;
			const auto Images = std::span(m_aImages).first(m_Images);
			std::array<VkImageMemoryBarrier, 2 * MAX_IMAGES> aBarriers;
			size_t Count = 0;
			constexpr auto Dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			constexpr auto Src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			constexpr auto Sample = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			constexpr auto Transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
			constexpr auto Fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			VkPipelineStageFlags Before = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
			for(const auto &[Target, Fresh] : Images)
			{
				if(!Fresh)
					Before |= Fragment | Transfer;
				aBarriers[Count++] = Target.Transition(0, Target.m_Levels, Fresh ? VK_IMAGE_LAYOUT_UNDEFINED : Sample, Dst,
					Fresh ? 0 : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
			}
			Barrier(Before, Transfer, std::span(aBarriers).first(Count));

			// 同一图像的后写覆盖前写，尤其是刚创建又局部更新的图集。不同图像不互相等待。
			for(const auto &Write : std::span(m_aWrites).first(m_Writes))
			{
				const auto &Target = m_aImages[Write.m_Target].m_Target;
				if(Write.m_Overwrite)
				{
					aBarriers[0] = Target.Transition(0, 1, Dst, Dst, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
					Barrier(Transfer, Transfer, std::span(aBarriers).first(1));
				}
				Copy(Write.m_Buffer, Target.m_Image, std::span(m_vRegions).subspan(Write.m_First, Write.m_Count));
			}

			// 每一层只依赖上一层。同一批中的所有纹理按层推进，共享一次阶段切换。
			for(uint32_t Level = 1; Level < m_Levels; ++Level)
			{
				Count = 0;
				for(const auto &Image : Images)
					if(Image.m_Target.m_Levels > Level)
						aBarriers[Count++] = Image.m_Target.Transition(Level - 1, 1, Dst, Src, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
				Barrier(Transfer, Transfer, std::span(aBarriers).first(Count));
				for(const auto &Image : Images)
					if(Image.m_Target.m_Levels > Level)
						Blit(Image.m_Target.m_Image, Image.m_Target.Downsample(Level));
			}

			Count = 0;
			for(const auto &Image : Images)
			{
				const auto &Target = Image.m_Target;
				if(Target.m_Levels > 1)
					aBarriers[Count++] = Target.Transition(0, Target.m_Levels - 1, Src, Sample, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
				aBarriers[Count++] = Target.Transition(Target.m_Levels - 1, 1, Dst, Sample, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
			}
			Barrier(Transfer, Fragment, std::span(aBarriers).first(Count));
			m_Images = 0;
			m_Writes = 0;
			m_Levels = 0;
			m_vRegions.clear();
		}
	};
}

#endif
