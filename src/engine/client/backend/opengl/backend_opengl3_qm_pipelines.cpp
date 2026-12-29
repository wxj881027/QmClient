#include "backend_opengl3.h"

#include <base/detect.h>
#include <base/log.h>

#if defined(BACKEND_AS_OPENGL_ES) || !defined(CONF_BACKEND_OPENGL_ES)

#ifndef BACKEND_AS_OPENGL_ES
#include <GL/glew.h>
#else
#if defined(CONF_PLATFORM_IOS)
#include <OpenGLES/ES3/gl.h>
#include <OpenGLES/ES3/glext.h>
#else
#include <GLES3/gl3.h>
#endif
#endif

#include <engine/client/backend/glsl_shader_compiler.h>
#include <engine/client/backend/opengl/opengl_qm_sl_program.h>
#include <engine/client/backend/opengl/opengl_sl.h>
#ifndef BACKEND_NO_SDL
#include <engine/client/backend_sdl.h>
#endif

#include <string>

void CCommandProcessorFragment_OpenGL3_3::AllocateQmPrograms()
{
	m_pMediaIslandSdfProgram = new CGLSLMediaIslandSdfProgram;
	m_MediaIslandSdfProgramValid = false;
	m_pRoundedRectSdfProgram = new CGLSLRoundedRectSdfProgram;
	m_RoundedRectSdfProgramValid = false;
	m_pRoundedRectSdfTexturedProgram = new CGLSLRoundedRectSdfProgram;
	m_RoundedRectSdfTexturedProgramValid = false;
	m_pProceduralRingProgram = new CGLSLProceduralRingProgram;
	m_ProceduralRingProgramValid = false;
	m_pProceduralEntityProgram = new CGLSLProceduralEntityProgram;
	m_ProceduralEntityProgramValid = false;
	m_pGaussianBlurProgram = new CGLSLGaussianBlurProgram;
	m_GaussianBlurProgramValid = false;
	m_pRender3DProgram = new CGLSLRender3DProgram;
	m_Render3DProgramValid = false;
	m_In3DPass = false;
}

void CCommandProcessorFragment_OpenGL3_3::LoadQmPrograms(const SCommand_Init *pCommand, CGLSLCompiler &ShaderCompiler, int ShaderMajor, int ShaderMinor, int ShaderPatch)
{
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/media_island_sdf.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/media_island_sdf.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		const bool Linked = AttachProgramStages(*m_pMediaIslandSdfProgram, VertexShader, FragmentShader) && m_pMediaIslandSdfProgram->LinkProgram();
		if(Linked)
		{
			UseProgram(m_pMediaIslandSdfProgram);
			m_pMediaIslandSdfProgram->m_LocPos = m_pMediaIslandSdfProgram->GetUniformLoc("gPos");
			m_pMediaIslandSdfProgram->m_LocTextureSampler = m_pMediaIslandSdfProgram->GetUniformLoc("gBackdropSampler");
			m_pMediaIslandSdfProgram->m_LocData = m_pMediaIslandSdfProgram->GetUniformLoc("gMediaIslandSdfData[0]");
			m_MediaIslandSdfProgramValid = m_pMediaIslandSdfProgram->m_LocPos >= 0 && m_pMediaIslandSdfProgram->m_LocTextureSampler >= 0 && m_pMediaIslandSdfProgram->m_LocData >= 0;
			if(m_MediaIslandSdfProgramValid)
				m_pMediaIslandSdfProgram->SetUniform(m_pMediaIslandSdfProgram->m_LocTextureSampler, 0);
		}
		pCommand->m_pCapabilities->m_MediaIslandSdf = m_MediaIslandSdfProgramValid;
	}
	GLint VertexVectors = 0;
	GLint FragmentVectors = 0;
#ifdef BACKEND_AS_OPENGL_ES
	glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &VertexVectors);
	glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS, &FragmentVectors);
#else
	glGetIntegerv(GL_MAX_VERTEX_UNIFORM_COMPONENTS, &VertexVectors);
	glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &FragmentVectors);
	VertexVectors /= 4;
	FragmentVectors /= 4;
