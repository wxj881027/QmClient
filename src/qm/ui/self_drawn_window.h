#ifndef QM_UI_SELF_DRAWN_WINDOW_H
#define QM_UI_SELF_DRAWN_WINDOW_H

#if !defined(_WIN32)
#error QmSelfDrawn window backend is Windows-only
#endif

// 安装器、更新器和卸载器共用的自绘窗口呈现后端。
// 主路径 D3D11 + DXGI + DirectComposition + D2D1.1，Present(1,0) 自带垂直同步节拍；
// Win7 或 D3D/DComp 不可用时退回 D2D1 HwndRenderTarget + DwmFlush。
// 这里只负责呈现与设备生命周期，页面布局、主题和内容由调用方绘制。
#ifdef NOGDI
#undef NOGDI
#endif
#include <windows.h>

#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace QmSelfDrawn
{
	class CWindowBackend
	{
	public:
		// Hardware 为 true 时传入 D2D1DeviceContext，否则为 D2D1HwndRenderTarget。
		using TPaint = void (*)(void *pUser, ID2D1RenderTarget *pTarget, bool Hardware);

		CWindowBackend();
		~CWindowBackend();
		CWindowBackend(const CWindowBackend &) = delete;
		CWindowBackend &operator=(const CWindowBackend &) = delete;

		// ComposeAboveChildren=false 时 DirectComposition 内容位于原生子控件之下，
		// 供安装器这类同时使用 EDIT/BUTTON 子窗口的界面使用。
		bool Init(HWND Window, UINT Dpi, bool ComposeAboveChildren = true);
		void Shutdown();
		void SetDpi(UINT Dpi);
		UINT Dpi() const { return m_Dpi; }
		// 强制 D2D1 HwndRenderTarget 软件路径，供 Win7 降级分支验收。
		void ForceSoftware(bool Force) { m_ForceSoftware = Force; }
		void Resize();
		void Discard();
		bool EnsureTarget();
		// 画一帧并呈现：硬件路径等待帧延迟空槽后 Present(1,0)，软件路径 DwmFlush。
		// 返回 false 表示本拍跳过（窗口被遮挡/设备重建）或设备失败。
		bool Render(TPaint Paint, void *pUser);
		bool Hardware() const { return m_Backend == EBackend::HARDWARE && m_pContext != nullptr; }
		bool Failed() const { return m_BackendFailed; }
		// 目标/设备/DPI/尺寸变化时递增，调用方据此丢弃绑定到旧目标的缓存资源。
		unsigned long long Generation() const { return m_Generation; }
		ID2D1Factory *Factory() const { return m_pFactory.Get(); }
		ID2D1Factory1 *Factory1() const { return m_pFactory1.Get(); }
		ID2D1DeviceContext *DeviceContext() const { return m_pContext.Get(); }
		// 当前目标（硬件为 DeviceContext，软件为 HwndRenderTarget）；确保目标存在后调用。
		ID2D1RenderTarget *Target() const
		{
			if(m_Backend == EBackend::HARDWARE)
				return m_pContext.Get();
			return m_pSoftTarget.Get();
		}

	private:
		enum class EBackend
		{
			NONE,
			HARDWARE,
			SOFTWARE,
		};

		HWND m_Window = nullptr;
		UINT m_Dpi = 96;
		EBackend m_Backend = EBackend::NONE;
		bool m_ForceSoftware = false;
		bool m_BackendFailed = false;
		bool m_ComposeAboveChildren = true;
		unsigned long long m_Generation = 0;

		Microsoft::WRL::ComPtr<ID2D1Factory> m_pFactory;
		Microsoft::WRL::ComPtr<ID2D1Factory1> m_pFactory1;
		Microsoft::WRL::ComPtr<ID3D11Device> m_pDevice;
		Microsoft::WRL::ComPtr<IDXGISwapChain1> m_pSwapChain;
		// 归交换链所有，不能 CloseHandle；窗口被遮挡时用它避免 Present 卡死消息循环。
		HANDLE m_FrameLatency = nullptr;
		Microsoft::WRL::ComPtr<IDCompositionDevice> m_pCompDevice;
		Microsoft::WRL::ComPtr<IDCompositionTarget> m_pCompTarget;
		Microsoft::WRL::ComPtr<IDCompositionVisual> m_pCompVisual;
		Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_pContext;
		Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_pBackBuffer;
		Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_pSoftTarget;

		void ResetHardwareResources();
		bool CreateSwapChainBackend();
		bool CreateBackBufferBitmap();
		bool CreateSoftwareBackend();
	};
}

#endif // QM_UI_SELF_DRAWN_WINDOW_H
