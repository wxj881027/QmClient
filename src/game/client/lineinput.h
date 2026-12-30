/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_LINEINPUT_H
#define GAME_CLIENT_LINEINPUT_H

#include "QmUi/QmLineInputMotion.h"
#include "QmUi/QmTextSwapState.h"

#include <base/vmath.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/textrender.h>

#include <game/client/ui_rect.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

enum class EInputPriority
{
	NONE = 0,
	UI,
	CHAT,
	CONSOLE,
};

namespace qm_ime_overlay
{
	// 常见 IME 一页有 9～10 项，不能额外固定为七项而隐藏本页尾部候选。
	inline constexpr int FIXED_CANDIDATE_VIEWPORT_SIZE = 16;

	struct SQmImeCandidateViewport
	{
		int m_Start = 0;
		int m_Count = 0;
	};

	inline int NormalizeSelectedCandidateIndex(int SelectedIndex, int CandidateCount)
	{
		if(CandidateCount <= 0)
			return -1;
		if(SelectedIndex < 0 || SelectedIndex >= CandidateCount)
			return 0;
		return SelectedIndex;
	}
	inline SQmImeCandidateViewport BuildCandidateViewport(int CandidateCount, int SelectedIndex, int PreviousStart)
	{
		SQmImeCandidateViewport Viewport;
		if(CandidateCount <= 0)
			return Viewport;

		Viewport.m_Count = std::min(CandidateCount, FIXED_CANDIDATE_VIEWPORT_SIZE);
		const int MaxStart = std::max(0, CandidateCount - Viewport.m_Count);
		const int Selected = NormalizeSelectedCandidateIndex(SelectedIndex, CandidateCount);
		int Start = std::clamp(PreviousStart, 0, MaxStart);
		if(Selected < Start)
			Start = Selected;
		else if(Selected >= Start + Viewport.m_Count)
			Start = Selected - Viewport.m_Count + 1;
		Viewport.m_Start = std::clamp(Start, 0, MaxStart);
		return Viewport;
	}
} // namespace qm_ime_overlay

// line input helper
class CLineInput
{
public:
	enum class ERenderMode
	{
		DRAW,
		GEOMETRY,
	};

	// 清空按钮的三态：空态 → 再点确认 → 清空后可撤销。
	enum class EClearAction
	{
		NONE,
		UNDO,
	};

	struct SMouseSelection
	{
		bool m_Selecting = false;
		vec2 m_PressMouse = vec2(0.0f, 0.0f);
		vec2 m_ReleaseMouse = vec2(0.0f, 0.0f);
		vec2 m_Offset = vec2(0.0f, 0.0f);
	};

	typedef std::function<void(const char *pLine)> FClipboardLineCallback;
	typedef std::function<const char *(char *pCurrentText, size_t NumChars)> FDisplayTextCallback;
	typedef std::function<bool()> FCalculateOffsetCallback;

private:
	static IClient *ms_pClient;
	static IGraphics *ms_pGraphics;
	static IInput *ms_pInput;
	static ITextRender *ms_pTextRender;

	static IClient *Client() { return ms_pClient; }
	static IGraphics *Graphics() { return ms_pGraphics; }
	static IInput *Input() { return ms_pInput; }
	static ITextRender *TextRender() { return ms_pTextRender; }

	static CLineInput *ms_pActiveInput;
	static EInputPriority ms_ActiveInputPriority;
	static bool ms_TextInputAutoManaged;

	static vec2 ms_CompositionWindowPosition;
	static float ms_CompositionLineHeight;

	char *m_pStr = nullptr; // explicitly set to nullptr outside of constructor, so SetBuffer works in this case
	size_t m_MaxSize;
	size_t m_MaxChars;
	size_t m_Len = 0;
	size_t m_NumChars = 0;

	size_t m_CursorPos;
	size_t m_SelectionStart;
	size_t m_SelectionEnd;

