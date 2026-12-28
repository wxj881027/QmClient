// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_H

#include "demo_input_record.h"
#include "input_overlay_bongo.h"
#include "solid_quad_batch.h"

#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/jobs.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/component.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

typedef struct _json_value json_value;
class CUIRect;
struct CTeeRenderInfo;

namespace QmInputOverlay
{
	// 顶点沿用原有矢量按键交给自由四边形后的角点顺序，保留斜边、透明叠加和对角线。
	inline void AppendVectorKey(IGraphics &Graphics, CQmSolidQuadBatch<> &Batch, float X, float Y, float W, float H, float Skew,
		float BorderWidth, const std::array<GL_SColor, 4> &aBorder, ColorRGBA Fill)
	{
		const auto Corners = [&](float Left, float Top, float Width, float Height) {
			return std::array<vec2, 4>{{{Left + Skew, Top}, {Left + Width + Skew, Top}, {Left + Width, Top + Height}, {Left, Top + Height}}};
		};
		if(W <= 0.f || H <= 0.f)
			return;
		auto Inside = Corners(X, Y, W, H);
		if(BorderWidth > 0.f)
		{
			const auto Outside = Inside;
			BorderWidth = std::min(BorderWidth, std::min(W, H) * 0.49f);
			W -= BorderWidth * 2.f;
			H -= BorderWidth * 2.f;
			Inside = Corners(X + BorderWidth, Y + BorderWidth, W, H);
			for(size_t i = 0; i < Outside.size(); ++i)
			{
				const size_t j = (i + 1) % Outside.size();
				Batch.Add(Graphics, {{{Outside[i], aBorder[i]}, {Outside[j], aBorder[j]}, {Inside[i], aBorder[i]}, {Inside[j], aBorder[j]}}});
			}
		}
		if(W > 0.f && H > 0.f && Fill.a > 0.f)
		{
			const GL_SColor Color = IGraphics::NormalizeColor(Fill);
			Batch.Add(Graphics, {{{Inside[0], Color}, {Inside[1], Color}, {Inside[3], Color}, {Inside[2], Color}}});
		}
	}

	inline int NativeMouseButtonKey(int MouseButton)
	{
		// 原生鼠标按钮按左、中、右排序，游戏按键按左、右、中排序。
		if(MouseButton == 2)
			return KEY_MOUSE_3;
		if(MouseButton == 3)
			return KEY_MOUSE_2;
		return MouseButton >= 1 && MouseButton <= NUM_MOUSE_BUTTONS ? KEY_MOUSE_1 + MouseButton - 1 : KEY_UNKNOWN;
	}

	// 一轮绘制只选一次输入来源。鼠标沿用即时原生采样，录像按原始按钮编号读取。
	class CInputView
	{
		using TRecordedKeys = unsigned char[CQmDemoInputRecord::KEY_BYTES];
		const IInput &m_Input;
		const TRecordedKeys *m_pRecorded;
		IInput::SKeyStateView m_Keys;

	public:
		explicit CInputView(const IInput &Input, const TRecordedKeys *pRecorded = nullptr) :
			m_Input(Input),
			m_pRecorded(pRecorded),
			m_Keys(pRecorded ? IInput::SKeyStateView{} : Input.KeyStates()) {}

		bool Held(int Key) const
		{
			if(Key < KEY_FIRST || Key >= KEY_LAST)
				return false;
			if(m_pRecorded)
				return CQmDemoInputRecord::KeyPressed(*m_pRecorded, Key);
			return m_Keys.m_Current.size() >= KEY_LAST ? m_Keys.m_Current[Key] : m_Input.KeyIsPressed(Key);
		}

		bool Pressed(int Key) const
		{
			if(m_pRecorded || Key < KEY_FIRST || Key >= KEY_LAST)
				return false;
			return m_Keys.m_Frame.size() >= KEY_LAST ? m_Keys.m_Frame[Key] : m_Input.KeyPress(Key);
		}

		bool Mouse(int Button) const
		{
			if(Button <= 0 || Button > NUM_MOUSE_BUTTONS)
				return false;
			return m_pRecorded ? Held(KEY_MOUSE_1 + Button - 1) : m_Input.NativeMousePressed(Button);
		}
	};

	class CWheelDisplay
	{
		float m_aLastTime[4]{};
		unsigned m_Visible = 0;
		uint64_t m_LastDemoSequence = 0;

