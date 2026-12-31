/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_TEXTRENDER_H
#define ENGINE_TEXTRENDER_H
#include "kernel.h"

#include <base/color.h>

#include <engine/graphics.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

enum
{
	TEXTFLAG_RENDER = 1 << 0,
	TEXTFLAG_DISALLOW_NEWLINE = 1 << 1,
	TEXTFLAG_STOP_AT_END = 1 << 2,
	TEXTFLAG_ELLIPSIS_AT_END = 1 << 3,
};

// 后台字形任务的上限：启动预热、空闲预热和单次文本排队共用同一容量。
// 队列满时最近字形游标必须停住，不能把 REJECTED 条目当成已处理。
inline constexpr size_t QM_GLYPH_WORKER_PENDING_CAPACITY = 1024;

enum ETextAlignment
{
	TEXTALIGN_LEFT = 0,
	TEXTALIGN_CENTER = 1 << 1,
	TEXTALIGN_RIGHT = 1 << 2,
	TEXTALIGN_TOP = 0, // this is also 0, so the default alignment is top-left
	TEXTALIGN_MIDDLE = 1 << 3,
	TEXTALIGN_BOTTOM = 1 << 4,

	TEXTALIGN_TL = TEXTALIGN_TOP | TEXTALIGN_LEFT,
	TEXTALIGN_TC = TEXTALIGN_TOP | TEXTALIGN_CENTER,
	TEXTALIGN_TR = TEXTALIGN_TOP | TEXTALIGN_RIGHT,
	TEXTALIGN_ML = TEXTALIGN_MIDDLE | TEXTALIGN_LEFT,
	TEXTALIGN_MC = TEXTALIGN_MIDDLE | TEXTALIGN_CENTER,
	TEXTALIGN_MR = TEXTALIGN_MIDDLE | TEXTALIGN_RIGHT,
	TEXTALIGN_BL = TEXTALIGN_BOTTOM | TEXTALIGN_LEFT,
	TEXTALIGN_BC = TEXTALIGN_BOTTOM | TEXTALIGN_CENTER,
	TEXTALIGN_BR = TEXTALIGN_BOTTOM | TEXTALIGN_RIGHT,

	TEXTALIGN_MASK_HORIZONTAL = TEXTALIGN_LEFT | TEXTALIGN_CENTER | TEXTALIGN_RIGHT,
	TEXTALIGN_MASK_VERTICAL = TEXTALIGN_TOP | TEXTALIGN_MIDDLE | TEXTALIGN_BOTTOM,
};

enum ETextRenderFlags
{
	TEXT_RENDER_FLAG_NO_X_BEARING = 1 << 0,
	TEXT_RENDER_FLAG_NO_Y_BEARING = 1 << 1,
	TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH = 1 << 2,
	TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT = 1 << 3,
	TEXT_RENDER_FLAG_KERNING = 1 << 4,
	TEXT_RENDER_FLAG_NO_OVERSIZE = 1 << 5,
	TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING = 1 << 6,
	TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE = 1 << 7,
	TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD = 1 << 8,
	// text is only rendered once and then discarded (a hint for buffer creation)
	TEXT_RENDER_FLAG_ONE_TIME_USE = 1 << 9,
	// 名牌独立缓存：连续描边、无 hinting，世界字号不跟随栅格取整。
	TEXT_RENDER_FLAG_QM_NAMEPLATE = 1 << 10,
	// 字号按浮点使用：字形仍按物理像素整档光栅化（缓存不膨胀），但绘制尺寸取原字号，
	// 于是字号连续变化时是平滑缩放而不是逐档跳。用于需要字号过渡的 HUD 文本。
	TEXT_RENDER_FLAG_QM_FLOAT_FONT_SIZE = 1 << 11,
	// 保留像素级字形排版，绘制容器时允许亚像素平移。
	TEXT_RENDER_FLAG_QM_SUBPIXEL_OFFSET = 1 << 12,
};

enum class EFontPreset
{
	DEFAULT_FONT,
	ICON_FONT,
	ICON_FONT_BOLD,
	ICON_FONT_FILL,
};

struct STextContainerLayout
{
	vec2 m_PixelScale{};
	unsigned m_RenderFlags = 0;
	EFontPreset m_FontPreset = EFontPreset::DEFAULT_FONT;
	// 预览和图标字重可直接换面，不一定清空图集。仅用于比较身份，不借出字体对象。
	uintptr_t m_PreviewFace = 0;
	uintptr_t m_IconFace = 0;

	bool operator==(const STextContainerLayout &Other) const
	{
		return m_PixelScale == Other.m_PixelScale && m_RenderFlags == Other.m_RenderFlags &&
		       m_FontPreset == Other.m_FontPreset && m_PreviewFace == Other.m_PreviewFace &&
		       (m_FontPreset == EFontPreset::DEFAULT_FONT || m_IconFace == Other.m_IconFace);
	}
};

