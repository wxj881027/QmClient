#include "nameplates.h"

#include "qmclient/nameplate_density.h"
#include "qmclient/perf_logging.h"

#include <base/log.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol7.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmChatBubble.h>
#include <game/client/QmUi/QmCloudBubble.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/nameplate_text_effects.h>
#include <game/client/components/qmclient/chat_bubble_state.h>
#include <game/client/components/qmclient/chat_emoji.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/friend_heart_icon.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/nameplate_coordinates.h>
#include <game/client/components/qmclient/nameplate_layout.h>
#include <game/client/components/qmclient/nameplate_text_build.h>
#include <game/client/components/qmclient/nameplate_update.h>
#include <game/client/components/qmclient/qm_title_badge.h>
#include <game/client/components/qmclient/qmclient_utils.h>
#include <game/client/components/qmclient/scoreboard_score_format.h>
#include <game/client/components/qmclient/snap_guides.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/ui_rect.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>

static float NamePlateFontSize(int SizePercent)
{
	return 18.0f + 20.0f * SizePercent / 100.0f;
}

// 录制画面跟随用户真实设置：禅模式等临时接管只改写运行时值，录制时读回接管前的真实值
//（未接管时两者相同）。名字板一族没有专门的 video 配置，用真实值代替被接管的运行时值，
// 保证"开禅模式录视频"不会把名字板、坐标一起录没。
#if defined(CONF_VIDEORECORDER)
static int NameplateRenderValue(IConfigManager *pConfigManager, const int *pValue)
{
	return IVideo::Current() && pConfigManager != nullptr ? pConfigManager->RealValue(pValue) : *pValue;
}
#else
static int NameplateRenderValue(IConfigManager *pConfigManager, const int *pValue)
{
	(void)pConfigManager;
	return *pValue;
}
#endif

//枚举
enum class EHookStrongWeakState
{
	WEAK,
	NEUTRAL,
	STRONG
};

// 核心行枚举与行数常量已提取到 nameplate_layout.h（本次吸收）。
static constexpr std::array<ENameplateCoreRow, kNameplateCoreRowCount> s_aDefaultNameplateCoreRowsTopToBottom = {
	ENameplateCoreRow::WATER_HOOK,
	ENameplateCoreRow::WATER_HAMMER,
	ENameplateCoreRow::KEYS_LEFT,
	ENameplateCoreRow::KEYS_UP,
	ENameplateCoreRow::KEYS_RIGHT,
	ENameplateCoreRow::COORDS,
	ENameplateCoreRow::HOOK,
	ENameplateCoreRow::CLAN,
	ENameplateCoreRow::TITLE,
	ENameplateCoreRow::NAME};

static bool FocusModeHidesChat()
{
	return GetQmFocusModeDecisions().m_HidePlayerMessages;
}

using SChatBubbleAnimState = CQmChatBubbleState;

struct SCoordXAlignState
{
	bool m_Active = false;
	bool m_Aligned = false;
	double m_WindowStartTime = 0.0;
	int m_ReferenceClientId = -1;
};

using TNameplateRowOffsets = std::array<vec2, kNameplateCoreRowCount>;

// 每个视口独立结算整块名牌的密度重建预算。
static constexpr int NAMEPLATE_TEXT_REBUILD_BUDGET_PER_FRAME = 1;

struct SNameplateMetrics
{
	mutable int m_TextRebuildBudget = NAMEPLATE_TEXT_REBUILD_BUDGET_PER_FRAME;
	SQmNameplateViewport m_Viewport;
	STextContainerLayout m_Layout;
	bool m_PhysicalAlignment = false;
	SQmTextEffectRenderStyle m_EffectStyle;
	float m_EffectPadding = 0.0f;
	mutable CQmNameplateEffectLod m_EffectLod;
	std::optional<CQmNameplateSampling> m_Sampling;
	float m_PixelsPerUnit = 0.0f;
	float m_ScreenHeight = 0.0f;
	float m_ReferenceHeight = 0.0f;
	float m_FontSize = 0.0f;
	float m_FontSizeClientId = 0.0f;
	float m_FontSizeClan = 0.0f;
	float m_FontSizeCoords = 0.0f;
	float m_FontSizeHookStrongWeak = 0.0f;
	float m_FontSizeDirection = 0.0f;
	TNameplateRowOffsets m_aaOffsets[2]{};
	ColorRGBA m_AlignColor;
	scoreboard_score::SLabelScope m_Labels{};
};

struct CNamePlates::SView
{
	qm_demo_display::SSettings m_Display;
	int m_NameplateScope;
	int m_SelectedId;
	bool m_DemoPlayback;
	bool m_UseFrame;
	float m_X0, m_Y0, m_X1, m_Y1;
	const char *m_pInput = nullptr;
	std::optional<vec2> m_CursorWorld{};
	SNameplateMetrics m_Metrics{};
};

struct SCoordXAlignReference
{
	int m_ClientId = -1;
	int64_t m_RoundedX = 0;
};

static uint64_t ChatBubbleAnimNodeKey(int ClientId)
{
	static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("chat_bubble_anim_v2"));
	return (s_BaseKey << 32) | static_cast<uint64_t>(ClientId & 0xffff);
}

static void ResetChatBubbleTracks(CUiV2AnimationRuntime &AnimRuntime, uint64_t NodeKey)
{
	SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::ALPHA, 0.0f);
	SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::SCALE, 1.0f);
	SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::POS_Y, 0.0f);
	SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::WIDTH, 0.0f);
}

static float ResolveChatBubbleAnimValue(
	CUiV2AnimationRuntime &AnimRuntime,
	uint64_t NodeKey,
	EUiAnimProperty Property,
	float Target,
	float DurationSec,
	EEasing Easing,
	float &LastTarget,
	bool ForceRequest = false)
{
	if(ForceRequest || !std::isfinite(LastTarget))
		SetUiPresentationStateValue(AnimRuntime, NodeKey, Property, AnimRuntime.GetValue(NodeKey, Property, Target));
	LastTarget = Target;
	return ResolveUiAnimValue(AnimRuntime, NodeKey, Property, Target, DurationSec, Easing);
}

static constexpr int NAMEPLATE_FREE_MOVE_OFFSET_MIN = -300;
static constexpr int NAMEPLATE_FREE_MOVE_OFFSET_MAX = 300;
// 吸附半径只够到「确实想吸住」的落点：12px 会让候选连成一片，拖到哪都像被粘住。
static constexpr float NAMEPLATE_FREE_MOVE_SNAP_DISTANCE = 6.0f;
static constexpr float NAMEPLATE_PREVIEW_AREA_MARGIN = 10.0f;
static constexpr float NAMEPLATE_PREVIEW_FRAME_INSET = 3.0f;
static constexpr float NAMEPLATE_PREVIEW_TEE_SIZE = 64.0f;

static bool NameplateFreeMoveEnabled()
{
	return g_Config.m_QmNameplateFreeMove != 0 || g_Config.m_QmNameplateFreeMoveX != 0 || g_Config.m_QmNameplateFreeMoveY != 0;
}

static constexpr ColorRGBA s_OutlineColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f);

static ColorRGBA HookStrongWeakColor(EHookStrongWeakState State, float Alpha)
{
	static thread_local CQmNameplateEffectColor s_Strong, s_Weak;
	switch(State)
	{
	case EHookStrongWeakState::STRONG:
		return s_Strong.Resolve(g_Config.m_QmNameplateStrongHookColor).WithAlpha(Alpha);
	case EHookStrongWeakState::WEAK:
		return s_Weak.Resolve(g_Config.m_QmNameplateWeakHookColor).WithAlpha(Alpha);
	case EHookStrongWeakState::NEUTRAL:
		return ColorRGBA(1.0f, 1.0f, 1.0f, Alpha);
	}
	return ColorRGBA(1.0f, 1.0f, 1.0f, Alpha);
}

// 一个视口共用描边、辉光和动画时钟。文字底色、描边对比色与透明度在各部件提交时确定。
static SQmTextEffectRenderStyle BuildQmNameplateTextStyle(CGameClient &This, int MaxDraws = QM_TEXT_EFFECT_DRAWS_UNLIMITED)
{
	SQmTextEffectRenderStyle Style;
	Style.m_Effects = g_Config.m_QmNameplateTextEffectsEnabled ? (g_Config.m_QmNameplateTextEffects & ~QM_TEXT_EFFECT_GRADIENT) : 0;
	if(Style.m_Effects == 0)
		return Style;

	if(Style.m_Effects & QM_TEXT_EFFECT_BORDER)
	{
		static thread_local CQmNameplateEffectColor s_BorderColor;
		Style.m_BorderColor = s_BorderColor.Resolve(g_Config.m_QmNameplateTextBorderColor);
		Style.m_BorderRange = (float)std::clamp(g_Config.m_QmNameplateTextBorderRange, 1, 4);
	}
	if(Style.m_Effects & QM_TEXT_EFFECT_GLOW)
	{
		static thread_local CQmNameplateEffectColor s_GlowColor;
		Style.m_GlowColor = s_GlowColor.Resolve(g_Config.m_QmNameplateTextGlowColor);
		Style.m_GlowRange = (float)std::clamp(g_Config.m_QmNameplateTextGlowRange, 1, 12);
	}
	if(Style.m_Effects & QM_TEXT_EFFECT_RAINBOW)
		Style.m_Time = This.Client()->GlobalTime();
	Style.m_MaxEffectDraws = MaxDraws;
	return Style;
}

static int CountUtf8Chars(const char *pText)
{
	int NumChars = 0;
	const char *pCurrent = pText;
	while(str_utf8_decode(&pCurrent) > 0)
		++NumChars;
	return NumChars;
}

static ColorRGBA LerpColor(const ColorRGBA &From, const ColorRGBA &To, float Amount)
{
	Amount = std::clamp(Amount, 0.0f, 1.0f);
	return ColorRGBA(
		From.r + (To.r - From.r) * Amount,
		From.g + (To.g - From.g) * Amount,
		From.b + (To.b - From.b) * Amount,
		From.a + (To.a - From.a) * Amount);
}

static void AddNameplateGradientSplits(CTextCursor &Cursor, const char *pText, const SQmNameplateGradient &Gradient)
{
	if(!Gradient.m_Enabled)
		return;
	const int NumChars = CountUtf8Chars(pText);
	if(NumChars <= 1)
		return;

	const ColorRGBA TargetColor = color_cast<ColorRGBA>(ColorHSLA(Gradient.m_Target, true)).WithAlpha(1.0f);
	const int StartChar = Cursor.m_CharCount;
	const float Denominator = (float)(NumChars - 1);
	Cursor.m_vColorSplits.reserve(Cursor.m_vColorSplits.size() + NumChars);

	// 分色按字符序号写入，上面的解码已确定有效前缀长度。
	for(int CharIndex = 0; CharIndex < NumChars; ++CharIndex)
	{
		const float Amount = (float)CharIndex / Denominator;
		Cursor.m_vColorSplits.emplace_back(StartChar + CharIndex, 1, LerpColor(Gradient.m_Base, TargetColor, Amount));
	}
}

static bool NameplatePointInFrame(vec2 Position, vec2 FrameMin, vec2 FrameMax)
{
	return Position.x >= FrameMin.x &&
	       Position.x <= FrameMax.x &&
	       Position.y >= FrameMin.y &&
	       Position.y <= FrameMax.y;
}

// 联动开启时本体与分身共用一组偏移；关闭后分身改用 qm_nameplate_dummy_*。
static bool NameplateDummyOffsetsActive(bool Dummy)
{
	return Dummy && !g_Config.m_QmNameplateOffsetsLinked;
}

static int *NameplateCoreRowOffsetX(ENameplateCoreRow Row, bool Dummy)
{
	const bool UseDummy = NameplateDummyOffsetsActive(Dummy);
	switch(Row)
	{
	case ENameplateCoreRow::NAME:
		return UseDummy ? &g_Config.m_QmNameplateDummyNameOffsetX : &g_Config.m_QmNameplateNameOffsetX;
	case ENameplateCoreRow::TITLE:
		return UseDummy ? &g_Config.m_QmNameplateDummyTitleOffsetX : &g_Config.m_QmNameplateTitleOffsetX;
	case ENameplateCoreRow::CLAN:
		return UseDummy ? &g_Config.m_QmNameplateDummyClanOffsetX : &g_Config.m_QmNameplateClanOffsetX;
	case ENameplateCoreRow::HOOK:
		return UseDummy ? &g_Config.m_QmNameplateDummyHookOffsetX : &g_Config.m_QmNameplateHookOffsetX;
	case ENameplateCoreRow::COORDS:
		return UseDummy ? &g_Config.m_QmNameplateDummyCoordsOffsetX : &g_Config.m_QmNameplateCoordsOffsetX;
	case ENameplateCoreRow::KEYS_LEFT:
		return UseDummy ? &g_Config.m_QmNameplateDummyKeysLeftOffsetX : &g_Config.m_QmNameplateKeysLeftOffsetX;
	case ENameplateCoreRow::KEYS_UP:
		return UseDummy ? &g_Config.m_QmNameplateDummyKeysUpOffsetX : &g_Config.m_QmNameplateKeysUpOffsetX;
	case ENameplateCoreRow::KEYS_RIGHT:
		return UseDummy ? &g_Config.m_QmNameplateDummyKeysRightOffsetX : &g_Config.m_QmNameplateKeysRightOffsetX;
	case ENameplateCoreRow::WATER_HAMMER:
		return UseDummy ? &g_Config.m_QmNameplateDummyWaterHammerOffsetX : &g_Config.m_QmNameplateWaterHammerOffsetX;
	case ENameplateCoreRow::WATER_HOOK:
		return UseDummy ? &g_Config.m_QmNameplateDummyWaterHookOffsetX : &g_Config.m_QmNameplateWaterHookOffsetX;
	case ENameplateCoreRow::NUM_ROWS:
		break;
	}
	return nullptr;
}

static int *NameplateCoreRowOffsetY(ENameplateCoreRow Row, bool Dummy)
{
	const bool UseDummy = NameplateDummyOffsetsActive(Dummy);
	switch(Row)
	{
	case ENameplateCoreRow::NAME:
		return UseDummy ? &g_Config.m_QmNameplateDummyNameOffsetY : &g_Config.m_QmNameplateNameOffsetY;
	case ENameplateCoreRow::TITLE:
		return UseDummy ? &g_Config.m_QmNameplateDummyTitleOffsetY : &g_Config.m_QmNameplateTitleOffsetY;
	case ENameplateCoreRow::CLAN:
		return UseDummy ? &g_Config.m_QmNameplateDummyClanOffsetY : &g_Config.m_QmNameplateClanOffsetY;
	case ENameplateCoreRow::HOOK:
		return UseDummy ? &g_Config.m_QmNameplateDummyHookOffsetY : &g_Config.m_QmNameplateHookOffsetY;
	case ENameplateCoreRow::COORDS:
		return UseDummy ? &g_Config.m_QmNameplateDummyCoordsOffsetY : &g_Config.m_QmNameplateCoordsOffsetY;
	case ENameplateCoreRow::KEYS_LEFT:
		return UseDummy ? &g_Config.m_QmNameplateDummyKeysLeftOffsetY : &g_Config.m_QmNameplateKeysLeftOffsetY;
	case ENameplateCoreRow::KEYS_UP:
		return UseDummy ? &g_Config.m_QmNameplateDummyKeysUpOffsetY : &g_Config.m_QmNameplateKeysUpOffsetY;
	case ENameplateCoreRow::KEYS_RIGHT:
		return UseDummy ? &g_Config.m_QmNameplateDummyKeysRightOffsetY : &g_Config.m_QmNameplateKeysRightOffsetY;
	case ENameplateCoreRow::WATER_HAMMER:
		return UseDummy ? &g_Config.m_QmNameplateDummyWaterHammerOffsetY : &g_Config.m_QmNameplateWaterHammerOffsetY;
	case ENameplateCoreRow::WATER_HOOK:
		return UseDummy ? &g_Config.m_QmNameplateDummyWaterHookOffsetY : &g_Config.m_QmNameplateWaterHookOffsetY;
	case ENameplateCoreRow::NUM_ROWS:
		break;
	}
	return nullptr;
}

static TNameplateRowOffsets NameplateCoreRowOffsets(bool Dummy)
{
	TNameplateRowOffsets aOffsets{};
	if(NameplateFreeMoveEnabled())
	{
		for(const auto Row : s_aDefaultNameplateCoreRowsTopToBottom)
		{
			const int *pOffsetX = NameplateCoreRowOffsetX(Row, Dummy);
			const int *pOffsetY = NameplateCoreRowOffsetY(Row, Dummy);
			aOffsets[static_cast<size_t>(Row)] = vec2(pOffsetX ? (float)*pOffsetX : 0.0f, pOffsetY ? (float)*pOffsetY : 0.0f);
		}
	}
	return aOffsets;
}

struct SNameplateCoreRowRect
{
	ENameplateCoreRow m_Row = ENameplateCoreRow::NUM_ROWS;
	vec2 m_Min = vec2(0.0f, 0.0f);
	vec2 m_Max = vec2(0.0f, 0.0f);
	bool m_Visible = false;
};

class CNamePlateData
{
public:
	bool m_Dummy = false; // 本机分身：分离偏移时使用 qm_nameplate_dummy_* 一组
	bool m_InGame;
	bool m_Virtual = false; // 影子查看模式等虚拟名牌：不读取真实客户端/好友/战队数据
	bool m_HideIdentity = false;
	bool m_HideSkin = false;
	float m_BakeDensity = 0.0f;
	uint64_t m_DensityRevision = 0;
	STextContainerLayout m_Layout;
	ColorRGBA m_Color;
	bool m_ShowName;
	bool m_UseTextEffects;
	float m_EffectPadding = 0.f;
	const char *m_pName = "";
	bool m_ShowFriendMark;
	char m_aQmTitle[QM_TITLE_TEXT_SIZE] = "";
	SQmTitleAppearance m_TitleAppearance;
	bool m_DeveloperBadge = false;
	bool m_ShowClientId;
	int m_ClientId;
	float m_FontSizeClientId;
	bool m_ClientIdSeparateLine;
	float m_FontSize;
	bool m_ShowClan;
	const char *m_pClan = "";
	float m_FontSizeClan;
	bool m_ShowCoordX;
	bool m_ShowCoordY;
	bool m_ShowCoords;
	bool m_ShowSpeedupReverseGo = false;
	qm_speedup_reverse_hint::EState m_SpeedupReverseState = qm_speedup_reverse_hint::EState::FAIL;
	bool m_CoordXAlignHint;
	bool m_CoordXAlignHintStrict;
	bool m_CoordXAligned;
	ColorRGBA m_CoordXAlignColor;
	vec2 m_Coords;
	float m_FontSizeCoords;
	bool m_ShowDirection;
	bool m_DirLeft;
	bool m_DirJump;
	bool m_DirRight;
	float m_FontSizeDirection;
	SQmWaterHeldState m_WaterIcons;
	float m_HookStrongWeakRowHeight;
	bool m_ShowHookStrongWeak;
	EHookStrongWeakState m_HookStrongWeakState;
	bool m_ShowHookStrongWeakId;
	int m_HookStrongWeakId;
	float m_FontSizeHookStrongWeak;
};

// 游戏内姓名和战队直接借用显示缓存，预览在本次调用内独立处理用户输入。
struct SNameplatePreviewData : CNamePlateData
{
	char m_aName[std::max<size_t>(MAX_NAME_LENGTH, protocol7::MAX_NAME_ARRAY_SIZE)]{};
	char m_aClan[std::max<size_t>(MAX_CLAN_LENGTH, protocol7::MAX_CLAN_ARRAY_SIZE)]{};

	SNameplatePreviewData() : CNamePlateData{}
	{
		m_pName = m_aName;
		m_pClan = m_aClan;
	}
	SNameplatePreviewData(const SNameplatePreviewData &) = delete;
	SNameplatePreviewData &operator=(const SNameplatePreviewData &) = delete;
};

static void SetNameplateTitle(CGameClient &This, CNamePlateData &Data, int ClientId)
{
	// 先测量完整头衔，绘制时再按隐私状态隐藏并保留占位。
	if(!Data.m_ShowName || !g_Config.m_QmShowNameplateTitle || !This.m_QmClient.ShouldShowPlayerTitle(ClientId))
		return;
	str_copy(Data.m_aQmTitle, This.m_QmClient.PlayerTitle(ClientId, true));
	if(Data.m_aQmTitle[0])
		Data.m_TitleAppearance = This.m_QmClient.PlayerTitleAppearance(ClientId, true);
	else
		Data.m_DeveloperBadge = QmUseDeveloperBadgeFallback(Data.m_aQmTitle,
			This.m_QmClient.PlayerHasDeveloperBadge(ClientId, true), This.m_QmClient.DeveloperBadge().Available());
}