	public:
		void Advance(float Time, unsigned Mask, std::optional<uint64_t> DemoSequence = std::nullopt)
		{
			if(DemoSequence && *DemoSequence == m_LastDemoSequence)
				Mask = 0;
			m_LastDemoSequence = DemoSequence.value_or(0);
			m_Visible |= Mask & 0xf;
			if(!m_Visible)
				return;

			for(int i = 0; i < 4; ++i)
			{
				const unsigned Bit = 1U << i;
				if(Mask & Bit)
					m_aLastTime[i] = Time;
				if((m_Visible & Bit) && !(m_aLastTime[i] >= 0.0f && Time - m_aLastTime[i] <= 0.5f))
					m_Visible &= ~Bit;
			}
		}

		bool Visible(int Direction) const
		{
			return Direction >= 1 && Direction <= 4 ? (m_Visible & (1U << (Direction - 1))) != 0 : m_Visible != 0;
		}
	};

	class CKeyPressCounter
	{
	public:
		void Observe(const IInput::CEvent &Event, bool EnabledBefore, bool EnabledAfter)
		{
			if(Event.m_Key <= KEY_UNKNOWN || Event.m_Key >= KEY_LAST)
				return;
			if(Event.m_Flags & IInput::FLAG_PRESS)
			{
				if(EnabledBefore && EnabledAfter && !m_aHeld[Event.m_Key] && !(Event.m_Flags & IInput::FLAG_REPEAT))
					++m_aCounts[Event.m_Key];
				m_aHeld[Event.m_Key] = true;
			}
			if(Event.m_Flags & IInput::FLAG_RELEASE)
				m_aHeld[Event.m_Key] = false;
		}

		uint64_t Count(int Key) const { return Key > KEY_UNKNOWN && Key < KEY_LAST ? m_aCounts[Key] : 0; }
		void ResetCounts() { m_aCounts.fill(0); }
		void ReleaseKeys() { m_aHeld.fill(false); }

	private:
		std::array<uint64_t, KEY_LAST> m_aCounts{};
		std::array<bool, KEY_LAST> m_aHeld{};
	};

	// 候选布局和生效布局各自持有纹理，回退时只释放候选资源。
	class CObsLayoutTexture
	{
		IGraphics *m_pGraphics = nullptr;
		IGraphics::CTextureHandle m_Handle;

		void Reset()
		{
			if(m_pGraphics != nullptr && m_Handle.IsValid())
				m_pGraphics->UnloadTexture(&m_Handle);
		}

	public:
		CObsLayoutTexture() = default;
		CObsLayoutTexture(CObsLayoutTexture &&Other) noexcept :
			m_pGraphics(std::exchange(Other.m_pGraphics, nullptr)),
			m_Handle(std::exchange(Other.m_Handle, IGraphics::CTextureHandle{})) {}
		~CObsLayoutTexture() { Reset(); }

		void Take(IGraphics &Graphics, IGraphics::CTextureHandle Handle)
		{
			Reset();
			m_pGraphics = &Graphics;
			m_Handle = Handle;
		}

		IGraphics::CTextureHandle Handle() const { return m_Handle; }
	};

	struct SObsAtlasSampleRect
	{
		int m_X;
		int m_Y;
		int m_W;
		int m_H;
	};

	inline std::optional<SObsAtlasSampleRect> ResolveObsAtlasSampleRect(float X, float Y, float W, float H, int TextureW, int TextureH)
	{
		if(W <= 1.0f || H <= 1.0f)
			return std::nullopt;

		const double Left = std::round(X);
		const double Top = std::round(Y);
		const double Width = std::round(W);
		const double Height = std::round(H);
		if(!(Left >= 0 && Top >= 0 && Left + Width <= TextureW && Top + Height <= TextureH))
			return std::nullopt;

		return SObsAtlasSampleRect{static_cast<int>(Left), static_cast<int>(Top), static_cast<int>(Width), static_cast<int>(Height)};
	}

	// 纹理尺寸、按下偏移和有效键帽尺寸在候选布局发布前已确定。
	struct SObsAtlasRegion
	{
		float m_U0 = 0.0f;
		float m_U1 = 1.0f;
		float m_V0 = 0.0f;
		float m_V1 = 1.0f;
		float m_PressedV0 = 0.0f;
		float m_PressedV1 = 1.0f;
		bool m_HasPressed = false;
	};