namespace FontIcons
{
	// Stable names keep the call sites independent from the icon font's codepoints.
	[[maybe_unused]] inline constexpr const char *FONT_ICON_PLUS = "\xEE\x8F\x94";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_MINUS = "\xEE\x8C\xAA";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_LOCK = "\xEE\x8B\xBA";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_MAGNIFYING_GLASS = "\xEE\x8C\x8C";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_HEART = "\xEE\x8A\xA8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_HEART_CRACK = "\xEE\xAF\xA8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_STAR = "\xEE\x91\xAA";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_XMARK = "\xEE\x93\xB6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CIRCLE = "\xEE\x86\x8A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CHECK = "\xEE\x86\x82";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROW_ROTATE_LEFT = "\xEE\x80\xB8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROW_ROTATE_RIGHT = "\xEE\x80\xB6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FLAG_CHECKERED = "\xEE\xA8\xB8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_BAN = "\xEE\x8F\x9E";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CIRCLE_CHEVRON_DOWN = "\xEE\x84\x9E";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_DOWNLOAD_SIMPLE = "\xEE\x88\x8C";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_KEY = "\xEE\x8B\x96";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_LANGUAGE = "\xEE\x92\xA2";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_SQUARE_MINUS = "\xEE\xB5\x8C";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_SQUARE_PLUS = "\xEE\xB5\x8A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_SORT_UP = "\xEE\x91\x84";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_SORT_DOWN = "\xEE\x91\x86";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_TRIANGLE_EXCLAMATION = "\xEE\x93\xA0";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_HOUSE = "\xEE\x8B\x82";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_BOOKMARK = "\xEE\x83\xA8";
	// 置顶：Phosphor arrow-line-up（箭头 + 上方一横），U+E066。
	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROW_LINE_UP = "\xEE\x81\xA6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_NEWSPAPER = "\xEE\x8D\x84";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_POWER_OFF = "\xEE\x8F\x9A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_GEAR = "\xEE\x89\xB0";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_PEN_TO_SQUARE = "\xEE\x8E\xB4";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CLAPPERBOARD = "\xEE\xA3\x82";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_EARTH_AMERICAS = "\xEE\x8A\x8C";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_NETWORK_WIRED = "\xEE\xB7\x9E";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_LIST_UL = "\xEE\x8B\xB0";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_INFO = "\xEE\x8B\x8E";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_TERMINAL = "\xEE\x91\xBE";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_USER = "\xEE\x93\x82";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_SLASH = "\xEE\x9B\x92";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_PLAY = "\xEE\x8F\x90";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_PAUSE = "\xEE\x8E\x9E";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_STOP = "\xEE\x91\xAC";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CHEVRON_LEFT = "\xEE\x84\xB8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CHEVRON_RIGHT = "\xEE\x84\xBA";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CHEVRON_UP = "\xEE\x84\xBC";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CHEVRON_DOWN = "\xEE\x84\xB6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_BACKWARD = "\xEE\x96\xA4";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FORWARD = "\xEE\x96\xA6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_RIGHT_FROM_BRACKET = "\xEE\x90\xAA";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_RIGHT_TO_BRACKET = "\xEE\x90\xA8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE = "\xEE\x97\x9E";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_BACKWARD_STEP = "\xEE\x96\xA4";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FORWARD_STEP = "\xEE\x96\xA6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_BACKWARD_FAST = "\xEE\x9A\xA8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FORWARD_FAST = "\xEE\x9A\xA6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_KEYBOARD = "\xEE\x8B\x98";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_ELLIPSIS = "\xEE\x87\xBE";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_FOLDER = "\xEE\x89\x8A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FOLDER_OPEN = "\xEE\x89\x96";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FOLDER_TREE = "\xEE\x99\xBC";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FILM = "\xEE\x9E\x92";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_VIDEO = "\xEE\x9D\x80";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_MAP = "\xEE\x8C\x9A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_IMAGE = "\xEE\x8B\x8A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_MUSIC = "\xEE\x8D\x80";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_FILE = "\xEE\x88\xB0";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_PENCIL = "\xEE\x8E\xAE";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_COPY = "\xEE\x87\x8A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_TRASH = "\xEE\x92\xA6";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROWS_LEFT_RIGHT = "\xEE\x82\xA0";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROWS_UP_DOWN = "\xEE\xAC\x84";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CIRCLE_PLAY = "\xEE\x8F\x92";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_BORDER_ALL = "\xEE\x8A\x96";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_EYE = "\xEE\x88\xA0";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_EYE_SLASH = "\xEE\x88\xA4";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_EYE_DROPPER = "\xEE\x95\xA8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_COMMENT = "\xEE\x85\x9C";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_COMMENT_SLASH = "\xEE\x85\x9E";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_DICE_ONE = "\xEE\x87\xB2";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_DICE_TWO = "\xEE\x87\xB8";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_DICE_THREE = "\xEE\x87\xB6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_DICE_FOUR = "\xEE\x87\xB0";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_DICE_FIVE = "\xEE\x87\xAE";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_DICE_SIX = "\xEE\x87\xB4";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_LAYER_GROUP = "\xEE\x91\xA6";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_UNDO = "\xEE\x82\x8A";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_REDO = "\xEE\x82\x8C";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_ARROWS_ROTATE = "\xEE\x82\x94";
	[[maybe_unused]] inline constexpr const char *FONT_ICON_QUESTION = "\xEE\x8F\xA8";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_CAMERA = "\xEE\x84\x8E";

	// TClient
	[[maybe_unused]] inline constexpr const char *FONT_ICON_USERS = "\xEE\x93\x96";

	[[maybe_unused]] inline constexpr const char *FONT_ICON_MICROPHONE = "\xEE\x8C\xA6";

	// 连接质量分档（灵动岛连接状态）：Phosphor cell-signal 家族官方码位。
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CELL_SIGNAL_HIGH = "\xEE\x85\x84"; // U+E144
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CELL_SIGNAL_MEDIUM = "\xEE\x85\x88"; // U+E148
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CELL_SIGNAL_LOW = "\xEE\x85\x86"; // U+E146
	[[maybe_unused]] inline constexpr const char *FONT_ICON_CELL_SIGNAL_NONE = "\xEE\x85\x8A"; // U+E14A

