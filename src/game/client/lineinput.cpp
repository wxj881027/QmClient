/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "lineinput.h"

#include "QmUi/QmTheme.h"
#include "QmUi/UiTextCaret.h"
#include "ui.h"

#include <engine/external/tinyexpr.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/qm_ime_policy.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>

IInput *CLineInput::ms_pInput = nullptr;
ITextRender *CLineInput::ms_pTextRender = nullptr;
IGraphics *CLineInput::ms_pGraphics = nullptr;
IClient *CLineInput::ms_pClient = nullptr;

CLineInput *CLineInput::ms_pActiveInput = nullptr;
EInputPriority CLineInput::ms_ActiveInputPriority = EInputPriority::NONE;
bool CLineInput::ms_TextInputAutoManaged = false;

vec2 CLineInput::ms_CompositionWindowPosition = vec2(0.0f, 0.0f);
float CLineInput::ms_CompositionLineHeight = 0.0f;

namespace
{
	constexpr size_t QM_LINEINPUT_UNDO_LIMIT = 32;
	constexpr size_t QM_LINEINPUT_UNDO_BYTES = 64 * 1024;
	constexpr int64_t QM_LINEINPUT_UNDO_COALESCE_NS = 600'000'000;

	// 粘贴文本清洗：单行输入把控制字符压成空格（既有语义）；
	// 多行输入保留换行，并把 CRLF / 单独 CR 统一成 LF，方便 Markdown 等长文本编辑。
	void SanitizePastedText(std::string &Text, bool Multiline)
	{
		if(!Multiline)
		{
			str_sanitize_cc(Text.data());
			return;
		}
		CLineInput::NormalizeMultilinePaste(Text);
	}

	// 文本渲染器的 m_GlyphCount / m_CursorCharacter 按「实际渲染出来的字形」计数，换行不是字形；
	// 而 str_utf8_offset_* 按字符计数，换行会占一个。多行文本直接用后者换算，偏移会少算
	// 「光标之前的换行数」个字符——表现就是「在末尾输入，字符却插到前面几行」。
	size_t QmGlyphToByteOffset(const char *pText, int GlyphCount)
	{
		if(pText == nullptr || GlyphCount <= 0)
			return 0;
		const char *pCursor = pText;
		int Glyph = 0;
		while(*pCursor != '\0')
		{
			const int Codepoint = str_utf8_decode(&pCursor);
			if(Codepoint == '\n' || Codepoint == '\r')
				continue;
			if(++Glyph == GlyphCount)
				return static_cast<size_t>(pCursor - pText);
		}
		return static_cast<size_t>(pCursor - pText);
	}

	int QmByteOffsetToGlyph(const char *pText, size_t ByteOffset)
	{
		if(pText == nullptr)
			return 0;
		const size_t Length = str_length(pText);
		ByteOffset = std::min(ByteOffset, Length);
		int Glyph = 0;
		const char *pCursor = pText;
		while(*pCursor != '\0' && static_cast<size_t>(pCursor - pText) < ByteOffset)
		{
			const int Codepoint = str_utf8_decode(&pCursor);
			if(Codepoint == '\n' || Codepoint == '\r')
				continue;
			++Glyph;
		}
		return Glyph;
	}

	// 多行布局溢出输入框时从上往下排：按垂直居中排会让首行落到框外、末行也落到框外，
	// 光标怎么滚都在看不见的地方。单行（LineWidth < 0）保持既有的居中观感。
	// ScrollOffsetY 是可见带的上移量，0 表示内容顶部贴着输入框顶部。
	void QmApplyMultilineScrollY(const float LineWidth, const CUIRect *pRect, const STextBoundingBox &BoundingBox, const float ScrollOffsetY, vec2 &CursorPos)
	{
		// 控制台用零高度矩形作为底部锚点，不能将它当成可滚动的可视区域。
		if(LineWidth < 0.0f || pRect == nullptr || pRect->h <= 0.0f)
			return;
		if(BoundingBox.m_H > pRect->h)
			CursorPos.y = pRect->y;
		CursorPos.y -= ScrollOffsetY;
	}
} // namespace

void CLineInput::NormalizeMultilinePaste(std::string &Text)
{
	std::string Normalized;
	Normalized.reserve(Text.size());
	for(size_t Index = 0; Index < Text.size(); ++Index)
	{
		if(Text[Index] == '\r')
		{
			Normalized += '\n';
			if(Index + 1 < Text.size() && Text[Index + 1] == '\n')
				++Index;
			continue;
		}
		Normalized += Text[Index];
	}
	// str_sanitize 保留 \r \n \t，这里已经没有 \r，效果等于「只保留换行与制表符」。
	str_sanitize(Normalized.data());
	Text.swap(Normalized);
}

void CLineInput::SetBuffer(char *pStr, size_t MaxSize, size_t MaxChars)
{
	if(m_pStr && m_pStr == pStr)
		return;
	const char *pLastStr = m_pStr;
	m_pStr = pStr;
	m_MaxSize = MaxSize;
	m_MaxChars = MaxChars;
	m_InputMotion.Reset();
	m_WasChanged = m_pStr && pLastStr && m_WasChanged;
	m_WasCursorChanged = m_pStr && pLastStr && m_WasCursorChanged;
	if(!pLastStr)
	{
		m_CursorPos = m_SelectionStart = m_SelectionEnd = m_LastCompositionCursorPos = 0;
		m_ScrollOffset = m_ScrollOffsetChange = 0.0f;
		m_ScrollOffsetY = m_ScrollOffsetYChange = 0.0f;
		m_CaretPosition = vec2(0.0f, 0.0f);
		m_MouseSelection.m_Selecting = false;
		m_Hidden = false;
		m_pEmptyText = nullptr;
		m_WasRendered = false;
	}
	if(m_pStr && m_pStr != pLastStr)
		UpdateStrData();
	if(m_pStr != pLastStr)
		ClearUndoHistory();
}

void CLineInput::Clear()
{
	mem_zero(m_pStr, m_MaxSize);
	UpdateStrData();
	ClearUndoHistory();
}

void CLineInput::ClearWithUndo(int64_t NowNs, int64_t WindowNs)
{
	RecordUndoSnapshot();
	mem_zero(m_pStr, m_MaxSize);
	UpdateStrData();
	SetCursorOffset(0);
	m_WasChanged = true;
	BeginClearUndo(NowNs, WindowNs);
}

void CLineInput::Set(const char *pString)
{
	const bool Changed = m_pStr == nullptr || str_comp(m_pStr, pString) != 0;
	str_copy(m_pStr, pString, m_MaxSize);
	UpdateStrData();
	SetCursorOffset(m_Len);
	if(Changed)
		ClearUndoHistory();
}

