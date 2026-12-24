#if !defined(_WIN32)
#error QmClient-Updater is Windows-only
#endif

#include <engine/shared/qm_update.h>

// 全局编译选项带 NOGDI（游戏客户端不需要 GDI），而 wingdi.h 的内容整体被
// #ifndef NOGDI 包住；更新器的向导样式窗口要自己画，只能在本文件把这层关掉。
#ifdef NOGDI
#undef NOGDI
#endif
#include <windows.h>

#include <commctrl.h>
#include <qm/update/update_window.h>
#include <qm/update/updater_arguments.h>
#include <qm/update/updater_session.h>
#include <shellapi.h>
#include <wingdi.h>
#include <winver.h>

#include <atomic>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace
{
	constexpr ULONGLONG PARENT_EXIT_TIMEOUT_MS = 60'000;

	// 更新器是独立进程，读不到游戏内的语言设置：跟随 Windows 显示语言，
	// 中文系统走中文，其余一律英文。所有面向用户的文案都从这里取。
	bool g_ChineseUi = true;
	const wchar_t *Tr(const wchar_t *pChinese, const wchar_t *pEnglish) { return g_ChineseUi ? pChinese : pEnglish; }
	const wchar_t *WindowTitle() { return Tr(L"QmClient 更新", L"QmClient Update"); }

	void SetStatus(const wchar_t *pText, bool Indeterminate = true)
	{
		QmUpdateUi::SetStatus(pText, Indeterminate);
	}

	using THandle = std::unique_ptr<void, decltype(&CloseHandle)>;

	bool g_WaitingForParent = false;
	bool g_ParentWaitCancelled = false;

	// 统一的帧泵：需要动画时先出一条帧（Present 会跟进垂直同步，自带节拍），
	// 再把消息排空。渲染始终在界面线程完成，因此不需要任何跨线程同步。
	bool PumpMessages()
	{
		QmUpdateUi::FrameTick();
		MSG Message;
		while(PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
		{
			if(Message.message == WM_QUIT)
				return false;
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
		return true;
	}

	// 处理一条消息或等到下一拍。动画期间 Present 已经在给节拍，这里不等；
	// 空闲时阻塞到有消息，CPU 占用为零。
	void PumpWaitOnce(DWORD TimeoutMs)
	{
		if(QmUpdateUi::NeedsFrame())
			return;
		MsgWaitForMultipleObjectsEx(0, nullptr, TimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
	}

	enum class EParentWaitResult
	{
		EXITED,
		CANCELLED,
		TIMED_OUT,
		FAILED,
	};

	EParentWaitResult WaitForParent(DWORD ParentPid)
	{
		if(ParentPid == 0)
			return EParentWaitResult::EXITED;
		const THandle Parent(OpenProcess(SYNCHRONIZE, FALSE, ParentPid), CloseHandle);
		if(!Parent)
			return GetLastError() == ERROR_INVALID_PARAMETER ? EParentWaitResult::EXITED : EParentWaitResult::FAILED;
		const ULONGLONG Start = GetTickCount64();
		while(true)
		{
			if(!PumpMessages() || g_ParentWaitCancelled)
				return EParentWaitResult::CANCELLED;
			if(GetTickCount64() - Start >= PARENT_EXIT_TIMEOUT_MS)
				return EParentWaitResult::TIMED_OUT;
			// 等待画面的不确定进度会持续请求帧；动画分支也必须先轮询父进程句柄，
			// 否则父进程退出后仍会一直渲染直到超时。
			const DWORD PollResult = WaitForSingleObject(Parent.get(), 0);
			if(PollResult == WAIT_OBJECT_0)
				return EParentWaitResult::EXITED;
			if(PollResult == WAIT_FAILED)
				return EParentWaitResult::FAILED;
			// 动画期间不必再等：FrameTick 里的 Present 已经构成一条帧的节拍。
			// 空闲时同时等父进程与消息，既不空转也不会错过窗口交互。
			if(QmUpdateUi::NeedsFrame())
				continue;
			const HANDLE aHandles[1] = {Parent.get()};
			const DWORD Result = MsgWaitForMultipleObjectsEx(1, aHandles, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
			if(Result == WAIT_OBJECT_0)
				return EParentWaitResult::EXITED;
			if(Result == WAIT_OBJECT_0 + 1 || Result == WAIT_TIMEOUT)
				continue;
			return EParentWaitResult::FAILED;
		}
	}

	std::wstring CurrentExecutablePath()
	{
		wchar_t aPath[MAX_PATH * 4];
		const DWORD Length = GetModuleFileNameW(nullptr, aPath, static_cast<DWORD>(std::size(aPath)));
		return Length > 0 && Length < std::size(aPath) ? std::wstring(aPath, Length) : std::wstring();
	}

	bool ParseArguments(QmUpdate::SArguments &Arguments)
	{
		int Argc = 0;
		const std::unique_ptr<wchar_t *, decltype(&LocalFree)> pArgv(CommandLineToArgvW(GetCommandLineW(), &Argc), LocalFree);
		if(!pArgv)
			return false;
		const std::vector<std::wstring> ArgumentsList(pArgv.get(), pArgv.get() + Argc);
		return QmUpdate::ParseArguments(ArgumentsList, Arguments);
	}

	std::wstring QuoteArgument(const std::wstring &Value)
	{
		std::wstring Result = L"\"";
		unsigned Backslashes = 0;
		for(const wchar_t Character : Value)
		{
			if(Character == L'\\')
			{
				++Backslashes;
				continue;
			}
			if(Character == L'\"')
				Result.append(Backslashes * 2 + 1, L'\\');
			else
				Result.append(Backslashes, L'\\');
			Backslashes = 0;
			Result.push_back(Character);
		}
		Result.append(Backslashes * 2, L'\\');
		Result.push_back(L'\"');
		return Result;
	}

	// 更新器运行时客户端已经退出；无论成功、失败还是用户取消，都要把用户送回客户端，
	// 而不是留在桌面上自己找快捷方式。失败时客户端内的更新面板会显示「重试」。
	bool LaunchClient(const std::wstring &InstallPath)
	{
		const std::wstring ClientPath = std::filesystem::path(InstallPath) / L"DDNet.exe";
		SHELLEXECUTEINFOW Info{};
		Info.cbSize = sizeof(Info);
		Info.fMask = SEE_MASK_FLAG_NO_UI;
		Info.lpVerb = L"open";
		Info.lpFile = ClientPath.c_str();
		Info.lpDirectory = InstallPath.c_str();
		Info.nShow = SW_SHOWNORMAL;
		return ShellExecuteExW(&Info) != FALSE;
	}

	bool RelaunchElevated(const QmUpdate::SArguments &Arguments, const std::wstring &ExecutablePath)
	{
		std::wstring Parameters = L"--parent-pid 0";
		const auto AppendPath = [&](const wchar_t *pName, const std::wstring &Value) {
			Parameters.push_back(L' ');
			Parameters += pName;
			Parameters.push_back(L' ');
			Parameters += QuoteArgument(Value);
		};
		AppendPath(L"--package", Arguments.m_Package);
		AppendPath(L"--package-signature", Arguments.m_PackageSignature);
		AppendPath(L"--manifest", Arguments.m_Manifest);
		AppendPath(L"--manifest-signature", Arguments.m_ManifestSignature);
		AppendPath(L"--install", Arguments.m_Install);
		if(Arguments.m_Setup)
			Parameters += L" --setup";
		Parameters += L" --qm-elevated";
		SHELLEXECUTEINFOW Info{};
		Info.cbSize = sizeof(Info);
		Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
		Info.lpVerb = L"runas";
		Info.lpFile = ExecutablePath.c_str();
		Info.lpParameters = Parameters.c_str();
		Info.nShow = SW_SHOWNORMAL;
		if(!ShellExecuteExW(&Info))
			return false;
		if(Info.hProcess)
			CloseHandle(Info.hProcess);
		return true;
	}

	bool ToUtf8(const std::wstring &Value, std::string &Result)
	{
		const int Length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Value.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if(Length <= 0)
			return false;
		Result.resize(static_cast<size_t>(Length));
		if(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Value.c_str(), -1, Result.data(), Length, nullptr, nullptr) <= 0)
			return false;
		Result.resize(static_cast<size_t>(Length - 1));
		return true;
	}

	void ShowUpdateError(HWND Window, const char *pError, const wchar_t *pFallback)
	{
		wchar_t aMessage[1024];
		const bool Converted = *pError && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pError, -1, aMessage, static_cast<int>(std::size(aMessage))) > 0;
		MessageBoxW(Window, Converted ? aMessage : pFallback, WindowTitle(), MB_OK | MB_ICONERROR);
	}

	bool ReadInstalledVersion(const std::wstring &InstallPath, std::string &Version)
	{
		const std::wstring ClientPath = std::filesystem::path(InstallPath) / L"DDNet.exe";
		DWORD Handle = 0;
		const DWORD InfoSize = GetFileVersionInfoSizeW(ClientPath.c_str(), &Handle);
		if(InfoSize == 0)
			return false;
		std::vector<unsigned char> vInfo(InfoSize);
		if(!GetFileVersionInfoW(ClientPath.c_str(), 0, InfoSize, vInfo.data()))
			return false;
		struct SLanguageAndCodePage
		{
			WORD m_Language;
			WORD m_CodePage;
		};
		SLanguageAndCodePage *pTranslation = nullptr;
		UINT TranslationSize = 0;
		if(!VerQueryValueW(vInfo.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void **>(&pTranslation), &TranslationSize) ||
			TranslationSize < sizeof(*pTranslation))
			return false;
		wchar_t aQuery[64];
		if(swprintf_s(aQuery, L"\\StringFileInfo\\%04x%04x\\ProductVersion", pTranslation->m_Language, pTranslation->m_CodePage) < 0)
			return false;
		wchar_t *pValue = nullptr;
		UINT ValueSize = 0;
		if(!VerQueryValueW(vInfo.data(), aQuery, reinterpret_cast<void **>(&pValue), &ValueSize) || pValue == nullptr || ValueSize <= 1)
			return false;
		return ToUtf8(std::wstring(pValue, ValueSize - 1), Version);
	}

	class CTemporaryFiles
	{
		const QmUpdate::SArguments &m_Arguments;
		const std::wstring &m_ExecutablePath;
		bool m_OwnsFiles = true;

	public:
		CTemporaryFiles(const QmUpdate::SArguments &Arguments, const std::wstring &ExecutablePath) :
			m_Arguments(Arguments),
			m_ExecutablePath(ExecutablePath) {}
		CTemporaryFiles(const CTemporaryFiles &) = delete;
		CTemporaryFiles &operator=(const CTemporaryFiles &) = delete;
		~CTemporaryFiles() { Cleanup(); }

		void Release() noexcept { m_OwnsFiles = false; }

		void Cleanup() noexcept
		{
			if(!m_OwnsFiles)
				return;
			Release();
			try
			{
				QmUpdate::CleanupDownloadedFiles(m_Arguments);
			}
			catch(const std::exception &)
			{
				// 路径构造失败时仍可用已有宽字符串回收会话附件。
				for(const auto *pPath : {&m_Arguments.m_Package, &m_Arguments.m_PackageSignature, &m_Arguments.m_Manifest, &m_Arguments.m_ManifestSignature})
					DeleteFileW(pPath->c_str());
			}
			if(!DeleteFileW(m_ExecutablePath.c_str()))
			{
				const DWORD Error = GetLastError();
				if(Error != ERROR_FILE_NOT_FOUND && Error != ERROR_PATH_NOT_FOUND)
					MoveFileExW(m_ExecutablePath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
			}
		}
	};

	THandle OpenSetupPackage(const std::wstring &Path, char *pError, size_t ErrorSize)
	{
		// 复验和运行 Setup 期间，拒绝对同一个安装包文件的写入和删除。
		const HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if(File != INVALID_HANDLE_VALUE)
			return THandle(File, CloseHandle);
		const DWORD Error = GetLastError();
		const char *pPermissionMarker = Error == ERROR_ACCESS_DENIED ? QmUpdate::PERMISSION_DENIED_MARKER : "";
		std::snprintf(pError, ErrorSize, "%s%sFailed to open Setup for verification (Windows error %lu)", pPermissionMarker, *pPermissionMarker ? " " : "", Error);
		return THandle(nullptr, CloseHandle);
	}

	QmUpdate::ESetupResult RunSetup(const QmUpdate::SArguments &Arguments, char *pError, size_t ErrorSize)
	{
		// 自动更新也要让用户看见安装过程：不带 /SILENT，走正常向导。
		// 欢迎页与目录选择由 .iss 的 DisableWelcomePage / DisableDirPage=auto 跳过，
		// 所以实际只停两步：安装进度 → 完成页。/QMAUTOUPDATE=1 让完成页隐藏「立即启动」，
		// 重启统一交给更新器做，避免和这里的 LaunchClient 双启动。
		const std::wstring Parameters = L"/NORESTART /CLOSEAPPLICATIONS /NORESTARTAPPLICATIONS /QMAUTOUPDATE=1 " + QuoteArgument(L"/DIR=" + Arguments.m_Install);
		SHELLEXECUTEINFOW Info{};
		Info.cbSize = sizeof(Info);
		Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
		Info.lpFile = Arguments.m_Package.c_str();
		Info.lpParameters = Parameters.c_str();
		Info.lpDirectory = Arguments.m_Install.c_str();
		Info.nShow = SW_SHOWNORMAL;
		if(!ShellExecuteExW(&Info))
		{
			std::snprintf(pError, ErrorSize, "Failed to start Setup (Windows error %lu)", GetLastError());
			return QmUpdate::ESetupResult::FAILED;
		}
		const THandle Process(Info.hProcess, CloseHandle);
		if(!Process)
		{
			std::snprintf(pError, ErrorSize, "Setup launch returned no process handle. Update files were retained.");
			return QmUpdate::ESetupResult::STILL_RUNNING;
		}
		while(true)
		{
			PumpMessages();
			const DWORD WaitResult = WaitForSingleObject(Process.get(), 50);
			if(WaitResult == WAIT_OBJECT_0)
				break;
			if(WaitResult == WAIT_FAILED)
			{
				std::snprintf(pError, ErrorSize, "Failed to wait for Setup (Windows error %lu). Update files were retained.", GetLastError());
				return QmUpdate::ESetupResult::STILL_RUNNING;
			}
		}
		DWORD ExitCode = 0;
		if(!GetExitCodeProcess(Process.get(), &ExitCode))
		{
			std::snprintf(pError, ErrorSize, "Failed to read Setup exit code (Windows error %lu)", GetLastError());
			return QmUpdate::ESetupResult::FAILED;
		}
		if(ExitCode != 0)
		{
			// Inno 的退出码：2 = 用户在安装前取消，1602 = 用户中止安装。
			// 这两种是主动取消，不算更新失败，也不该弹错误框。
			if(ExitCode == 2 || ExitCode == 1602)
				return QmUpdate::ESetupResult::CANCELLED;
			std::snprintf(pError, ErrorSize, "Setup failed (exit code %lu)", ExitCode);
			return QmUpdate::ESetupResult::FAILED;
		}
		return QmUpdate::ESetupResult::SUCCEEDED;
	}
}

int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE, PWSTR pCmdLine, int)
try
{
	// 中文系统（含简繁）走中文界面，其余语言用英文。
	g_ChineseUi = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
	INITCOMMONCONTROLSEX CommonControls{sizeof(CommonControls), ICC_PROGRESS_CLASS};
	InitCommonControlsEx(&CommonControls);
	if(pCmdLine == nullptr || *pCmdLine == L'\0' || wcscmp(pCmdLine, L"--demo") == 0 || wcscmp(pCmdLine, L"--demo --soft") == 0)
	{
		// 演示时尽量显示本机已安装客户端的版本，方便和安装器并排比对。
		std::wstring VersionLine;
		std::string Installed;
		wchar_t aLocalAppData[MAX_PATH * 2];
		if(GetEnvironmentVariableW(L"LOCALAPPDATA", aLocalAppData, static_cast<DWORD>(std::size(aLocalAppData))) > 0 &&
			ReadInstalledVersion(std::wstring(aLocalAppData) + L"\\Programs\\QmClient", Installed))
			VersionLine = L"VERSION " + std::wstring(Installed.begin(), Installed.end());
		// --soft 强制走 Win7 的 D2D1 软件路径，用来验证降级分支。
		QmUpdateUi::ForceSoftwareBackend(wcsstr(pCmdLine, L"--soft") != nullptr);
		QmUpdateUi::RunDemo(Instance, VersionLine.c_str(), !g_ChineseUi);
		return 0;
	}
	QmUpdate::SArguments Arguments;
	const std::wstring ExecutablePath = CurrentExecutablePath();
	if(!ParseArguments(Arguments) || ExecutablePath.empty() || !QmUpdate::ValidateSessionPaths(Arguments, ExecutablePath))
	{
		MessageBoxW(nullptr, Tr(L"更新参数无效。", L"Invalid update arguments."), WindowTitle(), MB_OK | MB_ICONERROR);
		return 2;
	}
	CTemporaryFiles TemporaryFiles(Arguments, ExecutablePath);
	g_WaitingForParent = Arguments.m_ParentPid != 0;
	// Setup 路线不显示自己的窗口：验证完直接把界面交给安装器，
	// 用户全程只看到一套界面。7z 路线没有安装器，才由更新窗口代班。
	const bool ShowOwnWindow = !Arguments.m_Setup;
	const std::unique_ptr<std::remove_pointer_t<HWND>, void (*)(HWND)> WindowOwner(
		ShowOwnWindow ? QmUpdateUi::Create(Instance, Tr(L"正在等待客户端退出…", L"Waiting for the client to exit…"), L"", !g_ChineseUi) : nullptr,
		[](HWND hWnd) {
			if(hWnd)
				DestroyWindow(hWnd);
		});
	const HWND Window = WindowOwner.get();
	const EParentWaitResult ParentResult = WaitForParent(Arguments.m_ParentPid);
	g_WaitingForParent = false;
	if(ParentResult != EParentWaitResult::EXITED)
	{
		TemporaryFiles.Cleanup();
		if(ParentResult != EParentWaitResult::CANCELLED)
		{
			SetStatus(Tr(L"无法等待客户端退出。", L"Failed to wait for the client to exit."), false);
			const wchar_t *pMessage = ParentResult == EParentWaitResult::TIMED_OUT ?
							  Tr(L"等待客户端退出超时，更新已取消。", L"Timed out waiting for the client to exit. The update was cancelled.") :
							  Tr(L"无法确认客户端已退出，更新已取消。", L"Could not confirm the client has exited. The update was cancelled.");
			MessageBoxW(Window, pMessage, WindowTitle(), MB_OK | MB_ICONERROR);
			LaunchClient(Arguments.m_Install);
		}
		return 1;
	}
	SetStatus(Tr(L"正在验证并安装更新…", L"Verifying and installing the update…"), true);
	char aError[1024] = "";
	std::string Package;
	std::string PackageSignature;
	std::string Manifest;
	std::string ManifestSignature;
	std::string Install;
	std::string CurrentVersion;
	if(!ToUtf8(Arguments.m_Package, Package) || !ToUtf8(Arguments.m_PackageSignature, PackageSignature) ||
		!ToUtf8(Arguments.m_Manifest, Manifest) || !ToUtf8(Arguments.m_ManifestSignature, ManifestSignature) ||
		!ToUtf8(Arguments.m_Install, Install))
	{
		SetStatus(Tr(L"更新路径无效。", L"Invalid update path."), false);
		MessageBoxW(Window, Tr(L"更新路径不是有效的 UTF-8。", L"The update path is not valid UTF-8."), WindowTitle(), MB_OK | MB_ICONERROR);
		LaunchClient(Arguments.m_Install);
		return 1;
	}
	QmUpdate::CInstallLock InstallLock(Arguments.m_Install);
	using ELockResult = QmUpdate::CInstallLock::EResult;
	if(InstallLock.Result() != ELockResult::ACQUIRED)
	{
		SetStatus(Tr(L"暂时无法开始更新。", L"Unable to start the update right now."), false);
		MessageBoxW(Window, InstallLock.Result() == ELockResult::BUSY ? Tr(L"已有更新任务正在处理此安装目录。", L"Another update is already working on this install directory.") : Tr(L"无法锁定安装目录，更新已取消。", L"Could not lock the install directory. The update was cancelled."), WindowTitle(), MB_OK | MB_ICONERROR);
		LaunchClient(Arguments.m_Install);
		return 1;
	}
	const bool HasInstalledVersion = ReadInstalledVersion(Arguments.m_Install, CurrentVersion);
	if(HasInstalledVersion)
	{
		// 左侧品牌区跟安装器一样显示版本，让人一眼看出自己在更新哪一份客户端。
		const std::wstring VersionLine = L"VERSION " + std::wstring(CurrentVersion.begin(), CurrentVersion.end());
		QmUpdateUi::SetVersion(VersionLine.c_str());
	}
	if(!HasInstalledVersion)
	{
		SetStatus(Tr(L"无法验证已安装的客户端。", L"Could not verify the installed client."), false);
		MessageBoxW(Window, Tr(L"安装目录中没有可验证的 QmClient 客户端，更新已取消。", L"No verifiable QmClient client was found in the install directory. The update was cancelled."), WindowTitle(), MB_OK | MB_ICONERROR);
		TemporaryFiles.Cleanup();
		LaunchClient(Arguments.m_Install);
		return 1;
	}
	THandle SetupPackage = Arguments.m_Setup ? OpenSetupPackage(Arguments.m_Package, aError, sizeof(aError)) : THandle(nullptr, CloseHandle);
	bool Success = false;
	if(!Arguments.m_Setup || SetupPackage)
	{
		QmUpdateUi::SetWriting(true);
		std::atomic<bool> Finished = false;
		std::thread Worker([&] {
			if(Arguments.m_Setup)
				Success = qm_update_verify_setup_files(Package.c_str(), PackageSignature.c_str(), Manifest.c_str(), ManifestSignature.c_str(), CurrentVersion.c_str(), aError, sizeof(aError));
			else
				Success = qm_update_apply(Package.c_str(), PackageSignature.c_str(), Manifest.c_str(), ManifestSignature.c_str(), Install.c_str(), CurrentVersion.c_str(), aError, sizeof(aError));
			Finished.store(true, std::memory_order_release);
		});
		while(!Finished.load(std::memory_order_acquire))
		{
			PumpMessages();
			// 动画期间 Present 已经给了节拍，不能再 Sleep（那会直接掉帧）；
			// 静止时才阻塞等消息，避免空转。
			PumpWaitOnce(20);
		}
		Worker.join();
		QmUpdateUi::SetWriting(false);
	}
	if(!Success && !Arguments.m_Elevated && QmUpdate::IsPermissionError(aError))
	{
		// 提权后的助手会重新获取锁并读取磁盘上的版本。
		SetupPackage.reset();
		InstallLock.Release();
		if(RelaunchElevated(Arguments, ExecutablePath))
		{
			TemporaryFiles.Release();
			return 0;
		}
	}
	if(Arguments.m_Setup)
	{
		const auto Result = QmUpdate::RunSetupSession(
			[&] { return Success; },
			[&] {
				// 复验通过就把界面交给安装器：先收起自己的等待窗，否则它会一直盖在
				// Inno 的安装界面上。安装器失败时再把窗口显示回来，错误框挂在它上面。
				SetStatus(Tr(L"正在启动安装程序…", L"Starting the installer…"), true);
				ShowWindow(Window, SW_HIDE);
				const auto SetupResult = RunSetup(Arguments, aError, sizeof(aError));
				if(SetupResult != QmUpdate::ESetupResult::SUCCEEDED)
				{
					ShowWindow(Window, SW_SHOWNORMAL);
					SetForegroundWindow(Window);
				}
				return SetupResult;
			},
			[&] {
				SetupPackage.reset();
				TemporaryFiles.Cleanup();
			});
		if(Result == QmUpdate::ESetupResult::STILL_RUNNING)
			TemporaryFiles.Release();
		if(Result == QmUpdate::ESetupResult::CANCELLED)
		{
			// 用户自己关掉了安装向导：保持原版本，给说明而不是错误，并把他送回客户端。
			MessageBoxW(Window, Tr(L"更新已取消，当前版本保持不变。可以稍后在客户端内重新更新。", L"The update was cancelled and your current version is unchanged. You can update again from the client later."), WindowTitle(), MB_OK | MB_ICONINFORMATION);
			LaunchClient(Arguments.m_Install);
			return 1;
		}
		if(Result != QmUpdate::ESetupResult::SUCCEEDED)
		{
			ShowUpdateError(Window, aError, Tr(L"安装程序未能完成更新。", L"The installer did not finish the update."));
			// 失败时客户端已经不在了：把它拉回来，更新面板里有「重试」。
			LaunchClient(Arguments.m_Install);
			return 1;
		}
		// 成功路径同样把用户送回客户端：自动更新的完成页不再提供启动项，
		// 由这里统一重启，和 7z 路线的行为保持一致。
		LaunchClient(Arguments.m_Install);
		return 0;
	}
	if(Success)
	{
		// 7z 覆盖不需要安装器界面，装完直接把客户端拉起来，别把用户丢在桌面上。
		SetStatus(Tr(L"更新完成，正在重新启动客户端…", L"Update complete. Restarting the client…"), false);
		// 重启失败不影响更新结果：文件已经就位，用户可以自己再开。
		LaunchClient(Arguments.m_Install);
		// 停留片刻让「正在重新启动客户端…」这一帧真正显示出来，期间继续泵消息。
		const ULONGLONG RestartStart = GetTickCount64();
		while(GetTickCount64() - RestartStart < 300)
		{
			PumpMessages();
			PumpWaitOnce(10);
		}
	}
	else
	{
		SetStatus(Tr(L"更新失败。", L"The update failed."), false);
		ShowUpdateError(Window, aError, Tr(L"更新失败。", L"The update failed."));
		LaunchClient(Arguments.m_Install);
	}
	TemporaryFiles.Cleanup();
	return Success ? 0 : 1;
}
catch(const std::exception &)
{
	MessageBoxW(nullptr, Tr(L"无法准备更新。请重新启动客户端后重试。", L"Could not prepare the update. Please restart the client and try again."), WindowTitle(), MB_OK | MB_ICONERROR);
	return 1;
}