	// 全部图标字形，供图标字体自检与测试遍历使用；新增 FONT_ICON_* 常量时必须同步加入。
	inline constexpr const char *FONT_ICON_ALL[] = {
		FONT_ICON_MICROPHONE,
		FONT_ICON_CELL_SIGNAL_HIGH,
		FONT_ICON_CELL_SIGNAL_MEDIUM,
		FONT_ICON_CELL_SIGNAL_LOW,
		FONT_ICON_CELL_SIGNAL_NONE,
		FONT_ICON_PLUS,
		FONT_ICON_MINUS,
		FONT_ICON_LOCK,
		FONT_ICON_MAGNIFYING_GLASS,
		FONT_ICON_HEART,
		FONT_ICON_HEART_CRACK,
		FONT_ICON_STAR,
		FONT_ICON_XMARK,
		FONT_ICON_CIRCLE,
		FONT_ICON_CHECK,
		FONT_ICON_ARROW_ROTATE_LEFT,
		FONT_ICON_ARROW_ROTATE_RIGHT,
		FONT_ICON_FLAG_CHECKERED,
		FONT_ICON_BAN,
		FONT_ICON_CIRCLE_CHEVRON_DOWN,
		FONT_ICON_DOWNLOAD_SIMPLE,
		FONT_ICON_KEY,
		FONT_ICON_LANGUAGE,
		FONT_ICON_SQUARE_MINUS,
		FONT_ICON_SQUARE_PLUS,
		FONT_ICON_SORT_UP,
		FONT_ICON_SORT_DOWN,
		FONT_ICON_TRIANGLE_EXCLAMATION,
		FONT_ICON_HOUSE,
		FONT_ICON_BOOKMARK,
		FONT_ICON_ARROW_LINE_UP,
		FONT_ICON_NEWSPAPER,
		FONT_ICON_POWER_OFF,
		FONT_ICON_GEAR,
		FONT_ICON_PEN_TO_SQUARE,
		FONT_ICON_CLAPPERBOARD,
		FONT_ICON_EARTH_AMERICAS,
		FONT_ICON_NETWORK_WIRED,
		FONT_ICON_LIST_UL,
		FONT_ICON_INFO,
		FONT_ICON_TERMINAL,
		FONT_ICON_USER,
		FONT_ICON_SLASH,
		FONT_ICON_PLAY,
		FONT_ICON_PAUSE,
		FONT_ICON_STOP,
		FONT_ICON_CHEVRON_LEFT,
		FONT_ICON_CHEVRON_RIGHT,
		FONT_ICON_CHEVRON_UP,
		FONT_ICON_CHEVRON_DOWN,
		FONT_ICON_BACKWARD,
		FONT_ICON_FORWARD,
		FONT_ICON_RIGHT_FROM_BRACKET,
		FONT_ICON_RIGHT_TO_BRACKET,
		FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE,
		FONT_ICON_BACKWARD_STEP,
		FONT_ICON_FORWARD_STEP,
		FONT_ICON_BACKWARD_FAST,
		FONT_ICON_FORWARD_FAST,
		FONT_ICON_KEYBOARD,
		FONT_ICON_ELLIPSIS,
		FONT_ICON_FOLDER,
		FONT_ICON_FOLDER_OPEN,
		FONT_ICON_FOLDER_TREE,
		FONT_ICON_FILM,
		FONT_ICON_VIDEO,
		FONT_ICON_MAP,
		FONT_ICON_IMAGE,
		FONT_ICON_MUSIC,
		FONT_ICON_FILE,
		FONT_ICON_PENCIL,
		FONT_ICON_COPY,
		FONT_ICON_TRASH,
		FONT_ICON_ARROWS_LEFT_RIGHT,
		FONT_ICON_ARROWS_UP_DOWN,
		FONT_ICON_CIRCLE_PLAY,
		FONT_ICON_BORDER_ALL,
		FONT_ICON_EYE,
		FONT_ICON_EYE_SLASH,
		FONT_ICON_EYE_DROPPER,
		FONT_ICON_COMMENT,
		FONT_ICON_COMMENT_SLASH,
		FONT_ICON_DICE_ONE,
		FONT_ICON_DICE_TWO,
		FONT_ICON_DICE_THREE,
		FONT_ICON_DICE_FOUR,
		FONT_ICON_DICE_FIVE,
		FONT_ICON_DICE_SIX,
		FONT_ICON_LAYER_GROUP,
		FONT_ICON_UNDO,
		FONT_ICON_REDO,
		FONT_ICON_ARROWS_ROTATE,
		FONT_ICON_QUESTION,
		FONT_ICON_CAMERA,
		FONT_ICON_USERS,
	};
}

enum ETextCursorSelectionMode
{
	// ignore any kind of selection
	TEXT_CURSOR_SELECTION_MODE_NONE = 0,
	// calculates the selection based on the mouse press and release cursor position
	TEXT_CURSOR_SELECTION_MODE_CALCULATE,
	// sets the selection based on the character start and end count(these values have to be decoded character offsets)
	TEXT_CURSOR_SELECTION_MODE_SET,
};

enum ETextCursorCursorMode
{
	// ignore any kind of cursor
	TEXT_CURSOR_CURSOR_MODE_NONE = 0,
	// calculates the cursor based on the mouse release cursor position
	TEXT_CURSOR_CURSOR_MODE_CALCULATE,
	// sets the cursor based on the current character (this value has to be decoded character offset)
	TEXT_CURSOR_CURSOR_MODE_SET,
};

