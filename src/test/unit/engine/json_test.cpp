// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <base/str.h>

#include <engine/shared/json.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <memory>
#include <string>

static void TestParseValidation(const char *pJson, bool ExpectedSuccess)
{
	json_value *pParsed = JsonParse(pJson, str_length(pJson));
	EXPECT_EQ(pParsed != nullptr, ExpectedSuccess) << "Expected parsing to " << (ExpectedSuccess ? "succeed" : "fail") << " for '" << pJson << "'";
	json_value_free(pParsed);

	json_settings Settings{};
	char aError[json_error_max] = {};
	pParsed = JsonParseEx(&Settings, pJson, str_length(pJson), aError);
	EXPECT_EQ(pParsed != nullptr, ExpectedSuccess);
	if(!ExpectedSuccess)
		EXPECT_STREQ(aError, "invalid utf-8 in string literal");
	json_value_free(pParsed);
}

TEST(Json, ParseValidation)
{
	TestParseValidation("\"a\"", true);
	TestParseValidation("\"\xff\"", false);
	TestParseValidation("[\"a\"]", true);
	TestParseValidation("[\"\xff\"]", false);
	TestParseValidation("[[[[[\"a\"]]]]]", true);
	TestParseValidation("[[[[[\"\xff\"]]]]]", false);
	TestParseValidation("{\"a\": \"b\"}", true);
	TestParseValidation("{\"\xff\": \"b\"}", false);
	TestParseValidation("{\"a\": \"\xff\"}", false);
	TestParseValidation("{\"\xff\": \"\xff\"}", false);
	TestParseValidation("{\"a\": {\"a\": \"b\"}}", true);
	TestParseValidation("{\"a\": {\"\xff\": \"b\"}}", false);
	TestParseValidation("{\"a\": {\"a\": \"\xff\"}}", false);
	TestParseValidation("{\"a\": [{\"a\": \"b\"}]}", true);
	TestParseValidation("{\"a\": [{\"a\": \"\xff\"}]}", false);
}

TEST(Json, ParseValidationChecksUtf8AfterDecodedNull)
{
	TestParseValidation(R"({"left\u0000right":"left\u0000right"})", true);
	TestParseValidation("\"left\\u0000\xff\"", false);
	TestParseValidation("{\"left\\u0000\xff\":0}", false);
}

TEST(Json, ParseRejectsRawNullWithinInput)
{
	const char aJson[] = "[0]\0 ";
	json_value *pParsed = JsonParse(aJson, sizeof(aJson) - 1);
	EXPECT_EQ(pParsed, nullptr);
	json_value_free(pParsed);

	json_settings Settings{};
	char aError[json_error_max] = {};
	pParsed = JsonParseEx(&Settings, aJson, sizeof(aJson) - 1, aError);
	EXPECT_EQ(pParsed, nullptr);
	EXPECT_STREQ(aError, "unexpected NUL in JSON input");
	json_value_free(pParsed);
}

TEST(Json, ParseExUsesCustomDeallocatorForInvalidUtf8)
{
	struct SAllocationCounts
	{
		int m_Allocated = 0;
		int m_Freed = 0;
	} Counts;
	json_settings Settings{};
	Settings.user_data = &Counts;
	Settings.mem_alloc = [](size_t Size, int Zero, void *pUser) {
		void *pMemory = Zero ? std::calloc(1, Size) : std::malloc(Size);
		if(pMemory)
			++static_cast<SAllocationCounts *>(pUser)->m_Allocated;
		return pMemory;
	};
	Settings.mem_free = [](void *pMemory, void *pUser) {
		if(pMemory)
			++static_cast<SAllocationCounts *>(pUser)->m_Freed;
		std::free(pMemory);
	};
	const char aJson[] = "\"\xff\"";
	json_value *pParsed = JsonParseEx(&Settings, aJson, sizeof(aJson) - 1, nullptr);
	EXPECT_EQ(pParsed, nullptr);
	json_value_free_ex(&Settings, pParsed);
	EXPECT_GT(Counts.m_Allocated, 0);
	EXPECT_EQ(Counts.m_Freed, Counts.m_Allocated);
}

