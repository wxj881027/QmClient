#include "translate_backend.h"
#include "translate_backend_http.h"
#include "translate_parse.h"

#include <base/str.h>

#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <initializer_list>
#include <string>

namespace
{
	class CTranslateBackendAuto : public ITranslateBackend
	{
		std::shared_ptr<IHttpRequest> m_pRequest;
		const char *m_pProvider;

	public:
		CTranslateBackendAuto(IHttp &Http, const char *pText, const char *pTarget, const char *pSource, FTranslateRequestFactory pCreateRequest, const char *pProvider = nullptr) :
			m_pProvider(pProvider)
		{
			// 中心服负责上游认证；LLM 链路沿用客户端统一提示词（内置 DDNet 词表或用户自定义）。
			// 自动链路固定使用 Shengyan 公益中转，用户无需配置密钥。
			m_pRequest = pCreateRequest("https://qmclient.icu/api/v1/translate");
			m_pRequest->FailOnErrorStatus(false);
			m_pRequest->LogProgress(HTTPLOG::FAILURE);
			m_pRequest->MaxResponseSize(64 * 1024);
			m_pRequest->Timeout(m_pProvider ? CTimeout{5000, 22000, 500, 10} : CTimeout{5000, 11000, 500, 5});
			const std::string Prompt = BuildTranslateSystemPrompt(EncodeTarget(pTarget), pSource, pText);
			CJsonStringWriter Writer;
			Writer.BeginObject();
			Writer.WriteAttribute("text");
			Writer.WriteStrValue(pText);
			Writer.WriteAttribute("source");
			Writer.WriteStrValue(NormalizeTranslateSource(pSource));
			Writer.WriteAttribute("target");
			Writer.WriteStrValue(pTarget);
			Writer.WriteAttribute("prompt");
			Writer.WriteStrValue(Prompt.c_str());
			if(m_pProvider)
			{
				Writer.WriteAttribute("provider");
				Writer.WriteStrValue(m_pProvider);
			}
			Writer.EndObject();
			const std::string Body = Writer.GetOutputString();
			m_pRequest->PostJson(Body.c_str());
			Http.Run(m_pRequest);
		}
		~CTranslateBackendAuto() override { m_pRequest->Abort(); }
		const char *Name() const override
		{
			return m_pProvider && str_comp(m_pProvider, "shengyan") == 0 ? "Shengyan" : "Qm automatic service";
		}
		std::optional<bool> Update(CTranslateResponse &Out) override
		{
			Out = {};
			if(!m_pRequest->Done())
				return std::nullopt;
			Out.m_Error = true;
			const EHttpState State = m_pRequest->State();
			// Done() 也覆盖网络失败和中止；此时 StatusCode() 会触发断言。
			Out.m_HttpStatus = m_pRequest->CompletedStatusCode();
			if(State != EHttpState::DONE)
			{
				Out.m_Notice = ETranslateNotice::NETWORK_ERROR;
				return false;
			}
			Out.m_HttpStatus = m_pRequest->StatusCode();
			json_value *pJson = ParseTranslateResponseJson(*m_pRequest, ETranslateLanguageMetadata::AUTOMATIC);
			Out.m_Notice = ETranslateNotice::SERVICE_UNAVAILABLE;
			bool Success = false;
			if(pJson != nullptr && pJson->type == json_object)
			{
				const json_value &Ok = *TranslateJsonObjectGet(pJson, "ok");
				const json_value &Error = *TranslateJsonObjectGet(pJson, "error");
				const json_value &Text = *TranslateJsonObjectGet(pJson, "text");
				if(Out.m_HttpStatus == 200 && Ok.type == json_boolean && Ok.u.boolean && Error.type == json_none)
				{
					Success = CopyTranslateText(&Text, Out);
					if(Success)
					{
						CopyTranslateLanguage(TranslateResponseLanguage(pJson, ETranslateLanguageMetadata::AUTOMATIC), Out);
						Out.m_Notice = ETranslateNotice::NONE;
					}
					else
						Out.m_Text[0] = '\0';
				}
				else if(Error.type == json_string)
				{
					struct SNotice
					{
						const char *m_pCode;
						ETranslateNotice m_Notice;
					};
					for(const auto &Notice : {SNotice{"content_refused", ETranslateNotice::CONTENT_REFUSED}, SNotice{"authentication", ETranslateNotice::AUTHENTICATION},
						    SNotice{"rate_limit", ETranslateNotice::RATE_LIMIT}, SNotice{"quota_exceeded", ETranslateNotice::QUOTA_EXCEEDED},
						    SNotice{"network_error", ETranslateNotice::NETWORK_ERROR}, SNotice{"service_notice", ETranslateNotice::SERVICE_NOTICE}})
						if(TranslateJsonStringIs(&Error, Notice.m_pCode))
							Out.m_Notice = Notice.m_Notice;
				}
			}
			Out.m_Error = !Success;
			json_value_free(pJson);
			return Success;
		}
	};
}

std::unique_ptr<ITranslateBackend> CreateTranslateBackendAutomatic(IHttp &Http, const char *pText, const char *pTarget, const char *pSource, FTranslateRequestFactory pCreateRequest)
{
	return std::make_unique<CTranslateBackendAuto>(Http, pText, pTarget, pSource, pCreateRequest, "shengyan");
}

std::unique_ptr<ITranslateBackend> CreateTranslateBackendShengyan(IHttp &Http, const char *pText, const char *pTarget, const char *pSource, FTranslateRequestFactory pCreateRequest)
{
	return std::make_unique<CTranslateBackendAuto>(Http, pText, pTarget, pSource, pCreateRequest, "shengyan");
}