struct STextBoundingBox
{
	float m_X;
	float m_Y;
	float m_W;
	float m_H;
	// 单行内最大字符可见高度与行数：供垂直对齐做"视觉居中"修正
	//（与 DoLabel 测量路径的 m_pMaxCharacterHeightInLine 同源）。
	// 多行时调用方不应使用 m_MaxCharacterHeight。
	float m_MaxCharacterHeight = 0.0f;
	int m_LineCount = 1;

	float Right() const { return m_X + m_W; }
	float Bottom() const { return m_Y + m_H; }
	vec2 Size() const { return vec2(m_W, m_H); }
	void MoveBy(vec2 Offset)
	{
		m_X += Offset.x;
		m_Y += Offset.y;
	}
};

struct STextSweepParams
{
	int m_Line = 0;
	float m_Progress = 0.0f;
	float m_HalfWidth = 1.0f;
	float m_Slant = 0.0f;
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	// 非负值按已排版字符的实际位置定位光带，自动选择对应行。
	float m_CharacterProgress = -1.0f;
};

struct STextGlyphFill
{
	// 取色坐标为码点序号加字形内横向进度，以及字形内纵向进度。
	float (*m_pfnLift)(int Character, const void *pContext) = nullptr;
	bool m_UseOutlineTexture = false;
};

// Allow to render multi colored text in one go without having to call TextEx() multiple times.
// Needed to allow multi colored multi line texts
struct STextColorSplit
{
	int m_CharIndex; // Which index within the text should the split occur
	int m_Length; // How long is the split
	ColorRGBA m_Color; // The color the text should be starting from m_CharIndex
	// QmClient：字符内横向渐变的右边缘色。默认等于 m_Color，此时顶点色与旧行为逐字节一致。
	ColorRGBA m_ColorEnd;

	bool operator==(const STextColorSplit &) const = default;

	STextColorSplit(int CharIndex, int Length, const ColorRGBA &Color) :
		m_CharIndex(CharIndex), m_Length(Length), m_Color(Color), m_ColorEnd(Color) {}

	// QmClient：显式指定左右边缘色，使单个字符内部产生横向渐变。
	STextColorSplit(int CharIndex, int Length, const ColorRGBA &Color, const ColorRGBA &ColorEnd) :
		m_CharIndex(CharIndex), m_Length(Length), m_Color(Color), m_ColorEnd(ColorEnd) {}
};

// QmClient：逐字符顶点变换，用于浮动和缩放回弹。
// 变换只作用于渲染顶点，不参与布局、断行、选区与光标计算，因此文字宽度和对齐保持稳定。
struct STextCharOffset
{
	int m_CharIndex; // 文本中的字符序号，与 STextColorSplit 使用同一套序号
	float m_XOffset;
	float m_YOffset;
	float m_Scale;

	bool operator==(const STextCharOffset &) const = default;

	STextCharOffset(int CharIndex, float XOffset, float YOffset, float Scale = 1.0f) :
		m_CharIndex(CharIndex), m_XOffset(XOffset), m_YOffset(YOffset), m_Scale(Scale) {}

	vec2 TransformVertex(vec2 Position, vec2 Center) const
	{
		// 默认比例沿用原顶点坐标，避免影响既有浮动效果的像素对齐。
		if(m_Scale != 1.0f)
			Position = Center + (Position - Center) * m_Scale;
		return Position + vec2(m_XOffset, m_YOffset);
	}
};

class CTextCursor
{
public:
	bool operator==(const CTextCursor &) const = default;

	int m_Flags = TEXTFLAG_RENDER;
	int m_LineCount = 1;
	int m_GlyphCount = 0;
	int m_CharCount = 0;
	int m_MaxLines = 0;

	float m_StartX = 0.0f;
	float m_StartY = 0.0f;
	float m_LineWidth = -1.0f;
	float m_X = 0.0f;
	float m_Y = 0.0f;
	float m_MaxCharacterHeight = 0.0f;
	float m_LongestLineWidth = 0.0f;
	bool m_CalculateVisualBoundingBox = false;
	// 按需缓存实际绘制的行范围，用于逐行扫光。
	bool m_TrackLineRanges = false;
	// 仅在需要按码点绘制动态效果时登记字形，隐式启用行范围。
	bool m_TrackGlyphPositions = false;
	bool m_HasVisualBoundingBox = false;
	float m_VisualLeft = 0.0f;
	float m_VisualRight = 0.0f;
	float m_VisualTop = 0.0f;
	float m_VisualBottom = 0.0f;

	float m_FontSize = 0.0f;
	float m_AlignedFontSize = 0.0f;
	float m_LineSpacing = 0.0f;
	float m_AlignedLineSpacing = 0.0f;

	ETextCursorSelectionMode m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_NONE;
	float m_SelectionHeightFactor = 1.0f;

	// these coordinates are respected if selection mode is set to calculate @see ETextCursorSelectionMode
	vec2 m_PressMouse = vec2(0.0f, 0.0f);
	// these coordinates are respected if selection/cursor mode is set to calculate @see ETextCursorSelectionMode / @see ETextCursorCursorMode
	vec2 m_ReleaseMouse = vec2(0.0f, 0.0f);

	// note m_SelectionStart can be bigger than m_SelectionEnd, depending on how the mouse cursor was dragged
	// also note, that these are the character offsets decoded
	int m_SelectionStart = 0;
	int m_SelectionEnd = 0;

