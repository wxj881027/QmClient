#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_RENDERER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_RENDERER_H

#include "atlas.h"
#include "lighting.h"
#include "math3d.h"
#include "model.h"

#include <base/color.h>

#include <engine/graphics.h>

#include <game/client/ui_rect.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

class IStorage;
class ITextRender;

namespace qm_keyboard3d
{
	struct SViewportInteractionResult
	{
		bool m_KeyClicked = false;
		int m_ClickedDdnetKey = 0;
		int m_ClickedKeyIndex = -1;
		int m_HoveredDdnetKey = 0;
		int m_HoveredKeyIndex = -1;
		bool m_OrbitedOrZoomed = false;
	};

	// 独立 Bind 编辑器的全功能 3D 机械键盘渲染器：
	// 管理 6 款配列网格、8 套材质配色、离屏烘培字符图集、4 种影棚布光、
	// 多区域动态 RGB、按键按压弹簧动画、相机轨道平滑阻尼及精确射线拾取。
	class CKeyboard3DRenderer
	{
	public:
		CKeyboard3DRenderer() = default;
		~CKeyboard3DRenderer();

		CKeyboard3DRenderer(const CKeyboard3DRenderer &) = delete;
		CKeyboard3DRenderer &operator=(const CKeyboard3DRenderer &) = delete;

		void SetStorage(IStorage *pStorage);
		void SetTextRender(ITextRender *pTextRender);
		void Release(IGraphics *pGraphics);

		void SetModel(EKeyboardModelId ModelId);
		void SetFinish(EMaterialFinishId FinishId);
		void SetMouseMold(EMouseMoldId MoldId);
		void SetMouseFinish(EMouseFinishId FinishId);
		void SetLightingPreset(EStudioPresetId PresetId);
		void SetCameraPreset(ECameraPresetId PresetId);
		void ResetCameraView();
		bool IsCameraModified() const;
		void SetLegendMode(ELegendMode Mode);
		void SetBacklightEnabled(bool Enabled);
		void SetExploded(float ExplodedTarget);
		void SetRgbProfile(const SRgbProfile &Profile);
		void InvalidateAtlas();

		EKeyboardModelId ModelId() const { return m_ModelId; }
		EMaterialFinishId FinishId() const { return m_FinishId; }
		EMouseMoldId MouseMold() const { return m_MouseMold; }
		EMouseFinishId MouseFinish() const { return m_MouseFinish; }
		EStudioPresetId LightingPreset() const { return m_LightingPreset; }
		ECameraPresetId CameraPreset() const { return m_CameraPreset; }
		ELegendMode LegendMode() const { return m_LegendMode; }
		bool BacklightEnabled() const { return m_BacklightEnabled; }
		float ExplodedTarget() const { return m_ExplodedTarget; }
		SRgbProfile &RgbProfileMutable() { return m_RgbProfile; }
		const SRgbProfile &RgbProfile() const { return m_RgbProfile; }

		void PulseKeyPress(int DdnetKey, float Strength = 1.0f);
		void PulseKeyIndexPress(int KeyIndex, float Strength = 1.0f);

		SViewportInteractionResult HandlePointer(
			const CUIRect &ViewportRect,
			float MouseX,
			float MouseY,
			bool MouseDown,
			bool MousePressed,
			bool MouseReleased,
			float WheelDelta,
			bool AllowInput,
			bool RightMouseDown = false,
			bool MiddleMouseDown = false);

		void Render(
			IGraphics *pGraphics,
			const CUIRect &Rect,
			int SelectedDdnetKey,
			uint64_t BindRevision,
			const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo,
			float Alpha,
			float FrameDt,
			bool InteractivePass,
			float Radius,
			float CornerSmoothing,
			float CornerCurve,
			float CornerSeam);

		const SKeyboardGeometry &Geometry() const { return m_Geometry; }
		int HoveredKeyIndex() const { return m_HoverKeyIndex; }
		int HoveredDdnetKey() const;
		IGraphics::CRenderTargetHandle Target() const { return m_Target; }

	private:
		struct SBuildJobRequest
		{
			uint64_t m_Gen = 0;
			bool m_RebuildGeometry = false;
			EKeyboardModelId m_ModelId = EKeyboardModelId::PRO_75;
			EMaterialFinishId m_FinishId = EMaterialFinishId::OBSIDIAN;
			EMouseMoldId m_MouseMold = EMouseMoldId::RAPOO_MAX;
			EMouseFinishId m_MouseFinish = EMouseFinishId::MATCH_KEYBOARD;
			EStudioPresetId m_LightingPreset = EStudioPresetId::STUDIO;
			bool m_BacklightEnabled = true;
			ELegendMode m_LegendMode = ELegendMode::STANDARD;
			std::vector<uint8_t> m_vFontBytes;
			int m_FontFaceIndex = 0;
			std::vector<uint8_t> m_vFallbackFontBytes;
			int m_FallbackFaceIndex = -1;
			SKeyboardGeometry m_ExistingGeometry;
			std::vector<SKeyBindVisualInfo> m_vKeyBindInfos;
			std::array<std::pair<int, SKeyBindVisualInfo>, 7> m_aMouseBindInfos{};
			SOledDisplayInfo m_OledInfo;
		};

