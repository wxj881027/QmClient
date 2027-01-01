#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_EMOJI_HUD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_EMOJI_HUD_H

#include "chat_command_context.h"
#include "chat_command_usage.h"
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
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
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

	bool NeedsEmojiCandidates() const { return m_Valid && m_Active; }

	void AddEmoji(const char *pCode, EQmChatEmoji Emoji = EQmChatEmoji::NONE)
	{
		if(!m_Active || pCode == nullptr || pCode[0] != ':')
			return;
		const size_t PrefixStart = m_TokenStart + m_ColonLength;
		const int PrefixLength = static_cast<int>(m_Cursor - PrefixStart);
		if(str_comp_nocase_num(pCode + 1, m_Input.c_str() + PrefixStart, PrefixLength) != 0)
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

	// 同义词共用表情，同词多候选按词表先后决定初始顺序。
	static constexpr SEntry ms_aEntries[] = {
		{"笑死", "😂"},
		{"笑死了", "😂"},
		{"笑死我了", "😂"},
		{"笑哭", "😂"},
		{"哈哈哈", "😂"},
		{"哈哈哈哈", "😂"},
		{"哈哈", "😂"},
		{"笑不活了", "😂"},
		{"爆笑", "🤣"},
		{"笑死", "🤣"},
		{"笑死了", "🤣"},
		{"笑喷了", "🤣"},
		{"哈哈哈", "🤣"},
		{"笑疯了", "🤣"},
		{"笑抽了", "🤣"},
		{"大哭", "😭"},
		{"哭了", "😭"},
		{"呜呜", "😭"},
		{"呜呜呜", "😭"},
		{"泪目", "😭"},
		{"伤心", "😢"},
		{"难过", "😢"},
		{"哭了", "😢"},
		{"委屈", "😢"},
		{"泪目", "😢"},
		{"生气", "😡"},
		{"愤怒", "😡"},
		{"气死了", "😡"},
		{"火大", "😡"},
		{"骂人", "🤬"},
		{"气炸了", "🤬"},
		{"暴怒", "🤬"},
		{"不爽", "😠"},
		{"不高兴", "😠"},
		{"烦死了", "😠"},
		{"尴尬", "😅"},
		{"汗颜", "😅"},
		{"苦笑", "😅"},
		{"呵呵", "🙃"},
		{"倒脸", "🙃"},
		{"无语", "🙃"},
		{"震惊", "😱"},
		{"吓死了", "😱"},
		{"尖叫", "😱"},
		{"害怕", "😨"},
		{"好怕", "😨"},
		{"慌了", "😨"},
		{"害羞", "😳"},
		{"脸红", "😳"},
		{"尴尬", "😳"},
		{"求求", "🥺"},
		{"拜托", "🥺"},
		{"委屈", "🥺"},
		{"可怜", "🥺"},
		{"帅气", "😎"},
		{"好帅", "😎"},
		{"酷炫", "😎"},
		{"太酷了", "😎"},
		{"思考", "🤔"},
		{"想想", "🤔"},
		{"疑惑", "🤔"},
		{"琢磨", "🤔"},
		{"睡觉", "😴"},
		{"困了", "😴"},
		{"晚安", "😴"},
		{"好困", "😴"},
		{"恶心", "🤮"},
		{"吐了", "🤮"},
		{"呕吐", "🤮"},
		{"炸裂", "🤯"},
		{"震惊", "🤯"},
		{"头炸了", "🤯"},
		{"沉默", "😶"},
		{"无语", "😶"},
		{"无话可说", "😶"},
		{"小丑", "🤡"},
		{"丑角", "🤡"},
		{"小丑竟是我", "🤡"},
		{"演员", "🎭"},
		{"演戏", "🎭"},
		{"戏精", "🎭"},
		{"寄了", "💀"},
		{"完蛋了", "💀"},
		{"死了", "💀"},
		{"没了", "💀"},
		{"幽灵", "👻"},
		{"鬼魂", "👻"},
		{"小鬼", "👻"},
		{"问号", "❓"},
		{"疑问", "❓"},
		{"什么情况", "❓"},
		{"警告", "❗"},
		{"感叹号", "❗"},
		{"注意", "❗"},
		{"红温", "💢"},
		{"气炸了", "💢"},
		{"火大", "💢"},
		{"流汗", "💦"},
		{"流汗", "😅"},
		{"汗水", "💦"},
		{"水滴", "💦"},
		{"起飞", "🔥"},
		{"太燃了", "🔥"},
		{"着火了", "🔥"},
		{"火焰", "🔥"},
		{"粪图", "💩"},
		{"便便", "💩"},
		{"狗屎", "💩"},
		{"龟速", "🐢"},
		{"乌龟", "🐢"},
		{"小乌龟", "🐢"},
		{"猪头", "🐖"},
		{"小猪", "🐖"},
		{"猪猪", "🐖"},
		{"狗头", "🐶"},
		{"狗狗", "🐶"},
		{"小狗", "🐶"},
		{"猫猫", "🐱"},
		{"小猫", "🐱"},
		{"猫咪", "🐱"},
		{"脑子", "🧠"},
		{"大脑", "🧠"},
		{"动脑", "🧠"},
		{"围观", "👀"},
		{"看看", "👀"},
		{"偷看", "👀"},
		{"吃瓜", "👀"},
		{"快跑", "🏃"},
		{"跑了", "🏃"},
		{"溜了", "🏃"},
		{"炸了", "💣"},
		{"炸弹", "💣"},
		{"爆炸", "💣"},
		{"厉害", "👍"},
		{"真棒", "👍"},
		{"点赞", "👍"},
		{"牛逼", "👍"},
		{"太强了", "👍"},
		{"赞了", "👍"},
		{"差评", "👎"},
		{"不行", "👎"},
		{"不太行", "👎"},
		{"鼓掌", "👏"},
		{"拍手", "👏"},
		{"厉害", "👏"},
		{"真棒", "👏"},
		{"谢谢", "🙏"},
		{"多谢", "🙏"},
		{"感谢", "🙏"},
		{"拜托", "🙏"},
		{"求求", "🙏"},
		{"握手", "🤝"},
		{"合作", "🤝"},
		{"合作愉快", "🤝"},
		{"没问题", "👌"},
		{"当然可以", "👌"},
		{"好的", "👌"},
		{"收到", "👌"},
		{"再见", "👋"},
		{"拜拜", "👋"},
		{"回见", "👋"},
		{"溜了", "👋"},
		{"爱心", "❤️"},
		{"喜欢", "❤️"},
		{"爱你", "❤️"},
		{"比心", "❤️"},
		{"心碎", "💔"},
		{"伤心", "💔"},
		{"破防了", "💔"},
		{"破纪录", "🎉"},
		{"恭喜", "🎉"},
		{"庆祝", "🎉"},
		{"通关了", "🎉"},
		{"纪录", "🏆"},
		{"冠军", "🏆"},
		{"奖杯", "🏆"},
		{"创纪录", "🏆"},
		{"吃饭", "🍚"},
		{"干饭", "🍚"},
		{"米饭", "🍚"},
		{"开饭", "🍚"},
		{"喝茶", "☕"},
		{"咖啡", "☕"},
		{"喝咖啡", "☕"},
		{"下午茶", "☕"},
	};
	static_assert(std::size(ms_aEntries) <= CQmChatUsage::CAPACITY);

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
		const auto Token = Prefix.substr(Prefix.rfind(' ') + 1);
		if(Token.starts_with('/') || Before.ends_with(':') || Before.ends_with("：") || Before.ends_with("﹕"))
			return nullptr;
		return pBest;
	}

