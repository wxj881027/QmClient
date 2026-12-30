#include "QmToast.h"

#include "QmAnimationBackend.h"

#include <base/system.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>

namespace qm_ui
{
	namespace
	{
		constexpr float TOAST_SLIDE_DISTANCE = 14.0f;

		CToastQueue s_Queue;

		float ToastSpringIn(float AgeSec)
		{
			if(AgeSec <= 0.0f)
				return 0.0f;
			if(AgeSec >= 0.60f)
				return 1.0f;
			constexpr SUiSpringConfig Spring = SUiSpringConfig::FromResponse(0.26f, 0.82f);
			float Progress = 0.0f;
			float Velocity = 0.0f;
			QmSpringAdvance(Progress, Velocity, 1.0f, Spring, AgeSec);
			return Progress;
		}

		float EaseOutCubic(float T)
		{
			const float Remaining = 1.0f - std::clamp(T, 0.0f, 1.0f);
			return 1.0f - Remaining * Remaining * Remaining;
		}
	} // namespace

	void CToastQueue::Push(EQmToastKind Kind, const char *pText, const SToastOptions &Options, double NowSec)
	{
		if(pText == nullptr || pText[0] == '\0')
			return;
		// 连续同文合并：重复触发只续命，不堆叠成三条一样的提示。
		for(auto &Entry : m_vEntries)
		{
			if(Entry.m_Text == pText && Entry.m_Kind == Kind)
			{
				Entry.m_BornSec = NowSec;
				Entry.m_HoldSec = Options.m_HoldSec > 0.0f ? Options.m_HoldSec : 3.5f;
				return;
			}
		}
		SEntry Entry;
		Entry.m_Text = pText;
		Entry.m_Kind = Kind;
		Entry.m_BornSec = NowSec;
		Entry.m_HoldSec = Options.m_HoldSec > 0.0f ? Options.m_HoldSec : 3.5f;
		if(Options.m_pActionLabel != nullptr && Options.m_pActionLabel[0] != '\0' && Options.m_Action)
		{
			Entry.m_ActionLabel = Options.m_pActionLabel;
			Entry.m_Action = Options.m_Action;
		}
		m_vEntries.push_back(std::move(Entry));
		while(m_vEntries.size() > MAX_VISIBLE)
			m_vEntries.pop_front();
	}

	void CToastQueue::Expire(double NowSec)
	{
		const double Lifetime = static_cast<double>(FADE_IN_SEC) + static_cast<double>(FADE_OUT_SEC);
		m_vEntries.erase(
			std::remove_if(m_vEntries.begin(), m_vEntries.end(), [NowSec, Lifetime](const SEntry &Entry) {
				return NowSec - Entry.m_BornSec > static_cast<double>(Entry.m_HoldSec) + Lifetime;
			}),
			m_vEntries.end());
	}

	float CToastQueue::EntryAlpha(const SEntry &Entry, double NowSec, int MotionLevel) const
	{
		if(MotionLevel <= 0)
			return 1.0f;
		const double Age = NowSec - Entry.m_BornSec;
		const float In = EaseOutCubic(static_cast<float>(Age / FADE_IN_SEC));
		const float Out = EaseOutCubic(static_cast<float>((Age - Entry.m_HoldSec) / FADE_OUT_SEC));
		return std::clamp(In * (1.0f - Out), 0.0f, 1.0f);
	}

	float CToastQueue::EntryOffset(const SEntry &Entry, double NowSec, int MotionLevel) const
	{
		// 只有完整动效档才做位移；减弱档保留淡入淡出，避免大幅运动。
		if(MotionLevel < 2)
			return 0.0f;
		const double Age = NowSec - Entry.m_BornSec;
		const float In = ToastSpringIn(static_cast<float>(Age));
		const float Out = EaseOutCubic(static_cast<float>((Age - Entry.m_HoldSec) / FADE_OUT_SEC));
		return (1.0f - In) * TOAST_SLIDE_DISTANCE * (1.0f - Out) + Out * (TOAST_SLIDE_DISTANCE * 0.7f);
	}

	float CToastQueue::EntryScale(const SEntry &Entry, double NowSec, int MotionLevel) const
	{
		if(MotionLevel < 2)
			return 1.0f;
		const double Age = NowSec - Entry.m_BornSec;
		const float In = ToastSpringIn(static_cast<float>(Age));
		const float Out = EaseOutCubic(static_cast<float>((Age - Entry.m_HoldSec) / FADE_OUT_SEC));
		return (0.94f + 0.06f * In) * (1.0f - Out) + 0.96f * Out;
	}

	float ToastWidth(const float TextWidth, const float ActionWidth, const bool ShowIcon, const float ScreenWidth)
	{
		const float IconWidth = ShowIcon ? ui_token::toast::ICON_SIZE + ui_token::toast::ICON_GAP : 0.0f;
		// 文本测量含亚像素误差，留 10px 余量避免最后一行误触省略号。
		const float Content = TextWidth + ActionWidth + IconWidth + 2.0f * ui_token::toast::PADDING_X + 10.0f;
		return std::min(std::min(Content, ui_token::toast::MAX_WIDTH), std::max(0.0f, ScreenWidth));
	}

	void Toast(EQmToastKind Kind, const char *pText, const SToastOptions &Options)
	{
		const double NowSec = static_cast<double>(time_get()) / static_cast<double>(time_freq());
		s_Queue.Push(Kind, pText, Options, NowSec);
	}

	void ClearToasts()
	{
		s_Queue.Clear();
	}

	CToastQueue &Toasts()
	{
		return s_Queue;
	}
} // namespace qm_ui
