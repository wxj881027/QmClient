#ifndef GAME_CLIENT_COMPONENT_DISPATCH_H
#define GAME_CLIENT_COMPONENT_DISPATCH_H

#include "component.h"

#include <bit>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <vector>

// 初始化时根据组件实际订阅的事件构建顺序表。编号与完整注册表、HUD 编辑器、耗时记录一致。
// 私有重写、重载或类型被擦除时保留虚调用，不能把未知回调误当成基类空操作。
class CComponentDispatch
{
public:
	enum class EStage
	{
		INHERIT,
		WORLD,
		SUBMIT_WORLD,
		BEGIN_HUD,
		HUD,
		MENUS,
		HUD_EDITOR,
		OVERLAY,
	};

	struct SRenderStep
	{
		size_t m_Index;
		CComponent *m_pComponent;
		const char *m_pGpuZone;
		const int *m_pEnabled;
		EStage m_Stage;

		bool Enabled() const { return !m_pEnabled || *m_pEnabled; }
	};

private:
	std::vector<CComponent *> m_vAll;
	std::vector<const char *> m_vNames;
	std::vector<SRenderStep> m_vRenders;
	class CReadyList
	{
		struct SBlock
		{
			uint64_t m_Ready = 0;
			uint64_t m_SessionOnly = 0;
			CCompletionMask m_Completed;
		};
		std::vector<std::unique_ptr<SBlock>> m_vBlocks;

	public:
		void Register(size_t Slot, CComponentActivity *pActivity, bool SessionOnly = false, CCompletionSignal *pSignal = nullptr)
		{
			const uint64_t Bit = uint64_t{1} << (Slot % 64);
			if(Slot % 64 == 0)
				m_vBlocks.emplace_back(std::make_unique<SBlock>());
			auto &Block = *m_vBlocks.back();
			if(SessionOnly)
				Block.m_SessionOnly |= Bit;
			if(pSignal)
				*pSignal = Block.m_Completed.Bind(Bit);
			if(pActivity)
				pActivity->Bind(Block.m_Ready, Bit);
			else
				Block.m_Ready |= Bit;
		}

		template<typename F>
		void Visit(const bool &InSession, F &&Callback) const
		{
			for(size_t Index = 0; Index < m_vBlocks.size(); ++Index)
			{
				const auto &Block = *m_vBlocks[Index];
				const uint64_t Completed = Block.m_Completed.Take();
				uint64_t Remaining = ~uint64_t{0};
				while(true)
				{
					// 同一轮可唤醒后面的组件，前面已访问的组件留到下一轮。回调可中途断线。
					const uint64_t Ready = Remaining & (Block.m_Ready | Completed) & (InSession ? ~uint64_t{0} : ~Block.m_SessionOnly);
					if(!Ready)
						break;
					const unsigned Bit = std::countr_zero(Ready);
					Remaining = (~uint64_t{1}) << Bit;
					Callback(Index * 64 + Bit);
				}
			}
		}
	};
	CReadyList m_RenderReady;
	CReadyList m_UpdateReady;
	bool m_InSession = false;
	EStage m_Stage = EStage::WORLD;
	std::vector<size_t> m_vUpdates;
	std::vector<size_t> m_vSnapshots;
	std::vector<CComponent *> m_vMessages;
	std::vector<CComponent *> m_vResets;
	std::vector<CComponent *> m_vStateChanges;
	std::vector<CComponent *> m_vShutdowns;
	std::vector<CComponent *> m_vReleases;
	std::vector<CComponent *> m_vResizes;
	std::vector<CComponent *> m_vConsoleInit;
	std::vector<CComponent *> m_vCursor;
	std::vector<CComponent *> m_vTouch;
	std::vector<IInput::CTouchFingerState> m_vTouchScratch;
	std::vector<CComponent *> m_vKeys;

	template<typename T>
	void AddInput(T *pComponent)
	{
		constexpr bool Erased = std::is_same_v<T, CComponent>;
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnCursorMove), decltype(&CComponent::OnCursorMove)>; })
			m_vCursor.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnTouchState), decltype(&CComponent::OnTouchState)>; })
			m_vTouch.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnInput), decltype(&CComponent::OnInput)>; })
			m_vKeys.push_back(pComponent);
	}

