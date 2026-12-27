// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "voice_component.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsCardMotion.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/voice/voice_utils.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>

#include <algorithm>

namespace
{
	namespace Hud = ui_token::voice_hud;
	using VoiceUtils::EVoiceDeviceState;

	void DrawIcon(CUi *pUi, const CUIRect &Rect, EQmIcon Icon, ColorRGBA Color)
	{
		char aGlyph[5] = {};
		str_utf8_encode(aGlyph, CQmIconRegistry::Codepoint(Icon));
		const CQmIconSemanticColorScope KeepStatusColor;
		pUi->DrawQmIcon(Rect, Icon, aGlyph, Color);
	}

	void DrawDevice(CUi *pUi, const CUIRect &Rect, bool Mic, EVoiceDeviceState State, bool Active, ColorRGBA Background)
	{
		const bool Slashed = State == EVoiceDeviceState::MUTED || State == EVoiceDeviceState::UNAVAILABLE;
		EQmIcon Icon;
		if(Mic)
			Icon = Slashed ? EQmIcon::MICROPHONE_SLASH : EQmIcon::MICROPHONE;
		else if(Slashed)
			Icon = EQmIcon::SPEAKER_SLASH;
		else
			Icon = Active ? EQmIcon::SPEAKER_HIGH : EQmIcon::SPEAKER_LOW;
		ColorRGBA Color = ResolveUiSurfaceForeground(Background).WithAlpha(Hud::READY_ALPHA);
		if(State == EVoiceDeviceState::MUTED)
			Color = Hud::MUTED;
		else if(State == EVoiceDeviceState::UNAVAILABLE)
			Color = ui_token::color::WARNING;
		else if(State == EVoiceDeviceState::WAITING)
			Color.a = Hud::IDLE_ALPHA;
		else if(Active)
			Color = Mic ? Hud::TRANSMIT : Hud::RECEIVE;
		DrawIcon(pUi, Rect, Icon, ResolveUiSurfaceIconColor(Background, Color));
	}

	void DrawWave(IGraphics *pGraphics, const VoiceUtils::TVoiceWave &aWave, float X, float CenterY, float Scale, float Pixel, ColorRGBA Color)
	{
		const float Width = Hud::BAR_WIDTH * Scale;
		const float Range = (Hud::BAR_HEIGHT - Hud::BAR_WIDTH) * Scale * (g_Config.m_QmUiMotionLevel == 1 ? Hud::REDUCED_RANGE : 1.0f);
		SRoundedSurfaceParams Bar;
		Bar.m_Radius = Width * 0.5f;
		Bar.m_PixelSize = Pixel;
		Bar.m_AlignToPixel = false;
		for(int Index = 0; Index < VoiceUtils::VOICE_WAVE_BARS; ++Index)
		{
			const float Height = Width + aWave[Index] * Range;
			const CUIRect Rect = {X + Index * Hud::BAR_STEP * Scale, CenterY - Height * 0.5f, Width, Height};
			DrawRoundedSurface(pGraphics, Rect, Color, ui_token::color::COLOR_TRANSPARENT, Bar);
		}
	}

	void PreviewVoice(VoiceUtils::SVoiceOverlayFrame &Frame)
	{
		Frame = {};
		Frame.m_Count = 2;
		Frame.m_Devices.m_CaptureReady = true;
		Frame.m_Devices.m_OutputReady = true;
		Frame.m_Playing = true;
		auto &Local = Frame.m_aEntries[0];
		str_copy(Local.m_aName, "You");
		Local.m_Active = true;
		auto &Peer = Frame.m_aEntries[1];
		str_copy(Peer.m_aName, "Teammate");
		Peer.m_Active = true;
	}

	VoiceUtils::TVoiceWave PreviewWave(bool Local)
	{
		if(Local)
			return {0.1f, 0.3f, 0.7f, 0.2f, 0.4f, 0.95f, 0.6f, 0.2f, 0.65f, 0.4f, 0.1f};
		return {0.3f, 0.7f, 0.5f, 0.2f, 0.55f, 0.3f, 0.2f, 0.7f, 0.85f, 0.3f, 0.15f};
	}
} // namespace

void CVoiceComponent::ConVoicePtt(IConsole::IResult *pResult, void *pUserData)
{
	CVoiceComponent *pThis = static_cast<CVoiceComponent *>(pUserData);
	pThis->m_Voice.SetPttActive(pResult->GetInteger(0) != 0);
}

void CVoiceComponent::ConVoiceListDevices(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	CVoiceComponent *pThis = static_cast<CVoiceComponent *>(pUserData);
	pThis->m_Voice.ListDevices();
}

