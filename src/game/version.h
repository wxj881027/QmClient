/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_VERSION_H
#define GAME_VERSION_H

// ddnet
#define GAME_NAME "DDNet"
#define DDNET_VERSION_NUMBER 20011
extern const char *GIT_SHORTREV_HASH;
#ifndef GAME_RELEASE_VERSION_INTERNAL
#define GAME_RELEASE_VERSION_INTERNAL 20.1.1
#endif
#define GAME_RELEASE_VERSION STRINGIFY(GAME_RELEASE_VERSION_INTERNAL)

// teeworlds
#define CLIENT_VERSION7 0x0705
// For compatibility with DDNet client 15.8 and older we need to include the prefix `0.6` in the version string
// because this was used for a "Compatible version" filter in the server browser.
#define GAME_VERSION "0.6, " GAME_RELEASE_VERSION
#define GAME_NETVERSION "0.6 626fce9a778df4d4"
#define GAME_NETVERSION7 "0.7 802f1be60a05665f"

// QmClient
// 正式版 X.Y；nightly 验证包 X.Y-preview.N；人工候选版仍使用 X.Y。
// 预览批次只由发布 CI 按构建序号注入，源码固定为 0。
// 候选身份由发布 CMake 单独注入，不能从版本号推断。
#define QMCLIENT_BASE_VERSION "4.0"
#define QMCLIENT_PREVIEW_NUMBER 0
#ifndef QMCLIENT_CANDIDATE_BUILD
#define QMCLIENT_CANDIDATE_BUILD 0
#endif

#define QMCLIENT_STRINGIFY_IMPL(Value) #Value
#define QMCLIENT_STRINGIFY(Value) QMCLIENT_STRINGIFY_IMPL(Value)
#if QMCLIENT_PREVIEW_NUMBER > 0
#define QMCLIENT_VERSION QMCLIENT_BASE_VERSION "-preview." QMCLIENT_STRINGIFY(QMCLIENT_PREVIEW_NUMBER)
#define CLIENT_RELEASE_VERSION QMCLIENT_BASE_VERSION " Preview " QMCLIENT_STRINGIFY(QMCLIENT_PREVIEW_NUMBER)
#define QMCLIENT_IS_DEVELOPMENT_BUILD 1
#else
#define QMCLIENT_VERSION QMCLIENT_BASE_VERSION
#define CLIENT_RELEASE_VERSION QMCLIENT_BASE_VERSION
#define QMCLIENT_IS_DEVELOPMENT_BUILD 0
#endif

#define CLIENT_NAME "QmClient"

#endif
