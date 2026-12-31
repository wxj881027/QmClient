#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_BUBBLE_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_BUBBLE_STATE_H

#include "chat_bubble_geometry.h"
#include "chat_emoji.h"
#include "nameplate_text_build.h"

#include <base/str.h>

#include <game/gamecore.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <utility>

// 消息从聊天入口直接发布，候选集同时保留输入预览和淡出中的气泡。
// 只在动画确实结束时休眠，绘制失败或角色暂时不可见时仍能重试。
class CQmChatBubbleInbox
{
public:
	struct SMessage
	{
		char m_aText[256]{};
		SQmChatEmojiMessage m_Emoji;
		int64_t m_Start = 0;
		int64_t m_Expire = 0;
		uint64_t m_Revision = 0;

		bool Visible(int64_t Now) const { return m_aText[0] && Now < m_Expire; }
	};

	void Publish(int Id, const char *pText, const SQmChatEmojiMessage &Emoji, int64_t Start, int64_t Expire)
	{
		if(Id < 0 || Id >= MAX_CLIENTS)
			return;
		auto &Message = m_aMessages[Id];
		str_copy(Message.m_aText, pText);
		Message.m_Emoji = Emoji;
		Message.m_Start = Start;
		Message.m_Expire = Expire;
		Message.m_Revision = ++m_Revision;
		m_Candidates.insert(Id);
	}

	void Clear(int Id)
	{
		if(Id >= 0 && Id < MAX_CLIENTS)
		{
			m_aMessages[Id] = {};
			m_Candidates.erase(Id);
		}
	}

	void Preview(int Id) { m_Candidates.insert(Id); }
	void Sleep(int Id) { m_Candidates.erase(Id); }
	const CClientIdSet &Candidates() const { return m_Candidates; }
	const SMessage &Message(int Id) const { return m_aMessages[Id]; }

private:
	std::array<SMessage, MAX_CLIENTS> m_aMessages;
	uint64_t m_Revision = 0;
	CClientIdSet m_Candidates;
};

struct SQmChatBubbleMetadata
{
	bool m_Initialized = false;
	bool m_LastVisible = false;
	bool m_LastTyping = false;
	bool m_CachedTypingSource = false;
	int64_t m_LastChatBubbleStartTick = 0;
	float m_LastTargetAlpha = std::numeric_limits<float>::quiet_NaN();
	float m_LastTargetScale = std::numeric_limits<float>::quiet_NaN();
	float m_LastTargetSlide = std::numeric_limits<float>::quiet_NaN();
	float m_LastTargetFillChars = std::numeric_limits<float>::quiet_NaN();
	float m_CachedTextWidth = 0.0f;
	float m_CachedTextHeight = 0.0f;
	float m_CachedFontSize = -INFINITY;
	float m_CachedLineWidth = -INFINITY;
	char m_aCachedText[256] = "";
	SQmChatEmojiMessage m_CachedEmojiMessage;
	uint64_t m_CachedMessageRevision = 0;
	int m_CachedCharacters = 0;
	char m_aLayoutText[256] = "";
};

// 元数据和原生资源分开重置，避免默认构造新usage；只在主线程串行使用。
class CQmChatBubbleState : public SQmChatBubbleMetadata
{
	CQmNameplateTextBuild m_Build;
	CQmNameplateTextCache m_Cache;
	// 只保存原文内表情的字节范围，不持有视图、纹理或已经排版的位置。
	// 全角冒号和尾冒号只可能增加占用，最短码长给出固定上界。
	struct SToken
	{
		uint8_t m_Offset;
		uint8_t m_Length;
		uint8_t m_Emoji;
	};
	static_assert(sizeof(m_aCachedText) - 1 <= std::numeric_limits<uint8_t>::max());
	static constexpr size_t MAX_TOKENS = [] {
		size_t MinLength = sizeof(SQmChatBubbleMetadata::m_aCachedText);
		for(const auto &Definition : QM_CHAT_EMOJI_DEFINITIONS)
			MinLength = std::min(MinLength, std::string_view(Definition.m_pText).size());
		return (sizeof(SQmChatBubbleMetadata::m_aCachedText) - 1) / MinLength;
	}();
	std::array<SToken, MAX_TOKENS> m_aTokens;
	int m_NumTokens = -1;
	// 动画后端独立于文本资源。部分初始化失败时也要在槽位复用前清理。
	bool m_AnimationNeedsReset = false;

public:
	STextContainerIndex m_TextContainerIndex;
	bool NeedsReset() const { return m_AnimationNeedsReset || HasTextResources(); }
	bool HasTextResources() const { return m_TextContainerIndex.m_Index >= 0 || m_Build.HasPendingCleanup(); }