#endif
	const unsigned Capacity = RoundedBatchCapacity(VertexVectors, FragmentVectors);
	const auto LoadRounded = [&](CGLSLRoundedRectSdfProgram &Program, bool Textured, unsigned Count) {
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		ShaderCompiler.AddDefine("TW_ROUNDED_BATCH", std::to_string(Count).c_str());
		if(Textured)
			ShaderCompiler.AddDefine("TW_ROUNDED_SDF_TEXTURED", "");
		const bool Loaded = VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/rounded_rect_sdf.vert", GL_VERTEX_SHADER) &&
				    FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/rounded_rect_sdf.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();
		if(!Loaded || !AttachProgramStages(Program, VertexShader, FragmentShader) || !Program.LinkProgram())
			return false;
		Program.m_LocPos = Program.GetUniformLoc("gPos");
		// 使用独立参数名，避免旧资源目录里的顶点流版本被当作实例版本启动。
		Program.m_LocData = Program.GetUniformLoc("gRoundedBatch[0]");
		if(Textured)
			Program.m_LocTextureSampler = Program.GetUniformLoc("gTextureSampler");
		if(Program.m_LocPos < 0 || Program.m_LocData < 0 || (Textured && Program.m_LocTextureSampler < 0))
			return false;
		Program.m_BatchCapacity = Count;
		UseProgram(&Program);
		if(Textured)
			Program.SetUniform(Program.m_LocTextureSampler, 0);
		return true;
	};
	const auto InitRounded = [&](CGLSLRoundedRectSdfProgram &Program, bool Textured) {
		if(LoadRounded(Program, Textured, Capacity))
			return true;
		if(Capacity == 1)
			return false;
		// 部分驱动报告的容量高于着色器实际可用量，单矩形变体保持原来的采样和混合。
		Program.DeleteProgram();
		return LoadRounded(Program, Textured, 1);
	};
	m_RoundedRectSdfProgramValid = InitRounded(*m_pRoundedRectSdfProgram, false);
	m_RoundedRectSdfTexturedProgramValid = m_RoundedRectSdfProgramValid && InitRounded(*m_pRoundedRectSdfTexturedProgram, true);
	pCommand->m_pCapabilities->m_RoundedRectSdf = m_RoundedRectSdfProgramValid;
	pCommand->m_pCapabilities->m_RoundedRectSdfTexture = m_RoundedRectSdfTexturedProgramValid;
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		// QmClient: 解析环图 使用现代 GLSL 输入/输出和导数函数；显式声明
		// 现代路径，避免 OpenGL 初始化时误走兼容 shader 转换分支。
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/procedural_ring.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/procedural_ring.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		const bool Linked = AttachProgramStages(*m_pProceduralRingProgram, VertexShader, FragmentShader) && m_pProceduralRingProgram->LinkProgram();
		if(Linked)
		{
			UseProgram(m_pProceduralRingProgram);
			m_pProceduralRingProgram->m_LocPos = m_pProceduralRingProgram->GetUniformLoc("gPos");
			// 旧资源目录中的单圆环着色器也有 gPos，必须验证完整实例接口再启用。
			using T = CGLSLProceduralRingProgram;
			const auto Program = m_pProceduralRingProgram->GetProgramId();
			m_ProceduralRingProgramValid = m_pProceduralRingProgram->m_LocPos >= 0 &&
				glGetAttribLocation(Program, "inUv") == T::ATTR_UV &&
				glGetAttribLocation(Program, "inPos01") == T::ATTR_POS_01 &&
				glGetAttribLocation(Program, "inPos23") == T::ATTR_POS_23 &&
				glGetAttribLocation(Program, "inRing") == T::ATTR_RING &&
				glGetAttribLocation(Program, "inColor") == T::ATTR_COLOR;
		}
		log_info("gfx/opengl", "Procedural ring program: vertex=%d fragment=%d linked=%d position=%d instances=%d context=%d.%d.%d",
			VertexShader.IsLoaded(),
			FragmentShader.IsLoaded(),
			Linked,
			m_pProceduralRingProgram->m_LocPos,
			m_ProceduralRingProgramValid,
			ShaderMajor,
			ShaderMinor,
			ShaderPatch);
	}
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/procedural_entities.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/procedural_entities.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		const bool Linked = AttachProgramStages(*m_pProceduralEntityProgram, VertexShader, FragmentShader) && m_pProceduralEntityProgram->LinkProgram();
		if(Linked)
		{
			UseProgram(m_pProceduralEntityProgram);
			m_pProceduralEntityProgram->m_LocPos = m_pProceduralEntityProgram->GetUniformLoc("gPos");
			m_pProceduralEntityProgram->m_LocParams = m_pProceduralEntityProgram->GetUniformLoc("gEntityParams[0]");
			using T = CGLSLProceduralEntityProgram;
			const auto Program = m_pProceduralEntityProgram->GetProgramId();
			m_ProceduralEntityProgramValid = m_pProceduralEntityProgram->m_LocPos >= 0 && m_pProceduralEntityProgram->m_LocParams >= 0 &&
				glGetAttribLocation(Program, "inUv") == T::ATTR_UV &&
				glGetAttribLocation(Program, "inBounds") == T::ATTR_BOUNDS &&
				glGetAttribLocation(Program, "inMaterial") == T::ATTR_MATERIAL;
		}
	}
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/gaussian_blur.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/gaussian_blur.frag", GL_FRAGMENT_SHADER);

		const bool Linked = AttachProgramStages(*m_pGaussianBlurProgram, VertexShader, FragmentShader) && m_pGaussianBlurProgram->LinkProgram();
		if(Linked)
		{
			UseProgram(m_pGaussianBlurProgram);
			m_pGaussianBlurProgram->m_LocTextureSampler = m_pGaussianBlurProgram->GetUniformLoc("gTextureSampler");
			m_pGaussianBlurProgram->m_LocTexelOffset = m_pGaussianBlurProgram->GetUniformLoc("gTexelOffset");
			m_pGaussianBlurProgram->m_LocRadius = m_pGaussianBlurProgram->GetUniformLoc("gRadius");
			m_pGaussianBlurProgram->m_LocMode = m_pGaussianBlurProgram->GetUniformLoc("gMode");
			m_pGaussianBlurProgram->m_LocPass = m_pGaussianBlurProgram->GetUniformLoc("gPass");
			m_pGaussianBlurProgram->m_LocWeights = m_pGaussianBlurProgram->GetUniformLoc("gWeights[0]");
			m_GaussianBlurProgramValid = m_pGaussianBlurProgram->m_LocTextureSampler >= 0 && m_pGaussianBlurProgram->m_LocTexelOffset >= 0 && m_pGaussianBlurProgram->m_LocRadius >= 0 && m_pGaussianBlurProgram->m_LocMode >= 0 && m_pGaussianBlurProgram->m_LocPass >= 0 && m_pGaussianBlurProgram->m_LocWeights >= 0;
			if(m_GaussianBlurProgramValid)
				m_pGaussianBlurProgram->SetUniform(m_pGaussianBlurProgram->m_LocTextureSampler, 0);
		}
		pCommand->m_pCapabilities->m_RenderTargetGaussianBlur = pCommand->m_pCapabilities->m_RenderTargets && m_GaussianBlurProgramValid;
	}