static ColorRGBA NameplateTextColor(const CGameClient &This, int ClientId)
{
	ColorRGBA Color(1.0f, 1.0f, 1.0f);
	if(!g_Config.m_ClNamePlatesTeamcolors || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return Color;
	if(This.IsTeamPlay())
	{
		if(This.m_aClients[ClientId].m_Team == TEAM_RED)
			Color = ColorRGBA(1.0f, 0.5f, 0.5f);
		else if(This.m_aClients[ClientId].m_Team == TEAM_BLUE)
			Color = ColorRGBA(0.7f, 0.7f, 1.0f);
	}
	else
	{
		const int Team = This.m_Teams.Team(ClientId);
		if(Team)
			Color = This.GetDDTeamColor(Team, 0.75f);
	}
	return Color;
}

// Part Types

static constexpr float DEFAULT_PADDING = 5.0f;

// 一个相机档位的有限采样余量，实际停点作为密度锚点，支持中途反向缩放。
static const float QM_NAMEPLATE_BAKE_DENSITY_LOG_GRID = std::log(1.0f / CCamera::ZOOM_STEP);

// 名牌按布局顺序遍历。跨行相邻的方向键、卡锤卡钩和强弱钩可以一起提交，
// 遇到文字、徽章和其他独立绘制的部件时先提交此前的图标。
class CNamePlateDraw
{
	CGameClient &m_Client;
	const SNameplateMetrics *m_pMetrics;
	std::array<IGraphics::SSpriteRect, 6> m_aIcons;
	size_t m_Count = 0;

public:
	CNamePlateDraw(CGameClient &Client, const SNameplateMetrics *pMetrics) :
		m_Client(Client), m_pMetrics(pMetrics) {}

	bool Outside(const CQmNameplateTextBounds &Bounds, vec2 Origin, bool Effects) const
	{
		return m_pMetrics && Bounds.Outside(m_pMetrics->m_Viewport, Origin, Effects ? m_pMetrics->m_EffectPadding : 0.f);
	}

	SQmTextEffectRenderStyle TextStyle(bool Effects) const
	{
		if(!Effects)
			return {};
		return m_pMetrics ? m_pMetrics->m_EffectStyle : BuildQmNameplateTextStyle(m_Client);
	}

	void Icon(const IGraphics::SSpriteRect &Rect)
	{
		m_aIcons[m_Count++] = Rect;
		if(m_Count == m_aIcons.size())
			FlushIcons();
	}

	CGameClient &FlushIcons()
	{
		if(m_Count != 0)
		{
			m_Client.Graphics()->RenderSpriteRects({m_aIcons.data(), m_Count});
			m_Client.Graphics()->QuadsSetRotation(0.f);
			m_Count = 0;
		}
		return m_Client;
	}
};

using TNameplateTextContext = CQmNameplateTextContext<ITextRender, IGraphics>;

class CNamePlatePart : public CQmNameplatePartLayout
{
protected:
	bool m_UsingDensityFallback = false;
	CNamePlatePart(CGameClient &This) :
		CQmNameplatePartLayout(vec2(DEFAULT_PADDING, DEFAULT_PADDING)) {}

public:
	virtual void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) {}
	virtual void Reset(CGameClient &This) {}
	virtual void Cleanup(CGameClient &This, uint64_t AtlasRevision) {}
	bool UsingDensityFallback() const { return m_UsingDensityFallback; }
	virtual int TextRebuildCost() const { return 0; }
	virtual void Render(CNamePlateDraw &Draw, vec2 Pos) const {}
	CNamePlatePart() = delete;
	virtual ~CNamePlatePart() = default;
};

class CNamePlatePartText : public CNamePlatePart
{
protected:
	STextContainerIndex m_TextContainerIndex;
	// 空文字也可能渲染出无效容器，故「是否已算过」必须用显式标志记录，
	// 不能拿容器是否存在来推断（否则空文字部件每帧重跑整条文字更新路径）。
	CQmNameplateTextCache m_TextCache;
	CQmNameplateTextBuild m_TextBuild;
	CQmNameplateTextBounds m_Bounds;
	STextContainerLayout m_BakedLayout;
	std::optional<EFontPreset> m_Preset;
	vec2 m_RenderSize = vec2(0.0f, 0.0f);
	uint64_t m_BakedDensityRevision = 0;
	virtual bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) = 0;
	virtual void UpdateText(CGameClient &This, const CNamePlateData &Data) = 0;
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	bool m_UseTextEffects = false;
	bool m_ReuseTextContainer = false;
	virtual ColorRGBA GetRenderTextColor() const { return m_Color; }
	virtual ColorRGBA GetRenderOutlineColor(const ColorRGBA &) const { return s_OutlineColor; }
	// 标准文字的边界随实际网格一起更新，密度候选失败时仍使用原网格的边界。
	void BuildText(ITextRender &Text, CTextCursor &Cursor, const char *pText)
	{
		const unsigned Flags = Text.GetRenderFlags();
		Cursor.m_CalculateVisualBoundingBox = (Flags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) != 0;
		QmUpdateNameplateTextContainer(&Text, m_TextContainerIndex, &Cursor, pText);
		if(m_TextContainerIndex.Valid())
			m_Bounds.Capture(Cursor, Flags);
	}

	CNamePlatePartText(CGameClient &This, std::optional<EFontPreset> Preset = std::nullopt) :
		CNamePlatePart(This), m_Preset(Preset)
	{
		Reset(This);
	}

public:
	void Cleanup(CGameClient &This, uint64_t AtlasRevision) override
	{
		m_TextBuild.Cleanup(*This.TextRender());
		// 字体或字重设置可能清空字体图集：旧索引仍有效，但 UV 已指向其他字形。
		// 图集代际变化先释放旧容器；单纯密度换代则在下面完成候选容器交换。
		if(m_TextCache.ResourcesChanged(AtlasRevision))
			Reset(This);
	}
	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &Context) override
	try
	{
		// 进入活跃表即表示需要文字。空容器、无效坐标等仍由部件独立处理。
		m_Visible = true;
		const bool TextDataChanged = UpdateNeeded(This, Data);
		const float BakeDensity = Data.m_BakeDensity;
		const bool DensityChanged = m_BakedDensityRevision != Data.m_DensityRevision;
		auto Layout = Data.m_Layout;
		if(m_Preset)
			Layout.m_FontPreset = *m_Preset;
		const bool LayoutChanged = m_BakedLayout != Layout;
		const bool NeedsTextUpdate = TextDataChanged || DensityChanged || LayoutChanged;
		// 以显式「已算过」标志判断是否需要更新，而不是容器是否存在：
		// 空文字会渲染出无效容器，用 Valid() 判断会让该部件每帧重跑下面的整条更新路径。
		if(!m_TextCache.NeedsUpdate(m_Visible, NeedsTextUpdate))
		{
			if(!m_Visible || !m_TextContainerIndex.Valid())
			{
				m_Visible = false;
				return;
			}
			const float EffectPadding = m_UseTextEffects ? Data.m_EffectPadding : 0.0f;
			m_Size = m_RenderSize + vec2(EffectPadding * 2.0f, EffectPadding * 2.0f);
			return;
		}

		// 切到整块名牌共同选定的烘焙密度，保留有限采样余量，
		// 且同帧所有部件使用同一密度，布局不会因各部件重建时机不同而互相错位。
		// 密度换代时先在旧容器旁边创建候选容器，成功后再交换，避免玩家看到空帧。
		const bool KeepPreviousContainer = DensityChanged && m_TextContainerIndex.Valid();
		Context.Apply(Layout.m_RenderFlags, [&] { This.Graphics()->MapScreenToGameInterface(This.m_Camera.m_Center.x, This.m_Camera.m_Center.y, 1.0f / BakeDensity); });
		// 软重建沿用旧容器的标志，像素对齐或字体环境变化时必须换新容器。
		bool Reuse = m_ReuseTextContainer && !LayoutChanged;
		const bool Completed = m_TextBuild.Run(*This.TextRender(), m_TextContainerIndex, Reuse, KeepPreviousContainer, m_TextCache, [&] {
			if(m_Preset)
				QmWithNameplateFontPreset(*This.TextRender(), *m_Preset, [&] { UpdateText(This, Data); });
			else
				UpdateText(This, Data);
		});
		m_UsingDensityFallback = !Completed;
		if(!Completed)
			return;
		m_BakedLayout = Layout;

		if(!m_TextContainerIndex.Valid())
		{
			// 本次已尝试并得到「无容器」这一有效结果，同样要记入缓存，
			// 否则下一帧仍会被判为待更新，退化成逐帧重建。
			m_TextCache.OnUpdate(This.TextRender()->GlyphAtlasRevision());
			m_Visible = false;
			m_BakedDensityRevision = Data.m_DensityRevision;
			return;
		}

		const STextBoundingBox Container = This.TextRender()->GetBoundingBoxTextContainer(m_TextContainerIndex);
		m_RenderSize = vec2(Container.m_W, Container.m_H);
		const float EffectPadding = m_UseTextEffects ? Data.m_EffectPadding : 0.0f;
		m_Size = m_RenderSize + vec2(EffectPadding * 2.0f, EffectPadding * 2.0f);
		// 测量和尺寸也成功后才发布本部件的密度与缓存代际。
		m_BakedDensityRevision = Data.m_DensityRevision;
		m_TextCache.OnUpdate(This.TextRender()->GlyphAtlasRevision());
	}
	catch(...)
	{
		// UpdateText可能已改写子类字段；即使下帧内容相同也必须重试。
		m_TextCache.Reset();
		throw;
	}
	int TextRebuildCost() const override { return m_Visible && m_TextContainerIndex.Valid() ? 1 : 0; }
	void Reset(CGameClient &This) override
	{
		m_TextBuild.Reset(*This.TextRender(), m_TextContainerIndex);
		m_TextCache.Reset();
		m_BakedDensityRevision = 0;
		m_UsingDensityFallback = false;
	}
	void Render(CNamePlateDraw &Draw, vec2 Pos) const override
	{
		const vec2 Origin = Pos - m_RenderSize / 2.0f;
		if(!m_TextContainerIndex.Valid() || Draw.Outside(m_Bounds, Origin, m_UseTextEffects))
			return;

		CGameClient &This = Draw.FlushIcons();
		auto Style = Draw.TextStyle(m_UseTextEffects);
		Style.m_TextColor = GetRenderTextColor();
		Style.m_OutlineColor = GetRenderOutlineColor(Style.m_TextColor);
		This.RenderTools()->RenderTextContainerWithEffects(m_TextContainerIndex, Style, Origin.x, Origin.y);
	}
};

class CNamePlatePartIcon : public CNamePlatePart
{
protected:
	IGraphics::CTextureHandle m_Texture;
	vec4 m_Uv = vec4(0.f, 0.f, 1.f, 1.f);
	float m_Rotation = 0.0f;
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	CNamePlatePartIcon(CGameClient &This) :
		CNamePlatePart(This) {}

public:
	void Render(CNamePlateDraw &Draw, vec2 Pos) const override
	{
		Draw.Icon({m_Texture, Pos - Size() * 0.5f, Size(), m_Color, m_Rotation, m_Uv, true});
	}
};

// Part Definitions

enum Direction
{
	DIRECTION_LEFT,
	DIRECTION_UP,
	DIRECTION_RIGHT
};

class CNamePlatePartDirection : public CNamePlatePartIcon
{
private:
	int m_Direction;

public:
	CNamePlatePartDirection(CGameClient &This, Direction Dir) :
		CNamePlatePartIcon(This)
	{
		m_ReserveBubbleTop = true;
		m_Texture = g_pData->m_aImages[IMAGE_ARROW].m_Id;
		m_Direction = Dir;
		switch(m_Direction)
		{
		case DIRECTION_LEFT:
			m_Rotation = pi;
			break;
		case DIRECTION_UP:
			m_Rotation = pi / -2.0f;
			break;
		case DIRECTION_RIGHT:
			m_Rotation = 0.0f;
			break;
		}
	}
	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_Texture = g_pData->m_aImages[IMAGE_ARROW].m_Id;
		m_ShiftOnInvis = true; // Only shift (horizontally) the other parts if directions as a whole is visible
		m_Size = vec2(Data.m_FontSizeDirection, Data.m_FontSizeDirection);
		// 高亮方块与强弱钩同尺寸（图标 + 5px 留白），相邻键位拼起来时边框正好相接。
		const float BlockSide = Data.m_FontSizeHookStrongWeak + DEFAULT_PADDING;
		m_Padding = vec2(std::max(0.0f, (BlockSide - m_Size.x) * 0.5f), std::max(0.0f, (BlockSide - m_Size.y) * 0.5f));
		switch(m_Direction)
		{
		case DIRECTION_LEFT:
			m_Visible = Data.m_DirLeft;
			break;
		case DIRECTION_UP:
			m_Visible = Data.m_DirJump;
			break;
		case DIRECTION_RIGHT:
			m_Visible = Data.m_DirRight;
			break;
		}
		m_Color.a = Data.m_Color.a;
	}
};

class CNamePlatePartWaterInput : public CNamePlatePartIcon
{
	bool m_Hammer;

public:
	CNamePlatePartWaterInput(CGameClient &This, bool Hammer) :
		CNamePlatePartIcon(This), m_Hammer(Hammer) {}

	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_Texture = g_pData->m_aImages[m_Hammer ? IMAGE_QM_WATER_HAMMER : IMAGE_QM_WATER_HOOK].m_Id;
		m_Visible = m_Texture.IsValid();
		m_Size = vec2(Data.m_FontSizeDirection, Data.m_FontSizeDirection);
		// 高亮方块与强弱钩同尺寸（图标 + 5px 留白），相邻键位拼起来时边框正好相接。
		const float BlockSide = Data.m_FontSizeHookStrongWeak + DEFAULT_PADDING;
		m_Padding = vec2(std::max(0.0f, (BlockSide - m_Size.x) * 0.5f), std::max(0.0f, (BlockSide - m_Size.y) * 0.5f));
		static thread_local CQmNameplateEffectColor s_Hammer, s_Hook;
		m_Color = (m_Hammer ? s_Hammer.Resolve(g_Config.m_QmWaterHammerColor) : s_Hook.Resolve(g_Config.m_QmWaterHookColor)).WithAlpha(Data.m_Color.a);
	}
};

class CNamePlatePartClientId : public CNamePlatePartText
{
private:
	int m_ClientId = -1;
	static_assert(MAX_CLIENTS <= 999, "Make this buffer bigger");
	char m_aText[5] = "";
	float m_FontSize = -INFINITY;
	bool m_ClientIdSeparateLine = false;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_HiddenForPrivacy = Data.m_HideIdentity;
		m_Color = Data.m_Color;
		return m_FontSize != Data.m_FontSizeClientId || m_ClientId != Data.m_ClientId;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClientId;
		m_ClientId = Data.m_ClientId;
		if(m_ClientIdSeparateLine)
			str_format(m_aText, sizeof(m_aText), "%d", m_ClientId);
		else
			str_format(m_aText, sizeof(m_aText), "%d:", m_ClientId);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, m_aText);
	}

public:
	CNamePlatePartClientId(CGameClient &This, bool ClientIdSeparateLine) :
		CNamePlatePartText(This)
	{
		m_ClientIdSeparateLine = ClientIdSeparateLine;
	}
};

class CNamePlatePartFriendMark : public CNamePlatePartText
{
private:
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Color = ColorRGBA(1.0f, 0.0f, 0.0f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSize;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSize;
		CTextCursor Cursor;
		// 好友爱心：图标字体没有实心爱心，改用默认字体回退的 U+2665（见 friend_heart_icon.h）。
		// 字形在创建文本容器时就被解析，所以预设必须在 CreateOrAppendTextContainer 之前切换。
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, QM_FRIEND_HEART_ICON);
	}

public:
	CNamePlatePartFriendMark(CGameClient &This) :
		CNamePlatePartText(This, EFontPreset::DEFAULT_FONT)
	{
		m_Color = ColorRGBA(1.0f, 0.0f, 0.0f);
	}
};

class CNamePlatePartDeveloperBadge : public CNamePlatePart
{
	float m_Alpha = 1.0f;

public:
	explicit CNamePlatePartDeveloperBadge(CGameClient &This) :
		CNamePlatePart(This) {}

	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_HiddenForPrivacy = Data.m_HideIdentity;
		const float Height = QmNameplateTitleHeight(Data.m_FontSize, g_Config.m_QmNameplateTitleScale);
		m_Size = vec2(QmDeveloperNameplateBadge(vec2(0.0f, 0.0f), Height).w, Height);
		m_Alpha = Data.m_Color.a;
	}

	void Render(CNamePlateDraw &Draw, vec2 Pos) const override
	{
		CGameClient &This = Draw.FlushIcons();
		This.m_QmClient.DeveloperBadge().Render(This.Graphics(),
			QmDeveloperNameplateBadge(Pos, m_Size.y), m_Alpha, This.m_QmClient.TitleAnimationTime());
	}
};

class CNamePlatePartTitleSpace final : public CNamePlatePart
{
public:
	explicit CNamePlatePartTitleSpace(CGameClient &This) :
		CNamePlatePart(This)
	{
		m_Visible = false;
		m_ReserveLineHeight = true;
	}

	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_Size = QmNameplateTitleSlot(Data.m_FontSize, g_Config.m_QmNameplateTitleScale, g_Config.m_QmTitleTextWave != 0, 0.0f);
	}
};

class CNamePlatePartTitle : public CNamePlatePartText
{
	char m_aText[QM_TITLE_TEXT_SIZE] = "";
	std::string m_DisplayText;
	CQmTitleTextRun m_TextRun;
	CUIRect m_TextVisualBounds{};
	float m_FontSize = -INFINITY;
	float m_Alpha = 1.0f;
	SQmTitleAppearance m_Appearance;
	double m_AnimationTime = 0.0;
	int m_TextFrame = -1;
	bool m_Wave = false;
	uint32_t m_SweepSeed = 0;

	static float LabelFontSize(const CNamePlateData &Data)
	{
		const float Height = QmNameplateTitleHeight(Data.m_FontSize, g_Config.m_QmNameplateTitleScale);
		return Data.m_TitleAppearance.m_BackdropEnabled ? QmTitleBadgeLabelFontSize(Height) : Height;
	}

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_HiddenForPrivacy = Data.m_HideIdentity;
		m_Alpha = Data.m_Color.a;
		const auto &Appearance = Data.m_TitleAppearance;
		const bool Animate = !m_HiddenForPrivacy && QmTitleOpacity(Appearance, m_Alpha) > 0.0f;
		const bool Wave = Animate && g_Config.m_QmTitleTextWave != 0;
		m_AnimationTime = Animate ? This.m_QmClient.TitleAnimationTime() : 0.0;
		const int Frame = Animate ? QmTitleTextFrame(Appearance, Wave, m_AnimationTime) : -1;
		const auto Previous = QmNameplateTitleTextAppearance(m_Appearance);
		const auto Current = QmNameplateTitleTextAppearance(Appearance);
		const bool TextChanged = str_comp(m_aText, Data.m_aQmTitle) != 0 || Previous.m_TextBrackets != Current.m_TextBrackets;
		if(TextChanged)
		{
			std::string DisplayText = QmTitleDisplayText(Data.m_aQmTitle, Appearance);
			str_copy(m_aText, Data.m_aQmTitle);
			m_DisplayText.swap(DisplayText);
		}
		const bool SameFontSize = m_FontSize == LabelFontSize(Data);
		const bool Changed = TextChanged || !SameFontSize || m_TextFrame != Frame || m_Wave != Wave || Previous != Current;
		m_Appearance = Appearance;
		m_TextFrame = Frame;
		m_Wave = Wave;
		m_SweepSeed = Data.m_InGame ? static_cast<uint32_t>(Data.m_ClientId + 1) : 0;
		m_ReuseTextContainer = m_TextContainerIndex.Valid() && SameFontSize;
		return Changed;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = LabelFontSize(Data);
		CQmNameplateStyledCursor Storage;
		CTextCursor &Cursor = Storage.Get();
		Cursor.m_FontSize = m_FontSize;
		Cursor.m_CalculateVisualBoundingBox = true;
		Cursor.m_ReuseAnimatedLayout = m_TextFrame >= 0;
		m_TextRun.Apply(Cursor, m_DisplayText.c_str(), QmNameplateTitleTextAppearance(m_Appearance), m_Wave, std::max(0, m_TextFrame) / static_cast<double>(QM_TITLE_TEXT_WAVE_FPS));
		QmWithNameplateTextColor(*This.TextRender(), ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), [&] {
			QmUpdateNameplateTextContainer(This.TextRender(), m_TextContainerIndex, &Cursor, m_DisplayText.c_str());
		});
		m_TextVisualBounds = QmTitleBadgeVisualBounds(Cursor);
	}

