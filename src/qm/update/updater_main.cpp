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
#include <qm/update/updater_arguments.h>
#include <qm/update/updater_session.h>
#include <shellapi.h>
#include <wingdi.h>
#include <winver.h>

#include <atomic>
#include <cstdio>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace
{
	constexpr wchar_t WINDOW_CLASS[] = L"QmClientUpdateWindow";
	constexpr ULONGLONG PARENT_EXIT_TIMEOUT_MS = 60'000;

	// 更新器是独立进程，读不到游戏内的语言设置：跟随 Windows 显示语言，
	// 中文系统走中文，其余一律英文。所有面向用户的文案都从这里取。
	bool g_ChineseUi = true;
	const wchar_t *Tr(const wchar_t *pChinese, const wchar_t *pEnglish) { return g_ChineseUi ? pChinese : pEnglish; }
	const wchar_t *WindowTitle() { return Tr(L"QmClient 更新", L"QmClient Update"); }

	using THandle = std::unique_ptr<void, decltype(&CloseHandle)>;

	HWND g_hWindow = nullptr;
	HWND g_hProgress = nullptr;
	HWND g_hCancel = nullptr;
	bool g_WaitingForParent = false;
	bool g_ParentWaitCancelled = false;

	// 更新器窗口按 Inno Setup 向导的版面画：600×400 的白页、顶部标题 + 分隔线、
	// 正文状态、底部按钮条。两条更新路线因此看到的是同一套界面语言。
	constexpr int WIZARD_WIDTH = 600;
	constexpr int WIZARD_HEIGHT = 400;
	HFONT g_hTitleFont = nullptr;
	HFONT g_hBodyFont = nullptr;
	std::wstring g_StatusText;
	bool g_IndeterminateProgress = false;
	RECT g_HeaderRect{};
	RECT g_BodyRect{};
	RECT g_ProgressRect{};
	int g_FooterTop = 0;
	int g_Padding = 20;
	int g_Dpi = 96;

	int Scaled(int Value) { return MulDiv(Value, g_Dpi, 96); }

	void SetStatus(const wchar_t *pText, bool Indeterminate)
	{
		g_StatusText = pText != nullptr ? pText : L"";
		g_IndeterminateProgress = Indeterminate;
		if(g_hProgress)
		{
			LONG_PTR Style = GetWindowLongPtrW(g_hProgress, GWL_STYLE);
			if(Indeterminate)
				Style |= PBS_MARQUEE;
			else
				Style &= ~PBS_MARQUEE;
			SetWindowLongPtrW(g_hProgress, GWL_STYLE, Style);
			SendMessageW(g_hProgress, PBM_SETMARQUEE, Indeterminate ? TRUE : FALSE, 35);
			ShowWindow(g_hProgress, SW_SHOW);
		}
		InvalidateRect(g_hWindow, nullptr, TRUE);
	}

	void SetCancelEnabled(bool Enabled)
	{
		if(g_hCancel)
			EnableWindow(g_hCancel, Enabled ? TRUE : FALSE);
	}

	bool PumpMessages()
	{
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
			const DWORD Result = WaitForSingleObject(Parent.get(), 50);
			if(Result == WAIT_OBJECT_0)
				return EParentWaitResult::EXITED;
			if(Result != WAIT_TIMEOUT)
				return EParentWaitResult::FAILED;
			if(GetTickCount64() - Start >= PARENT_EXIT_TIMEOUT_MS)
				return EParentWaitResult::TIMED_OUT;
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

	LRESULT CALLBACK WindowProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
	{
		switch(Message)
		{
		case WM_CLOSE:
			// 只有「等客户端退出」这一段可以取消；开始写文件后关窗会留下半个安装目录。
			if(g_WaitingForParent)
			{
				g_ParentWaitCancelled = true;
				return 0;
			}
			return 0;
		case WM_COMMAND:
			if(LOWORD(wParam) == 1 && HIWORD(wParam) == BN_CLICKED)
			{
				if(g_WaitingForParent)
				{
					g_ParentWaitCancelled = true;
					return 0;
				}
			}
			return 0;
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT Paint;
			HDC Dc = BeginPaint(hWnd, &Paint);
			RECT Client;
			GetClientRect(hWnd, &Client);
			// Inno 向导是白页 + 细灰分隔线；先用纯白铺底，再画标题和正文。
			FillRect(Dc, &Client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
			SetBkMode(Dc, TRANSPARENT);
			SetTextColor(Dc, RGB(0, 0, 0));
			HFONT Previous = static_cast<HFONT>(SelectObject(Dc, g_hTitleFont));
			RECT Title = g_HeaderRect;
			DrawTextW(Dc, WindowTitle(), -1, &Title, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
			SelectObject(Dc, g_hBodyFont);
			RECT Body = g_BodyRect;
			DrawTextW(Dc, g_StatusText.c_str(), -1, &Body, DT_LEFT | DT_TOP | DT_WORDBREAK);
			SelectObject(Dc, Previous);
			HPEN Divider = CreatePen(PS_SOLID, 1, RGB(200, 200, 200));
			HPEN PreviousPen = static_cast<HPEN>(SelectObject(Dc, Divider));
			const int HeaderLine = g_HeaderRect.bottom + Scaled(10);
			const int FooterLine = g_FooterTop - Scaled(8);
			MoveToEx(Dc, g_Padding, HeaderLine, nullptr);
			LineTo(Dc, Client.right - g_Padding, HeaderLine);
			MoveToEx(Dc, 0, FooterLine, nullptr);
			LineTo(Dc, Client.right, FooterLine);
			SelectObject(Dc, PreviousPen);
			DeleteObject(Divider);
			EndPaint(hWnd, &Paint);
			return 0;
		}
		case WM_DESTROY:
			g_hWindow = nullptr;
			g_hProgress = nullptr;
			g_hCancel = nullptr;
			PostQuitMessage(0);
			return 0;
		}
		return DefWindowProcW(hWnd, Message, wParam, lParam);
	}

	void LoadWizardFonts()
	{
		if(g_hTitleFont != nullptr)
			return;
		g_hTitleFont = CreateFontW(-Scaled(16), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
		g_hBodyFont = CreateFontW(-Scaled(10), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
	}

	HWND CreateStatusWindow(HINSTANCE Instance)
	{
		WNDCLASSW Class{};
		Class.hInstance = Instance;
		Class.lpfnWndProc = WindowProc;
		Class.lpszClassName = WINDOW_CLASS;
		Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		Class.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
		if(!RegisterClassW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			return nullptr;

		// 与 Inno 向导同一套外框尺寸；按系统 DPI 等比放大，避免高分屏上一半大一半小。
		const HDC ScreenDc = GetDC(nullptr);
		g_Dpi = ScreenDc != nullptr ? GetDeviceCaps(ScreenDc, LOGPIXELSX) : 96;
		if(ScreenDc != nullptr)
			ReleaseDC(nullptr, ScreenDc);
		LoadWizardFonts();
		g_Padding = Scaled(20);

		RECT Frame{0, 0, Scaled(WIZARD_WIDTH), Scaled(WIZARD_HEIGHT)};
		AdjustWindowRectEx(&Frame, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
		HWND Window = CreateWindowExW(WS_EX_DLGMODALFRAME, WINDOW_CLASS, WindowTitle(), WS_CAPTION | WS_SYSMENU,
			CW_USEDEFAULT, CW_USEDEFAULT, Frame.right - Frame.left, Frame.bottom - Frame.top, nullptr, nullptr, Instance, nullptr);
		if(!Window)
			return nullptr;
		g_hWindow = Window;

		RECT Client;
		GetClientRect(Window, &Client);
		const int ContentWidth = Client.right - 2 * g_Padding;
		g_HeaderRect = {g_Padding, g_Padding, g_Padding + ContentWidth, g_Padding + Scaled(28)};
		g_BodyRect = {g_Padding, g_HeaderRect.bottom + Scaled(24), g_Padding + ContentWidth, g_HeaderRect.bottom + Scaled(24) + Scaled(48)};
		g_FooterTop = Client.bottom - Scaled(52);
		g_ProgressRect = {g_Padding, g_BodyRect.bottom + Scaled(8), g_Padding + ContentWidth, g_BodyRect.bottom + Scaled(8) + Scaled(16)};

		const int ButtonWidth = Scaled(84), ButtonHeight = Scaled(26);
		g_hCancel = CreateWindowW(L"BUTTON", Tr(L"取消", L"Cancel"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			Client.right - g_Padding - ButtonWidth, g_FooterTop, ButtonWidth, ButtonHeight, Window, reinterpret_cast<HMENU>(1), Instance, nullptr);
		if(g_hCancel)
			SendMessageW(g_hCancel, WM_SETFONT, reinterpret_cast<WPARAM>(g_hBodyFont), TRUE);
		g_hProgress = CreateWindowW(PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_MARQUEE,
			g_ProgressRect.left, g_ProgressRect.top, g_ProgressRect.right - g_ProgressRect.left, g_ProgressRect.bottom - g_ProgressRect.top,
			Window, nullptr, Instance, nullptr);
		SendMessageW(g_hProgress, PBM_SETMARQUEE, TRUE, 35);
		SetStatus(Tr(L"正在等待客户端退出…", L"Waiting for the client to exit…"), true);
		ShowWindow(Window, SW_SHOWNORMAL);
		UpdateWindow(Window);
		return Window;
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
		// 所以实际只停两步：安装进度 → 完成页（可勾选立即启动）。
		const std::wstring Parameters = L"/NORESTART /CLOSEAPPLICATIONS /NORESTARTAPPLICATIONS " + QuoteArgument(L"/DIR=" + Arguments.m_Install);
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

int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE, PWSTR, int)
try
{
	// 中文系统（含简繁）走中文界面，其余语言用英文。
	g_ChineseUi = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
	INITCOMMONCONTROLSEX CommonControls{sizeof(CommonControls), ICC_PROGRESS_CLASS};
	InitCommonControlsEx(&CommonControls);
	QmUpdate::SArguments Arguments;
	const std::wstring ExecutablePath = CurrentExecutablePath();
	if(!ParseArguments(Arguments) || ExecutablePath.empty() || !QmUpdate::ValidateSessionPaths(Arguments, ExecutablePath))
	{
		MessageBoxW(nullptr, Tr(L"更新参数无效。", L"Invalid update arguments."), WindowTitle(), MB_OK | MB_ICONERROR);
		return 2;
	}
	CTemporaryFiles TemporaryFiles(Arguments, ExecutablePath);
	g_WaitingForParent = Arguments.m_ParentPid != 0;
	// Setup 路线不显示自己的窗口：验证完直接把界面交给 Inno 向导，
	// 用户全程只看到一套安装界面。7z 路线没有安装器，才由这个窗口代班。
	const bool ShowOwnWindow = !Arguments.m_Setup;
	const std::unique_ptr<std::remove_pointer_t<HWND>, void (*)(HWND)> WindowOwner(
		ShowOwnWindow ? CreateStatusWindow(Instance) : nullptr, [](HWND hWnd) { if(hWnd) DestroyWindow(hWnd); });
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
	if(!ReadInstalledVersion(Arguments.m_Install, CurrentVersion))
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
		// 开始写文件后取消已经不安全：关掉按钮，避免用户以为能中途停下。
		SetCancelEnabled(false);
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
			Sleep(20);
		}
		Worker.join();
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
		}
		return Result == QmUpdate::ESetupResult::SUCCEEDED ? 0 : 1;
	}
	if(Success)
	{
		// 7z 覆盖不需要安装器界面，装完直接把客户端拉起来，别把用户丢在桌面上。
		SetStatus(Tr(L"更新完成，正在重新启动客户端…", L"Update complete. Restarting the client…"), false);
		// 重启失败不影响更新结果：文件已经就位，用户可以自己再开。
		LaunchClient(Arguments.m_Install);
		Sleep(300);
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
