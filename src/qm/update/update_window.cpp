#if !defined(_WIN32)
#error QmClient update window is Windows-only
#endif

// 工程全局带 /DNOGDI，wingdi.h 的声明整体被 #ifndef NOGDI 包住；这里要自己画图，
// 必须先撤掉它再引入 windows.h。
#ifdef NOGDI
#undef NOGDI
#endif
#include "update_window.h"

#include <windows.h>

// dcomp.h 依赖 d2d1_1.h 里的 D2D 类型，且自身不受 WIN32_LEAN_AND_MEAN 保护，
// 必须先于 dcomp.h 引入；顺序写错会得到一堆「IDCompositionDevice 未声明」。
// 注意：这些头文件要求编译目标 >= Win8，但**运行时不要求**——d3d11.dll 和
// dcomp.dll 一律动态加载，Win7 上加载失败就退回 D2D1 HwndRenderTarget。
#include <commctrl.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <winver.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

// 工程按 Vista 目标编译，SDK 头里没有 WM_DPICHANGED（Win8.1 才引入），这里补上常量。
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

namespace
{
	// 与安装器同一套版面：744×434 DIP，左侧 248 宽的品牌卡片。
	constexpr float WIDTH = 744.0f;
	constexpr float HEIGHT = 434.0f;
	constexpr UINT WM_QM_UPDATE_STATUS = WM_APP + 1;
	constexpr UINT WM_QM_UPDATE_PROGRESS = WM_APP + 2;
	struct STheme
	{
		bool m_Dark;

		UINT32 Background() const { return m_Dark ? 0x221B22 : 0xFFF9FA; }
		UINT32 Foreground() const { return m_Dark ? 0xF8E8EE : 0x4A2433; }
		UINT32 Muted() const { return m_Dark ? 0xC4A9B5 : 0x866371; }
		UINT32 Border() const { return m_Dark ? 0x513642 : 0xE9D2DC; }
		UINT32 Accent() const { return 0xB23C62; }
		UINT32 HeroTop() const { return m_Dark ? 0x503140 : 0xFBE0E9; }
		UINT32 HeroBottom() const { return m_Dark ? 0x30212B : 0xF8EDF1; }
		UINT32 HeroBorder() const { return m_Dark ? 0x583848 : 0xF2D3DF; }
		UINT32 HoverTint() const { return m_Dark ? 0x382530 : 0xFCEBF1; }
	};

	struct STextFormat
	{
		float m_Size;
		bool m_Bold;
		ComPtr<IDWriteTextFormat> m_pFormat;
	};

	struct SState
	{
		HWND m_Window = nullptr;
		UINT m_Dpi = 96;
		bool m_Dark = false;
		bool m_English = false;
		bool m_Indeterminate = true;
		std::atomic<float> m_Progress{0.0f};
		std::atomic<bool> m_HasProgress{false};
		// 写入阶段（解压/安装器运行中）关窗会被忽略。
		std::atomic<bool> m_Writing{false};
		int m_HoverButton = 0; // 0 无，1 最小化，2 关闭，3 切换主题
		// 0 = 跟随系统，1 = 强制浅色，2 = 强制深色；切过之后会记住。
		int m_ThemeOverride = 0;
		// 主题切换的扩散动画：从图标中心长出一个圆，把新配色铺开。
		bool m_ThemeAnimating = false;
		bool m_ThemeFromDark = false;
		double m_ThemeAnimStart = 0.0;
		double m_StartTick = 0.0;
		ComPtr<ID2D1Factory> m_pFactory;
		ComPtr<ID2D1Factory1> m_pFactory1;
		ComPtr<IDWriteFactory> m_pWrite;
		// 渲染后端二选一：
		//   HARDWARE = D3D11 + DXGI 交换链 + DirectComposition（Win8+，跑满刷新率）
		//   SOFTWARE = D2D1 HwndRenderTarget + WM_PAINT（Win7 兜底，同样能跑）
		// Win7 上 d3d11/dcomp 可以加载，但 CreateSwapChainForComposition 会失败，
		// 所以两套都保留，运行时探测决定走哪条。
		enum class EBackend
		{
			NONE,
			HARDWARE,
			SOFTWARE,
		};
		EBackend m_Backend = EBackend::NONE;
		// 调试开关：跳过硬件探测，直接走软件路径。
		bool m_ForceSoftware = false;
		// 两条后端都建不起来时置位：此时不能再按帧泵反复尝试，否则空转烧 CPU。
		bool m_BackendFailed = false;
		ComPtr<ID3D11Device> m_pDevice;
		ComPtr<IDXGISwapChain1> m_pSwapChain;
		// DXGI 的帧延迟等待句柄：有它就能在 Present 前先等一个空槽，
		// 窗口被遮挡时 DWM 不消费帧，这里直接跳过而不会把消息循环卡死。
		// 句柄归交换链所有，不能 CloseHandle；Win8 上没有，退回 Present(1,0)。
		HANDLE m_pFrameLatency = nullptr;
		ComPtr<IDCompositionDevice> m_pCompDevice;
		ComPtr<IDCompositionTarget> m_pCompTarget;
		ComPtr<IDCompositionVisual> m_pCompVisual;
		ComPtr<ID2D1DeviceContext> m_pContext;
		ComPtr<ID2D1Bitmap1> m_pBackBuffer;
		// 软件后端的目标（Win7）。
		ComPtr<ID2D1HwndRenderTarget> m_pSoftTarget;
		ComPtr<ID2D1Bitmap> m_pArtwork;
		// 扩散遮罩：只烘焙「静态底图」，进度条/文字等动态内容每帧照常重画，
		// 否则动画期间进度条会被冻住（旧实现就是把它一起烘焙进位图了）。
		ComPtr<ID2D1Bitmap1> m_apMask[2];
		bool m_MaskReady[2] = {false, false};
		// 两套主题各有一支渐变画刷。以前只有一支、浅色复用深色那支，
		// 切到浅色时品牌卡片还是酒红渐变，就成了截图里的「颜色错乱」。
		ComPtr<ID2D1LinearGradientBrush> m_apHero[2];
		// 画刷按颜色复用。原来每个 Fill/Text 都 CreateSolidColorBrush，
		// 120Hz 下等于每秒造几千个 COM 对象，帧率根本上不去。
		std::unordered_map<UINT32, ComPtr<ID2D1SolidColorBrush>> m_Brushes;
		ComPtr<ID2D1Layer> m_pLayer;
		ComPtr<ID2D1StrokeStyle> m_pRound;
		// 文字排版缓存：文字内容与样式不变就复用 IDWriteTextLayout，
		// 避免每帧重新做 shaping（这是当前最大的单笔开销）。
		struct SLayoutCacheEntry
		{
			std::wstring m_Text;
			float m_Size;
			bool m_Bold;
			bool m_Center;
			ComPtr<IDWriteTextLayout> m_pLayout;
		};
		std::unordered_map<std::wstring, SLayoutCacheEntry> m_Layouts;
		// 高精度秒表用的缓存常数
		// 出帧由消息泵直接驱动（见 QmUpdateUi::FrameTick）：画完一帧就 Present，
		// Present(1,0) 自己会等到下一次垂直同步，帧率天然等于显示器刷新率，
		// 中间不经过任何 PostMessage/等待线程，不会有一拍以上的排队延迟。
		// --fps 时在右下角叠加实时帧率，验收用。
		bool m_ShowFps = false;
		int m_FrameCount = 0;
		float m_Fps = 0.0f;
		double m_FpsStamp = 0.0;
		std::vector<STextFormat> m_vFormats;
		std::wstring m_Version;
		std::wstring m_Heading;
		bool m_HasActions = false;
		std::wstring m_ActionMessage;
		std::wstring m_PrimaryLabel;
		std::wstring m_SecondaryLabel;
		std::wstring m_IndeterminateLabel;
		int m_ActionResult = 0;
	};

	SState g_State;

	// 状态文字由解压线程写入，界面线程落笔。用自绘而不是 STATIC 子控件：
	// 子窗口画不进扩散动画的裁剪层，切主题时会整块闪一下。
	std::mutex g_StatusMutex;
	std::wstring g_PendingStatus;
	std::wstring g_StatusText;
	bool g_PendingIndeterminate = true;
	bool g_StatusDirty = false;

	D2D1_COLOR_F Color(UINT32 Rgb) { return D2D1::ColorF(Rgb); }

	UINT32 Blend(UINT32 From, UINT32 To, float Amount)
	{
		Amount = std::clamp(Amount, 0.0f, 1.0f);
		UINT32 Result = 0;
		for(const int Shift : {0, 8, 16})
		{
			const float Start = static_cast<float>((From >> Shift) & 255);
			const float End = static_cast<float>((To >> Shift) & 255);
			Result |= static_cast<UINT32>(std::lround(Start + (End - Start) * Amount)) << Shift;
		}
		return Result;
	}