public:
	explicit CNamePlatePartTitle(CGameClient &This) :
		CNamePlatePartText(This) {}

	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &Context) override
	{
		CNamePlatePartText::Update(This, Data, Context);
		m_ReserveLineHeight = QmReserveNameplateTitleRow(Data.m_ShowName, g_Config.m_QmShowNameplateTitle != 0, NameplateFreeMoveEnabled());
		m_Size = QmNameplateTitleSlot(Data.m_FontSize, g_Config.m_QmNameplateTitleScale,
			g_Config.m_QmTitleTextWave != 0, m_Visible ? BadgeSize().x : 0.0f);
	}

	void Render(CNamePlateDraw &Draw, vec2 Pos) const override
	{
		CGameClient &This = Draw.FlushIcons();
		if(!m_TextContainerIndex.Valid() || QmTitleOpacity(m_Appearance, m_Alpha) <= 0.0f)
			return;
		const vec2 Size = BadgeSize();
		const CUIRect Rect{Pos.x - Size.x * 0.5f, Pos.y - Size.y * 0.5f, Size.x, Size.y};
		const double Time = m_AnimationTime;
		const auto &Badge = This.m_QmClient.TitleBadge();
		Badge.RenderSurface(This.Graphics(), Rect, m_Appearance, m_Alpha, Time);
		QmRenderTitleText(*This.TextRender(), m_TextContainerIndex, Rect, m_TextVisualBounds, m_Appearance, m_Alpha);
		Badge.RenderSweepOverlay(This.Graphics(), Rect, m_Appearance, m_Alpha, Time, m_SweepSeed);
	}

private:
	vec2 BadgeSize() const
	{
		return m_Appearance.m_BackdropEnabled ? QmTitleBadgeSize(m_TextVisualBounds.w, m_FontSize, m_Appearance.m_ShowLogo) :
							vec2(m_TextVisualBounds.w, m_FontSize);
	}
};

// 姓名和战队共享渐变烘焙、测量和提交逻辑，各自保留原有字符容量、隐私规则及战队颜色优先级。
template<ENameplatePart Part>
class CNamePlatePartIdentity final : public CNamePlatePartText
{
	static_assert(Part == ENameplatePart::NAME || Part == ENameplatePart::CLAN);
	static constexpr bool CLAN = Part == ENameplatePart::CLAN;
	static constexpr size_t CAPACITY = CLAN ? std::max<size_t>(MAX_CLAN_LENGTH, protocol7::MAX_CLAN_ARRAY_SIZE) :
						  std::max<size_t>(MAX_NAME_LENGTH, protocol7::MAX_NAME_ARRAY_SIZE);
	char m_aText[CAPACITY] = "";
	float m_FontSize = -INFINITY;
	SQmNameplateGradient m_Gradient;

protected:
	ColorRGBA GetRenderTextColor() const override
	{
		return m_Gradient.m_Enabled ? ColorRGBA(1.f, 1.f, 1.f, m_Color.a) : m_Color;
	}

	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_HiddenForPrivacy = CLAN && Data.m_HideIdentity;
		m_Color = Data.m_Color;
		m_UseTextEffects = Data.m_UseTextEffects;
		if(!Data.m_Virtual && (CLAN || g_Config.m_QmWarList))
		{
			const auto &War = This.m_WarList.GetWarData(Data.m_ClientId);
			if(!CLAN && War.m_WarName)
				m_Color = This.m_WarList.GetNameplateColor(Data.m_ClientId).WithAlpha(Data.m_Color.a);
			else if(War.m_WarClan)
				m_Color = This.m_WarList.GetClanColor(Data.m_ClientId).WithAlpha(Data.m_Color.a);
		}

		const bool GradientEnabled = m_UseTextEffects && (g_Config.m_QmNameplateTextEffects & QM_TEXT_EFFECT_GRADIENT) != 0;
		const auto Gradient = SQmNameplateGradient::From(GradientEnabled, m_Color, g_Config.m_QmNameplateTextGradientColor);
		const char *pText = CLAN ? (Data.m_pClan[0] ? Data.m_pClan : " ") : Data.m_pName;
		const float Size = CLAN ? Data.m_FontSizeClan : Data.m_FontSize;
		const bool TextChanged = str_comp(m_aText, pText) != 0;
		const bool Changed = TextChanged || m_FontSize != Size || m_Gradient != Gradient;
		if(TextChanged)
			str_copy(m_aText, pText);
		m_FontSize = Size;
		m_Gradient = Gradient;
		return Changed;
	}

	void UpdateText(CGameClient &This, const CNamePlateData &) override
	{
		CQmNameplateStyledCursor Storage;
		CTextCursor &Cursor = Storage.Get();
		Cursor.m_FontSize = m_FontSize;
		AddNameplateGradientSplits(Cursor, m_aText, m_Gradient);
		BuildText(*This.TextRender(), Cursor, m_aText);
	}

public:
	explicit CNamePlatePartIdentity(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartHookStrongWeak : public CNamePlatePartIcon
{
protected:
	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_Texture = g_pData->m_aImages[IMAGE_STRONGWEAK].m_Id;
		// 图标本身按字号绘制，5px 留白交给 padding：这样强弱钩、方向键、卡锤卡钩
		// 五个方块外框一样大，内部图标也都按各自字号缩放，不会出现「钩子强度更大」。
		m_Size = vec2(Data.m_FontSizeHookStrongWeak, Data.m_FontSizeHookStrongWeak);
		m_Padding = vec2(DEFAULT_PADDING * 0.5f, DEFAULT_PADDING * 0.5f);
		static const auto s_Strong = IGraphics::SpriteUv(g_pData->m_aSprites[SPRITE_HOOK_STRONG]);
		static const auto s_Neutral = IGraphics::SpriteUv(g_pData->m_aSprites[SPRITE_HOOK_ICON]);
		static const auto s_Weak = IGraphics::SpriteUv(g_pData->m_aSprites[SPRITE_HOOK_WEAK]);
		switch(Data.m_HookStrongWeakState)
		{
		case EHookStrongWeakState::STRONG:
			m_Uv = s_Strong;
			break;
		case EHookStrongWeakState::NEUTRAL:
			m_Uv = s_Neutral;
			break;
		case EHookStrongWeakState::WEAK:
			m_Uv = s_Weak;
			break;
		}
		m_Color = HookStrongWeakColor(Data.m_HookStrongWeakState, Data.m_Color.a);
	}

public:
	CNamePlatePartHookStrongWeak(CGameClient &This) :
		CNamePlatePartIcon(This)
	{
		m_Texture = g_pData->m_aImages[IMAGE_STRONGWEAK].m_Id;
		m_Padding = vec2(0.0f, 0.0f);
	}
};

class CNamePlatePartHookStrongWeakRowReserve : public CNamePlatePart
{
public:
	CNamePlatePartHookStrongWeakRowReserve(CGameClient &This) :
		CNamePlatePart(This)
	{
		m_Visible = false;
		m_Padding = vec2(0.0f, 0.0f);
	}

	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_Visible = false;
		m_ReserveLineHeight = true;
		m_Size = vec2(0.0f, Data.m_HookStrongWeakRowHeight);
	}
};

class CNamePlatePartHookStrongWeakId : public CNamePlatePartText
{
private:
	int m_StrongWeakId = -1;
	static_assert(MAX_CLIENTS <= 999, "Make this buffer bigger");
	char m_aText[4] = "";
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Color = HookStrongWeakColor(Data.m_HookStrongWeakState, Data.m_Color.a);
		return m_FontSize != Data.m_FontSizeHookStrongWeak || m_StrongWeakId != Data.m_HookStrongWeakId;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeHookStrongWeak;
		m_StrongWeakId = Data.m_HookStrongWeakId;
		str_format(m_aText, sizeof(m_aText), "%d", m_StrongWeakId);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, m_aText);
	}

public:
	CNamePlatePartHookStrongWeakId(CGameClient &This) :
		CNamePlatePartText(This) {}
};

// ***** TClient Parts *****

class CNamePlatePartCountry : public CNamePlatePart
{
protected:
	static constexpr float FLAG_WIDTH = 128.0f;
	static constexpr float FLAG_HEIGHT = 64.0f;
	static constexpr float FLAG_RATIO = FLAG_HEIGHT / FLAG_WIDTH;
	const CCountryFlags::CCountryFlag *m_pCountryFlag = nullptr;
	float m_Alpha = 1.0f;

public:
	friend class CGameClient;
	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		m_Visible = true;
		if(Data.m_InGame)
		{
			m_pCountryFlag = &This.m_CountryFlags.GetByCountryCode(This.m_aClients[Data.m_ClientId].m_Country);
		}
		else
		{
			if(Data.m_ClientId == 0)
				m_pCountryFlag = &This.m_CountryFlags.GetByCountryCode(g_Config.m_PlayerCountry);
			else
				m_pCountryFlag = &This.m_CountryFlags.GetByCountryCode(g_Config.m_ClDummyCountry);
		}
		// Do not show default flags
		if(m_pCountryFlag == &This.m_CountryFlags.GetByCountryCode(0))
		{
			m_Visible = false;
			return;
		}
		m_Alpha = Data.m_Color.a;
		m_Size = vec2(Data.m_FontSize / FLAG_RATIO, Data.m_FontSize);
	}
	void Render(CNamePlateDraw &Draw, vec2 Pos) const override
	{
		CGameClient &This = Draw.FlushIcons();
		if(!m_pCountryFlag)
			return;
		This.m_CountryFlags.Render(*m_pCountryFlag, ColorRGBA(1.0f, 1.0f, 1.0f, m_Alpha),
			Pos.x - m_Size.x / 2.0f, Pos.y - m_Size.y / 2.0f,
			m_Size.x, m_Size.y);
	}
	CNamePlatePartCountry(CGameClient &This) :
		CNamePlatePart(This) {}
};

class CNamePlatePartPing : public CNamePlatePart
{
protected:
	float m_Radius = 7.0f;
	ColorRGBA m_Color;

public:
	friend class CGameClient;
	void Update(CGameClient &This, const CNamePlateData &Data, TNameplateTextContext &) override
	{
		const CNetObj_PlayerInfo *pInfo = Data.m_InGame ? This.m_Snap.m_apPlayerInfos[Data.m_ClientId] : nullptr;
		m_Radius = Data.m_FontSize / 3.0f;
		m_Size = vec2(m_Radius, m_Radius) * 1.5f;
		int Ping = Data.m_InGame && pInfo ? pInfo->m_Latency : (1 + Data.m_ClientId) * 25;
		m_Color = color_cast<ColorRGBA>(ColorHSLA((float)(300 - std::clamp(Ping, 0, 300)) / 1000.0f, 1.0f, 0.5f, Data.m_Color.a));
	}
	void Render(CNamePlateDraw &Draw, vec2 Pos) const override
	{
		CGameClient &This = Draw.FlushIcons();
		This.Graphics()->TextureClear();
		This.Graphics()->QuadsBegin();
		This.Graphics()->SetColor(m_Color);
		This.Graphics()->DrawCircle(Pos.x, Pos.y, m_Radius, 24);
		This.Graphics()->QuadsEnd();
	}
	CNamePlatePartPing(CGameClient &This) :
		CNamePlatePart(This) {}
};

class CNamePlatePartSkin : public CNamePlatePartText
{
private:
	char m_aText[MAX_SKIN_LENGTH] = "";
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_HiddenForPrivacy = Data.m_HideSkin;
		m_Color = Data.m_Color;
		const char *pSkin = Data.m_InGame ? This.m_aClients[Data.m_ClientId].m_aSkinName : (Data.m_ClientId == 0 ? g_Config.m_ClPlayerSkin : g_Config.m_ClDummySkin);
		return m_FontSize != Data.m_FontSizeClan || str_comp(m_aText, pSkin) != 0;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClan;
		const char *pSkin = Data.m_InGame ? This.m_aClients[Data.m_ClientId].m_aSkinName : (Data.m_ClientId == 0 ? g_Config.m_ClPlayerSkin : g_Config.m_ClDummySkin);
		str_copy(m_aText, pSkin);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, m_aText);
	}

public:
	CNamePlatePartSkin(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartCoordinates : public CNamePlatePartText
{
private:
	float m_Coord = INFINITY;
	float m_FontSize = -INFINITY;
	bool m_IsX = false;
	char m_aText[32] = "";

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		const auto Coord = QmNameplateDisplayCoordinate(m_IsX ? Data.m_Coords.x : Data.m_Coords.y);
		if(!Coord)
		{
			m_Visible = false;
			return false;
		}
		const bool Aligned = m_IsX && Data.m_CoordXAligned;
		m_Color = Aligned ? Data.m_CoordXAlignColor : Data.m_Color;
		// 对齐提示只改变提交颜色，文字和字形位置保持不变。
		const bool Changed = m_FontSize != Data.m_FontSizeCoords || m_Coord != *Coord;
		m_Coord = *Coord;
		return Changed;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeCoords;
		str_format(m_aText, sizeof(m_aText), "%c:%.2f", m_IsX ? 'X' : 'Y', m_Coord);

		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, m_aText);
	}

public:
	CNamePlatePartCoordinates(CGameClient &This, bool IsX) :
		CNamePlatePartText(This),
		m_IsX(IsX)
	{
		m_ReuseTextContainer = true;
	}
};

class CNamePlatePartSpeedupReverseGo : public CNamePlatePartText
{
	float m_FontSize = 0.0f;
	std::string m_Text;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Color = CQmSpeedupReverseHint::StateColor(Data.m_SpeedupReverseState).WithAlpha(Data.m_Color.a);
		m_Padding.x = Data.m_FontSizeCoords * ui_token::speedup_hint::GO_GAP;
		return m_FontSize != Data.m_FontSizeCoords || m_Text != Localize("Go!");
	}

	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeCoords;
		m_Text = Localize("Go!");
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, m_Text.c_str());
	}

