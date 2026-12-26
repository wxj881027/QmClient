#include <engine/shared/json.h>

#include <game/client/components/qmclient/translate/translate_probe.h>

#include <test/support/translate_http_test_support.h>

TEST_F(CTranslateBackendTest, AutomaticServiceForwardsConfiguredPrompt)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	str_copy(g_Config.m_QmTranslateSystemPrompt, "Custom rules: b=back");
	auto pBackend = Create("b", "zh");
	ASSERT_EQ(m_Http.m_vSubmissions.size(), 1u);
	const auto &Request = m_Http.m_vSubmissions[0];
	json_value *pJson = json_parse(Request.m_Body.c_str(), Request.m_Body.size());
	ASSERT_NE(pJson, nullptr);
	const json_value *pPrompt = json_object_get(pJson, "prompt");
	ASSERT_NE(pPrompt, nullptr);
	ASSERT_EQ(pPrompt->type, json_string);
	EXPECT_STREQ(pPrompt->u.string.ptr, "Custom rules: b=back");
	json_value_free(pJson);
}

TEST_F(CTranslateBackendTest, AutomaticServiceUsesShengyanWithoutClientCredentials)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create("我来帮你", "ja");
	ASSERT_NE(pBackend, nullptr);
	ASSERT_EQ(m_Http.m_vSubmissions.size(), 1u);
	const auto &Request = m_Http.m_vSubmissions[0];
	EXPECT_STREQ(pBackend->Name(), "Shengyan");
	EXPECT_EQ(Request.m_pRequest->TimeoutSettings().m_TimeoutMs, 22000);
	EXPECT_EQ(Request.m_Method, "POST");
	json_value *pJson = json_parse(Request.m_Body.c_str(), Request.m_Body.size());
	ASSERT_NE(pJson, nullptr);
	EXPECT_EQ(pJson->u.object.length, 5u);
	EXPECT_STREQ((*pJson)["text"].u.string.ptr, "我来帮你");
	EXPECT_STREQ((*pJson)["source"].u.string.ptr, "auto");
	EXPECT_STREQ((*pJson)["target"].u.string.ptr, "ja");
	EXPECT_STREQ((*pJson)["provider"].u.string.ptr, "shengyan");
	const json_value *pPrompt = json_object_get(pJson, "prompt");
	ASSERT_NE(pPrompt, nullptr);
	ASSERT_EQ(pPrompt->type, json_string);
	EXPECT_NE(str_find(pPrompt->u.string.ptr, "b/bbb"), nullptr);
	json_value_free(pJson);
	CTranslateResponse Response;
	EXPECT_EQ(pBackend->Update(Response), std::nullopt);
	Request.m_pRequest->Finish(R"({"ok":true,"text":"手伝います","language":"zh"})");
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(true));
	EXPECT_FALSE(Response.m_Error);
	EXPECT_EQ(Response.m_HttpStatus, 200);
	EXPECT_STREQ(Response.m_Text, "手伝います");
	EXPECT_STREQ(Response.m_Language, "zh");
}

TEST_F(CTranslateBackendTest, AutomaticRefusalDiscardsPartialTextAndDetails)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create();
	m_Http.m_vSubmissions[0].m_pRequest->Finish(R"({"ok":false,"error":"content_refused","text":"partial","detail":"provider explanation"})", 503);
	CTranslateResponse Response;
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
	EXPECT_TRUE(Response.m_Error);
	EXPECT_EQ(Response.m_HttpStatus, 503);
	EXPECT_EQ(Response.m_Notice, ETranslateNotice::CONTENT_REFUSED);
	EXPECT_STREQ(Response.m_Text, "");
	EXPECT_EQ(m_Http.m_vSubmissions.size(), 1u);
}

TEST_F(CTranslateBackendTest, AutomaticTransportFailureCompletesWithNetworkNotice)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	for(EHttpState State : {EHttpState::ERROR, EHttpState::ABORTED})
	{
		SCOPED_TRACE(static_cast<int>(State));
		auto pBackend = Create();
		m_Http.m_vSubmissions.back().m_pRequest->SetState(State);
		CTranslateResponse Response;
		EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
		EXPECT_TRUE(Response.m_Error);
		EXPECT_EQ(Response.m_HttpStatus, 0);
		EXPECT_EQ(Response.m_Notice, ETranslateNotice::NETWORK_ERROR);
		EXPECT_STREQ(Response.m_Text, "");
	}
}