#ifndef BACKEND_AS_OPENGL_ES
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/prim3d_lit.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/prim3d_lit.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		const bool Linked = AttachProgramStages(*m_pRender3DProgram, VertexShader, FragmentShader) && m_pRender3DProgram->LinkProgram();
		if(Linked)
		{
			UseProgram(m_pRender3DProgram);
			m_pRender3DProgram->m_LocViewProj = m_pRender3DProgram->GetUniformLoc("uViewProj");
			m_pRender3DProgram->m_LocModel = m_pRender3DProgram->GetUniformLoc("uModel");
			m_pRender3DProgram->m_LocPressScale = m_pRender3DProgram->GetUniformLoc("uPressScale");
			m_pRender3DProgram->m_LocKeyPress = m_pRender3DProgram->GetUniformLoc("uKeyPress[0]");
			m_pRender3DProgram->m_LocCameraPos = m_pRender3DProgram->GetUniformLoc("uCameraPos");
			m_pRender3DProgram->m_LocLightDir = m_pRender3DProgram->GetUniformLoc("uLightDir");
			m_pRender3DProgram->m_LocLightColor = m_pRender3DProgram->GetUniformLoc("uLightColor");
			m_pRender3DProgram->m_LocSkyColor = m_pRender3DProgram->GetUniformLoc("uSkyColor");
			m_pRender3DProgram->m_LocGroundColor = m_pRender3DProgram->GetUniformLoc("uGroundColor");
			m_pRender3DProgram->m_LocExposure = m_pRender3DProgram->GetUniformLoc("uExposure");
			m_pRender3DProgram->m_LocKeyBrightness = m_pRender3DProgram->GetUniformLoc("uKeyBrightness");
			m_pRender3DProgram->m_LocHoverKey = m_pRender3DProgram->GetUniformLoc("uHoverKey");
			m_pRender3DProgram->m_LocSelectedKey = m_pRender3DProgram->GetUniformLoc("uSelectedKey");
			m_pRender3DProgram->m_LocUseAtlas = m_pRender3DProgram->GetUniformLoc("uUseAtlas");
			m_pRender3DProgram->m_LocAtlas = m_pRender3DProgram->GetUniformLoc("uAtlas");
			m_pRender3DProgram->m_LocKeyColor = m_pRender3DProgram->GetUniformLoc("uKeyColor[0]");
			m_Render3DProgramValid = m_pRender3DProgram->m_LocViewProj >= 0 && m_pRender3DProgram->m_LocModel >= 0;
			if(m_Render3DProgramValid && m_pRender3DProgram->m_LocAtlas >= 0)
				m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocAtlas, 0);
		}
		pCommand->m_pCapabilities->m_Render3D.store(m_Render3DProgramValid, std::memory_order_release);
	}
#else
	pCommand->m_pCapabilities->m_Render3D.store(false, std::memory_order_release);
#endif
	GLint BackbufferSamples = 0;
	GLint RedBits = 0;
	GLint GreenBits = 0;
	GLint BlueBits = 0;
	GLint AlphaBits = 0;
	glGetIntegerv(GL_SAMPLES, &BackbufferSamples);
	glGetIntegerv(GL_RED_BITS, &RedBits);
	glGetIntegerv(GL_GREEN_BITS, &GreenBits);
	glGetIntegerv(GL_BLUE_BITS, &BlueBits);
	glGetIntegerv(GL_ALPHA_BITS, &AlphaBits);
	m_BackbufferCaptureMultisampleResolveSupported = RedBits == 8 && GreenBits == 8 && BlueBits == 8 && AlphaBits == 8;
	pCommand->m_pCapabilities->m_BackbufferCapture = pCommand->m_pCapabilities->m_RenderTargets && (BackbufferSamples == 0 || m_BackbufferCaptureMultisampleResolveSupported);
}

void CCommandProcessorFragment_OpenGL3_3::FreeQmPrograms()
{
	delete m_pMediaIslandSdfProgram;
	m_pMediaIslandSdfProgram = nullptr;
	m_MediaIslandSdfProgramValid = false;
	delete m_pRoundedRectSdfProgram;
	m_pRoundedRectSdfProgram = nullptr;
	m_RoundedRectSdfProgramValid = false;
	delete m_pRoundedRectSdfTexturedProgram;
	m_pRoundedRectSdfTexturedProgram = nullptr;
	m_RoundedRectSdfTexturedProgramValid = false;
	delete m_pProceduralRingProgram;
	m_pProceduralRingProgram = nullptr;
	m_ProceduralRingProgramValid = false;
	delete m_pProceduralEntityProgram;
	m_pProceduralEntityProgram = nullptr;
	m_ProceduralEntityProgramValid = false;
	delete m_pGaussianBlurProgram;
	m_pGaussianBlurProgram = nullptr;
	m_GaussianBlurProgramValid = false;
	delete m_pRender3DProgram;
	m_pRender3DProgram = nullptr;
	m_Render3DProgramValid = false;
	m_In3DPass = false;
	for(SMesh3DGl &Mesh : m_vMeshes3D)
	{
		if(Mesh.m_Vao != 0)
			glDeleteVertexArrays(1, &Mesh.m_Vao);
		if(Mesh.m_Vbo != 0)
			glDeleteBuffers(1, &Mesh.m_Vbo);
	}
	m_vMeshes3D.clear();
}

