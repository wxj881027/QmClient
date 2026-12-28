#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_BUBBLE_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_BUBBLE_STATE_H

#include "chat_bubble_geometry.h"
#include "chat_emoji.h"
#include "nameplate_text_build.h"

#include <base/str.h>

#include <game/gamecore.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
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
	CClientIdSet m_Candidates;
};

struct SQmChatBubbleMetadata
{
	bool m_Initialized = false;
	bool m_LastVisible = false;
	bool m_LastTyping = false;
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
	char m_aLayoutText[256] = "";
};

// 元数据和原生资源分开重置，避免默认构造新usage；只在主线程串行使用。
class CQmChatBubbleState : public SQmChatBubbleMetadata
{
	CQmNameplateTextBuild m_Build;
	CQmNameplateTextCache m_Cache;
	// 动画后端独立于文本资源。部分初始化失败时也要在槽位复用前清理。
	bool m_AnimationNeedsReset = false;

public:
	STextContainerIndex m_TextContainerIndex;
	bool NeedsReset() const { return m_AnimationNeedsReset || HasTextResources(); }
	bool HasTextResources() const { return m_TextContainerIndex.m_Index >= 0 || m_Build.HasPendingCleanup(); }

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
	void Reset(TText &Text)
	{
		static_cast<SQmChatBubbleMetadata &>(*this) = SQmChatBubbleMetadata{};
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
		const bool Dirty = !m_TextContainerIndex.Valid() || str_comp(m_aLayoutText, pText) != 0 ||
				   m_CachedFontSize != FontSize || m_CachedLineWidth != LineWidth;
		if(!m_Cache.NeedsUpdate(true, Dirty))
			return;
		bool Reuse = false;
		m_Build.Run(Text, m_TextContainerIndex, Reuse, false, m_Cache, [&] {
			CTextCursor Cursor;
			Cursor.m_FontSize = FontSize;
			Cursor.m_LineWidth = LineWidth;
			const bool Created = Text.CreateTextContainer(m_TextContainerIndex, &Cursor, pText);
			STextBoundingBox Bounds{};
			if(Created)
				Bounds = Text.GetBoundingBoxTextContainer(m_TextContainerIndex);
			if(Created && !QmChatBubbleValidTextSize(vec2(Bounds.m_W, Bounds.m_H)))
				throw std::length_error("invalid chat bubble text metrics");
			m_CachedTextWidth = Created ? Bounds.m_W : 0.0f;
			m_CachedTextHeight = Created ? Bounds.m_H : 0.0f;
			m_CachedFontSize = FontSize;
			m_CachedLineWidth = LineWidth;
			if(Created)
				str_copy(m_aLayoutText, pText);
			else
				m_aLayoutText[0] = '\0';
		});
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
