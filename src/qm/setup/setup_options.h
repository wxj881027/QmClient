#ifndef QM_SETUP_SETUP_OPTIONS_H
#define QM_SETUP_SETUP_OPTIONS_H

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

namespace QmSetup
{
	inline bool IsCancelled(unsigned ExitCode, bool CancellationRequested)
	{
		// Inno 的代码 5 同时表示取消和文件错误后的中止，不能一律显示为用户取消。
		return ExitCode == 2 || (ExitCode == 5 && CancellationRequested);
	}

	template<typename TCanCancel, typename TConfirm>
	bool ConfirmCancellation(TCanCancel CanCancel, TConfirm Confirm)
	{
		// 模态确认期间会处理安装完成消息，返回时需要重新检查。
		return CanCancel() && Confirm() && CanCancel();
	}

	inline std::wstring Lower(std::wstring Value)
	{
		std::transform(Value.begin(), Value.end(), Value.begin(), [](wchar_t Character) { return static_cast<wchar_t>(std::towlower(Character)); });
		return Value;
	}

	inline std::wstring NormalizeInstallDirectory(std::wstring Directory)
	{
		const size_t First = Directory.find_first_not_of(L" \t\r\n");
		if(First == std::wstring::npos)
			return {};
		const size_t Last = Directory.find_last_not_of(L" \t\r\n");
		Directory = Directory.substr(First, Last - First + 1);
		while(Directory.size() > 3 && (Directory.back() == L'\\' || Directory.back() == L'/'))
			Directory.pop_back();
		// 用户选择整个磁盘时补上应用目录，避免把客户端直接铺到磁盘根目录。
		const bool DriveRoot = Directory.size() == 3 && std::iswalpha(Directory[0]) && Directory[1] == L':' &&
				       (Directory[2] == L'\\' || Directory[2] == L'/');
		if(DriveRoot)
			Directory += L"QmClient";
		return Directory;
	}

	struct SOptions
	{
		bool m_UseNativeUi = true;
		bool m_AutoUpdate = false;
		std::wstring m_Directory;
		std::vector<std::wstring> m_vArguments;
	};

	inline SOptions ParseOptions(const std::vector<std::wstring> &vArguments)
	{
		SOptions Options;
		Options.m_vArguments = vArguments;
		for(const auto &Argument : vArguments)
		{
			const auto Name = Lower(Argument);
			if(Name.rfind(L"/dir=", 0) == 0)
				Options.m_Directory = Argument.substr(5);
			else if(Name == L"/qmautoupdate=1")
				Options.m_AutoUpdate = true;
			else if(Name != L"/noicons" && Name != L"/norestart" && Name != L"/closeapplications" && Name != L"/norestartapplications" &&
				Name != L"/sp-" && Name != L"/lang=zh_cn" && Name.rfind(L"/log=", 0) != 0)
				// 静默更新、帮助与高级安装参数完整交给原有内核处理。
				Options.m_UseNativeUi = false;
		}
		// 由 Inno 展开最终目录，安装完成后也从实际目录启动。
		if(Options.m_Directory.rfind(L"expand:", 0) == 0)
			Options.m_UseNativeUi = false;
		return Options;
	}

	inline std::wstring QuoteArgument(const std::wstring &Argument)
	{
		std::wstring Result = L"\"";
		size_t Slashes = 0;
		for(const wchar_t Character : Argument)
		{
			if(Character == L'\\')
			{
				++Slashes;
				continue;
			}
			Result.append(Character == L'"' ? Slashes * 2 + 1 : Slashes, L'\\');
			Result += Character;
			Slashes = 0;
		}
		// Inno 把结束引号前的反斜杠按普通字符读取。
		Result.append(Slashes, L'\\');
		Result += L'"';
		return Result;
	}

	inline std::wstring CommandLine(const std::vector<std::wstring> &vArguments)
	{
		std::wstring Result;
		for(const auto &Argument : vArguments)
		{
			if(!Result.empty())
				Result += L' ';
			Result += QuoteArgument(Argument);
		}
		return Result;
	}

	inline std::vector<std::wstring> NativeArguments(const SOptions &Options, const std::wstring &Directory, bool DesktopIcon, bool Tools, bool MediaHooks)
	{
		std::vector<std::wstring> vResult;
		for(const auto &Argument : Options.m_vArguments)
		{
			if(Lower(Argument).rfind(L"/dir=", 0) != 0)
				vResult.push_back(Argument);
		}
		std::vector<std::wstring> vTasks;
		if(DesktopIcon)
			vTasks.push_back(L"desktopicon");
		if(Tools)
			vTasks.push_back(L"tools");
		if(MediaHooks)
			vTasks.push_back(L"mediahooks");
		std::wstring Tasks;
		for(const auto &Task : vTasks)
		{
			if(!Tasks.empty())
				Tasks += L',';
			Tasks += Task;
		}
		vResult.insert(vResult.end(), {L"/VERYSILENT", L"/SUPPRESSMSGBOXES", L"/SP-", L"/NORESTART", L"/NORESTARTAPPLICATIONS", L"/DIR=" + Directory, L"/TASKS=" + Tasks});
		return vResult;
	}
}

#endif // QM_SETUP_SETUP_OPTIONS_H
