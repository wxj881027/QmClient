#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_TRANSLATE_TRANSLATE_BACKEND_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_TRANSLATE_TRANSLATE_BACKEND_H

#include <engine/http.h>

#include <memory>
#include <optional>
#include <string>

// 确定的服务提示、拒绝和错误由调用方显示本地化短文案；NONE 沿用原有结果处理。
enum class ETranslateNotice
{
	NONE = 0,
	SERVICE_NOTICE,
	CONTENT_REFUSED,
	AUTHENTICATION,
	RATE_LIMIT,
	QUOTA_EXCEEDED,
	NETWORK_ERROR,
	SERVICE_UNAVAILABLE,
	INVALID_CONFIGURATION,
	INVALID_RESPONSE,
	INPUT_TOO_LONG,
	MODEL_NOT_FOUND,
	ALREADY_TARGET_LANGUAGE,
};

class CTranslateResponse
{
public:
	bool m_Error = false;
	int m_HttpStatus = 0;
	ETranslateNotice m_Notice = ETranslateNotice::NONE;
	char m_Text[1024] = "";
	char m_Language[16] = "";
};

// 诊断只保留服务、HTTP 状态与稳定分类，不保存文本或凭据。
struct STranslateDiagnostic
{
	char m_aService[32] = "";
	int m_HttpStatus = 0;
	ETranslateNotice m_Notice = ETranslateNotice::NONE;
};

class ITranslateBackend
{
public:
	virtual ~ITranslateBackend() = default;
	virtual const char *EncodeTarget(const char *pTarget) const;
	virtual bool CompareTargets(const char *pA, const char *pB) const;
	virtual const char *Name() const = 0;
	virtual std::optional<bool> Update(CTranslateResponse &Out) = 0;
};

using FTranslateRequestFactory = std::unique_ptr<IHttpRequest> (*)(const char *pUrl);
std::unique_ptr<ITranslateBackend> CreateTranslateBackend(IHttp &Http, const char *pText, const char *pTarget, const char *pSource = "auto", FTranslateRequestFactory pCreateRequest = CreateHttpRequest);
std::unique_ptr<ITranslateBackend> CreateTranslateBackendAutomatic(IHttp &Http, const char *pText, const char *pTarget, const char *pSource, FTranslateRequestFactory pCreateRequest);
std::unique_ptr<ITranslateBackend> CreateTranslateBackendShengyan(IHttp &Http, const char *pText, const char *pTarget, const char *pSource, FTranslateRequestFactory pCreateRequest);
// 设置提示与请求使用同一份当前 Provider 配置。
const char *GetSelectedTranslateLlmKey();
int GetTranslateConcurrency();
bool TranslateBackendNeedsConfiguration();
const char *TranslateNoticeSource(ETranslateNotice Notice);
bool IsLocalTranslateEndpoint(const char *pEndpoint) noexcept;
const char *NormalizeTranslateSource(const char *pSource);
// 本次请求使用的完整系统提示词：自定义优先，否则使用内置 DDNet 翻译提示词，并追加来源语言与点名占位符约束。
std::string BuildTranslateSystemPrompt(const char *pTarget, const char *pSource, const char *pText);

#endif