	// 输入框可以原地修改，也可能与定时消息同文。字符数和表情描述跟内容走，动画时钟仍逐帧推进。
	void PrepareContent(const CQmChatBubbleInbox::SMessage &Message, const char *pTyping)
	{
		if(pTyping)
		{
			if(m_CachedTypingSource && str_comp(m_aCachedText, pTyping) == 0)
				return;
			m_CachedEmojiMessage = QmDescribeChatEmojis(pTyping);
			str_copy(m_aCachedText, pTyping);
			m_CachedMessageRevision = 0;
		}
		else
		{
			if(!m_CachedTypingSource && Message.m_Revision && m_CachedMessageRevision == Message.m_Revision)
				return;
			m_CachedEmojiMessage = Message.m_Emoji;
			str_copy(m_aCachedText, Message.m_aText);
			m_CachedMessageRevision = Message.m_Revision;
		}
		m_CachedTypingSource = pTyping != nullptr;
		m_NumTokens = -1;
		size_t Bytes, Characters;
		str_utf8_stats(m_aCachedText, sizeof(m_aCachedText), sizeof(m_aCachedText), &Bytes, &Characters);
		m_CachedCharacters = static_cast<int>(Characters);
	}

	void LayoutInlineEmojis(CTextCursor &Cursor, uint32_t ReadyMask, auto EmitText, auto EmitEmoji)
	{
		QmLayoutInlineChatEmojiSegments(Cursor, m_aCachedText, ReadyMask, [&](const auto &Emit) {
			if(m_NumTokens < 0)
			{
				m_NumTokens = 0;
				QmVisitChatEmojiSegments(m_aCachedText, [&](const SQmChatEmojiSegment &Segment) {
					if(Segment.m_Emoji != EQmChatEmoji::NONE)
						m_aTokens[m_NumTokens++] = {static_cast<uint8_t>(Segment.m_Text.data() - m_aCachedText),
							static_cast<uint8_t>(Segment.m_Text.size()), static_cast<uint8_t>(Segment.m_Emoji)};
				});
			}
			for(int i = 0; i < m_NumTokens; ++i)
			{
				const auto &Token = m_aTokens[i];
				Emit(SQmChatEmojiSegment{std::string_view(m_aCachedText + Token.m_Offset, Token.m_Length), static_cast<EQmChatEmoji>(Token.m_Emoji)});
			}
		}, EmitText, EmitEmoji);
	}

	template<typename TText>
	void Cleanup(TText &Text)
	{
		m_Build.Cleanup(Text);
	}

	template<typename TText>
	void ClearLayout(TText &Text)
	{
		m_Cache.Reset();
		m_aLayoutText[0] = '\0';
		m_Build.Reset(Text, m_TextContainerIndex);
	}

	template<typename TText>
	void FinishFade(TText &Text)
	{
		// 先归还文字槽。失败时保留淡出状态和候选编号，下一帧仍能重试。
		if(HasTextResources())
			ClearLayout(Text);
		m_aCachedText[0] = '\0';
		m_NumTokens = -1;
		m_CachedTypingSource = false;
		m_CachedMessageRevision = 0;
		m_CachedCharacters = 0;
		m_CachedEmojiMessage = {};
	}

	template<typename TText>
	void Reset(TText &Text)
	{
		static_cast<SQmChatBubbleMetadata &>(*this) = SQmChatBubbleMetadata{};
		m_NumTokens = -1;
		ClearLayout(Text);
	}

	template<typename TText, typename TSeed>
	void Initialize(TText &Text, TSeed &&Seed)
	{
		Reset(Text);
		m_AnimationNeedsReset = true;
		std::forward<TSeed>(Seed)();
		m_Initialized = true;
	}

	template<typename TText, typename TClear>
	void ResetForReuse(TText &Text, TClear &&Clear)
	{
		if(!NeedsReset())
			return;
		Reset(Text);
		if(m_AnimationNeedsReset)
		{
			std::forward<TClear>(Clear)();
			m_AnimationNeedsReset = false;
		}
	}