	int Pixels(float Value) { return static_cast<int>(std::lround(Value * g_State.m_Dpi / 96.0f)); }

	// 高精度秒表。GetTickCount64 的精度只有 10–15ms，120Hz 下进度条和扩散动画
	// 会肉眼可见地一跳一跳，所有动画计时都改用 QPC。
	double Now()
	{
		LARGE_INTEGER Frequency;
		LARGE_INTEGER Counter;
		QueryPerformanceFrequency(&Frequency);
		QueryPerformanceCounter(&Counter);
		return static_cast<double>(Counter.QuadPart) / static_cast<double>(Frequency.QuadPart);
	}

	// 从自身版本资源取 FileVersion，形如 "VERSION 3.3"。
	std::wstring ExecutableVersion()
	{
		wchar_t aPath[MAX_PATH * 2];
		const DWORD Length = GetModuleFileNameW(nullptr, aPath, static_cast<DWORD>(std::size(aPath)));
		if(Length == 0 || Length >= std::size(aPath))
			return L"";
		DWORD Handle = 0;
		const DWORD Size = GetFileVersionInfoSizeW(aPath, &Handle);
		if(Size == 0)
			return L"";
		std::vector<BYTE> Data(Size);
		if(!GetFileVersionInfoW(aPath, 0, Size, Data.data()))
			return L"";
		VS_FIXEDFILEINFO *pInfo = nullptr;
		UINT InfoLength = 0;
		if(!VerQueryValueW(Data.data(), L"\\", reinterpret_cast<void **>(&pInfo), &InfoLength) || pInfo == nullptr)
			return L"";
		wchar_t aBuffer[64];
		swprintf_s(aBuffer, L"VERSION %u.%u", HIWORD(pInfo->dwFileVersionMS), LOWORD(pInfo->dwFileVersionMS));
		return aBuffer;
	}

	const wchar_t *Tr(const wchar_t *pChinese, const wchar_t *pEnglish) { return g_State.m_English ? pEnglish : pChinese; }

	// 颜色画刷缓存：同一种颜色整帧只建一次，跨帧保留（画刷绑在目标上，
	// 目标重建时统一清空）。返回的指针在下次 ResetBrushes 前有效。
	ID2D1SolidColorBrush *Brush(ID2D1RenderTarget *pTarget, UINT32 Rgb)
	{
		const auto Found = g_State.m_Brushes.find(Rgb);
		if(Found != g_State.m_Brushes.end())
			return Found->second.Get();
		ComPtr<ID2D1SolidColorBrush> pBrush;
		if(FAILED(pTarget->CreateSolidColorBrush(Color(Rgb), &pBrush)))
			return nullptr;
		return g_State.m_Brushes.emplace(Rgb, std::move(pBrush)).first->second.Get();
	}

	void ResetBrushes()
	{
		g_State.m_Brushes.clear();
		g_State.m_pLayer.Reset();
		g_State.m_Layouts.clear();
	}

	// 只清硬件后端资源，供「硬件创建失败 → 退软件」这条路径复用。
	void ResetHardwareResources()
	{
		if(g_State.m_pContext)
			g_State.m_pContext->SetTarget(nullptr);
		g_State.m_pBackBuffer.Reset();
		g_State.m_pContext.Reset();
		g_State.m_pCompVisual.Reset();
		g_State.m_pCompTarget.Reset();
		g_State.m_pCompDevice.Reset();
		g_State.m_pSwapChain.Reset();
		g_State.m_pFrameLatency = nullptr;
		g_State.m_pDevice.Reset();
		g_State.m_apMask[0].Reset();
		g_State.m_apMask[1].Reset();
		g_State.m_MaskReady[0] = false;
		g_State.m_MaskReady[1] = false;
	}

	// 设备丢失/交换链失效时整体丢弃，下一帧 EnsureTarget 会重建。
	void DiscardDeviceResources()
	{
		ResetHardwareResources();
		g_State.m_pSoftTarget.Reset();
		g_State.m_Backend = SState::EBackend::NONE;
		ResetBrushes();
		g_State.m_pArtwork.Reset();
		g_State.m_apHero[0].Reset();
		g_State.m_apHero[1].Reset();
	}

	void Fill(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, UINT32 Rgb, float Radius = 0)
	{
		if(ID2D1SolidColorBrush *pBrush = Brush(pTarget, Rgb))
			pTarget->FillRoundedRectangle(D2D1::RoundedRect(Rect, Radius, Radius), pBrush);
	}

	void Stroke(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, UINT32 Rgb, float Radius = 0)
	{
		if(ID2D1SolidColorBrush *pBrush = Brush(pTarget, Rgb))
			pTarget->DrawRoundedRectangle(D2D1::RoundedRect(Rect, Radius, Radius), pBrush);
	}

	IDWriteTextFormat *TextFormat(float Size, bool Bold, DWRITE_TEXT_ALIGNMENT Alignment)
	{
		for(const auto &Format : g_State.m_vFormats)
			if(Format.m_Size == Size && Format.m_Bold == Bold && Format.m_pFormat->GetTextAlignment() == Alignment)
				return Format.m_pFormat.Get();
		STextFormat Format{Size, Bold, {}};
		// 字体统一 Segoe UI：汉字由 DirectWrite 自动回落到微软雅黑，中英混排字重一致。
		if(FAILED(g_State.m_pWrite->CreateTextFormat(L"Segoe UI", nullptr, Bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
			   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, Size, L"zh-CN", &Format.m_pFormat)))
			return nullptr;
		Format.m_pFormat->SetTextAlignment(Alignment);
		Format.m_pFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
		g_State.m_vFormats.push_back(std::move(Format));
		return g_State.m_vFormats.back().m_pFormat.Get();
	}