TEST(Json, ObjectLookupUsesFullMemberName)
{
	const char aJson[] = R"({"label\u0000suffix":1,"label":2})";
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParse(aJson, sizeof(aJson) - 1), json_value_free);
	ASSERT_NE(pRoot, nullptr);
	EXPECT_EQ(json_int_get(json_object_get(pRoot.get(), "label")), 2);
}

TEST(Json, ArrayLookupReturnsNoneForOutOfBoundsIndex)
{
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParse("[7]", 3), json_value_free);
	ASSERT_NE(pRoot, nullptr);
	EXPECT_EQ(json_array_get(pRoot.get(), -1), &json_value_none);
	EXPECT_EQ(json_array_get(pRoot.get(), 1), &json_value_none);
	EXPECT_EQ(json_int_get(json_array_get(pRoot.get(), 0)), 7);
}

TEST(Json, IntegerGetReturnsZeroForString)
{
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParse("\"123\"", 5), json_value_free);
	ASSERT_NE(pRoot, nullptr);
	EXPECT_EQ(json_int_get(pRoot.get()), 0);
}

TEST(Json, Escape)
{
	char aBuf[128];
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), ""), "");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), " "), " ");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "a"), "a");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\""), "\\\"");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\\"), "\\\\"); // https://www.xkcd.com/1638/
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\b"), "\\b");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\n"), "\\n");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\r"), "\\r");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\t"), "\\t");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\x1b"), "\\u001b"); // escape
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "愛"), "愛");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "😂"), "😂");

	// Truncations
	EXPECT_STREQ(EscapeJson(aBuf, 2, "\\"), "");
	EXPECT_STREQ(EscapeJson(aBuf, 3, "\\"), "\\\\");
	EXPECT_STREQ(EscapeJson(aBuf, 4, "\\"), "\\\\");
	EXPECT_STREQ(EscapeJson(aBuf, 6, "\x01"), "");
	EXPECT_STREQ(EscapeJson(aBuf, 7, "\x01"), "\\u0001");
	EXPECT_STREQ(EscapeJson(aBuf, 8, "\x01"), "\\u0001");
	EXPECT_STREQ(EscapeJson(aBuf, 5, "aaaaaa"), "aaaa");
	EXPECT_STREQ(EscapeJson(aBuf, 6, "aaaaaa"), "aaaaa");
	EXPECT_STREQ(EscapeJson(aBuf, 7, "aaaaaa"), "aaaaaa");
}

TEST(Json, EscapeTruncatesAtUtf8CharacterBoundary)
{
	char aBuffer[7];
	EXPECT_STREQ(EscapeJson(aBuffer, sizeof(aBuffer) - 1, "a\n愛"), "a\\n");
	EXPECT_STREQ(EscapeJson(aBuffer, sizeof(aBuffer), "a\n愛"), "a\\n愛");
}

TEST(JsonDeathTest, DeepNestingDoesNotOverflowValidationStack)
{
	// 子进程隔离旧实现的栈溢出，避免终止整套测试。
	EXPECT_EXIT(
		{
			constexpr size_t Depth = 100000;
			const std::string Json = std::string(Depth, '[') + "\"valid\"" + std::string(Depth, ']');
			json_value *pParsed = JsonParse(Json.c_str(), Json.size());
			const bool Parsed = pParsed != nullptr;
			json_value_free(pParsed);
			std::exit(Parsed ? 0 : 1);
		},
		::testing::ExitedWithCode(0), "");
}

TEST(JsonDeathTest, DeepInvalidUtf8IsRejectedWithoutStackOverflow)
{
	EXPECT_EXIT(
		{
			constexpr size_t Depth = 100000;
			const std::string Json = std::string(Depth, '[') + "{\"value\":\"\xff\"}" + std::string(Depth, ']');
			json_settings Settings{};
			char aError[json_error_max] = {};
			json_value *pParsed = JsonParseEx(&Settings, Json.c_str(), Json.size(), aError);
			const bool Rejected = pParsed == nullptr && str_comp(aError, "invalid utf-8 in string literal") == 0;
			json_value_free(pParsed);
			std::exit(Rejected ? 0 : 1);
		},
		::testing::ExitedWithCode(0), "");
}