TEST_F(CTranslateBackendTest, AutomaticBackendDestructionCancelsTheRequest)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create();
	pBackend.reset();
	EXPECT_TRUE(m_Http.m_vSubmissions[0].m_pRequest->IsAbortRequested());
}

TEST_F(CTranslateBackendTest, AutomaticMalformedResponseDoesNotReturnServerErrorText)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create();
	m_Http.m_vSubmissions[0].m_pRequest->Finish("<html>error</html>", 502);
	CTranslateResponse Response;
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
	EXPECT_EQ(Response.m_Notice, ETranslateNotice::SERVICE_UNAVAILABLE);
	EXPECT_STREQ(Response.m_Text, "");
}

TEST_F(CTranslateBackendTest, AutomaticTranslationAcceptsExactBufferLimit)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create();
	CTranslateResponse Response;
	const std::string Text(sizeof(Response.m_Text) - 1, 'x');
	const std::string Body = "{\"ok\":true,\"text\":\"" + Text + "\",\"language\":\"en\"}";
	m_Http.m_vSubmissions[0].m_pRequest->Finish(Body.c_str());
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(true));
	EXPECT_FALSE(Response.m_Error);
	EXPECT_EQ(Response.m_Notice, ETranslateNotice::NONE);
	EXPECT_EQ(std::string(Response.m_Text), Text);
}

TEST_F(CTranslateBackendTest, AutomaticOversizedTranslationDoesNotPublishPartialText)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create();
	CTranslateResponse Response;
	const std::string Body = "{\"ok\":true,\"text\":\"" + std::string(sizeof(Response.m_Text), 'x') + "\",\"language\":\"en\"}";
	m_Http.m_vSubmissions[0].m_pRequest->Finish(Body.c_str());
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
	EXPECT_TRUE(Response.m_Error);
	EXPECT_EQ(Response.m_Notice, ETranslateNotice::INVALID_RESPONSE);
	EXPECT_STREQ(Response.m_Text, "");
	EXPECT_STREQ(Response.m_Language, "");
}

TEST_F(CTranslateBackendTest, AutomaticEmbeddedNullDoesNotPublishPartialText)
{
	str_copy(g_Config.m_QmTranslateBackend, "auto");
	auto pBackend = Create();
	m_Http.m_vSubmissions[0].m_pRequest->Finish(R"({"ok":true,"text":"before\u0000after","language":"en"})");
	CTranslateResponse Response;
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
	EXPECT_TRUE(Response.m_Error);
	EXPECT_EQ(Response.m_Notice, ETranslateNotice::INVALID_RESPONSE);
	EXPECT_STREQ(Response.m_Text, "");
}

TEST_F(CTranslateBackendTest, ShengyanLlmProviderRoutesThroughQmServiceWithoutClientCredentials)
{
	g_Config.m_QmTranslateLlmProvider = 4;
	EXPECT_FALSE(TranslateBackendNeedsConfiguration());
	EXPECT_STREQ(GetSelectedTranslateLlmKey(), "");

	auto pBackend = Create("我来帮你", "ja", "AUTO");
	ASSERT_NE(pBackend, nullptr);
	EXPECT_STREQ(pBackend->Name(), "Shengyan");
	ASSERT_EQ(m_Http.m_vSubmissions.size(), 1u);
	const auto &Request = m_Http.m_vSubmissions.front();
	EXPECT_STREQ(Request.m_pRequest->Url(), "https://qmclient.icu/api/v1/translate");
	EXPECT_EQ(Request.m_Method, "POST");
	EXPECT_GT(Request.m_pRequest->TimeoutSettings().m_TimeoutMs, 15000);
	for(const auto &Header : Request.m_pRequest->m_vHeaders)
		EXPECT_EQ(str_startswith_nocase(Header.c_str(), "Authorization:"), nullptr);

	const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(JsonParse(Request.m_Body.c_str(), Request.m_Body.size()), json_value_free);
	ASSERT_NE(pJson, nullptr);
	ASSERT_EQ(pJson->type, json_object);
	EXPECT_EQ(pJson->u.object.length, 5u);
	EXPECT_STREQ(json_string_get(&(*pJson)["text"]), "我来帮你");
	EXPECT_STREQ(json_string_get(&(*pJson)["source"]), "auto");
	EXPECT_STREQ(json_string_get(&(*pJson)["target"]), "ja");
	EXPECT_STREQ(json_string_get(&(*pJson)["provider"]), "shengyan");
	const char *pPrompt = json_string_get(&(*pJson)["prompt"]);
	ASSERT_NE(pPrompt, nullptr);
	EXPECT_NE(str_find(pPrompt, "b/bbb"), nullptr);

	CTranslateResponse Response;
	EXPECT_EQ(pBackend->Update(Response), std::nullopt);
	Request.m_pRequest->Finish(R"({"ok":true,"text":"手伝います","language":"zh"})");
	ASSERT_EQ(pBackend->Update(Response), std::optional<bool>(true));
	EXPECT_FALSE(Response.m_Error);
	EXPECT_STREQ(Response.m_Text, "手伝います");
	EXPECT_STREQ(Response.m_Language, "zh");

	auto pPending = Create();
	ASSERT_EQ(m_Http.m_vSubmissions.size(), 2u);
	const auto &pRequest = m_Http.m_vSubmissions.back().m_pRequest;
	EXPECT_FALSE(pRequest->IsAbortRequested());
	pPending.reset();
	EXPECT_TRUE(pRequest->IsAbortRequested());
}