public:
	template<typename... T>
	void RegisterInput(T *...pComponents)
	{
		(AddInput(pComponents), ...);
	}

	template<typename T>
	void Register(T *pComponent, const char *pName, EStage Stage = EStage::INHERIT, const char *pGpuZone = "GpuZoneOther", const int *pEnabled = nullptr, bool SessionOnly = false)
	{
		const size_t Index = m_vAll.size();
		m_vAll.push_back(pComponent);
		m_vNames.push_back(pName);
		constexpr bool Erased = std::is_same_v<T, CComponent>;
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnRender), decltype(&CComponent::OnRender)>; })
		{
			CComponentActivity *pActivity = nullptr;
			if constexpr(std::is_base_of_v<COnDemandComponent, T>)
				pActivity = &pComponent->m_RenderActivity;
			m_RenderReady.Register(m_vRenders.size(), pActivity, SessionOnly);
			m_vRenders.push_back({Index, pComponent, pGpuZone, pEnabled, Stage == EStage::INHERIT ? m_Stage : Stage});
			if(Stage == EStage::BEGIN_HUD)
				m_Stage = EStage::HUD;
			else if(Stage == EStage::MENUS)
				m_Stage = EStage::OVERLAY;
		}
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnUpdate), decltype(&CComponent::OnUpdate)>; })
		{
			if constexpr(std::is_base_of_v<COnDemandUpdateComponent, T>)
				m_UpdateReady.Register(m_vUpdates.size(), &pComponent->m_UpdateActivity, false, &pComponent->m_UpdateSignal);
			else
				m_UpdateReady.Register(m_vUpdates.size(), nullptr);
			m_vUpdates.push_back(Index);
		}
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnNewSnapshot), decltype(&CComponent::OnNewSnapshot)>; })
			m_vSnapshots.push_back(Index);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnMessage), decltype(&CComponent::OnMessage)>; })
			m_vMessages.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnReset), decltype(&CComponent::OnReset)>; })
			m_vResets.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnStateChange), decltype(&CComponent::OnStateChange)>; })
			m_vStateChanges.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnShutdown), decltype(&CComponent::OnShutdown)>; })
			m_vShutdowns.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnRelease), decltype(&CComponent::OnRelease)>; })
			m_vReleases.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnWindowResize), decltype(&CComponent::OnWindowResize)>; })
			m_vResizes.push_back(pComponent);
		if constexpr(Erased || !requires { requires std::is_same_v<decltype(&T::OnConsoleInit), decltype(&CComponent::OnConsoleInit)>; })
			m_vConsoleInit.push_back(pComponent);
	}

	const auto &All() const { return m_vAll; }
	const auto &Names() const { return m_vNames; }
	template<typename T>
	void RegisterSession(T *pComponent, const char *pName, EStage Stage = EStage::INHERIT, const char *pGpuZone = "GpuZoneOther", const int *pEnabled = nullptr)
	{
		Register(pComponent, pName, Stage, pGpuZone, pEnabled, true);
	}

	void SetInSession(bool InSession) { m_InSession = InSession; }

	template<typename F>
	void VisitRenderSteps(F &&Visit) const
	{
		m_RenderReady.Visit(m_InSession, [&](size_t Slot) {
			const auto &Step = m_vRenders[Slot];
			if(Step.Enabled())
				Visit(Step);
		});
	}

	template<typename F>
	void VisitUpdates(F &&Visit) const
	{
		m_UpdateReady.Visit(true, [&](size_t Slot) { Visit(m_vUpdates[Slot]); });
	}

	void DispatchTouch(IInput &Input)
	{
		// 分发期间由局部变量持有副本。前面的组件可移除手指，重入时不会改写外层的列表。
		std::vector<IInput::CTouchFingerState> vRemaining;
		const auto &vCurrent = Input.TouchFingerStates();
		if(!vCurrent.empty())
		{
			vRemaining.swap(m_vTouchScratch);
			vRemaining.assign(vCurrent.begin(), vCurrent.end());
		}
		// 空列表也要分发，用于结束手势和释放按键。沿用每次消费后立即清除设备增量的时序。
		for(auto *pComponent : m_vTouch)
		{
			if(pComponent->OnTouchState(vRemaining))
				Input.ClearTouchDeltas();
		}
		if(vRemaining.capacity() > m_vTouchScratch.capacity())
		{
			vRemaining.clear();
			vRemaining.swap(m_vTouchScratch);
		}
	}

	const auto &Snapshots() const { return m_vSnapshots; }
	const auto &Messages() const { return m_vMessages; }
	const auto &Resets() const { return m_vResets; }
	const auto &StateChanges() const { return m_vStateChanges; }
	const auto &Shutdowns() const { return m_vShutdowns; }
	const auto &Releases() const { return m_vReleases; }
	const auto &Resizes() const { return m_vResizes; }
	const auto &ConsoleInit() const { return m_vConsoleInit; }
	const auto &Cursor() const { return m_vCursor; }
	const auto &Keys() const { return m_vKeys; }
};

#endif