	template<typename TText, typename TReady, typename TSeed>
	bool PrepareAnimation(TText &Text, bool HasSourceText, TReady &&Ready, TSeed &&Seed)
	{
		Cleanup(Text);
		// 没有新消息也没有正在淡出的文字时，不创建或续期动画轨道。
		if(!HasSourceText && m_aCachedText[0] == '\0')
		{
			m_LastVisible = false;
			m_LastTyping = false;
			return false;
		}
		if(!m_Initialized || !std::forward<TReady>(Ready)())
			Initialize(Text, std::forward<TSeed>(Seed));
		// 动画后端重置会一并清掉旧消息，不再绘制之前的淡出。
		return HasSourceText || m_aCachedText[0] != '\0';
	}

	template<typename TText>
	void PrepareLayout(TText &Text, float FontSize, float LineWidth, const char *pText)
	{
		Cleanup(Text);
		const bool Dirty = !m_TextContainerIndex.Valid() || m_Cache.ResourcesChanged(Text.GlyphAtlasRevision()) || str_comp(m_aLayoutText, pText) != 0 ||
				   m_CachedFontSize != FontSize || m_CachedLineWidth != LineWidth;
		if(!m_Cache.NeedsUpdate(true, Dirty))
			return;
		bool Reuse = false;
		bool Created = false;
		STextBoundingBox Bounds{};
		m_Build.Run(Text, m_TextContainerIndex, Reuse, false, m_Cache, [&] {
			CTextCursor Cursor;
			Cursor.m_FontSize = FontSize;
			Cursor.m_LineWidth = LineWidth;
			Created = Text.CreateTextContainer(m_TextContainerIndex, &Cursor, pText);
			if(Created)
				Bounds = Text.GetBoundingBoxTextContainer(m_TextContainerIndex);
			if(Created && !QmChatBubbleValidTextSize(vec2(Bounds.m_W, Bounds.m_H)))
				throw std::length_error("invalid chat bubble text metrics");
		});
		// 上传和布局一起成功后再发布缓存键，失败时保留上次可信的尺寸。
		m_CachedTextWidth = Created ? Bounds.m_W : 0.0f;
		m_CachedTextHeight = Created ? Bounds.m_H : 0.0f;
		m_CachedFontSize = FontSize;
		m_CachedLineWidth = LineWidth;
		if(Created)
			str_copy(m_aLayoutText, pText);
		else
			m_aLayoutText[0] = '\0';
		m_Cache.OnUpdate(Text.GlyphAtlasRevision());
	}
};

// 正常及异常出口均恢复调用前的颜色、映射和 flags。
template<typename TText, typename TGraphics>
class CQmChatBubbleRenderContext
{
	TText &m_Text;
	ColorRGBA m_PreviousColor;
	ColorRGBA m_PreviousOutline;
	CQmNameplateTextContext<TText, TGraphics> m_Context;
	bool m_Active = false;

public:
	CQmChatBubbleRenderContext(TText &Text, TGraphics &Graphics) :
		m_Text(Text), m_PreviousColor(Text.GetTextColor()), m_PreviousOutline(Text.GetTextOutlineColor()), m_Context(Text, Graphics, true) {}
	CQmChatBubbleRenderContext(const CQmChatBubbleRenderContext &) = delete;
	CQmChatBubbleRenderContext &operator=(const CQmChatBubbleRenderContext &) = delete;
	~CQmChatBubbleRenderContext()
	{
		try
		{
			Finish();
		}
		catch(...)
		{
		}
	}
	template<typename TMap>
	void Apply(TMap &&Map)
	{
		m_Active = true;
		m_Context.Apply(TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT, std::forward<TMap>(Map));
	}
	void Finish()
	{
		if(std::exchange(m_Active, false))
		{
			m_Text.TextColor(m_PreviousColor);
			m_Text.TextOutlineColor(m_PreviousOutline);
			m_Context.Finish();
		}
	}
};

// 只接住准备阶段的资源异常；绘制批次开始后不吞异常，不假定设备状态可继续使用。
class CQmChatBubbleFrame
{
	bool m_Drawing = false;

public:
	void BeginDrawing() { m_Drawing = true; }
	template<typename TWork>
	bool Run(TWork &&Work)
	{
		m_Drawing = false;
		try
		{
			std::forward<TWork>(Work)();
		}
		catch(const std::bad_alloc &)
		{
			if(m_Drawing)
				throw;
			return false;
		}
		catch(const std::length_error &)
		{
			if(m_Drawing)
				throw;
			return false;
		}
		return true;
	}
};

#endif
