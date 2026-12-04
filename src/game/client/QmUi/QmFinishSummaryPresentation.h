#ifndef GAME_CLIENT_QMUI_QMFINISHSUMMARYPRESENTATION_H
#define GAME_CLIENT_QMUI_QMFINISHSUMMARYPRESENTATION_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qm_finish_summary
{
	enum class EField
	{
		MAP,
		MAPPER,
		TYPE,
		FINISHED_AT,
		COMPARISON,
		DIFFERENCE,
		LOCAL_RANK,
		CHINA_RANK,
		RANK,
		PLAYER,
		COMPLETION,
		POINTS,
	};

	enum class ENumber
	{
		TIME,
		DIFFERENCE,
		LOCAL_RANK,
		LOCAL_TOTAL,
		CHINA_RANK,
		RANK,
		COMPLETED,
		TOTAL,
		POINTS,
		GAIN,
		PROGRESS,
		COUNT,
	};

	using TNumberTargets = std::array<double, static_cast<size_t>(ENumber::COUNT)>;

	namespace detail
	{
		inline float SmoothStep01(float Value)
		{
			const float T = std::clamp(Value, 0.0f, 1.0f);
			return T * T * (3.0f - 2.0f * T);
		}

		inline float EaseInOutCubic(float Value)
		{
			const float T = std::clamp(Value, 0.0f, 1.0f);
			return T < 0.5f ? 4.0f * T * T * T : 1.0f - std::pow(-2.0f * T + 2.0f, 3.0f) * 0.5f;
		}

		inline float EaseOutCubic(float Value)
		{
			const float T = std::clamp(Value, 0.0f, 1.0f);
			const float Inv = 1.0f - T;
			return 1.0f - Inv * Inv * Inv;
		}

		inline float EaseOutBackSoft(float Value)
		{
			const float T = std::clamp(Value, 0.0f, 1.0f);
			constexpr float C1 = 1.25f;
			constexpr float C3 = C1 + 1.0f;
			const float Tm1 = T - 1.0f;
			return 1.0f + C3 * Tm1 * Tm1 * Tm1 + C1 * Tm1 * Tm1;
		}

		inline float Hash01(uint32_t Key)
		{
			uint32_t X = Key ^ 0x9e3779b9u;
			X = (X ^ (X >> 16)) * 0x85ebca6bu;
			X = (X ^ (X >> 13)) * 0xc2b2ae35u;
			X = X ^ (X >> 16);
			return static_cast<float>(X) / 4294967296.0f;
		}

		inline std::vector<std::string_view> SplitUtf8Codepoints(std::string_view Text)
		{
			std::vector<std::string_view> vChars;
			vChars.reserve(Text.size());
			size_t Pos = 0;
			while(Pos < Text.size())
			{
				const unsigned char Lead = static_cast<unsigned char>(Text[Pos]);
				size_t Len = 1;
				if((Lead & 0x80) == 0)
					Len = 1;
				else if((Lead & 0xE0) == 0xC0)
					Len = 2;
				else if((Lead & 0xF0) == 0xE0)
					Len = 3;
				else if((Lead & 0xF8) == 0xF0)
					Len = 4;
				if(Pos + Len > Text.size())
					Len = Text.size() - Pos;
				vChars.push_back(Text.substr(Pos, Len));
				Pos += Len;
			}
			return vChars;
		}

		inline std::string_view PickScrambleGlyph(std::string_view Orig, uint32_t Key)
		{
			static constexpr std::string_view ASCII_POOL = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ#/:+-*";
			static constexpr std::array<std::string_view, 28> CJK_POOL = {
				"零", "一", "二", "三", "四", "五", "六", "七", "八", "九",
				"十", "甲", "乙", "丙", "丁", "戊", "己", "庚", "辛", "壬",
				"癸", "星", "榜", "名", "时", "分", "秒", "总"};
			const bool Wide = Orig.size() >= 3 && static_cast<unsigned char>(Orig[0]) >= 0xE3;
			if(Wide)
			{
				const size_t Index = static_cast<size_t>(Hash01(Key) * static_cast<float>(CJK_POOL.size())) % CJK_POOL.size();
				return CJK_POOL[Index];
			}
			const size_t Index = static_cast<size_t>(Hash01(Key) * static_cast<float>(ASCII_POOL.size())) % ASCII_POOL.size();
			return ASCII_POOL.substr(Index, 1);
		}
	}

	// UTF-8 安全的随机字符拼凑动效：多字节中文按完整码点替换为全角随机字，避免半截字节乱码与宽度跳动。
	inline std::string ScrambleIn(std::string_view Text, float Progress, uint32_t Seed, double NowSeconds)
	{
		const float P = std::clamp(Progress, 0.0f, 1.0f);
		if(P <= 0.0f || Text.empty())
			return {};
		if(P >= 1.0f)
			return std::string(Text);
		const auto vChars = detail::SplitUtf8Codepoints(Text);
		const size_t Len = vChars.size();
		const uint32_t Tick = static_cast<uint32_t>(std::max(0.0, NowSeconds) * 28.0);
		std::string Out;
		Out.reserve(Text.size() + 16);
		for(size_t i = 0; i < Len; ++i)
		{
			const std::string_view Ch = vChars[i];
			if(Ch == " " || Ch == "·")
			{
				Out.append(Ch);
				continue;
			}
			const float Jitter = (detail::Hash01(Seed + static_cast<uint32_t>(i) * 131u) - 0.5f) * 0.24f;
			const float Pos = Len > 1 ? static_cast<float>(i) / static_cast<float>(Len - 1) : 0.0f;
			const float AppearAt = std::max(0.0f, Pos * 0.42f + Jitter * 0.5f);
			const float LockAt = std::min(1.0f, 0.36f + Pos * 0.58f + Jitter * 0.4f);
			if(P < AppearAt)
				Out.append(detail::PickScrambleGlyph(Ch, Seed + static_cast<uint32_t>(i) * 37u + Tick * 97u));
			else if(P < LockAt)
				Out.append(detail::PickScrambleGlyph(Ch, Seed + static_cast<uint32_t>(i) * 53u + Tick * 149u));
			else
				Out.append(Ch);
		}
		return Out;
	}

	// UTF-8 安全的随机字符消散动效（用于本服最高金色 Congratulations! 在达到卡片高度时消失）。
	inline std::string ScrambleOut(std::string_view Text, float Progress, uint32_t Seed, double NowSeconds)
	{
		const float P = std::clamp(Progress, 0.0f, 1.0f);
		if(P <= 0.0f)
			return std::string(Text);
		if(P >= 1.0f || Text.empty())
			return {};
		const auto vChars = detail::SplitUtf8Codepoints(Text);
		const size_t Len = vChars.size();
		const uint32_t Tick = static_cast<uint32_t>(std::max(0.0, NowSeconds) * 30.0);
		std::string Out;
		Out.reserve(Text.size() + 16);
		for(size_t i = 0; i < Len; ++i)
		{
			const std::string_view Ch = vChars[i];
			if(Ch == " ")
			{
				Out.push_back(' ');
				continue;
			}
			const float Order = detail::Hash01(Seed + static_cast<uint32_t>(i) * 211u);
			const float ScrambleAt = Order * 0.42f;
			const float VanishAt = ScrambleAt + 0.36f + detail::Hash01(Seed + static_cast<uint32_t>(i) * 73u) * 0.20f;
			if(P < ScrambleAt)
				Out.append(Ch);
			else if(P < VanishAt)
				Out.append(detail::PickScrambleGlyph(Ch, Seed + static_cast<uint32_t>(i) * 89u + Tick * 137u));
			else
				Out.push_back(' ');
		}
		return Out;
	}

	// 高数位慢、低数位快 + 提前预留增/减位数 + 最低位锁定后逐位进位/退位至最高位。
	struct SOdometerColumn
	{
		int m_Place = 0;
		int8_t m_FromDigit = -1;
		int8_t m_ToDigit = -1;
		float m_Start = 0.0f;
		float m_End = 0.0f;
		std::array<int8_t, 24> m_aSeq{};
		int m_SeqLen = 0;
	};

	struct SOdometerPlan
	{
		static constexpr int MAX_DIGITS = 20;
		std::array<SOdometerColumn, MAX_DIGITS> m_aColumns{};
		int m_MaxDigits = 0;
		int m_FromLen = 0;
		int m_ToLen = 0;
		int m_Dir = 1;
		float m_TotalDuration = 0.0f;
	};

	inline SOdometerPlan BuildOdometerPlan(int64_t FromValue, int64_t ToValue)
	{
		SOdometerPlan Plan;
		const int64_t AVal = std::max<int64_t>(0, FromValue);
		const int64_t BVal = std::max<int64_t>(0, ToValue);
		const std::string AStr = std::to_string(AVal);
		const std::string BStr = std::to_string(BVal);
		Plan.m_FromLen = std::min(static_cast<int>(AStr.size()), SOdometerPlan::MAX_DIGITS);
		Plan.m_ToLen = std::min(static_cast<int>(BStr.size()), SOdometerPlan::MAX_DIGITS);
		Plan.m_MaxDigits = std::max(Plan.m_FromLen, Plan.m_ToLen);
		Plan.m_Dir = BVal >= AVal ? 1 : -1;

		std::array<int8_t, SOdometerPlan::MAX_DIGITS> aFrom{};
		std::array<int8_t, SOdometerPlan::MAX_DIGITS> aTo{};
		aFrom.fill(-1);
		aTo.fill(-1);
		for(int p = 0; p < Plan.m_MaxDigits; ++p)
		{
			if(p < Plan.m_FromLen)
				aFrom[p] = static_cast<int8_t>(AStr[Plan.m_FromLen - 1 - p] - '0');
			if(p < Plan.m_ToLen)
				aTo[p] = static_cast<int8_t>(BStr[Plan.m_ToLen - 1 - p] - '0');
		}

		int HighestChanged = -1;
		for(int p = Plan.m_MaxDigits - 1; p >= 0; --p)
		{
			if(aFrom[p] != aTo[p])
			{
				HighestChanged = p;
				break;
			}
		}

		float CursorEnd = 0.0f;
		for(int p = 0; p < Plan.m_MaxDigits; ++p)
		{
			SOdometerColumn &Col = Plan.m_aColumns[p];
			Col.m_Place = p;
			Col.m_FromDigit = aFrom[p];
			Col.m_ToDigit = aTo[p];
			Col.m_aSeq[0] = aFrom[p];
			Col.m_SeqLen = 1;

			const bool NeedRoll = (p <= HighestChanged) && (aFrom[p] != aTo[p] || p == 0 || p < HighestChanged);
			if(!NeedRoll)
				continue;

			const float Dur = 0.26f + static_cast<float>(p) * 0.095f;
			Col.m_Start = p == 0 ? 0.0f : std::max(0.0f, CursorEnd - 0.045f);
			Col.m_End = Col.m_Start + Dur;
			CursorEnd = Col.m_End;

			if(aFrom[p] >= 0 && aTo[p] >= 0)
			{
				int Steps = Plan.m_Dir > 0 ? ((aTo[p] - aFrom[p] + 10) % 10) : ((aFrom[p] - aTo[p] + 10) % 10);
				if(p == 0)
				{
					if(Steps < 5)
						Steps += 10;
					if(Steps == 0)
						Steps = 10;
				}
				Steps = std::min(Steps, static_cast<int>(Col.m_aSeq.size()) - 1);
				Col.m_SeqLen = Steps + 1;
				for(int s = 0; s <= Steps; ++s)
				{
					Col.m_aSeq[s] = static_cast<int8_t>(((aFrom[p] + Plan.m_Dir * s) % 10 + 10) % 10);
				}
			}
			else if(aFrom[p] < 0 && aTo[p] >= 0)
			{
				if(aTo[p] > 1)
				{
					Col.m_aSeq[0] = -1;
					Col.m_aSeq[1] = 0;
					Col.m_aSeq[2] = aTo[p];
					Col.m_SeqLen = 3;
				}
				else
				{
					Col.m_aSeq[0] = -1;
					Col.m_aSeq[1] = aTo[p];
					Col.m_SeqLen = 2;
				}
			}
			else if(aFrom[p] >= 0 && aTo[p] < 0)
			{
				if(aFrom[p] > 1)
				{
					Col.m_aSeq[0] = aFrom[p];
					Col.m_aSeq[1] = 0;
					Col.m_aSeq[2] = -1;
					Col.m_SeqLen = 3;
				}
				else
				{
					Col.m_aSeq[0] = aFrom[p];
					Col.m_aSeq[1] = -1;
					Col.m_SeqLen = 2;
				}
			}
		}

		Plan.m_TotalDuration = CursorEnd;
		return Plan;
	}

	class CPresentation
	{
		static constexpr double NUMBER_DURATION = 0.55;
		static constexpr double INTRO_DURATION = 4.20;
		static constexpr float RANK_GAIN_DURATION = 0.75f;
		static constexpr double RANK_ROLL_START = 1.12;
		static constexpr double POINTS_ROLL_START_FIRST = 1.24;
		static constexpr double POINTS_ROLL_START_REPEAT = 1.52;

		struct SNumber
		{
			double m_From = 0.0;
			double m_Target = -1.0;
			double m_Start = 0.0;
			float m_ColorFrom = 0.0f;

			float ColorProgress(double Now) const
			{
				if(m_Target < 0.0)
					return 0.0f;
				const float T = static_cast<float>(std::clamp((Now - m_Start) / NUMBER_DURATION, 0.0, 1.0));
				return m_ColorFrom + (1.0f - m_ColorFrom) * T * T * (3.0f - 2.0f * T);
			}

			double Value(double Now) const
			{
				if(m_Target < 0.0)
					return 0.0;
				const double T = std::clamp((Now - m_Start) / NUMBER_DURATION, 0.0, 1.0);
				return m_From + (m_Target - m_From) * T * T * (3.0 - 2.0 * T);
			}
		};

		std::array<SNumber, static_cast<size_t>(ENumber::COUNT)> m_aNumbers{};
		uint64_t m_Id = 0;
		bool m_Valid = false;
		bool m_Started = false;
		bool m_Settled = false;
		bool m_MotionDisabled = false;
		double m_Start = 0.0;
		double m_Now = 0.0;
		std::optional<double> m_StarsStart;
		std::optional<double> m_RankGainStart;
		bool m_RankGainSettled = false;

		static constexpr double FieldStart(EField Field)
		{
			switch(Field)
			{
			case EField::MAP: return 0.14;
			case EField::MAPPER: return 0.22;
			case EField::TYPE: return 0.30;
			case EField::FINISHED_AT: return 0.36;
			case EField::COMPARISON: return 0.40;
			case EField::DIFFERENCE: return 0.46;
			case EField::LOCAL_RANK: return 0.44;
			case EField::CHINA_RANK: return 0.50;
			case EField::RANK: return 0.56;
			case EField::PLAYER: return 0.56;
			case EField::COMPLETION: return 0.60;
			case EField::POINTS: return 0.64;
			}
			return 0.64;
		}

		static constexpr double FieldDuration(EField Field)
		{
			return Field == EField::MAP ? 0.38 : 0.34;
		}

		static double NumberStart(ENumber Number)
		{
			constexpr std::array<double, static_cast<size_t>(ENumber::COUNT)> s_aStarts = {
				0.0, FieldStart(EField::DIFFERENCE), FieldStart(EField::LOCAL_RANK), FieldStart(EField::LOCAL_RANK),
				FieldStart(EField::CHINA_RANK), FieldStart(EField::RANK), FieldStart(EField::COMPLETION),
				FieldStart(EField::COMPLETION), FieldStart(EField::POINTS), FieldStart(EField::POINTS), FieldStart(EField::COMPLETION)};
			return s_aStarts[static_cast<size_t>(Number)];
		}

	public:
		void Update(uint64_t Id, double Now, bool FullyExpanded, int MotionLevel, const TNumberTargets &Targets, int Stars = -1, bool RankGain = false, std::optional<int64_t> FirstFinishBasePoints = std::nullopt)
		{
			if(!m_Valid || m_Id != Id)
			{
				*this = {};
				m_Id = Id;
				m_Valid = true;
			}
			m_Now = std::max(Now, m_Now);
			if(MotionLevel <= 0)
				m_MotionDisabled = true;
			if(!m_Started && (FullyExpanded || MotionLevel <= 0))
			{
				m_Start = m_Now;
				m_Started = true;
			}
			if(!m_Started)
				return;
			if(RankGain)
			{
				if(!m_RankGainStart)
					m_RankGainStart = std::max(m_Now, m_Start + FieldStart(EField::RANK));
				m_RankGainSettled = m_RankGainSettled || MotionLevel <= 0;
			}
			if(Stars >= 0)
			{
				if(MotionLevel <= 0)
					m_StarsStart = m_Now - 1.0;
				else if(!m_StarsStart)
					m_StarsStart = std::max(m_Now, m_Start + FieldStart(EField::TYPE) + 0.08);
			}
			m_Settled = m_Settled || MotionLevel <= 0 || m_Now - m_Start >= INTRO_DURATION;
			for(size_t i = 0; i < m_aNumbers.size(); ++i)
			{
				SNumber &Number = m_aNumbers[i];
				if(Targets[i] < 0.0)
					continue;
				if(MotionLevel <= 0)
				{
					Number.m_From = Targets[i];
					Number.m_Target = Targets[i];
					Number.m_Start = m_Now - NUMBER_DURATION;
					Number.m_ColorFrom = 1.0f;
				}
				else if(Number.m_Target != Targets[i])
				{
					Number.m_From = Number.Value(m_Now);
					if(Number.m_Target < 0.0 && FirstFinishBasePoints)
					{
						if(i == static_cast<size_t>(ENumber::POINTS))
							Number.m_From = static_cast<double>(*FirstFinishBasePoints);
						else if(i == static_cast<size_t>(ENumber::GAIN))
							Number.m_From = Targets[i];
					}
					Number.m_ColorFrom = Number.ColorProgress(m_Now);
					Number.m_Target = Targets[i];
					Number.m_Start = m_Settled ? m_Now : std::max(m_Now, m_Start + NumberStart(static_cast<ENumber>(i)));
				}
			}
		}

		bool Started() const { return m_Started; }
		bool MotionDisabled() const { return m_MotionDisabled; }
		double Elapsed() const { return m_Started ? std::max(0.0, m_Now - m_Start) : 0.0; }
		double NowSeconds() const { return m_Now; }
		uint32_t ScrambleSeed() const { return static_cast<uint32_t>(m_Id * 2654435761u + 42u); }

		double Number(ENumber Number) const
		{
			return m_aNumbers[static_cast<size_t>(Number)].Value(m_Now);
		}

		float NumberColorProgress(ENumber Number) const
		{
			return m_aNumbers[static_cast<size_t>(Number)].ColorProgress(m_Now);
		}

		std::optional<float> RankGainTime() const
		{
			if(!m_RankGainStart)
				return std::nullopt;
			if(m_RankGainSettled)
				return RANK_GAIN_DURATION;
			if(m_Now < *m_RankGainStart)
				return std::nullopt;
			return std::min(static_cast<float>(m_Now - *m_RankGainStart), RANK_GAIN_DURATION);
		}

		float StarAppearance(int Index) const
		{
			if(!m_StarsStart)
				return 0.0f;
			const float T = std::clamp(static_cast<float>((m_Now - *m_StarsStart - 0.05 * Index) / 0.16), 0.0f, 1.0f);
			return T * T * (3.0f - 2.0f * T);
		}

		float FieldAlpha(EField Field) const
		{
			if(m_Settled || m_MotionDisabled)
				return 1.0f;
			if(!m_Started)
				return 0.0f;
			const float T = std::clamp(static_cast<float>((m_Now - m_Start - FieldStart(Field)) / FieldDuration(Field)), 0.0f, 1.0f);
			return T;
		}

		float RankValueReveal(EField Field) const
		{
			if(m_MotionDisabled)
				return 1.0f;
			ENumber Track;
			switch(Field)
			{
			case EField::LOCAL_RANK: Track = ENumber::LOCAL_RANK; break;
			case EField::CHINA_RANK: Track = ENumber::CHINA_RANK; break;
			case EField::RANK: Track = ENumber::RANK; break;
			default: return FieldAlpha(Field);
			}

			const SNumber &Number = m_aNumbers[static_cast<size_t>(Track)];
			if(Number.m_Target < 0.0)
				return 0.0f;
			return std::clamp(static_cast<float>((m_Now - Number.m_Start) / FieldDuration(Field)), 0.0f, 1.0f);
		}

		float TimeAppear() const
		{
			if(m_Settled || m_MotionDisabled)
				return 1.0f;
			if(!m_Started)
				return 0.0f;
			return detail::SmoothStep01(static_cast<float>((m_Now - m_Start) / 0.14));
		}

		float TimePlacement() const
		{
			if(m_Settled || m_MotionDisabled)
				return 1.0f;
			if(!m_Started)
				return 0.0f;
			return detail::EaseInOutCubic(static_cast<float>((m_Now - m_Start - 0.08) / 0.62));
		}

		float CoverAlpha() const
		{
			if(m_Settled || m_MotionDisabled)
				return 1.0f;
			if(!m_Started)
				return 0.0f;
			return detail::SmoothStep01(static_cast<float>((m_Now - m_Start) / 0.52));
		}

		float RankRollElapsed() const
		{
			if(m_MotionDisabled)
				return 100.0f;
			if(!m_Started)
				return -1.0f;
			return static_cast<float>((m_Now - m_Start) - RANK_ROLL_START);
		}

		double PointsRollStart(bool FirstFinish) const
		{
			return FirstFinish ? POINTS_ROLL_START_FIRST : POINTS_ROLL_START_REPEAT;
		}

		float PointsReserveProgress(bool FirstFinish) const
		{
			if(m_MotionDisabled)
				return 1.0f;
			if(!m_Started)
				return 0.0f;
			const double Start = PointsRollStart(FirstFinish) - 0.28;
			return detail::SmoothStep01(static_cast<float>((m_Now - m_Start - Start) / 0.24));
		}

		float PointsRollElapsed(bool FirstFinish) const
		{
			if(m_MotionDisabled)
				return 100.0f;
			if(!m_Started)
				return -1.0f;
			return static_cast<float>((m_Now - m_Start) - PointsRollStart(FirstFinish));
		}

		float PointsEnlargeClamp(float RollElapsed, float PlanTotalDur) const
		{
			if(m_MotionDisabled)
				return 1.0f;
			if(RollElapsed < PlanTotalDur)
				return 0.0f;
			return detail::SmoothStep01((RollElapsed - PlanTotalDur) / 0.38f);
		}

		float PointsEnlargeScale(float RollElapsed, float PlanTotalDur) const
		{
			if(m_MotionDisabled)
				return 1.0f;
			if(RollElapsed < PlanTotalDur)
				return 0.0f;
			return detail::EaseOutBackSoft((RollElapsed - PlanTotalDur) / 0.46f);
		}

		bool Complete() const { return m_Settled; }
	};
}

#endif