private:
	struct SChoice
	{
		const SEntry *m_pEntry;
		SQmChatCommandUsage m_Usage;
	};

	static constexpr const char *USAGE_FILE = "qmclient/state/chat_inline_emoji_usage.txt";
	CQmChatUsage m_Usage;
	bool m_Dirty = false;
	std::vector<SChoice> m_vChoices;
	std::string m_Draft;
	size_t m_Cursor = std::string::npos;
	std::string m_Player;
	bool m_PlayerSelected = false;
	size_t m_Selected = 0;
	float m_Alpha = 0.0f;

	static std::string UsageKey(const SEntry &Entry)
	{
		// 只保存词表中的词和表情，调整词表顺序不影响原有偏好。
		return std::string(Entry.m_Word) + "=" + Entry.m_pEmoji;
	}

	void SelectWord(std::string_view Word)
	{
		m_vChoices.clear();
		for(const auto &Entry : ms_aEntries)
			if(Entry.m_Word == Word)
				m_vChoices.push_back({&Entry, m_Usage.Lookup(UsageKey(Entry))});
		std::sort(m_vChoices.begin(), m_vChoices.end(), [](const SChoice &A, const SChoice &B) {
			const auto Left = std::tie(A.m_Usage.m_UsageCount, A.m_Usage.m_LastUsedSeq);
			const auto Right = std::tie(B.m_Usage.m_UsageCount, B.m_Usage.m_LastUsedSeq);
			return Left != Right ? Left > Right : A.m_pEntry < B.m_pEntry;
		});
	}

	bool MatchesDraft(const CLineInput &Line) const
	{
		return m_Cursor == Line.GetCursorOffset() && m_Draft == std::string_view(Line.GetString(), Line.GetLength());
	}

