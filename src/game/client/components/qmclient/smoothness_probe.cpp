#include "smoothness_probe.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/qpi_samples.h>

#include <SDL3/SDL_timer.h>

#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>

namespace qm_smoothness
{
	namespace
	{
		struct STee
		{
			int m_Id = -1;
			int m_Path = 0;
			vec2 m_Pos = vec2(0, 0);
			vec2 m_Vel = vec2(0, 0);
			bool m_Ground = false;
			int m_Hooked = -1;
			int m_Attack = -1;
			bool m_Frozen = false;
			float m_Phase = -1.0f;
			float m_HammerPhase = -1.0f;
		};

		struct SHook
		{
			int m_Owner = -1;
			vec2 m_Origin = vec2(0, 0);
			vec2 m_Tip = vec2(0, 0);
		};

		struct SFiltered
		{
			EFilter m_Filter = EFilter::NONE;
			vec2 m_Phases = vec2(0, 0);
			vec2 m_Input = vec2(0, 0);
		};

		struct SFrame
		{
			uint64_t m_Frame;
			int64_t m_RenderNs;
			int64_t m_RenderRealNs;
			uint64_t m_RenderCounter;
			int64_t m_SwapNs;
			SPresent m_Present;
			int m_State;
			bool m_Focused;
			bool m_Motion;
			bool m_Input;
			int m_Dummy;
			int m_GameTick;
			int m_PrevGameTick;
			int m_PredTick;
			float m_Intra;
			float m_PredIntra;
			float m_SincePrev;
			float m_FrameTime;
			vec2 m_Center = vec2(0, 0);
			vec2 m_Origin = vec2(0, 0);
			vec2 m_Scale = vec2(0, 0);
			STee m_Local;
			STee m_Other;
			SFiltered m_OtherFilter;
			SHook m_LocalHook;
			SHook m_OtherHook;
			int m_Direction;
			int64_t m_KeyNs;
			int64_t m_MouseNs;
			float m_Lead = -1.0f;
			int m_HookState = -1;
			std::array<int64_t, SLoop::COUNT> m_aSteps{};
			CQpiSamples::SError m_aChecks[3];
			int8_t m_ActionChanged = -1;
		};

		constexpr size_t FRAME_CAPACITY = 131072;
		struct CFrames : CRing<SFrame, FRAME_CAPACITY>
		{
			CQpiSamples m_Prediction;
			// 场景先取样，随后绘制时才知道探针选中了哪位玩家。旧帧的滤波状态不能沿用。
			std::array<SFiltered, MAX_CLIENTS> m_aFilters{};
			std::array<uint64_t, MAX_CLIENTS> m_aFilterFrames{};
			std::unique_ptr<CDeliveries<16384>> m_pDeliveries;
			std::unique_ptr<SGpuCompletion[]> m_pGpu;
		};
		std::unique_ptr<CFrames> s_pFrames;
		SFrame *s_pFrame = nullptr;
		uint64_t s_Frequency = 0;
	}

	void Begin(IClient &Client, IEngineGraphics &Graphics, int Dummy, bool Motion, int InputMode)
	{
		const bool Input = InputMode != 0;
		if(!s_pFrames)
		{
			s_pFrames = std::make_unique<CFrames>();
			s_Frequency = SDL_GetPerformanceFrequency();
			log_info("qm/probe", "physical=%dx%d refresh=%d counter_hz=%llu", Graphics.ScreenWidth(), Graphics.ScreenHeight(), Graphics.ScreenRefreshRate(), (unsigned long long)s_Frequency);
		}
		SFrame &Row = s_pFrames->Append();
		s_pFrame = &Row;
		Row.m_Frame = s_pFrames->Written();
		if(InputMode >= 2)
		{
			if(!s_pFrames->m_pGpu)
				s_pFrames->m_pGpu = std::make_unique<SGpuCompletion[]>(FRAME_CAPACITY);
			Row.m_Present.m_Gpu = {&s_pFrames->m_pGpu[(Row.m_Frame - 1) % FRAME_CAPACITY], Row.m_Frame};
		}
		if(Motion && !s_pFrames->m_pDeliveries)
			s_pFrames->m_pDeliveries = std::make_unique<CDeliveries<16384>>();
		Row.m_RenderNs = time_get();
		if(Motion && g_Loop.m_Start == Row.m_RenderNs)
			Row.m_aSteps = g_Loop.m_aElapsed;
		else
			Row.m_aSteps.fill(-1);
		Row.m_RenderRealNs = time_get_impl();
		Row.m_RenderCounter = SDL_GetPerformanceCounter();
		Row.m_State = Client.State();
		Row.m_Focused = Graphics.WindowActive() != 0;
		Row.m_Motion = Motion;
		Row.m_Input = Input;
		Row.m_Dummy = Dummy;
		Row.m_GameTick = Client.GameTick(Dummy);
		Row.m_PrevGameTick = Client.PrevGameTick(Dummy);
		Row.m_PredTick = Client.PredGameTick(Dummy);
		Row.m_Intra = Client.IntraGameTick(Dummy);
		Row.m_PredIntra = Client.PredIntraGameTick(Dummy);
		Row.m_SincePrev = Client.IntraGameTickSincePrev(Dummy);
		Row.m_FrameTime = Client.RenderFrameTime();
		if(!Input || !Row.m_Focused || Row.m_State != IClient::STATE_ONLINE)
			g_Input.Reset();
	}

