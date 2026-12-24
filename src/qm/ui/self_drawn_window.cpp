#if !defined(_WIN32)
#error QmSelfDrawn window backend is Windows-only
#endif

// 工程全局带 /DNOGDI，wingdi.h 的声明整体被 #ifndef NOGDI 包住；自绘需要 GDI 常量。
#ifdef NOGDI
#undef NOGDI
#endif
#include "self_drawn_window.h"

// dcomp.h 依赖 d2d1_1.h 里的 D2D 类型，且自身不受 WIN32_LEAN_AND_MEAN 保护，
// 必须先于 dcomp.h 引入；顺序写错会得到一堆「IDCompositionDevice 未声明」。
// 这些头文件要求编译目标 >= Win8，但运行时不要求：d3d11.dll / dcomp.dll / dxgi.dll
// 一律动态解析，Win7 上加载失败就退回 D2D1 HwndRenderTarget。
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <iterator>

using Microsoft::WRL::ComPtr;

namespace
{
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
}

namespace QmSelfDrawn
{
	CWindowBackend::CWindowBackend() = default;

	CWindowBackend::~CWindowBackend()
	{
		Shutdown();
	}

	bool CWindowBackend::Init(HWND Window, UINT Dpi, bool ComposeAboveChildren)
	{
		Discard();
		m_pFactory.Reset();
		m_pFactory1.Reset();
		m_Window = Window;
		m_Dpi = Dpi;
		m_BackendFailed = false;
		m_ComposeAboveChildren = ComposeAboveChildren;

		D2D1_FACTORY_OPTIONS Options{};
		// 硬件后端需要 D2D1.1 工厂；未安装 Win7 平台更新时只创建基础工厂，
		// 仍可运行 HwndRenderTarget 软件后端，不能因为 D2D1.1 缺失而整窗失败。
		if(FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &Options, reinterpret_cast<void **>(m_pFactory1.GetAddressOf()))))
		{
			if(FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &Options, reinterpret_cast<void **>(m_pFactory.GetAddressOf()))))
				return false;
		}
		else
		{
			m_pFactory1.As(&m_pFactory);
		}
		++m_Generation;
		return m_pFactory != nullptr;
	}

	void CWindowBackend::Shutdown()
	{
		Discard();
		m_pFactory.Reset();
		m_pFactory1.Reset();
		m_Window = nullptr;
	}

	void CWindowBackend::SetDpi(UINT Dpi)
	{
		m_Dpi = Dpi;
		if(m_pContext)
			m_pContext->SetDpi(static_cast<float>(m_Dpi), static_cast<float>(m_Dpi));
		if(m_pSoftTarget)
			m_pSoftTarget->SetDpi(static_cast<float>(m_Dpi), static_cast<float>(m_Dpi));
		++m_Generation;
	}

	void CWindowBackend::ResetHardwareResources()
	{
		if(m_pContext)
			m_pContext->SetTarget(nullptr);
		m_pBackBuffer.Reset();
		m_pContext.Reset();
		m_pCompVisual.Reset();
		m_pCompTarget.Reset();
		m_pCompDevice.Reset();
		m_pSwapChain.Reset();
		m_FrameLatency = nullptr;
		m_pDevice.Reset();
	}

	void CWindowBackend::Discard()
	{
		ResetHardwareResources();
		m_pSoftTarget.Reset();
		m_Backend = EBackend::NONE;
		++m_Generation;
	}

	bool CWindowBackend::CreateBackBufferBitmap()
	{
		if(!m_pSwapChain || !m_pContext)
			return false;
		ComPtr<IDXGISurface> pSurface;
		if(FAILED(m_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pSurface))))
			return false;
		const D2D1_BITMAP_PROPERTIES1 Props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), static_cast<float>(m_Dpi), static_cast<float>(m_Dpi));
		m_pBackBuffer.Reset();
		if(FAILED(m_pContext->CreateBitmapFromDxgiSurface(pSurface.Get(), &Props, &m_pBackBuffer)))
			return false;
		m_pContext->SetTarget(m_pBackBuffer.Get());
		return true;
	}

	bool CWindowBackend::CreateSwapChainBackend()
	{
		if(!g_HardwareApi.Load() || !m_pFactory1 || m_Window == nullptr)
			return false;
		RECT Rect{};
		GetClientRect(m_Window, &Rect);
		const UINT Width = static_cast<UINT>(std::max<LONG>(Rect.right - Rect.left, 1));
		const UINT Height = static_cast<UINT>(std::max<LONG>(Rect.bottom - Rect.top, 1));

		const D3D_FEATURE_LEVEL aLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
		const UINT Flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
		D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_10_0;
		HRESULT Result = g_HardwareApi.m_pD3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, Flags, aLevels, static_cast<UINT>(std::size(aLevels)), D3D11_SDK_VERSION, &m_pDevice, &Level, nullptr);
		if(FAILED(Result))
		{
			// 没独显/远程桌面等场景退回 WARP，保证界面还在。
			Result = g_HardwareApi.m_pD3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, Flags, aLevels, static_cast<UINT>(std::size(aLevels)), D3D11_SDK_VERSION, &m_pDevice, &Level, nullptr);
			if(FAILED(Result))
				return false;
		}

		ComPtr<IDXGIDevice> pDxgiDevice;
		if(FAILED(m_pDevice.As(&pDxgiDevice)))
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
		if(FAILED(pFactory->CreateSwapChainForComposition(m_pDevice.Get(), &Desc, nullptr, &m_pSwapChain)))
		{
			// Win8 等老系统不认这个标志，退回普通交换链（Present(1,0) 跟垂直同步）。
			Desc.Flags = 0;
			if(FAILED(pFactory->CreateSwapChainForComposition(m_pDevice.Get(), &Desc, nullptr, &m_pSwapChain)))
				return false;
		}
		else
		{
			ComPtr<IDXGISwapChain2> pSwapChain2;
			if(SUCCEEDED(m_pSwapChain.As(&pSwapChain2)) && SUCCEEDED(pSwapChain2->SetMaximumFrameLatency(1)))
				m_FrameLatency = pSwapChain2->GetFrameLatencyWaitableObject();
		}

		if(FAILED(g_HardwareApi.m_pDCompositionCreateDevice(pDxgiDevice.Get(), IID_PPV_ARGS(&m_pCompDevice))))
			return false;
		if(FAILED(m_pCompDevice->CreateTargetForHwnd(m_Window, m_ComposeAboveChildren ? TRUE : FALSE, &m_pCompTarget)))
			return false;
		if(FAILED(m_pCompDevice->CreateVisual(&m_pCompVisual)))
			return false;
		if(FAILED(m_pCompVisual->SetContent(m_pSwapChain.Get())))
			return false;
		if(FAILED(m_pCompTarget->SetRoot(m_pCompVisual.Get())))
			return false;
		if(FAILED(m_pCompDevice->Commit()))
			return false;

		ComPtr<ID2D1Device> pD2dDevice;
		if(FAILED(m_pFactory1->CreateDevice(pDxgiDevice.Get(), &pD2dDevice)))
			return false;
		if(FAILED(pD2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_pContext)))
			return false;
		m_pContext->SetDpi(static_cast<float>(m_Dpi), static_cast<float>(m_Dpi));

		return CreateBackBufferBitmap();
	}

	bool CWindowBackend::CreateSoftwareBackend()
	{
		RECT Rect{};
		GetClientRect(m_Window, &Rect);
		if(FAILED(m_pFactory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
			   D2D1::HwndRenderTargetProperties(m_Window, D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(Rect.right, 1)), static_cast<UINT32>(std::max<LONG>(Rect.bottom, 1)))),
			   &m_pSoftTarget)))
			return false;
		m_pSoftTarget->SetDpi(static_cast<float>(m_Dpi), static_cast<float>(m_Dpi));
		return true;
	}

	bool CWindowBackend::EnsureTarget()
	{
		if(m_Backend == EBackend::HARDWARE && m_pContext)
			return true;
		if(m_Backend == EBackend::SOFTWARE && m_pSoftTarget)
			return true;
		if(!m_pFactory || m_Window == nullptr)
			return false;
		// 先试硬件路径（Win8+），失败再退软件路径（Win7）。两套都失败才放弃。
		if(!m_ForceSoftware && CreateSwapChainBackend())
		{
			m_Backend = EBackend::HARDWARE;
			m_BackendFailed = false;
			++m_Generation;
			return true;
		}
		ResetHardwareResources();
		if(CreateSoftwareBackend())
		{
			m_Backend = EBackend::SOFTWARE;
			m_BackendFailed = false;
			++m_Generation;
			return true;
		}
		m_BackendFailed = true;
		return false;
	}

	void CWindowBackend::Resize()
	{
		if(m_Window == nullptr)
			return;
		if(m_Backend == EBackend::SOFTWARE)
		{
			if(m_pSoftTarget)
			{
				RECT Rect{};
				GetClientRect(m_Window, &Rect);
				m_pSoftTarget->Resize(D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(Rect.right, 1)), static_cast<UINT32>(std::max<LONG>(Rect.bottom, 1))));
				++m_Generation;
			}
			return;
		}
		if(!m_pSwapChain || !m_pContext)
			return;
		RECT Rect{};
		GetClientRect(m_Window, &Rect);
		const UINT Width = static_cast<UINT>(std::max<LONG>(Rect.right - Rect.left, 1));
		const UINT Height = static_cast<UINT>(std::max<LONG>(Rect.bottom - Rect.top, 1));
		m_pContext->SetTarget(nullptr);
		m_pBackBuffer.Reset();
		const UINT ResizeFlags = m_FrameLatency != nullptr ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
		if(FAILED(m_pSwapChain->ResizeBuffers(2, Width, Height, DXGI_FORMAT_B8G8R8A8_UNORM, ResizeFlags)))
		{
			Discard();
			return;
		}
		if(!CreateBackBufferBitmap())
		{
			Discard();
			return;
		}
		++m_Generation;
	}

	bool CWindowBackend::Render(TPaint Paint, void *pUser)
	{
		if(Paint == nullptr || !EnsureTarget())
			return false;
		if(m_Backend == EBackend::HARDWARE)
		{
			ID2D1DeviceContext *pTarget = m_pContext.Get();
			// 先等一个空槽：窗口被遮挡、息屏或远程会话降频时，DWM 不再消费帧，
			// 没有这一步 Present 会一直阻塞，整个消息循环跟着冻住。
			// 超时只跳过本拍，界面依然能响应关闭/拖动。
			if(m_FrameLatency != nullptr && WaitForSingleObject(m_FrameLatency, 30) != WAIT_OBJECT_0)
				return false;
			pTarget->SetTarget(m_pBackBuffer.Get());
			pTarget->BeginDraw();
			Paint(pUser, pTarget, true);
			if(FAILED(pTarget->EndDraw()))
			{
				Discard();
				return false;
			}
			// Present(1,0) 会阻塞到垂直同步，调用方不能同时再提交另一帧。
			if(FAILED(m_pSwapChain->Present(1, 0)))
			{
				Discard();
				return false;
			}
			return true;
		}

		ID2D1HwndRenderTarget *pTarget = m_pSoftTarget.Get();
		pTarget->BeginDraw();
		Paint(pUser, pTarget, false);
		if(pTarget->EndDraw() == D2DERR_RECREATE_TARGET)
		{
			Discard();
			return false;
		}
		// 软件路径没有交换链，用 DwmFlush 等下一次桌面合成，避免帧泵空转。
		DwmFlush();
		return true;
	}
}