public:
	explicit CNamePlatePartSpeedupReverseGo(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartReason : public CNamePlatePartText
{
private:
	char m_aText[MAX_WARLIST_REASON_LENGTH] = "";
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		const char *pReason = This.m_WarList.GetWarData(Data.m_ClientId).m_aReason;
		m_Color = ColorRGBA(0.7f, 0.7f, 0.7f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSizeClan || str_comp(m_aText, pReason) != 0;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClan;
		const char *pReason = This.m_WarList.GetWarData(Data.m_ClientId).m_aReason;
		str_copy(m_aText, pReason);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, m_aText);
	}

public:
	CNamePlatePartReason(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartIgnoreMark : public CNamePlatePartText
{
private:
	float m_FontSize = -INFINITY;

protected:
	ColorRGBA GetRenderTextColor() const override { return ConfiguredQmUiIconColor(m_Color); }
	// 名牌特效渲染器统一乘本体 alpha；这里仅返回相对保护强度，避免 alpha 平方。
	ColorRGBA GetRenderOutlineColor(const ColorRGBA &TextColor) const override { return ConfiguredQmUiIconContrastColor(TextColor.WithAlpha(1.0f)); }
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSize;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSize;
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		BuildText(*This.TextRender(), Cursor, FontIcons::FONT_ICON_COMMENT_SLASH);
	}

public:
	CNamePlatePartIgnoreMark(CGameClient &This) :
		CNamePlatePartText(This, EFontPreset::ICON_FONT) {}
};

// ***** Name Plates *****

class CNamePlate
{
private:
	bool m_InGame = false;
	CQmNameplateUpdate m_Update;
	bool m_Dummy = false;
	CQmNameplateDensity m_Density;
	CQmNameplateParts<CNamePlatePart> m_Parts;
	int m_ProjectedCost = 0;
	bool m_Shareable = false;

	const auto &LayoutSizes(const CNamePlate *pLayoutReference) const
	{
		return pLayoutReference && pLayoutReference->m_Update.Ready() ? pLayoutReference->m_Parts.Layout().Sizes() : m_Parts.Layout().Sizes();
	}

	TNameplateRowOffsets CoreRowPositions(const CNamePlate *pLayoutReference, const SNameplateMetrics *pMetrics = nullptr) const
	{
		// 游戏绘制与气泡共用镜头的偏移。设置预览支持同帧拖动，始终读取最新值。
		if(pMetrics)
			return QmNameplateCoreRowPositions(LayoutSizes(pLayoutReference), pMetrics->m_aaOffsets[m_Dummy]);
		return QmNameplateCoreRowPositions(LayoutSizes(pLayoutReference), NameplateCoreRowOffsets(m_Dummy));
	}

	void RenderLine(CNamePlateDraw &Draw, vec2 Pos, const CQmNameplateLines::SLine &Line) const
	{
		Pos.x -= Line.m_Size.x / 2.0f;
		Pos.y += Line.m_OffsetY;
		const auto Active = m_Parts.Active();
		for(size_t i = Line.m_Start; i < Line.m_End; ++i)
		{
			const CNamePlatePart &Part = *Active[i];
			if(Part.Visible())
			{
				Part.Render(Draw, vec2(
							  Pos.x + (Part.Padding().x + Part.Size().x) / 2.0f,
							  Pos.y - std::max(Line.m_Size.y, Part.Padding().y + Part.Size().y) / 2.0f));
			}
			if(Part.Visible() || Part.ShiftOnInvis())
				Pos.x += Part.Size().x + Part.Padding().x;
		}
	}

public:
	// Compute the baseline rect of the row TargetRow (offset = 0), and its
	// center. Also returns the nameplate's baseline frame (Min/Max), which is
	// the stack bbox of all visible rows with offsets ignored. The frame is
	// stable regardless of how rows are dragged; rows are clamped to it.
	void ComputeBaselineLayout(vec2 PositionBottomMiddle, ENameplateCoreRow TargetRow,
		bool &HasFrame, vec2 &FrameMin, vec2 &FrameMax,
		bool &HasTargetRow, vec2 &TargetRowCenter, vec2 &TargetRowSize,
		const CNamePlate *pLayoutReference = nullptr) const
	{
		HasFrame = false;
		HasTargetRow = false;
		if(!m_Update.Ready())
			return;
		const auto aPositions = QmNameplateCoreRowPositions(LayoutSizes(pLayoutReference));
		for(const auto Row : s_aDefaultNameplateCoreRowsTopToBottom)
		{
			const vec2 Position = PositionBottomMiddle + aPositions[static_cast<size_t>(Row)];
			const vec2 Size = m_Parts.Layout().Sizes()[static_cast<size_t>(Row)];
			if(Size.x > 0.0f && Size.y > 0.0f)
			{
				// Baseline rect (no offset).
				const vec2 RowMin = vec2(Position.x - Size.x / 2.0f, Position.y - Size.y);
				const vec2 RowMax = vec2(Position.x + Size.x / 2.0f, Position.y);
				if(!HasFrame)
				{
					FrameMin = RowMin;
					FrameMax = RowMax;
					HasFrame = true;
				}
				else
				{
					FrameMin.x = std::min(FrameMin.x, RowMin.x);
					FrameMin.y = std::min(FrameMin.y, RowMin.y);
					FrameMax.x = std::max(FrameMax.x, RowMax.x);
					FrameMax.y = std::max(FrameMax.y, RowMax.y);
				}
				if(Row == TargetRow)
				{
					TargetRowCenter = vec2(Position.x, Position.y - Size.y / 2.0f);
					TargetRowSize = Size;
					HasTargetRow = true;
				}
			}
		}
	}
	// Returns the baseline frame only.
	void ComputeBaselineFrame(vec2 PositionBottomMiddle, bool &HasFrame, vec2 &FrameMin, vec2 &FrameMax) const
	{
		bool DummyHasRow = false;
		vec2 DummyCenter, DummySize;
		ComputeBaselineLayout(PositionBottomMiddle, ENameplateCoreRow::NUM_ROWS,
			HasFrame, FrameMin, FrameMax, DummyHasRow, DummyCenter, DummySize);
	}
	float ContentSpan(const CNamePlate *pLayoutReference = nullptr) const
	{
		if(!m_Update.Ready())
			return 0.0f;
		const auto &aSizes = LayoutSizes(pLayoutReference);
		std::array<float, kNameplateCoreRowCount> aHeights{};
		for(size_t i = 0; i < aHeights.size(); ++i)
			aHeights[i] = aSizes[i].y;
		return QmNameplatePreviewContentSpan(aHeights);
	}

private:
	static CQmNameplateSelection SelectParts(CGameClient &This, const CNamePlateData &Data)
	{
		using EPart = ENameplatePart;
		CQmNameplateSelection Parts;
		// 回放中的虚拟名牌没有客户端编号，只创建由查看器明确提供的部件。
		if(Data.m_Virtual)
		{
			Parts.Set(EPart::NAME, Data.m_ShowName);
			Parts.Set(EPart::HOOK_SPACE, Data.m_HookStrongWeakRowHeight > 0.0f);
			Parts.Set(EPart::HOOK, Data.m_ShowHookStrongWeak);
			Parts.Set(EPart::HOOK_ID, Data.m_ShowHookStrongWeakId);
			Parts.SetDirection(Data.m_ShowDirection);
			return Parts;
		}
		const int Id = Data.m_ClientId;
		const CNetObj_PlayerInfo *pInfo = Data.m_InGame ? This.m_Snap.m_apPlayerInfos[Id] : nullptr;
		// 隐私遮挡只影响绘制。此处仅排除不占位且无需绘制的部件。
		Parts.Set(EPart::COUNTRY, g_Config.m_QmNameplateCountry && (!Data.m_InGame || !This.IsLocalClientId(Id)));
		Parts.Set(EPart::PING, g_Config.m_QmNameplatePingCircle > 0 || (pInfo && !pInfo->m_Local && This.m_Scoreboard.IsActive()));
		Parts.Set(EPart::IGNORE_MARK, Data.m_InGame && (This.m_aClients[Id].m_Foe || This.m_aClients[Id].m_ChatIgnore) && This.Client()->State() != IClient::STATE_DEMOPLAYBACK);
		Parts.Set(EPart::FRIEND_MARK, Data.m_ShowFriendMark);
		Parts.SetClientId(Data.m_ShowClientId, Data.m_ClientIdSeparateLine);
		Parts.Set(EPart::NAME, Data.m_ShowName);
		Parts.SetTitle(Data.m_ShowName, g_Config.m_QmShowNameplateTitle != 0, NameplateFreeMoveEnabled(), Data.m_aQmTitle[0] != '\0', Data.m_DeveloperBadge);
		Parts.Set(EPart::CLAN, Data.m_ShowClan);
		Parts.Set(EPart::REASON, g_Config.m_QmWarList && g_Config.m_QmWarListReason && pInfo && !pInfo->m_Local && This.m_WarList.GetWarData(Id).m_aReason[0] != '\0');
		Parts.Set(EPart::SKIN, Data.m_InGame ? (pInfo && g_Config.m_QmNameplateSkins > (pInfo->m_Local ? 1 : 0)) : g_Config.m_QmNameplateSkins > 0);
		Parts.Set(EPart::HOOK_SPACE, Data.m_HookStrongWeakRowHeight > 0.0f);
		Parts.Set(EPart::HOOK, Data.m_ShowHookStrongWeak);
		Parts.Set(EPart::HOOK_ID, Data.m_ShowHookStrongWeakId);
		Parts.Set(EPart::COORD_X, Data.m_ShowCoords && Data.m_ShowCoordX);
		Parts.Set(EPart::COORD_Y, Data.m_ShowCoords && Data.m_ShowCoordY);
		Parts.Set(EPart::GO, Data.m_ShowSpeedupReverseGo);
		Parts.SetDirection(Data.m_ShowDirection);
		Parts.Set(EPart::WATER_HAMMER, Data.m_WaterIcons.m_Hammer);
		Parts.Set(EPart::WATER_HOOK, Data.m_WaterIcons.m_Hook);
		return Parts;
	}

	static std::unique_ptr<CNamePlatePart> CreatePart(CGameClient &This, ENameplatePart Part)
	{
		using EPart = ENameplatePart;
		switch(Part)
		{
		case EPart::COUNTRY:
			return std::make_unique<CNamePlatePartCountry>(This);
		case EPart::PING:
			return std::make_unique<CNamePlatePartPing>(This);
		case EPart::IGNORE_MARK:
			return std::make_unique<CNamePlatePartIgnoreMark>(This);
		case EPart::FRIEND_MARK:
			return std::make_unique<CNamePlatePartFriendMark>(This);
		case EPart::INLINE_ID:
		case EPart::SEPARATE_ID:
			return std::make_unique<CNamePlatePartClientId>(This, Part == EPart::SEPARATE_ID);
		case EPart::NAME:
			return std::make_unique<CNamePlatePartIdentity<EPart::NAME>>(This);
		case EPart::DEVELOPER_BADGE:
			return std::make_unique<CNamePlatePartDeveloperBadge>(This);
		case EPart::TITLE:
			return std::make_unique<CNamePlatePartTitle>(This);
		case EPart::TITLE_SPACE:
			return std::make_unique<CNamePlatePartTitleSpace>(This);
		case EPart::CLAN:
			return std::make_unique<CNamePlatePartIdentity<EPart::CLAN>>(This);
		case EPart::REASON:
			return std::make_unique<CNamePlatePartReason>(This);
		case EPart::SKIN:
			return std::make_unique<CNamePlatePartSkin>(This);
		case EPart::HOOK_SPACE:
			return std::make_unique<CNamePlatePartHookStrongWeakRowReserve>(This);
		case EPart::HOOK:
			return std::make_unique<CNamePlatePartHookStrongWeak>(This);
		case EPart::HOOK_ID:
			return std::make_unique<CNamePlatePartHookStrongWeakId>(This);
		case EPart::COORD_X:
		case EPart::COORD_Y:
			return std::make_unique<CNamePlatePartCoordinates>(This, Part == EPart::COORD_X);
		case EPart::GO:
			return std::make_unique<CNamePlatePartSpeedupReverseGo>(This);
		case EPart::KEY_RIGHT:
			return std::make_unique<CNamePlatePartDirection>(This, DIRECTION_RIGHT);
		case EPart::KEY_UP:
			return std::make_unique<CNamePlatePartDirection>(This, DIRECTION_UP);
		case EPart::KEY_LEFT:
			return std::make_unique<CNamePlatePartDirection>(This, DIRECTION_LEFT);
		case EPart::WATER_HAMMER:
		case EPart::WATER_HOOK:
			return std::make_unique<CNamePlatePartWaterInput>(This, Part == EPart::WATER_HAMMER);
		case EPart::COUNT:
			break;
		}
		dbg_assert_failed("Unknown nameplate part");
	}

public:
	CNamePlate() = default;
	void Reset(CGameClient &This)
	{
		m_Update.Reset();
		m_Parts.ForEachAllocated([&](CNamePlatePart &Part) { Part.Reset(This); });
		m_Density.Reset();
		m_ProjectedCost = 0;
		m_Shareable = false;
	}
	bool Update(CGameClient &This, CNamePlateData &Data, const SNameplateMetrics *pMetrics = nullptr, const CNamePlate *pPrepared = nullptr)
	{
		const bool Retry = !m_Update.Ready();
		return m_Update.Run([&] {
			if(m_InGame != Data.m_InGame)
				Reset(This);
			m_InGame = Data.m_InGame;
			m_Dummy = Data.m_Dummy;
			if(Data.m_UseTextEffects)
				Data.m_EffectPadding = pMetrics ? pMetrics->m_EffectPadding : QmNameplateTextEffectPadding(g_Config.m_QmNameplateTextEffects, g_Config.m_QmNameplateTextBorderRange, g_Config.m_QmNameplateTextGlowRange);
			if(Data.m_InGame)
			{
				if(pMetrics && pMetrics->m_Sampling)
				{
					int Cost = 0;
					const auto TextRebuildCost = [&] {
						// 参考名牌已先更新，借用的部件可能已经变化。计费仍按上一趟的实际名牌。
						if(m_Parts.Projected())
						{
							Cost = m_ProjectedCost;
							return Cost;
						}
						for(const auto *pPart : m_Parts.Active())
							Cost += pPart->TextRebuildCost();
						return Cost;
					};
					const bool DensityChanged = m_Density.Apply(*pMetrics->m_Sampling, TextRebuildCost,
						NAMEPLATE_TEXT_REBUILD_BUDGET_PER_FRAME, pMetrics->m_TextRebuildBudget);
					if(DensityChanged && QmPerfEnabled())
					{
						char aPayload[256];
						str_format(aPayload, sizeof(aPayload), "event=nameplate_density_commit client_id=%d requested_density=%.6f bake_density=%.6f text_parts=%d budget_remaining=%d zooming=%d",
							Data.m_ClientId, pMetrics->m_PixelsPerUnit, m_Density.Ratio() * pMetrics->m_ScreenHeight / pMetrics->m_ReferenceHeight,
							Cost, pMetrics->m_TextRebuildBudget, int(This.m_Camera.m_Zooming));
						QmPerfLogPayload("perf/nameplates", aPayload, This.Client());
					}
				}
				Data.m_BakeDensity = m_Density.Ratio();
				Data.m_DensityRevision = m_Density.Revision();
			}
			// 图集清空、字体切换和失败字形重试在名牌更新之外发布，整块只取一次代际。
			const uint64_t AtlasRevision = This.TextRender()->GlyphAtlasRevision();
			m_Parts.Cleanup(AtlasRevision, Retry, [&](CNamePlatePart &Part) { Part.Cleanup(This, AtlasRevision); });
			// 昵称已显示时，完整定位框与实际名牌的显示条件相同。
			const auto Selected = pPrepared && Data.m_ShowName ? pPrepared->m_Parts.Selection() : SelectParts(This, Data);
			// 两块名牌依次结算原有缩放预算。密度错开时保留各自的网格，重新同步后只更新一次。
			if(pPrepared && pPrepared->m_Update.Ready() && pPrepared->m_Shareable && m_Density.SameSampling(pPrepared->m_Density) &&
				m_Parts.Project(Selected, pPrepared->m_Parts))
			{
				m_Shareable = false;
				m_ProjectedCost = 0;
				for(const auto *pPart : m_Parts.Active())
					m_ProjectedCost += pPart->TextRebuildCost();
				return true;
			}
			m_Parts.Select(Selected, [&](ENameplatePart Part) { return CreatePart(This, Part); });
			Data.m_Layout = QmNameplateTextLayout(pMetrics ? pMetrics->m_Layout : This.TextRender()->GetTextContainerLayout(),
				Data.m_InGame, pMetrics && pMetrics->m_PhysicalAlignment, Data.m_BakeDensity > 0.0f);
			TNameplateTextContext Context(*This.TextRender(), *This.Graphics(), Data.m_InGame && Data.m_BakeDensity > 0.0f);
			m_Shareable = true;
			m_Parts.Update([&](CNamePlatePart &Part) {
				Part.Update(This, Data, Context);
				// 密度候选为空时旧容器仍可绘制，但不能借给已经切到新密度的名牌。
				if(Part.UsingDensityFallback())
					m_Shareable = false;
				return Part.LayoutSize();
			});
			Context.Finish();
			return true;
		});
	}
	void Render(CGameClient &This, const vec2 &PositionBottomMiddle, const CNamePlate *pLayoutReference = nullptr, const SNameplateMetrics *pMetrics = nullptr)
	{
		if(!m_Update.Ready())
			return;
		const auto aPositions = CoreRowPositions(pLayoutReference, pMetrics);
		CNamePlateDraw Draw(This, pMetrics);
		for(const auto &Line : m_Parts.Layout().Lines())
		{
			if(Line.m_Size.x > 0.0f && Line.m_Size.y > 0.0f)
				RenderLine(Draw, PositionBottomMiddle + aPositions[static_cast<size_t>(Line.m_Row)], Line);
		}
		Draw.FlushIcons();
		This.Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	}
	void InvalidateLayout() { m_Update.Reset(); }
	bool IsInitialized() const
	{
		return m_Update.Ready();
	}
	float TopY(const vec2 &PositionBottomMiddle, const CNamePlate *pLayoutReference, const SNameplateMetrics &Metrics) const
	{
		if(!m_Update.Ready())
			return PositionBottomMiddle.y;
		float Top = std::numeric_limits<float>::infinity();
		const auto Active = m_Parts.Active();
		// 气泡使用与绘制一致的位置，包含独立拖动后的卡锤和卡钩。
		const auto aPositions = CoreRowPositions(pLayoutReference, &Metrics);
		for(const auto &Line : m_Parts.Layout().Lines())
		{
			const float Bottom = PositionBottomMiddle.y + aPositions[static_cast<size_t>(Line.m_Row)].y + Line.m_OffsetY;
			for(size_t i = Line.m_Start; i < Line.m_End; ++i)
				Top = std::min(Top, Active[i]->BubbleTop(Bottom, Line.m_Size.y));
		}
		return std::isfinite(Top) ? Top : PositionBottomMiddle.y;
	}
	vec2 Size() const
	{
		if(!m_Update.Ready())
			return vec2(0.0f, 0.0f);
		// 独立图标共享按键行基线，尺寸使用默认包围框，不累计为额外两行。
		bool HasFrame = false;
		vec2 FrameMin = vec2(0.0f, 0.0f);
		vec2 FrameMax = vec2(0.0f, 0.0f);
		ComputeBaselineFrame(vec2(0.0f, 0.0f), HasFrame, FrameMin, FrameMax);
		return HasFrame ? FrameMax - FrameMin : vec2(0.0f, 0.0f);
	}
	void CollectCoreRowRects(vec2 PositionBottomMiddle, std::array<SNameplateCoreRowRect, kNameplateCoreRowCount> &aRects, const CNamePlate *pLayoutReference = nullptr) const
	{
		for(SNameplateCoreRowRect &Rect : aRects)
			Rect = SNameplateCoreRowRect();
		if(!m_Update.Ready())
			return;

		const auto aPositions = CoreRowPositions(pLayoutReference);
		for(const auto Row : s_aDefaultNameplateCoreRowsTopToBottom)
		{
			const vec2 Size = m_Parts.Layout().Sizes()[static_cast<size_t>(Row)];
			if(Size.x > 0.0f && Size.y > 0.0f)
			{
				SNameplateCoreRowRect &Rect = aRects[static_cast<int>(Row)];
				const vec2 RowPosition = PositionBottomMiddle + aPositions[static_cast<size_t>(Row)];
				Rect.m_Row = Row;
				Rect.m_Min = vec2(RowPosition.x - Size.x / 2.0f, RowPosition.y - Size.y);
				Rect.m_Max = vec2(RowPosition.x + Size.x / 2.0f, RowPosition.y);
				Rect.m_Visible = true;
			}
		}
	}
};

class CNamePlates::CNamePlatesData
{
public:
	CQmNameplateEffectLod m_EffectLod;
	// 参考槽由本组件持有，生命周期覆盖借用它们的实际名牌。
	CNamePlate m_aNamePlateFrameReferences[MAX_CLIENTS];
	CNamePlate m_aNamePlates[MAX_CLIENTS];
	std::array<scoreboard_score::CPlayerLabel<true>, MAX_CLIENTS> m_aLabels;
	CNamePlate m_aPreviewFrameReferences[2];
	CNamePlate m_aPreviewNamePlates[2];
	CNamePlate m_aPreviewLabelPlates[3];
	std::array<std::unique_ptr<CNamePlate>, QM_NAMEPLATE_VIEW_SLOT_COUNT> m_apViewNamePlates;
	SNameplateMetrics m_ViewMetrics;
	float m_ViewHookRowHeight = 0.0f;
	float m_PreviewContentSpan = 0.0f;
	CQmChatBubbleInbox m_Inbox;
	CClientIdSet m_PendingReset;
	SChatBubbleAnimState m_aChatBubbleAnim[MAX_CLIENTS];
	qm_chat_bubble::CCloudRenderer m_CloudRenderer;
	SCoordXAlignState m_aCoordXAlign[MAX_CLIENTS];
	CClientIdSet m_Aligned;
	bool m_Tracking = false;
	void StopTracking()
	{
		if(!m_Tracking)
			return;
		m_Tracking = false;
		m_Aligned.clear();
		for(auto &State : m_aCoordXAlign)
			State = {};
	}
	ENameplateCoreRow m_FreeMoveDragRow = ENameplateCoreRow::NUM_ROWS;
	vec2 m_FreeMoveDragStartMouse = vec2(0.0f, 0.0f);
	// 按下瞬间各行偏移的快照。拖动位移必须以它为基准叠加：
	// 每帧从配置里读「当前偏移」再加一次总位移，等于每帧都把位移重复累加一遍，方块会飞出去。
	std::array<vec2, kNameplateCoreRowCount> m_aFreeMoveDragStartOffsets{};
	bool m_DragGuideX = false;
	float m_DragGuideXPosition = 0.0f;
	bool m_DragGuideY = false;
	float m_DragGuideYPosition = 0.0f;
	// 多选移动：选中的方块整组平移，按下未移动则当作点击切换选中。
	std::array<bool, kNameplateCoreRowCount> m_aMultiSelect{};
	bool m_MultiSelectPressWasSelected = false;
	bool m_MultiSelectPressMoved = false;
	vec2 m_MultiSelectPressMouse = vec2(0.0f, 0.0f);
};

static bool NameplateCoreRowRectContains(const SNameplateCoreRowRect &Rect, vec2 Position)
{
	return Rect.m_Visible &&
	       Position.x >= Rect.m_Min.x &&
	       Position.x <= Rect.m_Max.x &&
	       Position.y >= Rect.m_Min.y &&
	       Position.y <= Rect.m_Max.y;
}

void CNamePlates::UpdateCoordXAlignFrameState()
{
	if(!g_Config.m_QmNameplateCoordXAlignHint && !g_Config.m_QmNameplateCoordXAlignHintStrict)
	{
		m_pData->StopTracking();
		return;
	}
	std::array<SCoordXAlignReference, NUM_DUMMIES> aLocalRefs{};
	int NumLocalRefs = 0;
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		const int LocalClientId = GameClient()->m_aLocalIds[Dummy];
		if(LocalClientId < 0 || LocalClientId >= MAX_CLIENTS)
			continue;
		if(!GameClient()->m_Snap.m_apPlayerInfos[LocalClientId])
			continue;
		if(!GameClient()->m_Snap.m_aCharacters[LocalClientId].m_Active)
			continue;

		const vec2 LocalPos = LocalClientId == GameClient()->m_Snap.m_LocalClientId ?
					      GameClient()->m_LocalCharacterPos :
					      GameClient()->Scene().Position(LocalClientId);
		const auto RoundedX = QmNameplateCentitiles(LocalPos.x / 32.0f);
		if(!RoundedX)
			continue;
		aLocalRefs[NumLocalRefs++] = {LocalClientId, *RoundedX};
	}

	if(NumLocalRefs == 0)
	{
		m_pData->StopTracking();
		return;
	}

	m_pData->m_Tracking = true;
	m_pData->m_Aligned.clear();
	const uint64_t MaxAllowedDiff = g_Config.m_QmNameplateCoordXAlignHintStrict ? 0 : 3;
	const float WindowSeconds = std::clamp(g_Config.m_QmNameplateCoordXAlignHintWindowMs / 1000.0f, 0.1f, 3.0f);
	const double Now = Client()->LocalTime();
	for(const int ClientId : GameClient()->Scene().Players())
	{
		SCoordXAlignState &CoordXAlignState = m_pData->m_aCoordXAlign[ClientId];
		if(!GameClient()->m_Snap.m_aCharacters[ClientId].m_Active || GameClient()->m_aClients[ClientId].m_IsVolleyBall)
		{
			CoordXAlignState = SCoordXAlignState();
			continue;
		}
		if(GameClient()->IsOtherTeam(ClientId))
		{
			CoordXAlignState = SCoordXAlignState();
			continue;
		}

		auto RoundedX = QmNameplateCentitiles(GameClient()->Scene().Position(ClientId).x / 32.0f);
		for(int i = 0; i < NumLocalRefs; ++i)
		{
			if(aLocalRefs[i].m_ClientId == ClientId)
			{
				RoundedX = aLocalRefs[i].m_RoundedX;
				break;
			}
		}

		if(!RoundedX)
		{
			CoordXAlignState = SCoordXAlignState();
			continue;
		}
		int ReferenceClientId = -1;
		uint64_t RoundedXDiff = 0;
		for(int i = 0; i < NumLocalRefs; ++i)
		{
			if(aLocalRefs[i].m_ClientId == ClientId)
				continue;
			const uint64_t Diff = QmNameplateCoordinateDistance(*RoundedX, aLocalRefs[i].m_RoundedX);
			if(ReferenceClientId < 0 || Diff < RoundedXDiff)
			{
				RoundedXDiff = Diff;
				ReferenceClientId = aLocalRefs[i].m_ClientId;
			}
		}
		if(ReferenceClientId < 0)
		{
			CoordXAlignState = SCoordXAlignState();
			continue;
		}
		if(!CoordXAlignState.m_Active || RoundedXDiff > MaxAllowedDiff || CoordXAlignState.m_ReferenceClientId != ReferenceClientId)
		{
			CoordXAlignState.m_Active = true;
			CoordXAlignState.m_Aligned = false;
			CoordXAlignState.m_WindowStartTime = Now;
			CoordXAlignState.m_ReferenceClientId = ReferenceClientId;
		}
		CoordXAlignState.m_Aligned = RoundedXDiff <= MaxAllowedDiff && Now - CoordXAlignState.m_WindowStartTime >= WindowSeconds;
		if(CoordXAlignState.m_Aligned)
		{
			m_pData->m_Aligned.insert(ClientId);
			m_pData->m_Aligned.insert(ReferenceClientId);
		}
	}
}