	float m_ScrollOffset;
	float m_ScrollOffsetChange;
	// 多行输入的纵向滚动：横向偏移由单行输入独占，纵向混用同一字段会在
	// 失焦、复用或换行密集的文本里互相覆盖，所以分开保存。
	float m_ScrollOffsetY = 0.0f;
	float m_ScrollOffsetYChange = 0.0f;
	vec2 m_CaretPosition;
	CQmLineInputMotion m_InputMotion;
	qm_text_swap::SState m_TextSwap;
	SMouseSelection m_MouseSelection;
	size_t m_LastCompositionCursorPos;

	std::string m_StarsBuffer;
	bool m_Hidden;
	const char *m_pEmptyText;
	FClipboardLineCallback m_pfnClipboardLineCallback;
	FDisplayTextCallback m_pfnDisplayTextCallback;
	FCalculateOffsetCallback m_pfnCalculateOffsetCallback;
	bool m_WasChanged;
	bool m_WasCursorChanged;
	bool m_WasRendered;
	// 多行输入：回车产生换行、粘贴保留换行；单行输入保持既有语义。
	bool m_Multiline = false;
	double m_CaretVisibleUntil = 0.0;
	// 光标闪烁相位锚点（秒）：激活与光标/文本变化时刷新，相位按「当前时间 - 锚点」取模。
	// 锚点保证输入框每次激活都从亮相段开始（显→隐），不会继承进程时钟的任意相位。
	double m_CaretBlinkAnchorSec = 0.0;
	bool m_AnimateCaretPosition = true;
	float m_CaretBarCenterOffsetY = 0.0f;

	char m_ClearButtonId = 0;

	struct SEditSnapshot
	{
		std::string m_Text;
		size_t m_Cursor = 0;
		size_t m_SelectionStart = 0;
		size_t m_SelectionEnd = 0;
	};

	bool m_UndoEnabled = false;
	std::vector<SEditSnapshot> m_vUndo;
	std::vector<SEditSnapshot> m_vRedo;
	size_t m_UndoBytes = 0;
	int64_t m_LastUndoRecordNs = 0;
	bool m_LastUndoCoalesced = false;
	EClearAction m_ClearAction = EClearAction::NONE;
	int64_t m_ClearActionDeadlineNs = 0;

	void UpdateStrData();
	void ClearUndoHistory();
	void PushUndoSnapshot(const SEditSnapshot &Snapshot);
	void TrimUndoHistory();
	void RecordUndoIfChanged(const SEditSnapshot &Before, bool Coalesce);
	SEditSnapshot CaptureEditSnapshot() const;
	void RestoreEditSnapshot(const SEditSnapshot &Snapshot);
	enum EMoveDirection
	{
		FORWARD,
		REWIND
	};
	static void MoveCursor(EMoveDirection Direction, bool MoveWord, const char *pStr, size_t MaxSize, size_t *pCursorPos);
	static void SetCompositionWindowPosition(vec2 Anchor, float LineHeight);
	// Bounds 是输入框文字区域，只用于把光标横向夹在框内（窄框里方块不许越界）。
	void RenderCaret(const CTextCursor &Cursor, bool ForceVisible, ColorRGBA TextColor, ColorRGBA TextOutlineColor, const CUIRect &Bounds);
	void RenderSelection(const CTextCursor &Cursor, ColorRGBA SelectionColor);

	void OnActivate();
	void OnDeactivate();

public:
	static void Init(IClient *pClient, IGraphics *pGraphics, IInput *pInput, ITextRender *pTextRender)
	{
		ms_pClient = pClient;
		ms_pGraphics = pGraphics;
		ms_pInput = pInput;
		ms_pTextRender = pTextRender;
	}
	static bool RenderLegacyCandidates();
	static bool ValidateActiveInputRenderedThisFrame();

	static CLineInput *GetActiveInput() { return ms_pActiveInput; }
	static EInputPriority GetActiveInputPriority() { return ms_ActiveInputPriority; }
	static void SetTextInputAutoManaged(bool Managed) { ms_TextInputAutoManaged = Managed; }
	static bool TextInputAutoManaged() { return ms_TextInputAutoManaged; }
	static vec2 GetCompositionWindowPosition() { return ms_CompositionWindowPosition; }
	static float GetCompositionLineHeight() { return ms_CompositionLineHeight; }