public:
	void LoadUsage(IStorage &Storage)
	{
		Hide();
		m_Usage.Load(Storage, USAGE_FILE);
	}

	bool SaveUsage(IStorage &Storage)
	{
		if(m_Dirty && !m_Usage.Save(Storage, USAGE_FILE))
			return false;
		m_Dirty = false;
		return true;
	}

	void Hide()
	{
		m_Cursor = std::string::npos;
		m_Draft.clear();
		m_vChoices.clear();
		m_Player.clear();
		m_PlayerSelected = false;
		m_Selected = 0;
	}

	void SetPlayer(std::string_view Name)
	{
		if(m_Player == Name)
			return;
		// 已经用 Shift+Tab 选定表情后，玩家离开或改名不能改变即将替换的内容。
		const bool KeepEmoji = !m_PlayerSelected && (!m_Player.empty() || m_Selected != 0);
		m_Player = Name;
		m_PlayerSelected = !KeepEmoji && !Name.empty();
	}

	const SEntry *Shown() const { return m_vChoices.empty() ? nullptr : m_vChoices[m_Selected].m_pEntry; }
	size_t ChoiceCount() const { return m_vChoices.size(); }
	size_t SelectedIndex() const { return m_Selected; }
	float Alpha() const { return m_Alpha; }
	std::string_view Player() const { return m_Player; }
	bool PlayerSelected() const { return m_PlayerSelected; }

	bool NextIsPlayer() const { return !m_PlayerSelected && !m_Player.empty() && m_Selected + 1 == ChoiceCount(); }
	const SEntry *NextEmoji() const
	{
		if(!Shown() || NextIsPlayer() || (!m_PlayerSelected && ChoiceCount() < 2))
			return nullptr;
		return m_vChoices[m_PlayerSelected ? 0 : (m_Selected + 1) % ChoiceCount()].m_pEntry;
	}

	void Update(const CLineInput &Line, const IInput &Input, bool Available, CUiV2AnimationRuntime &Anim)
	{
		if(!Available || Line.HasSelection() || Input.HasComposition() || Line.IsEmpty() || Line.GetString()[0] == '/')
		{
			Hide();
			return;
		}
		bool RestartFade = false;
		if(!MatchesDraft(Line))
		{
			m_Draft.assign(Line.GetString(), Line.GetLength());
			m_Cursor = Line.GetCursorOffset();
			const SEntry *pNext = Match(m_Draft, m_Cursor);
			m_Selected = 0;
			m_Player.clear();
			m_PlayerSelected = false;
			if(!pNext)
				m_vChoices.clear();
			else if(!Shown() || Shown()->m_Word != pNext->m_Word)
			{
				SelectWord(pNext->m_Word);
				RestartFade = true;
			}
		}
		if(!Shown())
			return;
		const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("chat_inline_emoji"), reinterpret_cast<uintptr_t>(this));
		if(RestartFade)
			Anim.SetValue(Node, EUiAnimProperty::ALPHA, ui_token::chat::inline_emoji::INITIAL_ALPHA);
		m_Alpha = Anim.ResolveTargetValue(Node, EUiAnimProperty::ALPHA, 1.0f, ui_token::motion::LIST_ENTRY_FADE);
	}

	bool TryAccept(const IInput::CEvent &Event, CLineInput &Line, const IInput &Input, bool Available)
	{
		return Event.m_Key == KEY_TAB && (Event.m_Flags & IInput::FLAG_PRESS) && TryTab(Line, Input, Available);
	}

	bool TryTab(CLineInput &Line, const IInput &Input, bool Available)
	{
		const SEntry *pEntry = Shown();
		if(!pEntry || Input.ModifierIsPressed() || Input.AltIsPressed())
			return false;

		if(!Available || Line.HasSelection() || Input.HasComposition() || !MatchesDraft(Line))
		{
			Hide();
			return false;
		}
		if(Input.ShiftIsPressed())
		{
			const bool ToPlayer = NextIsPlayer();
			if(!ToPlayer && !NextEmoji())
				return false;
			m_Selected = m_PlayerSelected || ToPlayer ? 0 : (m_Selected + 1) % ChoiceCount();
			m_PlayerSelected = ToPlayer;
			return true;
		}
		if(m_PlayerSelected)
			return false;

		const size_t Cursor = Line.GetCursorOffset();
		Line.RecordUndoSnapshot();
		Line.SetRange(pEntry->m_pEmoji, Cursor - pEntry->m_Word.size(), Cursor);
		if(m_Usage.RecordKey(UsageKey(*pEntry)))
			m_Dirty = true;
		Hide();
		return true;
	}
};