	void InputSent(int Slot, int Tick, int64_t At, const CNetObj_PlayerInput &Input)
	{
		if(s_pFrames && s_pFrames->m_pDeliveries)
			s_pFrames->m_pDeliveries->Sent(Slot, Tick, At, Input.m_Direction, Input.m_Hook, Input.m_Jump, Input.m_Fire);
	}

	void InputFeedback(int Slot, int Tick, int64_t Sent, int64_t Received, int MarginMs, int LeftMs)
	{
		if(s_pFrames && s_pFrames->m_pDeliveries)
			s_pFrames->m_pDeliveries->Feedback(Slot, Tick, Sent, Received, MarginMs, LeftMs);
	}

	void HammerDrawn(int Id, bool Local, float Phase)
	{
		if(!s_pFrame)
			return;
		auto &Tee = Local ? s_pFrame->m_Local : s_pFrame->m_Other;
		if(Tee.m_Id == Id)
			Tee.m_HammerPhase = Phase;
	}

	void HookDrawn(int Id, bool Local, vec2 Origin, vec2 Tip)
	{
		if(!s_pFrame || !s_pFrame->m_Motion)
			return;
		// 钩头先于角色绘制。保留持钩者编号，避免把第一个可见钩头算给稍后入选的另一名玩家。
		auto &Hook = Local ? s_pFrame->m_LocalHook : s_pFrame->m_OtherHook;
		if(Hook.m_Owner < 0)
			Hook = {Id, Origin, Tip};
	}

	void ResetPrediction()
	{
		if(s_pFrames)
			s_pFrames->m_Prediction.Reset();
	}

	void Prediction(int Slot, int Id, int SnapshotTick, int Tick, float Lead, const CCharacter &Regular, const CCharacter *pAhead,
		uint64_t Revision, const CNetObj_PlayerInput &Input)
	{
		if(!s_pFrame || !s_pFrame->m_Motion || s_pFrame->m_Lead >= 0.0f)
			return;
		auto &Frame = *s_pFrame;
		auto &Trace = s_pFrames->m_Prediction;
		Trace.Bind(Slot, Id, SnapshotTick);
		Frame.m_Lead = Lead;
		Frame.m_HookState = (pAhead ? pAhead : &Regular)->Core()->m_HookState;
		if(Trace.Record(Tick, false, Frame.m_Frame, [&] { return SQpiOutcome::Predicted(Regular); }))
			Frame.m_aChecks[0].m_Distance = CQpiSamples::SResult::WAITING;
		if(pAhead && Tick < std::numeric_limits<int>::max() &&
			Trace.RecordPreview(Tick + 1, Frame.m_Frame, Revision, Input, [&] { return SQpiOutcome::Predicted(*pAhead); }))
		{
			Frame.m_aChecks[1].m_Distance = CQpiSamples::SResult::WAITING;
			Frame.m_aChecks[2].m_Distance = CQpiSamples::SResult::WAITING;
		}
	}

	void ConfirmPrediction(int Slot, int Id, int Tick, const SQpiOutcome &Actual)
	{
		if(!s_pFrames)
			return;
		s_pFrames->m_Prediction.Confirm(Slot, Id, Tick, Actual, [&](uint64_t Sequence, bool Ahead, CQpiSamples::SResult Result) {
			if(auto *pRow = s_pFrames->Find(Sequence))
			{
				pRow->m_aChecks[Ahead] = static_cast<const CQpiSamples::SError &>(Result);
				if(Ahead)
				{
					pRow->m_aChecks[2] = Result.m_LastPreview;
					pRow->m_ActionChanged = Result.m_ActionChanged;
				}
			}
		});
	}

	void FilterPosition(int Id, EFilter Filter, vec2 Phases, vec2 Input)
	{
		if(!s_pFrame || !s_pFrame->m_Motion || Id < 0 || Id >= MAX_CLIENTS)
			return;
		s_pFrames->m_aFilterFrames[Id] = s_pFrame->m_Frame;
		s_pFrames->m_aFilters[Id] = {Filter, Phases, Input};
	}