	// 多行输入用 UTF-8 字节偏移区分换行两侧的编辑位置。
	bool m_UseByteOffsets = false;
	ETextCursorCursorMode m_CursorMode = TEXT_CURSOR_CURSOR_MODE_NONE;
	bool m_ForceCursorRendering = false;
	// 输入框独立绘制光标，避免闪烁命令影响后续提交的文本命令。
	bool m_RenderCursor = true;
	// 输入框独立绘制选区，避免临时选择 quad 容器改变后续文本命令状态。
	bool m_RenderSelection = true;
	std::vector<IGraphics::CQuadItem> m_vSelectionQuads;
	// note this is the decoded character offset
	int m_CursorCharacter = -1;
	vec2 m_CursorRenderedPosition = vec2(-1.0f, -1.0f);
	bool m_HasCursorRenderedPosition = false;

	/**
	 * Whether the text was truncated with @link TEXTFLAG_STOP_AT_END @endlink or @link TEXTFLAG_ELLIPSIS_AT_END @endlink being set.
	 */
	bool m_Truncated = false;
	// 短单行动画可在软重建时沿用未经偏移的网格。排版输入改变时仍完整排版。
	bool m_ReuseAnimatedLayout = false;

	// Color splits of the cursor to allow multicolored text
	std::vector<STextColorSplit> m_vColorSplits;
	// 渐变取色仅在同步创建字形顶点时调用；上下文须存活到 TextEx/CreateTextContainer 返回。
	using FColorSampler = ColorRGBA (*)(vec2 Position, const void *pContext);
	FColorSampler m_pfnColorSampler = nullptr;
	const void *m_pColorSamplerContext = nullptr;
	int m_ColorSamplerColumns = 8;
	int m_ColorSamplerRows = 8;

	// QmClient：逐字符顶点偏移。按字符序号升序排列且覆盖每个字符，未偏移的字符填 0，
	// 否则游标推进方式（顺序消费）会与字符错位。
	std::vector<STextCharOffset> m_vCharOffsets;

	// 内联定义：测试目标不链 text.cpp，但 qm_title_badge.h 等内联路径会引用本方法。
	float Height() const
	{
		return m_LineCount * (m_AlignedFontSize + m_AlignedLineSpacing);
	}
	STextBoundingBox BoundingBox() const;
	void SetPosition(vec2 Position)
	{
		m_StartX = m_X = Position.x;
		m_StartY = m_Y = Position.y;
	}
};

struct STextContainerUsages
{
	// 图集重排后句柄仍拥有资源，但旧字形坐标已经不能复用。
	std::shared_ptr<const uint64_t> m_pGlyphAtlasRevision;
	uint64_t m_GlyphAtlasRevision = 0;
	bool m_Alive = true;

	void BindGlyphAtlas(std::shared_ptr<const uint64_t> pRevision)
	{
		m_pGlyphAtlasRevision = std::move(pRevision);
		m_GlyphAtlasRevision = m_pGlyphAtlasRevision ? *m_pGlyphAtlasRevision : 0;
		m_Alive = true;
	}

	void Invalidate() { m_Alive = false; }

	bool Current() const
	{
		return m_Alive && (!m_pGlyphAtlasRevision || m_GlyphAtlasRevision == *m_pGlyphAtlasRevision);
	}
};

struct STextContainerIndex
{
	int m_Index = -1;
	std::shared_ptr<STextContainerUsages> m_UseCount;

	STextContainerIndex() = default;

	// 空行、尚未显示的卡片和未加入的玩家只占句柄本身。实际创建时再分配共享状态。
	// 旧副本仍在时必须换一份状态，避免重用相同槽号后把旧文字重新判为有效。
	void BindGlyphAtlas(std::shared_ptr<const uint64_t> pRevision)
	{
		if(!m_UseCount || m_UseCount.use_count() > 1)
			m_UseCount = std::make_shared<STextContainerUsages>();
		m_UseCount->BindGlyphAtlas(std::move(pRevision));
	}

	bool Valid() const { return m_Index >= 0 && m_UseCount && m_UseCount->Current(); }
	void Reset() { m_Index = -1; }
};

struct STextSizeProperties
{
	float *m_pHeight = nullptr;
	float *m_pAlignedFontSize = nullptr;
	float *m_pMaxCharacterHeightInLine = nullptr;
	// Optional glyph fill bounds relative to the cursor start Y, excluding outline atlas padding.
	float *m_pVisualTop = nullptr;
	float *m_pVisualBottom = nullptr;
	int *m_pLineCount = nullptr;
};

struct SQmTextRuntimeBudgetSnapshot
{
	int m_GlyphNew = 0;
	int m_GlyphUploads = 0;
	double m_GlyphRasterizeMs = 0.0;
	double m_GlyphUploadMs = 0.0;
	int m_TextContainerNew = 0;
	int m_TextContainerUploads = 0;
	double m_TextContainerCreateMs = 0.0;
	double m_TextContainerUploadMs = 0.0;
	uint64_t m_Frame = 0;
};

// 单字形后台预热结果。只有队列满需要保留游标重试；RETRY 是图集预留
// 不足或作业溢出后的瞬时失败，必须推进游标交给可见绘制兜底，否则一个
// 失败字形会永久卡住后续所有图标字号。
enum class EQmGlyphQueueResult
{
	QUEUED_OR_READY,
	UNSUPPORTED,
	RETRY,
	REJECTED,
};

constexpr bool QmGlyphQueueResultShouldAdvance(EQmGlyphQueueResult Result)
{
	return Result != EQmGlyphQueueResult::REJECTED;
}

