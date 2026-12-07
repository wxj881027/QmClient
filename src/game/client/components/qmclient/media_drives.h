#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_DRIVES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_DRIVES_H

#include <cstdint>
#include <string>
#include <vector>

// 目录选择器的“此电脑”根视图：只枚举可以浏览的卷，并按平台提供容量。
namespace qmclient::media_drives
{
	struct SDriveInfo
	{
		std::string m_Root; // 统一以 '/' 结尾，例如 "C:/"
		std::string m_Label; // 卷标，可能为空
		bool m_HasUsage = false;
		uint64_t m_FreeBytes = 0;
		uint64_t m_TotalBytes = 0;
	};

	std::vector<SDriveInfo> Enumerate();

	// 固定一位小数；单位只在 GB/MB/KB 之间切换，不参与本地化。
	std::string FormatByteSize(uint64_t Bytes);
} // namespace qmclient::media_drives

#endif
