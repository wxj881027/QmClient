#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_EMOJI_HUD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_EMOJI_HUD_H

#include "chat_emoji.h"

#include <base/str.h>

#include <engine/input.h>
#include <engine/keys.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/lineinput.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// 聊天表情补全宫格状态与几何布局；仅产出待编辑文本，发送仍由聊天输入框负责。
class CQmChatEmojiHud
{
public:
	struct SRect
	{
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
	};

	struct SCandidate
	{
		std::string m_Code;
		EQmChatEmoji m_Emoji = EQmChatEmoji::NONE;
	};

	struct SLayout
	{
		float m_X = 0.0f;
		float m_Y = 0.0f;
		float m_W = 0.0f;
		float m_H = 0.0f;
		float m_HeaderHeight = 0.0f;
		float m_HeaderFontSize = 0.0f;
		float m_CodeFontSize = 0.0f;
		float m_EmojiSize = 0.0f;
		float m_GridX = 0.0f;
		float m_GridY = 0.0f;
		float m_CellWidth = 0.0f;
		float m_CellHeight = 0.0f;
		float m_CellGap = 0.0f;
		int m_Columns = 0;
		int m_TotalRows = 0;
		int m_VisibleRows = 0;
		bool m_HasScrollbar = false;
	};

private:
	std::vector<SCandidate> m_vCandidates;
	std::string m_Input;
	size_t m_Cursor = 0;
	size_t m_TokenStart = 0;
	size_t m_TokenEnd = 0;
	size_t m_ColonLength = 0;
	bool m_Browsing = false;
	bool m_Enabled = false;
	bool m_Valid = false;
	bool m_Active = false;
	SLayout m_Layout;
	int m_RowOffset = 0;
	int m_PressedIndex = -1;
	int m_Selected = -1;
	float m_InputOffsetX = 0.0f;
	float m_InputOffsetY = 0.0f;
	float m_InputScale = 1.0f;

	bool MatchesInput(const char *pInput, size_t Cursor) const
	{
		return m_Valid && m_Active && pInput != nullptr && m_Input == pInput && m_Cursor == Cursor;
	}

	void KeepSelectionVisible()
	{
		if(m_Selected < 0 || m_Layout.m_VisibleRows <= 0 || m_Layout.m_Columns <= 0)
			return;
		const int SelectedRow = m_Selected / m_Layout.m_Columns;
		if(SelectedRow < m_RowOffset)
			m_RowOffset = SelectedRow;
		else if(SelectedRow >= m_RowOffset + m_Layout.m_VisibleRows)
			m_RowOffset = SelectedRow - m_Layout.m_VisibleRows + 1;
	}

	bool Complete(int Index, const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor)
	{
		Completion.clear();
		if(!MatchesInput(pInput, Cursor) || Index < 0 || Index >= Count())
			return false;
		const SCandidate &Candidate = m_vCandidates[Index];
		Completion.assign(m_Input, 0, m_TokenStart);
		// 保留用户输入的半角 ':' 或全角 '：'。
		Completion.append(m_Input, m_TokenStart, m_ColonLength);
		Completion.append(Candidate.m_Code, m_Browsing ? 0 : 1, std::string::npos);
		NewCursor = Completion.size();
		Completion.append(m_Input, m_TokenEnd, std::string::npos);
		// 补全只编辑一次；再次 Enter 交还聊天发送路径。
		// 已插入的短码本身也以冒号开头；输入再次改变前不要重新弹出宫格。
		Dismiss();
		m_Input = Completion;
		m_Cursor = NewCursor;
		return true;
	}

public:
	void Hide()
	{
		m_Browsing = false;
		m_Valid = false;
		m_Active = false;
		m_Layout = {};
		m_RowOffset = 0;
		m_PressedIndex = -1;
		m_Selected = -1;
	}

	void Dismiss()
	{
		Hide();
		m_Valid = true;
		m_vCandidates.clear();
	}

	bool Browsing() const { return m_Browsing; }
	bool Browsing(const char *pInput, size_t Cursor) const { return m_Browsing && MatchesInput(pInput, Cursor); }