TEST_F(CTranslateBackendTest, ShengyanLlmProviderMapsServerErrorsAndRefusals)
{
	g_Config.m_QmTranslateLlmProvider = 4;
	const struct
	{
		const char *m_pCode;
		int m_Status;
		ETranslateNotice m_Notice;
	} aCases[] = {
		{"content_refused", 200, ETranslateNotice::CONTENT_REFUSED},
		{"rate_limit", 429, ETranslateNotice::RATE_LIMIT},
		{"quota_exceeded", 429, ETranslateNotice::QUOTA_EXCEEDED},
		{"authentication", 401, ETranslateNotice::AUTHENTICATION},
		{"service_unavailable", 503, ETranslateNotice::SERVICE_UNAVAILABLE},
		{"network_error", 502, ETranslateNotice::NETWORK_ERROR},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pCode);
		auto pBackend = Create();
		ASSERT_NE(pBackend, nullptr);
		ASSERT_FALSE(m_Http.m_vSubmissions.empty());
		char aBody[128];
		str_format(aBody, sizeof(aBody), R"({"ok":false,"error":"%s","text":"partial","detail":"upstream explanation"})", Case.m_pCode);
		m_Http.m_vSubmissions.back().m_pRequest->Finish(aBody, Case.m_Status);
		CTranslateResponse Response;
		EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
		EXPECT_TRUE(Response.m_Error);
		EXPECT_EQ(Response.m_HttpStatus, Case.m_Status);
		EXPECT_EQ(Response.m_Notice, Case.m_Notice);
		EXPECT_STREQ(Response.m_Text, "");
	}

	auto pBackend = Create();
	ASSERT_NE(pBackend, nullptr);
	const auto &pRequest = m_Http.m_vSubmissions.back().m_pRequest;
	pRequest->Finish("partial upstream response", 502);
	pRequest->SetState(EHttpState::ERROR);
	CTranslateResponse Response;
	EXPECT_EQ(pBackend->Update(Response), std::optional<bool>(false));
	EXPECT_EQ(Response.m_Notice, ETranslateNotice::NETWORK_ERROR);
	EXPECT_STREQ(Response.m_Text, "");
}

TEST_F(CTranslateBackendTest, ShengyanProbeRevisionChangesWhenSwitchingProvider)
{
	g_Config.m_QmTranslateLlmProvider = 3;
	const auto CustomRevision = TranslateConfigurationRevision();
	g_Config.m_QmTranslateLlmProvider = 4;
	const auto ShengyanRevision = TranslateConfigurationRevision();
	EXPECT_NE(CustomRevision, ShengyanRevision);

	CTranslateProbe Probe;
	ASSERT_TRUE(Probe.Start(m_Http, "hello", "zh", "en", CreateTranslateTestRequest));
	ASSERT_EQ(m_Http.m_vSubmissions.size(), 1u);
	m_Http.m_vSubmissions.front().m_pRequest->Finish(R"({"ok":true,"text":"你好"})");
	Probe.AdvanceFrame();
	ASSERT_TRUE(Probe.HasResult());
	g_Config.m_QmTranslateLlmProvider = 3;
	EXPECT_EQ(TranslateConfigurationRevision(), CustomRevision);
	Probe.Touch();
	EXPECT_FALSE(Probe.HasResult());
}