CLineInput::SEditSnapshot CLineInput::CaptureEditSnapshot() const
{
	SEditSnapshot Snapshot;
	Snapshot.m_Text = m_pStr != nullptr ? m_pStr : "";
	Snapshot.m_Cursor = m_CursorPos;
	Snapshot.m_SelectionStart = m_SelectionStart;
	Snapshot.m_SelectionEnd = m_SelectionEnd;
	return Snapshot;
}

void CLineInput::RestoreEditSnapshot(const SEditSnapshot &Snapshot)
{
	if(m_pStr == nullptr)
		return;
	str_copy(m_pStr, Snapshot.m_Text.c_str(), m_MaxSize);
	UpdateStrData();
	// 快照恢复必须一次性落字段：SetCursorOffset() 会把选区收成空选区，
	// 之后再 SetSelection() 会触发「光标与选区边界不一致」的调试断言。
	m_SelectionStart = std::min(Snapshot.m_SelectionStart, m_Len);
	m_SelectionEnd = std::min(Snapshot.m_SelectionEnd, m_Len);
	m_LastCompositionCursorPos = m_CursorPos =
		std::clamp(Snapshot.m_Cursor, m_SelectionStart, m_SelectionEnd);
	m_WasChanged = true;
	m_WasCursorChanged = true;
}

void CLineInput::ClearUndoHistory()
{
	m_vUndo.clear();
	m_vRedo.clear();
	m_UndoBytes = 0;
	m_LastUndoRecordNs = 0;
	m_LastUndoCoalesced = false;
	CancelClearAction();
}

void CLineInput::TrimUndoHistory()
{
	while(m_vUndo.size() > QM_LINEINPUT_UNDO_LIMIT ||
		(m_UndoBytes > QM_LINEINPUT_UNDO_BYTES && m_vUndo.size() > 1))
	{
		m_UndoBytes -= m_vUndo.front().m_Text.size();
		m_vUndo.erase(m_vUndo.begin());
	}
	while(m_vRedo.size() > QM_LINEINPUT_UNDO_LIMIT)
		m_vRedo.erase(m_vRedo.begin());
}

void CLineInput::PushUndoSnapshot(const SEditSnapshot &Snapshot)
{
	if(!m_UndoEnabled)
		return;
	if(!m_vUndo.empty())
	{
		const SEditSnapshot &Last = m_vUndo.back();
		if(Last.m_Text == Snapshot.m_Text && Last.m_Cursor == Snapshot.m_Cursor &&
			Last.m_SelectionStart == Snapshot.m_SelectionStart && Last.m_SelectionEnd == Snapshot.m_SelectionEnd)
			return;
	}
	m_vUndo.push_back(Snapshot);
	m_UndoBytes += Snapshot.m_Text.size();
	m_vRedo.clear();
	TrimUndoHistory();
}

void CLineInput::RecordUndoIfChanged(const SEditSnapshot &Before, bool Coalesce)
{
	if(!m_UndoEnabled || m_pStr == nullptr)
		return;
	// 只有正文变化才进历史：方向键、Home/End、单纯拖选只移动光标/选区，
	// 不能让 Ctrl+Z 先做几十次「撤销光标移动」才轮到撤销文字。
	if(Before.m_Text == m_pStr)
		return;

	const int64_t NowNs = time_get_nanoseconds().count();
	if(Coalesce && m_LastUndoCoalesced && !m_vUndo.empty() &&
		NowNs - m_LastUndoRecordNs <= QM_LINEINPUT_UNDO_COALESCE_NS)
	{
		m_LastUndoRecordNs = NowNs;
		CancelClearAction();
		return;
	}

	PushUndoSnapshot(Before);
	m_LastUndoCoalesced = Coalesce;
	m_LastUndoRecordNs = NowNs;
	CancelClearAction();
}

void CLineInput::RecordUndoSnapshot()
{
	if(!m_UndoEnabled || m_pStr == nullptr)
		return;
	PushUndoSnapshot(CaptureEditSnapshot());
	m_LastUndoCoalesced = false;
	m_LastUndoRecordNs = time_get_nanoseconds().count();
}

bool CLineInput::Undo()
{
	if(!m_UndoEnabled || m_vUndo.empty())
		return false;
	const SEditSnapshot Current = CaptureEditSnapshot();
	const SEditSnapshot Restored = m_vUndo.back();
	m_vUndo.pop_back();
	m_UndoBytes -= Restored.m_Text.size();
	m_vRedo.push_back(Current);
	TrimUndoHistory();
	RestoreEditSnapshot(Restored);
	m_LastUndoCoalesced = false;
	CancelClearAction();
	return true;
}

bool CLineInput::Redo()
{
	if(!m_UndoEnabled || m_vRedo.empty())
		return false;
	const SEditSnapshot Current = CaptureEditSnapshot();
	const SEditSnapshot Restored = m_vRedo.back();
	m_vRedo.pop_back();
	m_vUndo.push_back(Current);
	m_UndoBytes += Current.m_Text.size();
	TrimUndoHistory();
	RestoreEditSnapshot(Restored);
	m_LastUndoCoalesced = false;
	CancelClearAction();
	return true;
}

void CLineInput::BeginClearUndo(int64_t NowNs, int64_t WindowNs)
{
	m_ClearAction = EClearAction::UNDO;
	m_ClearActionDeadlineNs = NowNs + WindowNs;
}

void CLineInput::CancelClearAction()
{
	m_ClearAction = EClearAction::NONE;
	m_ClearActionDeadlineNs = 0;
}

CLineInput::EClearAction CLineInput::ResolveClearAction(int64_t NowNs)
{
	if(m_ClearAction != EClearAction::NONE && NowNs > m_ClearActionDeadlineNs)
		CancelClearAction();
	return m_ClearAction;
}