	void ToggleBrowser(const char *pInput, size_t Cursor)
	{
		if(Active() && MatchesInput(pInput, Cursor))
		{
			Dismiss();
			return;
		}
		if(!pInput || Cursor > static_cast<size_t>(str_length(pInput)))
			return;
		Hide();
		m_Input = pInput;
		m_Cursor = m_TokenStart = m_TokenEnd = Cursor;
		m_ColonLength = 0;
		m_Browsing = m_Enabled = m_Valid = m_Active = true;
		m_vCandidates.clear();
		for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
			AddEmoji(Emoji);
		m_Selected = 0;
	}

	bool BeginUpdate(const char *pInput, size_t Cursor, bool Enabled)
	{
		if(m_Valid && pInput != nullptr && m_Input == pInput && m_Cursor == Cursor && m_Enabled == Enabled)
			return false;

		Hide();
		m_Valid = true;
		m_Input = pInput != nullptr ? pInput : "";
		m_Cursor = Cursor;
		m_Enabled = Enabled;
		m_vCandidates.clear();
		m_TokenStart = 0;
		m_TokenEnd = 0;
		m_ColonLength = 0;
		if(!Enabled || Cursor > m_Input.size())
			return true;

		m_TokenStart = Cursor;
		while(m_TokenStart > 0 && !str_isspace(m_Input[m_TokenStart - 1]))
			--m_TokenStart;
		m_TokenEnd = Cursor;
		while(m_TokenEnd < m_Input.size() && !str_isspace(m_Input[m_TokenEnd]))
			++m_TokenEnd;
		if(m_TokenEnd > m_TokenStart)
			m_ColonLength = static_cast<size_t>(QmChatEmojiColonUtf8Length(m_Input.c_str() + m_TokenStart));
		if(m_ColonLength > 0 && Cursor >= m_TokenStart + m_ColonLength)
			m_Active = true;
		return true;
	}

	void AddEmoji(const char *pCode, EQmChatEmoji Emoji = EQmChatEmoji::NONE)
	{
		if(!m_Active || pCode == nullptr || pCode[0] != ':')
			return;
		const size_t PrefixStart = m_TokenStart + m_ColonLength;
		const std::string Prefix = m_Input.substr(PrefixStart, m_Cursor - PrefixStart);
		if(!str_startswith_nocase(pCode + 1, Prefix.c_str()))
			return;
		const EQmChatEmoji ResolvedEmoji = Emoji != EQmChatEmoji::NONE ? Emoji : QmChatEmojiFromText(pCode);
		m_vCandidates.push_back({pCode, ResolvedEmoji});
	}

	void AddEmoji(const SQmChatEmojiDefinition &Definition)
	{
		AddEmoji(Definition.m_pText, Definition.m_Emoji);
	}

	void EndUpdate()
	{
		// 保持官方定义顺序，与 Tab 循环补全一致。
	}