void CCommandProcessorFragment_OpenGL3_3::BindRenderTargetTexture(TWGLuint Texture)
{
	// 离屏纹理只有单层，必须清除上一笔绘制的 mipmap 采样器，并绑定到着色器使用的 0 号单元。
	BindSampledTexture(0, GL_TEXTURE_2D, Texture, 0);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderMediaIslandSdf(const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand)
{
	if(!m_MediaIslandSdfProgramValid || pCommand->m_pVertices == nullptr || pCommand->m_PrimCount == 0 || m_pMediaIslandSdfProgram == nullptr)
		return;

	UseProgram(m_pMediaIslandSdfProgram);
	SetState(pCommand->m_State, m_pMediaIslandSdfProgram);
	const int BackdropId = pCommand->m_BackdropTargetId;
	if(BackdropId >= 0 && (static_cast<size_t>(BackdropId) >= m_vRenderTargets.size() || m_vRenderTargets[BackdropId].m_Texture == 0))
	{
		// 前端已预留目标时，设备端仍可能创建失败。此时沿用无模糊底图的绘制。
		auto Params = pCommand->m_Params;
		Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV] = vec4();
		m_pMediaIslandSdfProgram->SetUniformVec4(m_pMediaIslandSdfProgram->m_LocData, IGraphics::SMediaIslandSdfParams::DATA_COUNT, (const float *)Params.m_aData.data());
	}
	else
	{
		if(BackdropId >= 0)
			BindRenderTargetTexture(m_vRenderTargets[BackdropId].m_Texture);
		m_pMediaIslandSdfProgram->SetUniformVec4(m_pMediaIslandSdfProgram->m_LocData, IGraphics::SMediaIslandSdfParams::DATA_COUNT, (const float *)pCommand->m_Params.m_aData.data());
	}

	DrawStream(*pCommand);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderRoundedRectSdf(const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand)
{
	if(!m_RoundedRectSdfProgramValid || !pCommand->Valid() || m_pRoundedRectSdfProgram == nullptr)
		return;

	// 带纹理的命令走纹理变体：唯一差别是片元里多采样一张图片。
	// SetState 按命令自己的 m_Texture 绑图并设置采样器槽位，因此纹理变体自己
	// 就知道采样器在哪，不需要在这里另设 uniform。
	const bool Textured = pCommand->m_Textured && m_RoundedRectSdfTexturedProgramValid &&
			      m_pRoundedRectSdfTexturedProgram != nullptr && IsTexturedState(pCommand->m_State);
	if(pCommand->m_Textured && !Textured)
		// 纹理变体不可用（老驱动/贴图失效）时宁可不画，也不能画成纯色方块：
		// 照片卡的四角问题正是"画了方角"造成的。
		return;
	CGLSLRoundedRectSdfProgram *pProgram = Textured ? m_pRoundedRectSdfTexturedProgram : m_pRoundedRectSdfProgram;

	UseProgram(pProgram);
	SetState(pCommand->m_State, pProgram);
	glBindVertexArray(m_QuadVertexArray);
	for(unsigned First = 0; First < pCommand->m_Count;)
	{
		const unsigned Count = std::min(pCommand->m_Count - First, pProgram->m_BatchCapacity);
		const auto *pData = reinterpret_cast<const float *>(pCommand->m_pInstances + First);
		pProgram->SetUniformVec4(pProgram->m_LocData, static_cast<int>(Count * 18), pData);
		glDrawArraysInstanced(GL_TRIANGLE_FAN, 0, 4, static_cast<GLsizei>(Count));
		First += Count;
	}
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderProceduralRing(const CCommandBuffer::SCommand_RenderProceduralRing *pCommand)
{
	if(!m_ProceduralRingProgramValid || !m_pProceduralRingProgram)
		return;

	UseProgram(m_pProceduralRingProgram);
	SetState(pCommand->m_State, m_pProceduralRingProgram);
	DrawStream(*pCommand);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderProceduralEntityBatch(const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand)
{
	if(!m_ProceduralEntityProgramValid || !m_pProceduralEntityProgram)
		return;

	UseProgram(m_pProceduralEntityProgram);
	SetState(pCommand->m_State, m_pProceduralEntityProgram);
	m_pProceduralEntityProgram->SetUniformVec4(m_pProceduralEntityProgram->m_LocParams, 15, (const float *)&pCommand->m_Params);
	DrawStream(*pCommand);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand)
{
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size())
		return;
	const SOpenGLRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_Texture == 0 || pCommand->m_pVertices == nullptr || pCommand->m_PrimCount == 0)
		return;

	UseProgram(m_pPrimitiveProgramTextured);
	SetState(pCommand->m_State, m_pPrimitiveProgramTextured);
	// UI 模糊最终全分辨率合成输出到 8-bit 帧缓冲前叠加静态 IGN 抖动；其余离屏合成传 0。
	if(m_pPrimitiveProgramTextured->m_LocDither >= 0)
		m_pPrimitiveProgramTextured->SetUniform(m_pPrimitiveProgramTextured->m_LocDither, pCommand->m_DitherBand ? 1.0f : 0.0f);
	BindRenderTargetTexture(Target.m_Texture);

	DrawStream(*pCommand);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_CreateMesh3D(const CCommandBuffer::SCommand_CreateMesh3D *pCommand)
{
	GL_SVertex3D *pVertices = pCommand->m_pVertices;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pVertices, pCommand->m_DeletePointer);
	if(pCommand->m_MeshId < 0 || pVertices == nullptr || pCommand->m_VertexCount <= 0)
		return;

	const size_t MeshIndex = static_cast<size_t>(pCommand->m_MeshId);
	if(MeshIndex >= m_vMeshes3D.size())
		m_vMeshes3D.resize(MeshIndex + 1);

	SMesh3DGl &Slot = m_vMeshes3D[MeshIndex];
	if(Slot.m_Vao != 0)
	{
		glDeleteVertexArrays(1, &Slot.m_Vao);
		Slot.m_Vao = 0;
	}
	if(Slot.m_Vbo != 0)
	{
		glDeleteBuffers(1, &Slot.m_Vbo);
		Slot.m_Vbo = 0;
	}
	Slot.m_VertexCount = 0;

	GLint PreviousVao = 0;
	GLint PreviousVbo = 0;
	glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &PreviousVao);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &PreviousVbo);

	TWGLuint Vao = 0;
	TWGLuint Vbo = 0;
	glGenVertexArrays(1, &Vao);
	glGenBuffers(1, &Vbo);
	if(Vao == 0 || Vbo == 0)
	{
		if(Vao != 0)
			glDeleteVertexArrays(1, &Vao);
		if(Vbo != 0)
			glDeleteBuffers(1, &Vbo);
		glBindVertexArray(PreviousVao);
		glBindBuffer(GL_ARRAY_BUFFER, PreviousVbo);
		return;
	}

	glBindVertexArray(Vao);
	glBindBuffer(GL_ARRAY_BUFFER, Vbo);
	glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(pCommand->m_VertexCount) * sizeof(GL_SVertex3D), pVertices, GL_STATIC_DRAW);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GL_SVertex3D), reinterpret_cast<const void *>(offsetof(GL_SVertex3D, m_Pos)));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GL_SVertex3D), reinterpret_cast<const void *>(offsetof(GL_SVertex3D, m_Normal)));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GL_SVertex3D), reinterpret_cast<const void *>(offsetof(GL_SVertex3D, m_Tex)));
	glEnableVertexAttribArray(3);
	glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GL_SVertex3D), reinterpret_cast<const void *>(offsetof(GL_SVertex3D, m_Color)));
	glEnableVertexAttribArray(4);
	glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(GL_SVertex3D), reinterpret_cast<const void *>(offsetof(GL_SVertex3D, m_KeyIndex)));

	glBindVertexArray(PreviousVao);
	glBindBuffer(GL_ARRAY_BUFFER, PreviousVbo);

	Slot.m_Vao = Vao;
	Slot.m_Vbo = Vbo;
	Slot.m_VertexCount = pCommand->m_VertexCount;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_DeleteMesh3D(const CCommandBuffer::SCommand_DeleteMesh3D *pCommand)
{
	if(pCommand->m_MeshId < 0 || static_cast<size_t>(pCommand->m_MeshId) >= m_vMeshes3D.size())
		return;
	SMesh3DGl &Slot = m_vMeshes3D[pCommand->m_MeshId];
	if(Slot.m_Vao != 0)
		glDeleteVertexArrays(1, &Slot.m_Vao);
	if(Slot.m_Vbo != 0)
		glDeleteBuffers(1, &Slot.m_Vbo);
	Slot = SMesh3DGl{};
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_Begin3D(const CCommandBuffer::SCommand_Begin3D *pCommand)
{
	if(!m_Render3DProgramValid || m_pRender3DProgram == nullptr || pCommand->m_pView == nullptr)
	{
		m_In3DPass = false;
		return;
	}

	m_In3DPass = true;
	UseProgram(m_pRender3DProgram);

	if(pCommand->m_State.m_ClipEnable)
	{
		SetClipRect(pCommand->m_State);
		if(!m_LastClipEnable)
			glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	else if(m_LastClipEnable)
	{
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}

	const CCommandBuffer::S3DViewUniformData &View = *pCommand->m_pView;
	if(m_pRender3DProgram->m_LocViewProj >= 0)
		m_pRender3DProgram->SetUniformMat4(m_pRender3DProgram->m_LocViewProj, 1, View.m_aViewProj.data());
	if(m_pRender3DProgram->m_LocCameraPos >= 0)
		m_pRender3DProgram->SetUniformVec3(m_pRender3DProgram->m_LocCameraPos, 1, &View.m_CameraPos.x);
	if(m_pRender3DProgram->m_LocLightDir >= 0)
		m_pRender3DProgram->SetUniformVec3(m_pRender3DProgram->m_LocLightDir, 1, &View.m_LightDir.x);
	if(m_pRender3DProgram->m_LocLightColor >= 0)
		m_pRender3DProgram->SetUniformVec3(m_pRender3DProgram->m_LocLightColor, 1, &View.m_LightColor.x);
	if(m_pRender3DProgram->m_LocSkyColor >= 0)
		m_pRender3DProgram->SetUniformVec3(m_pRender3DProgram->m_LocSkyColor, 1, &View.m_SkyColor.x);
	if(m_pRender3DProgram->m_LocGroundColor >= 0)
		m_pRender3DProgram->SetUniformVec3(m_pRender3DProgram->m_LocGroundColor, 1, &View.m_GroundColor.x);
	if(m_pRender3DProgram->m_LocExposure >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocExposure, View.m_Exposure);
	if(m_pRender3DProgram->m_LocPressScale >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocPressScale, View.m_PressScale);
	if(m_pRender3DProgram->m_LocKeyBrightness >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocKeyBrightness, View.m_KeyBrightness);
	if(m_pRender3DProgram->m_LocHoverKey >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocHoverKey, View.m_HoverKey);
	if(m_pRender3DProgram->m_LocSelectedKey >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocSelectedKey, View.m_SelectedKey);
	if(m_pRender3DProgram->m_LocKeyPress >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocKeyPress, IGraphics::S3DView::MAX_KEYS, View.m_aKeyPress.data());
	if(m_pRender3DProgram->m_LocKeyColor >= 0)
		m_pRender3DProgram->SetUniformVec4(m_pRender3DProgram->m_LocKeyColor, IGraphics::S3DView::MAX_KEYS, reinterpret_cast<const float *>(View.m_aKeyColor.data()));

	const bool HasAtlas = View.m_AtlasTexture >= 0 && static_cast<size_t>(View.m_AtlasTexture) < m_vTextures.size() && m_vTextures[View.m_AtlasTexture].m_Tex != 0;
	m_HasActive3DAtlas = HasAtlas;
	if(m_pRender3DProgram->m_LocUseAtlas >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocUseAtlas, 0);
	if(HasAtlas)
	{
		const auto &Atlas = m_vTextures[View.m_AtlasTexture];
		BindSampledTexture(0, GL_TEXTURE_2D, Atlas.m_Tex, Atlas.m_Sampler);
	}
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_DrawMesh3D(const CCommandBuffer::SCommand_DrawMesh3D *pCommand)
{
	if(!m_In3DPass || !m_Render3DProgramValid || m_pRender3DProgram == nullptr)
		return;
	if(pCommand->m_MeshId < 0 || static_cast<size_t>(pCommand->m_MeshId) >= m_vMeshes3D.size())
		return;
	const SMesh3DGl &Mesh = m_vMeshes3D[pCommand->m_MeshId];
	if(Mesh.m_Vao == 0 || Mesh.m_VertexCount <= 0)
		return;

	if(pCommand->m_Options.m_DepthTest)
		glEnable(GL_DEPTH_TEST);
	else
		glDisable(GL_DEPTH_TEST);
	glDepthMask(pCommand->m_Options.m_DepthWrite ? GL_TRUE : GL_FALSE);

	if(pCommand->m_Options.m_CullBackface)
	{
		glEnable(GL_CULL_FACE);
		glCullFace(GL_BACK);
		glFrontFace(GL_CCW);
	}
	else
	{
		glDisable(GL_CULL_FACE);
	}

	const EBlendMode DesiredBlend = pCommand->m_Options.m_Additive ? EBlendMode::ADDITIVE : EBlendMode::NONE;
	if(DesiredBlend != m_LastBlendMode)
	{
		if(DesiredBlend == EBlendMode::ADDITIVE)
		{
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		}
		else
		{
			glDisable(GL_BLEND);
		}
		m_LastBlendMode = DesiredBlend;
	}

	if(m_pRender3DProgram->m_LocModel >= 0)
		m_pRender3DProgram->SetUniformMat4(m_pRender3DProgram->m_LocModel, 1, pCommand->m_Options.m_aModel.data());
	if(m_pRender3DProgram->m_LocUseAtlas >= 0)
		m_pRender3DProgram->SetUniform(m_pRender3DProgram->m_LocUseAtlas, (m_HasActive3DAtlas && pCommand->m_Options.m_UseAtlas) ? 1 : 0);

	glBindVertexArray(Mesh.m_Vao);
	glDrawArrays(GL_TRIANGLES, 0, Mesh.m_VertexCount);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_End3D(const CCommandBuffer::SCommand_End3D *pCommand)
{
	m_In3DPass = false;
	// 强制恢复 2D UI 管线的不变量：禁止深度测试、深度写入和面剔除泄漏到后续 UI。
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);
	glBindVertexArray(0);

	if(pCommand->m_State.m_BlendMode != m_LastBlendMode)
	{
		switch(pCommand->m_State.m_BlendMode)
		{
		case EBlendMode::NONE:
			glDisable(GL_BLEND);
			break;
		case EBlendMode::ALPHA:
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
		case EBlendMode::ADDITIVE:
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE);
			break;
		default:
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
		}
		m_LastBlendMode = pCommand->m_State.m_BlendMode;
	}

	if(pCommand->m_State.m_ClipEnable)
	{
		SetClipRect(pCommand->m_State);
		if(!m_LastClipEnable)
			glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	else if(m_LastClipEnable)
	{
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}
}

void CCommandProcessorFragment_OpenGL3_3::DestroyBackbufferCaptureResolveTarget()
{
	if(m_BackbufferCaptureResolveFramebuffer != 0)
		glDeleteFramebuffers(1, &m_BackbufferCaptureResolveFramebuffer);
	if(m_BackbufferCaptureResolveTexture != 0)
		glDeleteTextures(1, &m_BackbufferCaptureResolveTexture);
	m_BackbufferCaptureResolveFramebuffer = 0;
	m_BackbufferCaptureResolveTexture = 0;
	m_BackbufferCaptureResolveWidth = 0;
	m_BackbufferCaptureResolveHeight = 0;
}

bool CCommandProcessorFragment_OpenGL3_3::EnsureBackbufferCaptureResolveTarget(int Width, int Height)
{
	if(m_BackbufferCaptureResolveFramebuffer != 0 && m_BackbufferCaptureResolveTexture != 0 &&
		m_BackbufferCaptureResolveWidth == Width && m_BackbufferCaptureResolveHeight == Height)
		return true;

	TWGLuint Texture = 0;
	glGenTextures(1, &Texture);
	if(Texture == 0)
		return false;
	glBindTexture(GL_TEXTURE_2D, Texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Width, Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	TWGLuint Framebuffer = 0;
	glGenFramebuffers(1, &Framebuffer);
	if(Framebuffer == 0)
	{
		glDeleteTextures(1, &Texture);
		return false;
	}
	glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, Texture, 0);
	if(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		dbg_msg("opengl", "backbuffer capture resolve framebuffer incomplete");
		glDeleteFramebuffers(1, &Framebuffer);
		glDeleteTextures(1, &Texture);
		return false;
	}

	DestroyBackbufferCaptureResolveTarget();
	m_BackbufferCaptureResolveFramebuffer = Framebuffer;
	m_BackbufferCaptureResolveTexture = Texture;
	m_BackbufferCaptureResolveWidth = Width;
	m_BackbufferCaptureResolveHeight = Height;
	return true;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderTarget_CaptureBackbuffer(const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *pCommand)
{
	if(m_RenderTargetActive || pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size() || m_CanvasWidth == 0 || m_CanvasHeight == 0)
		return;
	const SOpenGLRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_SampleCount != 1 || Target.m_Framebuffer == 0 || Target.m_Width <= 0 || Target.m_Height <= 0)
		return;

	GLint PreviousReadFramebuffer = 0;
	GLint PreviousDrawFramebuffer = 0;
	GLint PreviousTexture = 0;
	GLint PreviousReadBuffer = GL_BACK;
	GLint aSourceViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &PreviousReadFramebuffer);
	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &PreviousDrawFramebuffer);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &PreviousTexture);
	glGetIntegerv(GL_READ_BUFFER, &PreviousReadBuffer);
	glGetIntegerv(GL_VIEWPORT, aSourceViewport);
	if(PreviousDrawFramebuffer == (GLint)Target.m_Framebuffer)
		return;
	const int SourceX = aSourceViewport[0];
	const int SourceY = aSourceViewport[1];
	const int SourceWidth = aSourceViewport[2];
	const int SourceHeight = aSourceViewport[3];
	if(SourceWidth <= 0 || SourceHeight <= 0)
		return;

	const bool ScissorEnabled = m_LastClipEnable;
	if(ScissorEnabled)
		glDisable(GL_SCISSOR_TEST);

	auto RestoreState = [&] {
		glBindFramebuffer(GL_READ_FRAMEBUFFER, PreviousReadFramebuffer);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, PreviousDrawFramebuffer);
		glReadBuffer(PreviousReadBuffer);
		glBindTexture(GL_TEXTURE_2D, PreviousTexture);
		if(ScissorEnabled)
			glEnable(GL_SCISSOR_TEST);
	};

	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, PreviousDrawFramebuffer);
	GLint Samples = 0;
	glGetIntegerv(GL_SAMPLES, &Samples);
	if(Samples > 0 && !m_BackbufferCaptureMultisampleResolveSupported)
	{
		RestoreState();
		return;
	}
	const bool RequiresSeparateResolve = SourceWidth != Target.m_Width || SourceHeight != Target.m_Height;
	const SBackdropCapture Plan(pCommand->m_Regions, ivec2(SourceWidth, SourceHeight), ivec2(Target.m_Width, Target.m_Height));
	if(RequiresSeparateResolve && !EnsureBackbufferCaptureResolveTarget(SourceWidth, SourceHeight))
	{
		RestoreState();
		return;
	}

	glBindFramebuffer(GL_READ_FRAMEBUFFER, PreviousReadFramebuffer);
	if(PreviousReadFramebuffer == 0)
		glReadBuffer(GL_BACK);
	// 部分驱动在交换后从窗口直接 blit 会读到旧图。无多采样时仍经由纹理复制读取窗口。
	const bool CopyTexture = Samples == 0 && (RequiresSeparateResolve || PreviousReadFramebuffer == 0);
	if(CopyTexture)
		glBindTexture(GL_TEXTURE_2D, RequiresSeparateResolve ? m_BackbufferCaptureResolveTexture : Target.m_Texture);
	else
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, RequiresSeparateResolve ? m_BackbufferCaptureResolveFramebuffer : Target.m_Framebuffer);

	// 先完成所有分区的解析，再整批缩放。两步使用同一份按像素边界对齐的源区间。
	for(int i = 0; i < Plan.m_Target.m_Count; ++i)
	{
		const auto Rect = Plan.SourceRect(i);
		if(CopyTexture)
			glCopyTexSubImage2D(GL_TEXTURE_2D, 0, Rect.m_X0, Rect.m_Y0, SourceX + Rect.m_X0, SourceY + Rect.m_Y0,
				Rect.m_X1 - Rect.m_X0, Rect.m_Y1 - Rect.m_Y0);
		else
			glBlitFramebuffer(SourceX + Rect.m_X0, SourceY + Rect.m_Y0, SourceX + Rect.m_X1, SourceY + Rect.m_Y1,
				Rect.m_X0, Rect.m_Y0, Rect.m_X1, Rect.m_Y1, GL_COLOR_BUFFER_BIT, Samples > 0 ? GL_NEAREST : GL_LINEAR);
	}
	if(RequiresSeparateResolve)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_BackbufferCaptureResolveFramebuffer);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, Target.m_Framebuffer);
		for(int i = 0; i < Plan.m_Target.m_Count; ++i)
		{
			const auto From = Plan.SourceRect(i);
			const auto &To = Plan.m_Target.m_aRects[i];
			glBlitFramebuffer(From.m_X0, From.m_Y0, From.m_X1, From.m_Y1,
				To.m_X0, To.m_Y0, To.m_X1, To.m_Y1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
		}
	}

	RestoreState();
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderTarget_GaussianBlurPass(const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *pCommand)
{
	if(!m_GaussianBlurProgramValid || !m_RenderTargetActive || m_ActiveRenderTargetId < 0 || pCommand->m_SourceTargetId < 0 ||
		(size_t)m_ActiveRenderTargetId >= m_vRenderTargets.size() || (size_t)pCommand->m_SourceTargetId >= m_vRenderTargets.size() ||
		pCommand->m_SourceTargetId == m_ActiveRenderTargetId || pCommand->m_Radius < 1 || pCommand->m_Radius > IGraphics::GAUSSIAN_BLUR_MAX_RADIUS)
		return;
	const SOpenGLRenderTarget &Source = m_vRenderTargets[pCommand->m_SourceTargetId];
	const SOpenGLRenderTarget &Destination = m_vRenderTargets[m_ActiveRenderTargetId];
	const bool DualKawase = IGraphics::UsesDualKawasePyramid(pCommand->m_Mode);
	if(Source.m_Texture == 0 || Destination.m_Texture == 0 || Source.m_Width <= 0 || Source.m_Height <= 0 || Destination.m_Width <= 0 || Destination.m_Height <= 0 ||
		(!DualKawase && (Source.m_Width != Destination.m_Width || Source.m_Height != Destination.m_Height)) ||
		(DualKawase && (pCommand->m_Upsample ? (Source.m_Width >= Destination.m_Width || Source.m_Height >= Destination.m_Height) : (Source.m_Width <= Destination.m_Width || Source.m_Height <= Destination.m_Height))))
		return;

	UseProgram(m_pGaussianBlurProgram);
	if(m_LastBlendMode != EBlendMode::NONE)
	{
		glDisable(GL_BLEND);
		m_LastBlendMode = EBlendMode::NONE;
	}
	BindRenderTargetTexture(Source.m_Texture);
	const bool Gaussian = pCommand->m_Mode == IGraphics::EBlurMode::GAUSSIAN;
	const float aTexelOffset[2] = {
		Gaussian && !pCommand->m_Horizontal ? 0.0f : 1.0f / Source.m_Width,
		Gaussian && pCommand->m_Horizontal ? 0.0f : 1.0f / Source.m_Height,
	};
	m_pGaussianBlurProgram->SetUniformVec2(m_pGaussianBlurProgram->m_LocTexelOffset, 1, aTexelOffset);
	m_pGaussianBlurProgram->SetUniform(m_pGaussianBlurProgram->m_LocMode, static_cast<int>(pCommand->m_Mode));
	if(Gaussian)
	{
		m_pGaussianBlurProgram->SetUniform(m_pGaussianBlurProgram->m_LocRadius, pCommand->m_Radius);
		m_pGaussianBlurProgram->SetUniform(m_pGaussianBlurProgram->m_LocWeights, pCommand->m_Radius + 1, pCommand->m_aWeights.data());
	}
	else
		m_pGaussianBlurProgram->SetUniform(m_pGaussianBlurProgram->m_LocPass, pCommand->m_Pass);

	// 扇形与原索引顺序一致，两个三角形仍是 (0, 1, 2) 和 (0, 2, 3)。
	glBindVertexArray(m_QuadVertexArray);
	if(pCommand->m_Regions.m_Count == 0)
	{
		glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
	}
	else
	{
		// 与 Vulkan 后端一致：模糊 Pass 只在目标纹理的采样区域上输出，
		// 采样坐标仍是整幅目标；scissor 坐标与目标纹理行号同向。
		const bool ScissorWasEnabled = m_LastClipEnable;
		if(!ScissorWasEnabled)
			glEnable(GL_SCISSOR_TEST);
		const SBackdropScissors Regions(pCommand->m_Regions, ivec2(Destination.m_Width, Destination.m_Height));
		for(int i = 0; i < Regions.m_Count; ++i)
		{
			const auto &Rect = Regions.m_aRects[i];
			glScissor(Rect.m_X0, Rect.m_Y0, Rect.m_X1 - Rect.m_X0, Rect.m_Y1 - Rect.m_Y0);
			glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
		}
		if(ScissorWasEnabled)
			glScissor(m_aLastScissor[0], m_aLastScissor[1], m_aLastScissor[2], m_aLastScissor[3]);
		else
			glDisable(GL_SCISSOR_TEST);
	}
}

#endif