	inline SObsAtlasRegion ObsAtlasRegion(float X, float Y, float W, float H, int TextureW, int TextureH, int PressedOffset)
	{
		SObsAtlasRegion Region;
		if(TextureW > 0)
		{
			Region.m_U0 = X / (float)TextureW;
			Region.m_U1 = (X + W) / (float)TextureW;
		}
		if(TextureH > 0)
		{
			Region.m_V0 = Y / (float)TextureH;
			Region.m_V1 = (Y + H) / (float)TextureH;
			const float Candidate = Y + (float)PressedOffset;
			if(PressedOffset > 0 && Candidate + H <= (float)TextureH)
			{
				Region.m_PressedV0 = Candidate / (float)TextureH;
				Region.m_PressedV1 = (Candidate + H) / (float)TextureH;
				Region.m_HasPressed = true;
			}
		}
		return Region;
	}

	struct SScaledBounds
	{
		float m_MinX;
		float m_MinY;
		float m_MaxX;
		float m_MaxY;
	};

	inline bool IsMouseOnlyLayout(bool HasKeyboardInput, bool HasMouseInput)
	{
		return !HasKeyboardInput && HasMouseInput;
	}

	inline float LayoutScale(bool IsMouseLayout, float KeyboardScale, float MouseScale)
	{
		return IsMouseLayout ? MouseScale : KeyboardScale;
	}

	inline vec2 MouseArrowOffset(vec2 Aim, float MaxAimDistance, vec2 SpriteSize, float PalmRadius)
	{
		if(PalmRadius <= 0.0f || MaxAimDistance <= 0.0f)
			return vec2(0.0f, 0.0f);
		const float Travel = std::max(0.0f, PalmRadius - length(SpriteSize) * 0.5f);
		return Aim * (Travel / std::max(MaxAimDistance, length(Aim)));
	}

	inline SScaledBounds ScaledLayoutBounds(float OffsetX, float OffsetY, float Width, float Height, float OffsetScale, float ContentScale)
	{
		const float MinX = OffsetX * OffsetScale;
		const float MinY = OffsetY * OffsetScale;
		return {MinX, MinY, MinX + Width * ContentScale, MinY + Height * ContentScale};
	}

	inline SScaledBounds UnionBounds(const SScaledBounds &A, const SScaledBounds &B)
	{
		return {
			std::min(A.m_MinX, B.m_MinX),
			std::min(A.m_MinY, B.m_MinY),
			std::max(A.m_MaxX, B.m_MaxX),
			std::max(A.m_MaxY, B.m_MaxY)};
	}

	struct SPreviewPlacement
	{
		float m_X;
		float m_Y;
		float m_FitScale;
	};

	// 预览区只能看到当前布局的缩略图：超宽/超高时等比缩小到框内，
	// 并把位置百分比映射到剩余空间（0=左/上，100=右/下），拖动位置滑杆即可看到预览移动。
	inline SPreviewPlacement ResolvePreviewPlacement(float ContentWidth, float ContentHeight, float PosXPercent, float PosYPercent, float ViewX, float ViewY, float ViewWidth, float ViewHeight)
	{
		if(!(ContentWidth > 0.0f) || !(ContentHeight > 0.0f) || !(ViewWidth > 0.0f) || !(ViewHeight > 0.0f))
			return {ViewX, ViewY, 1.0f};
		const float FitScale = std::min({1.0f, ViewWidth / ContentWidth, ViewHeight / ContentHeight});
		const float FreeX = std::max(0.0f, ViewWidth - ContentWidth * FitScale);
		const float FreeY = std::max(0.0f, ViewHeight - ContentHeight * FitScale);
		return {
			ViewX + FreeX * std::clamp(PosXPercent, 0.0f, 100.0f) * 0.01f,
			ViewY + FreeY * std::clamp(PosYPercent, 0.0f, 100.0f) * 0.01f,
			FitScale};
	}
}

// 检查任务只持有文件路径快照，完成状态发布后主线程才读取结果。
class CQmInputOverlayFileTimeJob : public IJob
{
	std::function<std::optional<time_t>()> m_Check;
	std::optional<time_t> m_Modified;
	void Run() override { m_Modified = m_Check(); }

public:
	explicit CQmInputOverlayFileTimeJob(std::function<std::optional<time_t>()> Check) :
		m_Check(std::move(Check)) {}
	bool TryGetResult(std::optional<time_t> &Modified) const
	{
		if(State() != STATE_DONE)
			return false;
		Modified = m_Modified;
		return true;
	}
};

