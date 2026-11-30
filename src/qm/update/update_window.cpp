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

#include <commctrl.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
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
#include <iterator>
#include <mutex>
#include <string>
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
		// 0 = 跟随系统，1 = 强制浅色，2 = 强制深色；只在本次运行内生效。
		int m_ThemeOverride = 0;
		// 主题切换的扩散动画：从图标中心长出一个圆，把新配色铺开。
		bool m_ThemeAnimating = false;
		bool m_ThemeFromDark = false;
		ULONGLONG m_ThemeAnimStart = 0;
		ComPtr<ID2D1EllipseGeometry> m_pRevealGeometry;
		ULONGLONG m_StartTick = 0;
		ComPtr<ID2D1Factory> m_pFactory;
		ComPtr<IDWriteFactory> m_pWrite;
		ComPtr<ID2D1HwndRenderTarget> m_pTarget;
		ComPtr<ID2D1Bitmap> m_pArtwork;
		ComPtr<ID2D1LinearGradientBrush> m_pHero;
		ComPtr<ID2D1StrokeStyle> m_pRound;
		std::vector<STextFormat> m_vFormats;
		std::wstring m_Version;
		HFONT m_Font = nullptr;
		HBRUSH m_BackBrush = nullptr;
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

	void Fill(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, UINT32 Rgb, float Radius = 0)
	{
		ComPtr<ID2D1SolidColorBrush> pBrush;
		if(SUCCEEDED(pTarget->CreateSolidColorBrush(Color(Rgb), &pBrush)))
			pTarget->FillRoundedRectangle(D2D1::RoundedRect(Rect, Radius, Radius), pBrush.Get());
	}

	void Stroke(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, UINT32 Rgb, float Radius = 0)
	{
		ComPtr<ID2D1SolidColorBrush> pBrush;
		if(SUCCEEDED(pTarget->CreateSolidColorBrush(Color(Rgb), &pBrush)))
			pTarget->DrawRoundedRectangle(D2D1::RoundedRect(Rect, Radius, Radius), pBrush.Get());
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

	void Text(ID2D1RenderTarget *pTarget, const std::wstring &Value, D2D1_RECT_F Rect, float Size, UINT32 Rgb, bool Bold = false, bool Center = false)
	{
		IDWriteTextFormat *pFormat = TextFormat(Size, Bold, Center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
		if(!pFormat)
			return;
		ComPtr<ID2D1SolidColorBrush> pBrush;
		if(FAILED(pTarget->CreateSolidColorBrush(Color(Rgb), &pBrush)))
			return;
		pTarget->DrawText(Value.c_str(), static_cast<UINT32>(Value.size()), pFormat, Rect, pBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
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
		g_State.m_pHero.Reset();
		if(g_State.m_BackBrush)
			DeleteObject(g_State.m_BackBrush);
		const UINT32 Bg = STheme{g_State.m_Dark}.Background();
		g_State.m_BackBrush = CreateSolidBrush(RGB((Bg >> 16) & 255, (Bg >> 8) & 255, Bg & 255));
		const STheme Theme{g_State.m_Dark};
		const BOOL Dark = g_State.m_Dark;
		DwmSetWindowAttribute(g_State.m_Window, 20, &Dark, sizeof(Dark));
		const UINT32 Frame = Theme.Border();
		const COLORREF FrameColor = RGB((Frame >> 16) & 255, (Frame >> 8) & 255, Frame & 255);
		const DWM_WINDOW_CORNER_PREFERENCE Corners = DWMWCP_ROUND;
		DwmSetWindowAttribute(g_State.m_Window, DWMWA_BORDER_COLOR, &FrameColor, sizeof(FrameColor));
		DwmSetWindowAttribute(g_State.m_Window, DWMWA_WINDOW_CORNER_PREFERENCE, &Corners, sizeof(Corners));
		RedrawWindow(g_State.m_Window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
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
		{
			std::lock_guard<std::mutex> Lock(g_StatusMutex);
			g_StatusDirty = false;
		}
		RedrawWindow(g_State.m_Window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	}

	bool EnsureTarget()
	{
		if(g_State.m_pTarget)
			return true;
		if(!g_State.m_pFactory)
			return false;
		RECT Rect{};
		GetClientRect(g_State.m_Window, &Rect);
		if(FAILED(g_State.m_pFactory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
			   D2D1::HwndRenderTargetProperties(g_State.m_Window, D2D1::SizeU(Rect.right, Rect.bottom)), &g_State.m_pTarget)))
			return false;
		g_State.m_pTarget->SetDpi(static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
		// 左侧品牌图跟安装器共用同一张资源（RCDATA 102）。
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
			g_State.m_pTarget->CreateBitmapFromWicBitmap(pConverter.Get(), nullptr, &g_State.m_pArtwork);
		return true;
	}

	void Layout()
	{
		const HFONT OldFont = g_State.m_Font;
		g_State.m_Font = CreateFontW(-Pixels(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
		if(OldFont)
			DeleteObject(OldFont);
	}

	void PaintWindowButton(ID2D1RenderTarget *pTarget, D2D1_RECT_F Rect, int Index, const STheme &Theme)
	{
		const bool Hover = g_State.m_HoverButton == Index;
		Fill(pTarget, Rect, Blend(Theme.Background(), Theme.HoverTint(), Hover ? 1.0f : 0.0f), 9);
		ComPtr<ID2D1SolidColorBrush> pBrush;
		if(FAILED(pTarget->CreateSolidColorBrush(Color(Hover ? Theme.Foreground() : Theme.Muted()), &pBrush)))
			return;
		const float CenterX = (Rect.left + Rect.right) * 0.5f;
		const float CenterY = (Rect.top + Rect.bottom) * 0.5f;
		if(Index == 2)
		{
			pTarget->DrawLine({CenterX - 4, CenterY - 4}, {CenterX + 4, CenterY + 4}, pBrush.Get(), 1.5f, g_State.m_pRound.Get());
			pTarget->DrawLine({CenterX + 4, CenterY - 4}, {CenterX - 4, CenterY + 4}, pBrush.Get(), 1.5f, g_State.m_pRound.Get());
		}
		else if(Index == 3)
		{
			// 主题切换：浅色画太阳（点一下变深），深色画月亮。
			// 之前用「整圆 + 背景色椭圆盖掉一半」拼月牙，盖片颜色和按钮悬停底色不一致，
			// 视觉上就成了一个残缺的加载圈，所以这里全部用实心图形画。
			if(g_State.m_Dark)
			{
				// 月牙 = 大圆减去偏移的小圆。挖片必须和按钮当前底色完全一致，
				// 否则会在悬停/非悬停两种底色下露出半圈接缝。
				const UINT32 Base = Blend(Theme.Background(), Theme.HoverTint(), Hover ? 1.0f : 0.0f);
				pTarget->FillEllipse(D2D1::Ellipse({CenterX, CenterY}, 6.2f, 6.2f), pBrush.Get());
				ComPtr<ID2D1SolidColorBrush> pCut;
				if(SUCCEEDED(pTarget->CreateSolidColorBrush(Color(Base), &pCut)))
					pTarget->FillEllipse(D2D1::Ellipse({CenterX + 3.4f, CenterY - 2.2f}, 5.6f, 5.6f), pCut.Get());
			}
			else
			{
				pTarget->FillEllipse(D2D1::Ellipse({CenterX, CenterY}, 3.6f, 3.6f), pBrush.Get());
				for(int Ray = 0; Ray < 8; ++Ray)
				{
					const float Angle = static_cast<float>(Ray) * 0.7853982f;
					const float Cos = std::cos(Angle);
					const float Sin = std::sin(Angle);
					pTarget->DrawLine({CenterX + Cos * 5.4f, CenterY + Sin * 5.4f}, {CenterX + Cos * 7.2f, CenterY + Sin * 7.2f}, pBrush.Get(), 1.6f, g_State.m_pRound.Get());
				}
			}
		}
		else
			pTarget->DrawLine({CenterX - 5, CenterY}, {CenterX + 5, CenterY}, pBrush.Get(), 1.5f, g_State.m_pRound.Get());
	}

	// 主题切换动画的时长与缓动：0.45s 三次方缓出，末段慢下来更像系统级过渡。
	constexpr float THEME_ANIM_SECONDS = 0.45f;
	float ThemeAnimProgress()
	{
		if(!g_State.m_ThemeAnimating)
			return 1.0f;
		const float Elapsed = static_cast<float>(GetTickCount64() - g_State.m_ThemeAnimStart) / 1000.0f;
		const float Linear = std::clamp(Elapsed / THEME_ANIM_SECONDS, 0.0f, 1.0f);
		const float Inverse = 1.0f - Linear;
		return 1.0f - Inverse * Inverse * Inverse;
	}

	// 把一整套界面按指定主题画一遍；动画时先画旧主题，再用圆形裁剪重画新主题。
	void PaintScene(ID2D1RenderTarget *pTarget, bool Dark)
	{
		const STheme Theme{Dark};

		if(!g_State.m_pHero)
		{
			const D2D1_GRADIENT_STOP aStops[] = {{0.0f, Color(Theme.HeroTop())}, {1.0f, Color(Theme.HeroBottom())}};
			ComPtr<ID2D1GradientStopCollection> pStops;
			if(SUCCEEDED(pTarget->CreateGradientStopCollection(aStops, 2, &pStops)))
				pTarget->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({16, 16}, {264, 418}), pStops.Get(), &g_State.m_pHero);
		}
		if(g_State.m_pHero)
			pTarget->FillRoundedRectangle(D2D1::RoundedRect({16, 16, 264, 418}, 24, 24), g_State.m_pHero.Get());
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

		// 右侧只保留进度页：标题 → 状态（原生 STATIC）→ 百分比 → 进度条。
		Text(pTarget, Tr(L"正在更新", L"Updating"), {296, 52, 712, 96}, 28, Theme.Foreground(), true);
		const bool HasProgress = g_State.m_HasProgress.load();
		const float Progress = std::clamp(g_State.m_Progress.load(), 0.0f, 0.99f);
		if(HasProgress)
			Text(pTarget, std::to_wstring(static_cast<int>(Progress * 100)) + L"%", {296, 194, 712, 260}, 44, Theme.Foreground(), true);
		else
			Text(pTarget, Tr(L"准备中", L"Preparing"), {296, 194, 712, 260}, 32, Theme.Foreground(), true);

		const UINT32 Track = Theme.Border();
		Fill(pTarget, {296, 282, 712, 290}, Track, 4);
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
			const float Phase = static_cast<float>((GetTickCount64() - g_State.m_StartTick) % 2400) / 2400.0f;
			const float Offset = (1.0f - std::cos(Phase * 6.2831853f)) * 160.0f;
			Fill(pTarget, {296 + Offset, 282, 392 + Offset, 290}, Rose, 4);
		}

		PaintWindowButton(pTarget, {WIDTH - 140, 12, WIDTH - 104, 44}, 3, Theme);
		PaintWindowButton(pTarget, {WIDTH - 96, 12, WIDTH - 60, 44}, 1, Theme);
		PaintWindowButton(pTarget, {WIDTH - 52, 12, WIDTH - 16, 44}, 2, Theme);
	}

	void Paint()
	{
		PAINTSTRUCT PaintInfo{};
		BeginPaint(g_State.m_Window, &PaintInfo);
		if(EnsureTarget())
		{
			ID2D1RenderTarget *pTarget = g_State.m_pTarget.Get();
			pTarget->BeginDraw();
			const STheme Current{g_State.m_Dark};
			pTarget->Clear(Color(Current.Background()));

			if(g_State.m_ThemeAnimating)
			{
				// 扩散切换：旧主题铺满整窗，新主题用一个从图标中心长出来的圆裁出来。
				PaintScene(pTarget, g_State.m_ThemeFromDark);
				const float Progress = ThemeAnimProgress();
				const float CenterX = WIDTH - 122.0f;
				const float CenterY = 28.0f;
				// 半径覆盖到最远的左下角即可，多一点余量避免边缘露出旧色。
				const float Radius = Progress * std::hypot(std::max(CenterX, WIDTH - CenterX), HEIGHT);
				ComPtr<ID2D1EllipseGeometry> pReveal;
				if(SUCCEEDED(g_State.m_pFactory->CreateEllipseGeometry(D2D1::Ellipse({CenterX, CenterY}, Radius, Radius), &pReveal)))
				{
					ComPtr<ID2D1Layer> pLayer;
					// PushLayer/PopLayer 返回 void，不能套 SUCCEEDED。
					if(SUCCEEDED(pTarget->CreateLayer(nullptr, &pLayer)))
					{
						pTarget->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), pReveal.Get()), pLayer.Get());
						PaintScene(pTarget, g_State.m_Dark);
						pTarget->PopLayer();
					}
				}
			}
			else
			{
				PaintScene(pTarget, g_State.m_Dark);
			}

			if(pTarget->EndDraw() == D2DERR_RECREATE_TARGET)
			{
				g_State.m_pArtwork.Reset();
				g_State.m_pHero.Reset();
				g_State.m_pTarget.Reset();
			}
		}
		EndPaint(g_State.m_Window, &PaintInfo);
	}

	int HitTestButton(int X, int Y)
	{
		const float DipX = static_cast<float>(X) * 96.0f / static_cast<float>(g_State.m_Dpi);
		const float DipY = static_cast<float>(Y) * 96.0f / static_cast<float>(g_State.m_Dpi);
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
			InvalidateRect(hWnd, nullptr, FALSE);
			return 0;
		case WM_PAINT:
			Paint();
			return 0;
		case WM_ERASEBKGND:
			return 1;
		case WM_MOUSEMOVE:
		{
			const int Button = HitTestButton(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
			if(Button != g_State.m_HoverButton)
			{
				g_State.m_HoverButton = Button;
				InvalidateRect(hWnd, nullptr, FALSE);
			}
			TRACKMOUSEEVENT Track{sizeof(Track), TME_LEAVE, hWnd, 0};
			TrackMouseEvent(&Track);
			return 0;
		}
		case WM_MOUSELEAVE:
			if(g_State.m_HoverButton != 0)
			{
				g_State.m_HoverButton = 0;
				InvalidateRect(hWnd, nullptr, FALSE);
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
			{
				// 只切换本窗口的观感，不改系统设置。
				g_State.m_ThemeOverride = g_State.m_Dark ? 1 : 2;
				// 记住切换前的主题，扩散动画要从旧配色铺向新配色。
				g_State.m_ThemeFromDark = g_State.m_Dark;
				g_State.m_ThemeAnimating = true;
				g_State.m_ThemeAnimStart = GetTickCount64();
				SetTimer(hWnd, 2, 16, nullptr);
				HKEY Key = nullptr;
				if(RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\QmClient\\UpdateUi", 0, nullptr, 0, KEY_WRITE, nullptr, &Key, nullptr) == ERROR_SUCCESS)
				{
					const DWORD Value = static_cast<DWORD>(g_State.m_ThemeOverride);
					RegSetValueExW(Key, L"Theme", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&Value), sizeof(Value));
					RegCloseKey(Key);
				}
				ReadTheme();
			}
			return 0;
		}
		case WM_SETTINGCHANGE:
			ReadTheme();
			return 0;
		case WM_DPICHANGED:
		{
			g_State.m_Dpi = HIWORD(wParam);
			const auto *pRect = reinterpret_cast<RECT *>(lParam);
			if(g_State.m_pTarget)
				g_State.m_pTarget->SetDpi(static_cast<float>(g_State.m_Dpi), static_cast<float>(g_State.m_Dpi));
			SetWindowPos(hWnd, nullptr, pRect->left, pRect->top, pRect->right - pRect->left, pRect->bottom - pRect->top, SWP_NOZORDER | SWP_NOACTIVATE);
			Layout();
			return 0;
		}
		case WM_SIZE:
			if(g_State.m_pTarget && wParam != SIZE_MINIMIZED)
				g_State.m_pTarget->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
			return 0;
		case WM_TIMER:
			if(wParam == 1 && g_State.m_Indeterminate && !g_State.m_HasProgress.load())
				InvalidateRect(hWnd, nullptr, FALSE);
			else if(wParam == 2)
			{
				if(ThemeAnimProgress() >= 1.0f)
				{
					g_State.m_ThemeAnimating = false;
					KillTimer(hWnd, 2);
				}
				InvalidateRect(hWnd, nullptr, FALSE);
			}
			return 0;
		case WM_CLOSE:
			// 写入阶段关窗会留下半个安装目录，此时忽略；其余阶段（等客户端退出、
			// 演示、失败后停留）允许正常关闭，否则用户只能去任务管理器结束进程。
			if(g_State.m_Writing)
				return 0;
			DestroyWindow(hWnd);
			return 0;
		case WM_QUERYENDSESSION:
			return FALSE;
		case WM_DESTROY:
			KillTimer(hWnd, 1);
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
		if(FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_State.m_pFactory.GetAddressOf())))
			return false;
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
	HWND Create(void *pInstance, const wchar_t *pStatus, const wchar_t *pVersion, bool English)
	{
		const auto Instance = static_cast<HINSTANCE>(pInstance);
		g_State.m_English = English;
		// 左侧品牌区始终显示版本：调用方没给（还没读到已安装版本）时用本程序的版本资源，
		// 至少不会是一片空白。
		g_State.m_Version = pVersion != nullptr && *pVersion != L'\0' ? pVersion : ExecutableVersion();
		g_State.m_Indeterminate = true;
		g_State.m_StartTick = GetTickCount64();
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
		const std::wstring Title = Tr(L"QmClient 更新", L"QmClient Update");
		const HWND Window = CreateWindowExW(WS_EX_APPWINDOW, Class.lpszClassName, Title.c_str(), Style, X, Y, WindowWidth, WindowHeight, nullptr, nullptr, Instance, nullptr);
		if(!Window)
			return nullptr;
		g_State.m_Window = Window;
		ReadTheme();

		Layout();
		if(pStatus != nullptr)
			SetStatus(pStatus, true);
		ApplyPendingStatus();
		SetTimer(Window, 1, 16, nullptr);
		ShowWindow(Window, SW_SHOWNORMAL);
		UpdateWindow(Window);
		return Window;
	}

	void SetVersion(const wchar_t *pVersion)
	{
		g_State.m_Version = pVersion != nullptr ? pVersion : L"";
		if(g_State.m_Window != nullptr)
			InvalidateRect(g_State.m_Window, nullptr, FALSE);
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

	void RunDemo(void *pInstance, const wchar_t *pVersion, bool English)
	{
		const HWND Window = Create(pInstance, nullptr, pVersion, English);
		if(Window == nullptr)
			return;
		const wchar_t *apPhases[] = {
			Tr(L"正在等待客户端退出…", L"Waiting for the client to exit…"),
			Tr(L"正在验证更新包的签名…", L"Verifying the update signature…"),
			Tr(L"正在应用更新…", L"Applying the update…"),
			Tr(L"更新完成，正在重新启动客户端…", L"Update complete. Restarting the client…"),
		};
		bool Running = true;
		size_t Index = 0;
		while(Running)
		{
			SetStatus(apPhases[Index], true);
			const ULONGLONG Start = GetTickCount64();
			while(GetTickCount64() - Start < 1600 && Running)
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
				if(Running)
					Sleep(10);
			}
			Index = (Index + 1) % std::size(apPhases);
		}
	}
}