	void SetLayout(float X, float Bottom, float AvailableHeight, float FontSize, float ScreenLeft, float ScreenRight)
	{
		namespace Token = ui_token::chat::emoji_hud;
		m_Layout = {};
		const float AvailableWidth = ScreenRight - ScreenLeft;
		if(!m_Valid || !m_Active || m_vCandidates.empty() || AvailableWidth <= 0.0f || AvailableHeight <= 0.0f)
			return;

		const float EmojiSize = Token::EmojiSize(FontSize);
		const float CodeFontSize = Token::CodeFontSize(FontSize);
		const float HeaderFontSize = Token::HeaderFontSize(FontSize);
		const float HeaderHeight = HeaderFontSize + Token::HEADER_PADDING_Y * 2.0f;
		const float CellWidth = EmojiSize + Token::CELL_PADDING_X * 2.0f;
		const float CellHeight = Token::CELL_PADDING_TOP + EmojiSize + Token::CELL_EMOJI_CODE_GAP + CodeFontSize + Token::CELL_PADDING_BOTTOM;
		const float CellGap = Token::CELL_GAP;
		const float PadX = Token::PANEL_PADDING_X;
		const float PadY = Token::PANEL_PADDING_Y;

		const int CandidateCount = Count();
		const auto MaxColsForWidth = [&](float WidthLimit) -> int {
			const float Usable = WidthLimit - PadX * 2.0f;
			if(Usable < CellWidth)
				return 0;
			const int Fit = (int)std::floor((Usable + CellGap) / (CellWidth + CellGap));
			return std::clamp(Fit, 0, std::min(Token::MAX_COLUMNS, CandidateCount));
		};

		int Columns = MaxColsForWidth(AvailableWidth);
		if(Columns <= 0)
			return;

		const float GridAvailableHeight = AvailableHeight - HeaderHeight - PadY * 2.0f;
		if(GridAvailableHeight < CellHeight)
			return;
		const int AvailableRows = std::max(0, (int)std::floor((GridAvailableHeight + CellGap) / (CellHeight + CellGap)));
		if(AvailableRows <= 0)
			return;

		int TotalRows = (CandidateCount + Columns - 1) / Columns;
		int VisibleRows = std::min({Token::MAX_VISIBLE_ROWS, TotalRows, AvailableRows});
		if(VisibleRows <= 0)
			return;

		bool HasScrollbar = VisibleRows < TotalRows;
		float ScrollbarReserve = 0.0f;
		if(HasScrollbar)
		{
			const float Reserve = Token::SCROLLBAR_WIDTH + Token::SCROLLBAR_GAP;
			const int ColsWithScrollbar = MaxColsForWidth(AvailableWidth - Reserve);
			if(ColsWithScrollbar >= 1)
			{
				Columns = ColsWithScrollbar;
				TotalRows = (CandidateCount + Columns - 1) / Columns;
				VisibleRows = std::min({Token::MAX_VISIBLE_ROWS, TotalRows, AvailableRows});
				HasScrollbar = VisibleRows < TotalRows;
				ScrollbarReserve = HasScrollbar ? Reserve : 0.0f;
			}
			else
			{
				HasScrollbar = false;
			}
		}

		const float GridWidth = Columns * CellWidth + (Columns - 1) * CellGap;
		const float GridHeight = VisibleRows * CellHeight + (VisibleRows - 1) * CellGap;
		const float ContentWidth = GridWidth + PadX * 2.0f + ScrollbarReserve;
		const float PanelWidth = std::min(AvailableWidth, std::max(Token::MIN_PANEL_WIDTH, ContentWidth));
		const float PanelHeight = HeaderHeight + PadY * 2.0f + GridHeight;
		const float RightmostX = std::max(ScreenLeft, ScreenRight - PanelWidth);
		const float PanelX = std::clamp(X, ScreenLeft, RightmostX);
		const float PanelY = Bottom - PanelHeight;

		m_Layout = {
			PanelX,
			PanelY,
			PanelWidth,
			PanelHeight,
			HeaderHeight,
			HeaderFontSize,
			CodeFontSize,
			EmojiSize,
			PanelX + PadX,
			PanelY + HeaderHeight + PadY,
			CellWidth,
			CellHeight,
			CellGap,
			Columns,
			TotalRows,
			VisibleRows,
			HasScrollbar,
		};
		m_RowOffset = std::clamp(m_RowOffset, 0, std::max(0, TotalRows - VisibleRows));
		KeepSelectionVisible();
	}

	void SetInputTransform(float OffsetX, float OffsetY, float Scale)
	{
		m_InputOffsetX = OffsetX;
		m_InputOffsetY = OffsetY;
		m_InputScale = Scale > 0.0f ? Scale : 1.0f;
	}

	bool Contains(float X, float Y) const
	{
		X = (X - m_InputOffsetX) / m_InputScale;
		Y = (Y - m_InputOffsetY) / m_InputScale;
		return m_Layout.m_VisibleRows > 0 && X >= m_Layout.m_X && X < m_Layout.m_X + m_Layout.m_W && Y >= m_Layout.m_Y && Y < m_Layout.m_Y + m_Layout.m_H;
	}

	bool CellRect(int CandidateIndex, SRect &Out) const
	{
		if(m_Layout.m_VisibleRows <= 0 || m_Layout.m_Columns <= 0 || CandidateIndex < 0 || CandidateIndex >= Count())
			return false;
		const int Row = CandidateIndex / m_Layout.m_Columns;
		const int Col = CandidateIndex % m_Layout.m_Columns;
		if(Row < m_RowOffset || Row >= m_RowOffset + m_Layout.m_VisibleRows)
			return false;
		const int VisibleRow = Row - m_RowOffset;
		Out.m_X = m_Layout.m_GridX + Col * (m_Layout.m_CellWidth + m_Layout.m_CellGap);
		Out.m_Y = m_Layout.m_GridY + VisibleRow * (m_Layout.m_CellHeight + m_Layout.m_CellGap);
		Out.m_W = m_Layout.m_CellWidth;
		Out.m_H = m_Layout.m_CellHeight;
		return true;
	}