class CInputOverlay : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnRender() override;
	void OnShutdown() override;
	void OnWindowResize() override;
	void OnReset() override { OnRelease(); }
	void OnRelease() override
	{
		m_KeyCounts.ReleaseKeys();
		m_Bongo.reset();
		m_BongoPreview.reset();
	}
	bool HasCountingFocus() const;
	void ObservePhysicalInput(const IInput::CEvent &Event, bool HadCountingFocus);
	void ResetKeyCounts() { m_KeyCounts.ResetCounts(); }
	// 设置卡片内的实时预览：复用当前布局/配色/透明度，只输出到指定矩形，不注册 HUD 编辑器命中区。
	void RenderPreview(const CUIRect &Rect);

private:
	enum class EConfigMode
	{
		VECTOR,
		OBS
	};

	enum class EShape
	{
		RECT,
		PARALLELOGRAM
	};

	enum class EInputKind
	{
		NONE,
		ALWAYS,
		KEY,
		MOUSE
	};

	enum class EObsInputKind
	{
		NONE,
		KEY,
		MOUSE,
		WHEEL,
		MOUSE_MOVE
	};

	struct SStyle
	{
		ColorRGBA m_FillColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.65f);
		ColorRGBA m_FillColorActive = ColorRGBA(0.18f, 0.6f, 1.0f, 0.85f);
		ColorRGBA m_BorderColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.35f);
		ColorRGBA m_BorderColorActive = ui_token::color::NEUTRAL_WHITE;
		float m_BorderWidth = 2.0f;
		bool m_BorderRainbow = false;
		bool m_BorderRainbowActive = false;
		float m_BorderRainbowSpeed = 0.6f;
		float m_BorderRainbowOffset = 0.0f;
		float m_TextSize = 16.0f;
		ColorRGBA m_TextColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.85f);
		ColorRGBA m_TextColorActive = ui_token::color::NEUTRAL_WHITE;
		float m_TextOffsetX = 0.0f;
		float m_TextOffsetY = 0.0f;
		bool m_TextEnabled = true;
	};

	struct SElementDefaults
	{
		SStyle m_Style;
		EShape m_Shape = EShape::RECT;
		float m_Skew = 0.0f;
	};

	struct SElement
	{
		std::string m_Label;
		float m_LabelWidth = -1.0f;
		float m_LabelTextSize = 0.0f;
		EInputKind m_InputKind = EInputKind::NONE;
		int m_Key = 0;
		int m_MouseButton = 0;
		EShape m_Shape = EShape::RECT;
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
		float m_Skew = 0.0f;
		SStyle m_Style;
	};

	struct SObsElement
	{
		QmInputOverlay::SObsAtlasRegion m_Region;
		int m_ZLevel = 0;
		int m_MouseType = 0;
		float m_MovementRadius = 0.0f;
		int m_WheelDir = 0;
		bool m_ActiveOnly = false;
		EObsInputKind m_InputKind = EObsInputKind::NONE;
		int m_Key = 0;
		int m_MouseButton = 0;
		float m_MapX = 0.0f;
		float m_MapY = 0.0f;
		float m_MapW = 0.0f;
		float m_MapH = 0.0f;
		float m_PosX = 0.0f;
		float m_PosY = 0.0f;
	};

	struct SObsLayout
	{
		std::vector<SObsElement> m_vElements;
		QmInputOverlay::CObsLayoutTexture m_Texture;
		float m_OverlayWidth = 0.0f;
		float m_OverlayHeight = 0.0f;
		float m_OffsetX = 0.0f;
		float m_OffsetY = 0.0f;
		bool m_IsMouseLayout = false;
		std::string m_LayoutPath;
		std::string m_ImagePath;
	};

	bool LoadConfiguration(int StorageType);
	bool ParseConfiguration(const json_value &Root);
	void ParseStyleObject(const json_value &Object, SStyle &Style) const;
	bool ParseElement(const json_value &Object, const SElementDefaults &Defaults, SElement &Out) const;
	bool ParseFloat(const json_value &Value, float &Out) const;
	bool ParseFloatArray(const json_value &Value, float *pOut, int Count) const;
	std::optional<int> ParsePressedOffset(const json_value &Value, bool Round) const;
	std::optional<ColorRGBA> ParseColor(const json_value &Value) const;
	EShape ParseShape(const char *pName) const;
	bool ParseInputBinding(const json_value &Value, SElement &Out) const;
	int ParseMouseButton(const char *pName) const;
	void ParsePosition(const json_value &Root, float &PosX, float &PosY, bool &HasPosX, bool &HasPosY) const;
	void ParseOffset(const json_value &Root, float &OffsetX, float &OffsetY) const;

	bool ParseObsConfiguration(const json_value &Root, const char *pLayoutPath, const char *pImageOverride, float OffsetX, float OffsetY, SObsLayout &Out, std::optional<int> PressedOverride = std::nullopt);
	bool ParseObsElement(const json_value &Object, SObsElement &Out) const;
	int KeyFromObsId(const char *pId, int Code) const;
	int MouseButtonFromObsId(const char *pId, int Code) const;
	int WheelDirFromObsId(const char *pId) const;
	QmInputOverlay::CInputView InputView() const;
	std::optional<QmInputOverlay::SScaledBounds> ObsBounds(float KeyboardScale, float MouseScale) const;
	bool GetConfigModifiedTime(time_t &OutModified) const;
	std::vector<std::string> ConfigPaths() const;
	int DetectObsPressedOffset(const CImageInfo &Image, const std::vector<SObsElement> &Elements) const;

	bool HasGameplayFocus() const;
	bool BongoHidden() const;
	void RefreshBongoKeys();
	bool RenderBongo(IGraphics &Device, float Opacity);
	bool EnsureBongoTexture(IGraphics &Device);
	bool RenderBongoPreview(IGraphics &Device, const CUIRect &Rect, float Opacity);
	void ResolveBongoPresentation(CTeeRenderInfo &Info, int &Emote, const CTeeRenderInfo **ppPreviousInfo = nullptr, float *pTransitionProgress = nullptr) const;
	void RenderObsElements(IGraphics &Device, float BaseX, float BaseY, float FitScale, float KeyboardScale, float MouseScale, float Opacity, vec2 AimPos, float MouseMoveAngle);
	void RenderVectorElements(IGraphics &Device, float OriginX, float OriginY, float Scale, float Opacity, float TimeValue);
	void AdvanceBongo(QmInputOverlay::Bongo::CBongoAnimation &Anim, bool Preview, vec2 PreviewAim = vec2(0.0f, 0.0f));
	void RenderKeyCount(int Key, const CUIRect &Rect, float Opacity);

	std::optional<QmInputOverlay::CObsLayoutTexture> m_BongoTexture;
	QmInputOverlay::Bongo::CKeyboard m_BongoKeyboard;
	std::optional<QmInputOverlay::Bongo::SKeyLabels> m_BongoLabels;
	std::optional<QmInputOverlay::Bongo::CBongoAnimation> m_Bongo;
	std::optional<QmInputOverlay::Bongo::CBongoAnimation> m_BongoPreview;
	QmInputOverlay::CKeyPressCounter m_KeyCounts;
	EConfigMode m_ConfigMode = EConfigMode::VECTOR;
	std::vector<SElement> m_vElements;
	std::vector<SObsLayout> m_vObsLayouts;
	ColorRGBA m_ObsColor = ui_token::color::NEUTRAL_WHITE;
	ColorRGBA m_ObsActiveColor = ColorRGBA(1.0f, 0.9f, 0.2f, 1.0f);
	float m_ObsInactiveAlpha = 0.65f;
	float m_CanvasWidth = 320.0f;
	float m_CanvasHeight = 120.0f;
	bool m_ConfigLoaded = false;
	bool m_ConfigValid = false;
	float m_Time = 0.0f;
	float m_ConfigCheckTimer = 0.0f;
	std::shared_ptr<CQmInputOverlayFileTimeJob> m_pFileTimeJob;
	vec2 m_LabelScreenScale = vec2(0.0f, 0.0f);
	unsigned m_LabelRenderFlags = 0;
	int m_LabelFontPreset = 0;
	time_t m_ConfigModifiedTime = 0;
	bool m_HasConfigModifiedTime = false;
	float m_PosXPercent = 71.0f;
	float m_PosYPercent = 80.0f;
	float m_LastMouseX = 0.0f;
	float m_LastMouseY = 0.0f;
	float m_MouseDeltaX = 0.0f;
	float m_MouseDeltaY = 0.0f;
	QmInputOverlay::CWheelDisplay m_Wheel;
	bool m_UsingDemoInputState = false;
};

#endif
