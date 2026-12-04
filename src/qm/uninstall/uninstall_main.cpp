#if !defined(_WIN32)
#error QmClient-Uninstaller is Windows-only
#endif

// 工程全局带 /DNOGDI，自绘窗口需要 wingdi.h 的声明。
#ifdef NOGDI
#undef NOGDI
#endif

#include <windows.h>

#include <objbase.h>
#include <qm/update/update_window.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace
{
	namespace fs = std::filesystem;

	bool g_English = false;

	const wchar_t *Tr(const wchar_t *pChinese, const wchar_t *pEnglish)
	{
		return g_English ? pEnglish : pChinese;
	}

	std::wstring FormatWindowsError(DWORD Error)
	{
		wchar_t *pMessage = nullptr;
		FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			nullptr, Error, 0, reinterpret_cast<wchar_t *>(&pMessage), 0, nullptr);
		const std::unique_ptr<wchar_t, decltype(&LocalFree)> Message(pMessage, LocalFree);
		std::wstring Result = Message ? Message.get() : Tr(L"Windows 操作失败", L"Windows operation failed");
		while(!Result.empty() && (Result.back() == L'\r' || Result.back() == L'\n'))
			Result.pop_back();
		Result += L" (" + std::to_wstring(Error) + L")";
		return Result;
	}

	std::wstring Widen(const std::string &Value)
	{
		if(Value.empty())
			return {};
		for(const UINT CodePage : {CP_UTF8, CP_ACP})
		{
			const int Length = MultiByteToWideChar(CodePage, 0, Value.data(), static_cast<int>(Value.size()), nullptr, 0);
			if(Length <= 0)
				continue;
			std::wstring Result(static_cast<size_t>(Length), L'\0');
			MultiByteToWideChar(CodePage, 0, Value.data(), static_cast<int>(Value.size()), Result.data(), Length);
			return Result;
		}
		return L"unknown error";
	}

	bool SamePath(const fs::path &Left, const fs::path &Right)
	{
		return CompareStringOrdinal(Left.native().c_str(), -1, Right.native().c_str(), -1, TRUE) == CSTR_EQUAL;
	}

	fs::path ModulePath()
	{
		std::vector<wchar_t> Buffer(32768);
		const DWORD Length = GetModuleFileNameW(nullptr, Buffer.data(), static_cast<DWORD>(Buffer.size()));
		if(Length == 0 || Length >= Buffer.size())
			return {};
		return fs::path(std::wstring(Buffer.data(), Length));
	}

	void SetSafeCurrentDirectory()
	{
		std::vector<wchar_t> Buffer(32768);
		const DWORD Length = GetTempPathW(static_cast<DWORD>(Buffer.size()), Buffer.data());
		if(Length > 0 && Length < Buffer.size() && SetCurrentDirectoryW(Buffer.data()))
			return;
		SetCurrentDirectoryW(L"C:\\");
	}

	bool HasArgument(const wchar_t *pCommandLine, const wchar_t *pArgument)
	{
		if(pCommandLine == nullptr)
			return false;
		int Count = 0;
		wchar_t **ppArguments = CommandLineToArgvW(pCommandLine, &Count);
		bool Found = false;
		for(int Index = 0; ppArguments != nullptr && Index < Count && !Found; ++Index)
			Found = _wcsicmp(ppArguments[Index], pArgument) == 0;
		if(ppArguments != nullptr)
			LocalFree(ppArguments);
		return Found;
	}

	bool IsClientRunning(const fs::path &Directory)
	{
		const HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if(Snapshot == INVALID_HANDLE_VALUE)
			return false;
		PROCESSENTRY32W Entry{};
		Entry.dwSize = sizeof(Entry);
		bool Running = false;
		if(Process32FirstW(Snapshot, &Entry))
		{
			do
			{
				if(_wcsicmp(Entry.szExeFile, L"DDNet.exe") != 0 && _wcsicmp(Entry.szExeFile, L"DDNet-Server.exe") != 0)
					continue;
				if(Entry.th32ProcessID == GetCurrentProcessId())
					continue;
				const HANDLE Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Entry.th32ProcessID);
				if(Process == nullptr)
					continue;
				std::vector<wchar_t> Buffer(32768);
				DWORD Size = static_cast<DWORD>(Buffer.size());
				if(QueryFullProcessImageNameW(Process, 0, Buffer.data(), &Size))
				{
					const fs::path Executable(Buffer.data());
					if(_wcsicmp(Executable.parent_path().c_str(), Directory.c_str()) == 0)
						Running = true;
				}
				CloseHandle(Process);
			} while(!Running && Process32NextW(Snapshot, &Entry));
		}
		CloseHandle(Snapshot);
		return Running;
	}

	DWORD RunProcess(const std::wstring &Executable, const std::wstring &CommandLine, const std::wstring &WorkingDirectory, std::wstring &Error)
	{
		STARTUPINFOW Startup{};
		Startup.cb = sizeof(Startup);
		PROCESS_INFORMATION Process{};
		std::wstring MutableCommandLine = CommandLine;
		if(!CreateProcessW(Executable.c_str(), MutableCommandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
			   nullptr, WorkingDirectory.c_str(), &Startup, &Process))
		{
			Error = FormatWindowsError(GetLastError());
			return 1;
		}
		CloseHandle(Process.hThread);
		const DWORD Wait = WaitForSingleObject(Process.hProcess, INFINITE);
		DWORD ExitCode = 1;
		if(Wait != WAIT_OBJECT_0)
			Error = FormatWindowsError(GetLastError());
		else if(!GetExitCodeProcess(Process.hProcess, &ExitCode))
			Error = FormatWindowsError(GetLastError());
		CloseHandle(Process.hProcess);
		return ExitCode;
	}

	bool RemoveDirectoryContents(const fs::path &Directory, const fs::path &Self, std::wstring &Error)
	{
		for(int Attempt = 0; Attempt < 150; ++Attempt)
		{
			std::error_code IterateError;
			for(fs::directory_iterator It(Directory, IterateError), End; !IterateError && It != End; It.increment(IterateError))
			{
				if(SamePath(It->path(), Self))
					continue;
				std::error_code RemoveError;
				fs::remove_all(It->path(), RemoveError);
				if(RemoveError)
					Error = It->path().wstring() + L": " + Widen(RemoveError.message());
			}
			if(IterateError)
				Error = Directory.wstring() + L": " + Widen(IterateError.message());

			bool Remaining = false;
			std::error_code RemainingError;
			for(fs::directory_iterator It(Directory, RemainingError), End; !RemainingError && It != End; It.increment(RemainingError))
			{
				if(!SamePath(It->path(), Self))
				{
					Remaining = true;
					break;
				}
			}
			if(!Remaining && !RemainingError)
				return true;
			Sleep(100);
		}
		return false;
	}

	void ScheduleSelfDelete(const fs::path &Directory)
	{
		wchar_t aTempPath[32768]{};
		const DWORD TempLength = GetTempPathW(static_cast<DWORD>(std::size(aTempPath)), aTempPath);
		if(TempLength == 0 || TempLength >= std::size(aTempPath))
			return;
		wchar_t aComSpec[32768]{};
		const DWORD ComSpecLength = GetEnvironmentVariableW(L"ComSpec", aComSpec, static_cast<DWORD>(std::size(aComSpec)));
		if(ComSpecLength == 0 || ComSpecLength >= std::size(aComSpec))
			return;
		// 本进程退出后才删除目录；/s 会剥掉外层引号，内层目录引号原样交给 rmdir。
		const std::wstring CommandLine = L"\"" + std::wstring(aComSpec) + L"\" /d /s /c \"ping 127.0.0.1 -n 3 >nul & rmdir /s /q \"" + Directory.wstring() + L"\"\"";
		STARTUPINFOW Startup{};
		Startup.cb = sizeof(Startup);
		PROCESS_INFORMATION Process{};
		std::wstring MutableCommandLine = CommandLine;
		if(CreateProcessW(aComSpec, MutableCommandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
			   nullptr, aTempPath, &Startup, &Process))
		{
			CloseHandle(Process.hThread);
			CloseHandle(Process.hProcess);
		}
	}

	struct SResult
	{
		DWORD m_ExitCode = 1;
		std::wstring m_Error;
	};

	SResult RunUninstall(const fs::path &Directory)
	{
		SResult Result;
		if(IsClientRunning(Directory))
		{
			Result.m_Error = Tr(L"QmClient 仍在运行。请先关闭客户端，再重新运行卸载程序。", L"QmClient is still running. Close the client, then run the uninstaller again.");
			return Result;
		}
		const fs::path Engine = Directory / L"unins000.exe";
		if(!fs::is_regular_file(Engine))
		{
			Result.m_Error = Tr(L"安装目录中缺少卸载引擎，无法完成卸载。", L"The uninstall engine is missing from the installation directory.");
			return Result;
		}
		std::wstring Error;
		const std::wstring CommandLine = L"\"" + Engine.wstring() + L"\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS";
		const DWORD ExitCode = RunProcess(Engine.wstring(), CommandLine, Directory.wstring(), Error);
		if(ExitCode != 0)
		{
			Result.m_ExitCode = ExitCode;
			Result.m_Error = Error.empty() ? Tr(L"卸载引擎未能完成卸载。", L"The uninstall engine did not finish.") : Error;
			return Result;
		}
		// Inno 会在退出后异步删除自身；等它放开文件，再清理 storage.cfg 等残留。
		for(int Attempt = 0; Attempt < 100 && fs::exists(Engine); ++Attempt)
			Sleep(50);
		const fs::path Self = ModulePath();
		if(!RemoveDirectoryContents(Directory, Self, Error))
		{
			Result.m_Error = Tr(L"安装目录仍有文件无法删除：", L"Some files in the installation directory could not be removed: ") + Error;
			return Result;
		}
		Result.m_ExitCode = 0;
		return Result;
	}

	void PumpMessages()
	{
		MSG Message;
		while(PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
		{
			if(Message.message == WM_QUIT)
				continue;
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
	}

	void WaitForWorker(const std::atomic<bool> &Finished)
	{
		while(!Finished.load(std::memory_order_acquire))
		{
			PumpMessages();
			if(QmUpdateUi::NeedsFrame())
				QmUpdateUi::FrameTick();
			else
				Sleep(5);
		}
	}

	void WaitForDemo(double Seconds)
	{
		const auto End = std::chrono::steady_clock::now() + std::chrono::duration<double>(Seconds);
		while(std::chrono::steady_clock::now() < End)
		{
			PumpMessages();
			if(QmUpdateUi::NeedsFrame())
				QmUpdateUi::FrameTick();
			else
				Sleep(5);
		}
	}
}

int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE, PWSTR pCmdLine, int)
{
	g_English = PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_CHINESE;
	SetSafeCurrentDirectory();
	const fs::path Self = ModulePath();
	const fs::path Directory = Self.parent_path();
	const bool Silent = HasArgument(pCmdLine, L"/SILENT") || HasArgument(pCmdLine, L"/VERYSILENT");
	const bool Demo = HasArgument(pCmdLine, L"--demo");
	const bool DemoAuto = HasArgument(pCmdLine, L"--demo-auto");
	if(Silent)
	{
		const SResult Result = RunUninstall(Directory);
		if(Result.m_ExitCode == 0)
			ScheduleSelfDelete(Directory);
		return static_cast<int>(Result.m_ExitCode);
	}

	const HRESULT ComResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	const HWND Window = QmUpdateUi::CreateOperation(
		Instance,
		Tr(L"QmClient 卸载程序", L"QmClient Uninstall"),
		Tr(L"卸载 QmClient", L"Uninstall QmClient"),
		Tr(L"将移除安装目录中的 QmClient 文件。", L"QmClient files in the installation directory will be removed."),
		L"",
		g_English);
	if(Window == nullptr)
	{
		if(SUCCEEDED(ComResult))
			CoUninitialize();
		return static_cast<int>(RunUninstall(Directory).m_ExitCode);
	}

	QmUpdateUi::ShowActions(
		Tr(L"确定要卸载 QmClient 吗？\n\n安装目录中的文件会被删除，用户配置将保留。",
			L"Uninstall QmClient?\n\nFiles in the installation directory will be removed. Your user configuration will be kept."),
		Tr(L"卸载", L"Uninstall"),
		Tr(L"取消", L"Cancel"));
	if(DemoAuto)
	{
		WaitForDemo(1.5);
	}
	else if(QmUpdateUi::RunActionLoop() != QmUpdateUi::EAction::PRIMARY)
	{
		DestroyWindow(Window);
		if(SUCCEEDED(ComResult))
			CoUninitialize();
		return 2;
	}
	if(Demo || DemoAuto)
	{
		QmUpdateUi::HideActions();
		QmUpdateUi::SetWriting(true);
		QmUpdateUi::SetIndeterminateLabel(Tr(L"正在卸载", L"Uninstalling"));
		QmUpdateUi::SetStatus(Tr(L"正在卸载 QmClient…", L"Uninstalling QmClient…"), true);
		WaitForDemo(1.2);
		QmUpdateUi::SetIndeterminateLabel(Tr(L"正在清理", L"Cleaning"));
		QmUpdateUi::SetStatus(Tr(L"正在清理安装目录…", L"Cleaning the installation directory…"), true);
		WaitForDemo(1.2);
		QmUpdateUi::SetWriting(false);
		QmUpdateUi::ShowActions(
			Tr(L"QmClient 已从计算机中移除。", L"QmClient has been removed from this computer."),
			Tr(L"完成", L"Finish"),
			nullptr);
		if(DemoAuto)
			WaitForDemo(5.0);
		else
			QmUpdateUi::RunActionLoop();
		DestroyWindow(Window);
		if(SUCCEEDED(ComResult))
			CoUninitialize();
		return 0;
	}

	QmUpdateUi::HideActions();
	QmUpdateUi::SetWriting(true);
	QmUpdateUi::SetIndeterminateLabel(Tr(L"正在卸载", L"Uninstalling"));
	QmUpdateUi::SetStatus(Tr(L"正在卸载 QmClient…", L"Uninstalling QmClient…"), true);
	std::atomic<bool> Finished{false};
	SResult Result;
	std::thread Worker([&] {
		Result = RunUninstall(Directory);
		Finished.store(true, std::memory_order_release);
	});
	WaitForWorker(Finished);
	Worker.join();
	QmUpdateUi::SetWriting(false);

	if(Result.m_ExitCode == 0)
	{
		QmUpdateUi::ShowActions(
			Tr(L"QmClient 已从计算机中移除。", L"QmClient has been removed from this computer."),
			Tr(L"完成", L"Finish"),
			nullptr);
		QmUpdateUi::RunActionLoop();
		ScheduleSelfDelete(Directory);
	}
	else
	{
		QmUpdateUi::ShowActions(Result.m_Error.c_str(), Tr(L"关闭", L"Close"), nullptr);
		QmUpdateUi::RunActionLoop();
	}
	DestroyWindow(Window);
	if(SUCCEEDED(ComResult))
		CoUninitialize();
	return Result.m_ExitCode == 0 ? 0 : 1;
}