void CLineInput::SetRange(const char *pString, size_t Begin, size_t End)
{
	if(Begin > End)
		std::swap(Begin, End);
	Begin = std::clamp<size_t>(Begin, 0, m_Len);
	End = std::clamp<size_t>(End, 0, m_Len);

	size_t RemovedCharSize, RemovedCharCount;
	str_utf8_stats(m_pStr + Begin, End - Begin + 1, m_MaxChars, &RemovedCharSize, &RemovedCharCount);

	size_t AddedCharSize, AddedCharCount;
	str_utf8_stats(pString, m_MaxSize - m_Len + RemovedCharSize, m_MaxChars - m_NumChars + RemovedCharCount, &AddedCharSize, &AddedCharCount);

	if(RemovedCharSize || AddedCharSize)
	{
		if(AddedCharSize < RemovedCharSize)
		{
			if(AddedCharSize)
				mem_copy(m_pStr + Begin, pString, AddedCharSize);
			mem_move(m_pStr + Begin + AddedCharSize, m_pStr + Begin + RemovedCharSize, m_Len - Begin - RemovedCharSize);
		}
		else if(AddedCharSize > RemovedCharSize)
		{
			mem_move(m_pStr + End + AddedCharSize - RemovedCharSize, m_pStr + End, m_Len - End);
		}

		if(AddedCharSize >= RemovedCharSize)
			mem_copy(m_pStr + Begin, pString, AddedCharSize);

		m_CursorPos = End - RemovedCharSize + AddedCharSize;
		m_Len += AddedCharSize - RemovedCharSize;
		m_NumChars += AddedCharCount - RemovedCharCount;
		m_WasChanged = true;
		m_WasCursorChanged = true;
		m_pStr[m_Len] = '\0';
		m_SelectionStart = m_SelectionEnd = m_CursorPos;
	}
}

void CLineInput::Insert(const char *pString, size_t Begin)
{
	SetRange(pString, Begin, Begin);
}

void CLineInput::Append(const char *pString)
{
	Insert(pString, m_Len);
}

void CLineInput::UpdateStrData()
{
	str_utf8_stats(m_pStr, m_MaxSize, m_MaxChars, &m_Len, &m_NumChars);
	if(!in_range<size_t>(m_CursorPos, 0, m_Len))
		SetCursorOffset(m_CursorPos);
	if(!in_range<size_t>(m_SelectionStart, 0, m_Len) || !in_range<size_t>(m_SelectionEnd, 0, m_Len))
		SetSelection(m_SelectionStart, m_SelectionEnd);
}

const char *CLineInput::GetDisplayedString()
{
	if(m_pfnDisplayTextCallback)
		return m_pfnDisplayTextCallback(m_pStr, GetNumChars());

	if(!IsHidden())
		return m_pStr;

	m_StarsBuffer.resize(GetNumChars(), '*');
	return m_StarsBuffer.c_str();
}

void CLineInput::MoveCursor(EMoveDirection Direction, bool MoveWord, const char *pStr, size_t MaxSize, size_t *pCursorPos)
{
	// Check whether cursor position is initially on space or non-space character.
	// When forwarding, check character to the right of the cursor position.
	// When rewinding, check character to the left of the cursor position (rewind first).
	size_t PeekCursorPos = Direction == FORWARD ? *pCursorPos : str_utf8_rewind(pStr, *pCursorPos);
	const char *pTemp = pStr + PeekCursorPos;
	bool AnySpace = str_utf8_isspace(str_utf8_decode(&pTemp));
	bool AnyWord = !AnySpace;
	while(true)
	{
		if(Direction == FORWARD)
			*pCursorPos = str_utf8_forward(pStr, *pCursorPos);
		else
			*pCursorPos = str_utf8_rewind(pStr, *pCursorPos);
		if(!MoveWord || *pCursorPos <= 0 || *pCursorPos >= MaxSize)
			break;
		PeekCursorPos = Direction == FORWARD ? *pCursorPos : str_utf8_rewind(pStr, *pCursorPos);
		pTemp = pStr + PeekCursorPos;
		const bool CurrentSpace = str_utf8_isspace(str_utf8_decode(&pTemp));
		const bool CurrentWord = !CurrentSpace;
		if(Direction == FORWARD && AnySpace && !CurrentSpace)
			break; // Forward: Stop when next (right) character is non-space after seeing at least one space character.
		else if(Direction == REWIND && AnyWord && !CurrentWord)
			break; // Rewind: Stop when next (left) character is space after seeing at least one non-space character.
		AnySpace |= CurrentSpace;
		AnyWord |= CurrentWord;
	}
}

void CLineInput::SetCursorOffset(size_t Offset)
{
	m_SelectionStart = m_SelectionEnd = m_LastCompositionCursorPos = m_CursorPos = std::clamp<size_t>(Offset, 0, m_Len);
	m_WasCursorChanged = true;
}

void CLineInput::SetSelection(size_t Start, size_t End)
{
	dbg_assert(m_CursorPos == Start || m_CursorPos == End, "Selection and cursor offset got desynchronized");
	if(Start > End)
		std::swap(Start, End);
	m_SelectionStart = std::clamp<size_t>(Start, 0, m_Len);
	m_SelectionEnd = std::clamp<size_t>(End, 0, m_Len);
	m_WasCursorChanged = true;
}

size_t CLineInput::OffsetFromActualToDisplay(size_t ActualOffset)
{
	if(IsHidden() || (m_pfnCalculateOffsetCallback && m_pfnCalculateOffsetCallback()))
		return str_utf8_offset_bytes_to_chars(m_pStr, ActualOffset);
	return ActualOffset;
}

size_t CLineInput::OffsetFromDisplayToActual(size_t DisplayOffset)
{
	if(IsHidden() || (m_pfnCalculateOffsetCallback && m_pfnCalculateOffsetCallback()))
		return str_utf8_offset_chars_to_bytes(m_pStr, DisplayOffset);
	return DisplayOffset;
}