	// 排版结果按「文字 + 字号 + 字重 + 对齐」缓存。原来每帧每段文字都要重新
	// shaping，一帧 6 段、切主题翻倍，120Hz 下就是每秒上千次排版，这是最大头。
	IDWriteTextLayout *CachedLayout(const std::wstring &Value, float Size, bool Bold, bool Center, float MaxWidth)
	{
		std::wstring Key = Value;
		Key.push_back(L'\x1F');
		Key += std::to_wstring(static_cast<int>(Size * 10));
		Key.push_back(Center ? L'C' : L'L');
		Key.push_back(Bold ? L'B' : L'N');
		const auto Found = g_State.m_Layouts.find(Key);
		if(Found != g_State.m_Layouts.end())
			return Found->second.m_pLayout.Get();
		IDWriteTextFormat *pFormat = TextFormat(Size, Bold, Center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
		if(!pFormat)
			return nullptr;
		SState::SLayoutCacheEntry Entry{Value, Size, Bold, Center, {}};
		if(FAILED(g_State.m_pWrite->CreateTextLayout(Value.c_str(), static_cast<UINT32>(Value.size()), pFormat, MaxWidth, Size * 2.2f, &Entry.m_pLayout)))
			return nullptr;
		return g_State.m_Layouts.emplace(std::move(Key), std::move(Entry)).first->second.m_pLayout.Get();
	}

	void Text(ID2D1RenderTarget *pTarget, const std::wstring &Value, D2D1_RECT_F Rect, float Size, UINT32 Rgb, bool Bold = false, bool Center = false)
	{
		IDWriteTextLayout *pLayout = CachedLayout(Value, Size, Bold, Center, Rect.right - Rect.left);
		if(!pLayout)
			return;
		ID2D1SolidColorBrush *pBrush = Brush(pTarget, Rgb);
		if(!pBrush)
			return;
		pTarget->DrawTextLayout({Rect.left, Rect.top}, pLayout, pBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
	}

	// 按钮文字必须在整个按钮矩形里居中；普通 Text 的布局高度只有一行，
	// 不能把 48px 高的按钮当成垂直居中容器。
	void TextCentered(ID2D1RenderTarget *pTarget, const std::wstring &Value, D2D1_RECT_F Rect, float Size, UINT32 Rgb, bool Bold)
	{
		IDWriteTextFormat *pFormat = TextFormat(Size, Bold, DWRITE_TEXT_ALIGNMENT_CENTER);
		if(!pFormat)
			return;
		ComPtr<IDWriteTextLayout> pLayout;
		if(FAILED(g_State.m_pWrite->CreateTextLayout(Value.c_str(), static_cast<UINT32>(Value.size()), pFormat,
			   Rect.right - Rect.left, Rect.bottom - Rect.top, &pLayout)))
			return;
		pLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
		ID2D1SolidColorBrush *pBrush = Brush(pTarget, Rgb);
		if(!pBrush)
			return;
		pTarget->DrawTextLayout({Rect.left, Rect.top}, pLayout.Get(), pBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
	}

	void TextWrapped(ID2D1RenderTarget *pTarget, const std::wstring &Value, D2D1_RECT_F Rect, float Size, UINT32 Rgb)
	{
		ComPtr<IDWriteTextFormat> pFormat;
		if(FAILED(g_State.m_pWrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
			   DWRITE_FONT_STRETCH_NORMAL, Size, g_State.m_English ? L"en-US" : L"zh-CN", &pFormat)))
			return;
		pFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
		pFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
		pFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
		ComPtr<IDWriteTextLayout> pLayout;
		if(FAILED(g_State.m_pWrite->CreateTextLayout(Value.c_str(), static_cast<UINT32>(Value.size()), pFormat.Get(),
			   Rect.right - Rect.left, Rect.bottom - Rect.top, &pLayout)))
			return;
		ID2D1SolidColorBrush *pBrush = Brush(pTarget, Rgb);
		if(!pBrush)
			return;
		pTarget->DrawTextLayout({Rect.left, Rect.top}, pLayout.Get(), pBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
	}

	// 让 DWM 的窗口边框/圆角/深色标题区跟随配色。窗口本身是自绘的，这里只影响
	// 阴影边缘和任务栏缩略图，取不到就静默跳过。
	void ApplyDwmTheme()
	{
		if(g_State.m_Window == nullptr)
			return;
		const STheme Theme{g_State.m_Dark};
		const BOOL Dark = g_State.m_Dark;
		DwmSetWindowAttribute(g_State.m_Window, 20, &Dark, sizeof(Dark));
		const UINT32 Frame = Theme.Border();
		const COLORREF FrameColor = RGB((Frame >> 16) & 255, (Frame >> 8) & 255, Frame & 255);
		const DWM_WINDOW_CORNER_PREFERENCE Corners = DWMWCP_ROUND;
		DwmSetWindowAttribute(g_State.m_Window, DWMWA_BORDER_COLOR, &FrameColor, sizeof(FrameColor));
		DwmSetWindowAttribute(g_State.m_Window, DWMWA_WINDOW_CORNER_PREFERENCE, &Corners, sizeof(Corners));
	}

	void ReadTheme()
	{
		DWORD Light = 1;
		DWORD Bytes = sizeof(Light);
		RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &Light, &Bytes);
		// 记住上次在标题栏切过的主题，下次更新沿用；没设置过就跟随系统。
		DWORD Override = 0;
		DWORD OverrideSize = sizeof(Override);
		if(RegGetValueW(HKEY_CURRENT_USER, L"Software\\QmClient\\UpdateUi", L"Theme", RRF_RT_REG_DWORD, nullptr, &Override, &OverrideSize) == ERROR_SUCCESS)
			g_State.m_ThemeOverride = Override <= 2 ? static_cast<int>(Override) : 0;
		g_State.m_Dark = g_State.m_ThemeOverride != 0 ? g_State.m_ThemeOverride == 2 : Light == 0;
		// 渐变画刷与文字格式都绑在旧配色上，换主题必须整体重建。
		g_State.m_apHero[0].Reset();
		g_State.m_apHero[1].Reset();
		ApplyDwmTheme();
		if(g_State.m_Window != nullptr)
			RedrawWindow(g_State.m_Window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	}

	// 切换本窗口的明暗观感（不动系统设置），并启动扩散动画。
	// 标题栏按钮和演示自动化都走这里，保证两条路径行为一致。
	void ToggleTheme()
	{
		g_State.m_ThemeOverride = g_State.m_Dark ? 1 : 2;
		// 记住切换前的主题，扩散动画要从旧配色铺向新配色。
		g_State.m_ThemeFromDark = g_State.m_Dark;
		g_State.m_ThemeAnimating = true;
		g_State.m_ThemeAnimStart = Now();
		// 遮罩位图要按新配色重渲，否则扩散出来的还是上一次的旧图。
		g_State.m_MaskReady[0] = false;
		g_State.m_MaskReady[1] = false;
		HKEY Key = nullptr;
		if(RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\QmClient\\UpdateUi", 0, nullptr, 0, KEY_WRITE, nullptr, &Key, nullptr) == ERROR_SUCCESS)
		{
			const DWORD Value = static_cast<DWORD>(g_State.m_ThemeOverride);
			RegSetValueExW(Key, L"Theme", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&Value), sizeof(Value));
			RegCloseKey(Key);
		}
		ReadTheme();
	}

	void ApplyPendingStatus()
	{
		std::wstring Value;
		bool Indeterminate;
		{
			std::lock_guard<std::mutex> Lock(g_StatusMutex);
			if(!g_StatusDirty)
				return;
			Value = g_PendingStatus;
			Indeterminate = g_PendingIndeterminate;
			g_StatusDirty = false;
		}
		g_State.m_Indeterminate = Indeterminate;
		g_StatusText = Value;
		// g_StatusDirty 已在取快照的同一把锁内清除；这里不能再次清除，
		// 否则两次锁之间 worker 投递的新状态会被吞掉。
		RedrawWindow(g_State.m_Window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	}

	// 建 D3D11 设备 + DXGI 交换链 + DirectComposition 可视化树，再把 D2D1.1
	// 设备上下文挂到交换链后缓冲上。
	bool CreateBackBufferBitmap();

	// Win8+ 才有的入口全部动态解析。Win7 上 d3d11.dll/dcomp.dll 里这些导出
	// 要么不存在要么调用即失败，静态导入会让整个 exe 起不来，所以一律 GetProcAddress。
	struct SHardwareApi
	{
		decltype(&::D3D11CreateDevice) m_pD3D11CreateDevice = nullptr;
		decltype(&::DCompositionCreateDevice) m_pDCompositionCreateDevice = nullptr;
		decltype(&::CreateDXGIFactory1) m_pCreateDXGIFactory1 = nullptr;
		bool m_Available = false;

		bool Load()
		{
			if(m_Available)
				return true;
			const HMODULE D3d11 = LoadLibraryW(L"d3d11.dll");
			const HMODULE Dcomp = LoadLibraryW(L"dcomp.dll");
			const HMODULE Dxgi = LoadLibraryW(L"dxgi.dll");
			if(D3d11 == nullptr || Dcomp == nullptr || Dxgi == nullptr)
				return false;
			m_pD3D11CreateDevice = reinterpret_cast<decltype(m_pD3D11CreateDevice)>(GetProcAddress(D3d11, "D3D11CreateDevice"));
			m_pDCompositionCreateDevice = reinterpret_cast<decltype(m_pDCompositionCreateDevice)>(GetProcAddress(Dcomp, "DCompositionCreateDevice"));
			m_pCreateDXGIFactory1 = reinterpret_cast<decltype(m_pCreateDXGIFactory1)>(GetProcAddress(Dxgi, "CreateDXGIFactory1"));
			m_Available = m_pD3D11CreateDevice != nullptr && m_pDCompositionCreateDevice != nullptr && m_pCreateDXGIFactory1 != nullptr;
			return m_Available;
		}
	};

	SHardwareApi g_HardwareApi;

	// 建 D3D11 设备 + DXGI 交换链 + DirectComposition 可视化树，再把 D2D1.1
	// 设备上下文挂到交换链后缓冲上。失败返回 false，调用方退回软件渲染。
	bool CreateSwapChainBackend()
	{
		if(!g_HardwareApi.Load() || !g_State.m_pFactory1)
			return false;
		RECT Rect{};
		GetClientRect(g_State.m_Window, &Rect);
		const UINT Width = static_cast<UINT>(std::max<LONG>(Rect.right - Rect.left, 1));
		const UINT Height = static_cast<UINT>(std::max<LONG>(Rect.bottom - Rect.top, 1));

		const D3D_FEATURE_LEVEL aLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
		UINT Flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
		D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_10_0;
		HRESULT Result = g_HardwareApi.m_pD3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, Flags, aLevels, static_cast<UINT>(std::size(aLevels)), D3D11_SDK_VERSION, &g_State.m_pDevice, &Level, nullptr);
		if(FAILED(Result))
		{
			// 没独显/远程桌面等场景退回 WARP，保证界面还在。
			Result = g_HardwareApi.m_pD3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, Flags, aLevels, static_cast<UINT>(std::size(aLevels)), D3D11_SDK_VERSION, &g_State.m_pDevice, &Level, nullptr);
			if(FAILED(Result))
				return false;
		}

		ComPtr<IDXGIDevice> pDxgiDevice;
		if(FAILED(g_State.m_pDevice.As(&pDxgiDevice)))
			return false;
		ComPtr<IDXGIAdapter> pAdapter;
		if(FAILED(pDxgiDevice->GetAdapter(&pAdapter)))
			return false;
		ComPtr<IDXGIFactory2> pFactory;
		if(FAILED(pAdapter->GetParent(IID_PPV_ARGS(&pFactory))))
			return false;

		DXGI_SWAP_CHAIN_DESC1 Desc{};
		Desc.Width = Width;
		Desc.Height = Height;
		Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		Desc.SampleDesc.Count = 1;
		Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		Desc.BufferCount = 2;
		Desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
		Desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
		// Win8.1+ 支持帧延迟等待对象：拿到它就能做到「等一个空槽再画」，
		// 窗口被遮挡/息屏时不会阻塞在 Present 里把整个界面卡死。
		Desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
		if(FAILED(pFactory->CreateSwapChainForComposition(g_State.m_pDevice.Get(), &Desc, nullptr, &g_State.m_pSwapChain)))
		{
			// Win8 等老系统不认这个标志，退回普通交换链（Present(1,0) 跟垂直同步）。
			Desc.Flags = 0;
			if(FAILED(pFactory->CreateSwapChainForComposition(g_State.m_pDevice.Get(), &Desc, nullptr, &g_State.m_pSwapChain)))
				return false;
		}
		else
		{
			ComPtr<IDXGISwapChain2> pSwapChain2;
			if(SUCCEEDED(g_State.m_pSwapChain.As(&pSwapChain2)) && SUCCEEDED(pSwapChain2->SetMaximumFrameLatency(1)))
				g_State.m_pFrameLatency = pSwapChain2->GetFrameLatencyWaitableObject();
		}

		if(FAILED(g_HardwareApi.m_pDCompositionCreateDevice(pDxgiDevice.Get(), IID_PPV_ARGS(&g_State.m_pCompDevice))))
			return false;
		if(FAILED(g_State.m_pCompDevice->CreateTargetForHwnd(g_State.m_Window, TRUE, &g_State.m_pCompTarget)))
			return false;
		if(FAILED(g_State.m_pCompDevice->CreateVisual(&g_State.m_pCompVisual)))
			return false;
		if(FAILED(g_State.m_pCompVisual->SetContent(g_State.m_pSwapChain.Get())))
			return false;
		if(FAILED(g_State.m_pCompTarget->SetRoot(g_State.m_pCompVisual.Get())))
			return false;
		if(FAILED(g_State.m_pCompDevice->Commit()))
			return false;

		ComPtr<ID2D1Device> pD2dDevice;
		if(FAILED(g_State.m_pFactory1->CreateDevice(pDxgiDevice.Get(), &pD2dDevice)))
			return false;
		if(FAILED(pD2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_State.m_pContext)))
			return false;
		g_State.m_pContext->SetDpi(static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));

		if(!CreateBackBufferBitmap())
			return false;
		return true;
	}

