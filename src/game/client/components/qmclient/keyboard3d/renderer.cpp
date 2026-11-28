#include "renderer.h"

#include <engine/keys.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace qm_keyboard3d
{
	namespace
	{
		void DeleteMeshSafe(IGraphics *pGraphics, int &MeshId)
		{
			if(pGraphics != nullptr && MeshId >= 0)
				pGraphics->DeleteMesh3D(MeshId);
			MeshId = -1;
		}
	} // namespace

	CKeyboard3DRenderer::~CKeyboard3DRenderer()
	{
		StopWorker();
	}

	void CKeyboard3DRenderer::SetStorage(IStorage *pStorage)
	{
		m_pStorage = pStorage;
	}

	void CKeyboard3DRenderer::SetTextRender(ITextRender *pTextRender)
	{
		if(m_pTextRender != pTextRender)
		{
			m_pTextRender = pTextRender;
			m_FontLoadedAttempted = false;
			m_LastTextFontRevision = 0;
		}
	}

	void CKeyboard3DRenderer::StartWorkerIfNeeded()
	{
		if(m_WorkerThread.joinable())
			return;
		m_WorkerStop = false;
		m_WorkerThread = std::thread(&CKeyboard3DRenderer::WorkerLoop, this);
	}

	void CKeyboard3DRenderer::StopWorker()
	{
		{
			const std::lock_guard<std::mutex> Lock(m_WorkerMutex);
			m_WorkerStop = true;
			m_HasPendingJob = false;
			m_HasCompletedJob = false;
		}
		m_WorkerCv.notify_all();
		if(m_WorkerThread.joinable())
			m_WorkerThread.join();
	}

	void CKeyboard3DRenderer::WorkerLoop()
	{
		for(;;)
		{
			SBuildJobRequest Job;
			{
				std::unique_lock<std::mutex> Lock(m_WorkerMutex);
				m_WorkerCv.wait(Lock, [this]() { return m_WorkerStop || m_HasPendingJob; });
				if(m_WorkerStop)
					return;
				Job = std::move(m_PendingJob);
				m_HasPendingJob = false;
			}

			// 若主线程已经提交更新一代请求，直接丢弃陈旧任务避免白算
			if(Job.m_Gen != m_LatestGen.load(std::memory_order_acquire))
				continue;

			SBuildJobResult Out;
			Out.m_Gen = Job.m_Gen;

			const SKeyboardGeometry *pGeomForAtlas = &Job.m_ExistingGeometry;
			if(Job.m_RebuildGeometry)
			{
				Out.m_HasGeometry = true;
				BuildKeyboardGeometry(Job.m_ModelId, Job.m_FinishId, Job.m_BacklightEnabled, Out.m_Geometry, Job.m_LightingPreset, Job.m_MouseMold, Job.m_MouseFinish);
				pGeomForAtlas = &Out.m_Geometry;
			}

			if(Job.m_Gen != m_LatestGen.load(std::memory_order_acquire))
				continue;

			if(!pGeomForAtlas->m_vKeys.empty())
			{
				const auto LookupBind = [&Job](const SKeyPlacement &Placement) -> SKeyBindVisualInfo {
					if(Placement.m_IsMouseButton)
					{
						for(const auto &Pair : Job.m_aMouseBindInfos)
						{
							if(Pair.first == Placement.m_DdnetKey)
								return Pair.second;
						}
						return SKeyBindVisualInfo{};
					}
					if(Placement.m_KeyIndex >= 0 && static_cast<size_t>(Placement.m_KeyIndex) < Job.m_vKeyBindInfos.size())
						return Job.m_vKeyBindInfos[static_cast<size_t>(Placement.m_KeyIndex)];
					return SKeyBindVisualInfo{};
				};
				Out.m_HasAtlas = true;
				BuildKeycapLegendAtlas(
					*pGeomForAtlas,
					Job.m_LegendMode,
					LookupBind,
					Out.m_Atlas,
					384,
					Job.m_vFontBytes.empty() ? nullptr : Job.m_vFontBytes.data(),
					Job.m_vFontBytes.size(),
					Job.m_vFallbackFontBytes.empty() ? nullptr : Job.m_vFallbackFontBytes.data(),
					Job.m_vFallbackFontBytes.size(),
					&Job.m_OledInfo,
					Job.m_FontFaceIndex,
					Job.m_FallbackFaceIndex);
			}

			if(Job.m_Gen != m_LatestGen.load(std::memory_order_acquire))
				continue;

			{
				const std::lock_guard<std::mutex> Lock(m_WorkerMutex);
				if(!m_WorkerStop && Out.m_Gen == m_LatestGen.load(std::memory_order_acquire))
				{
					m_CompletedJob = std::move(Out);
					m_HasCompletedJob = true;
				}
			}
		}
	}

	void CKeyboard3DRenderer::Release(IGraphics *pGraphics)
	{
		StopWorker();
		if(pGraphics != nullptr)
		{
			DeleteMeshSafe(pGraphics, m_DeskMeshId);
			DeleteMeshSafe(pGraphics, m_CaseMeshId);
			DeleteMeshSafe(pGraphics, m_OledMeshId);
			DeleteMeshSafe(pGraphics, m_PcbMeshId);
			DeleteMeshSafe(pGraphics, m_PlateMeshId);
			DeleteMeshSafe(pGraphics, m_SwitchMeshId);
			DeleteMeshSafe(pGraphics, m_DiffuserMeshId);
			DeleteMeshSafe(pGraphics, m_SkirtMeshId);
			DeleteMeshSafe(pGraphics, m_TopMeshId);
			DeleteMeshSafe(pGraphics, m_HaloMeshId);
			DeleteMeshSafe(pGraphics, m_MouseCaseMeshId);
			DeleteMeshSafe(pGraphics, m_MouseDiffuserMeshId);
			DeleteMeshSafe(pGraphics, m_MousePcbMeshId);
			DeleteMeshSafe(pGraphics, m_MouseSwitchMeshId);
			DeleteMeshSafe(pGraphics, m_MouseSkirtMeshId);
			DeleteMeshSafe(pGraphics, m_MouseTopMeshId);
			if(m_AtlasTexture.IsValid())
				pGraphics->UnloadTexture(&m_AtlasTexture);
			if(m_Target.IsValid())
				pGraphics->DestroyRenderTarget(&m_Target);
		}
		m_DeskMeshId = -1;
		m_CaseMeshId = -1;
		m_OledMeshId = -1;
		m_PcbMeshId = -1;
		m_PlateMeshId = -1;
		m_SwitchMeshId = -1;
		m_DiffuserMeshId = -1;
		m_SkirtMeshId = -1;
		m_TopMeshId = -1;
		m_HaloMeshId = -1;
		m_MouseCaseMeshId = -1;
		m_MouseDiffuserMeshId = -1;
		m_MousePcbMeshId = -1;
		m_MouseSwitchMeshId = -1;
		m_MouseSkirtMeshId = -1;
		m_MouseTopMeshId = -1;
		m_AtlasTexture.Invalidate();
		m_Target.Invalidate();
		m_TargetWidth = 0;
		m_TargetHeight = 0;
		m_MeshDirty = true;
		m_AtlasDirty = true;
		m_BuildInFlight = false;
		m_HoverKeyIndex = -1;
	}

	void CKeyboard3DRenderer::SetModel(EKeyboardModelId ModelId)
	{
		if(m_ModelId != ModelId)
		{
			m_ModelId = ModelId;
			m_MeshDirty = true;
			m_AtlasDirty = true;
			m_HoverKeyIndex = -1;
			m_aKeyPress.fill(0.0f);
		}
	}

	void CKeyboard3DRenderer::SetFinish(EMaterialFinishId FinishId)
	{
		if(m_FinishId != FinishId)
		{
			m_FinishId = FinishId;
			m_MeshDirty = true;
			m_AtlasDirty = true;
		}
	}

	void CKeyboard3DRenderer::SetMouseMold(EMouseMoldId MoldId)
	{
		if(m_MouseMold != MoldId)
		{
			m_MouseMold = MoldId;
			m_MeshDirty = true;
			m_HoverKeyIndex = -1;
			m_aKeyPress.fill(0.0f);
		}
	}

	void CKeyboard3DRenderer::SetMouseFinish(EMouseFinishId FinishId)
	{
		if(m_MouseFinish != FinishId)
		{
			m_MouseFinish = FinishId;
			m_MeshDirty = true;
		}
	}

	void CKeyboard3DRenderer::SetLightingPreset(EStudioPresetId PresetId)
	{
		if(m_LightingPreset != PresetId)
		{
			m_LightingPreset = PresetId;
			m_MeshDirty = true;
		}
	}

	CKeyboard3DRenderer::SCameraTargetPose CKeyboard3DRenderer::ExpectedCameraPose(ECameraPresetId PresetId) const
	{
		SCameraTargetPose Pose;
		if(PresetId == ECameraPresetId::MOUSE)
		{
			const vec3 MousePos = m_Geometry.m_vKeys.empty() ? vec3(6.2f, 0.0f, 0.15f) : m_Geometry.m_MouseCenter;
			Pose.m_Look = vec3(MousePos.x, 0.25f, MousePos.z);
			Pose.m_Yaw = 0.42f;
			Pose.m_Pitch = 0.62f;
			Pose.m_Distance = 4.3f / std::max(0.58f, m_Geometry.m_DistScale);
			return Pose;
		}
		const SCameraPresetSpec &Spec = CameraPresetSpec(PresetId);
		const vec3 Offset = Spec.m_Position - Spec.m_Target;
		const float Dist = std::max(3.0f, length(Offset));
		const float Horiz = std::sqrt(Offset.x * Offset.x + Offset.z * Offset.z);
		Pose.m_Yaw = std::atan2(Offset.x, Offset.z);
		// 俯仰角允许为负：相机要能绕到桌面以下看鼠标底面（脚贴、传感器、底壳）。
		// 下限 -1.25 rad ≈ -72°，再多就会穿过桌面看到外景。
		Pose.m_Pitch = std::clamp(std::atan2(Offset.y, std::max(0.01f, Horiz)), CAMERA_PITCH_MIN, CAMERA_PITCH_MAX);
		Pose.m_Distance = Dist;
		Pose.m_Look = Spec.m_Target;
		return Pose;
	}

	void CKeyboard3DRenderer::SetCameraPreset(ECameraPresetId PresetId)
	{
		m_CameraPreset = PresetId;
		const SCameraTargetPose Pose = ExpectedCameraPose(PresetId);
		m_TargetYaw = Pose.m_Yaw;
		m_TargetPitch = Pose.m_Pitch;
		m_TargetDistance = Pose.m_Distance;
		m_TargetLook = Pose.m_Look;
		m_CameraInitialized = true;
	}

	void CKeyboard3DRenderer::ResetCameraView()
	{
		SetCameraPreset(m_CameraPreset);
	}

	bool CKeyboard3DRenderer::IsCameraModified() const
	{
		if(!m_CameraInitialized)
			return false;
		const SCameraTargetPose Base = ExpectedCameraPose(m_CameraPreset);
		const auto AngleDiff = [](float A, float B) -> float {
			float D = std::fmod(A - B + 3.14159265f, 6.2831853f);
			if(D < 0.0f)
				D += 6.2831853f;
			return std::abs(D - 3.14159265f);
		};
		return AngleDiff(m_TargetYaw, Base.m_Yaw) > 0.025f ||
		       std::abs(m_TargetPitch - Base.m_Pitch) > 0.025f ||
		       std::abs(m_TargetDistance - Base.m_Distance) > 0.12f ||
		       length(m_TargetLook - Base.m_Look) > 0.06f;
	}

	void CKeyboard3DRenderer::ApplyCameraPresetImmediate(ECameraPresetId PresetId)
	{
		SetCameraPreset(PresetId);
		m_CamYaw = m_TargetYaw;
		m_CamPitch = m_TargetPitch;
		m_CamDistance = m_TargetDistance;
		m_CamTarget = m_TargetLook;
	}

	void CKeyboard3DRenderer::SetLegendMode(ELegendMode Mode)
	{
		if(m_LegendMode != Mode)
		{
			m_LegendMode = Mode;
			m_AtlasDirty = true;
		}
	}

	void CKeyboard3DRenderer::SetBacklightEnabled(bool Enabled)
	{
		if(m_BacklightEnabled != Enabled)
		{
			m_BacklightEnabled = Enabled;
			m_MeshDirty = true;
		}
	}

	void CKeyboard3DRenderer::SetExploded(float ExplodedTarget)
	{
		m_ExplodedTarget = std::clamp(ExplodedTarget, 0.0f, 1.0f);
	}

	void CKeyboard3DRenderer::SetRgbProfile(const SRgbProfile &Profile)
	{
		m_RgbProfile = Profile;
	}

	void CKeyboard3DRenderer::InvalidateAtlas()
	{
		m_AtlasDirty = true;
	}

	void CKeyboard3DRenderer::PulseKeyPress(int DdnetKey, float Strength)
	{
		const int KeyIndex = FindKeyIndexByDdnetKey(m_Geometry, DdnetKey);
		if(KeyIndex >= 0)
			PulseKeyIndexPress(KeyIndex, Strength);
	}

	void CKeyboard3DRenderer::PulseKeyIndexPress(int KeyIndex, float Strength)
	{
		if(KeyIndex >= 0 && KeyIndex < static_cast<int>(m_aKeyPress.size()))
			m_aKeyPress[KeyIndex] = std::max(m_aKeyPress[KeyIndex], std::clamp(Strength, 0.0f, 1.2f));
	}

	int CKeyboard3DRenderer::HoveredDdnetKey() const
	{
		if(m_HoverKeyIndex >= 0 && m_HoverKeyIndex < static_cast<int>(m_Geometry.m_vKeys.size()))
			return m_Geometry.m_vKeys[m_HoverKeyIndex].m_DdnetKey;
		return KEY_UNKNOWN;
	}

	void CKeyboard3DRenderer::ComputeCameraMatrices(int PixelW, int PixelH, TMat4 &OutViewProj, vec3 &OutCameraPos) const
	{
		const float Aspect = static_cast<float>(std::max(1, PixelW)) / static_cast<float>(std::max(1, PixelH));
		const float EffectiveDist = m_CamDistance * std::max(0.58f, m_Geometry.m_DistScale);
		const float CosP = std::cos(m_CamPitch);
		const float SinP = std::sin(m_CamPitch);
		const float SinY = std::sin(m_CamYaw);
		const float CosY = std::cos(m_CamYaw);
		OutCameraPos = m_CamTarget + vec3(EffectiveDist * CosP * SinY, EffectiveDist * SinP, EffectiveDist * CosP * CosY);
		const TMat4 ViewMat = Mat4LookAt(OutCameraPos, m_CamTarget, vec3(0.0f, 1.0f, 0.0f));
		const TMat4 ProjMat = Mat4Perspective(0.5934f, Aspect, 0.06f, 80.0f);
		OutViewProj = Mat4Multiply(ProjMat, ViewMat);
	}

	void CKeyboard3DRenderer::EnsureFontsLoaded()
	{
		if(m_pTextRender != nullptr)
		{
			const uint64_t Rev = m_pTextRender->GlyphAtlasRevision();
			if(Rev != m_LastTextFontRevision)
			{
				m_LastTextFontRevision = Rev;
				m_FontLoadedAttempted = false;
			}
		}
		if(!m_FontLoadedAttempted)
		{
			m_FontLoadedAttempted = true;
			std::vector<uint8_t> MainBytes;
			int MainIdx = 0;
			std::vector<uint8_t> CjkBytes;
			int CjkIdx = -1;
			if(m_pTextRender != nullptr && m_pTextRender->QmCopyActiveFontBytes(MainBytes, MainIdx, CjkBytes, CjkIdx))
			{
				m_vAtlasFontBytes = std::move(MainBytes);
				m_AtlasFontFaceIndex = MainIdx;
				m_vAtlasFallbackFontBytes = std::move(CjkBytes);
				m_AtlasFallbackFaceIndex = CjkIdx;
			}
			else if(m_pStorage != nullptr)
			{
				const auto LoadFirstAvailable = [this](const char *const *apCandidates, size_t Count, std::vector<uint8_t> &OutBytes) {
					for(size_t i = 0; i < Count; ++i)
					{
						void *pRaw = nullptr;
						unsigned RawLen = 0;
						if(m_pStorage->ReadFile(apCandidates[i], IStorage::TYPE_ALL, &pRaw, &RawLen) && pRaw != nullptr && RawLen > 0)
						{
							const auto *pBytes = static_cast<const uint8_t *>(pRaw);
							OutBytes.assign(pBytes, pBytes + RawLen);
							std::free(pRaw);
							return;
						}
						std::free(pRaw);
					}
				};
				if(m_vAtlasFontBytes.empty())
				{
					static constexpr const char *s_apFontCandidates[] = {
						"fonts/Poppins/Poppins-Bold.ttf",
						"fonts/Inter/Inter_24pt-SemiBold.ttf",
						"fonts/DejaVuSans.ttf",
					};
					LoadFirstAvailable(s_apFontCandidates, std::size(s_apFontCandidates), m_vAtlasFontBytes);
					m_AtlasFontFaceIndex = 0;
				}
				if(m_vAtlasFallbackFontBytes.empty())
				{
					static constexpr const char *s_apFallbackCandidates[] = {
						"fonts/SourceHanSans.ttc",
						"fonts/DejaVuSans.ttf",
					};
					LoadFirstAvailable(s_apFallbackCandidates, std::size(s_apFallbackCandidates), m_vAtlasFallbackFontBytes);
					m_AtlasFallbackFaceIndex = -1;
				}
			}
		}
	}

	void CKeyboard3DRenderer::UploadGeometryMeshes(IGraphics *pGraphics)
	{
		DeleteMeshSafe(pGraphics, m_DeskMeshId);
		DeleteMeshSafe(pGraphics, m_CaseMeshId);
		DeleteMeshSafe(pGraphics, m_OledMeshId);
		DeleteMeshSafe(pGraphics, m_PcbMeshId);
		DeleteMeshSafe(pGraphics, m_PlateMeshId);
		DeleteMeshSafe(pGraphics, m_SwitchMeshId);
		DeleteMeshSafe(pGraphics, m_DiffuserMeshId);
		DeleteMeshSafe(pGraphics, m_SkirtMeshId);
		DeleteMeshSafe(pGraphics, m_TopMeshId);
		DeleteMeshSafe(pGraphics, m_HaloMeshId);
		DeleteMeshSafe(pGraphics, m_MouseCaseMeshId);
		DeleteMeshSafe(pGraphics, m_MouseDiffuserMeshId);
		DeleteMeshSafe(pGraphics, m_MousePcbMeshId);
		DeleteMeshSafe(pGraphics, m_MouseSwitchMeshId);
		DeleteMeshSafe(pGraphics, m_MouseSkirtMeshId);
		DeleteMeshSafe(pGraphics, m_MouseTopMeshId);

		if(!m_Geometry.m_vDeskVertices.empty())
			m_DeskMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vDeskVertices.data(), static_cast<int>(m_Geometry.m_vDeskVertices.size()));
		if(!m_Geometry.m_vCaseVertices.empty())
			m_CaseMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vCaseVertices.data(), static_cast<int>(m_Geometry.m_vCaseVertices.size()));
		if(!m_Geometry.m_vOledScreenVertices.empty())
			m_OledMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vOledScreenVertices.data(), static_cast<int>(m_Geometry.m_vOledScreenVertices.size()));
		if(!m_Geometry.m_vPcbVertices.empty())
			m_PcbMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vPcbVertices.data(), static_cast<int>(m_Geometry.m_vPcbVertices.size()));
		if(!m_Geometry.m_vPlateVertices.empty())
			m_PlateMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vPlateVertices.data(), static_cast<int>(m_Geometry.m_vPlateVertices.size()));
		if(!m_Geometry.m_vSwitchVertices.empty())
			m_SwitchMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vSwitchVertices.data(), static_cast<int>(m_Geometry.m_vSwitchVertices.size()));
		if(!m_Geometry.m_vDiffuserVertices.empty())
			m_DiffuserMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vDiffuserVertices.data(), static_cast<int>(m_Geometry.m_vDiffuserVertices.size()));
		if(!m_Geometry.m_vKeySkirtVertices.empty())
			m_SkirtMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vKeySkirtVertices.data(), static_cast<int>(m_Geometry.m_vKeySkirtVertices.size()));
		if(!m_Geometry.m_vKeyTopVertices.empty())
			m_TopMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vKeyTopVertices.data(), static_cast<int>(m_Geometry.m_vKeyTopVertices.size()));
		if(!m_Geometry.m_vRgbHaloVertices.empty())
			m_HaloMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vRgbHaloVertices.data(), static_cast<int>(m_Geometry.m_vRgbHaloVertices.size()));
		if(!m_Geometry.m_vMouseCaseVertices.empty())
			m_MouseCaseMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vMouseCaseVertices.data(), static_cast<int>(m_Geometry.m_vMouseCaseVertices.size()));
		if(!m_Geometry.m_vMouseDiffuserVertices.empty())
			m_MouseDiffuserMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vMouseDiffuserVertices.data(), static_cast<int>(m_Geometry.m_vMouseDiffuserVertices.size()));
		if(!m_Geometry.m_vMousePcbVertices.empty())
			m_MousePcbMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vMousePcbVertices.data(), static_cast<int>(m_Geometry.m_vMousePcbVertices.size()));
		if(!m_Geometry.m_vMouseSwitchVertices.empty())
			m_MouseSwitchMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vMouseSwitchVertices.data(), static_cast<int>(m_Geometry.m_vMouseSwitchVertices.size()));
		if(!m_Geometry.m_vMouseSkirtVertices.empty())
			m_MouseSkirtMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vMouseSkirtVertices.data(), static_cast<int>(m_Geometry.m_vMouseSkirtVertices.size()));
		if(!m_Geometry.m_vMouseTopVertices.empty())
			m_MouseTopMeshId = pGraphics->CreateMesh3D(m_Geometry.m_vMouseTopVertices.data(), static_cast<int>(m_Geometry.m_vMouseTopVertices.size()));
	}

	void CKeyboard3DRenderer::UploadAtlasPixels(IGraphics *pGraphics, const SKeycapAtlasData &Atlas)
	{
		if(m_AtlasTexture.IsValid())
			pGraphics->UnloadTexture(&m_AtlasTexture);
		if(Atlas.m_Width > 0 && Atlas.m_Height > 0 && !Atlas.m_vRgba.empty())
		{
			CImageInfo Image;
			Image.m_Width = Atlas.m_Width;
			Image.m_Height = Atlas.m_Height;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			Image.m_pData = const_cast<uint8_t *>(Atlas.m_vRgba.data());
			m_AtlasTexture = pGraphics->LoadTextureRaw(Image, 0, "qm_keycap_atlas");
		}
	}

	bool CKeyboard3DRenderer::EnsureResources(
		IGraphics *pGraphics,
		int TargetWidth,
		int TargetHeight,
		int SelectedDdnetKey,
		uint64_t BindRevision,
		const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo)
	{
		if(pGraphics == nullptr || !pGraphics->HasRender3D())
			return false;

		const uint32_t ResetVersion = pGraphics->GraphicsResourcesResetVersion();
		if(m_GraphicsResetVersion != ResetVersion)
		{
			m_Target.Invalidate();
			m_AtlasTexture.Invalidate();
			m_TargetWidth = 0;
			m_TargetHeight = 0;
			m_DeskMeshId = -1;
			m_CaseMeshId = -1;
			m_OledMeshId = -1;
			m_PcbMeshId = -1;
			m_PlateMeshId = -1;
			m_SwitchMeshId = -1;
			m_DiffuserMeshId = -1;
			m_SkirtMeshId = -1;
			m_TopMeshId = -1;
			m_HaloMeshId = -1;
			m_MouseCaseMeshId = -1;
			m_MouseDiffuserMeshId = -1;
			m_MousePcbMeshId = -1;
			m_MouseSwitchMeshId = -1;
			m_MouseSkirtMeshId = -1;
			m_MouseTopMeshId = -1;
			m_MeshDirty = true;
			m_AtlasDirty = true;
			m_BuildInFlight = false;
			m_GraphicsResetVersion = ResetVersion;
		}

		if(!m_Target.IsValid() || m_TargetWidth != TargetWidth || m_TargetHeight != TargetHeight)
		{
			if(m_Target.IsValid())
				pGraphics->DestroyRenderTarget(&m_Target);
			const int Samples = pGraphics->IsMultisampleRenderTargetSupported() ? std::min(4, std::max(1, pGraphics->MaxMultisampleRenderTargetSamples())) : 1;
			m_Target = pGraphics->CreateRenderTargetWithDepth(TargetWidth, TargetHeight, Samples);
			if(!m_Target.IsValid() && Samples > 1)
				m_Target = pGraphics->CreateRenderTargetWithDepth(TargetWidth, TargetHeight, 1);
			if(!m_Target.IsValid())
				m_Target = pGraphics->CreateRenderTargetWithDepth(std::max(128, TargetWidth / 2), std::max(128, TargetHeight / 2), 1);
			if(!m_Target.IsValid())
			{
				m_TargetWidth = 0;
				m_TargetHeight = 0;
				return false;
			}
			m_TargetWidth = TargetWidth;
			m_TargetHeight = TargetHeight;
		}

		// 消费后台 worker 已计算完的网格/图集，仅在主线程做轻量级 GPU 上传
		{
			SBuildJobResult Completed;
			bool HasCompleted = false;
			{
				const std::lock_guard<std::mutex> Lock(m_WorkerMutex);
				if(m_HasCompletedJob)
				{
					Completed = std::move(m_CompletedJob);
					m_HasCompletedJob = false;
					HasCompleted = true;
				}
			}
			if(HasCompleted && Completed.m_Gen == m_LatestGen.load(std::memory_order_acquire))
			{
				m_BuildInFlight = false;
				if(Completed.m_HasGeometry)
				{
					const float OldScale = m_Geometry.m_DistScale;
					const bool WasAtPreset = !IsCameraModified();
					m_Geometry = std::move(Completed.m_Geometry);
					if(!m_CameraInitialized)
					{
						ApplyCameraPresetImmediate(m_CameraPreset);
					}
					else if(WasAtPreset)
					{
						SetCameraPreset(m_CameraPreset);
					}
					else if(std::abs(OldScale - m_Geometry.m_DistScale) > 0.01f)
					{
						const SCameraTargetPose Pose = ExpectedCameraPose(m_CameraPreset);
						m_CamTarget = Pose.m_Look;
						m_TargetLook = Pose.m_Look;
					}
					UploadGeometryMeshes(pGraphics);
				}
				if(Completed.m_HasAtlas)
					UploadAtlasPixels(pGraphics, Completed.m_Atlas);
			}
		}

		const bool FontRevisionChanged = (m_pTextRender != nullptr && m_pTextRender->GlyphAtlasRevision() != m_LastTextFontRevision);
		const bool BindChanged = (m_LastBindRevision != BindRevision);
		const bool NeedGeometry = m_MeshDirty || m_Geometry.m_ModelId != m_ModelId || m_Geometry.m_FinishId != m_FinishId || m_Geometry.m_MouseMold != m_MouseMold || m_Geometry.m_MouseFinish != m_MouseFinish || m_Geometry.m_LightingPreset != m_LightingPreset || m_Geometry.m_vKeys.empty();
		const bool NeedAtlas = m_AtlasDirty || BindChanged || FontRevisionChanged || (!m_AtlasTexture.IsValid() && !m_BuildInFlight);
		if(m_MeshDirty || m_AtlasDirty || BindChanged || FontRevisionChanged || (NeedGeometry && !m_BuildInFlight) || NeedAtlas)
		{
			EnsureFontsLoaded();
			StartWorkerIfNeeded();

			const SKeyboardModelSpec Spec = BuildKeyboardModelSpec(m_ModelId);
			const size_t KeyCount = std::min<size_t>(Spec.m_vKeys.size(), IGraphics::S3DView::MAX_KEYS);
			std::vector<SKeyBindVisualInfo> vBindSnapshots(KeyCount);
			SOledDisplayInfo OledInfo;
			for(size_t Idx = 0; Idx < KeyCount; ++Idx)
			{
				SKeyPlacement Temp;
				Temp.m_KeyIndex = static_cast<int>(Idx);
				Temp.m_DdnetKey = Spec.m_vKeys[Idx].m_DdnetKey;
				Temp.m_Def = Spec.m_vKeys[Idx];
				if(QueryBindInfo)
					vBindSnapshots[Idx] = QueryBindInfo(Temp);
				if(vBindSnapshots[Idx].m_Bound)
					++OledInfo.m_BoundKeyCount;
				if(Temp.m_DdnetKey != KEY_UNKNOWN && Temp.m_DdnetKey == SelectedDdnetKey)
					OledInfo.m_SelectedKeyLabel = ResolveKeyDisplayLegend(Temp, m_LegendMode, m_ModelId);
			}

			static constexpr int s_aMouseKeys[7] = {
				KEY_MOUSE_1,
				KEY_MOUSE_2,
				KEY_MOUSE_WHEEL_UP,
				KEY_MOUSE_3,
				KEY_MOUSE_WHEEL_DOWN,
				KEY_MOUSE_5,
				KEY_MOUSE_4,
			};
			std::array<std::pair<int, SKeyBindVisualInfo>, 7> aMouseBindInfos{};
			for(size_t i = 0; i < std::size(s_aMouseKeys); ++i)
			{
				SKeyPlacement MousePlacement;
				MousePlacement.m_KeyIndex = static_cast<int>(KeyCount + i);
				MousePlacement.m_DdnetKey = s_aMouseKeys[i];
				MousePlacement.m_IsMouseButton = true;
				MousePlacement.m_Def.m_DdnetKey = s_aMouseKeys[i];
				aMouseBindInfos[i].first = s_aMouseKeys[i];
				if(QueryBindInfo)
					aMouseBindInfos[i].second = QueryBindInfo(MousePlacement);
				if(aMouseBindInfos[i].second.m_Bound)
					++OledInfo.m_BoundKeyCount;
				if(s_aMouseKeys[i] == SelectedDdnetKey)
					OledInfo.m_SelectedKeyLabel = ResolveKeyDisplayLegend(MousePlacement, m_LegendMode, m_ModelId);
			}

			SBuildJobRequest Req;
			Req.m_Gen = m_LatestGen.fetch_add(1, std::memory_order_acq_rel) + 1;
			Req.m_RebuildGeometry = NeedGeometry;
			Req.m_ModelId = m_ModelId;
			Req.m_FinishId = m_FinishId;
			Req.m_MouseMold = m_MouseMold;
			Req.m_MouseFinish = m_MouseFinish;
			Req.m_LightingPreset = m_LightingPreset;
			Req.m_BacklightEnabled = m_BacklightEnabled;
			Req.m_LegendMode = m_LegendMode;
			Req.m_vFontBytes = m_vAtlasFontBytes;
			Req.m_FontFaceIndex = m_AtlasFontFaceIndex;
			Req.m_vFallbackFontBytes = m_vAtlasFallbackFontBytes;
			Req.m_FallbackFaceIndex = m_AtlasFallbackFaceIndex;
			Req.m_vKeyBindInfos = std::move(vBindSnapshots);
			Req.m_aMouseBindInfos = aMouseBindInfos;
			Req.m_OledInfo = std::move(OledInfo);
			if(!NeedGeometry)
			{
				Req.m_ExistingGeometry.m_ModelId = m_Geometry.m_ModelId;
				Req.m_ExistingGeometry.m_FinishId = m_Geometry.m_FinishId;
				Req.m_ExistingGeometry.m_MouseMold = m_Geometry.m_MouseMold;
				Req.m_ExistingGeometry.m_MouseFinish = m_Geometry.m_MouseFinish;
				Req.m_ExistingGeometry.m_LightingPreset = m_Geometry.m_LightingPreset;
				Req.m_ExistingGeometry.m_HasOledDisplay = m_Geometry.m_HasOledDisplay;
				Req.m_ExistingGeometry.m_OledUvU0 = m_Geometry.m_OledUvU0;
				Req.m_ExistingGeometry.m_OledUvV0 = m_Geometry.m_OledUvV0;
				Req.m_ExistingGeometry.m_OledUvU1 = m_Geometry.m_OledUvU1;
				Req.m_ExistingGeometry.m_OledUvV1 = m_Geometry.m_OledUvV1;
				Req.m_ExistingGeometry.m_vKeys = m_Geometry.m_vKeys;
			}

			{
				const std::lock_guard<std::mutex> Lock(m_WorkerMutex);
				m_PendingJob = std::move(Req);
				m_HasPendingJob = true;
				m_HasCompletedJob = false;
			}
			m_WorkerCv.notify_one();

			m_MeshDirty = false;
			m_AtlasDirty = false;
			m_LastBindRevision = BindRevision;
			m_BuildInFlight = true;
		}

		return m_CaseMeshId >= 0 && m_TopMeshId >= 0;
	}

	SViewportInteractionResult CKeyboard3DRenderer::HandlePointer(
		const CUIRect &ViewportRect,
		float MouseX,
		float MouseY,
		bool MouseDown,
		bool MousePressed,
		bool MouseReleased,
		float WheelDelta,
		bool AllowInput,
		bool RightMouseDown,
		bool MiddleMouseDown)
	{
		SViewportInteractionResult Result;
		if(!AllowInput || ViewportRect.w <= 2.0f || ViewportRect.h <= 2.0f)
		{
			m_HoverKeyIndex = -1;
			m_PointerDownInside = false;
			m_DraggingOrbit = false;
			m_DraggingPan = false;
			return Result;
		}

		const bool Inside = MouseX >= ViewportRect.x && MouseX <= ViewportRect.x + ViewportRect.w &&
				    MouseY >= ViewportRect.y && MouseY <= ViewportRect.y + ViewportRect.h;

		if(Inside && std::abs(WheelDelta) > 0.01f)
		{
			m_TargetDistance = std::clamp(m_TargetDistance * (WheelDelta > 0.0f ? 0.86f : 1.16f), 1.8f, 28.0f);
			Result.m_OrbitedOrZoomed = true;
		}

		const bool PanButtonDown = RightMouseDown || MiddleMouseDown;
		if(PanButtonDown)
		{
			if(!m_DraggingPan && Inside)
			{
				m_DraggingPan = true;
				m_LastMouseX = MouseX;
				m_LastMouseY = MouseY;
			}
			else if(m_DraggingPan)
			{
				const float Dx = MouseX - m_LastMouseX;
				const float Dy = MouseY - m_LastMouseY;
				if(std::abs(Dx) > 0.01f || std::abs(Dy) > 0.01f)
				{
					const float PanScale = 0.0022f * m_TargetDistance;
					const float CosY = std::cos(m_CamYaw);
					const float SinY = std::sin(m_CamYaw);
					const vec3 RightAxis(CosY, 0.0f, -SinY);
					const vec3 ForwardXZ(-SinY, 0.0f, -CosY);
					m_TargetLook = m_TargetLook - RightAxis * (Dx * PanScale) - ForwardXZ * (Dy * PanScale);
					m_TargetLook.x = std::clamp(m_TargetLook.x, -6.0f, 9.5f);
					m_TargetLook.z = std::clamp(m_TargetLook.z, -4.0f, 4.0f);
					Result.m_OrbitedOrZoomed = true;
				}
				m_LastMouseX = MouseX;
				m_LastMouseY = MouseY;
			}
		}
		else
		{
			m_DraggingPan = false;
		}

		if(MousePressed && Inside)
		{
			m_PointerDownInside = true;
			m_DraggingOrbit = false;
			m_DragStartX = MouseX;
			m_DragStartY = MouseY;
			m_LastMouseX = MouseX;
			m_LastMouseY = MouseY;
		}

		if(m_PointerDownInside && MouseDown)
		{
			const float TotalDist = std::hypot(MouseX - m_DragStartX, MouseY - m_DragStartY);
			if(TotalDist > 4.0f)
				m_DraggingOrbit = true;
			if(m_DraggingOrbit)
			{
				const float Dx = MouseX - m_LastMouseX;
				const float Dy = MouseY - m_LastMouseY;
				m_TargetYaw -= Dx * 0.0085f;
				m_TargetPitch = std::clamp(m_TargetPitch + Dy * 0.0075f, CAMERA_PITCH_MIN, CAMERA_PITCH_MAX);
				Result.m_OrbitedOrZoomed = true;
			}
			m_LastMouseX = MouseX;
			m_LastMouseY = MouseY;
		}

		if((Inside || m_PointerDownInside) && !m_DraggingOrbit && !m_DraggingPan && m_HasValidViewProj)
		{
			const float NdcX = ((MouseX - ViewportRect.x) / ViewportRect.w) * 2.0f - 1.0f;
			const float NdcY = 1.0f - ((MouseY - ViewportRect.y) / ViewportRect.h) * 2.0f;
			vec3 RayOrigin, RayDir;
			if(ScreenToWorldRay(m_LastViewProj, NdcX, NdcY, RayOrigin, RayDir))
			{
				const TMat4 KeycapModel = Mat4Multiply(m_LastAssemblyModel, Mat4Translate(vec3(0.0f, 1.85f * m_ExplodedCurrent, 0.0f)));
				m_HoverKeyIndex = Inside ? PickKeyByWorldRay(m_Geometry, RayOrigin, RayDir, KeycapModel, m_aKeyPress.data(), 0.075f, 0.78f * m_ExplodedCurrent) : -1;
			}
			else
				m_HoverKeyIndex = -1;
		}
		else if(!Inside)
		{
			m_HoverKeyIndex = -1;
		}

		if(MouseReleased)
		{
			if(m_PointerDownInside && !m_DraggingOrbit && Inside && m_HoverKeyIndex >= 0 && m_HoverKeyIndex < static_cast<int>(m_Geometry.m_vKeys.size()))
			{
				const auto &Key = m_Geometry.m_vKeys[m_HoverKeyIndex];
				PulseKeyIndexPress(m_HoverKeyIndex, 1.0f);
				Result.m_KeyClicked = true;
				Result.m_ClickedKeyIndex = m_HoverKeyIndex;
				Result.m_ClickedDdnetKey = Key.m_DdnetKey;
			}
			m_PointerDownInside = false;
			m_DraggingOrbit = false;
		}

		Result.m_HoveredKeyIndex = m_HoverKeyIndex;
		Result.m_HoveredDdnetKey = HoveredDdnetKey();
		return Result;
	}

	void CKeyboard3DRenderer::Render(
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
		float CornerSeam)
	{
		if(pGraphics == nullptr || Rect.w <= 1.0f || Rect.h <= 1.0f || !pGraphics->HasRender3D())
			return;

		const int SelectedKeyIdx = FindKeyIndexByDdnetKey(m_Geometry, SelectedDdnetKey);
		if(m_LastSelectedKeyForAtlas != SelectedKeyIdx)
		{
			m_LastSelectedKeyForAtlas = SelectedKeyIdx;
			m_AtlasDirty = true;
		}

		if(InteractivePass)
		{
			const float Dt = std::clamp(FrameDt, 0.0f, 0.05f);
			m_RgbTimeSec += Dt;
			// 高阻尼响应旋转与平移，消除慢速拖尾残影感；爆炸视图保持顺滑过渡
			const float CamDamp = 1.0f - std::exp(-Dt * 26.0f);
			const float MorphDamp = 1.0f - std::exp(-Dt * 15.0f);
			m_CamYaw += (m_TargetYaw - m_CamYaw) * CamDamp;
			m_CamPitch += (m_TargetPitch - m_CamPitch) * CamDamp;
			m_CamDistance += (m_TargetDistance - m_CamDistance) * CamDamp;
			m_CamTarget = m_CamTarget + (m_TargetLook - m_CamTarget) * CamDamp;
			m_ExplodedCurrent += (m_ExplodedTarget - m_ExplodedCurrent) * MorphDamp;

			const float KeyDecay = 1.0f - std::exp(-Dt * 18.0f);
			for(float &Press : m_aKeyPress)
			{
				Press *= (1.0f - KeyDecay);
				if(Press < 0.002f)
					Press = 0.0f;
			}
		}

		float ScreenX0 = 0.0f, ScreenY0 = 0.0f, ScreenX1 = 1.0f, ScreenY1 = 1.0f;
		pGraphics->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		const float ScreenSpanW = std::max(1.0f, ScreenX1 - ScreenX0);
		const float ScreenSpanH = std::max(1.0f, ScreenY1 - ScreenY0);
		const int BasePixelW = std::clamp(static_cast<int>(std::round(Rect.w * static_cast<float>(pGraphics->ScreenWidth()) / ScreenSpanW)), 128, 2560);
		const int BasePixelH = std::clamp(static_cast<int>(std::round(Rect.h * static_cast<float>(pGraphics->ScreenHeight()) / ScreenSpanH)), 128, 1600);
		const int Samples = pGraphics->IsMultisampleRenderTargetSupported() ? std::min(4, std::max(1, pGraphics->MaxMultisampleRenderTargetSamples())) : 1;
		// 即使未开启 gfx_fsaa，也在离屏 RenderTarget 启用超采样抗锯齿（SSAA），保证边缘倒角与小字号丝滑锐利。
		const float SuperSample = Samples > 1 ? 1.5f : 2.0f;
		const int PixelW = std::clamp(static_cast<int>(std::round(static_cast<float>(BasePixelW) * SuperSample)), 256, 3840);
		const int PixelH = std::clamp(static_cast<int>(std::round(static_cast<float>(BasePixelH) * SuperSample)), 256, 2160);

		if(!EnsureResources(pGraphics, PixelW, PixelH, SelectedDdnetKey, BindRevision, QueryBindInfo))
			return;

		const SStudioPresetSpec &Studio = StudioPresetSpec(m_LightingPreset);
		if(pGraphics->BeginRenderTarget(m_Target, Studio.m_Backdrop))
		{
			TMat4 ViewProj{};
			vec3 CameraPos{};
			ComputeCameraMatrices(PixelW, PixelH, ViewProj, CameraPos);

			const TMat4 AssemblyTilt = Mat4Multiply(Mat4Translate(vec3(0.0f, m_Geometry.m_AssemblyOffsetY, 0.0f)), Mat4RotateX(m_Geometry.m_TiltRad));
			m_LastViewProj = ViewProj;
			m_LastAssemblyModel = AssemblyTilt;
			m_HasValidViewProj = true;

			IGraphics::S3DView View{};
			View.m_aViewProj = ViewProj;
			View.m_CameraPos = CameraPos;
			View.m_LightDir = Studio.m_LightDir;
			View.m_LightColor = Studio.m_LightColor;
			View.m_SkyColor = Studio.m_SkyColor;
			View.m_GroundColor = Studio.m_GroundColor;
			View.m_Exposure = Studio.m_Exposure;
			View.m_PressScale = 0.075f;
			View.m_KeyBrightness = (m_BacklightEnabled && m_RgbProfile.m_Enabled) ? 1.15f : 0.0f;
			View.m_HoverKey = m_HoverKeyIndex;
			View.m_SelectedKey = FindKeyIndexByDdnetKey(m_Geometry, SelectedDdnetKey);
			View.m_AtlasTexture = m_AtlasTexture;
			View.m_KeyCount = static_cast<int>(m_Geometry.m_vKeys.size());
			View.m_aKeyPress = m_aKeyPress;

			for(const SKeyPlacement &Placement : m_Geometry.m_vKeys)
			{
				if(m_BacklightEnabled && m_RgbProfile.m_Enabled)
				{
					const SRgbZoneConfig &Zone = m_RgbProfile.m_aZones[static_cast<size_t>(Placement.m_RgbZone)];
					const vec3 Rgb = EvaluateZoneRgb(Zone, m_RgbProfile.m_MasterBrightness, m_RgbTimeSec, Placement.m_NormX);
					View.m_aKeyColor[Placement.m_KeyIndex] = vec4(Rgb.x, Rgb.y, Rgb.z, 1.0f);
				}
				else
				{
					View.m_aKeyColor[Placement.m_KeyIndex] = vec4(0.0f, 0.0f, 0.0f, 0.0f);
				}
			}

			if(pGraphics->Begin3D(View))
			{
				const auto MakeModelWithYOffset = [&](float ExtraY) -> TMat4 {
					return Mat4Multiply(AssemblyTilt, Mat4Translate(vec3(0.0f, ExtraY, 0.0f)));
				};

				// 0. 影棚桌垫与接触阴影（平置桌面 y = 0）
				IGraphics::S3DMeshDrawOptions BaseOptions{};
				BaseOptions.m_aModel = Mat4Identity();
				BaseOptions.m_DepthTest = true;
				BaseOptions.m_DepthWrite = true;
				BaseOptions.m_Additive = false;
				BaseOptions.m_CullBackface = true;
				BaseOptions.m_UseAtlas = false;
				if(m_DeskMeshId >= 0)
					pGraphics->DrawMesh3D(m_DeskMeshId, BaseOptions);

				// 1. CNC 底座/边框/旋钮与 OLED 动态屏
				IGraphics::S3DMeshDrawOptions CaseOptions = BaseOptions;
				CaseOptions.m_aModel = AssemblyTilt;
				pGraphics->DrawMesh3D(m_CaseMeshId, CaseOptions);
				if(m_OledMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions OledOptions = CaseOptions;
					OledOptions.m_UseAtlas = m_AtlasTexture.IsValid();
					pGraphics->DrawMesh3D(m_OledMeshId, OledOptions);
				}

				// 2. 亚克力导光中框（爆炸视图中与底座轻微分层）
				if(m_DiffuserMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions DiffOptions = CaseOptions;
					DiffOptions.m_aModel = MakeModelWithYOffset(0.20f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_DiffuserMeshId, DiffOptions);
				}

				// 3. 热插拔 PCB、定位板（含烘焙 AO）与机械轴体（按爆炸图层次分离）
				if(m_PcbMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions PcbOptions = CaseOptions;
					PcbOptions.m_aModel = MakeModelWithYOffset(0.42f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_PcbMeshId, PcbOptions);
				}
				if(m_PlateMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions PlateOptions = CaseOptions;
					PlateOptions.m_aModel = MakeModelWithYOffset(0.85f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_PlateMeshId, PlateOptions);
				}
				if(m_SwitchMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions SwitchOptions = CaseOptions;
					SwitchOptions.m_aModel = MakeModelWithYOffset(1.28f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_SwitchMeshId, SwitchOptions);
				}

				// 4. 注塑键帽裙边 + 带 FreeType 烘培图集的指腹顶面
				const float KeycapExplodeY = 1.85f * m_ExplodedCurrent;
				if(m_SkirtMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions SkirtOptions = CaseOptions;
					SkirtOptions.m_aModel = MakeModelWithYOffset(KeycapExplodeY);
					SkirtOptions.m_UseAtlas = false;
					pGraphics->DrawMesh3D(m_SkirtMeshId, SkirtOptions);
				}
				if(m_TopMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions TopOptions = CaseOptions;
					TopOptions.m_aModel = MakeModelWithYOffset(KeycapExplodeY);
					TopOptions.m_UseAtlas = m_AtlasTexture.IsValid();
					pGraphics->DrawMesh3D(m_TopMeshId, TopOptions);
				}

				// 4.5 桌面右侧 5 键人体工学游戏鼠标（平置桌面，支持爆炸图壳层分离与 M1~M5/滚轮拾取）
				const auto MakeMouseModelWithYOffset = [](float ExtraY) -> TMat4 {
					return Mat4Translate(vec3(0.0f, ExtraY, 0.0f));
				};
				if(m_MouseCaseMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions MouseBase = BaseOptions;
					MouseBase.m_aModel = Mat4Identity();
					pGraphics->DrawMesh3D(m_MouseCaseMeshId, MouseBase);
				}
				if(m_MouseDiffuserMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions MouseDiff = BaseOptions;
					MouseDiff.m_aModel = MakeMouseModelWithYOffset(0.15f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_MouseDiffuserMeshId, MouseDiff);
				}
				if(m_MousePcbMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions MousePcb = BaseOptions;
					MousePcb.m_aModel = MakeMouseModelWithYOffset(0.32f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_MousePcbMeshId, MousePcb);
				}
				if(m_MouseSwitchMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions MouseSw = BaseOptions;
					MouseSw.m_aModel = MakeMouseModelWithYOffset(0.50f * m_ExplodedCurrent);
					pGraphics->DrawMesh3D(m_MouseSwitchMeshId, MouseSw);
				}
				const float MouseShellExplodeY = 0.78f * m_ExplodedCurrent;
				if(m_MouseSkirtMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions MouseSkirt = BaseOptions;
					MouseSkirt.m_aModel = MakeMouseModelWithYOffset(MouseShellExplodeY);
					MouseSkirt.m_UseAtlas = false;
					pGraphics->DrawMesh3D(m_MouseSkirtMeshId, MouseSkirt);
				}
				if(m_MouseTopMeshId >= 0)
				{
					IGraphics::S3DMeshDrawOptions MouseTop = BaseOptions;
					MouseTop.m_aModel = MakeMouseModelWithYOffset(MouseShellExplodeY);
					// 鼠标不贴键帽图集：它上面只有滚轮上下两片垫片，没有任何
					// M1/M2 或 bind 文本。图集那一份只服务键盘键帽。
					MouseTop.m_UseAtlas = false;
					pGraphics->DrawMesh3D(m_MouseTopMeshId, MouseTop);
				}

				// 5. 每键独立 RGB 底部漫射光晕（深度测试开启但不写深度，透明叠加在定位板上）
				if(m_HaloMeshId >= 0 && m_BacklightEnabled && m_RgbProfile.m_Enabled)
				{
					IGraphics::S3DMeshDrawOptions HaloOptions{};
					HaloOptions.m_aModel = MakeModelWithYOffset(0.85f * m_ExplodedCurrent);
					HaloOptions.m_DepthTest = true;
					HaloOptions.m_DepthWrite = false;
					HaloOptions.m_Additive = true;
					HaloOptions.m_CullBackface = false;
					HaloOptions.m_UseAtlas = false;
					pGraphics->DrawMesh3D(m_HaloMeshId, HaloOptions);
				}

				pGraphics->End3D();
			}
			pGraphics->EndRenderTarget();
		}

		IGraphics::SRenderTargetDrawParams DrawParams{};
		DrawParams.m_X = Rect.x;
		DrawParams.m_Y = Rect.y;
		DrawParams.m_W = Rect.w;
		DrawParams.m_H = Rect.h;
		DrawParams.m_Alpha = std::clamp(Alpha, 0.0f, 1.0f);
		DrawParams.m_NativeTextureCoordinates = true;
		DrawParams.m_Opaque = true;
		DrawParams.m_Corners = IGraphics::CORNER_ALL;
		DrawParams.m_Rounding = Radius;
		DrawParams.m_CornerSmoothing = CornerSmoothing;
		DrawParams.m_CornerCurve = CornerCurve;
		DrawParams.m_CornerSeam = CornerSeam;
		pGraphics->DrawRenderTarget(m_Target, DrawParams);
	}
} // namespace qm_keyboard3d