bool CLineInput::ProcessInput(const IInput::CEvent &Event)
{
	// update derived attributes to handle external changes to the buffer
	UpdateStrData();

	const SEditSnapshot UndoBefore = m_UndoEnabled ? CaptureEditSnapshot() : SEditSnapshot{};
	const bool UndoCoalesce = (Event.m_Flags & IInput::FLAG_TEXT) != 0 ||
				  Event.m_Key == KEY_BACKSPACE || Event.m_Key == KEY_DELETE;
	const size_t OldCursorPos = m_CursorPos;
	const bool Selecting = Input()->ShiftIsPressed();
	const size_t SelectionLength = GetSelectionLength();
	bool KeyHandled = false;

	if(Event.m_Flags & IInput::FLAG_TEXT)
	{
		if(QmImeTextEventShouldMutateBuffer(Event.m_aText))
		{
			SetRange(Event.m_aText, m_SelectionStart, m_SelectionEnd);
		}
		KeyHandled = true;
	}

	if(Event.m_Flags & IInput::FLAG_PRESS)
	{
		// 输入法处于组合输入状态时，退格、删除、导航与回车由 IME 内部消费，避免误删现有文本或移位光标。
		if(Input()->HasComposition() && QmImeKeyConsumedByComposition(Event.m_Key))
		{
			RecordUndoIfChanged(UndoBefore, UndoCoalesce);
			return true;
		}
		const bool ModPressed = Input()->ModifierIsPressed();
		const bool AltPressed = Input()->AltIsPressed();

		if(ModPressed && !AltPressed && (Event.m_Key == KEY_Z || Event.m_Key == KEY_Y))
		{
			const bool RedoRequested = Event.m_Key == KEY_Y || Input()->ShiftIsPressed();
			// 字段没有历史时不要把按键吞掉：交给菜单的页面级撤销。
			return RedoRequested ? Redo() : Undo();
		}

#ifdef CONF_PLATFORM_MACOSX
		const bool MoveWord = AltPressed && !ModPressed;
#else
		const bool MoveWord = ModPressed && !AltPressed;
#endif

		if(m_Multiline && (Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER))
		{
			// 多行输入：回车在光标处写入换行。单行输入不进入缓冲区，保持原有行为。
			SetRange("\n", m_SelectionStart, m_SelectionEnd);
			KeyHandled = true;
		}
		else if(Event.m_Key == KEY_BACKSPACE)
		{
			if(SelectionLength)
			{
				SetRange("", m_SelectionStart, m_SelectionEnd);
			}
			else
			{
				// If in MoveWord-mode, backspace will delete the word before the selection
				if(SelectionLength)
					m_SelectionEnd = m_CursorPos = m_SelectionStart;
				if(m_CursorPos > 0)
				{
					size_t NewCursorPos = m_CursorPos;
					MoveCursor(REWIND, MoveWord, m_pStr, m_Len, &NewCursorPos);
					SetRange("", NewCursorPos, m_CursorPos);
				}
				m_SelectionStart = m_SelectionEnd = m_CursorPos;
			}
			KeyHandled = true;
		}
		else if(Event.m_Key == KEY_DELETE)
		{
			if(SelectionLength)
			{
				SetRange("", m_SelectionStart, m_SelectionEnd);
			}
			else
			{
				// If in MoveWord-mode, delete will delete the word after the selection
				if(SelectionLength)
					m_SelectionStart = m_CursorPos = m_SelectionEnd;
				if(m_CursorPos < m_Len)
				{
					size_t EndCursorPos = m_CursorPos;
					MoveCursor(FORWARD, MoveWord, m_pStr, m_Len, &EndCursorPos);
					SetRange("", m_CursorPos, EndCursorPos);
				}
				m_SelectionStart = m_SelectionEnd = m_CursorPos;
			}
			KeyHandled = true;
		}
		else if(Event.m_Key == KEY_LEFT)
		{
			if(SelectionLength && !Selecting)
			{
				m_CursorPos = m_SelectionStart;
			}
			else if(m_CursorPos > 0)
			{
				MoveCursor(REWIND, MoveWord, m_pStr, m_Len, &m_CursorPos);
				if(Selecting)
				{
					if(m_SelectionStart == OldCursorPos) // expand start first
						m_SelectionStart = m_CursorPos;
					else if(m_SelectionEnd == OldCursorPos)
						m_SelectionEnd = m_CursorPos;
					if(m_SelectionStart > m_SelectionEnd)
						std::swap(m_SelectionStart, m_SelectionEnd);
				}
			}

			if(!Selecting)
			{
				m_SelectionStart = m_SelectionEnd = m_CursorPos;
			}
			KeyHandled = true;
		}
		else if(Event.m_Key == KEY_RIGHT)
		{
			if(SelectionLength && !Selecting)
			{
				m_CursorPos = m_SelectionEnd;
			}
			else if(m_CursorPos < m_Len)
			{
				MoveCursor(FORWARD, MoveWord, m_pStr, m_Len, &m_CursorPos);
				if(Selecting)
				{
					if(m_SelectionEnd == OldCursorPos) // expand end first
						m_SelectionEnd = m_CursorPos;
					else if(m_SelectionStart == OldCursorPos)
						m_SelectionStart = m_CursorPos;
					if(m_SelectionStart > m_SelectionEnd)
						std::swap(m_SelectionStart, m_SelectionEnd);
				}
			}

			if(!Selecting)
			{
				m_SelectionStart = m_SelectionEnd = m_CursorPos;
			}
			KeyHandled = true;
		}
		else if(Event.m_Key == KEY_HOME)
		{
			if(Selecting)
			{
				if(SelectionLength && m_CursorPos == m_SelectionEnd)
					m_SelectionEnd = m_SelectionStart;
			}
			else
			{
				m_SelectionEnd = 0;
			}
			m_CursorPos = 0;
			m_SelectionStart = 0;
			KeyHandled = true;
		}
		else if(Event.m_Key == KEY_END)
		{
			if(Selecting)
			{
				if(SelectionLength && m_CursorPos == m_SelectionStart)
					m_SelectionStart = m_SelectionEnd;
			}
			else
			{
				m_SelectionStart = m_Len;
			}
			m_CursorPos = m_Len;
			m_SelectionEnd = m_Len;
			KeyHandled = true;
		}
		else if(ModPressed && !AltPressed && Event.m_Key == KEY_V)
		{
			std::string ClipboardText = Input()->GetClipboardText();
			if(!ClipboardText.empty())
			{
				// 多行输入整段插入：走按行回调会把换行拆没。
				if(m_pfnClipboardLineCallback != nullptr && !m_Multiline)
				{
					// Split clipboard text into multiple lines. Send all complete lines to callback.
					// The lineinput is set to the last clipboard line.
					bool FirstLine = true;
					size_t i, Begin = 0;
					for(i = 0; i < ClipboardText.length(); i++)
					{
						if(ClipboardText[i] == '\n')
						{
							size_t End = i;
							if(End > 0 && ClipboardText[End - 1] == '\r')
							{
								--End;
							}
							std::string Line = ClipboardText.substr(Begin, End - Begin);
							str_sanitize_cc(Line.data());
							if(FirstLine)
							{
								SetRange(Line.c_str(), m_SelectionStart, m_SelectionEnd);
								FirstLine = false;
							}
							else
							{
								Set(Line.c_str());
							}
							Begin = i + 1;
							m_pfnClipboardLineCallback(GetString());
						}
					}
					std::string Line = ClipboardText.substr(Begin);
					str_sanitize_cc(Line.data());
					if(FirstLine)
						SetRange(Line.c_str(), m_SelectionStart, m_SelectionEnd);
					else
						Set(Line.c_str());
				}
				else
				{
					SanitizePastedText(ClipboardText, m_Multiline);
					SetRange(ClipboardText.c_str(), m_SelectionStart, m_SelectionEnd);
				}
			}
			KeyHandled = true;
		}
		else if(ModPressed && !AltPressed && (Event.m_Key == KEY_C || Event.m_Key == KEY_X) && SelectionLength)
		{
			char *pSelection = m_pStr + m_SelectionStart;
			const char TempChar = pSelection[SelectionLength];
			pSelection[SelectionLength] = '\0';
			Input()->SetClipboardText(pSelection);
			pSelection[SelectionLength] = TempChar;
			if(Event.m_Key == KEY_X)
				SetRange("", m_SelectionStart, m_SelectionEnd);
			KeyHandled = true;
		}
		else if(ModPressed && !AltPressed && Event.m_Key == KEY_A)
		{
			m_SelectionStart = 0;
			m_SelectionEnd = m_CursorPos = m_Len;
			KeyHandled = true;
		}
	}

	m_WasCursorChanged |= OldCursorPos != m_CursorPos;
	m_WasCursorChanged |= SelectionLength != GetSelectionLength();
	RecordUndoIfChanged(UndoBefore, UndoCoalesce);
	return KeyHandled;
}