void CNamePlates::RenderNamePlateGame(const SView &View, vec2 Position, const CNetObj_PlayerInfo *pPlayerInfo, float Alpha, bool SpectatorChar)
{
	if(!pPlayerInfo)
		return;

	const int ClientId = pPlayerInfo->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const bool TrackCoordXAlign = !SpectatorChar;
	// 同一镜头只获取一次世界边界。名牌最多向左右各延伸 400，向上延伸 800。
	if(!(in_range(Position.x, View.m_X0 - 400, View.m_X1 + 400) && in_range(Position.y, View.m_Y0, View.m_Y1 + 800)))
	{
		if(TrackCoordXAlign && m_pData->m_Tracking)
			m_pData->m_aCoordXAlign[ClientId] = {};
		return;
	}

	// 观战角色在裁剪后再查碰撞层，名牌与水中的 x_spec 幽灵共用同一个淡出系数。
	if(SpectatorChar)
	{
		Alpha *= ResolveQmPausedSpectatorAlpha(
			g_Config.m_QmPausedSpectatorFade != 0,
			g_Config.m_QmPausedSpectatorAlpha,
			GameClient()->Scene().SpectatorCharacters().Contains(ClientId),
			g_Config.m_QmPausedSpectatorFade && GameClient()->QmWaterHammerIndicator().IsInPenaltyArea(Position),
			1.0f);
	}

	CNamePlateData Data{};

	const bool OtherTeam = GameClient()->IsOtherTeam(ClientId);
	const bool IsAnyLocalClient = GameClient()->IsLocalClientId(ClientId);

	Data.m_InGame = true;

	Data.m_HideSkin = g_Config.m_QmNameplateSkins && GameClient()->ShouldHideStreamerSkin(ClientId);

	// 昵称显示范围取代旧的 cl_nameplates / cl_nameplates_own 两开关：六档互斥，
	// 按「当前操控角色 / 本机分身 / 其他玩家」三类玩家决定。仍走 NameplateRenderValue，
	// 让禅模式接管时录像里的预览能读到接管前的真实值。
	Data.m_ShowName = ShouldShowQmNameplateName(View.m_NameplateScope, pPlayerInfo->m_Local, IsAnyLocalClient);
	if(Data.m_ShowName || View.m_UseFrame)
	{
		auto &Label = m_pData->m_aLabels[ClientId];
		Label.Prepare(*GameClient(), ClientId, View.m_Metrics.m_Labels);
		Data.m_HideIdentity = Label.m_Hidden;
		Data.m_pName = Label.m_aName;
		// 隐私状态仍按完整战队名占位，只有绘制阶段隐藏该行。
		Data.m_pClan = Label.m_Hidden ? GameClient()->m_aClients[ClientId].m_aClan : Label.m_aClan;
	}
	SetNameplateTitle(*GameClient(), Data, ClientId);
	const bool DemoPlayback = View.m_DemoPlayback;
	const bool Spectating = !DemoPlayback && GameClient()->m_Snap.m_SpecInfo.m_Active;
	const bool SpectateTarget = GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId == ClientId;
	Data.m_UseTextEffects = (Data.m_ShowName || View.m_UseFrame) && g_Config.m_QmNameplateTextEffectsEnabled && ShouldUseQmNameplateTextEffects(
		g_Config.m_QmNameplateTextPlayingScope,
		g_Config.m_QmNameplateTextSpectateScope,
		g_Config.m_QmNameplateTextDemoMode,
		g_Config.m_QmNameplateTextDemoTarget,
		DemoPlayback,
		Spectating,
		IsAnyLocalClient,
		GameClient()->m_aClients[ClientId].m_Friend,
		SpectateTarget,
		ClientId);
	Data.m_ShowFriendMark = Data.m_ShowName && g_Config.m_ClNamePlatesFriendMark && GameClient()->m_aClients[ClientId].m_Friend;
	Data.m_ShowClientId = Data.m_ShowName && (g_Config.m_Debug || g_Config.m_ClNamePlatesIds);
	Data.m_FontSize = View.m_Metrics.m_FontSize;

	Data.m_ClientId = ClientId;
	Data.m_ClientIdSeparateLine = g_Config.m_ClNamePlatesIdsSeparateLine;
	Data.m_FontSizeClientId = View.m_Metrics.m_FontSizeClientId;

	Data.m_ShowClan = Data.m_ShowName && g_Config.m_ClNamePlatesClan;
	Data.m_FontSizeClan = View.m_Metrics.m_FontSizeClan;

	Data.m_CoordXAlignHint = g_Config.m_QmNameplateCoordXAlignHint != 0;
	Data.m_CoordXAlignHintStrict = g_Config.m_QmNameplateCoordXAlignHintStrict != 0;
	Data.m_CoordXAlignColor = View.m_Metrics.m_AlignColor;

	SCoordXAlignState &CoordXAlignState = m_pData->m_aCoordXAlign[ClientId];
	const bool CoordXAlignHintEnabled =
		(Data.m_CoordXAlignHint || Data.m_CoordXAlignHintStrict);
	const bool LocalCoordXAligned =
		TrackCoordXAlign &&
		IsAnyLocalClient &&
		m_pData->m_Aligned.contains(ClientId);
	const bool CoordModuleAllowsCoords = IsAnyLocalClient ? g_Config.m_QmNameplateCoordsOwn : g_Config.m_QmNameplateCoords;
	const bool ShowLocalAlignedCoordX = CoordModuleAllowsCoords && CoordXAlignHintEnabled && LocalCoordXAligned;
	const auto &SpeedupHint = GameClient()->m_QmSpeedupReverseHint;
	std::optional<CQmSpeedupReverseHint::STarget> ReverseHint;
	if(TrackCoordXAlign && SpeedupHint.Active() && SpeedupHint.IsTrackedCharacter(ClientId) && !GetQmFocusModeDecisions().m_HideNameplates)
		ReverseHint = SpeedupHint.TargetFor(ClientId);
	if(ReverseHint)
		Data.m_SpeedupReverseState = ReverseHint->m_State;
	const auto Coords = qm_speedup_reverse_hint::ResolveCoords(CoordModuleAllowsCoords,
		g_Config.m_QmNameplateCoordX != 0 || ShowLocalAlignedCoordX, g_Config.m_QmNameplateCoordY != 0,
		g_Config.m_QmSpeedupReverseMode, ReverseHint ? ReverseHint->m_pCluster : nullptr, Data.m_SpeedupReverseState);
	Data.m_ShowCoordX = Coords.m_ShowX;
	Data.m_ShowCoordY = Coords.m_ShowY;
	Data.m_ShowCoords = Coords.m_ShowX || Coords.m_ShowY;
	Data.m_ShowSpeedupReverseGo = Coords.m_ShowGo;
	Data.m_Coords = Position / 32.0f;
	Data.m_FontSizeCoords = View.m_Metrics.m_FontSizeCoords;

	const bool ShouldTrackCoordXAlign =
		TrackCoordXAlign &&
		GameClient()->m_Snap.m_LocalClientId >= 0 &&
		!OtherTeam &&
		CoordXAlignHintEnabled;
	if(ShouldTrackCoordXAlign)
	{
		Data.m_CoordXAligned = IsAnyLocalClient ? LocalCoordXAligned : CoordXAlignState.m_Aligned;
	}
	else
	{
		if(TrackCoordXAlign && m_pData->m_Tracking)
			CoordXAlignState = {};
		Data.m_CoordXAligned = LocalCoordXAligned;
	}

	Data.m_FontSizeHookStrongWeak = View.m_Metrics.m_FontSizeHookStrongWeak;
	Data.m_FontSizeDirection = View.m_Metrics.m_FontSizeDirection;

	if(View.m_CursorWorld)
		Alpha *= std::clamp(1.0f - std::pow(distance(*View.m_CursorWorld, Position) / 200.0f, 16.0f), 0.0f, 1.0f);
	if(OtherTeam)
		Alpha *= (float)g_Config.m_ClShowOthersAlpha / 100.0f;
	// 名牌跟着服务器侧 Tee 走：影子整组隐藏时名牌也一起消失；但影子透明度只作用在
	// Tee 本体上，否则名字与强弱钩会淡到几乎不可见。
	Alpha = GameClient()->m_FastPractice.ServerTeeNameplateAlpha(pPlayerInfo->m_ClientId, Alpha);
	Data.m_CoordXAlignColor.a *= Alpha;

	Data.m_Color = NameplateTextColor(*GameClient(), ClientId);
	Data.m_Color.a = Alpha;

	const auto &DisplaySettings = View.m_Display;
	const int ShowDirectionConfig = DisplaySettings.m_Direction;
	switch(ShowDirectionConfig)
	{
	case 0: // Off
		Data.m_ShowDirection = false;
		break;
	case 1: // Others
		Data.m_ShowDirection = !pPlayerInfo->m_Local;
		break;
	case 2: // Everyone
		Data.m_ShowDirection = true;
		break;
	case 3: // Only self
		Data.m_ShowDirection = pPlayerInfo->m_Local;
		break;
	default:
		dbg_assert_failed("ShowDirectionConfig invalid");
	}
	const auto Inputs = GameClient()->QmWaterHammerIndicator().NameplateInputs(ClientId, Data.m_ShowDirection, pPlayerInfo->m_Local != 0);
	Data.m_WaterIcons = Inputs.m_Icons;
	Data.m_DirLeft = Inputs.m_Direction.m_Left;
	Data.m_DirJump = Inputs.m_Direction.m_Jump;
	Data.m_DirRight = Inputs.m_Direction.m_Right;

	Data.m_ShowHookStrongWeak = false;
	Data.m_HookStrongWeakRowHeight = DisplaySettings.m_StrongWeakRowHeight;
	Data.m_HookStrongWeakState = EHookStrongWeakState::NEUTRAL;
	Data.m_ShowHookStrongWeakId = false;
	Data.m_HookStrongWeakId = 0;

	const int SelectedId = View.m_SelectedId;
	if(SelectedId >= 0 && SelectedId < MAX_CLIENTS)
	{
		const CGameClient::CSnapState::CCharacterInfo &Selected = GameClient()->m_Snap.m_aCharacters[SelectedId];
		const CGameClient::CSnapState::CCharacterInfo &Other = GameClient()->m_Snap.m_aCharacters[ClientId];

		if((Selected.m_HasExtendedData || GameClient()->Scene().SpectatorCharacters().Contains(SelectedId)) && Other.m_HasExtendedData)
		{
			int SelectedStrongWeakId = Selected.m_HasExtendedData ? Selected.m_ExtendedData.m_StrongWeakId : 0;
			Data.m_HookStrongWeakId = Other.m_ExtendedData.m_StrongWeakId;
			Data.m_ShowHookStrongWeakId = DisplaySettings.ShowStrongWeakId();
			if(SelectedId == ClientId)
				Data.m_ShowHookStrongWeak = DisplaySettings.ShowStrongWeak(true, false, false);
			else
			{
				Data.m_HookStrongWeakState = SelectedStrongWeakId > Other.m_ExtendedData.m_StrongWeakId ? EHookStrongWeakState::STRONG : EHookStrongWeakState::WEAK;
				const bool Strong = Data.m_HookStrongWeakState == EHookStrongWeakState::STRONG;
				const bool Weak = Data.m_HookStrongWeakState == EHookStrongWeakState::WEAK;
				Data.m_ShowHookStrongWeak = DisplaySettings.ShowStrongWeak(false, Strong, Weak);
			}
		}
	}

	// TClient
	if(Data.m_ShowName && g_Config.m_QmWarList && g_Config.m_QmWarListShowClan && GameClient()->m_WarList.GetWarData(ClientId).m_WarClan)
		Data.m_ShowClan = true;
	// 分身与本体是两台不同的本机角色：分离偏移时各自记一套拖动结果。
	Data.m_Dummy = ClientId == GameClient()->m_aLocalIds[1] && ClientId != GameClient()->m_aLocalIds[0];

	CNamePlate &NamePlate = m_pData->m_aNamePlates[ClientId];
	CNamePlate *pLayoutReference = nullptr;
	// 「部分隐藏」= 六档里没有选到全体：自由移动时给这类名牌补一个完整预览框。
	if(Alpha > 0.0f && View.m_UseFrame)
	{
		CNamePlateData FrameData = Data;
		if(!Data.m_ShowName)
		{
			FrameData.m_ShowName = true;
			FrameData.m_ShowFriendMark = g_Config.m_ClNamePlatesFriendMark && GameClient()->m_aClients[ClientId].m_Friend;
			SetNameplateTitle(*GameClient(), FrameData, ClientId);
			FrameData.m_ShowClientId = g_Config.m_Debug || g_Config.m_ClNamePlatesIds;
			FrameData.m_ShowClan = g_Config.m_ClNamePlatesClan || (g_Config.m_QmWarList && g_Config.m_QmWarListShowClan && GameClient()->m_WarList.GetWarData(ClientId).m_WarClan);
		}

		CNamePlate &FrameNamePlate = m_pData->m_aNamePlateFrameReferences[ClientId];
		if(!FrameNamePlate.Update(*GameClient(), FrameData, &View.m_Metrics))
		{
			// 参考槽可能只更新了一半，本趟气泡不能再读取上一趟的借用布局。
			NamePlate.InvalidateLayout();
			return;
		}
		pLayoutReference = &FrameNamePlate;
	}

	if(!NamePlate.Update(*GameClient(), Data, &View.m_Metrics, pLayoutReference))
		return;
	if(Alpha > 0.0f)
	{
		// 昵称和战队行共用一块名牌的档位人数，只在真正绘制时计一次。
		if(Data.m_ShowName && Data.m_UseTextEffects && (g_Config.m_QmNameplateTextEffects & ~QM_TEXT_EFFECT_GRADIENT) != 0)
			View.m_Metrics.m_EffectLod.RecordPlate();
		NamePlate.Render(*GameClient(), Position - vec2(0.0f, (float)g_Config.m_ClNamePlatesOffset), pLayoutReference, &View.m_Metrics);
	}
}

static void BuildNamePlatePreviewData(CGameClient &This, int DummyIdx, SNameplatePreviewData &Data, bool ForceNameplateScopeAll = false)
{
	const float FontSize = NamePlateFontSize(g_Config.m_ClNamePlatesSize);
	const float FontSizeClan = NamePlateFontSize(g_Config.m_ClNamePlatesClanSize);
	const float FontSizeCoords = NamePlateFontSize(g_Config.m_ClNamePlatesCoordsSize);

	const float FontSizeDirection = NamePlateFontSize(g_Config.m_ClDirectionSize);
	const float FontSizeHookStrongWeak = NamePlateFontSize(g_Config.m_ClNamePlatesStrongSize);

	Data.m_InGame = false;
	const int LocalClientId = This.m_aLocalIds[DummyIdx];
	const bool InGame = This.Client()->State() == IClient::STATE_ONLINE || This.Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const bool HasLocalClient = InGame &&
				    LocalClientId >= 0 && LocalClientId < MAX_CLIENTS && This.m_aClients[LocalClientId].m_Active;
	Data.m_Color = NameplateTextColor(This, HasLocalClient ? LocalClientId : -1);
	Data.m_Color.a = 1.0f;
	const bool IsOwnPreview = DummyIdx == g_Config.m_ClDummy;
	// 主号与分身都属于本机，显示范围中的「自己」跟随当前操控连接。
	const bool NameplateScopeAllowsPreview = ForceNameplateScopeAll || ShouldShowQmNameplateName(g_Config.m_QmNameplateShowScope, IsOwnPreview, true);
	const bool CoordModuleAllowsPreview = g_Config.m_QmNameplateCoordsOwn != 0;

	Data.m_ShowName = NameplateScopeAllowsPreview;
	SetNameplateTitle(This, Data, HasLocalClient ? LocalClientId : -1);
	// 设置页预览必须展示当前选择的效果，不能受游戏中 Playing/Spectate/Demo scope 限制。
	Data.m_UseTextEffects = g_Config.m_QmNameplateTextEffectsEnabled != 0 && g_Config.m_QmNameplateTextEffects != 0;
	const char *pName = DummyIdx == 0 ? This.Client()->PlayerName() : This.Client()->DummyName();
	str_copy(Data.m_aName, str_utf8_skip_whitespaces(pName));
	str_utf8_trim_right(Data.m_aName);
	Data.m_FontSize = FontSize;

	if(!InGame && Data.m_ShowName && This.m_QmClient.TitleAuthenticated() &&
		(DummyIdx == 0 ? g_Config.m_QmShowMainTitle : g_Config.m_QmShowDummyTitle) &&
		(This.m_QmClient.TitleBoundName()[0] == '\0' || str_comp(This.m_QmClient.TitleBoundName(), pName) == 0))
	{
		// 离线时使用已保存的称号资料；在线时只展示游戏内已经收到的称号。
		str_copy(Data.m_aQmTitle, This.m_QmClient.TitleText());
		Data.m_TitleAppearance = This.m_QmClient.TitleProfileAppearance();
	}
	if(NameplateFreeMoveEnabled() && Data.m_ShowName && g_Config.m_QmShowNameplateTitle && !Data.m_DeveloperBadge && Data.m_aQmTitle[0] == '\0')
	{
		// 没有实际头衔时，仍可在预览中调整头衔位置。
		str_copy(Data.m_aQmTitle, Localize("Player titles"));
		Data.m_TitleAppearance = SQmTitleAppearance{};
	}
	Data.m_ShowFriendMark = Data.m_ShowName && g_Config.m_ClNamePlatesFriendMark && HasLocalClient && This.m_aClients[LocalClientId].m_Friend;

	Data.m_ShowClientId = Data.m_ShowName && (g_Config.m_Debug || g_Config.m_ClNamePlatesIds);
	Data.m_ClientId = DummyIdx;
	Data.m_ClientIdSeparateLine = g_Config.m_ClNamePlatesIdsSeparateLine;
	Data.m_FontSizeClientId = Data.m_ClientIdSeparateLine ? (NamePlateFontSize(g_Config.m_ClNamePlatesIdsSize)) : Data.m_FontSize;

	Data.m_ShowClan = Data.m_ShowName && g_Config.m_ClNamePlatesClan;
	const char *pClan = DummyIdx == 0 ? g_Config.m_PlayerClan : g_Config.m_ClDummyClan;
	str_copy(Data.m_aClan, str_utf8_skip_whitespaces(pClan));
	str_utf8_trim_right(Data.m_aClan);
	if(Data.m_aClan[0] == '\0')
		str_copy(Data.m_aClan, Localize("Clan Name"));
	Data.m_FontSizeClan = FontSizeClan;

	Data.m_ShowCoords = CoordModuleAllowsPreview;
	Data.m_ShowCoordX = Data.m_ShowCoords && g_Config.m_QmNameplateCoordX != 0;
	Data.m_ShowCoordY = Data.m_ShowCoords && g_Config.m_QmNameplateCoordY != 0;
	Data.m_Coords = vec2(12.34f + DummyIdx, 56.78f + DummyIdx);
	Data.m_FontSizeCoords = FontSizeCoords;
	Data.m_CoordXAlignHint = false;
	Data.m_CoordXAlignHintStrict = false;
	Data.m_CoordXAligned = false;
	Data.m_CoordXAlignColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmNameplateCoordXAlignHintColor));

	// Preview has no player info; treat the active dummy as local (mirrors pPlayerInfo->m_Local),
	// so Others/Only self show different direction across the two dummies.
	const bool PreviewIsLocal = DummyIdx == g_Config.m_ClDummy;
	switch(g_Config.m_ClShowDirection)
	{
	case 0: // Off
		Data.m_ShowDirection = false;
		break;
	case 1: // Others
		Data.m_ShowDirection = !PreviewIsLocal;
		break;
	case 2: // Everyone
		Data.m_ShowDirection = true;
		break;
	case 3: // Only self
		Data.m_ShowDirection = PreviewIsLocal;
		break;
	default:
		Data.m_ShowDirection = false;
		dbg_assert_failed("ShowDirectionConfig invalid");
	}
	// 预览用示例按键状态，便于拖动图标位置。
	Data.m_WaterIcons = SQmWaterInputDisplay::Resolve(g_Config).m_Icons;
	Data.m_DirLeft = Data.m_DirJump = Data.m_DirRight = true;
	Data.m_FontSizeDirection = FontSizeDirection;

	Data.m_FontSizeHookStrongWeak = FontSizeHookStrongWeak;
	Data.m_HookStrongWeakId = Data.m_ClientId;
	Data.m_HookStrongWeakRowHeight = qm_demo_display::Resolve(g_Config, false, false).m_StrongWeakRowHeight;
	Data.m_ShowHookStrongWeakId = NameplateScopeAllowsPreview && g_Config.m_ClNamePlatesStrong == 2;
	if(DummyIdx == g_Config.m_ClDummy)
	{
		Data.m_HookStrongWeakState = EHookStrongWeakState::NEUTRAL;
		Data.m_ShowHookStrongWeak = NameplateScopeAllowsPreview && (Data.m_ShowHookStrongWeakId || (g_Config.m_ClNamePlatesStrong > 0 && ShouldShowQmHookStrongWeakScope(g_Config.m_QmNameplateHookStrongWeakScope, true, false, false)));
	}
	else
	{
		Data.m_HookStrongWeakState = Data.m_HookStrongWeakId == 2 ? EHookStrongWeakState::STRONG : EHookStrongWeakState::WEAK;
		const bool Strong = Data.m_HookStrongWeakState == EHookStrongWeakState::STRONG;
		const bool Weak = Data.m_HookStrongWeakState == EHookStrongWeakState::WEAK;
		Data.m_ShowHookStrongWeak = NameplateScopeAllowsPreview && g_Config.m_ClNamePlatesStrong > 0 && ShouldShowQmHookStrongWeakScope(g_Config.m_QmNameplateHookStrongWeakScope, false, Strong, Weak);
	}

	Data.m_Dummy = DummyIdx != 0;
}

