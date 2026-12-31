#include <game/client/component_dispatch.h>

#include <test/support/qm_ui_test_input.h>

#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <utility>
#include <vector>

namespace
{
	class CTouchLayer final : public CComponent
	{
	public:
		std::function<bool(std::vector<IInput::CTouchFingerState> &)> m_OnTouch;
		int Sizeof() const override { return sizeof(*this); }
		bool OnTouchState(std::vector<IInput::CTouchFingerState> &vStates) override { return m_OnTouch(vStates); }
	};

	class CLayer final : public COnDemandComponent
	{
	public:
		int Sizeof() const override { return sizeof(*this); }
		void OnRender() override {}
		void OnUpdate() override {}
		void Show(bool Active = true) { SetRenderActive(Active); }
	};
}

TEST(ComponentDispatch, TouchConsumptionKeepsOrderAndClearsDeviceDeltasImmediately)
{
	class CTouchInput final : public qm_ui_test::CTestInput
	{
	public:
		int m_Cleared = 0;
		void ClearTouchDeltas() override
		{
			++m_Cleared;
			auto vStates = TouchFingerStates();
			for(auto &State : vStates)
				State.m_Delta = vec2(0, 0);
			SetTouchFingers(std::move(vStates));
		}
	};
	CTouchInput Input;
	IInput::CTouchFingerState A{}, B{};
	A.m_Position = vec2(0.25f, 0.5f);
	B.m_Position = vec2(0.75f, 0.5f);
	B.m_Delta = vec2(0.125f, 0.0f);
	Input.SetTouchFingers({A, B});

	CComponentDispatch Dispatch;
	CTouchLayer First, Second;
	Dispatch.RegisterInput(&First, &Second);
	std::vector<size_t> vSeen;
	First.m_OnTouch = [&](auto &vStates) {
		vSeen.push_back(vStates.size());
		if(vStates.empty())
			return false;
		EXPECT_EQ(vStates.front().m_Position, A.m_Position);
		vStates.erase(vStates.begin());
		return true;
	};
	Second.m_OnTouch = [&](auto &vStates) {
		vSeen.push_back(vStates.size());
		if(vStates.empty())
			return false;
		EXPECT_EQ(Input.m_Cleared, 1);
		EXPECT_EQ(Input.TouchFingerStates().size(), 2u);
		if(!Input.TouchFingerStates().empty())
			EXPECT_EQ(Input.TouchFingerStates().back().m_Delta, vec2(0, 0));
		EXPECT_EQ(vStates.front().m_Position, B.m_Position);
		EXPECT_EQ(vStates.front().m_Delta, B.m_Delta);
		vStates.clear();
		return true;
	};
	Dispatch.DispatchTouch(Input);
	EXPECT_EQ(Input.m_Cleared, 2);
	Input.SetTouchFingers({});
	Dispatch.DispatchTouch(Input);
	EXPECT_EQ(Input.m_Cleared, 2);
	EXPECT_EQ(vSeen, (std::vector<size_t>{2, 1, 0, 0}));
}

TEST(ComponentDispatch, NestedTouchDispatchRetainsOuterFingersAndResetsForNextFrame)
{
	qm_ui_test::CTestInput Outer, Inner;
	IInput::CTouchFingerState A{}, B{};
	A.m_Position = vec2(0.25f, 0.5f);
	B.m_Position = vec2(0.75f, 0.5f);
	Outer.SetTouchFingers({A, B});
	Inner.SetTouchFingers({B});
	CComponentDispatch Dispatch;
	CTouchLayer First, Second;
	Dispatch.RegisterInput(&First, &Second);
	std::vector<vec2> vSeen;
	bool Nested = false;
	First.m_OnTouch = [&](auto &vStates) {
		if(!Nested)
		{
			Nested = true;
			Dispatch.DispatchTouch(Inner);
			Nested = false;
			EXPECT_EQ(vStates.size(), 2u);
		}
		return false;
	};
	Second.m_OnTouch = [&](auto &vStates) {
		if(!vStates.empty())
			vSeen.push_back(vStates.front().m_Position);
		vStates.clear();
		return false;
	};
	Dispatch.DispatchTouch(Outer);
	Dispatch.DispatchTouch(Outer);
	EXPECT_EQ(vSeen, (std::vector<vec2>{B.m_Position, A.m_Position, B.m_Position, A.m_Position}));
}