	CLineInput()
	{
		SetBuffer(nullptr, 0, 0);
	}

	CLineInput(char *pStr, size_t MaxSize)
	{
		SetBuffer(pStr, MaxSize);
	}

	CLineInput(char *pStr, size_t MaxSize, size_t MaxChars)
	{
		SetBuffer(pStr, MaxSize, MaxChars);
	}

	void SetBuffer(char *pStr, size_t MaxSize) { SetBuffer(pStr, MaxSize, MaxSize); }
	void SetBuffer(char *pStr, size_t MaxSize, size_t MaxChars);

	void Clear();
	// X 清空走这里：先记录快照，再清空并打开撤销窗口。
	void ClearWithUndo(int64_t NowNs, int64_t WindowNs);
	void Set(const char *pString);
	void SetRange(const char *pString, size_t Begin, size_t End);
	void Insert(const char *pString, size_t Begin);
	void Append(const char *pString);

	const char *GetString() const { return m_pStr; }
	const char *GetDisplayedString();
	size_t GetMaxSize() const { return m_MaxSize; }
	size_t GetMaxChars() const { return m_MaxChars; }
	size_t GetLength() const { return m_Len; }
	size_t GetNumChars() const { return m_NumChars; }
	bool IsEmpty() const { return GetLength() == 0; }

	size_t GetCursorOffset() const { return m_CursorPos; }
	void SetCursorOffset(size_t Offset);
	size_t GetSelectionStart() const { return m_SelectionStart; }
	size_t GetSelectionEnd() const { return m_SelectionEnd; }
	size_t GetSelectionLength() const { return m_SelectionEnd - m_SelectionStart; }
	bool HasSelection() const { return GetSelectionLength() > 0; }
	// 原缓冲区中的 UTF-8 字节区间，适用于组合串替换和基于原文的着色。
	std::pair<size_t, size_t> GetSelectionOrCursorRange() const
	{
		return HasSelection() ? std::pair{GetSelectionStart(), GetSelectionEnd()} : std::pair{GetCursorOffset(), GetCursorOffset()};
	}
	void SetSelection(size_t Start, size_t End);
	void SelectNothing() { SetSelection(GetCursorOffset(), GetCursorOffset()); }
	void SelectAll()
	{
		SetCursorOffset(GetLength());
		SetSelection(0, GetLength());
	}

	size_t OffsetFromActualToDisplay(size_t ActualOffset);
	size_t OffsetFromDisplayToActual(size_t DisplayOffset);

	// used either for vertical or horizontal scrolling
	float GetScrollOffset() const { return m_ScrollOffset; }
	void SetScrollOffset(float ScrollOffset) { m_ScrollOffset = ScrollOffset; }
	float GetScrollOffsetChange() const { return m_ScrollOffsetChange; }
	void SetScrollOffsetChange(float ScrollOffsetChange) { m_ScrollOffsetChange = ScrollOffsetChange; }
	// 多行输入的可视带纵向偏移，0 表示内容顶部对齐输入框顶部。
	float GetScrollOffsetY() const { return m_ScrollOffsetY; }
	void SetScrollOffsetY(float ScrollOffsetY) { m_ScrollOffsetY = ScrollOffsetY; }
	float GetScrollOffsetYChange() const { return m_ScrollOffsetYChange; }
	void SetScrollOffsetYChange(float ScrollOffsetYChange) { m_ScrollOffsetYChange = ScrollOffsetYChange; }

	vec2 GetCaretPosition() const { return m_CaretPosition; } // only updated while the input is active

	bool IsHidden() const { return m_Hidden; }
	void SetHidden(bool Hidden) { m_Hidden = Hidden; }

	const char *GetEmptyText() const { return m_pEmptyText; }
	void SetEmptyText(const char *pText) { m_pEmptyText = pText; }
	qm_text_swap::SState &TextSwapState() { return m_TextSwap; }