float CNamePlates::MeasurePreviewAreaHeight() const
{
	float MaxContentSpan = 0.0f;
	CQmNameplateUpdate Measurement;
	if(Measurement.Run([&] {
		   for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		   {
			   SNameplatePreviewData Data;
			   BuildNamePlatePreviewData(*GameClient(), Dummy, Data);
			   // 测量与绘制复用已有持久owner，异常不会销毁仍持有文字槽的临时名牌。
			   CNamePlate &PreviewPlate = m_pData->m_aPreviewNamePlates[Dummy];
			   CNamePlate *pFramePlate = nullptr;
			   if(NameplateFreeMoveEnabled() && !Data.m_ShowName)
			   {
				   SNameplatePreviewData FrameData;
				   BuildNamePlatePreviewData(*GameClient(), Dummy, FrameData, true);
				   CNamePlate &FramePlate = m_pData->m_aPreviewFrameReferences[Dummy];
				   if(!FramePlate.Update(*GameClient(), FrameData))
					   return false;
				   pFramePlate = &FramePlate;
			   }
			   if(!PreviewPlate.Update(*GameClient(), Data, nullptr, pFramePlate))
				   return false;
			   MaxContentSpan = std::max(MaxContentSpan, PreviewPlate.ContentSpan(pFramePlate));
		   }
		   return true;
	   }))
		m_pData->m_PreviewContentSpan = MaxContentSpan;
	// 失败时保留上次完整测量的高度；首次失败沿用不含文字的基础高度。
	return NAMEPLATE_PREVIEW_AREA_MARGIN * 2.0f + m_pData->m_PreviewContentSpan + (float)g_Config.m_ClNamePlatesOffset + NAMEPLATE_PREVIEW_TEE_SIZE / 2.0f;
}

void CNamePlates::RenderNamePlatePreview(const CUIRect &PreviewArea, int Dummy)
{
	SNameplatePreviewData Data;
	BuildNamePlatePreviewData(*GameClient(), Dummy, Data);
	CNamePlate &NamePlate = m_pData->m_aPreviewNamePlates[Dummy];

	CTeeRenderInfo TeeRenderInfo;
	if(Dummy == 0)
	{
		TeeRenderInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClPlayerSkin));
		TeeRenderInfo.ApplyColors(g_Config.m_ClPlayerUseCustomColor, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
	}
	else
	{
		TeeRenderInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClDummySkin));
		TeeRenderInfo.ApplyColors(g_Config.m_ClDummyUseCustomColor, g_Config.m_ClDummyColorBody, g_Config.m_ClDummyColorFeet);
	}
	TeeRenderInfo.m_Size = NAMEPLATE_PREVIEW_TEE_SIZE;

	CNamePlate *pFrameNamePlate = nullptr;
	if(NameplateFreeMoveEnabled() && !Data.m_ShowName)
	{
		SNameplatePreviewData FrameData;
		BuildNamePlatePreviewData(*GameClient(), Dummy, FrameData, true);
		CNamePlate &FrameNamePlate = m_pData->m_aPreviewFrameReferences[Dummy];
		if(!FrameNamePlate.Update(*GameClient(), FrameData))
			return;
		pFrameNamePlate = &FrameNamePlate;
	}
	if(!NamePlate.Update(*GameClient(), Data, nullptr, pFrameNamePlate))
		return;

	// 预览矩形既确定脚本体位置，也是自由移动时画出的可达边界。
	const vec2 TeeRenderPosition = vec2(PreviewArea.Center().x, PreviewArea.y + PreviewArea.h - NAMEPLATE_PREVIEW_AREA_MARGIN - NAMEPLATE_PREVIEW_TEE_SIZE / 2.0f);
	const vec2 NameplateBottomMiddle = TeeRenderPosition - vec2(0.0f, (float)g_Config.m_ClNamePlatesOffset);
	const bool HasFrame = NameplateFreeMoveEnabled();
	const vec2 FrameMin = vec2(PreviewArea.x + NAMEPLATE_PREVIEW_FRAME_INSET, PreviewArea.y + NAMEPLATE_PREVIEW_FRAME_INSET);
	const vec2 FrameMax = vec2(PreviewArea.x + PreviewArea.w - NAMEPLATE_PREVIEW_FRAME_INSET, PreviewArea.y + PreviewArea.h - NAMEPLATE_PREVIEW_FRAME_INSET);

	// tee looking towards cursor, and it is happy when you touch it
	const vec2 DeltaPosition = Ui()->MousePos() - TeeRenderPosition;
	const float Distance = length(DeltaPosition);
	const float InteractionDistance = 20.0f;
	const vec2 TeeDirection = Distance < InteractionDistance ? normalize(vec2(DeltaPosition.x, std::max(DeltaPosition.y, 0.5f))) : normalize(DeltaPosition);
	const int TeeEmote = Distance < InteractionDistance ? EMOTE_HAPPY : (Dummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes);
	RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeRenderInfo, TeeEmote, TeeDirection, TeeRenderPosition);
	if(NameplateFreeMoveEnabled())
	{
		std::array<SNameplateCoreRowRect, kNameplateCoreRowCount> aEditorRects;
		NamePlate.CollectCoreRowRects(NameplateBottomMiddle, aEditorRects, pFrameNamePlate);

		const vec2 MousePosition = Ui()->MousePos();
		ENameplateCoreRow HoveredRow = ENameplateCoreRow::NUM_ROWS;
		for(const SNameplateCoreRowRect &Rect : aEditorRects)
		{
			if(NameplateCoreRowRectContains(Rect, MousePosition))
				HoveredRow = Rect.m_Row;
		}

		if(m_pData->m_FreeMoveDragRow != ENameplateCoreRow::NUM_ROWS && !Ui()->MouseButton(0))
		{
			// 多选：按住已选中的方块原地松开 = 取消选中；拖动过则保留整组。
			if(g_Config.m_QmNameplateMultiSelect && m_pData->m_MultiSelectPressWasSelected && !m_pData->m_MultiSelectPressMoved)
				m_pData->m_aMultiSelect[(int)m_pData->m_FreeMoveDragRow] = false;
			m_pData->m_FreeMoveDragRow = ENameplateCoreRow::NUM_ROWS;
			m_pData->m_FreeMoveDragStartMouse = vec2(0.0f, 0.0f);
			m_pData->m_aFreeMoveDragStartOffsets.fill(vec2(0.0f, 0.0f));
			m_pData->m_MultiSelectPressWasSelected = false;
			m_pData->m_MultiSelectPressMoved = false;
			m_pData->m_DragGuideX = false;
			m_pData->m_DragGuideY = false;
		}

		// 多选关闭时清空选择，避免下次打开还留着上次的选中集合。
		if(!g_Config.m_QmNameplateMultiSelect)
		{
			m_pData->m_aMultiSelect.fill(false);
			m_pData->m_MultiSelectPressWasSelected = false;
			m_pData->m_MultiSelectPressMoved = false;
		}
		if(m_pData->m_FreeMoveDragRow == ENameplateCoreRow::NUM_ROWS && HoveredRow != ENameplateCoreRow::NUM_ROWS && Ui()->MouseButtonClicked(0) && Ui()->ActiveItem() == nullptr)
		{
			m_pData->m_FreeMoveDragRow = HoveredRow;
			m_pData->m_FreeMoveDragStartMouse = MousePosition;
			// 整组共享同一份按下快照：多选时被拖的是所有选中行，各自的起点都要记住。
			for(size_t RowIndex = 0; RowIndex < m_pData->m_aFreeMoveDragStartOffsets.size(); ++RowIndex)
			{
				int *pStartX = NameplateCoreRowOffsetX(static_cast<ENameplateCoreRow>(RowIndex), Dummy != 0);
				int *pStartY = NameplateCoreRowOffsetY(static_cast<ENameplateCoreRow>(RowIndex), Dummy != 0);
				m_pData->m_aFreeMoveDragStartOffsets[RowIndex] = vec2(pStartX != nullptr ? (float)*pStartX : 0.0f, pStartY != nullptr ? (float)*pStartY : 0.0f);
			}
			if(g_Config.m_QmNameplateMultiSelect)
			{
				// 按在未选中的方块上先把它并入选择，再整组拖动。
				m_pData->m_MultiSelectPressWasSelected = m_pData->m_aMultiSelect[(int)HoveredRow];
				m_pData->m_aMultiSelect[(int)HoveredRow] = true;
				m_pData->m_MultiSelectPressMouse = MousePosition;
				m_pData->m_MultiSelectPressMoved = false;
			}
		}

		if(m_pData->m_FreeMoveDragRow != ENameplateCoreRow::NUM_ROWS && Ui()->MouseButton(0))
		{
			// 被拖行在基准布局里的中心与尺寸（不含自身偏移），吸附与限制都以它为准。
			bool DragHasRow = false;
			bool DragFrameIgnored = false;
			vec2 DragFrameIgnoredMin = vec2(0.0f, 0.0f);
			vec2 DragFrameIgnoredMax = vec2(0.0f, 0.0f);
			vec2 DragRowCenter = vec2(0.0f, 0.0f);
			vec2 DragRowSize = vec2(0.0f, 0.0f);
			NamePlate.ComputeBaselineLayout(NameplateBottomMiddle, m_pData->m_FreeMoveDragRow,
				DragFrameIgnored, DragFrameIgnoredMin, DragFrameIgnoredMax,
				DragHasRow, DragRowCenter, DragRowSize, pFrameNamePlate);

			// 多选：整组选中行一起平移；没开多选时组里只有当前拖动的行。
			std::array<ENameplateCoreRow, kNameplateCoreRowCount> aDragRows{};
			bool aIsDragRow[kNameplateCoreRowCount] = {};
			int NumDragRows = 0;
			if(g_Config.m_QmNameplateMultiSelect)
			{
				for(size_t RowIndex = 0; RowIndex < m_pData->m_aMultiSelect.size(); ++RowIndex)
				{
					if(!m_pData->m_aMultiSelect[RowIndex])
						continue;
					aDragRows[NumDragRows++] = static_cast<ENameplateCoreRow>(RowIndex);
					aIsDragRow[RowIndex] = true;
				}
			}
			if(NumDragRows == 0)
			{
				aDragRows[NumDragRows++] = m_pData->m_FreeMoveDragRow;
				aIsDragRow[static_cast<size_t>(m_pData->m_FreeMoveDragRow)] = true;
			}

			// 位移范围与吸附都以画出来的预览框为准：方块不允许被拖出框。
			std::array<int, kNameplateCoreRowCount> aRowLimitMinX{};
			std::array<int, kNameplateCoreRowCount> aRowLimitMaxX{};
			std::array<int, kNameplateCoreRowCount> aRowLimitMinY{};
			std::array<int, kNameplateCoreRowCount> aRowLimitMaxY{};
			std::array<vec2, kNameplateCoreRowCount> aRowStartOffset{};
			// 整组当前外轮廓（基准矩形 + 按下时的偏移）。吸附按这个包围盒算：
			// 既支持横条这种不规则组合，也保证整组能贴住别的方块，而不是只有主拖行能对齐。
			vec2 GroupMin = vec2(1.0e9f, 1.0e9f);
			vec2 GroupMax = vec2(-1.0e9f, -1.0e9f);
			int DeltaMinX = NAMEPLATE_FREE_MOVE_OFFSET_MIN;
			int DeltaMaxX = NAMEPLATE_FREE_MOVE_OFFSET_MAX;
			int DeltaMinY = NAMEPLATE_FREE_MOVE_OFFSET_MIN;
			int DeltaMaxY = NAMEPLATE_FREE_MOVE_OFFSET_MAX;
			for(int DragIndex = 0; DragIndex < NumDragRows; ++DragIndex)
			{
				const ENameplateCoreRow Row = aDragRows[DragIndex];
				const size_t RowIndex = static_cast<size_t>(Row);
				// 基准是按下瞬间的快照，不是本帧的配置值；否则每帧都会把鼠标总位移重复叠加。
				aRowStartOffset[RowIndex] = m_pData->m_aFreeMoveDragStartOffsets[RowIndex];

				int RowMinX = NAMEPLATE_FREE_MOVE_OFFSET_MIN;
				int RowMaxX = NAMEPLATE_FREE_MOVE_OFFSET_MAX;
				int RowMinY = NAMEPLATE_FREE_MOVE_OFFSET_MIN;
				int RowMaxY = NAMEPLATE_FREE_MOVE_OFFSET_MAX;
				bool RowHasFrame = false;
				bool RowHasRow = false;
				vec2 RowFrameMin = vec2(0.0f, 0.0f);
				vec2 RowFrameMax = vec2(0.0f, 0.0f);
				vec2 RowCenter = vec2(0.0f, 0.0f);
				vec2 RowSize = vec2(0.0f, 0.0f);
				NamePlate.ComputeBaselineLayout(NameplateBottomMiddle, Row, RowHasFrame, RowFrameMin, RowFrameMax,
					RowHasRow, RowCenter, RowSize, pFrameNamePlate);
				if(HasFrame && RowHasRow)
				{
					const float MinX = FrameMin.x - (RowCenter.x - RowSize.x / 2.0f);
					const float MaxX = FrameMax.x - (RowCenter.x + RowSize.x / 2.0f);
					const float MinY = FrameMin.y - (RowCenter.y - RowSize.y / 2.0f);
					const float MaxY = FrameMax.y - (RowCenter.y + RowSize.y / 2.0f);
					// 行比框还宽/高时两条约束会交叉；交换后取并集，保证至少一条边留在框内，
					// 且零位移永远落在范围内（否则整组会因为一行放不下而完全拖不动）。
					RowMinX = std::max(RowMinX, round_to_int(std::min(MinX, MaxX)));
					RowMaxX = std::min(RowMaxX, round_to_int(std::max(MinX, MaxX)));
					RowMinY = std::max(RowMinY, round_to_int(std::min(MinY, MaxY)));
					RowMaxY = std::min(RowMaxY, round_to_int(std::max(MinY, MaxY)));
				}
				if(RowHasRow)
				{
					const vec2 CurrentMin = RowCenter - RowSize / 2.0f + aRowStartOffset[RowIndex];
					const vec2 CurrentMax = RowCenter + RowSize / 2.0f + aRowStartOffset[RowIndex];
					GroupMin = vec2(std::min(GroupMin.x, CurrentMin.x), std::min(GroupMin.y, CurrentMin.y));
					GroupMax = vec2(std::max(GroupMax.x, CurrentMax.x), std::max(GroupMax.y, CurrentMax.y));
				}
				aRowLimitMinX[RowIndex] = RowMinX;
				aRowLimitMaxX[RowIndex] = RowMaxX;
				aRowLimitMinY[RowIndex] = RowMinY;
				aRowLimitMaxY[RowIndex] = RowMaxY;
				DeltaMinX = std::max(DeltaMinX, RowMinX - round_to_int(aRowStartOffset[RowIndex].x));
				DeltaMaxX = std::min(DeltaMaxX, RowMaxX - round_to_int(aRowStartOffset[RowIndex].x));
				DeltaMinY = std::max(DeltaMinY, RowMinY - round_to_int(aRowStartOffset[RowIndex].y));
				DeltaMaxY = std::min(DeltaMaxY, RowMaxY - round_to_int(aRowStartOffset[RowIndex].y));
			}
			// 基准行缺失（理论上不会发生）时退回主拖行自己的框，保证仍可拖动。
			if(GroupMax.x <= GroupMin.x || GroupMax.y <= GroupMin.y)
			{
				if(DragHasRow)
				{
					GroupMin = DragRowCenter - DragRowSize / 2.0f;
					GroupMax = DragRowCenter + DragRowSize / 2.0f;
				}
				else
				{
					GroupMin = vec2(-1.0f, -1.0f);
					GroupMax = vec2(1.0f, 1.0f);
				}
			}
			if(DeltaMinX > DeltaMaxX)
				DeltaMinX = DeltaMaxX = 0;
			if(DeltaMinY > DeltaMaxY)
				DeltaMinY = DeltaMaxY = 0;

			const int RawDeltaX = round_to_int(MousePosition.x - m_pData->m_FreeMoveDragStartMouse.x);
			const int RawDeltaY = round_to_int(MousePosition.y - m_pData->m_FreeMoveDragStartMouse.y);
			const bool CanSnap = HasFrame;
			SQmSnapTarget aSnapTargetsX[64];
			SQmSnapTarget aSnapTargetsY[64];
			int NumSnapTargetsX = 0;
			int NumSnapTargetsY = 0;
			if(CanSnap)
			{
				// 预览框只给三条对齐线：贴框外沿的落点不可达，夹到边界只会变成死角。
				NumSnapTargetsX = QmAppendAlignSnapTargets(aSnapTargetsX, 0, (int)std::size(aSnapTargetsX), GroupMin.x, GroupMax.x, FrameMin.x, FrameMax.x);
				NumSnapTargetsY = QmAppendAlignSnapTargets(aSnapTargetsY, 0, (int)std::size(aSnapTargetsY), GroupMin.y, GroupMax.y, FrameMin.y, FrameMax.y);
				// 其它行参与吸附；整组一起移动的行互相之间不吸附。
				for(const SNameplateCoreRowRect &Rect : aEditorRects)
				{
					if(!Rect.m_Visible || aIsDragRow[static_cast<size_t>(Rect.m_Row)])
						continue;
					if(Rect.m_Max.x - Rect.m_Min.x <= 0.5f || Rect.m_Max.y - Rect.m_Min.y <= 0.5f)
						continue;
					NumSnapTargetsX = QmAppendBoundsSnapTargets(aSnapTargetsX, NumSnapTargetsX, (int)std::size(aSnapTargetsX), GroupMin.x, GroupMax.x, Rect.m_Min.x, Rect.m_Max.x);
					NumSnapTargetsY = QmAppendBoundsSnapTargets(aSnapTargetsY, NumSnapTargetsY, (int)std::size(aSnapTargetsY), GroupMin.y, GroupMax.y, Rect.m_Min.y, Rect.m_Max.y);
				}
				// 候选与拖动量都在「位移」空间：整组包围盒已经含按下时的偏移，
				// 对齐量直接就是本次拖动要补的位移，不再和行自身的绝对偏移混算。
				NumSnapTargetsX = QmFilterSnapTargets(aSnapTargetsX, NumSnapTargetsX, (float)DeltaMinX, (float)DeltaMaxX);
				NumSnapTargetsY = QmFilterSnapTargets(aSnapTargetsY, NumSnapTargetsY, (float)DeltaMinY, (float)DeltaMaxY);
			}

			int DeltaX = std::clamp(RawDeltaX, DeltaMinX, DeltaMaxX);
			int DeltaY = std::clamp(RawDeltaY, DeltaMinY, DeltaMaxY);
			m_pData->m_DragGuideX = false;
			m_pData->m_DragGuideY = false;
			if(CanSnap)
			{
				const SQmSnapAxisResult SnapX = QmSnapAxisToTargets((float)RawDeltaX, aSnapTargetsX, NumSnapTargetsX, NAMEPLATE_FREE_MOVE_SNAP_DISTANCE, (float)DeltaMinX, (float)DeltaMaxX);
				const SQmSnapAxisResult SnapY = QmSnapAxisToTargets((float)RawDeltaY, aSnapTargetsY, NumSnapTargetsY, NAMEPLATE_FREE_MOVE_SNAP_DISTANCE, (float)DeltaMinY, (float)DeltaMaxY);
				DeltaX = round_to_int(SnapX.m_Value);
				DeltaY = round_to_int(SnapY.m_Value);
				m_pData->m_DragGuideX = SnapX.m_HasGuide;
				m_pData->m_DragGuideXPosition = SnapX.m_Guide;
				m_pData->m_DragGuideY = SnapY.m_HasGuide;
				m_pData->m_DragGuideYPosition = SnapY.m_Guide;
			}

			for(int DragIndex = 0; DragIndex < NumDragRows; ++DragIndex)
			{
				const size_t RowIndex = static_cast<size_t>(aDragRows[DragIndex]);
				int *pRowOffsetX = NameplateCoreRowOffsetX(aDragRows[DragIndex], Dummy != 0);
				int *pRowOffsetY = NameplateCoreRowOffsetY(aDragRows[DragIndex], Dummy != 0);
				if(pRowOffsetX != nullptr)
					*pRowOffsetX = std::clamp(round_to_int(aRowStartOffset[RowIndex].x) + DeltaX, aRowLimitMinX[RowIndex], aRowLimitMaxX[RowIndex]);
				if(pRowOffsetY != nullptr)
					*pRowOffsetY = std::clamp(round_to_int(aRowStartOffset[RowIndex].y) + DeltaY, aRowLimitMinY[RowIndex], aRowLimitMaxY[RowIndex]);
			}
			if(g_Config.m_QmNameplateMultiSelect && length(MousePosition - m_pData->m_MultiSelectPressMouse) > 3.0f)
				m_pData->m_MultiSelectPressMoved = true;
			NamePlate.CollectCoreRowRects(NameplateBottomMiddle, aEditorRects, pFrameNamePlate);
		}

		const bool DraggingAnyRow = m_pData->m_FreeMoveDragRow != ENameplateCoreRow::NUM_ROWS;
		const bool HoveringFrame = HasFrame && NameplatePointInFrame(MousePosition, FrameMin, FrameMax);
		// 多选有选中项时一直显示框与选中底色，鼠标移出预览也能看清选了哪些。
		const bool MultiSelectActive = g_Config.m_QmNameplateMultiSelect && std::any_of(m_pData->m_aMultiSelect.begin(), m_pData->m_aMultiSelect.end(), [](bool Selected) { return Selected; });
		const bool ShowEditorFrame = DraggingAnyRow || HoveringFrame || MultiSelectActive;
		if(ShowEditorFrame)
		{
			Graphics()->TextureClear();
			if(HasFrame)
			{
				// 直角四条线会在圆角处戳到背景外面，这里改成与背景同心的圆角描边。
				SRoundedSurfaceParams FrameSurface;
				FrameSurface.m_Radius = std::max(0.0f, ui_token::radius::CARD - NAMEPLATE_PREVIEW_FRAME_INSET);
				FrameSurface.m_BorderWidth = 1.0f;
				FrameSurface.m_BorderOnly = true;
				DrawRoundedSurface(Ui(), CUIRect{FrameMin.x, FrameMin.y, FrameMax.x - FrameMin.x, FrameMax.y - FrameMin.y},
					ui_token::color::COLOR_TRANSPARENT, ColorRGBA(0.35f, 0.75f, 1.0f, 0.38f), FrameSurface);

				if(DraggingAnyRow)
				{
					// 辅助线覆盖整个预览底框而不是内缩的边界框，贴合落点在边缘时也能看清。
					const ColorRGBA GuideColor = QmDragGuideColor();
					if(m_pData->m_DragGuideX)
						QmDrawDragGuideLine(Graphics(), m_pData->m_DragGuideXPosition, PreviewArea.y, m_pData->m_DragGuideXPosition, PreviewArea.y + PreviewArea.h, GuideColor);
					if(m_pData->m_DragGuideY)
						QmDrawDragGuideLine(Graphics(), PreviewArea.x, m_pData->m_DragGuideYPosition, PreviewArea.x + PreviewArea.w, m_pData->m_DragGuideYPosition, GuideColor);
				}
			}

			SRoundedSurfaceParams RowSurface;
			RowSurface.m_Radius = 4.0f;
			RowSurface.m_Corners = IGraphics::CORNER_ALL;
			for(const SNameplateCoreRowRect &Rect : aEditorRects)
			{
				if(!Rect.m_Visible)
					continue;
				const bool Dragging = m_pData->m_FreeMoveDragRow == Rect.m_Row;
				const bool Hovered = HoveredRow == Rect.m_Row;
				const bool Selected = g_Config.m_QmNameplateMultiSelect && m_pData->m_aMultiSelect[(int)Rect.m_Row];
				ColorRGBA RowColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f);
				if(Selected)
					RowColor = ColorRGBA(0.25f, 0.85f, 1.0f, 0.16f);
				if(Dragging)
					RowColor = ColorRGBA(0.25f, 0.85f, 1.0f, 0.26f);
				else if(Hovered)
					RowColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.14f);
				DrawRoundedSurface(Ui(), CUIRect{Rect.m_Min.x, Rect.m_Min.y, Rect.m_Max.x - Rect.m_Min.x, Rect.m_Max.y - Rect.m_Min.y}, RowColor, ColorRGBA(), RowSurface);
			}
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		}
	}
	else
	{
		m_pData->m_FreeMoveDragRow = ENameplateCoreRow::NUM_ROWS;
		m_pData->m_DragGuideX = false;
		m_pData->m_DragGuideY = false;
	}
	NamePlate.Render(*GameClient(), NameplateBottomMiddle, pFrameNamePlate);
}

