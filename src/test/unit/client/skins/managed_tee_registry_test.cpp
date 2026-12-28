#include <game/client/managed_tee_registry.h>

#include <gtest/gtest.h>

namespace
{
	using TInfo = std::shared_ptr<CManagedTeeRenderInfo>;

	TInfo Tee(const char *pName, unsigned Flags = CSkinDescriptor::FLAG_SIX)
	{
		CSkinDescriptor Descriptor;
		str_copy(Descriptor.m_aSkinName, pName);
		Descriptor.m_Flags = Flags;
		return std::make_shared<CManagedTeeRenderInfo>(CTeeRenderInfo{}, Descriptor);
	}

	TEST(ManagedTeeRegistry, LastOwnerReleasesImmediately)
	{
		CManagedTeeRegistry Registry;
		auto pInfo = Tee("blue");
		std::weak_ptr<CManagedTeeRenderInfo> pWeak = pInfo;
		Registry.Add(pInfo);
		pInfo.reset();
		EXPECT_TRUE(pWeak.expired());
		Registry.Visit([](const auto &) { FAIL() << "已销毁的对象不应收到通知"; });
	}

	TEST(ManagedTeeRegistry, PrefixedAndBaseNamesKeepRegistrationOrder)
	{
		for(int Padding : {0, 40})
		{
			CManagedTeeRegistry Registry;
			std::vector<TInfo> vpAll{Tee("blue"), Tee("SANTA_Blue"), Tee("Blue", CSkinDescriptor::FLAG_SEVEN),
				Tee("bleu"), Tee("BLue", CSkinDescriptor::FLAG_SIX | CSkinDescriptor::FLAG_SEVEN)};
			for(int i = 0; i < Padding; ++i)
				vpAll.push_back(Tee("unrelated"));
			for(const auto &pInfo : vpAll)
				Registry.Add(pInfo);

			std::vector<TInfo> vpFound;
			const auto Collect = [&](const auto &pInfo) { vpFound.push_back(pInfo); };
			Registry.VisitName("santa_blue", "blue", Collect);
			EXPECT_EQ(vpFound, (std::vector<TInfo>{vpAll[0], vpAll[1], vpAll[4]}));
			vpFound.clear();
			vpAll[0].reset();
			Registry.VisitName("BLUE", "Blue", Collect);
			EXPECT_EQ(vpFound, (std::vector<TInfo>{vpAll[4]}));
			vpFound.clear();
			auto pNew = Tee("blue");
			Registry.Add(pNew);
			Registry.VisitName("blue", nullptr, Collect);
			EXPECT_EQ(vpFound, (std::vector<TInfo>{vpAll[4], pNew}));
		}
	}

	TEST(ManagedTeeRegistry, RebindingChangesResidencyAndNotifiesOnlyTheNewName)
	{
		CManagedTeeRegistry Registry;
		std::vector<TInfo> vpAll;
		for(int i = 0; i < 20; ++i)
		{
			vpAll.push_back(Tee(i == 0 ? "blue" : ""));
			Registry.Add(vpAll.back());
		}
		auto pInfo = vpAll.front();
		pInfo->SetDescriptorRenderInfoReady(true);
		int Count = 0;
		const auto OnName = [&](const auto &) { ++Count; };
		Registry.VisitName("blue", nullptr, OnName);
		EXPECT_EQ(Count, 1);
		EXPECT_FALSE(Registry.Rebind(*pInfo, pInfo->SkinDescriptor()));
		EXPECT_TRUE(pInfo->DescriptorRenderInfoReady());
		EXPECT_TRUE(Registry.Rebind(*pInfo, Tee("red")->SkinDescriptor()));
		EXPECT_FALSE(pInfo->DescriptorRenderInfoReady());
		Registry.VisitName("blue", nullptr, OnName);
		EXPECT_EQ(Count, 1);
		Registry.VisitName("red", nullptr, OnName);
		EXPECT_EQ(Count, 2);

		int Resident = 0;
		Registry.VisitUsedNames([&](const char *pName) {
			++Resident;
			EXPECT_STREQ(pName, "red");
		});
		EXPECT_EQ(Resident, 1);
		EXPECT_TRUE(Registry.Rebind(*pInfo, Tee("red", CSkinDescriptor::FLAG_SEVEN)->SkinDescriptor()));
		Registry.VisitUsedNames([](const char *) { FAIL(); });
		Registry.VisitName("red", nullptr, OnName);
		EXPECT_EQ(Count, 2);
	}

	TEST(ManagedTeeRegistry, NestedEventsSeeNewOwnersAndSkipReleasedOnes)
	{
		CManagedTeeRegistry Registry;
		std::vector<TInfo> vpAll;
		for(int i = 0; i < 20; ++i)
		{
			vpAll.push_back(Tee(i < 3 ? "blue" : "grey"));
			Registry.Add(vpAll.back());
		}
		int Outer = 0;
		int Nested = 0;
		Registry.VisitName("blue", nullptr, [&](const auto &pInfo) {
			++Outer;
			if(pInfo != vpAll[0])
				return;
			vpAll[1].reset();
			for(int i = 0; i < 64; ++i)
			{
				vpAll.push_back(Tee("blue"));
				Registry.Add(vpAll.back());
			}
			Registry.VisitName("blue", nullptr, [&](const auto &) { ++Nested; });
		});
		EXPECT_EQ(Outer, 2);
		EXPECT_EQ(Nested, 66);
		int All = 0;
		Registry.Visit([&](const auto &) { ++All; });
		EXPECT_EQ(All, 83);
	}
}