	// 把后缓冲包成 D2D 位图并设为上下文目标。窗口尺寸变化后要重建。
	bool CreateBackBufferBitmap()
	{
		if(!g_State.m_pSwapChain || !g_State.m_pContext)
			return false;
		ComPtr<IDXGISurface> pSurface;
		if(FAILED(g_State.m_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pSurface))))
			return false;
		const D2D1_BITMAP_PROPERTIES1 Props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
		g_State.m_pBackBuffer.Reset();
		if(FAILED(g_State.m_pContext->CreateBitmapFromDxgiSurface(pSurface.Get(), &Props, &g_State.m_pBackBuffer)))
			return false;
		g_State.m_pContext->SetTarget(g_State.m_pBackBuffer.Get());
		return true;
	}

	// 尺寸变化后重建后端目标。硬件路径 ResizeBuffers，软件路径 Resize。
	void ResizeBackend()
	{
		// 遮罩位图尺寸跟着窗口走，一律作废。
		g_State.m_apMask[0].Reset();
		g_State.m_apMask[1].Reset();
		g_State.m_MaskReady[0] = false;
		g_State.m_MaskReady[1] = false;

		if(g_State.m_Backend == SState::EBackend::SOFTWARE)
		{
			if(g_State.m_pSoftTarget)
			{
				RECT Rect{};
				GetClientRect(g_State.m_Window, &Rect);
				g_State.m_pSoftTarget->Resize(D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(Rect.right, 1)), static_cast<UINT32>(std::max<LONG>(Rect.bottom, 1))));
			}
			return;
		}

		if(!g_State.m_pSwapChain || !g_State.m_pContext)
			return;
		RECT Rect{};
		GetClientRect(g_State.m_Window, &Rect);
		const UINT Width = static_cast<UINT>(std::max<LONG>(Rect.right - Rect.left, 1));
		const UINT Height = static_cast<UINT>(std::max<LONG>(Rect.bottom - Rect.top, 1));
		g_State.m_pContext->SetTarget(nullptr);
		g_State.m_pBackBuffer.Reset();
		const UINT ResizeFlags = g_State.m_pFrameLatency != nullptr ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
		if(FAILED(g_State.m_pSwapChain->ResizeBuffers(2, Width, Height, DXGI_FORMAT_B8G8R8A8_UNORM, ResizeFlags)))
		{
			DiscardDeviceResources();
			return;
		}
		CreateBackBufferBitmap();
	}

	// 左侧品牌图跟安装器共用同一张资源（RCDATA 102）。
	void LoadArtwork(ID2D1RenderTarget *pTarget)
	{
		if(g_State.m_pArtwork || pTarget == nullptr)
			return;
		const HMODULE Module = GetModuleHandleW(nullptr);
		const HRSRC Resource = FindResourceW(Module, MAKEINTRESOURCEW(102), RT_RCDATA);
		const HGLOBAL Loaded = Resource ? LoadResource(Module, Resource) : nullptr;
		auto *pData = Loaded ? static_cast<BYTE *>(LockResource(Loaded)) : nullptr;
		const DWORD DataSize = Resource ? SizeofResource(Module, Resource) : 0;
		ComPtr<IWICImagingFactory> pWic;
		ComPtr<IWICStream> pStream;
		ComPtr<IWICBitmapDecoder> pDecoder;
		ComPtr<IWICBitmapFrameDecode> pFrame;
		ComPtr<IWICFormatConverter> pConverter;
		if(pData && DataSize > 0 && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pWic))) &&
			SUCCEEDED(pWic->CreateStream(&pStream)) &&
			SUCCEEDED(pStream->InitializeFromMemory(pData, DataSize)) &&
			SUCCEEDED(pWic->CreateDecoderFromStream(pStream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &pDecoder)) &&
			SUCCEEDED(pDecoder->GetFrame(0, &pFrame)) &&
			SUCCEEDED(pWic->CreateFormatConverter(&pConverter)) &&
			SUCCEEDED(pConverter->Initialize(pFrame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
			pTarget->CreateBitmapFromWicBitmap(pConverter.Get(), nullptr, &g_State.m_pArtwork);
	}

	// Win7 兜底：只依赖基础 D2D1 工厂的 HwndRenderTarget。
	// DXGI 交换链 + DirectComposition 不可用，所以直接走这条老路。
	bool CreateSoftwareBackend()
	{
		RECT Rect{};
		GetClientRect(g_State.m_Window, &Rect);
		if(FAILED(g_State.m_pFactory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
			   D2D1::HwndRenderTargetProperties(g_State.m_Window, D2D1::SizeU(std::max<LONG>(Rect.right, 1), std::max<LONG>(Rect.bottom, 1))),
			   &g_State.m_pSoftTarget)))
			return false;
		g_State.m_pSoftTarget->SetDpi(static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
		g_State.m_Backend = SState::EBackend::SOFTWARE;
		LoadArtwork(g_State.m_pSoftTarget.Get());
		return true;
	}

	bool EnsureTarget()
	{
		if(g_State.m_Backend == SState::EBackend::HARDWARE && g_State.m_pContext)
			return true;
		if(g_State.m_Backend == SState::EBackend::SOFTWARE && g_State.m_pSoftTarget)
			return true;
		if(!g_State.m_pFactory)
			return false;
		// 先试硬件路径（Win8+），失败再退软件路径（Win7）。两套都失败才放弃。
		if(!g_State.m_ForceSoftware && CreateSwapChainBackend())
		{
			g_State.m_Backend = SState::EBackend::HARDWARE;
			g_State.m_BackendFailed = false;
			LoadArtwork(g_State.m_pContext.Get());
			return true;
		}
		ResetHardwareResources();
		if(CreateSoftwareBackend())
		{
			g_State.m_BackendFailed = false;
			return true;
		}
		// 硬件与软件两条路都失败：记下来，帧泵不再空转重试（等消息驱动）。
		g_State.m_BackendFailed = true;
		return false;
	}

	void PaintWindowButton(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, int Index, const STheme &Theme)
	{
		const bool Hover = g_State.m_HoverButton == Index;
		Fill(pTarget, Rect, Blend(Theme.Background(), Theme.HoverTint(), Hover ? 1.0f : 0.0f), 9);
		ID2D1SolidColorBrush *pBrush = Brush(pTarget, Hover ? Theme.Foreground() : Theme.Muted());
		if(!pBrush)
			return;
		const float CenterX = (Rect.left + Rect.right) * 0.5f;
		const float CenterY = (Rect.top + Rect.bottom) * 0.5f;
		if(Index == 2)
		{
			pTarget->DrawLine({CenterX - 4, CenterY - 4}, {CenterX + 4, CenterY + 4}, pBrush, 1.5f, g_State.m_pRound.Get());
			pTarget->DrawLine({CenterX + 4, CenterY - 4}, {CenterX - 4, CenterY + 4}, pBrush, 1.5f, g_State.m_pRound.Get());
		}
		else if(Index == 3)
		{
			// 主题切换：浅色画太阳（点一下变深），深色画月亮。
			// 之前用「整圆 + 背景色椭圆盖掉一半」拼月牙，盖片颜色和按钮悬停底色不一致，
			// 视觉上就成了一个残缺的加载圈，所以这里全部用实心图形画。
			// 图标形态跟着传入的 Theme 走，不读 g_State.m_Dark：扩散动画里旧场景
			// 还在画，若读全局状态图标会先于扩散翻面。
			if(Theme.m_Dark)
			{
				// 月牙 = 大圆减去偏移的小圆。挖片必须和按钮当前底色完全一致，
				// 否则会在悬停/非悬停两种底色下露出半圈接缝。
				const UINT32 Base = Blend(Theme.Background(), Theme.HoverTint(), Hover ? 1.0f : 0.0f);
				pTarget->FillEllipse(D2D1::Ellipse({CenterX, CenterY}, 6.2f, 6.2f), pBrush);
				if(ID2D1SolidColorBrush *pCut = Brush(pTarget, Base))
					pTarget->FillEllipse(D2D1::Ellipse({CenterX + 3.4f, CenterY - 2.2f}, 5.6f, 5.6f), pCut);
			}
			else
			{
				pTarget->FillEllipse(D2D1::Ellipse({CenterX, CenterY}, 3.6f, 3.6f), pBrush);
				for(int Ray = 0; Ray < 8; ++Ray)
				{
					const float Angle = static_cast<float>(Ray) * 0.7853982f;
					const float Cos = std::cos(Angle);
					const float Sin = std::sin(Angle);
					pTarget->DrawLine({CenterX + Cos * 5.4f, CenterY + Sin * 5.4f}, {CenterX + Cos * 7.2f, CenterY + Sin * 7.2f}, pBrush, 1.6f, g_State.m_pRound.Get());
				}
			}
		}
		else
			pTarget->DrawLine({CenterX - 5, CenterY}, {CenterX + 5, CenterY}, pBrush, 1.5f, g_State.m_pRound.Get());
	}

	void PaintActionButton(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, const std::wstring &Label, bool Primary, bool Hover, bool Press, const STheme &Theme)
	{
		const float Offset = Press ? 1.0f : 0.0f;
		const D2D1_RECT_F Face{Rect.left + Offset, Rect.top + Offset, Rect.right - Offset, Rect.bottom - Offset};
		const UINT32 FaceColor = Primary ? (Hover ? 0xC24D77 : Theme.Accent()) :
						   (Hover ? Theme.HoverTint() : Theme.Background());
		Fill(pTarget, Face, FaceColor, 12);
		if(!Primary)
			Stroke(pTarget, Face, Theme.Border(), 12);
		TextCentered(pTarget, Label, Face, 14, Primary ? 0xFFFFFF : Theme.Foreground(), Primary);
	}

	// 主题切换动画的时长与缓动：0.45s 三次方缓出，末段慢下来更像系统级过渡。
	constexpr float THEME_ANIM_SECONDS = 0.45f;
	float ThemeAnimProgress()
	{
		if(!g_State.m_ThemeAnimating)
			return 1.0f;
		const float Elapsed = static_cast<float>(Now() - g_State.m_ThemeAnimStart);
		const float Linear = std::clamp(Elapsed / THEME_ANIM_SECONDS, 0.0f, 1.0f);
		const float Inverse = 1.0f - Linear;
		return 1.0f - Inverse * Inverse * Inverse;
	}

	// 是否需要持续出帧：主题扩散动画，或进度条的往返扫光。
	// 窗口最小化/不可见时不出帧（Present 在最小化状态下会失败并导致反复重建设备）。
	bool AnimationActive()
	{
		const HWND Window = g_State.m_Window;
		if(Window == nullptr || !IsWindowVisible(Window) || IsIconic(Window))
			return false;
		if(g_State.m_BackendFailed)
			return false;
		if(g_State.m_ThemeAnimating)
			return true;
		if(g_State.m_HasActions)
			return false;
		return g_State.m_Indeterminate && !g_State.m_HasProgress.load();
	}

	// 界面分两层画：
	//   静态层 PaintStatic —— 底色、品牌卡、吉祥物、标题、按钮。只有主题或尺寸
	//                         变化才需要重画，扩散动画把它烘焙成遮罩位图。
	//   动态层 PaintDynamic —— 状态文字、百分比、进度条、FPS。每帧都必须重画，
	//                         否则动画期间进度条会被冻住（旧实现就是栽在这）。
	void PaintStatic(ID2D1RenderTarget *pTarget, bool Dark)
	{
		const STheme Theme{Dark};
		const int Slot = Dark ? 1 : 0;

		// 底色用实心矩形而不是 Clear()：Clear 会无视图层裁剪直接刷满整张目标，
		// 扩散动画里新主题一画就把整窗背景瞬切了，只剩下卡片和文字在动。
		Fill(pTarget, {0, 0, WIDTH, HEIGHT}, Theme.Background());

		ComPtr<ID2D1LinearGradientBrush> &pHero = g_State.m_apHero[Slot];
		if(!pHero)
		{
			const D2D1_GRADIENT_STOP aStops[] = {{0.0f, Color(Theme.HeroTop())}, {1.0f, Color(Theme.HeroBottom())}};
			ComPtr<ID2D1GradientStopCollection> pStops;
			if(SUCCEEDED(pTarget->CreateGradientStopCollection(aStops, 2, &pStops)))
				pTarget->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({16, 16}, {264, 418}), pStops.Get(), &pHero);
		}
		if(pHero)
			pTarget->FillRoundedRectangle(D2D1::RoundedRect({16, 16, 264, 418}, 24, 24), pHero.Get());
		else
			Fill(pTarget, {16, 16, 264, 418}, Theme.HeroTop(), 24);
		Stroke(pTarget, {16.5f, 16.5f, 263.5f, 417.5f}, Theme.HeroBorder(), 24);

		if(g_State.m_pArtwork)
		{
			const auto Size = g_State.m_pArtwork->GetSize();
			const float Scale = std::min(216.0f / Size.width, 274.0f / Size.height);
			const float ArtWidth = Size.width * Scale;
			const float ArtHeight = Size.height * Scale;
			const float Left = 140.0f - ArtWidth * 0.5f;
			const float Top = 185.0f - ArtHeight * 0.5f;
			pTarget->DrawBitmap(g_State.m_pArtwork.Get(), {Left, Top, Left + ArtWidth, Top + ArtHeight}, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
		}
		Text(pTarget, L"QmClient", {36, 340, 244, 377}, 24, Theme.Foreground(), true);
		if(!g_State.m_Version.empty())
			Text(pTarget, g_State.m_Version, {36, 380, 244, 402}, 11, Theme.Muted());

		Text(pTarget, g_State.m_Heading.empty() ? Tr(L"正在更新", L"Updating") : g_State.m_Heading, {296, 52, 712, 96}, 28, Theme.Foreground(), true);

		PaintWindowButton(pTarget, {WIDTH - 140, 12, WIDTH - 104, 44}, 3, Theme);
		PaintWindowButton(pTarget, {WIDTH - 96, 12, WIDTH - 60, 44}, 1, Theme);
		PaintWindowButton(pTarget, {WIDTH - 52, 12, WIDTH - 16, 44}, 2, Theme);
	}

	void PaintDynamic(ID2D1RenderTarget *pTarget, bool Dark)
	{
		const STheme Theme{Dark};

		if(g_State.m_HasActions)
		{
			TextWrapped(pTarget, g_State.m_ActionMessage, {296, 112, 712, 312}, 15, Theme.Muted());
			const bool HasSecondary = !g_State.m_SecondaryLabel.empty();
			const D2D1_RECT_F PrimaryRect = HasSecondary ? D2D1::RectF(296, 340, 500, 388) : D2D1::RectF(296, 340, 712, 388);
			PaintActionButton(pTarget, PrimaryRect, g_State.m_PrimaryLabel, true,
				g_State.m_HoverButton == 4, g_State.m_HoverButton == 4 && (GetKeyState(VK_LBUTTON) & 0x8000) != 0, Theme);
			if(HasSecondary)
				PaintActionButton(pTarget, {512, 340, 712, 388}, g_State.m_SecondaryLabel, false,
					g_State.m_HoverButton == 5, g_State.m_HoverButton == 5 && (GetKeyState(VK_LBUTTON) & 0x8000) != 0, Theme);
			return;
		}

		// 状态行：标题与百分比之间。以前是原生 STATIC 子控件，自绘化之后
		// 这里漏掉了绘制，窗口中间就一直是空的。
		std::wstring Status;
		{
			std::lock_guard<std::mutex> Lock(g_StatusMutex);
			Status = g_StatusText;
		}
		if(!Status.empty())
			Text(pTarget, Status, {296, 112, 712, 172}, 15, Theme.Muted());

		const bool HasProgress = g_State.m_HasProgress.load();
		const float Progress = std::clamp(g_State.m_Progress.load(), 0.0f, 0.99f);
		if(HasProgress)
			Text(pTarget, std::to_wstring(static_cast<int>(Progress * 100)) + L"%", {296, 194, 712, 260}, 44, Theme.Foreground(), true);
		else
			Text(pTarget, g_State.m_IndeterminateLabel.empty() ? Tr(L"准备中", L"Preparing") : g_State.m_IndeterminateLabel, {296, 194, 712, 260}, 32, Theme.Foreground(), true);

		Fill(pTarget, {296, 282, 712, 290}, Theme.Border(), 4);
		const UINT32 Rose = Theme.Accent();
		if(HasProgress)
		{
			const float ProgressWidth = 416 * Progress;
			if(ProgressWidth > 0)
				Fill(pTarget, {296, 282, 296 + ProgressWidth, 290}, Rose, std::min(4.0f, ProgressWidth * 0.5f));
		}
		else if(g_State.m_Indeterminate)
		{
			// 与安装器一致的往返扫光：端点速度为零，不会瞬移回起点。
			const float Phase = static_cast<float>(std::fmod(Now() - g_State.m_StartTick, 2.4)) / 2.4f;
			const float Offset = (1.0f - std::cos(Phase * 6.2831853f)) * 160.0f;
			Fill(pTarget, {296 + Offset, 282, 392 + Offset, 290}, Rose, 4);
		}

		if(g_State.m_ShowFps)
		{
			wchar_t aBuffer[32];
			swprintf_s(aBuffer, L"%.0f FPS", g_State.m_Fps);
			Text(pTarget, aBuffer, {600, 396, 712, 418}, 11, Theme.Muted());
		}
	}

	void PaintScene(ID2D1RenderTarget *pTarget, bool Dark)
	{
		PaintStatic(pTarget, Dark);
		PaintDynamic(pTarget, Dark);
	}

	// 把静态层烘焙进遮罩位图（每种主题一张）。动态层不进来：进度条、状态文字
	// 每帧照常重画，所以切换主题时进度条不会冻住。
	bool RenderMaskToBitmap(int Slot, bool Dark)
	{
		if(!g_State.m_pContext)
			return false;
		if(!g_State.m_apMask[Slot])
		{
			RECT Rect{};
			GetClientRect(g_State.m_Window, &Rect);
			const D2D1_SIZE_U Size = D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(Rect.right, 1)), static_cast<UINT32>(std::max<LONG>(Rect.bottom, 1)));
			const D2D1_BITMAP_PROPERTIES1 Props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
				D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
			if(FAILED(g_State.m_pContext->CreateBitmap(Size, nullptr, 0, &Props, &g_State.m_apMask[Slot])))
				return false;
		}
		g_State.m_pContext->SetTarget(g_State.m_apMask[Slot].Get());
		g_State.m_pContext->BeginDraw();
		PaintStatic(g_State.m_pContext.Get(), Dark);
		const HRESULT Result = g_State.m_pContext->EndDraw();
		g_State.m_pContext->SetTarget(g_State.m_pBackBuffer.Get());
		if(FAILED(Result))
			return false;
		g_State.m_MaskReady[Slot] = true;
		return true;
	}

	// 扩散动画的一帧：先铺旧主题静态层，再用圆形裁剪叠上新主题静态层，
	// 最后把动态层（按新主题）完整画在最上面。三步都是位图/少量矢量，
	// 与场景复杂度无关，也不会冻住进度条。
	void PaintRevealFrame(ID2D1RenderTarget *pTarget, bool Hardware)
	{
		const int FromSlot = g_State.m_ThemeFromDark ? 1 : 0;
		const int ToSlot = g_State.m_Dark ? 1 : 0;

		// 旧主题静态层打底。
		if(g_State.m_apMask[FromSlot])
			pTarget->DrawBitmap(g_State.m_apMask[FromSlot].Get(), {0, 0, WIDTH, HEIGHT}, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
		else
			PaintStatic(pTarget, g_State.m_ThemeFromDark);

		const float Progress = ThemeAnimProgress();
		const float CenterX = WIDTH - 122.0f;
		const float CenterY = 28.0f;
		const float Reach = std::hypot(std::max(CenterX, WIDTH - CenterX), HEIGHT);
		// 起手给一点基础半径，让圆一开始就盖住图标本身，扩散像是从图标里长出来。
		const float Radius = 18.0f + Progress * Reach;

		// 圆形裁剪贴新主题静态层。软件后端没有 D2D1.1 的 layer 优化，
		// 但 ID2D1RenderTarget::PushLayer 两边都支持，代码可以共用。
		ComPtr<ID2D1EllipseGeometry> pReveal;
		if(SUCCEEDED(g_State.m_pFactory->CreateEllipseGeometry(D2D1::Ellipse({CenterX, CenterY}, Radius, Radius), &pReveal)))
		{
			if(!g_State.m_pLayer)
				pTarget->CreateLayer(nullptr, &g_State.m_pLayer);
			if(g_State.m_pLayer)
			{
				pTarget->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), pReveal.Get()), g_State.m_pLayer.Get());
				if(g_State.m_apMask[ToSlot])
					pTarget->DrawBitmap(g_State.m_apMask[ToSlot].Get(), {0, 0, WIDTH, HEIGHT}, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
				else
					PaintStatic(pTarget, g_State.m_Dark);
				pTarget->PopLayer();
			}
		}

		// 动态层永远画最新的，并且在新主题配色下。
		PaintDynamic(pTarget, g_State.m_Dark);
		(void)Hardware;
	}

	// 帧率统计，每 500ms 折算一次。
	void TickFps()
	{
		g_State.m_FrameCount++;
		const double Stamp = Now();
		if(Stamp - g_State.m_FpsStamp >= 0.5)
		{
			g_State.m_Fps = static_cast<float>(g_State.m_FrameCount / (Stamp - g_State.m_FpsStamp));
			g_State.m_FrameCount = 0;
			g_State.m_FpsStamp = Stamp;
			// 临时诊断：设了环境变量就把实测帧率追加到文件，用于客观验收。
			if(const char *pLog = std::getenv("QM_UPDATER_FPS_LOG"))
				if(FILE *pFile = std::fopen(pLog, "a"))
				{
					std::fprintf(pFile, "%.1f\n", g_State.m_Fps);
					std::fclose(pFile);
				}
		}
	}

	// 硬件后端出帧。返回 false 表示本拍被跳过（没有空槽）或设备已重建。
	bool RenderFrameHardware()
	{
		ID2D1DeviceContext *pTarget = g_State.m_pContext.Get();
		if(g_State.m_ThemeAnimating)
		{
			if(!g_State.m_MaskReady[g_State.m_ThemeFromDark ? 1 : 0])
				RenderMaskToBitmap(g_State.m_ThemeFromDark ? 1 : 0, g_State.m_ThemeFromDark);
			if(!g_State.m_MaskReady[g_State.m_Dark ? 1 : 0])
				RenderMaskToBitmap(g_State.m_Dark ? 1 : 0, g_State.m_Dark);
		}

		// 先等一个空槽：窗口被遮挡、息屏或远程会话降频时，DWM 不再消费帧，
		// 没有这一步 Present 会一直阻塞，整个消息循环跟着冻住。
		// 超时只跳过本拍，界面依然能响应关闭/拖动。
		if(g_State.m_pFrameLatency != nullptr && WaitForSingleObject(g_State.m_pFrameLatency, 30) != WAIT_OBJECT_0)
			return false;

		pTarget->SetTarget(g_State.m_pBackBuffer.Get());
		pTarget->BeginDraw();
		if(g_State.m_ThemeAnimating)
			PaintRevealFrame(pTarget, true);
		else
			PaintScene(pTarget, g_State.m_Dark);
		if(FAILED(pTarget->EndDraw()))
		{
			DiscardDeviceResources();
			return false;
		}
		// Present(1, 0) 会阻塞到垂直同步。调用方必须保证此时没有别的帧在等，
		// 否则队列会越积越多，动画看起来像卡住。
		// 始终按垂直同步提交：帧率锁定刷新率，不会空转烧 GPU。
		// 上面已经等过空槽，所以这里最多只等一拍的垂直同步。
		if(FAILED(g_State.m_pSwapChain->Present(1, 0)))
		{
			DiscardDeviceResources();
			return false;
		}
		return true;
	}

	// 软件后端出帧（Win7）：画到 HwndRenderTarget。
	// 这里没有交换链可以靠垂直同步自节拍，改用 DwmFlush 等下一次桌面合成，
	// 否则帧泵会以 CPU 极限速度空转。
	void RenderFrameSoftware()
	{
		ID2D1HwndRenderTarget *pTarget = g_State.m_pSoftTarget.Get();
		pTarget->BeginDraw();
		if(g_State.m_ThemeAnimating)
			PaintRevealFrame(pTarget, false);
		else
			PaintScene(pTarget, g_State.m_Dark);
		if(pTarget->EndDraw() == D2DERR_RECREATE_TARGET)
		{
			DiscardDeviceResources();
			return;
		}
		DwmFlush();
	}

	void RenderFrame()
	{
		if(!EnsureTarget())
			return;
		if(g_State.m_Backend == SState::EBackend::HARDWARE)
		{
			// 没有空槽被跳过的那一拍不算帧，否则遮挡时帧率会虚高。
			if(RenderFrameHardware())
				TickFps();
		}
		else
		{
			RenderFrameSoftware();
			TickFps();
		}
	}

	int HitTestButton(int X, int Y)
	{
		const float DipX = static_cast<float>(X) * 96.0f / static_cast<float>(g_State.m_Dpi);
		const float DipY = static_cast<float>(Y) * 96.0f / static_cast<float>(g_State.m_Dpi);
		if(g_State.m_HasActions && DipY >= 340 && DipY <= 388)
		{
			const bool HasSecondary = !g_State.m_SecondaryLabel.empty();
			if(DipX >= 296 && DipX <= (HasSecondary ? 500 : 712))
				return 4;
			if(HasSecondary && DipX >= 512 && DipX <= 712)
				return 5;
		}
		if(DipY < 12 || DipY > 44)
			return 0;
		if(DipX >= WIDTH - 140 && DipX <= WIDTH - 104)
			return 3;
		if(DipX >= WIDTH - 96 && DipX <= WIDTH - 60)
			return 1;
		if(DipX >= WIDTH - 52 && DipX <= WIDTH - 16)
			return 2;
		return 0;
	}

	LRESULT CALLBACK WindowProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
	{
		switch(Message)
		{
		case WM_NCHITTEST:
		{
			POINT Point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
			ScreenToClient(hWnd, &Point);
			if(Point.x >= 0 && Point.x < Pixels(WIDTH) && Point.y >= 0 && Point.y < Pixels(48))
				return HitTestButton(Point.x, Point.y) ? HTCLIENT : HTCAPTION;
			return HTCLIENT;
		}
		case WM_NCLBUTTONDBLCLK:
			if(wParam == HTCAPTION)
				return 0;
			return DefWindowProcW(hWnd, Message, wParam, lParam);
		case WM_QM_UPDATE_STATUS:
			ApplyPendingStatus();
			return 0;
		case WM_QM_UPDATE_PROGRESS:
			// 进度更新可能来得非常密（解压线程按块上报）。这里只标脏，让 WM_PAINT
			// 合并成一次绘制；直接在消息处理里 Present 会把消息队列拖成一条长队。
			InvalidateRect(hWnd, nullptr, FALSE);
			return 0;
		case WM_PAINT:
			// 所有绘制都在界面线程，硬件/软件后端统一在这里出帧。WM_PAINT 本身
			// 就是被系统合并过的，是保底的一次性重绘入口。
			RenderFrame();
			ValidateRect(hWnd, nullptr);
			return 0;
		case WM_ERASEBKGND:
			return 1;
		case WM_MOUSEMOVE:
		{
			const int Button = HitTestButton(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
			if(Button != g_State.m_HoverButton)
			{
				g_State.m_HoverButton = Button;
				RenderFrame();
			}
			TRACKMOUSEEVENT Track{sizeof(Track), TME_LEAVE, hWnd, 0};
			TrackMouseEvent(&Track);
			return 0;
		}
		case WM_MOUSELEAVE:
			if(g_State.m_HoverButton != 0)
			{
				g_State.m_HoverButton = 0;
				RenderFrame();
			}
			return 0;
		case WM_LBUTTONUP:
		{
			const int Button = HitTestButton(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
			if(Button == 1)
				ShowWindow(hWnd, SW_MINIMIZE);
			else if(Button == 2)
				PostMessageW(hWnd, WM_CLOSE, 0, 0);
			else if(Button == 3)
				ToggleTheme();
			else if(Button == 4)
				g_State.m_ActionResult = 1;
			else if(Button == 5)
				g_State.m_ActionResult = 2;
			return 0;
		}
		case WM_SETTINGCHANGE:
			ReadTheme();
			return 0;
		case WM_DPICHANGED:
		{
			g_State.m_Dpi = HIWORD(wParam);
			const auto *pRect = reinterpret_cast<RECT *>(lParam);
			SetWindowPos(hWnd, nullptr, pRect->left, pRect->top, pRect->right - pRect->left, pRect->bottom - pRect->top, SWP_NOZORDER | SWP_NOACTIVATE);
			// DPI 变了，遮罩位图与文字排版全部失效，必须整体重建。
			ResetBrushes();
			g_State.m_apMask[0].Reset();
			g_State.m_apMask[1].Reset();
			g_State.m_MaskReady[0] = false;
			g_State.m_MaskReady[1] = false;
			if(g_State.m_pContext)
				g_State.m_pContext->SetDpi(static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
			if(g_State.m_pSoftTarget)
				g_State.m_pSoftTarget->SetDpi(static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
			ResizeBackend();
			RenderFrame();
			return 0;
		}
		case WM_SIZE:
			if(wParam != SIZE_MINIMIZED)
			{
				ResizeBackend();
				RenderFrame();
			}
			return 0;
		case WM_CLOSE:
			// 写入阶段关窗会留下半个安装目录，此时忽略；其余阶段（等客户端退出、
			// 演示、失败后停留）允许正常关闭，否则用户只能去任务管理器结束进程。
			if(g_State.m_Writing)
				return 0;
			if(g_State.m_HasActions)
			{
				g_State.m_ActionResult = 2;
				return 0;
			}
			DestroyWindow(hWnd);
			return 0;
		case WM_QUERYENDSESSION:
			return FALSE;
		case WM_DESTROY:
			g_State.m_Window = nullptr;
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(hWnd, Message, wParam, lParam);
		}
	}

	unsigned ReadSystemDpi()
	{
		const HMODULE User32 = GetModuleHandleW(L"user32.dll");
		using FGetDpi = UINT(WINAPI *)();
		const auto pGetDpi = reinterpret_cast<FGetDpi>(GetProcAddress(User32, "GetDpiForSystem"));
		if(pGetDpi)
			return pGetDpi();
		const HDC Screen = GetDC(nullptr);
		const unsigned Dpi = Screen ? static_cast<unsigned>(GetDeviceCaps(Screen, LOGPIXELSX)) : 96;
		if(Screen)
			ReleaseDC(nullptr, Screen);
		return Dpi;
	}

	bool CreateInfrastructure(void *pInstance)
	{
		const auto Instance = static_cast<HINSTANCE>(pInstance);
		const HRESULT ComResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		if(FAILED(ComResult) && ComResult != RPC_E_CHANGED_MODE)
			return false;
		INITCOMMONCONTROLSEX Controls{sizeof(Controls), ICC_STANDARD_CLASSES};
		InitCommonControlsEx(&Controls);
		// 硬件后端需要 D2D1.1 工厂；未安装 Win7 平台更新时只创建基础工厂，
		// 仍可运行 HwndRenderTarget 软件后端，不能因为 D2D1.1 缺失而整窗失败。
		D2D1_FACTORY_OPTIONS Options{};
		if(FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &Options, reinterpret_cast<void **>(g_State.m_pFactory1.GetAddressOf()))))
		{
			if(FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &Options, reinterpret_cast<void **>(g_State.m_pFactory.GetAddressOf()))))
				return false;
		}
		else
		{
			g_State.m_pFactory1.As(&g_State.m_pFactory);
		}
		if(FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(g_State.m_pWrite.GetAddressOf()))))
			return false;
		D2D1_STROKE_STYLE_PROPERTIES StrokeProperties = D2D1::StrokeStyleProperties();
		StrokeProperties.startCap = D2D1_CAP_STYLE_ROUND;
		StrokeProperties.endCap = D2D1_CAP_STYLE_ROUND;
		g_State.m_pFactory->CreateStrokeStyle(StrokeProperties, nullptr, 0, &g_State.m_pRound);
		(void)Instance;
		return true;
	}
}

