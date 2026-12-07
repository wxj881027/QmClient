#include "media_migration.h"

#include <base/windows.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace qmclient::media_migration
{
	bool PathIsLink(const std::string &Path)
	{
#if defined(CONF_FAMILY_WINDOWS)
		const std::wstring Wide = windows_utf8_to_wide(Path.c_str());
		const DWORD Attributes = GetFileAttributesW(Wide.c_str());
		return Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
		struct stat Stat;
		return lstat(Path.c_str(), &Stat) == 0 && S_ISLNK(Stat.st_mode);
#endif
	}
} // namespace qmclient::media_migration