STextBoundingBox CLineInput::Render(const CUIRect *pRect, float FontSize, int Align, bool Changed, float LineWidth, float LineSpacing, const std::vector<STextColorSplit> &vColorSplits, ERenderMode Mode, bool CenterVerticallyByInk)
{
	const bool Draw = Mode == ERenderMode::DRAW;
	const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
	const ColorRGBA PreviousTextOutlineColor = TextRender()->GetTextOutlineColor();
	const ColorRGBA PreviousTextSelectionColor = TextRender()->GetTextSelectionColor();
	const unsigned PreviousRenderFlags = TextRender()->GetRenderFlags();
	const EFontPreset PreviousFontPreset = TextRender()->GetFontPreset();

	// update derived attributes to handle external changes to the buffer
	UpdateStrData();

	if(Draw)
		m_WasRendered = true;

	const char *pDisplayStr = GetDisplayedString();
	const bool Active = IsActive();
	const bool HasComposition = Active && Input()->HasComposition();
	// 候选翻页时组合串可能暂时为空，活跃输入框仍处于组合态。
	const bool IsPlaceholder = pDisplayStr[0] == '\0' && !HasComposition && m_pEmptyText != nullptr;
	if(IsPlaceholder)
	{
		pDisplayStr = m_pEmptyText;
		m_MouseSelection.m_Selecting = false;
		ColorRGBA PlaceholderColor = PreviousTextColor;
		PlaceholderColor.a *= 0.75f;
		TextRender()->TextColor(PlaceholderColor);
	}

	CTextCursor Cursor;
	Cursor.m_UseByteOffsets = m_Multiline;
	const auto ToTextOffset = [&](size_t Offset) {
		return Cursor.m_UseByteOffsets ? static_cast<int>(Offset) : QmByteOffsetToGlyph(pDisplayStr, Offset);
	};
	const auto ToActualOffset = [&](int Offset) {
		return OffsetFromDisplayToActual(Cursor.m_UseByteOffsets ? static_cast<size_t>(Offset) : QmGlyphToByteOffset(pDisplayStr, Offset));
	};
	if(!Draw)
		Cursor.m_Flags &= ~TEXTFLAG_RENDER;
	// 光标和选区都不进入文本容器。选区先通过无渲染预遍历计算并绘制，
	// 再绘制文字，避免全选覆盖文字或污染后续 UI 文本的容器命令。
	Cursor.m_RenderCursor = false;
	Cursor.m_RenderSelection = false;
	if(Active)
	{
		// 光标位置或文字变化后重新从亮相段起算一个完整脉冲，同时保留外部 KeepCaretVisibleUntil 的恒亮窗口。
		if(Changed)
		{
			const double Now = qm_text_caret::NowSeconds();
			m_CaretBlinkAnchorSec = Now;
			m_CaretVisibleUntil = std::max(m_CaretVisibleUntil, Now + ui_token::motion::CARET_BLINK_PERIOD_SEC * ui_token::motion::CARET_BLINK_DUTY);
		}
		size_t CaretOffset = OffsetFromActualToDisplay(GetCursorOffset());
		size_t DisplayCompositionStart = 0;
		size_t DisplayCompositionEnd = 0;
		std::string DisplayStrBuffer;
		if(HasComposition)
		{
			const auto [ReplaceStart, ReplaceEnd] = GetSelectionOrCursorRange();
			const std::string_view DisplayStr(pDisplayStr);
			const size_t DisplayReplaceStart = std::min(OffsetFromActualToDisplay(ReplaceStart), DisplayStr.size());
			const size_t DisplayReplaceEnd = std::min(OffsetFromActualToDisplay(ReplaceEnd), DisplayStr.size());
			const int CompositionLength = Input()->GetCompositionLength();
			const size_t CompositionCursorByte = static_cast<size_t>(std::clamp(Input()->GetCompositionCursor(), 0, CompositionLength));
			DisplayCompositionStart = DisplayReplaceStart;
			DisplayCompositionEnd = DisplayCompositionStart + CompositionLength;
			CaretOffset = DisplayCompositionStart + CompositionCursorByte;
			// 只替换显示区间。保留原文和选区，交给文本提交事件一起写入。
			DisplayStrBuffer.reserve(DisplayStr.size() - (DisplayReplaceEnd - DisplayReplaceStart) + CompositionLength);
			DisplayStrBuffer.append(DisplayStr.substr(0, DisplayReplaceStart));
			DisplayStrBuffer.append(Input()->GetComposition(), CompositionLength);
			DisplayStrBuffer.append(DisplayStr.substr(DisplayReplaceEnd));
			pDisplayStr = DisplayStrBuffer.c_str();
		}
		if(Draw)
			m_InputMotion.Update(pDisplayStr, time_get_nanoseconds(), g_Config.m_QmUiMotionLevel,
				!IsPlaceholder && !IsHidden() && !m_MouseSelection.m_Selecting && (HasComposition || !HasSelection()));

		const STextBoundingBox BoundingBox = TextRender()->TextBoundingBox(FontSize, pDisplayStr, -1, LineWidth, LineSpacing);
		// 普通单行输入按字体行高居中，避免 "ca"→"ch" 时字形高度变化让整行上下跳。
		// 数值框显式要求按最大字形居中（CenterVerticallyByInk），让数字与单位
		// 共用同一视觉中心；多行或无字形数据仍走整行框居中。
		const float *pInkHeight = CenterVerticallyByInk && BoundingBox.m_LineCount == 1 && BoundingBox.m_MaxCharacterHeight > 0.0f ? &BoundingBox.m_MaxCharacterHeight : nullptr;
		vec2 CursorPos = CUi::CalcAlignedCursorPos(pRect, BoundingBox.Size(), Align, pInkHeight);
		QmApplyMultilineScrollY(LineWidth, pRect, BoundingBox, m_ScrollOffsetY, CursorPos);

		Cursor.SetPosition(CursorPos);
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = LineWidth;
		Cursor.m_ForceCursorRendering = Changed;
		Cursor.m_LineSpacing = LineSpacing;
		Cursor.m_PressMouse.x = m_MouseSelection.m_PressMouse.x;
		Cursor.m_ReleaseMouse.x = m_MouseSelection.m_ReleaseMouse.x;
		Cursor.m_vColorSplits = vColorSplits;
		if(LineWidth < 0.0f)
		{
			// Using a Y position that's always inside the line input makes it so the selection does not reset when
			// the mouse is moved outside the line input while selecting, which would otherwise be very inconvenient.
			// This is a single line cursor, so we don't need the Y position to support selection over multiple lines.
			Cursor.m_PressMouse.y = CursorPos.y + BoundingBox.m_H / 2.0f;
			Cursor.m_ReleaseMouse.y = CursorPos.y + BoundingBox.m_H / 2.0f;
		}
		else
		{
			Cursor.m_PressMouse.y = m_MouseSelection.m_PressMouse.y;
			Cursor.m_ReleaseMouse.y = m_MouseSelection.m_ReleaseMouse.y;
		}

		auto RenderTextWithSelectionUnderlay = [&]() {
			if(Cursor.m_CalculateSelectionMode != TEXT_CURSOR_SELECTION_MODE_NONE)
			{
				CTextCursor SelectionCursor = Cursor;
				SelectionCursor.m_Flags &= ~TEXTFLAG_RENDER;
				SelectionCursor.m_RenderCursor = false;
				SelectionCursor.m_RenderSelection = false;
				TextRender()->TextEx(&SelectionCursor, pDisplayStr);

				if(SelectionCursor.m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE && SelectionCursor.m_CursorCharacter >= 0)
				{
					SetCursorOffset(ToActualOffset(SelectionCursor.m_CursorCharacter));
				}
				if(SelectionCursor.m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_CALCULATE && SelectionCursor.m_SelectionStart >= 0 && SelectionCursor.m_SelectionEnd >= 0)
				{
					SetSelection(ToActualOffset(SelectionCursor.m_SelectionStart), ToActualOffset(SelectionCursor.m_SelectionEnd));
				}

				if(Draw)
					RenderSelection(SelectionCursor, TextRender()->GetTextSelectionColor());
				Cursor.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
				Cursor.m_CursorCharacter = SelectionCursor.m_CursorCharacter;
				Cursor.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_NONE;
			}
			// 缩放仅进入主文字绘制，选区预遍历和实际光标仍使用原排版。
			if(Draw)
				m_InputMotion.FillCharOffsets(Cursor.m_vCharOffsets);
			TextRender()->TextEx(&Cursor, pDisplayStr);
		};

		if(HasComposition)
		{
			// We need to track the last composition cursor position separately, because the composition
			// cursor movement does not cause an input event that would set the Changed variable.
			Cursor.m_ForceCursorRendering |= m_LastCompositionCursorPos != CaretOffset;
			m_LastCompositionCursorPos = CaretOffset;
			Cursor.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
			Cursor.m_CursorCharacter = ToTextOffset(CaretOffset);
			Cursor.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_SET;
			Cursor.m_SelectionHeightFactor = 0.1f;
			Cursor.m_SelectionStart = ToTextOffset(DisplayCompositionStart);
			Cursor.m_SelectionEnd = ToTextOffset(DisplayCompositionEnd);
			TextRender()->TextSelectionColor(qm_theme::IME.m_CompositionSelection);
			RenderTextWithSelectionUnderlay();
			TextRender()->TextSelectionColor(PreviousTextSelectionColor);
		}
		else if(GetSelectionLength())
		{
			const size_t Start = OffsetFromActualToDisplay(GetSelectionStart());
			const size_t End = OffsetFromActualToDisplay(GetSelectionEnd());
			Cursor.m_CursorMode = m_MouseSelection.m_Selecting ? TEXT_CURSOR_CURSOR_MODE_CALCULATE : TEXT_CURSOR_CURSOR_MODE_SET;
			Cursor.m_CursorCharacter = ToTextOffset(CaretOffset);
			Cursor.m_CalculateSelectionMode = m_MouseSelection.m_Selecting ? TEXT_CURSOR_SELECTION_MODE_CALCULATE : TEXT_CURSOR_SELECTION_MODE_SET;
			Cursor.m_SelectionStart = ToTextOffset(Start);
			Cursor.m_SelectionEnd = ToTextOffset(End);
			RenderTextWithSelectionUnderlay();
		}
		else
		{
			Cursor.m_CursorMode = m_MouseSelection.m_Selecting ? TEXT_CURSOR_CURSOR_MODE_CALCULATE : TEXT_CURSOR_CURSOR_MODE_SET;
			Cursor.m_CursorCharacter = ToTextOffset(CaretOffset);
			Cursor.m_CalculateSelectionMode = m_MouseSelection.m_Selecting ? TEXT_CURSOR_SELECTION_MODE_CALCULATE : TEXT_CURSOR_SELECTION_MODE_NONE;
			RenderTextWithSelectionUnderlay();
		}

		if(Cursor.m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE && Cursor.m_CursorCharacter >= 0)
		{
			SetCursorOffset(ToActualOffset(Cursor.m_CursorCharacter));
		}
		if(Cursor.m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_CALCULATE && Cursor.m_SelectionStart >= 0 && Cursor.m_SelectionEnd >= 0)
		{
			SetSelection(ToActualOffset(Cursor.m_SelectionStart), ToActualOffset(Cursor.m_SelectionEnd));
		}

		if(Cursor.m_HasCursorRenderedPosition)
		{
			m_CaretPosition = Cursor.m_CursorRenderedPosition;
			// INPUT 趟只消费编辑通知；DRAW 趟由 Cursor.m_ForceCursorRendering 直接给出恒亮。
			// 闪烁相位统一由绝对时间推导，这里不再保存每个输入框各自的闪烁起点。
			if(Draw)
			{
				const CUIRect CaretBounds = pRect != nullptr ? *pRect : CUIRect{};
				RenderCaret(Cursor, Cursor.m_ForceCursorRendering, TextRender()->GetTextColor(), TextRender()->GetTextOutlineColor(), CaretBounds);
			}
			// 主 Cursor 已完成文本、选择区、光标和 IME 锚点位置计算，不能再创建一套
			// 重复文字容器。第二次 TextEx 会为同一输入额外插入图形命令，并在 caret
			// 闪烁边界与主容器交错。
			if(Draw)
				SetCompositionWindowPosition(m_CaretPosition + vec2(0.0f, Cursor.m_AlignedFontSize / 2.0f), Cursor.m_AlignedFontSize);
		}
	}
	else
	{
		const STextBoundingBox BoundingBox = TextRender()->TextBoundingBox(FontSize, pDisplayStr, -1, LineWidth, LineSpacing);
		// 与激活态一致：普通单行按行框居中，数值框可选按最大字形居中。
		const float *pInkHeight = CenterVerticallyByInk && BoundingBox.m_LineCount == 1 && BoundingBox.m_MaxCharacterHeight > 0.0f ? &BoundingBox.m_MaxCharacterHeight : nullptr;
		vec2 CursorPos = CUi::CalcAlignedCursorPos(pRect, BoundingBox.Size(), Align, pInkHeight);
		QmApplyMultilineScrollY(LineWidth, pRect, BoundingBox, m_ScrollOffsetY, CursorPos);
		Cursor.SetPosition(CursorPos);
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = LineWidth;
		Cursor.m_LineSpacing = LineSpacing;
		Cursor.m_vColorSplits = vColorSplits;
		TextRender()->TextEx(&Cursor, pDisplayStr);
	}

	TextRender()->SetRenderFlags(PreviousRenderFlags);
	TextRender()->SetFontPreset(PreviousFontPreset);
	TextRender()->TextOutlineColor(PreviousTextOutlineColor);
	TextRender()->TextSelectionColor(PreviousTextSelectionColor);
	TextRender()->TextColor(PreviousTextColor);

	return Cursor.BoundingBox();
}