	void SetClipboardLineCallback(const FClipboardLineCallback &pfnClipboardLineCallback) { m_pfnClipboardLineCallback = pfnClipboardLineCallback; }
	// 多行输入由 DoEditBoxMultiLine 打开：回车写入换行，粘贴保留换行。
	void KeepCaretVisibleUntil(double Until) { m_CaretVisibleUntil = Until; }
	bool CaretHeldVisible(double Now) const { return Now < m_CaretVisibleUntil; }
	static void NormalizeMultilinePaste(std::string &Text);
	void SetMultiline(bool Multiline) { m_Multiline = Multiline; }
	void SetAnimateCaretPosition(bool Animate) { m_AnimateCaretPosition = Animate; }
	// 从当前视觉行的文字起点到高亮行中心的距离，零表示沿用普通输入框的竖线。
	void SetCaretBarCenterOffsetY(float Offset) { m_CaretBarCenterOffsetY = Offset; }
	bool Multiline() const { return m_Multiline; }
	void SetDisplayTextCallback(const FDisplayTextCallback &pfnDisplayTextCallback) { m_pfnDisplayTextCallback = pfnDisplayTextCallback; }
	void SetCalculateOffsetCallback(const FCalculateOffsetCallback &pfnCalculateOffsetCallback) { m_pfnCalculateOffsetCallback = pfnCalculateOffsetCallback; }

	bool ProcessInput(const IInput::CEvent &Event);

	void SetUndoEnabled(bool Enabled) { m_UndoEnabled = Enabled; }
	bool UndoEnabled() const { return m_UndoEnabled; }
	void RecordUndoSnapshot();
	bool Undo();
	bool Redo();
	bool CanUndo() const { return !m_vUndo.empty(); }
	bool CanRedo() const { return !m_vRedo.empty(); }
	void BeginClearUndo(int64_t NowNs, int64_t WindowNs);
	void CancelClearAction();
	EClearAction ResolveClearAction(int64_t NowNs);

	bool HasPendingChanges() const { return m_WasChanged; }
	bool WasChanged()
	{
		const bool Changed = m_WasChanged;
		m_WasChanged = false;
		return Changed;
	}
	bool WasCursorChanged()
	{
		const bool Changed = m_WasCursorChanged;
		m_WasCursorChanged = false;
		return Changed;
	}

	// GEOMETRY 保留鼠标选择与光标几何，不提交文字、选区或光标绘制。
	STextBoundingBox Render(const CUIRect *pRect, float FontSize, int Align, bool Changed, float LineWidth, float LineSpacing, const std::vector<STextColorSplit> &vColorSplits = {}, ERenderMode Mode = ERenderMode::DRAW, bool CenterVerticallyByInk = false);
	SMouseSelection *GetMouseSelection() { return &m_MouseSelection; }

	const void *GetClearButtonId() const { return &m_ClearButtonId; }

	bool IsActive() const { return GetActiveInput() == this; }
	void Activate(EInputPriority Priority);
	void Deactivate() const;
};

template<size_t MaxSize, size_t MaxChars = MaxSize>
class CLineInputBuffered : public CLineInput
{
	char m_aBuffer[MaxSize];

public:
	CLineInputBuffered() :
		CLineInput()
	{
		m_aBuffer[0] = '\0';
		SetBuffer(m_aBuffer, MaxSize, MaxChars);
	}
};

class CLineInputNumber : public CLineInputBuffered<32>
{
public:
	CLineInputNumber() = default;

	CLineInputNumber(int Number)
	{
		SetInteger(Number);
	}

	CLineInputNumber(float Number)
	{
		SetFloat(Number);
	}

	void SetInteger(int Number, int Base = 10, int HexPrefix = 6);
	int GetInteger(int Base = 10) const;

	void SetInteger64(int64_t Number, int Base = 10, int HexPrefix = 6);
	int64_t GetInteger64(int Base = 10) const;

	void SetFloat(float Number);
	float GetFloat() const;
};

#endif
