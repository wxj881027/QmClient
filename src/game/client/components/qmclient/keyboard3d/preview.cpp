#include "preview.h"

#include "math3d.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace qm_keyboard3d
{
	void CKeyboard3DPreview::Release(IGraphics *pGraphics)
	{
		if(pGraphics != nullptr)
		{
			if(m_CubeMeshId >= 0)
				pGraphics->DeleteMesh3D(m_CubeMeshId);
			if(m_Target.IsValid())
				pGraphics->DestroyRenderTarget(&m_Target);
		}
		m_CubeMeshId = -1;
		m_Target.Invalidate();
		m_TargetWidth = 0;
		m_TargetHeight = 0;
	}

	bool CKeyboard3DPreview::EnsureResources(IGraphics *pGraphics, int TargetWidth, int TargetHeight)
	{
		if(pGraphics == nullptr || !pGraphics->HasRender3D())
			return false;

		const uint32_t ResetVersion = pGraphics->GraphicsResourcesResetVersion();
		if(m_GraphicsResetVersion != ResetVersion)
		{
			// 图形设备重建后旧句柄与网格编号已失效，不可再向新设备提交旧删除命令。
			m_Target.Invalidate();
			m_TargetWidth = 0;
			m_TargetHeight = 0;
			m_CubeMeshId = -1;
			m_GraphicsResetVersion = ResetVersion;
		}

		if(m_CubeMeshId < 0)
		{
			std::vector<GL_SVertex3D> vCube;
			BuildCubeMesh3D(0.55f, vCube);
			m_CubeMeshId = pGraphics->CreateMesh3D(vCube.data(), static_cast<int>(vCube.size()));
			if(m_CubeMeshId < 0)
				return false;
		}

		if(!m_Target.IsValid() || m_TargetWidth != TargetWidth || m_TargetHeight != TargetHeight)
		{
			if(m_Target.IsValid())
				pGraphics->DestroyRenderTarget(&m_Target);
			const int Samples = pGraphics->IsMultisampleRenderTargetSupported() ? std::min(4, std::max(1, pGraphics->MaxMultisampleRenderTargetSamples())) : 1;
			m_Target = pGraphics->CreateRenderTargetWithDepth(TargetWidth, TargetHeight, Samples);
			if(!m_Target.IsValid())
			{
				m_TargetWidth = 0;
				m_TargetHeight = 0;
				return false;
			}
			m_TargetWidth = TargetWidth;
			m_TargetHeight = TargetHeight;
		}

		return true;
	}

	void CKeyboard3DPreview::Render(IGraphics *pGraphics, const CUIRect &Rect, const ColorRGBA &BackdropColor,
		float Radius, float CornerSmoothing, float CornerCurve, float CornerSeam,
		float Alpha, float FrameDt, int MotionLevel, bool InteractivePass)
	{
		if(pGraphics == nullptr || Rect.w <= 1.0f || Rect.h <= 1.0f || !pGraphics->HasRender3D())
			return;

		// 仅在交互趟推进本地旋转角，避免出图趟/测量趟重复推进。
		if(InteractivePass && MotionLevel > 0)
		{
			const float Dt = std::clamp(FrameDt, 0.0f, 0.05f);
			m_Yaw = std::fmod(m_Yaw + Dt * 0.85f, 6.2831853f);
		}

		float ScreenX0 = 0.0f, ScreenY0 = 0.0f, ScreenX1 = 1.0f, ScreenY1 = 1.0f;
		pGraphics->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		const float ScreenSpanW = std::max(1.0f, ScreenX1 - ScreenX0);
		const float ScreenSpanH = std::max(1.0f, ScreenY1 - ScreenY0);
		const int PixelW = std::clamp(static_cast<int>(std::round(Rect.w * static_cast<float>(pGraphics->ScreenWidth()) / ScreenSpanW)), 64, 1536);
		const int PixelH = std::clamp(static_cast<int>(std::round(Rect.h * static_cast<float>(pGraphics->ScreenHeight()) / ScreenSpanH)), 64, 1024);

		if(!EnsureResources(pGraphics, PixelW, PixelH))
			return;

		if(pGraphics->BeginRenderTarget(m_Target, BackdropColor))
		{
			const float Aspect = static_cast<float>(PixelW) / static_cast<float>(PixelH);
			const vec3 CameraPos(0.0f, 1.35f, 2.35f);
			const TMat4 Proj = Mat4Perspective(0.72f, Aspect, 0.1f, 20.0f);
			const TMat4 ViewMat = Mat4LookAt(CameraPos, vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));

			IGraphics::S3DView View;
			View.m_aViewProj = Mat4Multiply(Proj, ViewMat);
			View.m_CameraPos = CameraPos;
			View.m_LightDir = normalize(vec3(0.55f, 0.85f, 0.65f));
			View.m_LightColor = vec3(1.0f, 0.98f, 0.94f);
			View.m_SkyColor = vec3(0.52f, 0.62f, 0.78f);
			View.m_GroundColor = vec3(0.16f, 0.18f, 0.22f);
			View.m_Exposure = 1.05f;

			IGraphics::S3DMeshDrawOptions Options;
			Options.m_aModel = Mat4Multiply(Mat4RotateX(m_Pitch), Mat4RotateY(m_Yaw));
			Options.m_DepthTest = true;
			Options.m_DepthWrite = true;
			Options.m_Additive = false;
			Options.m_CullBackface = true;

			if(pGraphics->Begin3D(View))
			{
				pGraphics->DrawMesh3D(m_CubeMeshId, Options);
				pGraphics->End3D();
			}
			pGraphics->EndRenderTarget();
		}

		IGraphics::SRenderTargetDrawParams DrawParams;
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