	void Camera(vec2 Center)
	{
		if(s_pFrame && s_pFrame->m_Motion)
			s_pFrame->m_Center = Center;
	}

	void Player(IGraphics &Graphics, int Id, bool Local, bool Predicted, bool Snapshot, vec2 Position, vec2 Velocity, bool Ground, const CNetObj_Character &Character, float Phase, bool Frozen)
	{
		if(!s_pFrame)
			return;
		SFrame &Row = *s_pFrame;
		if(Local)
		{
			// 隔离桌面的按键由回环测试服调度，绘制方向不依赖系统焦点。硬件延迟仍只采前台。
			Row.m_Direction = Character.m_Direction;
			if(Row.m_Input && Row.m_Focused && Row.m_State == IClient::STATE_ONLINE)
				Row.m_KeyNs = g_Input.DrawPlayer(Row.m_Dummy, Character.m_Direction, time_get_impl());
		}
		if(!Row.m_Motion || (!Local && Row.m_Other.m_Id >= 0 && (Row.m_Other.m_Path == 1 || !Snapshot)))
			return;
		const CScreenRect Screen = Graphics.GetScreen();
		if(!Screen.Inside(Position) || Screen.Width() <= 0 || Screen.Height() <= 0)
			return;
		Row.m_Origin = Screen.m_TopLeft;
		Row.m_Scale = vec2(Graphics.ScreenWidth() / Screen.Width(), Graphics.ScreenHeight() / Screen.Height());
		// 1 为快照插值，2 为预测，3 为其他路径（如旁观插值），空槽用 -1 标识。
		(Local ? Row.m_Local : Row.m_Other) = {Id, Snapshot ? 1 : Predicted ? 2 :
										      3,
			Position, Velocity, Ground, Character.m_HookedPlayer, Character.m_AttackTick, Frozen, Predicted ? Phase : -1.0f};
		if(!Local)
			Row.m_OtherFilter = Predicted && Id >= 0 && Id < MAX_CLIENTS && s_pFrames->m_aFilterFrames[Id] == Row.m_Frame ? s_pFrames->m_aFilters[Id] : SFiltered{};
	}

	void Cursor(int Dummy)
	{
		if(s_pFrame && s_pFrame->m_Input)
			s_pFrame->m_MouseNs = g_Input.DrawCursor(Dummy);
	}

	void ArmSwap()
	{
		g_pPresent = &s_pFrame->m_Present;
	}

	void End()
	{
		s_pFrame->m_SwapNs = time_get_impl();
		g_Input.Mouse(-1, 0);
		s_pFrame = nullptr;
		g_pPresent = nullptr;
	}