TEST(ComponentDispatch, WakingAndHidingLaterLayersIsVisibleInTheSamePass)
{
	CComponentDispatch Dispatch;
	std::array<CLayer, 67> aLayers;
	aLayers[0].Show();
	aLayers[1].Show();
	for(auto &Layer : aLayers)
		Dispatch.Register(&Layer, "layer");
	std::vector<size_t> vSeen;
	Dispatch.VisitRenderSteps([&](const auto &Step) {
		vSeen.push_back(Step.m_Index);
		if(Step.m_Index == 0)
		{
			aLayers[0].Show(false);
			aLayers[1].Show(false);
			aLayers[63].Show();
		}
		else if(Step.m_Index == 63)
		{
			aLayers[1].Show();
			aLayers[64].Show();
			aLayers[66].Show();
		}
	});
	EXPECT_EQ(vSeen, (std::vector<size_t>{0, 63, 64, 66}));
	vSeen.clear();
	Dispatch.VisitRenderSteps([&](const auto &Step) { vSeen.push_back(Step.m_Index); });
	EXPECT_EQ(vSeen, (std::vector<size_t>{1, 63, 64, 66}));
	size_t Updates = 0;
	Dispatch.VisitUpdates([&](size_t Id) { EXPECT_EQ(Id, Updates++); });
	EXPECT_EQ(Updates, aLayers.size());
	EXPECT_TRUE(Dispatch.Snapshots().empty());
	EXPECT_TRUE(Dispatch.Messages().empty());
}

TEST(ComponentDispatch, LeavingGameDisablesOnlySessionLayersDuringTheCurrentPass)
{
	CComponentDispatch Dispatch;
	CLayer Scene, World, Overlay;
	Dispatch.RegisterSession(&Scene, "scene");
	Dispatch.RegisterSession(&World, "world");
	Dispatch.Register(&Overlay, "overlay");
	Scene.Show();
	World.Show();
	Overlay.Show();
	Dispatch.SetInSession(true);
	std::vector<size_t> vSeen;
	Dispatch.VisitRenderSteps([&](const auto &Step) {
		vSeen.push_back(Step.m_Index);
		Dispatch.SetInSession(false);
	});
	EXPECT_EQ(vSeen, (std::vector<size_t>{0, 2}));
	vSeen.clear();
	Dispatch.VisitRenderSteps([&](const auto &Step) { vSeen.push_back(Step.m_Index); });
	EXPECT_EQ(vSeen, (std::vector<size_t>{2}));
}

TEST(ComponentDispatch, DormantUpdatesCanBeRequestedBeforeRegistrationOrByAnEarlierTask)
{
	class CService final : public COnDemandUpdateComponent
	{
	public:
		int Sizeof() const override { return sizeof(*this); }
		void OnUpdate() override { SetUpdateActive(false); }
		void Request() { SetUpdateActive(true); }
	};
	CComponentDispatch Dispatch;
	CService First, Idle, Last;
	First.Request();
	Dispatch.Register(&First, "first");
	Dispatch.Register(&Idle, "idle");
	Dispatch.Register(&Last, "last");
	std::vector<size_t> vSeen;
	Dispatch.VisitUpdates([&](size_t Id) {
		vSeen.push_back(Id);
		Dispatch.All()[Id]->OnUpdate();
		if(Id == 0)
			Last.Request();
	});
	EXPECT_EQ(vSeen, (std::vector<size_t>{0, 2}));
	Dispatch.VisitUpdates([](size_t) { FAIL(); });
}

TEST(ComponentDispatch, CompletionsWakeOnlyTheirOwnerOnceAcrossBlocks)
{
	class CService final : public COnDemandUpdateComponent
	{
	public:
		int Sizeof() const override { return sizeof(*this); }
		CCompletionSignal Start() const { return UpdateSignal(); }
		void OnUpdate() override {}
	};

	CCompletionSignal Late;
	{
		std::array<CService, 67> aServices;
		CComponentDispatch Dispatch;
		for(auto &Service : aServices)
			Dispatch.Register(&Service, "service");
		Late = aServices[63].Start();
		aServices[65].Start().Post();
		Late.Post();
		Late.Post();
		aServices[0].RequestUpdate();
		std::vector<size_t> vSeen;
		Dispatch.VisitUpdates([&](size_t Id) {
			vSeen.push_back(Id);
			if(Id == 63)
				Late.Post();
		});
		EXPECT_EQ(vSeen, (std::vector<size_t>{0, 63, 65}));
		vSeen.clear();
		Dispatch.VisitUpdates([&](size_t Id) { vSeen.push_back(Id); });
		EXPECT_EQ(vSeen, (std::vector<size_t>{0, 63}));
	}
	// 旧组件销毁后到达的结果不能唤醒同位置重建的组件。
	std::array<CService, 64> aReplacement;
	CComponentDispatch Replacement;
	for(auto &Service : aReplacement)
		Replacement.Register(&Service, "new");
	Late.Post();
	Replacement.VisitUpdates([](size_t) { FAIL(); });
}
