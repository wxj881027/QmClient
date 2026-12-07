#include "media_drives.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#include <windows.h>
#elif defined(CONF_FAMILY_UNIX)
#include <sys/statvfs.h>
#endif

#include <algorithm>
#include <cctype>
#include <iterator>
#include <utility>

namespace qmclient::media_drives
{
	std::string FormatByteSize(uint64_t Bytes)
	{
		constexpr double KIB = 1024.0;
		constexpr double MIB = KIB * 1024.0;
		constexpr double GIB = MIB * 1024.0;
		char aBuffer[64];
		if(Bytes >= (uint64_t)GIB)
			str_format(aBuffer, sizeof(aBuffer), "%.1f GB", (double)Bytes / GIB);
		else if(Bytes >= (uint64_t)MIB)
			str_format(aBuffer, sizeof(aBuffer), "%.1f MB", (double)Bytes / MIB);
		else
			str_format(aBuffer, sizeof(aBuffer), "%.1f KB", (double)Bytes / KIB);
		return aBuffer;
	}

	std::vector<SDriveInfo> Enumerate()
	{
		std::vector<SDriveInfo> vDrives;
#if defined(CONF_FAMILY_WINDOWS)
		const DWORD Mask = GetLogicalDrives();
		for(char Letter = 'A'; Letter <= 'Z'; ++Letter)
		{
			if((Mask & (1u << (Letter - 'A'))) == 0)
				continue;
			wchar_t aRootW[4] = {(wchar_t)Letter, L':', L'\\', L'\0'};
			const UINT Type = GetDriveTypeW(aRootW);
			// 映射的网络盘同样以盘符出现，允许用户把输出目录放到网络位置；
			// 光驱等只读卷没有意义，继续过滤。
			if(Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE && Type != DRIVE_RAMDISK && Type != DRIVE_REMOTE)
				continue;
			ULARGE_INTEGER FreeAvailable, Total, TotalFree;
			if(!GetDiskFreeSpaceExW(aRootW, &FreeAvailable, &Total, &TotalFree))
				continue;

			SDriveInfo Drive;
			char aRoot[4] = {Letter, ':', '/', '\0'};
			Drive.m_Root = aRoot;
			Drive.m_HasUsage = true;
			Drive.m_FreeBytes = FreeAvailable.QuadPart;
			Drive.m_TotalBytes = Total.QuadPart;

			wchar_t aVolumeName[MAX_PATH + 1];
			if(GetVolumeInformationW(aRootW, aVolumeName, (DWORD)std::size(aVolumeName), nullptr, nullptr, nullptr, nullptr, 0))
			{
				const auto Label = windows_wide_to_utf8(aVolumeName);
				if(Label.has_value())
				{
					Drive.m_Label = *Label;
					const auto Begin = std::find_if_not(Drive.m_Label.begin(), Drive.m_Label.end(), [](unsigned char Char) { return std::isspace(Char) != 0; });
					const auto End = std::find_if_not(Drive.m_Label.rbegin(), Drive.m_Label.rend(), [](unsigned char Char) { return std::isspace(Char) != 0; }).base();
					Drive.m_Label = Begin < End ? std::string(Begin, End) : std::string();
				}
			}
			vDrives.push_back(std::move(Drive));
		}
#elif defined(CONF_FAMILY_UNIX)
		SDriveInfo Root;
		Root.m_Root = "/";
		struct statvfs Stat;
		if(statvfs("/", &Stat) == 0)
		{
			Root.m_HasUsage = true;
			Root.m_FreeBytes = (uint64_t)Stat.f_bavail * (uint64_t)Stat.f_frsize;
			Root.m_TotalBytes = (uint64_t)Stat.f_blocks * (uint64_t)Stat.f_frsize;
		}
		vDrives.push_back(std::move(Root));
#endif
		return vDrives;
	}
} // namespace qmclient::media_drives