		struct SBuildJobResult
		{
			uint64_t m_Gen = 0;
			bool m_HasGeometry = false;
			SKeyboardGeometry m_Geometry;
			bool m_HasAtlas = false;
			SKeycapAtlasData m_Atlas;
		};

		bool EnsureResources(
			IGraphics *pGraphics,
			int TargetWidth,
			int TargetHeight,
			int SelectedDdnetKey,
			uint64_t BindRevision,
			const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo);
		void EnsureFontsLoaded();
		void StartWorkerIfNeeded();
		void StopWorker();
		void WorkerLoop();
		struct SCameraTargetPose
		{
			float m_Yaw = 0.48f;
			float m_Pitch = 0.64f;
			float m_Distance = 10.2f;
			vec3 m_Look = vec3(0.0f, 0.0f, 0.45f);
		};

		SCameraTargetPose ExpectedCameraPose(ECameraPresetId PresetId) const;
		void UploadGeometryMeshes(IGraphics *pGraphics);
		void UploadAtlasPixels(IGraphics *pGraphics, const SKeycapAtlasData &Atlas);
		void ApplyCameraPresetImmediate(ECameraPresetId PresetId);
		void ComputeCameraMatrices(int PixelW, int PixelH, TMat4 &OutViewProj, vec3 &OutCameraPos) const;

		EKeyboardModelId m_ModelId = EKeyboardModelId::PRO_75;
		EMaterialFinishId m_FinishId = EMaterialFinishId::OBSIDIAN;
		EMouseMoldId m_MouseMold = EMouseMoldId::RAPOO_MAX;
		EMouseFinishId m_MouseFinish = EMouseFinishId::MATCH_KEYBOARD;
		EStudioPresetId m_LightingPreset = EStudioPresetId::STUDIO;
		ECameraPresetId m_CameraPreset = ECameraPresetId::ISOMETRIC;
		ELegendMode m_LegendMode = ELegendMode::STANDARD;
		bool m_BacklightEnabled = true;
		SRgbProfile m_RgbProfile = DefaultRgbProfile();

		bool m_MeshDirty = true;
		bool m_AtlasDirty = true;
		bool m_BuildInFlight = false;
		uint64_t m_LastBindRevision = 0;
		int m_LastSelectedKeyForAtlas = -1;

		SKeyboardGeometry m_Geometry;
		IGraphics::CRenderTargetHandle m_Target;
		IGraphics::CTextureHandle m_AtlasTexture;
		int m_TargetWidth = 0;
		int m_TargetHeight = 0;
		int m_DeskMeshId = -1;
		int m_CaseMeshId = -1;
		int m_OledMeshId = -1;
		int m_PcbMeshId = -1;
		int m_PlateMeshId = -1;
		int m_SwitchMeshId = -1;
		int m_DiffuserMeshId = -1;
		int m_SkirtMeshId = -1;
		int m_TopMeshId = -1;
		int m_HaloMeshId = -1;
		int m_MouseCaseMeshId = -1;
		int m_MouseDiffuserMeshId = -1;
		int m_MousePcbMeshId = -1;
		int m_MouseSwitchMeshId = -1;
		int m_MouseSkirtMeshId = -1;
		int m_MouseTopMeshId = -1;
		uint32_t m_GraphicsResetVersion = 0;
		IStorage *m_pStorage = nullptr;
		ITextRender *m_pTextRender = nullptr;
		uint64_t m_LastTextFontRevision = 0;
		bool m_FontLoadedAttempted = false;
		std::vector<uint8_t> m_vAtlasFontBytes;
		int m_AtlasFontFaceIndex = 0;
		std::vector<uint8_t> m_vAtlasFallbackFontBytes;
		int m_AtlasFallbackFaceIndex = -1;

		std::mutex m_WorkerMutex;
		std::condition_variable m_WorkerCv;
		std::thread m_WorkerThread;
		bool m_WorkerStop = false;
		bool m_HasPendingJob = false;
		SBuildJobRequest m_PendingJob;
		bool m_HasCompletedJob = false;
		SBuildJobResult m_CompletedJob;
		std::atomic<uint64_t> m_LatestGen{0};

		bool m_CameraInitialized = false;
		float m_CamYaw = 0.48f;
		float m_CamPitch = 0.64f;
		float m_CamDistance = 10.2f;
		vec3 m_CamTarget = vec3(0.0f, 0.0f, 0.45f);
		float m_TargetYaw = 0.48f;
		float m_TargetPitch = 0.64f;
		float m_TargetDistance = 10.2f;
		vec3 m_TargetLook = vec3(0.0f, 0.0f, 0.45f);
		float m_ExplodedTarget = 0.0f;
		float m_ExplodedCurrent = 0.0f;
		float m_RgbTimeSec = 0.0f;

		bool m_PointerDownInside = false;
		bool m_DraggingOrbit = false;
		bool m_DraggingPan = false;
		float m_DragStartX = 0.0f;
		float m_DragStartY = 0.0f;
		float m_LastMouseX = 0.0f;
		float m_LastMouseY = 0.0f;
		int m_HoverKeyIndex = -1;
		bool m_HasValidViewProj = false;
		TMat4 m_LastViewProj = Mat4Identity();
		TMat4 m_LastAssemblyModel = Mat4Identity();

		std::array<float, IGraphics::S3DView::MAX_KEYS> m_aKeyPress{};
	};
} // namespace qm_keyboard3d

#endif