void CNamePlates::RenderNamePlateTextPreview(const vec2 PositionBottomMiddle, const char *pText, const int Slot)
{
	if(pText == nullptr || Slot < 0 || Slot >= 3)
		return;
	SNameplatePreviewData Data;
	Data.m_InGame = false;
	Data.m_Dummy = false;
	Data.m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	Data.m_ShowName = true;
	Data.m_UseTextEffects = g_Config.m_QmNameplateTextEffectsEnabled != 0 && g_Config.m_QmNameplateTextEffects != 0;
	str_copy(Data.m_aName, pText);
	Data.m_FontSize = NamePlateFontSize(g_Config.m_ClNamePlatesSize);
	Data.m_ShowFriendMark = false;
	Data.m_ShowClientId = false;
	Data.m_ShowClan = false;
	Data.m_ShowCoords = false;
	Data.m_ShowDirection = false;
	Data.m_ShowHookStrongWeak = false;
	Data.m_ShowHookStrongWeakId = false;
	Data.m_ClientId = Slot;
	CNamePlate &NamePlate = m_pData->m_aPreviewLabelPlates[Slot];
	if(!NamePlate.Update(*GameClient(), Data))
		return;
	NamePlate.Render(*GameClient(), PositionBottomMiddle);
}

static void PrepareNameplateMetrics(CGameClient &Client, SNameplateMetrics &Metrics, float Top, float Bottom)
{
	Metrics.m_Layout = Client.TextRender()->GetTextContainerLayout();
#if defined(CONF_PLATFORM_MACOS)
	Metrics.m_PhysicalAlignment = QmNameplateUsesPhysicalPixelAlignment(Client.Graphics()->ScreenHiDPIScale(), true);
#endif
	Metrics.m_FontSize = NamePlateFontSize(g_Config.m_ClNamePlatesSize);
	Metrics.m_FontSizeClientId = g_Config.m_ClNamePlatesIdsSeparateLine ? (NamePlateFontSize(g_Config.m_ClNamePlatesIdsSize)) : Metrics.m_FontSize;
	Metrics.m_FontSizeClan = NamePlateFontSize(g_Config.m_ClNamePlatesClanSize);
	Metrics.m_FontSizeCoords = NamePlateFontSize(g_Config.m_ClNamePlatesCoordsSize);
	Metrics.m_FontSizeHookStrongWeak = NamePlateFontSize(g_Config.m_ClNamePlatesStrongSize);
	Metrics.m_FontSizeDirection = NamePlateFontSize(g_Config.m_ClDirectionSize);
	Metrics.m_aaOffsets[0] = NameplateCoreRowOffsets(false);
	Metrics.m_aaOffsets[1] = NameplateDummyOffsetsActive(true) ? NameplateCoreRowOffsets(true) : Metrics.m_aaOffsets[0];
	float RefWidth;
	Client.Graphics()->CalcScreenParams(Client.Graphics()->GameScreenAspect(), 1.0f, &RefWidth, &Metrics.m_ReferenceHeight);
	if(Bottom > Top && Metrics.m_ReferenceHeight > 0.0f)
	{
		const float WorldHeight = Bottom - Top;
		Metrics.m_ScreenHeight = Client.Graphics()->ScreenHeight();
		Metrics.m_PixelsPerUnit = Metrics.m_ScreenHeight / WorldHeight;
		const float SamplingScale = QmNameplateSmallTextSamplingScale(Metrics.m_FontSize, Metrics.m_PixelsPerUnit);
		Metrics.m_Sampling.emplace(SamplingScale * Metrics.m_ReferenceHeight / WorldHeight, Metrics.m_ScreenHeight / Metrics.m_ReferenceHeight,
			QM_NAMEPLATE_BAKE_DENSITY_LOG_GRID, Client.m_Camera.m_Zooming, Metrics.m_ReferenceHeight / WorldHeight, Client.m_Snap.m_SpecInfo.m_Active && Client.m_MultiView.IsActivated());
	}
}

void CNamePlates::BeginNamePlateViewFrame()
{
	// 影子查看模式不经过普通世界的 OnRender，单独结算文本密度与重建预算。
	auto &Metrics = m_pData->m_ViewMetrics;
	Metrics = {};
	const auto Screen = Graphics()->GetScreen();
	PrepareNameplateMetrics(*GameClient(), Metrics, Screen.m_TopLeft.y, Screen.m_BottomRight.y);
	if(!Graphics()->HudCapture())
		Metrics.m_Viewport = SQmNameplateViewport::From(Screen.m_TopLeft, Screen.m_BottomRight, Graphics()->ScreenSize());
	m_pData->m_ViewHookRowHeight = qm_demo_display::Resolve(g_Config, true, false).m_StrongWeakRowHeight;
}

void CNamePlates::RenderNamePlateView(const SQmNamePlateView &View)
{
	if(View.m_Slot < 0 || View.m_Slot >= QM_NAMEPLATE_VIEW_SLOT_COUNT)
		return;
	if(!View.m_ShowName && !View.m_ShowDirection && !View.m_ShowHookStrongWeak && !View.m_ShowHookStrongWeakId)
		return;
	CNamePlateData Data{};
	Data.m_InGame = true;
	Data.m_Virtual = true;
	Data.m_Dummy = View.m_Dummy;
	const auto &Metrics = m_pData->m_ViewMetrics;
	Data.m_ClientId = -1;
	Data.m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	Data.m_ShowName = View.m_ShowName && View.m_pName != nullptr && View.m_pName[0] != '\0';
	Data.m_UseTextEffects = false;
	if(Data.m_ShowName)
		Data.m_pName = View.m_pName;
	Data.m_FontSize = Metrics.m_FontSize;
	Data.m_ShowFriendMark = false;
	Data.m_ShowClientId = false;
	Data.m_ShowClan = false;
	Data.m_ShowCoords = false;
	Data.m_ShowSpeedupReverseGo = false;
	Data.m_ShowDirection = View.m_ShowDirection;
	Data.m_DirLeft = View.m_DirLeft;
	Data.m_DirJump = View.m_DirJump;
	Data.m_DirRight = View.m_DirRight;
	Data.m_FontSizeDirection = Metrics.m_FontSizeDirection;
	Data.m_HookStrongWeakRowHeight = m_pData->m_ViewHookRowHeight;
	Data.m_ShowHookStrongWeak = View.m_ShowHookStrongWeak;
	Data.m_HookStrongWeakState = View.m_HookStrongWeakRelation > 0 ? EHookStrongWeakState::STRONG :
				     View.m_HookStrongWeakRelation < 0 ? EHookStrongWeakState::WEAK :
									 EHookStrongWeakState::NEUTRAL;
	Data.m_ShowHookStrongWeakId = View.m_ShowHookStrongWeakId;
	Data.m_HookStrongWeakId = View.m_HookStrongWeakId;
	Data.m_FontSizeHookStrongWeak = Metrics.m_FontSizeHookStrongWeak;
	auto &pNamePlate = m_pData->m_apViewNamePlates[View.m_Slot];
	if(!pNamePlate)
		pNamePlate = std::make_unique<CNamePlate>();
	if(pNamePlate->Update(*GameClient(), Data, &Metrics))
		pNamePlate->Render(*GameClient(), View.m_PositionBottomMiddle, nullptr, &Metrics);
}

void CNamePlates::ResetNamePlates()
{
	for(CNamePlate &NamePlate : m_pData->m_aNamePlates)
		NamePlate.Reset(*GameClient());
	for(CNamePlate &NamePlate : m_pData->m_aNamePlateFrameReferences)
		NamePlate.Reset(*GameClient());
	for(CNamePlate &NamePlate : m_pData->m_aPreviewNamePlates)
		NamePlate.Reset(*GameClient());
	for(CNamePlate &NamePlate : m_pData->m_aPreviewFrameReferences)
		NamePlate.Reset(*GameClient());
	for(CNamePlate &NamePlate : m_pData->m_aPreviewLabelPlates)
		NamePlate.Reset(*GameClient());
	for(auto &pNamePlate : m_pData->m_apViewNamePlates)
	{
		if(pNamePlate)
			pNamePlate->Reset(*GameClient());
		pNamePlate.reset();
	}
	m_pData->StopTracking();
}

void CNamePlates::SetChatBubble(int ClientId, const char *pText, const SQmChatEmojiMessage &Emoji, int64_t Start)
{
	m_pData->m_Inbox.Publish(ClientId, pText, Emoji, Start, Start + time_freq() * g_Config.m_QmChatBubbleDuration);
}

void CNamePlates::ClearChatBubble(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_pData->m_Inbox.Clear(ClientId);
	// 角色退出和重连复用同一个槽，下一位玩家必须重新应用隐私规则。
	m_pData->m_aLabels[ClientId] = {};
	if(m_pData->m_aChatBubbleAnim[ClientId].NeedsReset())
		m_pData->m_PendingReset.insert(ClientId);
	m_pData->m_aCoordXAlign[ClientId] = {};
	m_pData->m_Aligned.erase(ClientId);
}

void CNamePlates::ResetChatBubbleAnimState(int ClientId, bool IsDestructing)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	SChatBubbleAnimState &AnimState = m_pData->m_aChatBubbleAnim[ClientId];
	if(IsDestructing)
	{
		AnimState.Reset(*TextRender());
		return;
	}
	CQmChatBubbleFrame Frame;
	if(Frame.Run([&] {
		AnimState.ResetForReuse(*TextRender(), [&] {
			ResetChatBubbleTracks(GameClient()->UiRuntimeV2()->AnimRuntime(), ChatBubbleAnimNodeKey(ClientId));
		});
	}))
		m_pData->m_PendingReset.erase(ClientId);
	else
		m_pData->m_PendingReset.insert(ClientId);
}