// 玩家名按空格分词，行内表情只替换光标前的关键词。切换预览时不能共用替换范围。
class CQmChatTabCompletion
{
	struct SPlayer
	{
		std::string m_Name;
		std::string m_Replacement;
		int m_Score;
	};

	std::vector<SPlayer> m_vPlayers;
	std::string m_Draft;
	std::string m_Query;
	size_t m_Cursor = std::string::npos;
	size_t m_Begin = 0;
	size_t m_End = 0;
	uint64_t m_Revision = 0;
	int m_Chosen = -1;

	bool MatchesDraft(const CLineInput &Line) const
	{
		return m_Cursor == Line.GetCursorOffset() && m_Draft == std::string_view(Line.GetString(), Line.GetLength());
	}

	void Remember(const CLineInput &Line)
	{
		m_Draft.assign(Line.GetString(), Line.GetLength());
		m_Cursor = Line.GetCursorOffset();
	}

	std::string Replacement(const char *pName) const
	{
		std::string Result = m_Draft.starts_with('/') ? QmChatCommandContext::FormatArgumentToken(pName) : std::string(pName);
		if(m_Begin == 0)
			Result += ':';
		if(m_End == m_Draft.size())
			Result += ' ';
		return Result;
	}

	template<typename TPlayers>
	void Prepare(const CLineInput &Line, uint64_t Revision, TPlayers VisitPlayers)
	{
		if(!MatchesDraft(Line))
		{
			Remember(Line);
			m_Chosen = -1;
			std::tie(m_Begin, m_End) = WordAtCursor(Line);
			m_Query = m_Draft.substr(m_Begin, m_End - m_Begin);
		}
		else if(m_Revision == Revision)
			return;

		// 名单变化时仍按最初的查询词排列，不能拿刚写入的名字（含空格或冒号）重新搜索。
		const std::string Previous = Cycling() ? m_vPlayers[m_Chosen].m_Name : "";
		m_Revision = Revision;
		m_vPlayers.clear();
		size_t RemovedBytes, RemovedChars;
		str_utf8_stats(m_Draft.c_str() + m_Begin, m_End - m_Begin + 1, Line.GetMaxChars(), &RemovedBytes, &RemovedChars);
		const size_t AvailableBytes = Line.GetMaxSize() - Line.GetLength() + RemovedBytes;
		const size_t AvailableChars = Line.GetMaxChars() - Line.GetNumChars() + RemovedChars;
		VisitPlayers([&](const char *pName) {
			if(!pName || !*pName)
				return;
			const char *pFound = str_utf8_find_nocase(pName, m_Query.c_str());
			if(!pFound)
				return;
			std::string Text = Replacement(pName);
			size_t Bytes, Chars;
			str_utf8_stats(Text.c_str(), AvailableBytes, AvailableChars, &Bytes, &Chars);
			if(Bytes == Text.size())
				m_vPlayers.push_back({pName, std::move(Text), static_cast<int>(pFound - pName)});
		});
		std::stable_sort(m_vPlayers.begin(), m_vPlayers.end(), [](const SPlayer &A, const SPlayer &B) {
			return A.m_Score < B.m_Score;
		});
		if(Cycling())
		{
			const auto It = std::find_if(m_vPlayers.begin(), m_vPlayers.end(), [&](const SPlayer &Player) {
				return Player.m_Name == Previous;
			});
			m_Chosen = It == m_vPlayers.end() ? -1 : static_cast<int>(It - m_vPlayers.begin());
		}
	}