TEST(JsonDocument, SharedSubtreeSurvivesOwnerHandoffAcrossManyPages)
{
	std::string Json = R"({"list":[)";
	for(int i = 0; i < 5000; ++i)
		Json += std::to_string(i) + ",";
	Json += R"({"tail":"kept"}]})";
	auto pDoc = std::make_shared<CJsonDocument>();
	const auto *pRoot = pDoc->Parse(Json.data(), Json.size(), 2 * 1024 * 1024);
	ASSERT_NE(pRoot, nullptr);
	const auto *pList = json_object_get(pRoot, "list");
	ASSERT_EQ(json_array_length(pList), 5001);
	const std::shared_ptr<const json_value> pRetained(pDoc, json_array_get(pList, 5000));
	pDoc.reset();
	EXPECT_STREQ(json_string_get(json_object_get(pRetained.get(), "tail")), "kept");
}

TEST(JsonDocument, NewParseReleasesFailedPartialTreeAndDistinguishesAllocationFromBudget)
{
	struct SAllocation
	{
		int m_Call = 0;
		int m_Reject = 3;
	} Alloc;
	CJsonDocument Doc([](size_t Size, void *pUser) noexcept -> void * {
		auto &State = *static_cast<SAllocation *>(pUser);
		return ++State.m_Call == State.m_Reject ? nullptr : std::malloc(Size);
	},
		&Alloc);
	std::string Text = "[0";
	for(int i = 0; i < 2048; ++i)
		Text += ",1";
	Text += "]";
	EXPECT_EQ(Doc.Parse(Text.data(), Text.size(), 1024 * 1024), nullptr);
	EXPECT_TRUE(Doc.AllocationFailed());
	EXPECT_EQ(Doc.Parse(Text.data(), Text.size(), 1024), nullptr);
	EXPECT_FALSE(Doc.AllocationFailed());
	const auto *pArray = Doc.Parse(Text.data(), Text.size(), 1024 * 1024);
	ASSERT_NE(pArray, nullptr);
	EXPECT_EQ(json_array_length(pArray), 2049);
	EXPECT_FALSE(Doc.AllocationFailed());
}

TEST(JsonDocument, StrictValidationPreservesNamesSiblingsAndIgnoredSubtreeAtDepth)
{
	std::string Text;
	for(int i = 0; i < 64; ++i)
		Text += "[";
	Text += R"({"safe":true,"skip":[")";
	Text += "\xff";
	Text += R"("]})";
	for(int i = 0; i < 64; ++i)
		Text += R"(,{"other":null}])";
	CJsonDocument Doc;
	EXPECT_EQ(Doc.Parse(Text.data(), Text.size(), 1024 * 1024), nullptr);
	const auto *pRoot = Doc.Parse(Text.data(), Text.size(), 1024 * 1024, nullptr, CJsonDocument::EValidation::BY_FIELD);
	ASSERT_NE(pRoot, nullptr);
	const auto *pCurrent = pRoot;
	for(int i = 0; i < 64; ++i)
		pCurrent = json_array_get(pCurrent, 0);
	EXPECT_TRUE(JsonValidateUtf8(pRoot, json_object_get(pCurrent, "skip")));
	EXPECT_FALSE(JsonValidateUtf8(pRoot, json_object_get(pCurrent, "safe")));

	const char aInvalidName[] = "{\"\xff\":true}";
	const auto *pObject = Doc.Parse(aInvalidName, sizeof(aInvalidName) - 1, 4096, nullptr, CJsonDocument::EValidation::BY_FIELD);
	ASSERT_NE(pObject, nullptr);
	ASSERT_EQ(pObject->u.object.length, 1u);
	EXPECT_FALSE(JsonValidateUtf8(pObject, pObject->u.object.values[0].value));
}
