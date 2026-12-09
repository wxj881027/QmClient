#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_VOLUME_LOGIC_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MEDIA_VOLUME_LOGIC_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace QmMediaVolume
{

	inline bool SameIdentity(std::string_view Left, std::string_view Right, bool Path = false)
	{
		if(Left.empty() || Left.size() != Right.size())
			return false;
		const auto Normalize = [Path](unsigned char Character) {
			if(Path && Character == '\\')
				return static_cast<int>('/');
			return Character >= 'A' && Character <= 'Z' ? Character + ('a' - 'A') : Character;
		};
		for(size_t Index = 0; Index < Left.size(); ++Index)
			if(Normalize(Left[Index]) != Normalize(Right[Index]))
				return false;
		return true;
	}

	inline bool MatchesPlayer(std::string_view Source, std::string_view AppId, std::string_view Executable)
	{
		if(SameIdentity(Source, AppId))
			return true;
		if(Source.find('!') != std::string_view::npos)
			return false;

		// SMTC 可以上报文件名或完整路径。显式路径必须与进程路径相同。
		constexpr std::string_view SEPARATORS = "/\\";
		const bool SourceIsPath = Source.find_first_of(SEPARATORS) != std::string_view::npos;
		if(!SourceIsPath)
		{
			const size_t Separator = Executable.find_last_of(SEPARATORS);
			if(Separator != std::string_view::npos)
				Executable.remove_prefix(Separator + 1);
		}
		const auto HasExeSuffix = [](std::string_view Name) {
			return Name.size() > 4 && SameIdentity(Name.substr(Name.size() - 4), ".exe");
		};
		if(!HasExeSuffix(Executable))
			return false;
		if(!HasExeSuffix(Source))
			Executable.remove_suffix(4);
		return SameIdentity(Source, Executable, SourceIsPath);
	}

	struct SRequest
	{
		uint64_t m_Generation = 0;
		float m_Level = 0.0f;
	};

	class CPendingVolume
	{
		std::optional<SRequest> m_Request;

	public:
		void Set(uint64_t Generation, float Level)
		{
			if(Generation != 0 && std::isfinite(Level))
				m_Request = SRequest{Generation, std::clamp(Level, 0.0f, 1.0f)};
		}
		std::optional<SRequest> Take(uint64_t Generation)
		{
			const auto Request = m_Request;
			m_Request.reset();
			return Request && Request->m_Generation == Generation ? Request : std::nullopt;
		}
		void Reset() { m_Request.reset(); }
	};

}
#endif