	bool ScrollbarTrackRect(SRect &Out) const
	{
		namespace Token = ui_token::chat::emoji_hud;
		if(!m_Layout.m_HasScrollbar || m_Layout.m_TotalRows <= m_Layout.m_VisibleRows || m_Layout.m_VisibleRows <= 0)
			return false;
		const float GridHeight = m_Layout.m_VisibleRows * m_Layout.m_CellHeight + (m_Layout.m_VisibleRows - 1) * m_Layout.m_CellGap;
		Out.m_W = Token::SCROLLBAR_WIDTH;
		Out.m_H = GridHeight;
		Out.m_X = m_Layout.m_X + m_Layout.m_W - Token::PANEL_PADDING_X - Out.m_W;
		Out.m_Y = m_Layout.m_GridY;
		return true;
	}

	bool ScrollbarThumbRect(SRect &Out) const
	{
		namespace Token = ui_token::chat::emoji_hud;
		SRect Track;
		if(!ScrollbarTrackRect(Track))
			return false;
		const float Ratio = (float)m_Layout.m_VisibleRows / (float)m_Layout.m_TotalRows;
		const float ThumbHeight = std::clamp(Track.m_H * Ratio, std::min(Token::SCROLLBAR_MIN_THUMB, Track.m_H), Track.m_H);
		const int MaxOffset = m_Layout.m_TotalRows - m_Layout.m_VisibleRows;
		const float Progress = MaxOffset > 0 ? (float)m_RowOffset / (float)MaxOffset : 0.0f;
		Out.m_X = Track.m_X;
		Out.m_Y = Track.m_Y + (Track.m_H - ThumbHeight) * Progress;
		Out.m_W = Track.m_W;
		Out.m_H = ThumbHeight;
		return true;
	}

	int HoveredIndex(float X, float Y) const
	{
		if(m_Layout.m_VisibleRows <= 0 || m_Layout.m_Columns <= 0)
			return -1;
		const float LocalScreenX = (X - m_InputOffsetX) / m_InputScale;
		const float LocalScreenY = (Y - m_InputOffsetY) / m_InputScale;
		if(LocalScreenX < m_Layout.m_X || LocalScreenX >= m_Layout.m_X + m_Layout.m_W || LocalScreenY < m_Layout.m_Y || LocalScreenY >= m_Layout.m_Y + m_Layout.m_H)
			return -1;
		const float LocalX = LocalScreenX - m_Layout.m_GridX;
		const float LocalY = LocalScreenY - m_Layout.m_GridY;
		if(LocalX < 0.0f || LocalY < 0.0f)
			return -1;
		const float StepX = m_Layout.m_CellWidth + m_Layout.m_CellGap;
		const float StepY = m_Layout.m_CellHeight + m_Layout.m_CellGap;
		const int Col = (int)(LocalX / StepX);
		const int VisibleRow = (int)(LocalY / StepY);
		if(Col < 0 || Col >= m_Layout.m_Columns || VisibleRow < 0 || VisibleRow >= m_Layout.m_VisibleRows)
			return -1;
		if(LocalX - Col * StepX > m_Layout.m_CellWidth || LocalY - VisibleRow * StepY > m_Layout.m_CellHeight)
			return -1;
		const int Index = (m_RowOffset + VisibleRow) * m_Layout.m_Columns + Col;
		return Index < Count() ? Index : -1;
	}

	bool Scroll(float X, float Y, int Direction, const char *pInput, size_t Cursor)
	{
		if(!MatchesInput(pInput, Cursor) || !Contains(X, Y))
			return false;
		m_RowOffset = std::clamp(m_RowOffset + Direction, 0, std::max(0, m_Layout.m_TotalRows - m_Layout.m_VisibleRows));
		m_PressedIndex = -1;
		m_Selected = -1;
		return true;
	}

