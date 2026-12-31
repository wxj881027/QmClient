// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef ENGINE_CLIENT_TEXT_LAYOUT_STRING_H
#define ENGINE_CLIENT_TEXT_LAYOUT_STRING_H

#include "qm_font_category.h"

#include <base/mem.h>
#include <base/str.h>

// 逐词测量已给出字节上限，避免为每个词重新扫描整段文字的剩余后缀。
inline int QmTextLayoutByteLength(const char *pText, int Length)
{
	if(Length < 0)
		return str_length(pText);

	int Result = 0;
	while(Result < Length && pText[Result] != '\0')
		++Result;
	return Result;
}

inline int QmTextLayoutDecodeCharacter(const char *&pCursor, const char *pEnd)
{
	const auto Remaining = pEnd - pCursor;
	if(Remaining == 0)
		return 0;
	const auto First = static_cast<unsigned char>(*pCursor);
	if(First < 0x80)
	{
		++pCursor;
		return First;
	}
	if(Remaining >= 4)
		return str_utf8_decode(&pCursor);

	// UTF-8 最多四字节。末尾不足时给现有解码器提供带 NUL 的副本。
	char aTail[4] = {};
	mem_copy(aTail, pCursor, Remaining);
	const char *pTail = aTail;
	const int Character = str_utf8_decode(&pTail);
	pCursor += pTail - aTail;
	return Character;
}

inline bool QmTextLayoutIsWhitespace(int Character)
{
	return Character == '\n' || Character == '\t' || Character == ' ' || Character == 0x3000;
}

// 中文/日文/韩文没有词间空格，排版时每个 CJK 字符都是断行机会。
// 这些标点不能出现在行首，必须跟在前一个字后面。
inline bool QmTextLayoutIsNoLineStart(int Character)
{
	switch(Character)
	{
	case ',':
	case '.':
	case ';':
	case ':':
	case '!':
	case '?':
	case ')':
	case ']':
	case '}':
	case 0x2019:
	case 0x201D:
	case 0x2026:
	case 0x3001:
	case 0x3002:
	case 0x3009:
	case 0x300B:
	case 0x300D:
	case 0x300F:
	case 0x3011:
	case 0x3015:
	case 0x3017:
	case 0x3019:
	case 0x301B:
	case 0x301E:
	case 0xFE50:
	case 0xFE52:
	case 0xFE54:
	case 0xFE56:
	case 0xFE58:
	case 0xFE5A:
	case 0xFE5C:
	case 0xFF01:
	case 0xFF09:
	case 0xFF0C:
	case 0xFF0E:
	case 0xFF1A:
	case 0xFF1B:
	case 0xFF1F:
	case 0xFF3D:
	case 0xFF5D:
	case 0xFF60:
	case 0xFF61:
	case 0xFF64:
		return true;
	default:
		return false;
	}
}

// 开引号/开括号不能单独留在行尾，必须和后面的内容一起换行。
inline bool QmTextLayoutIsNoLineEnd(int Character)
{
	switch(Character)
	{
	case '(':
	case '[':
	case '{':
	case 0x2018:
	case 0x201C:
	case 0x3008:
	case 0x300A:
	case 0x300C:
	case 0x300E:
	case 0x3010:
	case 0x3014:
	case 0x3016:
	case 0x3018:
	case 0x301A:
	case 0xFE59:
	case 0xFE5B:
	case 0xFE5D:
	case 0xFF08:
	case 0xFF3B:
	case 0xFF5B:
	case 0xFF5F:
		return true;
	default:
		return false;
	}
}

// 返回从 pText 起一个可排版的词/字符单元。普通拉丁词仍按空白切分；
// CJK 每个字都可以断行，收尾标点跟随前一个字，开标点跟随后一个字。
inline int QmTextWordLength(const char *pText, const char *pEnd)
{
	const char *pCursor = pText;
	if(pCursor >= pEnd)
		return 0;

	const int FirstCharacter = QmTextLayoutDecodeCharacter(pCursor, pEnd);
	if(QmTextLayoutIsWhitespace(FirstCharacter))
		return pCursor - pText;

	const auto ConsumeTrailingPunctuation = [&]() {
		while(pCursor < pEnd)
		{
			const char *pNextStart = pCursor;
			const int Next = QmTextLayoutDecodeCharacter(pCursor, pEnd);
			if(Next == 0 || QmTextLayoutIsWhitespace(Next))
				break;
			if(QmTextLayoutIsNoLineStart(Next))
				continue;
			pCursor = pNextStart;
			break;
		}
	};

	// 普通拉丁词保持旧行为：一直吃到空白或 CJK 字符，中间的小数点、
	// 括号和撇号不拆词；词尾的 CJK 收尾标点仍跟随当前词。
	const auto ConsumeLatinWord = [&]() {
		while(pCursor < pEnd)
		{
			const char *pCharStart = pCursor;
			const int Character = QmTextLayoutDecodeCharacter(pCursor, pEnd);
			if(Character == 0 || QmTextLayoutIsWhitespace(Character))
			{
				pCursor = pCharStart;
				break;
			}
			if(QmIsCjkCodepoint(Character))
			{
				if(QmTextLayoutIsNoLineStart(Character))
				{
					ConsumeTrailingPunctuation();
					break;
				}
				pCursor = pCharStart;
				break;
			}
		}
	};

	const auto ConsumeWhitespace = [&]() {
		if(pCursor >= pEnd)
			return;
		const char *pCharStart = pCursor;
		const int Character = QmTextLayoutDecodeCharacter(pCursor, pEnd);
		if(!QmTextLayoutIsWhitespace(Character))
			pCursor = pCharStart;
	};

	if(!QmIsCjkCodepoint(FirstCharacter))
	{
		ConsumeLatinWord();
	}
	else if(QmTextLayoutIsNoLineStart(FirstCharacter))
	{
		// 行首孤立的收尾标点只作为兜底单元，避免返回 0 让排版循环停滞。
		ConsumeTrailingPunctuation();
	}
	else if(QmTextLayoutIsNoLineEnd(FirstCharacter))
	{
		// 开引号/开括号跟随后面的第一个内容单元，连续开标点继续向后黏连。
		while(pCursor < pEnd)
		{
			const char *pCharStart = pCursor;
			const int Character = QmTextLayoutDecodeCharacter(pCursor, pEnd);
			if(Character == 0 || QmTextLayoutIsWhitespace(Character))
			{
				pCursor = pCharStart;
				break;
			}
			if(QmIsCjkCodepoint(Character))
			{
				if(QmTextLayoutIsNoLineEnd(Character))
					continue;
				ConsumeTrailingPunctuation();
				break;
			}
			if(QmTextLayoutIsNoLineEnd(Character))
				continue;
			ConsumeLatinWord();
			break;
		}
	}
	else
	{
		ConsumeTrailingPunctuation();
	}

	// 旧 WordLength 会吃掉词后的一个空白/换行；保留该语义，保证批处理
	// 边界仍覆盖分隔符，而不是留下一个单独的空格单元。
	ConsumeWhitespace();
	return pCursor - pText;
}

#endif // ENGINE_CLIENT_TEXT_LAYOUT_STRING_H
