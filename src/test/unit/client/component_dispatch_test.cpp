#include <game/client/component_dispatch.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
	class CLayer final : public COnDemandComponent
	{
	public:
		int Sizeof() const override { return sizeof(*this); }
		void OnRender() override {}
		void OnUpdate() override {}
		void Show(bool Active = true) { SetRenderActive(Active); }
	};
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
