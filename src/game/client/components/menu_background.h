#ifndef GAME_CLIENT_COMPONENTS_MENU_BACKGROUND_H
#define GAME_CLIENT_COMPONENTS_MENU_BACKGROUND_H

#include <game/client/components/background.h>
#include <game/client/components/camera.h>
#include <game/client/components/qmclient/background_map_load_job.h>
#include <game/client/components/qmclient/menu_background_prepare.h>
#include <game/client/components/qmclient/theme_catalog.h>
#include <game/client/components/qmclient/theme_list_load_request.h>

#include <array>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class CQmEntityBgMapRenderJob;
class CQmThemeIconLoadJob;

class CMenuMap : public CBackgroundEngineMap
{
	MACRO_INTERFACE("menu_enginemap")

public:
	using CBackgroundEngineMap::CBackgroundEngineMap;
};

class CMenuBackground : public CBackground
{
public:
	enum
	{
		POS_START = 0,
		POS_DEMOS,
		POS_NEWS,
		POS_SETTINGS_LANGUAGE,
		POS_SETTINGS_GENERAL,
		POS_SETTINGS_PLAYER,
		POS_SETTINGS_TEE,
		POS_SETTINGS_APPEARANCE,
		POS_SETTINGS_CONTROLS,
		POS_SETTINGS_GRAPHICS,
		POS_SETTINGS_SOUND,
		POS_SETTINGS_DDNET,
		POS_SETTINGS_ASSETS,
		POS_SETTINGS_RESERVED0,
		POS_SETTINGS_RESERVED1,
		POS_BROWSER_INTERNET,
		POS_BROWSER_LAN,
		POS_BROWSER_FAVORITES,
		POS_BROWSER_CUSTOM0,
		POS_BROWSER_CUSTOM1,
		POS_BROWSER_CUSTOM2,
		POS_BROWSER_CUSTOM3,
		POS_BROWSER_CUSTOM4,
		POS_RESERVED0,
		POS_RESERVED1,
		POS_RESERVED2,

		NUM_POS,
	};

	enum
	{
		POS_BROWSER_CUSTOM_NUM = (POS_BROWSER_CUSTOM4 - POS_BROWSER_CUSTOM0) + 1,
		POS_SETTINGS_RESERVED_NUM = (POS_SETTINGS_RESERVED1 - POS_SETTINGS_RESERVED0) + 1,
		POS_RESERVED_NUM = (POS_RESERVED2 - POS_RESERVED0) + 1,
	};

	enum
	{
		// 与 theme_catalog.h 的内置项列表同源，避免两处数量漂移。
		PREDEFINED_THEMES_COUNT = (int)BUNDLED_THEME_COUNT,
	};

private:
	struct SPreviousBackground
	{
		std::unique_ptr<CMenuMap> m_pMap;
		std::unique_ptr<CLayers> m_pLayers;
		std::unique_ptr<CMapImages> m_pImages;
		std::unique_ptr<CMapLayers> m_pRenderer;
	};

	CCamera m_Camera;

	vec2 m_RotationCenter;
	std::array<vec2, NUM_POS> m_aPositions;
	int m_CurrentPosition;
	vec2 m_CurrentDirection = vec2(1.0f, 0.0f);
	vec2 m_AnimationStartPos;
	bool m_ChangedPosition;
	float m_MoveTime;
	// 菜单相机上一次推进的时间戳。相机动画不能直接依赖 Client()->RenderFrameTime()：
	// 启动阶段（CClient::Run() 主循环之前的 GameClient()->OnInit()）里那个值恒为
	// client.h 的初值 0.0001f，会让旋转量小到看不见。详见 Render()。
	std::chrono::nanoseconds m_LastCameraFrameTime{0};

	bool m_IsInit;
	bool m_Loading;
	std::shared_ptr<CBackgroundMapLoadJob> m_pMapLoadJob;
	bool m_MapLoadPending = false;
	bool m_MapImagesLoading = false;
	bool m_ImageLoadPending = false;
	std::unique_ptr<CMenuMap> m_pOwnedBackgroundMap;
	std::unique_ptr<SPreviousBackground> m_pPreviousBackground;
	CMenuBackgroundMapPreparation m_MapPreparation;
	bool m_PreviousRetiring = false;

	void ResetPositions();

	bool EnsureThemeEntries();
	void EnsureThemeListJob();
	void ProcessThemeListJob();
	void QueueNextThemeIconLoad();
	void QueueThemeIconLoad(CTheme &Theme);
	bool TryQueueThemeMapPreview(CTheme &Theme);
	void ProcessThemeMapPreviewJob();
	void InvalidateThemeMapPreviewCache(const CTheme &Theme);
	void ProcessThemeIconJobs();
	void UpdateThemeLoading();
	void InvalidateCurrentPosition();
	bool PreserveCurrentBackground();
	bool ReleasePreviousBackground();
	bool ReleaseCurrentMapResources();
	void InitializeLoadedMap();
	bool TryLoadMenuMap(const char *pPath);
	void CancelMapLoad();
	void BeginLoadedMapAsync(const std::string &MapPath);
	void ParseLoadedMapPositions();

	std::vector<CTheme> m_vThemes;
	CQmThemeListLoadRequest m_ThemeListRequest;
	std::vector<std::shared_ptr<CQmThemeIconLoadJob>> m_vThemeIconLoadJobs;
	std::unique_ptr<CQmEntityBgMapRenderJob> m_pThemeMapPreviewJob;
	std::string m_ThemeMapPreviewName;
	std::string m_ThemeMapPreviewCachePath;
	bool m_ThemeListLoaded = false;
	bool m_ThemeRescanActive = false;
	bool m_ThemeRefreshPending = false;

public:
	CMenuBackground();
	~CMenuBackground() override;
	int Sizeof() const override { return sizeof(*this); }

	void OnInterfacesInit(CGameClient *pClient) override;
	void OnInit() override;
	void OnShutdown() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnMapLoad() override;
	void OnRender() override;

	void LoadMenuBackground(bool HasDayHint = true, bool HasNightHint = true);

	bool Render();
	bool IsLoading() const { return m_Loading; }
	bool CanRenderPrevious() const { return CanRenderMenuBackgroundPrevious(m_pPreviousBackground, m_PreviousRetiring); }
	// 推进分帧的图层初始化。加载完成时自行清除 m_Loading。
	// 调用方在 IsLoading() 期间跳过呈现前必须先调用它，否则加载永远走不完。
	void AdvanceLoading();

	class CCamera *GetCurCamera() override;

	void ChangePosition(int PositionNumber);

	void RefreshThemes();
	void RescanThemes();
	const std::vector<CTheme> &GetThemes();
};

std::array<vec2, CMenuBackground::NUM_POS> GenerateMenuBackgroundPositions();

#endif