void CVoiceComponent::ConVoiceSetInputDevice(IConsole::IResult *pResult, void *pUserData)
{
	(void)pUserData;
	str_copy(g_Config.m_QmVoiceInputDevice, pResult->GetString(0), sizeof(g_Config.m_QmVoiceInputDevice));
}

void CVoiceComponent::ConVoiceSetOutputDevice(IConsole::IResult *pResult, void *pUserData)
{
	(void)pUserData;
	str_copy(g_Config.m_QmVoiceOutputDevice, pResult->GetString(0), sizeof(g_Config.m_QmVoiceOutputDevice));
}

void CVoiceComponent::ConVoiceClearInputDevice(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	(void)pUserData;
	g_Config.m_QmVoiceInputDevice[0] = '\0';
}

void CVoiceComponent::ConVoiceClearOutputDevice(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	(void)pUserData;
	g_Config.m_QmVoiceOutputDevice[0] = '\0';
}

void CVoiceComponent::ConVoiceToggleMicMute(IConsole::IResult *pResult, void *pUserData)
{
	(void)pResult;
	(void)pUserData;
	g_Config.m_QmVoiceMicMute = g_Config.m_QmVoiceMicMute ? 0 : 1;
}

void CVoiceComponent::ConVoiceSetMicMute(IConsole::IResult *pResult, void *pUserData)
{
	(void)pUserData;
	g_Config.m_QmVoiceMicMute = pResult->GetInteger(0) != 0 ? 1 : 0;
}

void CVoiceComponent::OnInit()
{
	m_Voice.Init(GameClient(), Client(), Console());
}

void CVoiceComponent::OnShutdown()
{
	m_Voice.OnShutdown();
}

void CVoiceComponent::OnRender()
{
	if(!g_Config.m_QmVoiceEnable)
	{
		m_Voice.Shutdown();
		// 关掉之后丢掉冷启动门：下次再启用时重新按当时的卡片动画状态判定。
		m_ColdStartReleased = false;
		m_ColdStartDeadline = 0;
		return;
	}

	// 卡片展开/折叠动画期间不要同时冷启动语音运行时。展开那几帧本来就要重新声明行、
	// 重新测量并新建文本缓存，再把 SDL 音频子系统、设备枚举和工作线程压进去，掉帧会叠加。
	// 只推迟第一次启动；已经在跑的会话不等动画。动画标记异常时按上限兜底放行。
	if(!m_ColdStartReleased)
	{
		const bool DeadlineExpired = m_ColdStartDeadline != 0 && time_get() >= m_ColdStartDeadline;
		if(VoiceUtils::VoiceShouldDeferColdStart(qm_settings_motion::IsCardAnimationActive(), DeadlineExpired))
		{
			if(m_ColdStartDeadline == 0)
			{
				m_ColdStartDeadline = time_get() + (int64_t)time_freq() * VoiceUtils::VOICE_COLD_START_MAX_DEFER_MS / 1000;
				log_info("voice", "deferring runtime start until the settings card animation settles");
			}
			return;
		}
		m_ColdStartReleased = true;
		m_ColdStartDeadline = 0;
	}

	m_Voice.OnFrame();
}

