// 真实 UI 与引擎文字渲染的隔离集成 fixture；仅替换设备边界。
#ifndef TEST_SUPPORT_QM_REAL_UI_FIXTURE_H
#define TEST_SUPPORT_QM_REAL_UI_FIXTURE_H

#include <base/system.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/engine.h>
#include <engine/input.h>
#include <engine/kernel.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimationBackend.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/qm_test_engine.h>
#include <test/support/qm_ui_test_client.h>
#include <test/test.h>

#include <memory>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace qm_ui_test
{
	// 只替换 GPU 提交；文字、控件绘制与公共下拉入口仍执行生产实现。
	class CRealUiTestGraphics : public CIconBenchmarkGraphics
	{
		std::unordered_map<int, int> m_QuadCounts;
		CUIRect m_MapRect{0, 0, 1920, 1080};

	public:
		std::vector<IGraphics::SRoundedRectSdfParams> m_vRoundedSubmissions;
		struct SClipRect
		{
			int m_X;
			int m_Y;
			int m_W;
			int m_H;
		};
		// 与 m_vRoundedSubmissions 一一对应：每条圆角提交当时生效的裁剪矩形。
		std::vector<SClipRect> m_vRoundedClips;
		std::vector<SClipRect> m_vClipStack;
		std::vector<CUIRect> m_vRectSubmissions;
		// 纹理圆角是设备能力；fixture 默认按 CPU 预烘焙回退，保持既有断言不变。
		bool m_HasSdfTexture = false;
		struct STextSubmission
		{
			CUIRect m_Screen;
			ColorRGBA m_TextColor;
			ColorRGBA m_OutlineColor;
			SClipRect m_Clip;
		};
		std::vector<STextSubmission> m_vTextSubmissions;
		// 只在设备调用前注入一次失败，文字创建/删除仍由真实引擎执行。
		bool m_FailBufferObjectCreate = false;
		bool m_FailBufferContainerCreate = false;
		bool m_FailBufferContainerDelete = false;
		enum class EDeleteFailure
		{
			NONE,
			ALLOCATION,
			LENGTH,
			OTHER,
		};
		EDeleteFailure m_BufferObjectDeleteFailure = EDeleteFailure::NONE;
		bool m_FailQuadContainerDelete = false;
		bool m_FailTextDraw = false;
		bool m_TextBuffering = true;
		bool m_RecordLegacyText = false;
		int m_FailLegacyDrawAfter = -1;
		struct SLegacyDraw
		{
			CQuadItem m_Item;
			ColorRGBA m_Color;
			int m_Texture;
		};
		std::vector<SLegacyDraw> m_vLegacyDraws;
		std::vector<std::pair<size_t, ColorRGBA>> m_vLegacyRecolors;
		struct SQuadVertexColor
		{
			size_t m_QuadOffset;
			unsigned char m_r;
			unsigned char m_g;
			unsigned char m_b;
			unsigned char m_a;
		};
		std::vector<SQuadVertexColor> m_vQuadVertexColors;
		ColorRGBA m_LegacyColor{1, 1, 1, 1};
		int m_LegacyTexture = -1;
		int m_LegacyKeepCalls = 0, m_LegacyReplayCalls = 0;
		bool IsTextBufferingEnabled() override { return m_TextBuffering; }
		void TextureSet(CTextureHandle Texture) override
		{
			if(m_RecordLegacyText)
				m_LegacyTexture = Texture.Id();
		}
		void SetColor(float R, float G, float B, float A) override
		{
			if(m_RecordLegacyText)
				m_LegacyColor = ColorRGBA(R, G, B, A);
		}
		void SetColor(ColorRGBA Color) override { SetColor(Color.r, Color.g, Color.b, Color.a); }
		void QuadsEndKeepVertices() override
		{
			if(m_RecordLegacyText)
				++m_LegacyKeepCalls;
		}
		void QuadsDrawCurrentVertices(bool = true) override
		{
			if(m_RecordLegacyText)
				++m_LegacyReplayCalls;
		}
		void ChangeColorOfQuadVertices(size_t Offset, unsigned char R, unsigned char G, unsigned char B, unsigned char A) override
		{
			m_vQuadVertexColors.push_back({Offset, R, G, B, A});
			if(m_RecordLegacyText)
				m_vLegacyRecolors.emplace_back(Offset, ColorRGBA(R / 255.0f, G / 255.0f, B / 255.0f, A / 255.0f));
		}
		int m_DirectBufferObjectDeleteCalls = 0;
		size_t QuadContainerCount() const { return m_QuadCounts.size(); }
		void ResetDeviceBuffers()
		{
			m_QuadCounts.clear();
			m_Buffers.clear();
			m_Containers.clear();
		}
		void RenderText(int Container, int Quads, int TextureSize, CTextureHandle Texture, CTextureHandle Outline, const ColorRGBA &Color, const ColorRGBA &OutlineColor) override
		{
			if(std::exchange(m_FailTextDraw, false))
				throw std::bad_alloc();
			CIconBenchmarkGraphics::RenderText(Container, Quads, TextureSize, Texture, Outline, Color, OutlineColor);
			m_vTextSubmissions.push_back({m_MapRect, Color, OutlineColor,
				m_vClipStack.empty() ? SClipRect{0, 0, m_ScreenWidth, m_ScreenHeight} : m_vClipStack.back()});
		}
		int CreateBufferObject(size_t Size, void *pData, int Flags, bool Moved = false) override
		{
			if(std::exchange(m_FailBufferObjectCreate, false))
				throw std::bad_alloc();
			return CIconBenchmarkGraphics::CreateBufferObject(Size, pData, Flags, Moved);
		}
		int CreateBufferContainer(SBufferContainerInfo *pInfo) override
		{
			if(std::exchange(m_FailBufferContainerCreate, false))
				throw std::bad_alloc();
			return CIconBenchmarkGraphics::CreateBufferContainer(pInfo);
		}
		void DeleteBufferContainer(int &ContainerIndex, bool DestroyAllBO = true) override
		{
			if(std::exchange(m_FailBufferContainerDelete, false))
				throw std::bad_alloc();
			CIconBenchmarkGraphics::DeleteBufferContainer(ContainerIndex, DestroyAllBO);
		}
		void DeleteBufferObject(int Index) override
		{
			++m_DirectBufferObjectDeleteCalls;
			const EDeleteFailure Failure = std::exchange(m_BufferObjectDeleteFailure, EDeleteFailure::NONE);
			if(Failure == EDeleteFailure::ALLOCATION)
				throw std::bad_alloc();
			if(Failure == EDeleteFailure::LENGTH)
				throw std::length_error("controlled device deletion limit");
			if(Failure == EDeleteFailure::OTHER)
				throw std::logic_error("unrelated device deletion failure");
			CIconBenchmarkGraphics::DeleteBufferObject(Index);
		}
		// 测试只改变 framebuffer 设备尺寸，真实字号量化与布局仍由文字引擎执行。
		void SetFramebufferSize(int Width, int Height)
		{
			m_ScreenWidth = m_DrawableWidth = Width;
			m_ScreenHeight = m_DrawableHeight = Height;
		}
		// 共享设备在每个用例开始时跟随该用例的新设备初值。测量过程中清计数不改投影。
		void ResetScreen(const CRealUiTestGraphics &Defaults)
		{
			SetFramebufferSize(Defaults.m_ScreenWidth, Defaults.m_ScreenHeight);
			m_RenderScreenSize = Defaults.m_RenderScreenSize;
			m_MapRect = Defaults.m_MapRect;
		}
		// 设备边界记录真实投影状态，让缩放测试确实进入指定像素比例。
		void MapScreen(float X0, float Y0, float X1, float Y1) override
		{
			m_MapRect = {X0, Y0, X1 - X0, Y1 - Y0};
		}
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_MapRect.x;
			*pY0 = m_MapRect.y;
			*pX1 = m_MapRect.x + m_MapRect.w;
			*pY1 = m_MapRect.y + m_MapRect.h;
		}
		// 普通分隔线也属于 GPU 提交边界，不替换控件布局或输入。
		void DrawRect(float X, float Y, float W, float H, ColorRGBA, int, float) override
		{
			++m_Draws;
			m_vRectSubmissions.push_back({X, Y, W, H});
		}
		// 取色器渐变只记录 GPU 提交，颜色解析与输入回写仍执行生产实现。
		void DrawRect4(float X, float Y, float W, float H, ColorRGBA, ColorRGBA, ColorRGBA, ColorRGBA, int, float) override
		{
			++m_Draws;
			m_vRectSubmissions.push_back({X, Y, W, H});
		}
		// 禁用图标、圆角几何回退与渐隐分隔线都走自由四边形；SetColorVertex 只是
		// 提交顶点色，同属 GPU 边界，记录次数即可，不影响布局或输入断言。
		void SetColorVertex(const CColorVertex *, size_t) override
		{
			++m_Draws;
		}
		void QuadsDrawFreeform(const CFreeformItem *, int Num) override
		{
			++m_Draws;
			m_Quads += Num;
		}
		bool HasRoundedRectSdf() override { return true; }
		bool HasRoundedRectSdfTexture() override { return m_HasSdfTexture; }
		void DestroyRenderTarget(CRenderTargetHandle *pTarget) override
		{
			// 设备接口允许销毁空句柄；这个 fixture 不创建离屏目标。
			if(pTarget != nullptr && pTarget->IsValid())
				throw std::logic_error("unexpected live render target in UI fixture");
		}
		void RenderRoundedRectSdf(const SRoundedRectSdfParams &Params) override
		{
			m_vRoundedSubmissions.push_back(Params);
			// 记录每条圆角提交生效的裁剪区，测试才能证明「按半裁剪」真的发生了，
			// 而不是只比较颜色和矩形。没有裁剪时记整屏，语义等同不裁剪。
			m_vRoundedClips.push_back(m_vClipStack.empty() ? SClipRect{0, 0, m_ScreenWidth, m_ScreenHeight} : m_vClipStack.back());
		}
		// 裁剪、光标与选区只提交 GPU 绘制，不替代真实文字布局和输入行为。
		bool m_Clipped = false;
		bool m_FailClipDisable = false;
		CUIRect m_ClipRect{};
		int m_ClipChanges = 0;
		void ClipEnable(int X, int Y, int W, int H) override
		{
			m_vClipStack.push_back({X, Y, W, H});
			m_Clipped = true;
			m_ClipRect = {static_cast<float>(X), static_cast<float>(Y), static_cast<float>(W), static_cast<float>(H)};
			++m_ClipChanges;
		}
		void ClipDisable() override
		{
			if(std::exchange(m_FailClipDisable, false))
				throw std::bad_alloc();
			if(!m_vClipStack.empty())
				m_vClipStack.pop_back();
			m_Clipped = false;
			++m_ClipChanges;
		}
		void WrapClamp() override {}
		void WrapNormal() override {}
		int TextureLoadFlags() override { return 0; }
		void QuadsDrawTL(const CQuadItem *pItems, int Num) override
		{
			if(m_RecordLegacyText)
				for(int i = 0; i < Num; ++i)
				{
					if(m_FailLegacyDrawAfter >= 0 && m_vLegacyDraws.size() == static_cast<size_t>(m_FailLegacyDrawAfter))
					{
						m_FailLegacyDrawAfter = -1;
						throw std::bad_alloc();
					}
					m_vLegacyDraws.push_back({pItems[i], m_LegacyColor, m_LegacyTexture});
				}
			++m_Draws;
			m_Quads += Num;
		}

		// 只记录 GPU 容器句柄、提交数量与追加偏移；选区和光标布局仍由文字引擎生成。
		int CreateQuadContainer(bool = true) override
		{
			const int Id = m_NextId++;
			m_QuadCounts.emplace(Id, 0);
			return Id;
		}
		int QuadContainerAddQuads(int ContainerIndex, const CQuadItem *, int Num) override
		{
			int &Count = m_QuadCounts.at(ContainerIndex);
			const int Offset = Count;
			Count += Num;
			return Offset;
		}
		void QuadContainerReset(int ContainerIndex) override
		{
			// 文字引擎在尚未创建选区容器时也会重置 -1；这是设备接口允许的空句柄。
			if(ContainerIndex != -1)
				m_QuadCounts.at(ContainerIndex) = 0;
		}
		void QuadContainerUpload(int ContainerIndex) override
		{
			(void)m_QuadCounts.at(ContainerIndex);
			++m_Uploads;
		}
		void DeleteQuadContainer(int &ContainerIndex) override
		{
			if(ContainerIndex == -1)
				return;
			if(std::exchange(m_FailQuadContainerDelete, false))
				throw std::bad_alloc();
			m_QuadCounts.erase(ContainerIndex);
			ContainerIndex = -1;
		}
		void RenderQuadContainerEx(int ContainerIndex, int QuadOffset, int QuadDrawNum, float, float, float = 1.0f, float = 1.0f) override
		{
			const int Count = m_QuadCounts.at(ContainerIndex);
			++m_Draws;
			m_Quads += QuadDrawNum == -1 ? Count - QuadOffset : QuadDrawNum;
		}
	};

	// 不创建完整客户端；输入设备可由具体测试提供外部边界 fake。
	class CRealUiTestKernel final : public IKernel
	{
		IGraphics *m_pGraphics;
		ITextRender *m_pText;
		IInput *m_pInput;
		IClient *m_pClient;

		void RegisterInterfaceImpl(const char *, IInterface *, bool) override
		{
			throw std::logic_error("unexpected UI interface registration");
		}
		void ReregisterInterfaceImpl(const char *, IInterface *) override
		{
			throw std::logic_error("unexpected UI interface replacement");
		}
		IInterface *RequestInterfaceImpl(const char *pName) override
		{
			if(str_comp(pName, IGraphics::InterfaceName()) == 0)
				return m_pGraphics;
			if(str_comp(pName, ITextRender::InterfaceName()) == 0)
				return m_pText;
			if(str_comp(pName, IInput::InterfaceName()) == 0)
				return m_pInput;
			if(str_comp(pName, IClient::InterfaceName()) == 0)
				return m_pClient;
			throw std::logic_error("unexpected UI interface request");
		}

	public:
		CRealUiTestKernel(IGraphics *pGraphics, ITextRender *pText, IInput *pInput, IClient *pClient = nullptr) :
			m_pGraphics(pGraphics), m_pText(pText), m_pInput(pInput), m_pClient(pClient) {}
		void Shutdown() override {}
	};

	class CScopedRealUiConfig
	{
		CConfig m_Previous = g_Config;

	public:
		~CScopedRealUiConfig() { g_Config = m_Previous; }
	};

	// 进程级共享的字体引擎：TextRender 的 Kernel() 接口在注册进 Kernel 的那一刻绑定、
	// 一次绑定不可替换（见 kernel.cpp 的 RegisterInterfaceImpl），所以共享对象必须
	// 连同它的 Console/Storage/Graphics 替身一起存活，测试间复用同一实例时只重置
	// 屏幕与提交状态，绝不重建或 Shutdown（Shutdown 会销毁 FreeType 与全部字形缓存，
	// 那正是原来的每测 200–300ms 来源）。成员销毁顺序：TextRender 先于 Graphics——
	// TextRender 析构可能经 Graphics 回收容器句柄，类中声明顺序即销毁逆序。
	class CSharedRealUiText
	{
	public:
		// CTestInfo 必须先于 Storage 声明：成员按声明逆序销毁，Info 最后走，
		// 避免它在字体加载后误删存储根目录（每测路径同理，到 TearDown 才销毁）。
		CTestInfo m_Info;
		std::unique_ptr<IKernel> m_pKernel;
		std::unique_ptr<IConsole> m_pConsole;
		std::unique_ptr<IStorage> m_pStorage;
		CQmRejectingTestEngine m_Engine;
		CRealUiTestGraphics m_Graphics;

	public:
		std::unique_ptr<IEngineTextRender> m_pText;
		int m_LoadFontsCalls = 0;

		// 测试图形提交记录的每测重置：用例间不共享计数与提交向量；字形纹理句柄经
		// m_NextId 递增分配，重置句柄表后旧句柄失效与逐测新建替身的语义一致。
		void ResetSubmissionState()
		{
			m_Graphics.m_vRoundedSubmissions.clear();
			m_Graphics.m_vRoundedClips.clear();
			m_Graphics.m_vClipStack.clear();
			m_Graphics.m_vRectSubmissions.clear();
			m_Graphics.m_vTextSubmissions.clear();
			m_Graphics.m_vLegacyDraws.clear();
			m_Graphics.m_vLegacyRecolors.clear();
			m_Graphics.m_vQuadVertexColors.clear();
			m_Graphics.ResetCounters();
			m_Graphics.ResetDeviceBuffers();
			m_Graphics.m_DirectBufferObjectDeleteCalls = 0;
			m_Graphics.m_HasSdfTexture = false;
			m_Graphics.m_TextBuffering = true;
			m_Graphics.m_RecordLegacyText = false;
			m_Graphics.m_FailLegacyDrawAfter = -1;
			m_Graphics.m_LegacyTexture = -1;
			m_Graphics.m_LegacyKeepCalls = 0;
			m_Graphics.m_LegacyReplayCalls = 0;
		}
	};

	// 首次调用才创建（顺带完成 Init + LoadFonts），此后进程内复用同一实例；
	// 创建失败时返回空指针，调用方 SetUp 以 ASSERT 方式暴露。
	inline const CSharedRealUiText *SharedRealUiTextForTest()
	{
		static CSharedRealUiText *pBundle = []() -> CSharedRealUiText * {
			auto Bundle = new CSharedRealUiText();
			Bundle->m_Info.m_DeleteTestStorageFilesOnSuccess = false;
			Bundle->m_pStorage = Bundle->m_Info.CreateTestStorage();
			if(Bundle->m_pStorage == nullptr)
			{
				delete Bundle;
				return nullptr;
			}
			Bundle->m_pKernel.reset(IKernel::Create());
			Bundle->m_pConsole = CreateConsole(CFGFLAG_CLIENT);
			Bundle->m_Graphics.m_pStorage = Bundle->m_pStorage.get();
			Bundle->m_pKernel->RegisterInterface<IConsole>(Bundle->m_pConsole.get(), false);
			Bundle->m_pKernel->RegisterInterface<IStorage>(Bundle->m_pStorage.get(), false);
			Bundle->m_pKernel->RegisterInterface<IGraphics>(&Bundle->m_Graphics, false);
			Bundle->m_pKernel->RegisterInterface<IEngine>(&Bundle->m_Engine, false);
			Bundle->m_pText.reset(CreateEngineTextRender());
			Bundle->m_pKernel->RegisterInterface<IEngineTextRender>(Bundle->m_pText.get(), false);
			if(!Bundle->m_pText->Init())
			{
				delete Bundle;
				return nullptr;
			}
			++Bundle->m_LoadFontsCalls;
			if(!Bundle->m_pText->LoadFonts())
			{
				delete Bundle;
				return nullptr;
			}
			return Bundle;
		}();
		return pBundle;
	}

	class CRealUiFixture : public ::testing::Test
	{
		CScopedRealUiConfig m_ConfigGuard;
		CTestInfo m_Info;
		// 默认路径复用进程级共享字体引擎（见 CSharedRealUiText）；覆写 Graphics 的
		// 用例保留旧的逐测创建路径，两条路径的 Init/LoadFonts 失败都通过返回空指针暴露。
		const CSharedRealUiText *m_pSharedText = nullptr;
		std::unique_ptr<IKernel> m_pEngineKernel;
		std::unique_ptr<IConsole> m_pConsole;
		std::unique_ptr<IStorage> m_pStorage;
		CRealUiTestGraphics m_Graphics;
		CQmRejectingTestEngine m_Engine;
		CTestUiClient m_DefaultClient;
		std::unique_ptr<IEngineTextRender> m_pText;
		std::unique_ptr<CRealUiTestKernel> m_pUiKernel;
		bool m_TextInitialized = false;
		bool m_SharedText = false;
		bool m_UiInitialized = false;
		bool m_PreviousAutoManaged = CLineInput::TextInputAutoManaged();

	protected:
		CUi m_Ui;
		explicit CRealUiFixture(IAllocationResource *pPopupCallbackMemory = nullptr, IAllocationResource *pClipMemory = nullptr) :
			m_Ui(pPopupCallbackMemory, pClipMemory) {}
		CRealUiTestGraphics &Graphics() { return *UiGraphics(); }
		// 真实 UI 环境默认挂动画运行时（生产 gameclient 恒挂）；动效等级
		// 默认 0 时资格门仍禁动画，需要动画的测试显式开 FullMotion 并用
		// AdvanceAnimFrame 同步驱动轨道时钟。
		CUiV2AnimationRuntime m_AnimRuntime;
		void AdvanceAnimFrame(float Dt = 1.0f / 60.0f) { m_AnimRuntime.Advance(Dt); }
		// 依赖干净字形缓存/容器初始状态的套件覆写为 true，继续逐测创建 TextRender；
		// 其余套件复用进程级共享实例（字体只加载一次）。判定必须在构造期完成，
		// 因为 SetUp 已把共享 Graphics 作为设备注册进当测 Kernel。
		virtual bool NeedsFreshTextRender() const { return false; }
		virtual IInput *UiInput() { return nullptr; }
		virtual IClient *UiClient() { return nullptr; }
		virtual CRealUiTestGraphics *UiGraphics()
		{
			// 共享路径下默认测试必须读到真实设备（bundle 替身）的提交记录；覆写本函数的
			// 子类走逐测路径、自带替身，不进入此分支（m_SharedText 恒为 false）。
			if(m_SharedText && m_pSharedText != nullptr)
				return &const_cast<CSharedRealUiText *>(m_pSharedText)->m_Graphics;
			return &m_Graphics;
		}

		void SetUp() override
		{
			ASSERT_EQ(CLineInput::GetActiveInput(), nullptr);
			CLineInput::SetTextInputAutoManaged(false);
			g_Config = CConfig();
			g_Config.m_QmUiMotionLevel = 0;
			g_Config.m_QmGaussianBlur = 0;
			g_Config.m_QmTextRasterMode = 0;
			g_Config.m_QmPerfEnabled = false;
			// 默认实现可复用进程级共享字体引擎：真实 Graphics 替身的默认实例与 bundle
			// 的替身共用同一对象，提交记录每测归零；覆写 UiGraphics() 的子类自带设备替身，
			// 无法与共享实例的那台设备同时生效，继续走逐测创建与销毁的旧路径。
			const bool UseSharedGraphics = !NeedsFreshTextRender() && UiGraphics() == &m_Graphics;
			m_pSharedText = UseSharedGraphics ? SharedRealUiTextForTest() : nullptr;
			m_SharedText = m_pSharedText != nullptr;
			if(m_SharedText)
			{
				auto &Shared = *const_cast<CSharedRealUiText *>(m_pSharedText);
				Shared.ResetSubmissionState();
				Shared.m_Graphics.ResetScreen(m_Graphics);
				m_TextInitialized = true;
			}
			m_Info.m_DeleteTestStorageFilesOnSuccess = false;
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_pEngineKernel.reset(IKernel::Create());
			m_pConsole = CreateConsole(CFGFLAG_CLIENT);
			auto *pGraphics = UiGraphics();
			if(m_SharedText)
				pGraphics = &const_cast<CSharedRealUiText *>(m_pSharedText)->m_Graphics;
			pGraphics->m_pStorage = m_pStorage.get();
			m_pEngineKernel->RegisterInterface<IConsole>(m_pConsole.get(), false);
			m_pEngineKernel->RegisterInterface<IStorage>(m_pStorage.get(), false);
			m_pEngineKernel->RegisterInterface<IGraphics>(pGraphics, false);
			m_pEngineKernel->RegisterInterface<IEngine>(&m_Engine, false);
			IClient *pClient = UiClient() != nullptr ? UiClient() : &m_DefaultClient;
			m_pEngineKernel->RegisterInterface<IClient>(pClient, false);
			if(m_SharedText)
			{
				m_pText = nullptr;
			}
			else
			{
				m_pText.reset(CreateEngineTextRender());
				m_pEngineKernel->RegisterInterface<IEngineTextRender>(m_pText.get(), false);
				ASSERT_TRUE(m_pText->Init());
				m_TextInitialized = true;
				ASSERT_TRUE(m_pText->LoadFonts());
			}
			IEngineTextRender *pTextRender = m_SharedText ? const_cast<CSharedRealUiText *>(m_pSharedText)->m_pText.get() : m_pText.get();
			m_pUiKernel = std::make_unique<CRealUiTestKernel>(pGraphics, pTextRender, UiInput(), UiClient());
			m_Ui.Init(m_pUiKernel.get());
			m_Ui.SetQmAnimationRuntime(&m_AnimRuntime);
			// 独立 UI 目标把提示生命周期隔离为可替换边界；启用标签解析，不创建真实 owner。
			m_Ui.InitTooltips(nullptr);
			if(auto *pTestClient = dynamic_cast<qm_ui_test::CTestUiClient *>(UiClient()))
				pTestClient->AttachAnimRuntime(&m_AnimRuntime);
			m_UiInitialized = true;
		}

		void TearDown() override
		{
			if(m_UiInitialized)
			{
				if(CLineInput::GetActiveInput() != nullptr)
					m_Ui.ReleaseActiveTextInput(CLineInput::GetActiveInput());
				m_Ui.ClosePopupMenus();
				m_Ui.SetQmAnimationRuntime(nullptr);
				m_Ui.OnShutdown();
				// 独立 UI 测试进程没有外部 owner，每个 fixture 恢复到未绑定设备状态。
				CUIRect::Init(nullptr, nullptr);
				CUIElementBase::Init(nullptr);
				CLineInput::Init(nullptr, nullptr, nullptr, nullptr);
			}
			CLineInput::SetTextInputAutoManaged(m_PreviousAutoManaged);
			if(m_TextInitialized && !m_SharedText)
				m_pText->Shutdown();
			// 共享路径不 Shutdown（那会销毁全进程字形缓存）；提交记录在下个用例的
			// SetUp 开头统一归零，此处无须清理。
		}
	};
}

#endif