class ITextRender : public IInterface
{
	MACRO_INTERFACE("textrender")
protected:
	bool m_CacheTextDraws = false;

public:
	class CScopedDrawCache
	{
		bool &m_Enabled;
		bool m_Previous;

	public:
		explicit CScopedDrawCache(ITextRender &TextRender, bool Enable = true) :
			m_Enabled(TextRender.m_CacheTextDraws), m_Previous(m_Enabled)
		{
			m_Enabled = m_Previous || Enable;
		}
		~CScopedDrawCache() { m_Enabled = m_Previous; }
		CScopedDrawCache(const CScopedDrawCache &) = delete;
		CScopedDrawCache &operator=(const CScopedDrawCache &) = delete;
	};

	// 返回借用的绘制容器，并推进调用方光标；借用只持续到下次查询。未启用时返回空指针。
	virtual const STextContainerIndex *CachedDrawContainer(CTextCursor *, const char *, int = -1) { return nullptr; }

	virtual std::vector<std::string> *GetCustomFaces() = 0; // TClient
	virtual std::vector<std::string> *GetCustomFontStyles(const char *pFamily) = 0; // TClient
	// 查询真实 face 的排版族与样式；不切换字体、不加载文件，名称缺失时清空输出。
	virtual bool QmResolveCustomFont(const char *, std::string &Family, std::string &Style)
	{
		Family.clear();
		Style.clear();
		return false;
	}
	// 显式查询字体族默认面并输出可往返的配置名；同名 face 冲突时输出完整样式名。
	virtual bool QmFontFamilyDefaultConfig(const char *, std::string &Config)
	{
		Config.clear();
		return false;
	}
	virtual void SetCustomFace(const char *pFace) = 0; // TClient
	// 临时预览只改变字形选择，不改变配置字体角色或共享字重；nullptr 结束预览。
	virtual void SetFontPreviewFace(const char *pFace) = 0;
	// 分类字体：中文/中日韩字形与图标符号字形可分别指定；空串表示跟随主字体链。
	virtual void SetCustomFaceCjk(const char *pFace) = 0; // TClient
	virtual void SetCustomFaceIcons(const char *pFace) = 0; // TClient
	// 重新扫描用户字体目录并按当前配置重新解析各字体面（字体商店下载完成后调用）。
	virtual void ReloadCustomFonts() = 0; // TClient
	virtual void SetCustomFontWeight(int Weight) = 0; // TClient
	// 中文/中日韩分类面的独立可变字重；与拉丁面重合（同一族）时以拉丁字重为准。
	virtual void SetCustomFontWeightCjk(int Weight) = 0; // QmClient
	// 可变字重轴范围（100~900 整数），非可变字体返回 false。
	virtual bool CustomFontWeightRange(const char *pFace, int &Min, int &Max) = 0; // QmClient
	virtual bool CustomFontHasVariableWeight(const char *pFace) const = 0; // TClient
	// 该名字是否可解析为已加载的字体面（含预览面），供弹层按条目安全切换预览字体。
	virtual bool QmHasCustomFace(const char *pFace) = 0; // QmClient
	// 该 face 是否覆盖常用汉字；只含 CJK 标点或假名/谚文的字体不算中文字体。
	// 供中文字体下拉过滤纯拉丁字体及误映射标点的符号字体。
	virtual bool QmFaceHasHan(const char *pFace) = 0; // QmClient
	// 预览面：把未安装的字体文件临时加载进 face 池（不进字体族列表），供商店
	// 弹层按条目渲染预览；已加载（含已安装）时直接返回 true。路径重复调用安全。
	virtual bool QmEnsurePreviewFace(const char *pFamily, const char *pFilePath) = 0; // QmClient

	virtual bool LoadFonts() = 0;
	virtual void SetFontPreset(EFontPreset FontPreset) = 0;
	virtual EFontPreset GetFontPreset() const = 0;
	virtual void SetIconFontWeight(int Weight) = 0;
	virtual void SetFontLanguageVariant(const char *pLanguageFile) = 0;

	virtual void SetRenderFlags(unsigned Flags) = 0;
	virtual unsigned GetRenderFlags() const = 0;
	// 持久容器的排版状态取自当前投影，不包含一次性上传提示。
	virtual STextContainerLayout GetTextContainerLayout() const = 0;
	// 图集重排或配置字体解析变化时递增；普通上传及保留像素 UV 的扩容不失效。
	virtual uint64_t GlyphAtlasRevision() const = 0;
	virtual bool RasterizeGlyphSdf(int Codepoint, int FontSize, unsigned char *pPixels, int CellSize, ivec2 &BitmapSize) { return false; }

	// QmClient: 拷贝当前设置生效的主字体与 CJK 字体内存字节与 face_index，供 3D 键帽保持与设置一致的字体。
	virtual bool QmCopyActiveFontBytes(
		std::vector<uint8_t> &OutMainBytes, int &OutMainFaceIndex,
		std::vector<uint8_t> &OutCjkBytes, int &OutCjkFaceIndex) const
	{
		OutMainBytes.clear();
		OutMainFaceIndex = 0;
		OutCjkBytes.clear();
		OutCjkFaceIndex = 0;
		return false;
	}

