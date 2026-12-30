// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "QmWikiMarkdownRender.h"

#include "QmWikiMarkdown.h"
#include "QmWikiMedia.h"
#include "UiContext.h"
#include "UiTokens.h"

#include <base/system.h>

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
	constexpr float LINE_SPACING = 1.45f;

	float StyleSize(unsigned Style, float Size)
	{
		return (Style & WIKI_INLINE_CODE) != 0 ? Size * 0.94f : Size;
	}

	// 宽字符（CJK 与全角标点）逐字断行，其余按词断行。
	bool IsWideCodepoint(int Codepoint)
	{
		return (Codepoint >= 0x1100 && Codepoint <= 0x115F) ||
		       (Codepoint >= 0x2E80 && Codepoint <= 0x303E) ||
		       (Codepoint >= 0x3041 && Codepoint <= 0x33FF) ||
		       (Codepoint >= 0x3400 && Codepoint <= 0x4DBF) ||
		       (Codepoint >= 0x4E00 && Codepoint <= 0x9FFF) ||
		       (Codepoint >= 0xA000 && Codepoint <= 0xA4CF) ||
		       (Codepoint >= 0xAC00 && Codepoint <= 0xD7A3) ||
		       (Codepoint >= 0xF900 && Codepoint <= 0xFAFF) ||
		       (Codepoint >= 0xFE30 && Codepoint <= 0xFE4F) ||
		       (Codepoint >= 0xFF00 && Codepoint <= 0xFF60) ||
		       (Codepoint >= 0xFFE0 && Codepoint <= 0xFFE6);
	}

	std::string MathSlug(const std::string &Source);
	const SWikiMedia *FindMathMedia(const std::string &Source, std::string *pOutPath);

	struct SToken
	{
		std::string m_Text;
		unsigned m_Style = 0;
		float m_Width = 0.0f;
		// 链接目标一路带到绘制阶段，点击时才知道跳到哪里。
		std::string m_Target;
		// 行内公式预渲染成图片后，这里存图集路径；为空表示按文字绘制。
		std::string m_MediaPath;
	};

	struct STextPiece
	{
		std::string m_Text;
		unsigned m_Style = 0;
		float m_X = 0.0f;
		float m_Width = 0.0f;
		std::string m_Target;
		std::string m_MediaPath;
	};

	struct SLine
	{
		std::vector<STextPiece> m_Pieces;
		float m_Width = 0.0f;
	};

	struct SBlockLayout
	{
		float m_Height = 0.0f;
		float m_FontSize = 14.0f;
		float m_LineHeight = 0.0f;
		float m_Indent = 0.0f;
		std::vector<SLine> m_Lines;
		// 表格
		bool m_Table = false;
		float m_CellPad = 0.0f;
		std::vector<float> m_vColWidths;
		std::vector<float> m_vRowEnds;
		std::vector<std::vector<SLine>> m_vCells;
		// 图片
		bool m_HasMedia = false;
		// 图片还没解码：布局先占位，可见绘制时再按每帧额度解码。
		bool m_MediaPending = false;
		float m_MediaHeight = 0.0f;
		float m_MediaWidth = 0.0f;
		std::string m_MediaPath;
	};

	void TokenizeSpans(const std::vector<SWikiSpan> &vSpans, float Size, ITextRender *pTextRender, std::vector<SToken> *pTokens)
	{
		for(const SWikiSpan &Span : vSpans)
		{
			const bool PreserveSpaces = (Span.m_Style & WIKI_INLINE_CODE) != 0;
			// 行内公式若已有预渲染图，按行高缩放成行内图片，保证和文字基线一致。
			if((Span.m_Style & WIKI_INLINE_MATH) != 0)
			{
				std::string Path;
				const SWikiMedia *pMedia = FindMathMedia(Span.m_Target.empty() ? Span.m_Text : Span.m_Target, &Path);
				if(pMedia != nullptr)
				{
					SToken Token;
					Token.m_Style = Span.m_Style;
					Token.m_MediaPath = Path;
					Token.m_Width = Size * 1.25f * qm_wiki_media::Aspect(*pMedia);
					pTokens->push_back(std::move(Token));
					continue;
				}
			}
			std::string Word;
			const auto FlushWord = [&]() {
				if(!Word.empty())
				{
					SToken Token;
					Token.m_Text = Word;
					Token.m_Style = Span.m_Style;
					Token.m_Target = Span.m_Target;
					Token.m_Width = pTextRender->TextWidth(StyleSize(Span.m_Style, Size), Word.c_str());
					pTokens->push_back(std::move(Token));
					Word.clear();
				}
			};
			const char *pCursor = Span.m_Text.c_str();
			while(*pCursor != '\0')
			{
				const char *pStart = pCursor;
				const int Codepoint = str_utf8_decode(&pCursor);
				const size_t Bytes = static_cast<size_t>(pCursor - pStart);
				if(Codepoint == ' ')
				{
					if(!Word.empty() || PreserveSpaces)
					{
						Word += ' ';
						if(!PreserveSpaces || *pCursor != ' ')
							FlushWord();
					}
					continue;
				}
				if(IsWideCodepoint(Codepoint))
				{
					FlushWord();
					SToken Token;
					Token.m_Text.assign(pStart, Bytes);
					Token.m_Style = Span.m_Style;
					Token.m_Target = Span.m_Target;
					Token.m_Width = pTextRender->TextWidth(StyleSize(Span.m_Style, Size), Token.m_Text.c_str());
					pTokens->push_back(std::move(Token));
					continue;
				}
				Word.append(pStart, Bytes);
			}
			FlushWord();
		}
	}

	void BuildLines(const std::vector<SWikiSpan> &vSpans, float MaxWidth, float Size, ITextRender *pTextRender, std::vector<SLine> *pLines)
	{
		pLines->clear();
		if(vSpans.empty())
		{
			pLines->emplace_back();
			return;
		}
		std::vector<SToken> vTokens;
		TokenizeSpans(vSpans, Size, pTextRender, &vTokens);

		SLine Line;
		float X = 0.0f;
		const float Width = std::max(1.0f, MaxWidth);
		for(const SToken &Token : vTokens)
		{
			const bool TooWide = Token.m_Width > Width;
			if(TooWide)
			{
				// 超长词逐字符拆行，避免整块溢出右边界。
				const char *pCursor = Token.m_Text.c_str();
				while(*pCursor != '\0')
				{
					const char *pStart = pCursor;
					str_utf8_decode(&pCursor);
					const std::string Unit(pStart, static_cast<size_t>(pCursor - pStart));
					const float UnitWidth = pTextRender->TextWidth(StyleSize(Token.m_Style, Size), Unit.c_str());
					if(X > 0.0f && X + UnitWidth > Width)
					{
						pLines->push_back(std::move(Line));
						Line = SLine();
						X = 0.0f;
					}
					Line.m_Pieces.push_back({Unit, Token.m_Style, X, UnitWidth, Token.m_Target, Token.m_MediaPath});
					X += UnitWidth;
					Line.m_Width = X;
				}
				continue;
			}
			if(X > 0.0f && X + Token.m_Width > Width)
			{
				pLines->push_back(std::move(Line));
				Line = SLine();
				X = 0.0f;
			}
			Line.m_Pieces.push_back({Token.m_Text, Token.m_Style, X, Token.m_Width, Token.m_Target, Token.m_MediaPath});
			X += Token.m_Width;
			Line.m_Width = X;
		}
		if(!Line.m_Pieces.empty() || pLines->empty())
			pLines->push_back(std::move(Line));
	}

	// 代码块与未预渲染的公式按物理行排版：换行必须自己切，整段交给文本渲染器会按它自己的
	// 行距画在片段起点、并与相邻块混排（块高只按行数算，第二行就压到下一个块上）。
	void BuildCodeLines(const std::string &Text, float MaxWidth, float FontSize, ITextRender *pTextRender, std::vector<SLine> *pLines)
	{
		pLines->clear();
		size_t Begin = 0;
		while(true)
		{
			const size_t End = Text.find('\n', Begin);
			std::string Line = End == std::string::npos ? Text.substr(Begin) : Text.substr(Begin, End - Begin);
			// CRLF 文件里带进来的 \r 会让宽度算错，这里去掉。
			if(!Line.empty() && Line.back() == '\r')
				Line.pop_back();
			std::vector<SWikiSpan> vSpans;
			SWikiSpan Span;
			Span.m_Text = Line;
			Span.m_Style = WIKI_INLINE_CODE;
			vSpans.push_back(std::move(Span));
			std::vector<SLine> vWrapped;
			BuildLines(vSpans, MaxWidth, FontSize, pTextRender, &vWrapped);
			for(SLine &WrappedLine : vWrapped)
				pLines->push_back(std::move(WrappedLine));
			if(End == std::string::npos)
				break;
			Begin = End + 1;
		}
		if(pLines->empty())
			pLines->emplace_back();
	}

	float SingleLineWidth(const std::vector<SWikiSpan> &vSpans, float Size, ITextRender *pTextRender)
	{
		float Width = 0.0f;
		for(const SWikiSpan &Span : vSpans)
			Width += pTextRender->TextWidth(StyleSize(Span.m_Style, Size), Span.m_Text.c_str());
		return Width;
	}

	ColorRGBA PieceColor(const SWikiRenderStyle &Style, const ColorRGBA &Base, unsigned Flags)
	{
		if((Flags & (WIKI_INLINE_CODE | WIKI_INLINE_MATH | WIKI_INLINE_LINK)) != 0)
			return Style.m_Accent;
		return Base;
	}

	void DrawLines(const IUiContext &Ctx, const std::vector<SLine> &vLines, float Left, float Top, float LineHeight, float FontSize, const SWikiRenderStyle &Style, ColorRGBA BaseColor, SWikiLinkContext *pLinks, int Align = -1, float AlignWidth = 0.0f)
	{
		ITextRender *pTextRender = Ctx.m_pTextRender;
		if(pTextRender == nullptr)
			return;
		float Y = Top;
		for(const SLine &Line : vLines)
		{
			float Offset = 0.0f;
			if(Align == 1)
				Offset = (AlignWidth - Line.m_Width) * 0.5f;
			else if(Align == 2)
				Offset = AlignWidth - Line.m_Width;
			for(const STextPiece &Piece : Line.m_Pieces)
			{
				if(!Piece.m_MediaPath.empty())
				{
					const SWikiMedia *pMedia = qm_wiki_media::Get(Piece.m_MediaPath.c_str());
					if(pMedia != nullptr)
					{
						const float MediaHeight = StyleSize(Piece.m_Style, FontSize) * 1.25f;
						CUIRect MediaRect;
						MediaRect.x = Left + Offset + Piece.m_X;
						MediaRect.y = Y + (LineHeight - MediaHeight) * 0.5f;
						MediaRect.w = std::max(1.0f, MediaHeight * qm_wiki_media::Aspect(*pMedia));
						MediaRect.h = MediaHeight;
						qm_wiki_media::Draw(*pMedia, MediaRect, Style.m_Text, nullptr, Ctx.m_pUi != nullptr && Ctx.m_pUi->MeasurementOnly());
					}
					continue;
				}
				if(Piece.m_Text.empty())
					continue;
				const float PieceSize = StyleSize(Piece.m_Style, FontSize);
				ColorRGBA Color = PieceColor(Style, BaseColor, Piece.m_Style);
				const float X = Left + Offset + Piece.m_X;
				const bool IsLink = (Piece.m_Style & WIKI_INLINE_LINK) != 0 && !Piece.m_Target.empty();
				CUIRect HitRect{X, Y, std::max(2.0f, Piece.m_Width), LineHeight};
				const bool Hovered = IsLink && Ctx.m_pUi != nullptr && Ctx.m_pUi->MouseHovered(&HitRect);
				if(Hovered)
					Color = Style.m_Text;
				pTextRender->TextColor(Color);
				pTextRender->Text(X, Y, PieceSize, Piece.m_Text.c_str());
				if((Piece.m_Style & WIKI_INLINE_BOLD) != 0)
					pTextRender->Text(X + 0.4f * Style.m_UiScale, Y, PieceSize, Piece.m_Text.c_str());
				if(IsLink && pLinks != nullptr)
				{
					// 悬停时画下划线，明确这是可以点的。
					if(Hovered)
					{
						CUIRect Underline;
						Underline.x = X;
						Underline.y = Y + PieceSize * 1.02f;
						Underline.w = Piece.m_Width;
						Underline.h = std::max(1.0f, Style.m_UiScale);
						Underline.Draw(Color, IGraphics::CORNER_ALL, 0.0f);
					}
					if(pLinks->m_pOnClick != nullptr && Ctx.m_pUi != nullptr && !Ctx.m_pUi->RenderOnly())
					{
						// 按钮 ID 不能按「本帧第几个可见链接」分配：按住时滚动会把同一个槽位换成别的
						// 链接，松手就跳到错误位置。改成按目标与文字的稳定哈希取槽。
						const int Slot = static_cast<int>(str_quickhash(Piece.m_Target.c_str()) ^ str_quickhash(Piece.m_Text.c_str())) & 511;
						int *pId = &pLinks->m_aIds[Slot];
						if(Ctx.m_pUi->DoButtonLogic(pId, 0, &HitRect, BUTTONFLAG_LEFT))
							(*pLinks->m_pOnClick)(Piece.m_Target.c_str());
					}
				}
			}
			Y += LineHeight;
		}
		pTextRender->TextColor(Style.m_Text);
	}

	// 标题、列表项需要整段加粗：复制一份 spans 并补上样式位。
	std::vector<SWikiSpan> WithBold(const std::vector<SWikiSpan> &vSpans)
	{
		std::vector<SWikiSpan> vResult = vSpans;
		for(SWikiSpan &Span : vResult)
			Span.m_Style |= WIKI_INLINE_BOLD;
		return vResult;
	}

	float HeadingFontSize(int Level, const SWikiRenderStyle &Style)
	{
		switch(Level)
		{
		case 1: return Style.m_BodySize * 1.55f;
		case 2: return Style.m_BodySize * 1.28f;
		case 3: return Style.m_BodySize * 1.10f;
		default: return Style.m_BodySize;
		}
	}

	float TopMargin(const SWikiBlock &Block, const SWikiRenderStyle &Style, bool First, size_t Index, const std::vector<SWikiBlock> &vBlocks)
	{
		if(First)
			return 0.0f;
		if(Block.m_Type == EWikiBlockType::HEADING)
			return Block.m_Level <= 2 ? Style.m_BodySize * 1.6f : Style.m_BodySize * 1.1f;
		if(Block.m_Type == EWikiBlockType::DIVIDER)
			return Style.m_BodySize * 0.55f;
		// 同一列表里的相邻项不额外加空行。
		if((Block.m_Type == EWikiBlockType::BULLET || Block.m_Type == EWikiBlockType::ORDERED) && Index > 0)
		{
			const EWikiBlockType Previous = vBlocks[Index - 1].m_Type;
			if(Previous == Block.m_Type)
				return 0.0f;
		}
		return Style.m_BodySize * 0.55f;
	}

	float BottomMargin(const SWikiBlock &Block, const SWikiRenderStyle &Style)
	{
		switch(Block.m_Type)
		{
		case EWikiBlockType::HEADING: return Style.m_BodySize * 0.45f;
		case EWikiBlockType::CODE:
		case EWikiBlockType::MATH: return Style.m_BodySize * 0.15f;
		case EWikiBlockType::TABLE: return Style.m_BodySize * 0.15f;
		default: return 0.0f;
		}
	}

	std::string MathSlug(const std::string &Source)
	{
		std::string Slug;
		for(const char Ch : Source)
		{
			const unsigned char Byte = static_cast<unsigned char>(Ch);
			if(std::isalnum(Byte) != 0 || Ch == '-' || Ch == '_')
				Slug += Ch;
			else if(!Slug.empty() && Slug.back() != '_')
				Slug += '_';
			if(Slug.size() >= 72)
				break;
		}
		while(!Slug.empty() && Slug.back() == '_')
			Slug.pop_back();
		if(Slug.empty())
			Slug = "formula";
		return std::string("math/") + Slug + ".webp";
	}

	// 公式优先找预渲染的 webp，其次兼容旧的 png；都缺就退回文字。
	const SWikiMedia *FindMathMedia(const std::string &Source, std::string *pOutPath)
	{
		std::string Path = MathSlug(Source);
		const SWikiMedia *pMedia = qm_wiki_media::Get(Path.c_str());
		if(pMedia != nullptr)
		{
			*pOutPath = Path;
			return pMedia;
		}
		Path.resize(Path.size() - 5);
		Path += ".png";
		pMedia = qm_wiki_media::Get(Path.c_str());
		if(pMedia != nullptr)
			*pOutPath = Path;
		return pMedia;
	}

	void LayoutLines(const std::vector<SWikiSpan> &vSpans, float Width, float FontSize, ITextRender *pTextRender, SBlockLayout *pLayout)
	{
		pLayout->m_FontSize = FontSize;
		pLayout->m_LineHeight = FontSize * LINE_SPACING;
		BuildLines(vSpans, Width, FontSize, pTextRender, &pLayout->m_Lines);
		pLayout->m_Height = pLayout->m_Lines.size() * pLayout->m_LineHeight;
	}

	void LayoutTable(const SWikiBlock &Block, float Width, const SWikiRenderStyle &Style, ITextRender *pTextRender, SBlockLayout *pLayout)
	{
		const size_t Columns = Block.m_vAligns.size();
		if(Columns == 0 || Block.m_Rows.empty())
			return;
		const float Available = std::max(1.0f, Width);
		const float EqualWidth = Available / Columns;
		const float Pad = std::min(7.0f * Style.m_UiScale, EqualWidth * 0.25f);
		const float MinContentWidth = std::min(Style.m_BodySize * 3.0f, EqualWidth - Pad * 2.0f);
		const float MinColumnWidth = MinContentWidth + Pad * 2.0f;
		pLayout->m_Table = true;
		pLayout->m_CellPad = Pad;
		pLayout->m_FontSize = Style.m_BodySize;
		pLayout->m_LineHeight = Style.m_BodySize * LINE_SPACING;

		std::vector<float> vDesired(Columns, 0.0f);
		for(const SWikiTableRow &Row : Block.m_Rows)
		{
			for(size_t Col = 0; Col < Columns; ++Col)
			{
				const float CellWidth = SingleLineWidth(Row.m_Cells[Col], Style.m_BodySize, pTextRender);
				vDesired[Col] = std::max(vDesired[Col], CellWidth);
			}
		}
		// 先留出每列的内边距和可读宽度，剩余空间按实际内容分配。
		float TotalWeight = 0.0f;
		for(float &Desired : vDesired)
		{
			Desired = std::max(0.0f, Desired - MinContentWidth);
			TotalWeight += Desired;
		}
		std::vector<float> &vWidths = pLayout->m_vColWidths;
		vWidths.resize(Columns, EqualWidth);
		if(TotalWeight > 0.0f)
		{
			const float Remaining = std::max(0.0f, Available - MinColumnWidth * Columns);
			for(size_t Col = 0; Col < Columns; ++Col)
				vWidths[Col] = MinColumnWidth + Remaining * (vDesired[Col] / TotalWeight);
		}

		pLayout->m_vCells.resize(Block.m_Rows.size() * Columns);
		pLayout->m_vRowEnds.reserve(Block.m_Rows.size());
		for(size_t Row = 0; Row < Block.m_Rows.size(); ++Row)
		{
			float RowHeight = 0.0f;
			for(size_t Col = 0; Col < Columns; ++Col)
			{
				std::vector<SWikiSpan> vSpans = Block.m_Rows[Row].m_Cells[Col];
				if(Row == 0)
					vSpans = WithBold(vSpans);
				SBlockLayout CellLayout;
				// 列被压得很窄时至少按一个字宽排版，避免 1px 逐字换行压到相邻列上。
				LayoutLines(vSpans, std::max(Style.m_BodySize, vWidths[Col] - Pad * 2.0f), Style.m_BodySize, pTextRender, &CellLayout);
				RowHeight = std::max(RowHeight, CellLayout.m_Height);
				pLayout->m_vCells[Row * Columns + Col] = std::move(CellLayout.m_Lines);
			}
			pLayout->m_Height += RowHeight + Pad * 2.0f;
			pLayout->m_vRowEnds.push_back(pLayout->m_Height);
		}
	}

	SBlockLayout LayoutBlock(const IUiContext &Ctx, const SWikiBlock &Block, float Width, const SWikiRenderStyle &Style)
	{
		ITextRender *pTextRender = Ctx.m_pTextRender;
		SBlockLayout Layout;
		const float BodySize = Style.m_BodySize;
		switch(Block.m_Type)
		{
		case EWikiBlockType::HEADING:
		{
			const float Size = HeadingFontSize(Block.m_Level, Style);
			LayoutLines(WithBold(Block.m_Spans), Width, Size, pTextRender, &Layout);
			break;
		}
		case EWikiBlockType::BULLET:
		case EWikiBlockType::ORDERED:
		{
			const float Indent = BodySize * 1.5f + Block.m_Level * BodySize * 1.4f;
			Layout.m_Indent = Indent;
			LayoutLines(Block.m_Spans, std::max(1.0f, Width - Indent), BodySize, pTextRender, &Layout);
			break;
		}
		case EWikiBlockType::QUOTE:
		{
			const float Indent = BodySize * 1.1f;
			Layout.m_Indent = Indent;
			LayoutLines(Block.m_Spans, std::max(1.0f, Width - Indent), BodySize, pTextRender, &Layout);
			break;
		}
		case EWikiBlockType::CODE:
		case EWikiBlockType::MATH:
		{
			const float Pad = 8.0f * Style.m_UiScale;
			const float FontSize = BodySize * 0.95f;
			Layout.m_FontSize = FontSize;
			Layout.m_LineHeight = FontSize * LINE_SPACING;
			Layout.m_CellPad = Pad;
			if(Block.m_Type == EWikiBlockType::MATH)
			{
				std::string Path;
				const SWikiMedia *pMedia = FindMathMedia(Block.m_Text, &Path);
				if(pMedia != nullptr)
				{
					const float Aspect = qm_wiki_media::Aspect(*pMedia);
					Layout.m_HasMedia = true;
					Layout.m_MediaWidth = std::max(1.0f, Width - Pad * 2.0f);
					Layout.m_MediaHeight = std::min(Layout.m_MediaWidth / std::max(0.05f, Aspect), BodySize * 12.0f);
					Layout.m_MediaPath = Path;
					Layout.m_Height = Layout.m_MediaHeight + Pad * 2.0f;
					break;
				}
			}
			// 代码与未预渲染的公式都按等宽段落绘制，公式额外居中；多行内容按物理行拆开。
			BuildCodeLines(Block.m_Text, std::max(1.0f, Width - Pad * 2.0f), FontSize, pTextRender, &Layout.m_Lines);
			Layout.m_Height = Layout.m_Lines.size() * Layout.m_LineHeight + Pad * 2.0f;
			break;
		}
		case EWikiBlockType::DIVIDER:
		{
			Layout.m_Height = 1.0f;
			break;
		}
		case EWikiBlockType::IMAGE:
		{
			// 布局阶段只查缓存：真正解码留到这一块可见时的绘制阶段（每帧最多一张），
			// 否则打开带多张图的文档会在一帧里同步解好几张，直接卡一下。
			const SWikiMedia *pMedia = qm_wiki_media::Peek(Block.m_MediaPath.c_str());
			if(pMedia != nullptr)
			{
				const float Aspect = std::max(0.05f, qm_wiki_media::Aspect(*pMedia));
				Layout.m_HasMedia = true;
				Layout.m_MediaHeight = std::min(Width / Aspect, BodySize * 26.0f);
				Layout.m_MediaWidth = Layout.m_MediaHeight * Aspect;
				Layout.m_Height = Layout.m_MediaHeight + BodySize * 0.35f;
			}
			else if(!qm_wiki_media::IsKnownMissing(Block.m_MediaPath.c_str()))
			{
				// 还没轮到解码：按 16:9 占位，加载后下一帧按真实比例重排。
				Layout.m_HasMedia = false;
				Layout.m_MediaPending = true;
				const float Aspect = 16.0f / 9.0f;
				Layout.m_MediaHeight = std::min(Width / Aspect, BodySize * 26.0f);
				Layout.m_MediaWidth = Layout.m_MediaHeight * Aspect;
				Layout.m_Height = Layout.m_MediaHeight + BodySize * 0.35f;
			}
			else
			{
				// 缺图占位：提示文案在布局阶段排好并算进块高。原先先给 5.5 行、再被
				// LayoutLines 无条件改写成 1 行，提示会被画到框外并压住上一块。
				char aText[512];
				if(!Block.m_AltText.empty())
					str_format(aText, sizeof(aText), "%s: %s (%s)", Localize("Image not found"), Block.m_MediaPath.c_str(), Block.m_AltText.c_str());
				else
					str_format(aText, sizeof(aText), "%s: %s", Localize("Image not found"), Block.m_MediaPath.c_str());
				std::vector<SWikiSpan> vSpans;
				CWikiMarkdown::ParseInline(aText, &vSpans);
				const float Pad = BodySize * 0.6f;
				Layout.m_CellPad = Pad;
				LayoutLines(vSpans, std::max(BodySize, Width - BodySize * 2.0f), BodySize, pTextRender, &Layout);
				Layout.m_Height = std::max(BodySize * 5.5f, Layout.m_Lines.size() * Layout.m_LineHeight + Pad * 2.0f);
			}
			break;
		}
		case EWikiBlockType::TABLE:
		{
			LayoutTable(Block, Width, Style, pTextRender, &Layout);
			break;
		}
		case EWikiBlockType::PARAGRAPH:
		default:
		{
			LayoutLines(Block.m_Spans, Width, BodySize, pTextRender, &Layout);
			break;
		}
		}
		return Layout;
	}

	void PaintBlock(const IUiContext &Ctx, const SWikiBlock &Block, const SBlockLayout &Layout, const CUIRect &Area, const SWikiRenderStyle &Style, SWikiLinkContext *pLinks, const CUIRect *pClip, size_t *pDrawnTableRows = nullptr)
	{
		ITextRender *pTextRender = Ctx.m_pTextRender;
		if(pTextRender == nullptr)
			return;
		const float BodySize = Style.m_BodySize;
		switch(Block.m_Type)
		{
		case EWikiBlockType::HEADING:
		{
			const ColorRGBA Color = Block.m_Level <= 2 ? Style.m_Text : Style.m_Text.WithMultipliedAlpha(0.88f);
			DrawLines(Ctx, Layout.m_Lines, Area.x, Area.y, Layout.m_LineHeight, Layout.m_FontSize, Style, Color, pLinks);
			break;
		}
		case EWikiBlockType::BULLET:
		case EWikiBlockType::ORDERED:
		{
			const float Indent = Layout.m_Indent;
			const float MarkerWidth = BodySize * 1.3f;
			if(!Layout.m_Lines.empty())
			{
				pTextRender->TextColor(Style.m_Muted);
				if(Block.m_Type == EWikiBlockType::BULLET)
				{
					pTextRender->Text(Area.x + Block.m_Level * BodySize * 1.4f + BodySize * 0.15f, Area.y, BodySize, "\xe2\x80\xa2");
				}
				else
				{
					char aNumber[16];
					str_format(aNumber, sizeof(aNumber), "%d.", Block.m_Order);
					const float NumberWidth = pTextRender->TextWidth(BodySize, aNumber);
					pTextRender->Text(Area.x + Block.m_Level * BodySize * 1.4f + MarkerWidth - NumberWidth, Area.y, BodySize, aNumber);
				}
			}
			DrawLines(Ctx, Layout.m_Lines, Area.x + Indent, Area.y, Layout.m_LineHeight, Layout.m_FontSize, Style, Style.m_Text, pLinks);
			break;
		}
		case EWikiBlockType::QUOTE:
		{
			CUIRect Bar;
			Bar.x = Area.x + BodySize * 0.2f;
			Bar.y = Area.y;
			Bar.w = 2.0f * Style.m_UiScale;
			Bar.h = Layout.m_Height;
			Bar.Draw(Style.m_Accent.WithMultipliedAlpha(0.55f), IGraphics::CORNER_ALL, 1.0f);
			DrawLines(Ctx, Layout.m_Lines, Area.x + Layout.m_Indent, Area.y, Layout.m_LineHeight, Layout.m_FontSize, Style, Style.m_Muted, pLinks);
			break;
		}
		case EWikiBlockType::CODE:
		case EWikiBlockType::MATH:
		{
			const float Pad = Layout.m_CellPad > 0.0f ? Layout.m_CellPad : 8.0f * Style.m_UiScale;
			CUIRect Box = Area;
			Box.h = Layout.m_Height;
			Box.Draw(Style.m_CodeSurface, IGraphics::CORNER_ALL, ui_token::radius::TIGHT * Style.m_UiScale);
			if(Layout.m_HasMedia)
			{
				CUIRect Media;
				Media.x = Area.x + (Area.w - Layout.m_MediaWidth) * 0.5f;
				Media.y = Area.y + Pad;
				Media.w = Layout.m_MediaWidth;
				Media.h = Layout.m_MediaHeight;
				const SWikiMedia *pMedia = qm_wiki_media::Get(Layout.m_MediaPath.c_str());
				if(pMedia != nullptr)
					qm_wiki_media::Draw(*pMedia, Media, ui_token::color::NEUTRAL_WHITE, &Block.m_MediaAppearStart, Ctx.m_pUi != nullptr && Ctx.m_pUi->MeasurementOnly());
			}
			else
			{
				DrawLines(Ctx, Layout.m_Lines, Area.x + Pad, Area.y + Pad, Layout.m_LineHeight, Layout.m_FontSize, Style, Style.m_Text, pLinks);
			}
			break;
		}
		case EWikiBlockType::DIVIDER:
		{
			CUIRect Line;
			Line.x = Area.x;
			Line.y = Area.y;
			Line.w = Area.w;
			Line.h = std::max(1.0f, Style.m_UiScale);
			Line.Draw(Style.m_Line, IGraphics::CORNER_ALL, 0.0f);
			break;
		}
		case EWikiBlockType::IMAGE:
		{
			// 只有走到这里的块才可见，解码留在这里（每帧一张），布局阶段不会同步解码。
			const SWikiMedia *pMedia = qm_wiki_media::Peek(Block.m_MediaPath.c_str());
			if(pMedia == nullptr && Layout.m_MediaPending)
				pMedia = qm_wiki_media::TryLoad(Block.m_MediaPath.c_str());
			if(pMedia != nullptr)
			{
				CUIRect Media;
				const float Aspect = std::max(0.05f, qm_wiki_media::Aspect(*pMedia));
				// 刚解码到的图按真实比例画进占位框，下一帧布局会按真实比例修正高度。
				Media.h = Layout.m_MediaPending ? std::min(std::max(1.0f, Area.w) / Aspect, Style.m_BodySize * 26.0f) : Layout.m_MediaHeight;
				Media.w = Media.h * Aspect;
				Media.x = Area.x + (Area.w - Media.w) * 0.5f;
				Media.y = Area.y;
				qm_wiki_media::Draw(*pMedia, Media, ui_token::color::NEUTRAL_WHITE, &Block.m_MediaAppearStart, Ctx.m_pUi != nullptr && Ctx.m_pUi->MeasurementOnly());
			}
			else
			{
				CUIRect Box = Area;
				Box.h = Layout.m_Height;
				Box.Draw(Style.m_CodeSurface, IGraphics::CORNER_ALL, ui_token::radius::TIGHT * Style.m_UiScale);
				// 缺图时画提示行（布局阶段已排好并计入高度）；只是还没轮到解码时是空框。
				if(!Layout.m_Lines.empty())
				{
					const float Pad = Layout.m_CellPad > 0.0f ? Layout.m_CellPad : BodySize * 0.6f;
					const float TextHeight = Layout.m_Lines.size() * Layout.m_LineHeight;
					const float TextY = Area.y + std::max(Pad, (Layout.m_Height - TextHeight) * 0.5f);
					DrawLines(Ctx, Layout.m_Lines, Area.x + BodySize, TextY, Layout.m_LineHeight, BodySize, Style, Style.m_Muted, pLinks);
				}
			}
			break;
		}
		case EWikiBlockType::TABLE:
		{
			if(Layout.m_Table)
			{
				const float Pad = Layout.m_CellPad;
				// 行尾累积高度可以直接定位第一条可见行，整表仍只向滚动区登记一个矩形。
				const float Top = pClip != nullptr ? pClip->y - Area.y : 0.0f;
				const float Bottom = pClip != nullptr ? pClip->y + pClip->h : Area.y + Area.h;
				const size_t FirstRow = std::lower_bound(Layout.m_vRowEnds.begin(), Layout.m_vRowEnds.end(), Top) - Layout.m_vRowEnds.begin();
				for(size_t Row = FirstRow; Row < Layout.m_vRowEnds.size(); ++Row)
				{
					const float Y = Area.y + (Row > 0 ? Layout.m_vRowEnds[Row - 1] : 0.0f);
					if(Y > Bottom)
						break;
					if(pDrawnTableRows != nullptr)
						++*pDrawnTableRows;
					if(Row > 0)
					{
						CUIRect Line;
						Line.x = Area.x;
						Line.y = Y;
						Line.w = Area.w;
						Line.h = std::max(1.0f, Style.m_UiScale);
						Line.Draw(Style.m_Line, IGraphics::CORNER_ALL, 0.0f);
					}
					float X = Area.x;
					for(size_t Col = 0; Col < Layout.m_vColWidths.size(); ++Col)
					{
						const std::vector<SLine> &vCell = Layout.m_vCells[Row * Layout.m_vColWidths.size() + Col];
						const int Align = Col < Block.m_vAligns.size() && Block.m_vAligns[Col] == 'c' ? 1 : (Col < Block.m_vAligns.size() && Block.m_vAligns[Col] == 'r' ? 2 : -1);
						const ColorRGBA Color = Row == 0 ? Style.m_Text : Style.m_Text.WithMultipliedAlpha(0.92f);
						DrawLines(Ctx, vCell, X + Pad, Y + Pad, Layout.m_LineHeight, Style.m_BodySize, Style, Color, pLinks, Align, Layout.m_vColWidths[Col] - Pad * 2.0f);
						X += Layout.m_vColWidths[Col];
					}
				}
			}
			break;
		}
		case EWikiBlockType::PARAGRAPH:
		default:
		{
			DrawLines(Ctx, Layout.m_Lines, Area.x, Area.y, Layout.m_LineHeight, Layout.m_FontSize, Style, Style.m_Text, pLinks);
			break;
		}
		}
	}
} // namespace