void CVoiceComponent::RenderOverlay()
{
	if(!GameClient() || !Graphics() || !TextRender() || !g_Config.m_QmVoiceEnable)
		return;

	VoiceUtils::SVoiceOverlayFrame Frame;
	m_Voice.ExportOverlayState(Frame);
	auto &Editor = GameClient()->m_HudEditor;
	const bool Preview = Editor.IsActive() && Frame.m_Count <= 1;
	if(Preview)
		PreviewVoice(Frame);
	if(Frame.m_Count == 0)
		return;
	Frame.SortAndLimit(Hud::MAX_ROWS);

	float X0, Y0, X1, Y1;
	Graphics()->GetScreen(&X0, &Y0, &X1, &Y1);
	const float ScreenWidth = Hud::SCREEN_HEIGHT * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, ScreenWidth, Hud::SCREEN_HEIGHT);
	const auto [Scale, Panel] = Hud::Layout(ScreenWidth, Frame.m_Count);
	const auto Transform = Editor.BeginTransform(EHudEditorElement::VoiceOverlay, Panel);

	float Left, Top, Right, Bottom;
	Graphics()->GetScreen(&Left, &Top, &Right, &Bottom);
	const float Pixel = (Bottom - Top) / std::max(1, Graphics()->ScreenHeight());
	const float Height = Hud::HEIGHT * Scale;
	const float IconSize = Hud::ICON * Scale;
	const float Padding = Hud::PADDING * Scale;
	const float WaveWidth = ((VoiceUtils::VOICE_WAVE_BARS - 1) * Hud::BAR_STEP + Hud::BAR_WIDTH) * Scale;
	const float WaveX = Panel.x + Panel.w - Padding - WaveWidth;
	const ColorRGBA Background = ResolveConfiguredHudIslandBackground();
	const ColorRGBA Foreground = ResolveUiSurfaceForeground(Background);
	const CUiScopedTextRenderState TextState(*TextRender());
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
	TextRender()->TextOutlineColor(ResolveUiTextOutlineColor(Foreground, Hud::IDLE_ALPHA));

	SRoundedSurfaceParams Pill;
	Pill.m_PixelSize = Pixel;
	Pill.m_Radius = Height * 0.5f;
	for(int Index = 0; Index < Frame.m_Count; ++Index)
	{
		const auto &Row = Frame.m_aEntries[Index];
		const bool Local = Index == 0;
		const float Y = Panel.y + Index * (Height + Hud::GAP * Scale);
		const float CenterY = Y + Height * 0.5f;
		const CUIRect Rect = {Panel.x, Y, Panel.w, Height};
		DrawRoundedSurface(Graphics(), Rect, Background, ui_token::color::COLOR_TRANSPARENT, Pill);

		CUIRect Icon = {Panel.x + Padding, CenterY - IconSize * 0.5f, IconSize, IconSize};
		if(Local)
		{
			DrawDevice(Ui(), Icon, true, Frame.m_Devices.Mic(), Row.m_Active, Background);
			Icon.x += IconSize;
		}
		DrawDevice(Ui(), Icon, false, Frame.m_Devices.Output(), Local ? Frame.m_Playing : Row.m_Active, Background);

		const float NameX = Icon.x + Icon.w + Padding * 0.5f;
		CTextCursor Cursor;
		Cursor.m_FontSize = Hud::NAME_SIZE * Scale;
		Cursor.m_LineWidth = WaveX - Padding - NameX;
		Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
		Cursor.SetPosition(vec2(NameX, CenterY - Cursor.m_FontSize * 0.5f));
		TextRender()->TextColor(Foreground.WithAlpha(Local || Row.m_Active ? 1.0f : Hud::READY_ALPHA));
		TextRender()->TextEx(&Cursor, Row.m_aName);

		if(Local && (Frame.m_Connecting || Frame.m_Disconnected))
		{
			Icon.x = WaveX + (WaveWidth - IconSize) * 0.5f;
			DrawIcon(Ui(), Icon, Frame.m_Connecting ? EQmIcon::CELL_SIGNAL_NONE : EQmIcon::TRIANGLE_EXCLAMATION, ui_token::color::WARNING);
		}
		else
		{
			const ColorRGBA Signal = Local ? Hud::TRANSMIT : Hud::RECEIVE;
			const ColorRGBA Color = Row.m_Active ? ResolveUiSurfaceIconColor(Background, Signal) : Foreground.WithAlpha(Hud::IDLE_ALPHA);
			VoiceUtils::TVoiceWave aWave = {};
			if(g_Config.m_QmUiMotionLevel != 0)
				aWave = Preview ? PreviewWave(Local) : Row.Wave();
			DrawWave(Graphics(), aWave, WaveX, CenterY, Scale, Pixel, Color);
		}
	}

	Editor.UpdateVisibleRect(EHudEditorElement::VoiceOverlay, Panel);
	Editor.EndTransform(Transform);
	Graphics()->MapScreen(X0, Y0, X1, Y1);
}

void CVoiceComponent::OnConsoleInit()
{
	Console()->Register("+qm_voice_ptt", "", CFGFLAG_CLIENT, ConVoicePtt, this, "Push-to-talk for voice chat");
	Console()->Register("qm_voice_list_devices", "", CFGFLAG_CLIENT, ConVoiceListDevices, this, "List available voice devices");
	Console()->Register("qm_voice_set_input_device", "s[name]", CFGFLAG_CLIENT, ConVoiceSetInputDevice, this, "Set voice input device");
	Console()->Register("qm_voice_set_output_device", "s[name]", CFGFLAG_CLIENT, ConVoiceSetOutputDevice, this, "Set voice output device");
	Console()->Register("qm_voice_clear_input_device", "", CFGFLAG_CLIENT, ConVoiceClearInputDevice, this, "Use default voice input device");
	Console()->Register("qm_voice_clear_output_device", "", CFGFLAG_CLIENT, ConVoiceClearOutputDevice, this, "Use default voice output device");
	Console()->Register("qm_voice_toggle_mic", "", CFGFLAG_CLIENT, ConVoiceToggleMicMute, this, "Toggle microphone mute");
	Console()->Register("qm_voice_set_mic", "i[state]", CFGFLAG_CLIENT, ConVoiceSetMicMute, this, "Set microphone mute state (0=on, 1=mute)");
}