void CLineInput::RenderSelection(const CTextCursor &Cursor, ColorRGBA SelectionColor)
{
	if(Cursor.m_vSelectionQuads.empty())
		return;

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(SelectionColor);
	Graphics()->QuadsDrawTL(Cursor.m_vSelectionQuads.data(), Cursor.m_vSelectionQuads.size());
	Graphics()->QuadsEnd();
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CLineInput::RenderCaret(const CTextCursor &Cursor, bool ForceVisible, ColorRGBA TextColor, ColorRGBA TextOutlineColor, const CUIRect &Bounds)
{
	if(!Cursor.m_HasCursorRenderedPosition)
		return;
	const vec2 DrawPosition = m_AnimateCaretPosition ?
					  m_InputMotion.ResolveCaret(Cursor.m_CursorRenderedPosition, Cursor.m_AlignedFontSize,
						  m_MouseSelection.m_Selecting || (!Input()->HasComposition() && HasSelection()) || m_ScrollOffsetChange != 0.0f) :
					  Cursor.m_CursorRenderedPosition;

	const float CaretHeight = std::max(0.0f, Cursor.m_AlignedFontSize);
	if(CaretHeight <= 0.0f)
		return;

	// 光标粗细以物理像素为准：把「世界坐标 → 屏幕像素」的换算交给几何组件，
	// 换分辨率或换 UI 缩放时不改变观感，调用点也不出现像素常量。
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float WorldPerPixel = (ScreenX1 - ScreenX0) / (float)std::max(Graphics()->ScreenWidth(), 1);

	qm_text_caret::SCaretParams Params;
	Params.m_Style = qm_text_caret::StyleFromConfig(g_Config.m_QmTextCaretStyle);
	Params.m_Cell = {DrawPosition.x, DrawPosition.y, 0.0f, CaretHeight};
	if(m_CaretBarCenterOffsetY > 0.0f)
		Params.m_BarCenterY = Cursor.m_CursorRenderedPosition.y + m_CaretBarCenterOffsetY;
	Params.m_WorldPerPixel = WorldPerPixel;
	// 相位按激活/最后变化锚点起算：新激活的输入框从亮相段开始（显→隐），
	// 而不是撞上进程时钟的任意相位；组件本身仍不保存跨帧状态。
	const double Now = qm_text_caret::NowSeconds();
	Params.m_TimeSec = Now - m_CaretBlinkAnchorSec;
	// 选区与输入法组合期间恒亮（与既有观感一致）；动效等级关闭时同样恒亮，不闪成半周期可见。
	Params.m_Blink = qm_text_caret::ShouldBlink(!ForceVisible && !CaretHeldVisible(Now), g_Config.m_QmUiMotionLevel);
	Params.m_HorizBounds = Bounds;

	const qm_text_caret::SCaretShape Shape = qm_text_caret::ResolveShape(Params);
	if(!Shape.m_Visible)
		return;
	qm_text_caret::Render(Graphics(), Shape, TextColor, TextOutlineColor);
}

bool CLineInput::ValidateActiveInputRenderedThisFrame()
{
	// Check if the active line input was not rendered and deactivate it in that case.
	// This can happen e.g. when an input in the ingame menu is active and the menu is
	// closed or when switching between menu and editor with an active input.
	CLineInput *pActiveInput = GetActiveInput();
	if(pActiveInput == nullptr)
		return false;
	if(pActiveInput->m_WasRendered)
	{
		pActiveInput->m_WasRendered = false;
		return true;
	}
	pActiveInput->Deactivate();
	return false;
}

bool CLineInput::RenderLegacyCandidates()
{
	// 本帧可见性与 IME 会话已由管理器统一验证，这里只绘制仍活动的输入框。
	if(GetActiveInput() == nullptr)
		return false;

	const int CandidateCount = Input()->GetCandidateCount();
	if(!Input()->HasComposition() || CandidateCount <= 0)
		return true;

	const float FontSize = 7.0f;
	const float Padding = 1.0f;
	const float Margin = 4.0f;
	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	const int ScreenWidth = std::max(Graphics()->ScreenWidth(), 1);
	const int ScreenHeight = std::max(Graphics()->ScreenHeight(), 1);

	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	float LongestCandidateWidth = 0.0f;
	for(int i = 0; i < CandidateCount; ++i)
		LongestCandidateWidth = std::max(LongestCandidateWidth, TextRender()->TextWidth(FontSize, Input()->GetCandidate(i)));

	const float NumOffset = 8.0f;
	const float RectWidth = LongestCandidateWidth + Margin + NumOffset + 2.0f * Padding;
	const float RectHeight = CandidateCount * (FontSize + 2.0f * Padding) + Margin;

	vec2 Position = ms_CompositionWindowPosition / vec2(ScreenWidth, ScreenHeight) * vec2(Width, Height);
	Position.y += Margin;

	if(Position.x + RectWidth + Margin > Width)
		Position.x -= Position.x + RectWidth + Margin - Width;

	if(Position.y + RectHeight + Margin > Height)
		Position.y -= RectHeight + ms_CompositionLineHeight / ScreenHeight * Height + 2.0f * Margin;

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	Graphics()->SetColor(0.0f, 0.0f, 0.0f, 0.8f);
	IGraphics::CQuadItem Quad(Position.x + 0.75f, Position.y + 0.75f, RectWidth, RectHeight);
	Graphics()->QuadsDrawTL(&Quad, 1);

	Graphics()->SetColor(0.15f, 0.15f, 0.15f, 1.0f);
	Quad = IGraphics::CQuadItem(Position.x, Position.y, RectWidth, RectHeight);
	Graphics()->QuadsDrawTL(&Quad, 1);

	const int SelectedIndex = qm_ime_overlay::NormalizeSelectedCandidateIndex(Input()->GetCandidateSelectedIndex(), CandidateCount);
	if(SelectedIndex >= 0)
	{
		Graphics()->SetColor(0.1f, 0.4f, 0.8f, 1.0f);
		Quad = IGraphics::CQuadItem(Position.x + Margin / 4.0f, Position.y + Margin / 2.0f + SelectedIndex * (FontSize + 2.0f * Padding), RectWidth - Margin / 2.0f, FontSize + 2.0f * Padding);
		Graphics()->QuadsDrawTL(&Quad, 1);
	}
	Graphics()->QuadsEnd();

	for(int i = 0; i < CandidateCount; ++i)
	{
		char aBuf[3];
		str_format(aBuf, sizeof(aBuf), "%d.", (i + 1) % 10);

		const float PosX = Position.x + Margin / 2.0f + Padding;
		const float PosY = Position.y + Margin / 2.0f + i * (FontSize + 2.0f * Padding) + Padding;
		TextRender()->TextColor(0.6f, 0.6f, 0.6f, 1.0f);
		TextRender()->Text(PosX, PosY, FontSize, aBuf);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
		TextRender()->Text(PosX + NumOffset, PosY, FontSize, Input()->GetCandidate(i));
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	return true;
}

void CLineInput::SetCompositionWindowPosition(vec2 Anchor, float LineHeight)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	const int ScreenWidth = std::max(Graphics()->ScreenWidth(), 1);
	const int ScreenHeight = std::max(Graphics()->ScreenHeight(), 1);
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const vec2 ScreenScale = vec2(ScreenWidth / std::max(1.0f, ScreenX1 - ScreenX0),
		ScreenHeight / std::max(1.0f, ScreenY1 - ScreenY0));
	ms_CompositionWindowPosition = Anchor * ScreenScale;
	ms_CompositionLineHeight = LineHeight * ScreenScale.y;
	Input()->SetCompositionWindowPosition(ms_CompositionWindowPosition.x, ms_CompositionWindowPosition.y, ms_CompositionLineHeight);
}

void CLineInput::Activate(EInputPriority Priority)
{
	if(IsActive())
		return;
	if(ms_ActiveInputPriority != EInputPriority::NONE && Priority < ms_ActiveInputPriority)
		return; // do not replace a higher priority input
	if(ms_pActiveInput)
		ms_pActiveInput->OnDeactivate();
	ms_pActiveInput = this;
	ms_pActiveInput->OnActivate();
	ms_ActiveInputPriority = Priority;
}

void CLineInput::Deactivate() const
{
	if(!IsActive())
		return;
	ms_pActiveInput->OnDeactivate();
	ms_pActiveInput = nullptr;
	ms_ActiveInputPriority = EInputPriority::NONE;
}

void CLineInput::OnActivate()
{
	m_InputMotion.Reset();
	// 每个输入框激活时相位归零：先亮相半个周期再熄灭，符合编辑器光标「点了就亮」的预期。
	m_CaretBlinkAnchorSec = qm_text_caret::NowSeconds();
	if(!TextInputAutoManaged())
		Input()->StartTextInput();
}

void CLineInput::OnDeactivate()
{
	m_InputMotion.Reset();
	if(!TextInputAutoManaged())
		Input()->StopTextInput();
	m_MouseSelection.m_Selecting = false;
	if(IsHidden())
		ClearUndoHistory();
}

void CLineInputNumber::SetInteger(int Number, int Base, int HexPrefix)
{
	char aBuf[32];
	switch(Base)
	{
	case 10:
		str_format(aBuf, sizeof(aBuf), "%d", Number);
		break;
	case 16:
		str_format(aBuf, sizeof(aBuf), "%0*X", HexPrefix, Number);
		break;
	default:
		dbg_assert_failed("Base %d unsupported", Base);
	}
	if(str_comp(aBuf, GetString()) != 0)
		Set(aBuf);
}

int CLineInputNumber::GetInteger(int Base) const
{
	if(Base == 10)
	{
		double Result = te_interp(GetString(), nullptr);
		if(std::isfinite(Result))
			return (int)std::round(Result);
	}
	return str_toint_base(GetString(), Base);
}

void CLineInputNumber::SetInteger64(int64_t Number, int Base, int HexPrefix)
{
	char aBuf[64];
	switch(Base)
	{
	case 10:
		str_format(aBuf, sizeof(aBuf), "%" PRId64, Number);
		break;
	case 16:
		str_format(aBuf, sizeof(aBuf), "%0*" PRIX64, HexPrefix, Number);
		break;
	default:
		dbg_assert_failed("Base %d unsupported", Base);
	}
	if(str_comp(aBuf, GetString()) != 0)
		Set(aBuf);
}

int64_t CLineInputNumber::GetInteger64(int Base) const
{
	if(Base == 10)
	{
		double Result = te_interp(GetString(), nullptr);
		if(std::isfinite(Result))
			return (int64_t)std::round(Result);
	}
	return str_toint64_base(GetString(), Base);
}

void CLineInputNumber::SetFloat(float Number)
{
	char aBuf[32];
	str_format(aBuf, sizeof(aBuf), "%.3f", Number);
	if(str_comp(aBuf, GetString()) != 0)
		Set(aBuf);
}

float CLineInputNumber::GetFloat() const
{
	// return str_tofloat(GetString());
	return (float)te_interp(GetString(), nullptr);
}