	bool MoveSelection(int Direction, const char *pInput, size_t Cursor, bool HistoryNavigationActive = false)
	{
		// 从历史回填的草稿仍可显示表情候选，上下键继续交给历史浏览。
		if((HistoryNavigationActive && !m_Browsing) || !MatchesInput(pInput, Cursor) || m_vCandidates.empty() || Direction == 0)
			return false;
		const int Total = Count();
		const int Columns = std::max(1, m_Layout.m_Columns);
		if(m_Selected < 0)
		{
			m_Selected = Direction > 0 ? 0 : Total - 1;
		}
		else if(Total <= Columns)
		{
			m_Selected = (m_Selected + (Direction > 0 ? 1 : -1) + Total) % Total;
		}
		else if(Direction > 0)
		{
			if(m_Selected + Columns < Total)
				m_Selected += Columns;
			else
			{
				const int NextCol = (m_Selected % Columns) + 1;
				m_Selected = NextCol < Columns && NextCol < Total ? NextCol : 0;
			}
		}
		else
		{
			if(m_Selected >= Columns)
				m_Selected -= Columns;
			else
			{
				const int PrevCol = m_Selected == 0 ? std::min(Columns, Total) - 1 : m_Selected - 1;
				const int LastRow = (Total - 1 - PrevCol) / Columns;
				m_Selected = LastRow * Columns + PrevCol;
			}
		}
		m_PressedIndex = -1;
		KeepSelectionVisible();
		return true;
	}

	bool MoveSelectionHorizontal(int Direction, const char *pInput, size_t Cursor, bool HistoryNavigationActive = false)
	{
		// 仅在已进入宫格键盘选中态后才接管左右键，避免未选表情时抢走输入光标移动。
		if((HistoryNavigationActive && !m_Browsing) || m_Selected < 0 || !MatchesInput(pInput, Cursor) || m_vCandidates.empty() || Direction == 0)
			return false;
		const int Total = Count();
		m_Selected = (m_Selected + (Direction > 0 ? 1 : -1) + Total) % Total;
		m_PressedIndex = -1;
		KeepSelectionVisible();
		return true;
	}

	bool CompleteSelected(const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor)
	{
		return Complete(m_Selected, pInput, Cursor, Completion, NewCursor);
	}

	bool Press(float X, float Y, const char *pInput, size_t Cursor)
	{
		m_PressedIndex = -1;
		m_Selected = -1;
		if(!MatchesInput(pInput, Cursor) || !Contains(X, Y))
			return false;
		m_PressedIndex = HoveredIndex(X, Y);
		return true;
	}

	bool Release(float X, float Y, const char *pInput, size_t Cursor, std::string &Completion, size_t &NewCursor)
	{
		Completion.clear();
		const int PressedIndex = m_PressedIndex;
		m_PressedIndex = -1;
		if(!MatchesInput(pInput, Cursor) || PressedIndex < 0 || PressedIndex != HoveredIndex(X, Y))
			return false;
		return Complete(PressedIndex, pInput, Cursor, Completion, NewCursor);
	}

	bool Active() const { return m_Valid && m_Active && !m_vCandidates.empty(); }
	// 即使没有匹配的短码，正在编辑的冒号词也不交给行内建议。
	bool OwnsEmojiInput() const { return m_Valid && (m_Browsing || m_ColonLength > 0); }
	bool Visible() const { return m_Layout.m_VisibleRows > 0; }
	bool IsPressed() const { return m_PressedIndex >= 0; }
	const SLayout &Layout() const { return m_Layout; }
	int RowOffset() const { return m_RowOffset; }
	int Selected() const { return m_Selected; }
	int Count() const { return (int)m_vCandidates.size(); }
	int FirstVisibleIndex() const { return m_Layout.m_VisibleRows > 0 ? m_RowOffset * m_Layout.m_Columns : 0; }
	int LastVisibleIndex() const { return m_Layout.m_VisibleRows > 0 ? std::min(Count(), (m_RowOffset + m_Layout.m_VisibleRows) * m_Layout.m_Columns) : 0; }
	const SCandidate &Candidate(int Index) const { return m_vCandidates[Index]; }
};

class CQmChatInlineEmoji
{
public:
	struct SEntry
	{
		std::string_view m_Word;
		const char *m_pEmoji;
	};