	void Flush()
	{
		// 此时图形线程已经退出。两个命令缓冲和帧尾缓冲只借用在途帧的固定槽位。
		if(!s_pFrames)
			return;
		const auto pFrames = std::move(s_pFrames);
		char aPath[128];
		str_format(aPath, sizeof(aPath), "tmp/qm_smoothness_%llu.csv", (unsigned long long)pFrames->At(0).m_RenderCounter);
		if(fs_makedir("tmp") < 0)
		{
			log_error("qm/probe", "Cannot create tmp/");
			return;
		}
		if(pFrames->m_pDeliveries && pFrames->m_pDeliveries->Size())
		{
			const auto &Packets = *pFrames->m_pDeliveries;
			char aPacketPath[128];
			str_format(aPacketPath, sizeof(aPacketPath), "tmp/qm_deliveries_%llu.csv", (unsigned long long)pFrames->At(0).m_RenderCounter);
			std::ofstream Network(aPacketPath);
			Network.imbue(std::locale::classic());
			Packets.WriteCsv(Network);
			Network.close();
			if(!Network)
				log_error("qm/probe", "Failed writing %s", aPacketPath);
		}
		std::ofstream File(aPath);
		File.imbue(std::locale::classic());
		File << std::setprecision(9)
		     << "frame,render_ns,render_real_ns,render_qpc,swap_ns,present_begin_qpc,present_end_qpc,present_ns,present_ok,counter_hz,state,focused,motion,input,dummy,"
			"game_tick,pred_tick,intra,pred_intra,intra_since_prev,render_frame_s,camera_x,camera_y,origin_x,origin_y,scale_x,scale_y,"
			"local_id,local_path,local_x,local_y,local_vx,local_vy,local_ground,other_id,other_path,other_x,other_y,other_vx,other_vy,other_ground,"
			"direction,key_ns,mouse_read_ns,qpi_lead_ticks,hook_state,"
			"regular_distance,regular_hook_error,regular_freeze_error,ahead_distance,ahead_hook_error,ahead_freeze_error,"
			"last_ahead_distance,last_ahead_hook_error,last_ahead_freeze_error,preview_action_changed,"
			"gpu_requested,gpu_submit_qpc,gpu_start_qpc,gpu_end_qpc,gpu_duration_ns,gpu_calibration_deviation_ns,"
			"hook_drawn,input_end_ns,pump_start_ns,pump_end_ns,game_update_end_ns,prediction_end_ns,update_end_ns,other_phase,"
			"local_hooked,local_attack,local_frozen,other_hooked,other_attack,other_frozen,local_phase,"
			"local_hook_owner,local_rope_x,local_rope_y,local_tip_x,local_tip_y,other_hook_owner,other_rope_x,other_rope_y,other_tip_x,other_tip_y,prev_game_tick,local_hammer_phase,other_hammer_phase,other_filter,other_phase_x,other_phase_y,other_unfiltered_x,other_unfiltered_y\n";
		for(size_t i = 0; i < pFrames->Size(); ++i)
		{
			const auto &R = pFrames->At(i);
			const auto &P = R.m_Present;
			File << R.m_Frame << ',' << R.m_RenderNs << ',' << R.m_RenderRealNs << ',' << R.m_RenderCounter << ',' << R.m_SwapNs << ','
			     << P.m_BeginCounter << ',' << P.m_EndCounter << ',' << P.m_ReturnNs << ',' << P.m_Success << ',' << s_Frequency << ','
			     << R.m_State << ',' << R.m_Focused << ',' << R.m_Motion << ',' << R.m_Input << ',' << R.m_Dummy << ','
			     << R.m_GameTick << ',' << R.m_PredTick << ',' << R.m_Intra << ',' << R.m_PredIntra << ',' << R.m_SincePrev << ',' << R.m_FrameTime << ','
			     << R.m_Center.x << ',' << R.m_Center.y << ',' << R.m_Origin.x << ',' << R.m_Origin.y << ',' << R.m_Scale.x << ',' << R.m_Scale.y;
			for(const STee *pTee : {&R.m_Local, &R.m_Other})
				File << ',' << pTee->m_Id << ',' << pTee->m_Path << ',' << pTee->m_Pos.x << ',' << pTee->m_Pos.y << ',' << pTee->m_Vel.x << ',' << pTee->m_Vel.y << ',' << pTee->m_Ground;
			File << ',' << R.m_Direction << ',' << R.m_KeyNs << ',' << R.m_MouseNs << ',' << R.m_Lead << ',' << R.m_HookState;
			for(const auto &Check : R.m_aChecks)
				File << ',' << Check.m_Distance << ',' << static_cast<int>(Check.m_HookError) << ',' << static_cast<int>(Check.m_FreezeError);
			const auto *pGpu = P.m_Gpu.m_pSlot;
			const SGpuCompletion Gpu = pGpu && pGpu->m_Sequence == R.m_Frame ? *pGpu : SGpuCompletion{};
			File << ',' << static_cast<int>(R.m_ActionChanged) << ',' << (pGpu != nullptr) << ',' << Gpu.m_Submit << ',' << Gpu.m_Start << ','
			     << Gpu.m_End << ',' << Gpu.m_DurationNs << ',' << Gpu.m_DeviationNs << ',' << (R.m_LocalHook.m_Owner >= 0);
			for(const int64_t Elapsed : R.m_aSteps)
				File << ',' << Elapsed;
			File << ',' << R.m_Other.m_Phase;
			for(const STee *pTee : {&R.m_Local, &R.m_Other})
				File << ',' << pTee->m_Hooked << ',' << pTee->m_Attack << ',' << pTee->m_Frozen;
			File << ',' << R.m_Local.m_Phase;
			for(const SHook *pHook : {&R.m_LocalHook, &R.m_OtherHook})
				File << ',' << pHook->m_Owner << ',' << pHook->m_Origin.x << ',' << pHook->m_Origin.y << ',' << pHook->m_Tip.x << ',' << pHook->m_Tip.y;
			File << ',' << R.m_PrevGameTick << ',' << R.m_Local.m_HammerPhase << ',' << R.m_Other.m_HammerPhase;
			const auto &Filter = R.m_OtherFilter;
			File << ',' << static_cast<int>(Filter.m_Filter) << ',' << Filter.m_Phases.x << ',' << Filter.m_Phases.y << ','
			     << Filter.m_Input.x << ',' << Filter.m_Input.y << '\n';
		}
		File.close();
		if(!File)
			log_error("qm/probe", "Failed writing %s", aPath);
		else
			log_info("qm/probe", "%s frames=%d overwritten=%llu", aPath, (int)pFrames->Size(), (unsigned long long)(pFrames->Written() - pFrames->Size()));
	}
}