namespace QmUpdateUi
{
	namespace
	{
		HWND CreateWindowInternal(void *pInstance, const wchar_t *pWindowTitle, const wchar_t *pHeading, const wchar_t *pStatus, const wchar_t *pVersion, bool English)
		{
			const auto Instance = static_cast<HINSTANCE>(pInstance);
			g_State.m_English = English;
			// 左侧品牌区始终显示版本：调用方没给（还没读到已安装版本）时用本程序的版本资源，
			// 至少不会是一片空白。
			g_State.m_Version = pVersion != nullptr && *pVersion != L'\0' ? pVersion : ExecutableVersion();
			g_State.m_Heading = pHeading != nullptr ? pHeading : L"";
			g_State.m_HasActions = false;
			g_State.m_ActionMessage.clear();
			g_State.m_PrimaryLabel.clear();
			g_State.m_SecondaryLabel.clear();
			g_State.m_IndeterminateLabel.clear();
			g_State.m_ActionResult = 0;
			g_State.m_Indeterminate = true;
			g_State.m_StartTick = Now();
			if(!CreateInfrastructure(pInstance))
				return nullptr;

			g_State.m_Dpi = ReadSystemDpi();
			WNDCLASSEXW Class{};
			Class.cbSize = sizeof(Class);
			Class.hInstance = Instance;
			Class.lpfnWndProc = WindowProc;
			Class.lpszClassName = L"QmClientUpdateWindow";
			Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
			Class.hIcon = LoadIconW(Instance, MAKEINTRESOURCEW(1));
			if(!RegisterClassExW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
				return nullptr;

			const DWORD Style = WS_POPUP | WS_BORDER | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
			RECT Rect{0, 0, Pixels(WIDTH), Pixels(HEIGHT)};
			using FAdjustRect = BOOL(WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT);
			const auto pAdjustRect = reinterpret_cast<FAdjustRect>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
			if(pAdjustRect)
				pAdjustRect(&Rect, Style, FALSE, 0, g_State.m_Dpi);
			else
				AdjustWindowRectEx(&Rect, Style, FALSE, 0);
			RECT WorkArea{0, 0, Pixels(WIDTH), Pixels(HEIGHT)};
			SystemParametersInfoW(SPI_GETWORKAREA, 0, &WorkArea, 0);
			const int WindowWidth = Rect.right - Rect.left;
			const int WindowHeight = Rect.bottom - Rect.top;
			const int X = WorkArea.left + (WorkArea.right - WorkArea.left - WindowWidth) / 2;
			const int Y = WorkArea.top + (WorkArea.bottom - WorkArea.top - WindowHeight) / 2;
			const std::wstring Title = pWindowTitle != nullptr ? pWindowTitle : Tr(L"QmClient 更新", L"QmClient Update");
			const HWND Window = CreateWindowExW(WS_EX_APPWINDOW, Class.lpszClassName, Title.c_str(), Style, X, Y, WindowWidth, WindowHeight, nullptr, nullptr, Instance, nullptr);
			if(!Window)
				return nullptr;
			g_State.m_Window = Window;
			ReadTheme();

			if(pStatus != nullptr)
				SetStatus(pStatus, true);
			ApplyPendingStatus();
			ShowWindow(Window, SW_SHOWNORMAL);
			RenderFrame();
			return Window;
		}
	}