	ColorRGBA DefaultTextColor() const { return ColorRGBA(1, 1, 1, 1); }
	// 描边颜色/透明度只从这里派生；FadeAlpha 只乘默认值，不允许调用方自定义 RGBA。
	ColorRGBA DefaultTextOutlineColor(float FadeAlpha = 1.0f) const
	{
		return ColorRGBA(0, 0, 0, 0.3f * std::clamp(FadeAlpha, 0.0f, 1.0f));
	}
	ColorRGBA DefaultTextSelectionColor() const { return ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f); }

	// Text 和 TextEx 在测量完成或绘制容器准备好时返回 true，无可绘内容或无法分配容器时返回 false。
	// 返回值只说明准备结果，其他异常仍由调用方处理。
	virtual bool TextEx(CTextCursor *pCursor, const char *pText, int Length = -1) = 0;
	virtual bool CreateTextContainer(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) = 0;
	virtual void AppendTextContainer(STextContainerIndex TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) = 0;
	// either creates a new text container or appends to a existing one
	virtual bool CreateOrAppendTextContainer(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) = 0;
	// just deletes and creates text container
	virtual void RecreateTextContainer(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) = 0;
	virtual void RecreateTextContainerSoft(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) = 0;
	virtual void DeleteTextContainer(STextContainerIndex &TextContainerIndex) = 0;
	// 仅接管未发布的独占临时句柄；不申请或提交 GPU，沿已有队列延期回收并清空句柄。
	virtual void ReleaseTemporaryTextContainer(STextContainerIndex &TextContainerIndex) noexcept = 0;

	// 句柄失效或设备拒绝分配时返回 false。图集待恢复时可保留布局，首次可见再上传。
	virtual bool UploadTextContainer(STextContainerIndex TextContainerIndex) = 0;
	// 需要同时发布布局和图形资源的缓存，沿原有分配失败路径回滚。
	void PublishTextContainer(const STextContainerIndex &Index)
	{
		if(Index.Valid() && !UploadTextContainer(Index))
			throw std::bad_alloc();
	}
	virtual void FlushQmTextRuntimeBudgetLog() {}
	virtual SQmTextRuntimeBudgetSnapshot QmTextRuntimeBudgetSnapshot() const { return {}; }
	// QmClient: 渲染帧结束时由主循环调用，统计当帧的文本容器创建数与字形
	// 光栅化耗时（FlushQmTextRuntimeBudgetLog 是跨帧累计观测，无法反映单帧
	// 尖峰；本钩子提供单帧粒度数据用于定位文本渲染卡顿）。
	virtual void QmTextFrameEnd() {}
	// QmClient: 预热单个字形（命中缓存时零成本，未命中则光栅化并写入图集）。
	// 字形光栅化幂等且可中断，菜单可在构建文本容器前分帧调用，避免一次容器
	// 创建触发 100+ 新字形导致单帧 20–30ms 尖峰。
	virtual void QmPrewarmGlyph(int Chr, int FontSize) {}
	// QmClient: 单字形后台预热（图标等不经过菜单文本计划的路径）。
	virtual EQmGlyphQueueResult QmQueueGlyphForPrewarm(int Chr, int FontSize) { return EQmGlyphQueueResult::REJECTED; }
	// QmClient: 后台字形预热是否可用；可见文本始终同步构建，不受此开关影响。
	virtual bool QmGlyphWorkerEnabled() const { return false; }
	// 启动加载阶段允许字形 worker 使用更多并发；只影响后台预热的提交节流。
	virtual void QmSetGlyphPrewarmBurst(bool Burst) {}
	// 返回 true 表示这段文本的字形已经全部可同步构建容器；false 时不可用
	// 缺失字形的容器顶替可见页，必须下一帧重试。
	// pNewlyQueued 返回主线程本次新排入 worker 的 distinct 字形数；
	// pAllScheduled 表示这段文本的每个字形都已 ready/unsupported/queued，且没有 retry/reject。
	virtual bool QmQueueTextGlyphsForPrewarm(const char *pText, int FontSize, int MaxGlyphs, int *pNewlyQueued = nullptr, bool *pAllScheduled = nullptr)
	{
		if(pNewlyQueued != nullptr)
			*pNewlyQueued = 0;
		if(pAllScheduled != nullptr)
			*pAllScheduled = true;
		return true;
	}
	virtual int QmGlyphWorkerPendingCount() const { return 0; }
	virtual int QmGlyphWorkerActiveCount() const { return 0; }
	// QmClient: 空闲帧预热“最近缺失字形”（菜单关闭时调用），返回本次实际预热数量。
	virtual int QmPrewarmRecentGlyphs(int MaxCount) { return 0; }
	virtual bool QmRecentGlyphPrewarmComplete() const { return true; }
	virtual int QmRecentGlyphMissCount() const { return 0; }
	virtual size_t QmRecentGlyphPrewarmRemaining() const { return 0; }
	// 图集尺寸与扩容次数只用于诊断；扩容是整表重建，不能和普通冷字形混为一谈。
	virtual size_t QmGlyphAtlasDimension() const { return 0; }
	virtual int QmGlyphAtlasGrowthCount() const { return 0; }
	// QmClient: 跨会话持久化缺失字形集合，供下次启动后立即预热（文本格式 "Chr Size"）。
	virtual void QmLoadRecentGlyphs(class IStorage *pStorage, const char *pPath) {}
	virtual void QmSaveRecentGlyphs(class IStorage *pStorage, const char *pPath) {}

	// 句柄按值传递是渲染接口的既定契约：同族的纯虚函数、后端实现和合同测试都按这个
	// 签名定位函数，改成引用只会让两边不一致，省下的也只是一次 shared_ptr 引用计数。
	virtual void RenderTextContainer(STextContainerIndex TextContainerIndex, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor) = 0;
	virtual void RenderTextContainer(STextContainerIndex TextContainerIndex, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor, float X, float Y) = 0;
	// 所有偏移都相对于同一屏幕。后端无法整批接收时仍按顺序逐层绘制，最后绘制正文。
	virtual void RenderTextLayers(STextContainerIndex Index, std::span<const IGraphics::STextOutlineLayer> Layers, const IGraphics::STextBody &Body)
	{
		const ColorRGBA Transparent(0.f, 0.f, 0.f, 0.f);
		for(const auto &Layer : Layers)
			RenderTextContainer(Index, Transparent, Layer.m_Color, Layer.m_Offset.x, Layer.m_Offset.y);
		RenderTextContainer(Index, Body.m_TextColor, Body.m_OutlineColor, Body.m_Offset.x, Body.m_Offset.y);
	}
	// 仅借用本次提交的可写暂存。允许原地对齐和压紧，保留供其他视口使用的图层应走只读入口。
	virtual void RenderTextLayersInPlace(STextContainerIndex Index, std::span<IGraphics::STextOutlineLayer> Layers, const IGraphics::STextBody &Body)
	{
		RenderTextLayers(std::move(Index), Layers, Body);
	}
	// 扫光只覆盖字形填充，复用容器布局和当前裁剪区域。
	virtual void RenderTextContainerSweep(STextContainerIndex TextContainerIndex, const STextSweepParams &Params, float X, float Y) {} // NOLINT(performance-unnecessary-value-param)
	// 同步取色并绘制已有布局的字形填充；采样坐标相对容器起点，不保存回调上下文。
	virtual void RenderTextContainerFill(STextContainerIndex Index, CTextCursor::FColorSampler pfnSample, const void *pContext, int Columns, int Rows, const ColorRGBA &Tint, float X, float Y, const STextGlyphFill *pGlyphFill = nullptr)
	{
		RenderTextContainer(Index, Tint, ColorRGBA(0, 0, 0, 0), X, Y); // NOLINT(performance-unnecessary-value-param)
	}
	// 排版时启用 m_TrackLineRanges 后，返回包含绘制字形的行数。
	virtual bool GetTextContainerCharacterPosition(STextContainerIndex Index, float CharacterProgress, vec2 &Position) { return false; } // NOLINT(performance-unnecessary-value-param)
	virtual int GetTextContainerRenderedLineCount(STextContainerIndex TextContainerIndex) { return 0; } // NOLINT(performance-unnecessary-value-param)

	virtual STextBoundingBox GetBoundingBoxTextContainer(STextContainerIndex TextContainerIndex) = 0;

	// 子区域裁到实际图像范围；无效目标、尺寸、坐标或文本不会写入。
	virtual void UploadEntityLayerText(const CImageInfo &TextImage, int TexSubWidth, int TexSubHeight, const char *pText, int Length, float x, float y, int FontSize) = 0;
	// 显式长度按字节计算；空文本、无效尺寸或测量失败时返回 0。
	virtual int AdjustFontSize(const char *pText, int TextLength, int MaxSize, int MaxWidth) const = 0;
	// 单字节 ASCII 偏移；无效字符或字号返回 -1，NUL 返回 0。
	virtual float GetGlyphOffsetX(int FontSize, char TextCharacter) const = 0;
	// 在字节上限或 NUL 处结束，无效/截断 UTF-8 跳过；宽度饱和到 int 上限。
	virtual int CalculateTextWidth(const char *pText, int TextLength, int FontWidth, int FontSize) const = 0;

	// old foolish interface
	virtual void TextColor(float r, float g, float b, float a) = 0;
	virtual void TextColor(ColorRGBA Color) = 0;
	virtual void TextOutlineColor(float r, float g, float b, float a) = 0;
	virtual void TextOutlineColor(ColorRGBA Color) = 0;
	virtual void TextSelectionColor(float r, float g, float b, float a) = 0;
	virtual void TextSelectionColor(ColorRGBA Color) = 0;
	virtual bool Text(float x, float y, float Size, const char *pText, float LineWidth = -1.0f) = 0;
	virtual float TextWidth(float Size, const char *pText, int StrLength = -1, float LineWidth = -1.0f, int Flags = 0, const STextSizeProperties &TextSizeProps = {}) = 0;
	virtual STextBoundingBox TextBoundingBox(float Size, const char *pText, int StrLength = -1, float LineWidth = -1.0f, float LineSpacing = 0.0f, int Flags = 0) = 0;

	virtual ColorRGBA GetTextColor() const = 0;
	virtual ColorRGBA GetTextOutlineColor() const = 0;
	virtual ColorRGBA GetTextSelectionColor() const = 0;

	virtual void OnPreWindowResize() = 0;
	virtual void OnWindowResize() = 0;
	/**
	 * 图形设备重建后调用：使旧文字容器失效并重传 CPU 图集，不删除旧 GPU 编号。
	 * 返回前端是否已接收新纹理；失败时停止文字绘制，主循环随后限频重试。
	 */
	virtual bool OnGraphicsResourcesReset() = 0;
	// 重试尚未完成的纹理恢复；已经就绪时不重复上传，可由显式恢复操作调用。
	virtual bool RestoreGraphicsResources() = 0;
};

class IEngineTextRender : public ITextRender
{
	MACRO_INTERFACE("enginetextrender")
public:
	// 失败时清理本次初始化的资源；调用方不得继续使用文字引擎。
	virtual bool Init() = 0;
	void Shutdown() override = 0;
};

extern IEngineTextRender *CreateEngineTextRender();

#endif
