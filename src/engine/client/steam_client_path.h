#ifndef ENGINE_CLIENT_STEAM_CLIENT_PATH_H
#define ENGINE_CLIENT_STEAM_CLIENT_PATH_H

#include <base/system.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

enum class ESteamClientPlatform
{
	WINDOWS,
	MACOS,
	UNIX,
};

namespace steam_path
{
	using CPath = std::array<char, 1024>;

	inline bool Fits(std::string_view Path, const char *pBuffer, int BufferSize) noexcept
	{
		return pBuffer && BufferSize > 0 && !Path.empty() && Path.size() < static_cast<size_t>(BufferSize) && Path.find('\0') == std::string_view::npos;
	}

	// 完整路径与终止符均可容纳才发布，失败不改已有输出。
	inline bool Copy(std::string_view Path, char *pBuffer, int BufferSize) noexcept
	{
		if(!Fits(Path, pBuffer, BufferSize))
			return false;
		std::memmove(pBuffer, Path.data(), Path.size());
		pBuffer[Path.size()] = '\0';
		return true;
	}

	// 先验证容量，避免对已截断的候选执行存在性查询。
	template<typename TValidate>
	bool Accept(const char *pPath, char *pBuffer, int BufferSize, TValidate &&Validate)
	{
		if(!pPath || !Fits(pPath, pBuffer, BufferSize) || !Validate(pPath))
			return false;
		return Copy(pPath, pBuffer, BufferSize);
	}

	inline std::optional<CPath> Join(std::string_view Base, std::string_view Suffix) noexcept
	{
		CPath Path{};
		if(Base.empty() || Base.size() >= Path.size() || Suffix.size() >= Path.size() - Base.size() || Base.find('\0') != std::string_view::npos || Suffix.find('\0') != std::string_view::npos)
			return std::nullopt;
		std::memcpy(Path.data(), Base.data(), Base.size());
		if(!Suffix.empty())
			std::memcpy(Path.data() + Base.size(), Suffix.data(), Suffix.size());
		return Path;
	}

	// 自动发现保留既有引号/空白与exe判定；完整追加后再检查文件。
	inline std::optional<CPath> WindowsCandidate(const char *pCandidate) noexcept
	{
		if(!pCandidate)
			return std::nullopt;
		std::string_view Candidate(pCandidate);
		while(!Candidate.empty() && (Candidate.front() == '"' || Candidate.front() == ' '))
			Candidate.remove_prefix(1);
		while(!Candidate.empty() && (Candidate.back() == '"' || Candidate.back() == ' '))
			Candidate.remove_suffix(1);
		// 尾部可能有被裁去的引号，后缀比较不能读取view之外的字符。
		const bool ExeSuffix = Candidate.size() >= 4 && str_comp_nocase_num(Candidate.data() + Candidate.size() - 4, ".exe", 4) == 0;
		auto Path = Join(Candidate, ExeSuffix ? std::string_view{} : std::string_view{"\\steam.exe"});
		if(Path)
			std::replace(Path->begin(), Path->end(), '/', '\\');
		return Path;
	}
}

// 手动输入可以写「可执行文件 + 启动参数」：先把第一个引号/空白界定的路径 token
// 与其后的参数拆开；参数里出现换行视为整行无效，避免把多行内容当命令行透传。
inline bool SplitSteamManualLaunchText(const char *pInput, std::string &OutPathToken, std::string &OutArguments)
{
	OutPathToken.clear();
	OutArguments.clear();
	if(pInput == nullptr)
		return false;
	std::string_view Input(pInput);
	const size_t Start = Input.find_first_not_of(" \t");
	if(Start == std::string::npos)
		return false;
	Input = Input.substr(Start, Input.find_last_not_of(" \t") - Start + 1);
	std::string_view Rest;
	if(Input.front() == '"')
	{
		const size_t CloseQuote = Input.find('"', 1);
		if(CloseQuote == std::string_view::npos)
			return false;
		OutPathToken = std::string(Input.substr(1, CloseQuote - 1));
		Rest = Input.substr(CloseQuote + 1);
	}
	else
	{
		const size_t Separator = Input.find_first_of(" \t");
		OutPathToken = std::string(Input.substr(0, Separator));
		Rest = Separator == std::string_view::npos ? std::string_view{} : Input.substr(Separator);
	}
	const size_t ArgsBegin = Rest.find_first_not_of(" \t");
	if(ArgsBegin != std::string_view::npos)
	{
		Rest = Rest.substr(ArgsBegin, Rest.find_last_not_of(" \t") - ArgsBegin + 1);
		if(Rest.find_first_of("\r\n") != std::string_view::npos)
			return false;
		OutArguments = std::string(Rest);
	}
	return !OutPathToken.empty();
}

struct SSteamManualLaunch
{
	std::string m_Path;
	std::string m_Arguments;
	bool Valid() const { return !m_Path.empty(); }
};

// 已拆出的路径 token 按平台规则校验（带空格路径已由引号界定，不再按空白拆）。
inline std::string ValidateSteamManualPathToken(std::string Path, ESteamClientPlatform Platform)
{
	if(Path.size() >= 1024 || Path.find_first_of("\"\r\n") != std::string::npos)
		return {};
	if(Platform == ESteamClientPlatform::WINDOWS)
	{
		std::replace(Path.begin(), Path.end(), '/', '\\');
		const bool DriveLetter = (Path[0] >= 'A' && Path[0] <= 'Z') || (Path[0] >= 'a' && Path[0] <= 'z');
		if(Path.size() < 3 || !DriveLetter || Path[1] != ':' || Path[2] != '\\')
			return {};
		const size_t Separator = Path.find_last_of('\\');
		if(str_comp_nocase(Path.c_str() + Separator + 1, "steam.exe") != 0)
			return {};
	}
	else
	{
		if(Path[0] != '/')
			return {};
		const std::string Filename = Path.substr(Path.find_last_of('/') + 1);
		if(Platform == ESteamClientPlatform::MACOS ? Filename != "Steam.app" : Filename != "steam" && Filename != "steam.sh")
			return {};
	}
	return Path;
}

// 手动路径只接受客户端文件本身（可带启动参数），不把相对路径交给进程启动器。
inline std::string SteamManualPathCandidate(const char *pInput, ESteamClientPlatform Platform)
{
	std::string PathToken;
	std::string Arguments;
	if(!SplitSteamManualLaunchText(pInput, PathToken, Arguments))
		return {};
	return ValidateSteamManualPathToken(std::move(PathToken), Platform);
}

// 拆出已验证的可执行文件路径与用户填写的启动参数；无参数时 m_Arguments 为空。
inline SSteamManualLaunch ParseSteamManualLaunch(const char *pInput, ESteamClientPlatform Platform)
{
	SSteamManualLaunch Launch;
	std::string PathToken;
	std::string Arguments;
	if(!SplitSteamManualLaunchText(pInput, PathToken, Arguments))
		return Launch;
	Launch.m_Path = ValidateSteamManualPathToken(PathToken, Platform);
	if(Launch.Valid())
		Launch.m_Arguments = std::move(Arguments);
	return Launch;
}

#endif