void CNamePlates::RenderChatBubble(const SView &View, vec2 Position, int ClientId, float Alpha)
{
	if(!std::isfinite(Alpha) || Alpha < 0.0f || m_pData->m_PendingReset.contains(ClientId))
		return;

	CQmChatBubbleFrame Frame;
	Frame.Run([&] {
		const auto &Message = m_pData->m_Inbox.Message(ClientId);
		auto &AnimState = m_pData->m_aChatBubbleAnim[ClientId];
		const int64_t Now = time();
		const bool IsTyping = View.m_pInput && GameClient()->m_Snap.m_LocalClientId == ClientId;
		const char *pBubbleText = IsTyping ? View.m_pInput : Message.Visible(Now) ? Message.m_aText : nullptr;
		const bool HasSourceText = pBubbleText && pBubbleText[0] != '\0';
		CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
		const uint64_t NodeKey = ChatBubbleAnimNodeKey(ClientId);
		const auto AnimationReady = [&] { return AnimRuntime.GetValue(NodeKey, EUiAnimProperty::ALPHA, -1.0f) >= -0.5f; };
		if(!AnimState.PrepareAnimation(*TextRender(), HasSourceText, AnimationReady, [&] { ResetChatBubbleTracks(AnimRuntime, NodeKey); }))
		{
			AnimState.FinishFade(*TextRender());
			m_pData->m_Inbox.Sleep(ClientId);
			return;
		}
		if(HasSourceText)
			AnimState.PrepareContent(Message, IsTyping ? pBubbleText : nullptr);

		const auto BubbleStyle = qm_chat_bubble::StyleFromConfig(g_Config.m_QmChatBubbleStyle);
		const bool IsCloud = BubbleStyle == qm_chat_bubble::EStyle::CLOUD;
		const float ExitDuration = IsCloud ? qm_chat_bubble::CloudExitDuration(static_cast<float>(Message.m_Expire - Message.m_Start) / time_freq()) : 1.0f;
		const bool TimedDisappearWindow = HasSourceText && !IsTyping && (Message.m_Expire - Now <= time_freq() * ExitDuration);
		const bool NewTimedBubble = HasSourceText && !IsTyping && Message.m_Start != AnimState.m_LastChatBubbleStartTick;

		const bool BecameVisible = HasSourceText && !AnimState.m_LastVisible;
		if((BecameVisible || NewTimedBubble) && !IsCloud)
		{
			SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::ALPHA, 0.0f);
			SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::SCALE, 0.82f);
			SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::POS_Y, 8.0f);
			if(IsTyping)
				SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::WIDTH, 0.0f);
			AnimState.m_LastTargetAlpha = std::numeric_limits<float>::quiet_NaN();
			AnimState.m_LastTargetScale = std::numeric_limits<float>::quiet_NaN();
			AnimState.m_LastTargetSlide = std::numeric_limits<float>::quiet_NaN();
			AnimState.m_LastTargetFillChars = std::numeric_limits<float>::quiet_NaN();
		}

		float TargetAlpha = HasSourceText ? Alpha : 0.0f;
		float TargetScale = 1.0f;
		float TargetSlideOffset = 0.0f;
		float AlphaDuration = IsCloud ? 0.48f : (HasSourceText ? 0.20f : 0.16f);
		float TransformDuration = HasSourceText ? 0.24f : 0.16f;

		if(TimedDisappearWindow)
		{
			TargetAlpha = 0.0f;
			AlphaDuration = ExitDuration;
			TransformDuration = ExitDuration;
			int AnimationType = IsCloud ? 0 : g_Config.m_QmChatBubbleAnimation;
			switch(AnimationType)
			{
			case 1:
				TargetScale = 0.2f;
				break;
			case 2:
				TargetSlideOffset = 50.0f;
				break;
			case 0:
			default:
				break;
			}
		}

		const float ResolvedAlpha = ResolveChatBubbleAnimValue(AnimRuntime, NodeKey, EUiAnimProperty::ALPHA, TargetAlpha, AlphaDuration, EEasing::EASE_OUT, AnimState.m_LastTargetAlpha);
		const EEasing ScaleEasing = HasSourceText && !TimedDisappearWindow ? EEasing::EASE_OUT_BACK : EEasing::EASE_OUT;
		const float ResolvedScale = IsCloud ? 1.0f : ResolveChatBubbleAnimValue(AnimRuntime, NodeKey, EUiAnimProperty::SCALE, TargetScale, TransformDuration, ScaleEasing, AnimState.m_LastTargetScale);
		const float AnimSlideOffset = IsCloud ? 0.0f : ResolveChatBubbleAnimValue(AnimRuntime, NodeKey, EUiAnimProperty::POS_Y, TargetSlideOffset, TransformDuration, EEasing::EASE_OUT, AnimState.m_LastTargetSlide);
		if(!std::isfinite(ResolvedAlpha) || !std::isfinite(ResolvedScale) || !std::isfinite(AnimSlideOffset))
		{
			AnimState.m_Initialized = false;
			return;
		}
		const float BubbleAlpha = std::clamp(ResolvedAlpha, 0.0f, Alpha);
		const float AnimScale = std::max(0.0f, ResolvedScale);
		const float CloudAssembly = Alpha > 0.0f ? BubbleAlpha / Alpha : 0.0f;

		const auto &EmojiMessage = AnimState.m_CachedEmojiMessage;
		const auto &EmojiRenderer = GameClient()->m_QmChatEmoji;
		const bool TypingEmoji = IsTyping && EmojiRenderer.CanRender(EmojiMessage.m_Single);
		const int RenderCharCount = AnimState.m_CachedCharacters;
		int DisplayCharacters = RenderCharCount;

		if(IsTyping && !TypingEmoji)
		{
			const float TargetFillChars = static_cast<float>(RenderCharCount);
			const float CurrentFillChars = AnimRuntime.GetValue(NodeKey, EUiAnimProperty::WIDTH, TargetFillChars);
			if(!std::isfinite(CurrentFillChars))
			{
				AnimState.m_Initialized = false;
				return;
			}
			const float DeltaChars = std::abs(TargetFillChars - CurrentFillChars);
			float FillDuration = std::clamp(DeltaChars * 0.035f, 0.05f, 0.25f);
			if(TargetFillChars < CurrentFillChars)
				FillDuration = 0.08f;
			const float AnimatedFillChars = ResolveChatBubbleAnimValue(AnimRuntime, NodeKey, EUiAnimProperty::WIDTH, TargetFillChars, FillDuration, EEasing::EASE_OUT, AnimState.m_LastTargetFillChars);
			const auto VisibleChars = QmChatBubbleVisibleCharacters(AnimatedFillChars, RenderCharCount);
			if(!VisibleChars)
			{
				AnimState.m_Initialized = false;
				return;
			}
			DisplayCharacters = *VisibleChars;
		}
		else
		{
			SetUiPresentationStateValue(AnimRuntime, NodeKey, EUiAnimProperty::WIDTH, static_cast<float>(RenderCharCount));
			AnimState.m_LastTargetFillChars = std::numeric_limits<float>::quiet_NaN();
		}

		// 动画请求全部准备成功后再推进这些标记，失败仍能重试入场初始化。
		if(NewTimedBubble)
			AnimState.m_LastChatBubbleStartTick = Message.m_Start;
		AnimState.m_LastVisible = HasSourceText;
		AnimState.m_LastTyping = IsTyping;
		if(BubbleAlpha <= 0.001f)
		{
			if(!HasSourceText)
			{
				AnimState.FinishFade(*TextRender());
				m_pData->m_Inbox.Sleep(ClientId);
			}
			return;
		}

		if(!(in_range(Position.x, View.m_X0 - 400, View.m_X1 + 400) && in_range(Position.y, View.m_Y0 - 400, View.m_Y1 + 400)))
			return;

		const bool RenderChatEmoji = IsTyping ? TypingEmoji : EmojiRenderer.CanRender(EmojiMessage.m_Single);
		const uint32_t InlineEmojiMask = !IsTyping && EmojiMessage.m_Single == EQmChatEmoji::NONE ? EmojiRenderer.ReadyMask(EmojiMessage.m_Mask) : 0;
		const char *pDisplayText = AnimState.m_aCachedText;
		char aAnimatedText[sizeof(AnimState.m_aCachedText)];
		if(DisplayCharacters < RenderCharCount)
		{
			str_utf8_copy_num(aAnimatedText, pDisplayText, sizeof(aAnimatedText), DisplayCharacters);
			pDisplayText = aAnimatedText;
		}

		// Map to interface coordinates for text rendering (fixed zoom)
		CQmChatBubbleRenderContext Context(*TextRender(), *Graphics());
		Context.Apply([&] { Graphics()->MapScreenToInterface(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y); });

		// Get interface screen bounds (fixed regardless of zoom)
		float InterfaceX0, InterfaceY0, InterfaceX1, InterfaceY1;
		Graphics()->GetScreen(&InterfaceX0, &InterfaceY0, &InterfaceX1, &InterfaceY1);
		float InterfaceHeight = InterfaceY1 - InterfaceY0;

		// Keep bubble sizing in screen space so rapid camera zoom does not force
		// a full text relayout every frame.
		const float FontSize = static_cast<float>(g_Config.m_QmChatBubbleFontSize);
		const float MaxWidth = qm_chat_bubble::MAX_TEXT_WIDTH;

		// Anchor bubble to the top of the nameplate plus default nameplate spacing.
		float NameplateTopWorldY = Position.y - (float)g_Config.m_ClNamePlatesOffset;
		const vec2 NameplateBottomMiddleWorld = Position - vec2(0.0f, (float)g_Config.m_ClNamePlatesOffset);
		const CNamePlate &NamePlate = m_pData->m_aNamePlates[ClientId];
		if(NamePlate.IsInitialized())
		{
			const CNamePlate &Reference = m_pData->m_aNamePlateFrameReferences[ClientId];
			const bool UseFrame = View.m_UseFrame && Reference.IsInitialized();
			NameplateTopWorldY = NamePlate.TopY(NameplateBottomMiddleWorld, UseFrame ? &Reference : nullptr, View.m_Metrics);
		}
		const auto Anchor = QmChatBubbleProjectAnchor({View.m_X0, View.m_Y0, View.m_X1, View.m_Y1},
			{InterfaceX0, InterfaceY0, InterfaceX1, InterfaceY1}, vec2(Position.x, NameplateTopWorldY));
		if(!Anchor || (!RenderChatEmoji && !QmChatBubbleTextSizeSafe(FontSize, InterfaceHeight, Graphics()->ScreenHeight())))
			return;

		const bool UseTextContainer = !RenderChatEmoji && InlineEmojiMask == 0 && !IsTyping && std::abs(AnimScale - 1.0f) <= 0.001f;
		if(RenderChatEmoji || InlineEmojiMask != 0)
		{
			if(AnimState.HasTextResources())
				AnimState.ClearLayout(*TextRender());
		}
		else if(!IsTyping)
			AnimState.PrepareLayout(*TextRender(), FontSize, MaxWidth, pDisplayText);

		float TextHeight = 0.0f;
		float TextWidth = 0.0f;
		if(RenderChatEmoji)
		{
			TextHeight = QmChatEmojiBubbleDisplaySize(FontSize);
			TextWidth = TextHeight;
		}
		else if(IsTyping || InlineEmojiMask != 0)
		{
			CTextCursor MeasureCursor;
			MeasureCursor.m_FontSize = FontSize;
			MeasureCursor.m_LineWidth = MaxWidth;
			MeasureCursor.m_Flags = 0;
			if(InlineEmojiMask != 0)
				AnimState.LayoutInlineEmojis(MeasureCursor, InlineEmojiMask, [&](const char *pSegment, int Length) { TextRender()->TextEx(&MeasureCursor, pSegment, Length); }, [](EQmChatEmoji, const CUIRect &) {});
			else
				TextRender()->TextEx(&MeasureCursor, pDisplayText, -1);
			TextHeight = MeasureCursor.Height();
			TextWidth = MeasureCursor.m_LongestLineWidth;
		}
		else
		{
			TextHeight = AnimState.m_CachedTextHeight;
			TextWidth = AnimState.m_CachedTextWidth;
		}

		const bool CachedContent = UseTextContainer && AnimState.m_TextContainerIndex.Valid();
		const auto Geometry = QmChatBubbleGeometry(*Anchor, vec2(TextWidth, TextHeight), AnimScale, AnimSlideOffset, DEFAULT_PADDING, CachedContent, FontSize, BubbleStyle);
		if(!Geometry)
			return;
		float DrawFontSize = FontSize, DrawLineWidth = MaxWidth;
		if(!RenderChatEmoji && !CachedContent)
		{
			DrawFontSize = FontSize * AnimScale;
			DrawLineWidth = MaxWidth * AnimScale;
			if(!std::isfinite(DrawLineWidth) || !QmChatBubbleTextSizeSafe(DrawFontSize, InterfaceHeight, Graphics()->ScreenHeight()))
				return;
		}

		const float ConfigAlpha = g_Config.m_QmChatBubbleAlpha / 100.0f;
		const ColorRGBA BgColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmChatBubbleBgColor, true));
		auto BubbleColors = qm_chat_bubble::Palette(BubbleStyle, g_Config.m_QmChatBubbleCustomColors != 0, BgColor,
			color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmChatBubbleTextColor, false)), (IsCloud ? Alpha : BubbleAlpha) * ConfigAlpha);
		Frame.BeginDrawing();
		if(IsCloud)
		{
			RenderCloudBubble(Geometry->m_Layout, BubbleColors, CloudAssembly);
			BubbleColors.m_Text.a *= qm_chat_bubble::CloudTextOpacity(CloudAssembly);
		}
		else
			qm_chat_bubble::Render(Graphics(), Geometry->m_Layout, BubbleColors);

		if(RenderChatEmoji)
		{
			EmojiRenderer.Render(
				EmojiMessage.m_Single,
				Geometry->m_ContentPosition.x, Geometry->m_ContentPosition.y,
				Geometry->m_ContentSize.x, Geometry->m_ContentSize.y,
				BubbleColors.m_Text.a);
		}
		else
		{
			const ColorRGBA TextColor = BubbleColors.m_Text;

			ColorRGBA OutlineColor = TextRender()->DefaultTextOutlineColor();
			OutlineColor.a *= (g_Config.m_QmChatBubbleCustomColors || BubbleStyle == qm_chat_bubble::EStyle::DEFAULT) ? TextColor.a : 0.0f;

			TextRender()->TextColor(TextColor);
			TextRender()->TextOutlineColor(OutlineColor);

			if(CachedContent)
			{
				TextRender()->RenderTextContainer(AnimState.m_TextContainerIndex, TextColor, OutlineColor, Geometry->m_ContentPosition.x, Geometry->m_ContentPosition.y);
			}
			else
			{
				CTextCursor Cursor;
				Cursor.m_FontSize = DrawFontSize;
				Cursor.m_LineWidth = DrawLineWidth;
				Cursor.m_Flags = TEXTFLAG_RENDER;
				Cursor.SetPosition(Geometry->m_ContentPosition);
				if(InlineEmojiMask != 0)
				{
					AnimState.LayoutInlineEmojis(Cursor, InlineEmojiMask, [&](const char *pSegment, int Length) { TextRender()->TextEx(&Cursor, pSegment, Length); }, [&](EQmChatEmoji Emoji, const CUIRect &Rect) { EmojiRenderer.Render(Emoji, Rect.x, Rect.y, Rect.w, Rect.h, TextColor.a); });
				}
				else
					qm_chat_bubble::RenderText(TextRender(), Cursor, pDisplayText, TextColor, OutlineColor);
			}
		}

		Context.Finish();
	});
}

void CNamePlates::OnRender()
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
		return;
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

#if defined(CONF_VIDEORECORDER)
	const bool VideoRendering = IVideo::Current() != nullptr;
#else
	const bool VideoRendering = false;
#endif
	// 回放中按键显示改读回放专用选项；非回放保留本地「录像读真实值」的语义。
	const bool DemoPlayback = Client()->State() == IClient::STATE_DEMOPLAYBACK;
	const auto DisplaySettings = qm_demo_display::Resolve(g_Config, DemoPlayback, VideoRendering);
	int ShowDirection = NameplateRenderValue(ConfigManager(), &g_Config.m_ClShowDirection);
	if(DemoPlayback)
		ShowDirection = DisplaySettings.m_Direction;
#if defined(CONF_VIDEORECORDER)
	else if(VideoRendering)
		ShowDirection = g_Config.m_ClVideoShowDirection;
#endif
	const bool ShowCoordXAlignHint = g_Config.m_QmNameplateCoordXAlignHint || g_Config.m_QmNameplateCoordXAlignHintStrict;
	const bool ShowCoords = (NameplateRenderValue(ConfigManager(), &g_Config.m_QmNameplateCoords) || NameplateRenderValue(ConfigManager(), &g_Config.m_QmNameplateCoordsOwn)) &&
				(NameplateRenderValue(ConfigManager(), &g_Config.m_QmNameplateCoordX) || NameplateRenderValue(ConfigManager(), &g_Config.m_QmNameplateCoordY));
	const int NameplateScope = NameplateRenderValue(ConfigManager(), &g_Config.m_QmNameplateShowScope);
	const bool RenderNames = NameplateScope != QM_NAMEPLATE_SHOW_SCOPE_OFF;
	const bool RenderClan = g_Config.m_ClNamePlatesClan || (g_Config.m_QmWarList && g_Config.m_QmWarListShowClan);
	const bool RenderClientIds = g_Config.m_Debug || g_Config.m_ClNamePlatesIds;
	// 回放的强弱钩改成独立档位；调试模式下回放不强行显示（避免导出画面被调试标记污染）。
	const bool RenderStrongWeak = DisplaySettings.StrongWeakEnabled();
	const bool RenderTClientExtras = g_Config.m_QmNameplatePingCircle || g_Config.m_QmNameplateCountry || g_Config.m_QmNameplateSkins || (g_Config.m_QmWarList && g_Config.m_QmWarListReason);
	const bool RenderDirection = ShowDirection != 0;
	const bool RenderWaterIcons = !DemoPlayback && SQmWaterInputDisplay::Resolve(g_Config).HasIcons();
	const bool RenderRegularNameplates = RenderNames || RenderClan || RenderClientIds || RenderStrongWeak || RenderTClientExtras || RenderDirection || RenderWaterIcons || ShowCoords || ShowCoordXAlignHint;
	const bool RenderSpeedupHint = GameClient()->m_QmSpeedupReverseHint.Active() && !GetQmFocusModeDecisions().m_HideNameplates;
	const bool RenderNameplates = RenderRegularNameplates || RenderSpeedupHint;
	// 退服和缩放产生的资源清理可能失败。只重试尚未清完的槽位，复用 ID 前不画旧动画。
	for(int Id : m_pData->m_PendingReset)
		ResetChatBubbleAnimState(Id);
	const bool BubblesEnabled = g_Config.m_QmChatBubble != 0 && !FocusModeHidesChat() && !GameClient()->m_FastPractice.Enabled();
	const char *pInput = BubblesEnabled && GameClient()->m_Chat.IsActive() ? GameClient()->m_Chat.GetInputText() : nullptr;
	if(pInput && pInput[0] != '\0')
		m_pData->m_Inbox.Preview(GameClient()->m_Snap.m_LocalClientId);
	else
		pInput = nullptr;
	const auto &Bubbles = m_pData->m_Inbox.Candidates();
	const bool RenderChatBubbles = BubblesEnabled && !Bubbles.empty();
	const bool RenderFreezeWakeupPopups = GameClient()->HasFreezeWakeupPopups();
	if(!RenderNameplates && !RenderChatBubbles && !RenderFreezeWakeupPopups)
		return;

	if(RenderNameplates || RenderChatBubbles)
	{
		const auto &Scene = GameClient()->Scene();
		const auto &Spec = GameClient()->m_Snap.m_SpecInfo;
		const bool Following = Spec.m_Active && !GameClient()->m_MultiView.IsActivated() && Spec.m_SpectatorId != SPEC_FREEVIEW;
		SView View{DisplaySettings, NameplateScope, Following ? Spec.m_SpectatorId : GameClient()->m_Snap.m_LocalClientId,
			DemoPlayback, NameplateFreeMoveEnabled() && NameplateScope != QM_NAMEPLATE_SHOW_SCOPE_ALL, 0, 0, 0, 0, pInput};
		if(!g_Config.m_ClNamePlatesAlways)
			View.m_CursorWorld = GameClient()->m_Controls.DisplayCursorWorldPos();
		Graphics()->GetScreen(&View.m_X0, &View.m_Y0, &View.m_X1, &View.m_Y1);
		auto &Metrics = View.m_Metrics;
		PrepareNameplateMetrics(*GameClient(), Metrics, View.m_Y0, View.m_Y1);
		Metrics.m_AlignColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmNameplateCoordXAlignHintColor));
		Metrics.m_Labels = scoreboard_score::SLabelScope::Current(*GameClient(), g_Config.m_QmStreamerFilterWords != 0);
		if(RenderNameplates)
		{
			if(!Graphics()->HudCapture())
				Metrics.m_Viewport = SQmNameplateViewport::From({View.m_X0, View.m_Y0}, {View.m_X1, View.m_Y1}, Graphics()->ScreenSize());
			Metrics.m_EffectPadding = QmNameplateTextEffectPadding(g_Config.m_QmNameplateTextEffects, g_Config.m_QmNameplateTextBorderRange, g_Config.m_QmNameplateTextGlowRange);
			Metrics.m_EffectLod = m_pData->m_EffectLod;
			const int FullDraws = QmNameplateEffectFullDraws(g_Config.m_QmNameplateTextEffectsEnabled ? g_Config.m_QmNameplateTextEffects : 0,
				g_Config.m_QmNameplateTextBorderRange, g_Config.m_QmNameplateTextGlowRange);
			const int Budget = Metrics.m_EffectLod.Begin(g_Config.m_QmNameplateEffectAutoLod != 0, FullDraws, g_Config.m_QmNameplateEffectLodThreshold);
			Metrics.m_EffectStyle = BuildQmNameplateTextStyle(*GameClient(), Budget);
			UpdateCoordXAlignFrameState();
		}

		const auto RenderPlayer = [&](int i) {
			const CNetObj_PlayerInfo *pInfo = GameClient()->m_Snap.m_apPlayerInfos[i];
			// Each player can also have a spectator char whose name plate is displayed independently
			const bool FollowedCharacterWillRender = Following && Spec.m_SpectatorId == i && Scene.Characters().Contains(i);
			if(Scene.SpectatorCharacters().Contains(i) && RenderRegularNameplates && !FollowedCharacterWillRender)
			{
				RenderNamePlateGame(View, Scene.SpectatorPosition(i), pInfo, 0.4f, true);
			}
			if(!Scene.Characters().Contains(i) || Scene.Character(i).m_PredictedDead || GameClient()->m_aClients[i].m_IsVolleyBall)
				return;
			const bool ShowPlate = RenderRegularNameplates || (RenderSpeedupHint && GameClient()->m_QmSpeedupReverseHint.IsTrackedCharacter(i));
			const bool ShowBubble = RenderChatBubbles && Bubbles.contains(i);
			if(!ShowPlate && !ShowBubble)
				return;
			const vec2 Position = Scene.Position(i);
			// 只有气泡时也要更新它所依附的名牌高度。
			RenderNamePlateGame(View, Position, pInfo, ShowPlate ? 1.0f : 0.0f);
			if(ShowBubble)
				RenderChatBubble(View, Position, i, GameClient()->OtherTeamAlpha(i));
		};

		if(RenderNameplates)
		{
			for(const int Id : Scene.Players())
				RenderPlayer(Id);
			m_pData->m_EffectLod = Metrics.m_EffectLod;
		}
		else
		{
			for(const int Id : Bubbles)
				if(Scene.Players().Contains(Id))
					RenderPlayer(Id);
		}
	}

	if(RenderFreezeWakeupPopups)
		GameClient()->RenderFreezeWakeupPopups();
}

void CNamePlates::OnWindowResize()
{
	ResetNamePlates();
	for(int i = 0; i < MAX_CLIENTS; ++i)
		ResetChatBubbleAnimState(i);
}

void CNamePlates::OnInit()
{
	m_pData->m_CloudRenderer.Init(Graphics());
}

void CNamePlates::OnGraphicsResourcesReset()
{
	m_pData->m_CloudRenderer.Init(Graphics());
}

void CNamePlates::RenderCloudBubble(const qm_chat_bubble::SLayout &Layout, const qm_chat_bubble::SPalette &Colors, float Assembly)
{
	m_pData->m_CloudRenderer.Render(Graphics(), Layout, Colors, Assembly);
}

void CNamePlates::OnShutdown()
{
	m_pData->m_EffectLod = {};
	m_pData->m_CloudRenderer.Shutdown(Graphics());
	ResetNamePlates();
	for(int i = 0; i < MAX_CLIENTS; ++i)
		ResetChatBubbleAnimState(i, true);
}

CNamePlates::CNamePlates() :
	m_pData(new CNamePlates::CNamePlatesData()) {}

CNamePlates::~CNamePlates()
{
	delete m_pData;
}