	HWND Create(void *pInstance, const wchar_t *pStatus, const wchar_t *pVersion, bool English)
	{
		return CreateWindowInternal(pInstance, nullptr, nullptr, pStatus, pVersion, English);
	}

	HWND CreateOperation(void *pInstance, const wchar_t *pWindowTitle, const wchar_t *pHeading, const wchar_t *pStatus, const wchar_t *pVersion, bool English)
	{
		return CreateWindowInternal(pInstance, pWindowTitle, pHeading, pStatus, pVersion, English);
	}

	void SetHeading(const wchar_t *pText)
	{
		g_State.m_Heading = pText != nullptr ? pText : L"";
		g_State.m_Layouts.clear();
		RenderFrame();
	}

	void SetIndeterminateLabel(const wchar_t *pText)
	{
		g_State.m_IndeterminateLabel = pText != nullptr ? pText : L"";
		g_State.m_Layouts.clear();
		RenderFrame();
	}

	void ShowActions(const wchar_t *pMessage, const wchar_t *pPrimary, const wchar_t *pSecondary)
	{
		g_State.m_ActionMessage = pMessage != nullptr ? pMessage : L"";
		g_State.m_PrimaryLabel = pPrimary != nullptr ? pPrimary : L"";
		g_State.m_SecondaryLabel = pSecondary != nullptr ? pSecondary : L"";
		g_State.m_HasActions = true;
		g_State.m_ActionResult = 0;
		g_State.m_HoverButton = 0;
		g_State.m_Indeterminate = false;
		g_State.m_Layouts.clear();
		RenderFrame();
	}