	std::string_view FirstPlayer() const
	{
		return m_vPlayers.empty() ? std::string_view{} : std::string_view(m_vPlayers.front().m_Name);
	}

public:
	CQmChatInlineEmoji m_Emoji;

	static std::pair<size_t, size_t> WordAtCursor(const CLineInput &Line)
	{
		const std::string_view Draft(Line.GetString(), Line.GetLength());
		size_t Begin = Line.GetCursorOffset();
		while(Begin > 0 && Draft[Begin - 1] != ' ')
			--Begin;
		const size_t End = Draft.find(' ', Line.GetCursorOffset());
		return {Begin, End == std::string_view::npos ? Draft.size() : End};
	}

	void Reset()
	{
		m_Emoji.Hide();
		m_Cursor = std::string::npos;
		m_Chosen = -1;
		m_Draft.clear();
		m_Query.clear();
	}

	bool Cycling() const { return m_Chosen >= 0; }

	void CheckCursor(const CLineInput &Line)
	{
		if(Cycling() && (!MatchesDraft(Line) || Line.HasSelection()))
			Reset();
	}

	template<typename TPlayers>
	void Update(const CLineInput &Line, const IInput &Input, bool Available, CUiV2AnimationRuntime &Anim, uint64_t Revision, TPlayers VisitPlayers)
	{
		CheckCursor(Line);
		m_Emoji.Update(Line, Input, Available && !Cycling(), Anim);
		if(m_Emoji.Shown())
		{
			Prepare(Line, Revision, VisitPlayers);
			m_Emoji.SetPlayer(FirstPlayer());
		}
	}

	static bool CanComplete(const CLineInput &Line, const IInput &Input)
	{
		return !Line.HasSelection() && !Input.HasComposition() && !Input.ModifierIsPressed() && !Input.AltIsPressed();
	}

	template<typename TPlayers>
	bool Complete(CLineInput &Line, const IInput &Input, bool Available, uint64_t Revision, TPlayers VisitPlayers)
	{
		if(!CanComplete(Line, Input))
			return false;
		Prepare(Line, Revision, VisitPlayers);
		if(m_Emoji.Shown())
		{
			// 上一帧显示的是名字，离服后不能把这次 Tab 静默改为表情替换。
			if(m_Emoji.PlayerSelected() && m_vPlayers.empty())
			{
				m_Emoji.Hide();
				return false;
			}
			m_Emoji.SetPlayer(FirstPlayer());
			if(m_Emoji.TryTab(Line, Input, Available))
				return true;
		}
		if(m_vPlayers.empty())
			return false;

		const int Count = static_cast<int>(m_vPlayers.size());
		if(!Cycling())
		{
			Line.RecordUndoSnapshot();
			m_Chosen = Input.ShiftIsPressed() ? Count - 1 : 0;
		}
		else
			m_Chosen = (m_Chosen + (Input.ShiftIsPressed() ? Count - 1 : 1)) % Count;

		Line.SetRange(m_vPlayers[m_Chosen].m_Replacement.c_str(), m_Begin, m_End);
		Remember(Line);
		m_End = m_Cursor;
		m_Emoji.Hide();
		return true;
	}
};

#endif