struct qm_wiki_markdown::CTableLayoutCache::SState
{
	struct SKey
	{
		const ITextRender *m_pTextRender;
		const SWikiBlock *m_pBlocks;
		size_t m_BlockCount;
		float m_Width;
		float m_StyleSize;
		float m_UiScale;
		float m_PixelSize;
		EFontPreset m_FontPreset;
		uint64_t m_GlyphAtlasRevision;
		unsigned m_RenderFlags;

		bool operator==(const SKey &) const = default;
	};

	SKey m_Key;
	std::unordered_map<size_t, SBlockLayout> m_Layouts;
	// 上一次 RenderBlocks 真正画出来的表格行数；只由布局和 clip 决定，
	// 供没有图形设备的测试验证可见行裁剪，不参与渲染决策。
	size_t m_DrawnTableRows = 0;
};

qm_wiki_markdown::CTableLayoutCache::CTableLayoutCache() = default;
qm_wiki_markdown::CTableLayoutCache::~CTableLayoutCache() = default;

void qm_wiki_markdown::CTableLayoutCache::Clear()
{
	m_pState.reset();
}

size_t qm_wiki_markdown::CTableLayoutCache::LastDrawnTableRows() const
{
	return m_pState != nullptr ? m_pState->m_DrawnTableRows : 0;
}

