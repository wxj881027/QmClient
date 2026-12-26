#include <engine/client/qm_font_face_registry.h>

#include <gtest/gtest.h>

#include <new>

TEST(QmFontFamilyList, AppendedFacesKeepTheFirstSpellingAndRegistrationOrder)
{
	FT_FaceRec aFaces[6]{};
	std::vector<FT_Face> vFaces{&aFaces[0], &aFaces[1]};
	CQmFontFamilyList List;
	const char *apNames[] = {"Zed-Sans", "Alpha", "zed sans", "Phosphor Icons", nullptr, "宋体"};
	int Reads = 0;
	const auto Family = [&](FT_Face Face) {
		++Reads;
		return apNames[Face - aFaces];
	};
	List.Append(vFaces, Family);
	EXPECT_EQ(List.Names(), (std::vector<std::string>{"Zed Sans", "Alpha"}));
	vFaces.insert(vFaces.end(), {&aFaces[2], &aFaces[3], &aFaces[4], &aFaces[5]});
	List.Append(vFaces, Family);
	List.Append(vFaces, Family);
	EXPECT_EQ(Reads, 6);
	EXPECT_EQ(List.Names(), (std::vector<std::string>{"Zed Sans", "Alpha", "宋体"}));
	List.Clear();
	vFaces = {&aFaces[2], &aFaces[0]};
	List.Append(vFaces, Family);
	EXPECT_EQ(List.Names(), (std::vector<std::string>{"zed sans"}));
}

TEST(QmFontFamilyList, InterruptedBatchCanBeRetriedWithoutPublishingHalfACollection)
{
	FT_FaceRec aFaces[3]{};
	std::vector<FT_Face> vFaces{&aFaces[0]};
	CQmFontFamilyList List;
	List.Append(vFaces, [](FT_Face) { return "Existing"; });
	vFaces.insert(vFaces.end(), {&aFaces[1], &aFaces[2]});
	EXPECT_THROW(List.Append(vFaces, [&](FT_Face Face) {
		if(Face == &aFaces[2])
			throw std::bad_alloc();
		return "First";
	}), std::bad_alloc);
	EXPECT_EQ(List.Names(), (std::vector<std::string>{"Existing"}));
	List.Append(vFaces, [&](FT_Face Face) { return Face == &aFaces[1] ? "First" : "Second"; });
	EXPECT_EQ(List.Names(), (std::vector<std::string>{"Existing", "First", "Second"}));
}

TEST(QmFontFaceRegistry, PublishesNamesAndPreviewFlagsWithEveryFace)
{
	FT_FaceRec aFaces[2]{};
	CQmFontFaceRegistry Registry;
	Registry.AddCollection({&aFaces[0], &aFaces[1]}, true, [&](FT_Face Face) {
		SQmFontFaceNames Names;
		Names.m_Family = "Preview family";
		Names.m_Style = Face == &aFaces[0] ? "Regular" : "Bold";
		return Names;
	});
	EXPECT_EQ(Registry.Faces(), (std::vector<FT_Face>{&aFaces[0], &aFaces[1]}));
	ASSERT_EQ(Registry.Names().size(), 2u);
	EXPECT_EQ(Registry.Names().at(&aFaces[0]).m_Style, "Regular");
	EXPECT_EQ(Registry.Names().at(&aFaces[1]).m_Style, "Bold");
	EXPECT_TRUE(Registry.IsPreview(&aFaces[0]));
	EXPECT_TRUE(Registry.IsPreview(&aFaces[1]));
}

TEST(QmFontFaceRegistry, NameAllocationFailureRollsBackOnlyTheNewCollection)
{
	FT_FaceRec aFaces[3]{};
	CQmFontFaceRegistry Registry;
	Registry.AddCollection({&aFaces[0]}, true, [](FT_Face) {
		SQmFontFaceNames Names;
		Names.m_Family = "Existing family";
		return Names;
	});
	int NameCalls = 0;
	EXPECT_THROW(Registry.AddCollection({&aFaces[1], &aFaces[2]}, true, [&](FT_Face) {
		if(++NameCalls == 2)
			throw std::bad_alloc();
		return SQmFontFaceNames{};
	}),
		std::bad_alloc);
	EXPECT_EQ(NameCalls, 2);
	EXPECT_EQ(Registry.Faces(), (std::vector<FT_Face>{&aFaces[0]}));
	ASSERT_EQ(Registry.Names().size(), 1u);
	EXPECT_EQ(Registry.Names().at(&aFaces[0]).m_Family, "Existing family");
	EXPECT_TRUE(Registry.IsPreview(&aFaces[0]));
	EXPECT_FALSE(Registry.IsPreview(&aFaces[1]));
	EXPECT_FALSE(Registry.IsPreview(&aFaces[2]));
}

TEST(QmFontFaceRegistry, FailedCollectionCanBeRetriedWithoutMissingNames)
{
	FT_FaceRec aFaces[2]{};
	CQmFontFaceRegistry Registry;
	int NameCalls = 0;
	const auto Names = [&](FT_Face) {
		if(++NameCalls == 2)
			throw std::bad_alloc();
		return SQmFontFaceNames{};
	};
	EXPECT_THROW(Registry.AddCollection({&aFaces[0], &aFaces[1]}, false, Names), std::bad_alloc);
	EXPECT_NO_THROW(Registry.AddCollection({&aFaces[0], &aFaces[1]}, false, Names));
	EXPECT_EQ(NameCalls, 4);
	EXPECT_EQ(Registry.Faces(), (std::vector<FT_Face>{&aFaces[0], &aFaces[1]}));
	EXPECT_EQ(Registry.Names().size(), 2u);
	EXPECT_FALSE(Registry.IsPreview(&aFaces[0]));
}

TEST(QmFontFaceRegistry, RepeatedAndNullFacesDoNotChangeExistingClassification)
{
	FT_FaceRec Face{};
	CQmFontFaceRegistry Registry;
	int NameCalls = 0;
	const auto Names = [&](FT_Face) {
		++NameCalls;
		SQmFontFaceNames Result;
		Result.m_Family = "Installed family";
		return Result;
	};
	Registry.AddCollection({&Face}, false, Names);
	Registry.AddCollection({nullptr, &Face, &Face}, true, Names);
	EXPECT_EQ(NameCalls, 1);
	EXPECT_EQ(Registry.Faces(), (std::vector<FT_Face>{&Face}));
	EXPECT_EQ(Registry.Names().at(&Face).m_Family, "Installed family");
	EXPECT_FALSE(Registry.IsPreview(&Face));
}
