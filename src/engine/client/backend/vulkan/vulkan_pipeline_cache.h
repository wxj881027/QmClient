#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_PIPELINE_CACHE_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_PIPELINE_CACHE_H

#include <base/io.h>
#include <engine/storage.h>

#include <vulkan/vulkan_core.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <zlib.h>

// 仅保存本机驱动生成的数据。缓存不参与设备选择、着色器选择或管线正确性判断。
// https://docs.vulkan.org/samples/latest/samples/performance/pipeline_cache/README.html
class CQmVulkanPipelineCache
{
public:
	static constexpr unsigned MAX_BYTES = 32u * 1024 * 1024;
	using THeader = std::array<uint32_t, 8>;

	// 文件头和驱动头分别核对，避免把截断文件或另一套 ABI 的数据传给驱动。
	static std::optional<THeader> Describe(const VkPhysicalDeviceProperties &Properties, std::span<const uint8_t> Bytes)
	{
		VkPipelineCacheHeaderVersionOne Driver{};
		if(Bytes.size() <= sizeof(Driver) || Bytes.size() > MAX_BYTES)
			return std::nullopt;
		std::memcpy(&Driver, Bytes.data(), sizeof(Driver));
		if(Driver.headerSize != sizeof(Driver) || Driver.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
			Driver.vendorID != Properties.vendorID || Driver.deviceID != Properties.deviceID ||
			std::memcmp(Driver.pipelineCacheUUID, Properties.pipelineCacheUUID, VK_UUID_SIZE) != 0)
			return std::nullopt;
		const auto Size = static_cast<unsigned>(Bytes.size());
		return THeader{0x514d564b, 1, sizeof(void *), Properties.driverVersion, Properties.apiVersion, Size,
			static_cast<uint32_t>(crc32(0, Bytes.data(), Size)), 0};
	}

	static std::span<const uint8_t> Decode(const VkPhysicalDeviceProperties &Properties, std::span<const uint8_t> File)
	{
		if(File.size() <= sizeof(THeader))
			return {};
		THeader Header;
		std::memcpy(Header.data(), File.data(), sizeof(Header));
		const auto Payload = File.subspan(sizeof(Header));
		if(Header[3] != Properties.driverVersion || Header[5] != Payload.size() || Describe(Properties, Payload) != Header)
			return {};
		return Payload;
	}

private:
	static constexpr const char *PATH = "cache/qm-vulkan-pipelines.bin";
	VkPipelineCache m_Handle = VK_NULL_HANDLE;
	std::optional<THeader> m_Loaded;

public:
	CQmVulkanPipelineCache() = default;
	CQmVulkanPipelineCache(const CQmVulkanPipelineCache &) = delete;
	CQmVulkanPipelineCache &operator=(const CQmVulkanPipelineCache &) = delete;
	VkPipelineCache Handle() const { return m_Handle; }

	// 只在设备初始化时读取。失败时尝试空缓存，缓存创建失败仍允许常规管线创建。
	template<typename F>
	[[nodiscard]] VkResult Open(IStorage &Storage, VkDevice Device, const VkPhysicalDeviceProperties &Properties, F Create)
	{
		if(m_Handle != VK_NULL_HANDLE)
			return VK_SUCCESS;
		void *pData = nullptr;
		unsigned Size = 0;
		const auto Result = Storage.ReadFileCheckedBounded(PATH, IStorage::TYPE_SAVE, &pData, &Size, MAX_BYTES + sizeof(THeader));
		std::unique_ptr<void, decltype(&std::free)> pOwned(pData, std::free);
		VkPipelineCacheCreateInfo Info{};
		Info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
		if(Result == IStorage::EReadFileResult::SUCCESS && pData)
		{
			const auto Bytes = Decode(Properties, {static_cast<const uint8_t *>(pData), Size});
			if(!Bytes.empty())
			{
				Info.initialDataSize = Bytes.size();
				Info.pInitialData = Bytes.data();
				VkPipelineCache Loaded = VK_NULL_HANDLE;
				const auto Status = Create(Device, &Info, nullptr, &Loaded);
				if(Status == VK_SUCCESS)
				{
					m_Handle = Loaded;
					std::memcpy(m_Loaded.emplace().data(), pData, sizeof(THeader));
					return VK_SUCCESS;
				}
				if(Status == VK_ERROR_DEVICE_LOST)
					return Status;
				Info.initialDataSize = 0;
				Info.pInitialData = nullptr;
			}
		}
		VkPipelineCache Empty = VK_NULL_HANDLE;
		const auto Status = Create(Device, &Info, nullptr, &Empty);
		if(Status == VK_SUCCESS)
			m_Handle = Empty;
		return Status;
	}

	template<typename F>
	void Save(IStorage &Storage, VkDevice Device, const VkPhysicalDeviceProperties &Properties, F Read)
	{
		size_t Size = 0;
		if(!m_Handle || Read(Device, m_Handle, &Size, nullptr) != VK_SUCCESS || !Size || Size > MAX_BYTES)
			return;
		std::unique_ptr<uint8_t, decltype(&std::free)> pData(static_cast<uint8_t *>(std::malloc(Size)), std::free);
		size_t Written = Size;
		if(!pData || Read(Device, m_Handle, &Written, pData.get()) != VK_SUCCESS || Written > Size)
			return;
		const auto Header = Describe(Properties, {pData.get(), Written});
		if(!Header || Header == m_Loaded || !Storage.CreateFolder("cache", IStorage::TYPE_SAVE))
			return;
		char aTemp[IO_MAX_PATH_LENGTH];
		IStorage::FormatTmpPath(aTemp, sizeof(aTemp), PATH);
		IOHANDLE File = Storage.OpenFile(aTemp, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return;
		const bool Complete = io_write(File, Header->data(), sizeof(THeader)) == sizeof(THeader) &&
				      io_write(File, pData.get(), static_cast<unsigned>(Written)) == Written && io_sync(File) == 0;
		if(io_close(File) != 0 || !Complete || !Storage.RenameFile(aTemp, PATH, IStorage::TYPE_SAVE, false))
			Storage.RemoveFile(aTemp, IStorage::TYPE_SAVE);
		else
			m_Loaded = Header;
	}

	template<typename F>
	void Close(VkDevice Device, F Destroy)
	{
		if(m_Handle != VK_NULL_HANDLE)
			Destroy(Device, std::exchange(m_Handle, VK_NULL_HANDLE), nullptr);
		m_Loaded.reset();
	}
};

#endif