	void HideActions()
	{
		g_State.m_HasActions = false;
		g_State.m_ActionMessage.clear();
		g_State.m_PrimaryLabel.clear();
		g_State.m_SecondaryLabel.clear();
		g_State.m_ActionResult = 0;
		g_State.m_HoverButton = 0;
		RenderFrame();
	}

	EAction RunActionLoop()
	{
		while(g_State.m_Window != nullptr && g_State.m_ActionResult == 0)
		{
			MSG Message;
			while(PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
			{
				if(Message.message == WM_QUIT)
					return EAction::NONE;
				if(!IsDialogMessageW(g_State.m_Window, &Message))
				{
					TranslateMessage(&Message);
					DispatchMessageW(&Message);
				}
			}
			if(NeedsFrame())
				FrameTick();
			else
				Sleep(2);
		}
		const int Result = g_State.m_ActionResult;
		g_State.m_ActionResult = 0;
		return Result == 1 ? EAction::PRIMARY : Result == 2 ? EAction::SECONDARY :
								      EAction::NONE;
	}

	bool NeedsFrame()
	{
		return AnimationActive();
	}

	// 消息泵每轮调一次：需要动画就出一条帧。Present(1,0) 会阻塞到下一次
	// 垂直同步，所以这个函数本身自带节拍，调用方不需要任何 Sleep/定时器，
	// 帧率就等于显示器刷新率。静止时直接返回，CPU 占用为零。
	void FrameTick()
	{
		if(!AnimationActive())
			return;
		if(g_State.m_ThemeAnimating && ThemeAnimProgress() >= 1.0f)
		{
			g_State.m_ThemeAnimating = false;
			// 动画结束，遮罩作废，下次切换重新按当时状态烘焙。
			g_State.m_MaskReady[0] = false;
			g_State.m_MaskReady[1] = false;
		}
		RenderFrame();
	}

	void SetVersion(const wchar_t *pVersion)
	{
		g_State.m_Version = pVersion != nullptr ? pVersion : L"";
		// 版本号变了，排版缓存里的旧文本作废。
		g_State.m_Layouts.clear();
		RenderFrame();
	}

	void SetWriting(bool Writing)
	{
		g_State.m_Writing = Writing;
	}

	void SetStatus(const wchar_t *pText, bool Indeterminate)
	{
		{
			std::lock_guard<std::mutex> Lock(g_StatusMutex);
			g_PendingStatus = pText != nullptr ? pText : L"";
			g_PendingIndeterminate = Indeterminate;
			g_StatusDirty = true;
		}
		if(Indeterminate)
		{
			g_State.m_HasProgress = false;
			g_State.m_Progress = 0.0f;
		}
		if(g_State.m_Window != nullptr)
			PostMessageW(g_State.m_Window, WM_QM_UPDATE_STATUS, 0, 0);
	}

	void SetProgress(float Progress)
	{
		g_State.m_Progress = std::clamp(Progress, 0.0f, 1.0f);
		g_State.m_HasProgress = true;
		if(g_State.m_Window != nullptr)
			PostMessageW(g_State.m_Window, WM_QM_UPDATE_PROGRESS, 0, 0);
	}

	void ForceSoftwareBackend(bool Force)
	{
		g_State.m_ForceSoftware = Force;
	}

	void RunDemo(void *pInstance, const wchar_t *pVersion, bool English)
	{
		const HWND Window = Create(pInstance, nullptr, pVersion, English);
		if(Window == nullptr)
			return;
		g_State.m_ShowFps = true;
		g_State.m_FpsStamp = Now();
		const wchar_t *apPhases[] = {
			Tr(L"正在等待客户端退出…", L"Waiting for the client to exit…"),
			Tr(L"正在验证更新包的签名…", L"Verifying the update signature…"),
			Tr(L"正在应用更新…", L"Applying the update…"),
			Tr(L"更新完成，正在重新启动客户端…", L"Update complete. Restarting the client…"),
		};
		// 验收用：设了环境变量就让演示自己来回切主题，便于连续观察扩散动画的帧率。
		const bool CycleTheme = std::getenv("QM_UPDATER_THEME_CYCLE") != nullptr;
		bool Running = true;
		size_t Index = 0;
		while(Running)
		{
			SetStatus(apPhases[Index], true);
			const double Start = Now();
			while(Now() - Start < 1.6 && Running)
			{
				MSG Message;
				while(PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
				{
					if(Message.message == WM_QUIT)
					{
						Running = false;
						break;
					}
					if(!IsDialogMessageW(Window, &Message))
					{
						TranslateMessage(&Message);
						DispatchMessageW(&Message);
					}
				}
				if(!Running)
					break;
				// 动画期间每条一帧，Present 自带垂直同步节拍；静止时让出 CPU。
				if(NeedsFrame())
					FrameTick();
				else
					Sleep(2);
			}
			Index = (Index + 1) % std::size(apPhases);
			if(CycleTheme && Running)
				ToggleTheme();
		}
	}
}