	// 每个词和表情只出现一次。直接插入 Unicode 表情，中文两侧无需为短码补空格。
	static constexpr SEntry ms_aEntries[] = {
		{"笑死", "😂"},
		{"爆笑", "🤣"},
		{"大哭", "😭"},
		{"伤心", "😢"},
		{"生气", "😡"},
		{"骂人", "🤬"},
		{"不爽", "😠"},
		{"尴尬", "😅"},
		{"呵呵", "🙃"},
		{"震惊", "😱"},
		{"害怕", "😨"},
		{"害羞", "😳"},
		{"求求", "🥺"},
		{"帅气", "😎"},
		{"思考", "🤔"},
		{"睡觉", "😴"},
		{"恶心", "🤮"},
		{"炸裂", "🤯"},
		{"沉默", "😶"},
		{"小丑", "🤡"},
		{"演员", "🎭"},
		{"寄了", "💀"},
		{"幽灵", "👻"},
		{"问号", "❓"},
		{"警告", "❗"},
		{"红温", "💢"},
		{"流汗", "💦"},
		{"起飞", "🔥"},
		{"粪图", "💩"},
		{"龟速", "🐢"},
		{"猪头", "🐖"},
		{"狗头", "🐶"},
		{"猫猫", "🐱"},
		{"脑子", "🧠"},
		{"围观", "👀"},
		{"快跑", "🏃"},
		{"炸了", "💣"},
		{"厉害", "👍"},
		{"差评", "👎"},
		{"鼓掌", "👏"},
		{"谢谢", "🙏"},
		{"握手", "🤝"},
		{"没问题", "👌"},
		{"再见", "👋"},
		{"爱心", "❤️"},
		{"心碎", "💔"},
		{"破纪录", "🎉"},
		{"纪录", "🏆"},
		{"吃饭", "🍚"},
		{"喝茶", "☕"},
	};

	static const SEntry *Match(std::string_view Text, size_t Cursor)
	{
		if(Cursor == 0 || Cursor > Text.size() || Text.front() == '/')
			return nullptr;

		const std::string_view Prefix = Text.substr(0, Cursor);
		const SEntry *pBest = nullptr;
		for(const SEntry &Entry : ms_aEntries)
		{
			if((!pBest || Entry.m_Word.size() > pBest->m_Word.size()) && Prefix.ends_with(Entry.m_Word))
				pBest = &Entry;
		}
		if(!pBest)
			return nullptr;
		// 宫格关闭时仍保留原来的冒号 Tab 补全。
		const auto Before = Prefix.substr(0, Cursor - pBest->m_Word.size());
		if(Before.ends_with(':') || Before.ends_with("：") || Before.ends_with("﹕"))
			return nullptr;
		return pBest;
	}

private:
	const SEntry *m_pShown = nullptr;
	float m_Alpha = 0.0f;

	static const SEntry *Candidate(const CLineInput &Line, const IInput &Input, bool Available)
	{
		if(!Available || Line.HasSelection() || Input.HasComposition())
			return nullptr;
		return Match({Line.GetString(), Line.GetLength()}, Line.GetCursorOffset());
	}

public:
	void Hide() { m_pShown = nullptr; }
	const SEntry *Shown() const { return m_pShown; }
	float Alpha() const { return m_Alpha; }

	void Update(const CLineInput &Line, const IInput &Input, bool Available, CUiV2AnimationRuntime &Anim)
	{
		const SEntry *pNext = Candidate(Line, Input, Available);
		if(!pNext)
		{
			Hide();
			return;
		}
		const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("chat_inline_emoji"), reinterpret_cast<uintptr_t>(this));
		if(pNext != m_pShown)
		{
			m_pShown = pNext;
			Anim.SetValue(Node, EUiAnimProperty::ALPHA, ui_token::chat::inline_emoji::INITIAL_ALPHA);
		}
		m_Alpha = Anim.ResolveTargetValue(Node, EUiAnimProperty::ALPHA, 1.0f, ui_token::motion::LIST_ENTRY_FADE);
	}

	bool TryAccept(const IInput::CEvent &Event, CLineInput &Line, const IInput &Input, bool Available)
	{
		if(!m_pShown || Event.m_Key != KEY_TAB || !(Event.m_Flags & IInput::FLAG_PRESS) ||
			Input.ShiftIsPressed() || Input.ModifierIsPressed() || Input.AltIsPressed())
			return false;

		// 同一帧内草稿、光标和输入归属都可能变化，不沿用绘制时的替换范围。
		const SEntry *pEntry = Candidate(Line, Input, Available);
		const bool Accept = pEntry && pEntry == m_pShown;
		Hide();
		if(!Accept)
			return false;

		const size_t Cursor = Line.GetCursorOffset();
		Line.RecordUndoSnapshot();
		Line.SetRange(pEntry->m_pEmoji, Cursor - pEntry->m_Word.size(), Cursor);
		return true;
	}
};

#endif