float qm_wiki_markdown::RenderBlocks(const IUiContext &Ctx, const std::vector<SWikiBlock> &vBlocks, CUIRect &Body, const SWikiRenderStyle &Style, CScrollRegion *pScroll, SWikiLinkContext *pLinks, int ScrollToBlock, CTableLayoutCache *pTableLayouts)
{
	if(Ctx.m_pTextRender == nullptr)
		return 0.0f;
	const float StartY = Body.y;
	const float Width = std::max(1.0f, Body.w);
	if(pTableLayouts != nullptr)
	{
		const CTableLayoutCache::SState::SKey Key{
			Ctx.m_pTextRender, vBlocks.data(), vBlocks.size(), Width, Style.m_BodySize, Style.m_UiScale,
			Ctx.m_pUi != nullptr ? Ctx.m_pUi->PixelSize() : 0.0f,
			Ctx.m_pTextRender->GetFontPreset(), Ctx.m_pTextRender->GlyphAtlasRevision(), Ctx.m_pTextRender->GetRenderFlags()};
		if(pTableLayouts->m_pState == nullptr || pTableLayouts->m_pState->m_Key != Key)
		{
			auto pState = std::make_unique<CTableLayoutCache::SState>();
			pState->m_Key = Key;
			pTableLayouts->m_pState = std::move(pState);
		}
		pTableLayouts->m_pState->m_DrawnTableRows = 0;
	}
	for(size_t Index = 0; Index < vBlocks.size(); ++Index)
	{
		const SWikiBlock &Block = vBlocks[Index];
		const float Margin = TopMargin(Block, Style, Index == 0, Index, vBlocks);
		if(Margin > 0.0f)
			Body.HSplitTop(Margin, nullptr, &Body);
		SBlockLayout FrameLayout;
		const SBlockLayout *pLayout = &FrameLayout;
		if(pTableLayouts != nullptr && Block.m_Type == EWikiBlockType::TABLE)
		{
			auto &Layouts = pTableLayouts->m_pState->m_Layouts;
			auto It = Layouts.find(Index);
			if(It == Layouts.end())
				It = Layouts.emplace(Index, LayoutBlock(Ctx, Block, Width, Style)).first;
			pLayout = &It->second;
		}
		else
		{
			FrameLayout = LayoutBlock(Ctx, Block, Width, Style);
		}
		const float Height = std::max(0.0f, pLayout->m_Height);
		CUIRect Slot;
		Body.HSplitTop(Height, &Slot, &Body);
		// 目录跳转：AddRect 的第二个参数让滚动区把这一块顶到可视区。
		const bool Draw = pScroll == nullptr || pScroll->AddRect(Slot, static_cast<int>(Index) == ScrollToBlock);
		if(Draw)
		{
			size_t *pDrawnTableRows = pTableLayouts != nullptr && pTableLayouts->m_pState != nullptr ? &pTableLayouts->m_pState->m_DrawnTableRows : nullptr;
			PaintBlock(Ctx, Block, *pLayout, Slot, Style, pLinks, pScroll != nullptr ? pScroll->ClipRect() : nullptr, pDrawnTableRows);
		}
		const float Bottom = BottomMargin(Block, Style);
		if(Bottom > 0.0f)
			Body.HSplitTop(Bottom, nullptr, &Body);
	}
	return Body.y - StartY;
}
