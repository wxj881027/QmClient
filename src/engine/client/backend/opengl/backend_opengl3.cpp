#include "backend_opengl3.h"

#include <base/detect.h>
#include <base/log.h>

#include <array>
#include <cstddef>
#include <memory>
#include <new>
#include <string>
#include <utility>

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
#include <engine/client/backend/material_indices.h>
#include <engine/client/backend/opengl/opengl_qm_sl_program.h>
#include <engine/client/backend/opengl/opengl_sl.h>
#include <engine/client/backend/opengl/opengl_sl_program.h>
#include <engine/client/quad_container_render.h>
#ifndef BACKEND_NO_SDL
#include <engine/client/backend_sdl.h>
#endif
#include <engine/gfx/image_manipulation.h>

#if defined(CONF_PLATFORM_EMSCRIPTEN)
// WebGL2 defines the type of a buffer at the first bind to a buffer target
// this is different to GLES 3 (https://www.khronos.org/registry/webgl/specs/latest/2.0/#5.1)
static constexpr GLenum BUFFER_INIT_INDEX_TARGET = GL_ELEMENT_ARRAY_BUFFER;
static constexpr GLenum BUFFER_INIT_INDEX_BINDING = GL_ELEMENT_ARRAY_BUFFER_BINDING;
static constexpr GLenum BUFFER_INIT_VERTEX_TARGET = GL_ARRAY_BUFFER;
#else
static constexpr GLenum BUFFER_INIT_INDEX_TARGET = GL_COPY_WRITE_BUFFER;
static constexpr GLenum BUFFER_INIT_INDEX_BINDING = GL_COPY_WRITE_BUFFER_BINDING;
static constexpr GLenum BUFFER_INIT_VERTEX_TARGET = GL_COPY_WRITE_BUFFER;
#endif

// ------------ CCommandProcessorFragment_OpenGL3_3
void CCommandProcessorFragment_OpenGL3_3::UseProgram(CGLSLTWProgram *pProgram)
{
	if(m_LastProgramId != pProgram->GetProgramId())
	{
		pProgram->UseProgram();
		m_LastProgramId = pProgram->GetProgramId();
	}
}

bool CCommandProcessorFragment_OpenGL3_3::InitPrimExProgram(CGLSLPrimitiveExProgram *pProgram, CGLSLCompiler *pCompiler, IStorage *pStorage, bool Textured, bool Rotationless)
{
	CGLSL PrimitiveVertexShader;
	CGLSL PrimitiveFragmentShader;
	if(Textured)
		pCompiler->AddDefine("TW_TEXTURED", "");
	if(Rotationless)
		pCompiler->AddDefine("TW_ROTATIONLESS", "");
	PrimitiveVertexShader.LoadShader(pCompiler, pStorage, "shader/primex.vert", GL_VERTEX_SHADER);
	PrimitiveFragmentShader.LoadShader(pCompiler, pStorage, "shader/primex.frag", GL_FRAGMENT_SHADER);
	if(Textured || Rotationless)
		pCompiler->ClearDefines();

	if(!AttachProgramStages(*pProgram, PrimitiveVertexShader, PrimitiveFragmentShader) || !pProgram->LinkProgram())
		return false;

	UseProgram(pProgram);

	pProgram->m_LocPos = pProgram->GetUniformLoc("gPos");
	pProgram->m_LocTextureSampler = pProgram->GetUniformLoc("gTextureSampler");
	pProgram->m_LocRotation = pProgram->GetUniformLoc("gRotation");
	pProgram->m_LocCenter = pProgram->GetUniformLoc("gCenter");
	pProgram->m_LocVertciesColor = pProgram->GetUniformLoc("gVerticesColor");

	if(!Rotationless)
	{
		pProgram->SetUniform(pProgram->m_LocRotation, 0.0f);
		float aCenter[2] = {0.f, 0.f};
		pProgram->SetUniformVec2(pProgram->m_LocCenter, 1, aCenter);
	}
	return true;
}

static bool InitTextUniforms(CGLSLTextProgram &Program)
{
	Program.m_LocPos = Program.GetUniformLoc("gPos");
	Program.m_LocTextureSampler = -1;
	Program.m_LocTextSampler = Program.GetUniformLoc("gTextSampler");
	Program.m_LocTextOutlineSampler = Program.GetUniformLoc("gTextOutlineSampler");
	Program.m_LocColor = Program.GetUniformLoc("gVertColor");
	Program.m_LocOutlineColor = Program.GetUniformLoc("gVertOutlineColor");
	Program.m_LocDiscardTransparent = Program.GetUniformLoc("gDiscardTransparent");
	Program.m_LocTextureSize = Program.GetUniformLoc("gTextureSize");
	return Program.m_LocPos >= 0 && Program.m_LocTextSampler >= 0 && Program.m_LocTextOutlineSampler >= 0 &&
	       Program.m_LocColor >= 0 && Program.m_LocOutlineColor >= 0 && Program.m_LocTextureSize >= 0;
}

void CCommandProcessorFragment_OpenGL3_3::InitInstancedPrograms(const SCommand_Init *pCommand, CGLSLCompiler &Compiler, int VertexUniformComponents)
{
	const auto LoadVariant = [&](CGLSLTWProgram &Program, const char *pDefine, const char *pVert, const char *pFrag, const char *pValue = "") {
		CGLSL Vertex, Fragment;
		Compiler.AddDefine(pDefine, pValue);
		const bool Loaded = Vertex.LoadShader(&Compiler, pCommand->m_pStorage, pVert, GL_VERTEX_SHADER) &&
				    Fragment.LoadShader(&Compiler, pCommand->m_pStorage, pFrag, GL_FRAGMENT_SHADER);
		Compiler.ClearDefines();
		return Loaded && AttachProgramStages(Program, Vertex, Fragment) && Program.LinkProgram();
	};

	// 逐实例颜色与文字描边分别验证。旧资源目录缺少某个变体时，不向前端发布对应能力。
	auto pColored = std::make_unique<CGLSLSpriteMultipleProgram>();
	if(LoadVariant(*pColored, "TW_SPRITE_COLORS", "shader/spritemulti.vert", "shader/spritemulti.frag"))
	{
		pColored->m_LocPos = pColored->GetUniformLoc("gPos");
		pColored->m_LocTextureSampler = pColored->GetUniformLoc("gTextureSampler");
		pColored->m_LocRSP = pColored->GetUniformLoc("gColoredSprites[0]");
		pColored->m_LocCenter = pColored->GetUniformLoc("gCenter");
		pColored->m_LocVertciesColor = -1;
		if(pColored->m_LocPos >= 0 && pColored->m_LocTextureSampler >= 0 && pColored->m_LocRSP >= 0 && pColored->m_LocCenter >= 0)
			m_pColoredSpriteProgram = pColored.release();
	}
	pCommand->m_pCapabilities->m_ColoredSprites = m_pColoredSpriteProgram != nullptr;

	auto pOutlines = std::make_unique<CGLSLTextProgram>();
	Compiler.AddDefine("TW_OUTLINE_VECTORS", std::to_string(CCommandBuffer::SCommand_RenderText::MAX_OUTLINES * 2).c_str());
	if(LoadVariant(*pOutlines, "TW_TEXT_OUTLINES", "shader/text.vert", "shader/text.frag"))
	{
		pOutlines->m_LocTextureSize = pOutlines->GetUniformLoc("gTextureSize");
		pOutlines->m_LocTextOutlineSampler = pOutlines->GetUniformLoc("gTextOutlineSampler");
		m_LocTextOutlines = pOutlines->GetUniformLoc("gOutlines[0]");
		if(pOutlines->m_LocTextureSize >= 0 && pOutlines->m_LocTextOutlineSampler >= 0 && m_LocTextOutlines >= 0)
			m_pTextOutlineProgram = pOutlines.release();
	}
	pCommand->m_pCapabilities->m_TextOutlines = m_pTextOutlineProgram != nullptr;

	pCommand->m_pCapabilities->m_TextStream = false;
#if !defined(CONF_PLATFORM_EMSCRIPTEN)
	// 原生 GL 可直接从实例属性取字形，无需额外的逐顶点缓冲。
	auto pTextStream = std::make_unique<CGLSLTextProgram>();
#if defined(CONF_ARCH_ENDIAN_BIG)
	Compiler.AddDefine("TW_TEXT_STREAM_BIG_ENDIAN", "");
#endif
	if(LoadVariant(*pTextStream, "TW_TEXT_STREAM", "shader/text.vert", "shader/text.frag") && InitTextUniforms(*pTextStream) &&
		glGetAttribLocation(pTextStream->GetProgramId(), "inGlyphBounds") == 0 &&
		glGetAttribLocation(pTextStream->GetProgramId(), "inGlyphBottomLeft") == 5)
	{
		glGenVertexArrays(MAX_STREAM_BUFFER_COUNT, m_aTextStreamVertexArrays);
		if(std::find(std::begin(m_aTextStreamVertexArrays), std::end(m_aTextStreamVertexArrays), 0) == std::end(m_aTextStreamVertexArrays))
			m_pTextStreamProgram = pTextStream.release();
	}
#endif

	// 网格需要逐位传递坐标和颜色。保留投影、图集尺寸的 uniform 余量；旧驱动链接失败时仍使用顶点流。
	pCommand->m_pCapabilities->m_TextGridVectors = 0;
	const unsigned GridVectors = std::min(STextGridView::MAX_VECTORS, static_cast<unsigned>(std::max(0, VertexUniformComponents / 4 - 8)));
#if defined(glUniform4uiv)
	const bool IntegerUniforms = glUniform4uiv != nullptr;
#else
	const bool IntegerUniforms = true;
#endif
	if(IntegerUniforms && GridVectors >= 1 + STextGridView::GlyphWords(1, 1) / 4)
	{
		auto pGrid = std::make_unique<CGLSLTextProgram>();
		if(LoadVariant(*pGrid, "TW_TEXT_GRID", "shader/text.vert", "shader/text.frag", std::to_string(GridVectors).c_str()) && InitTextUniforms(*pGrid))
		{
			m_LocTextGrid = pGrid->GetUniformLoc("gTextGrid[0]");
			if(m_LocTextGrid >= 0)
			{
				m_pTextGridProgram = pGrid.release();
				m_TextGridVectors = GridVectors;
			}
		}
	}

	using TCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	pCommand->m_pCapabilities->m_SpriteTextureSlots = 0;
	GLint TextureUnits = 0;
	glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &TextureUnits);
	// 每个实例恰好是四个 vec4。为旧驱动保留部分 uniform 空间，单次提交不足时按原顺序分片。
	const unsigned Capacity = std::min(TCommand::MAX_LAYERS, static_cast<unsigned>(std::max(0, VertexUniformComponents - 16) / 16));
	// 两类实例共用采样器和纹理槽。分别探测着色器，某个变体失败时保留另一个。
	const bool SplitByTexture = m_IsOpenGLES && m_OpenGLTextureLodBIAS != 0;
	const auto LoadLayers = [&](SSpriteLayerProgram &Pipeline, bool Grid) {
		for(const unsigned Slots : {7u, 5u, 3u, 1u})
		{
			if(TextureUnits < static_cast<int>(Slots) || Capacity < 2 || (Slots == 1 && !Grid))
				continue;
			// ES 带 LOD 偏移必须在同一绘制内采样单张纹理，网格按纹理在前端切段。
			if(Grid && SplitByTexture && Slots != 1)
				continue;
			const unsigned Layers = !Grid && Slots == 3 ? std::min(32u, Capacity) : Capacity;
			Compiler.AddDefine("TW_TEXTURE_SLOTS", std::to_string(SplitByTexture ? 1u : Slots).c_str());
			auto pProgram = std::make_unique<CGLSLTWProgram>();
			if(!LoadVariant(*pProgram, Grid ? "TW_GRID_VECTORS" : "TW_LAYER_VECTORS",
				   Grid ? "shader/materialgrid.vert" : "shader/spritelayers.vert",
				   "shader/spritelayers.frag", std::to_string(Layers * 4).c_str()))
				continue;
			const int Data = pProgram->GetUniformLoc(Grid ? "gGrid[0]" : "gLayers[0]");
			pProgram->m_LocTextureSampler = pProgram->GetUniformLoc("gTextures[0]");
			if(Data < 0 || pProgram->m_LocTextureSampler < 0)
				continue;
			Pipeline = {pProgram.release(), Data, Layers, Slots, 0, SplitByTexture && !Grid};
			return true;
		}
		return false;
	};

	pCommand->m_pCapabilities->m_MaterialGridVectors = 0;
	pCommand->m_pCapabilities->m_MaterialTextureSlots = 1;
	if(LoadLayers(m_MaterialGrid, true))
	{
		pCommand->m_pCapabilities->m_MaterialGridVectors = m_MaterialGrid.m_Capacity * 4;
		pCommand->m_pCapabilities->m_MaterialTextureSlots = m_MaterialGrid.m_Slots;
	}
	if(LoadLayers(m_SpriteLayers, false))
		pCommand->m_pCapabilities->m_SpriteTextureSlots = m_SpriteLayers.m_Slots;
	else
		log_warn("gfx/opengl", "Sprite layer shader unavailable, using individual sprite draws.");
}

bool CCommandProcessorFragment_OpenGL3_3::Cmd_Init(const SCommand_Init *pCommand)
{
	if(!InitOpenGL(pCommand))
		return false;

	GLint VertexUniformComponents = 0;
#if defined(BACKEND_AS_OPENGL_ES)
	glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &VertexUniformComponents);
	VertexUniformComponents *= 4;
#else
	glGetIntegerv(GL_MAX_VERTEX_UNIFORM_COMPONENTS, &VertexUniformComponents);
#endif
	m_MaxQuadsAtOnce = QuadBatchCapacity(VertexUniformComponents);
	if(m_MaxQuadsAtOnce == 0)
		return FailOpenGLInit(pCommand, "OpenGL does not provide enough vertex uniforms for quad rendering.");

	m_OpenGLTextureLodBIAS = g_Config.m_GfxGLTextureLODBIAS;
#if !defined(BACKEND_AS_OPENGL_ES) && defined(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT)
	if(!m_IsOpenGLES && GLEW_EXT_texture_filter_anisotropic)
	{
		GLfloat MaxAniso = 1.0f;
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &MaxAniso);
		m_MaxTextureAnisotropy = std::clamp(static_cast<float>(MaxAniso), 1.0f, 16.0f);
	}
#endif

	glActiveTexture(GL_TEXTURE0);
	m_ActiveTextureUnit = 0;
	m_aSampledTextures = {};

	m_Has2DArrayTextures = true;
	m_Has2DArrayTexturesAsExtension = false;
	m_2DArrayTarget = GL_TEXTURE_2D_ARRAY;
	m_Has3DTextures = false;
	m_HasMipMaps = true;
	m_HasNPOTTextures = true;
	m_HasShaders = true;

	m_pTextureMemoryUsage = pCommand->m_pTextureMemoryUsage;
	m_pTextureMemoryUsage->store(0, std::memory_order_relaxed);
	m_LastBlendMode = EBlendMode::ALPHA;
	m_LastClipEnable = false;
	m_pPrimitiveProgram = new CGLSLPrimitiveProgram;
	m_pPrimitiveProgramTextured = new CGLSLPrimitiveProgram;
	m_pTileProgram = new CGLSLTileProgram;
	m_pTileProgramTextured = new CGLSLTileProgram;
	m_pPrimitive3DProgram = new CGLSLPrimitiveProgram;
	m_pPrimitive3DProgramTextured = new CGLSLPrimitiveProgram;
	m_pBorderTileProgram = new CGLSLTileProgram;
	m_pBorderTileProgramTextured = new CGLSLTileProgram;
	m_pQuadProgram = new CGLSLQuadProgram;
	m_pQuadProgramTextured = new CGLSLQuadProgram;
	m_pQuadProgramGrouped = new CGLSLQuadProgram;
	m_pQuadProgramTexturedGrouped = new CGLSLQuadProgram;
	m_pTextProgram = new CGLSLTextProgram;
	m_pPrimitiveExProgram = new CGLSLPrimitiveExProgram;
	m_pPrimitiveExProgramTextured = new CGLSLPrimitiveExProgram;
	m_pPrimitiveExProgramRotationless = new CGLSLPrimitiveExProgram;
	m_pPrimitiveExProgramTexturedRotationless = new CGLSLPrimitiveExProgram;
	m_pSpriteProgramMultiple = new CGLSLSpriteMultipleProgram;
	AllocateQmPrograms();
	m_LastProgramId = 0;

	// gfx_gl_major=0 表示自动探测，必须用已解析的真实上下文版本生成 GLSL。
	const int ShaderMajor = pCommand->m_RequestedMajor > 0 ? pCommand->m_RequestedMajor : pCommand->m_pCapabilities->m_ContextMajor;
	const int ShaderMinor = pCommand->m_RequestedMajor > 0 ? pCommand->m_RequestedMinor : pCommand->m_pCapabilities->m_ContextMinor;
	const int ShaderPatch = pCommand->m_RequestedMajor > 0 ? pCommand->m_RequestedPatch : pCommand->m_pCapabilities->m_ContextPatch;
	CGLSLCompiler ShaderCompiler(ShaderMajor, ShaderMinor, ShaderPatch, m_IsOpenGLES, m_OpenGLTextureLodBIAS / 1000.0f);

	const auto LinkProgram = [](CGLSLProgram &Program, CGLSL &Vertex, CGLSL &Fragment) {
		return AttachProgramStages(Program, Vertex, Fragment) && Program.LinkProgram();
	};
	const char *pShaderInitError = "Could not initialize a required OpenGL shader program.";

	{
		CGLSL PrimitiveVertexShader;
		CGLSL PrimitiveFragmentShader;
		PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/prim.vert", GL_VERTEX_SHADER);
		PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/prim.frag", GL_FRAGMENT_SHADER);

		if(!LinkProgram(*m_pPrimitiveProgram, PrimitiveVertexShader, PrimitiveFragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pPrimitiveProgram);

		m_pPrimitiveProgram->m_LocPos = m_pPrimitiveProgram->GetUniformLoc("gPos");
		m_pPrimitiveProgram->m_LocTextureSampler = m_pPrimitiveProgram->GetUniformLoc("gTextureSampler");
	}
	{
		CGLSL PrimitiveVertexShader;
		CGLSL PrimitiveFragmentShader;
		ShaderCompiler.AddDefine("TW_TEXTURED", "");
		PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/prim.vert", GL_VERTEX_SHADER);
		PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/prim.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pPrimitiveProgramTextured, PrimitiveVertexShader, PrimitiveFragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pPrimitiveProgramTextured);

		m_pPrimitiveProgramTextured->m_LocPos = m_pPrimitiveProgramTextured->GetUniformLoc("gPos");
		m_pPrimitiveProgramTextured->m_LocTextureSampler = m_pPrimitiveProgramTextured->GetUniformLoc("gTextureSampler");
		m_pPrimitiveProgramTextured->m_LocDither = m_pPrimitiveProgramTextured->GetUniformLoc("gDitherBand");
	}

	{
		CGLSL PrimitiveVertexShader;
		CGLSL PrimitiveFragmentShader;
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.vert", GL_VERTEX_SHADER);
		PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pPrimitive3DProgram, PrimitiveVertexShader, PrimitiveFragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pPrimitive3DProgram);

		m_pPrimitive3DProgram->m_LocPos = m_pPrimitive3DProgram->GetUniformLoc("gPos");
	}
	{
		CGLSL PrimitiveVertexShader;
		CGLSL PrimitiveFragmentShader;
		ShaderCompiler.AddDefine("TW_MODERN_GL", "");
		ShaderCompiler.AddDefine("TW_TEXTURED", "");
		if(!pCommand->m_pCapabilities->m_2DArrayTextures)
			ShaderCompiler.AddDefine("TW_3D_TEXTURED", "");
		PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.vert", GL_VERTEX_SHADER);
		PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pPrimitive3DProgramTextured, PrimitiveVertexShader, PrimitiveFragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pPrimitive3DProgramTextured);

		m_pPrimitive3DProgramTextured->m_LocPos = m_pPrimitive3DProgramTextured->GetUniformLoc("gPos");
		m_pPrimitive3DProgramTextured->m_LocTextureSampler = m_pPrimitive3DProgramTextured->GetUniformLoc("gTextureSampler");
	}

	const bool TileProgramReady = InitTileProgram(m_pTileProgram, ShaderCompiler, pCommand->m_pStorage, false, false);
	const bool TexturedTileProgramReady = InitTileProgram(m_pTileProgramTextured, ShaderCompiler, pCommand->m_pStorage, true, false);
	const bool BorderProgramReady = InitTileProgram(m_pBorderTileProgram, ShaderCompiler, pCommand->m_pStorage, false, true);
	const bool TexturedBorderProgramReady = InitTileProgram(m_pBorderTileProgramTextured, ShaderCompiler, pCommand->m_pStorage, true, true);
	if(!TileProgramReady || !TexturedTileProgramReady || !BorderProgramReady || !TexturedBorderProgramReady)
	{
		// 地图沿用已有的非缓冲绘制路径。
		pCommand->m_pCapabilities->m_TileBuffering = false;
		log_warn("gfx/opengl", "Tile shader unavailable, using unbuffered tile rendering.");
	}

	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_MAX_QUADS", std::to_string(m_MaxQuadsAtOnce).c_str());
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pQuadProgram, VertexShader, FragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pQuadProgram);

		m_pQuadProgram->m_LocPos = m_pQuadProgram->GetUniformLoc("gPos");
		m_pQuadProgram->m_LocColors = m_pQuadProgram->GetUniformLoc("gVertColors");
		m_pQuadProgram->m_LocRotations = m_pQuadProgram->GetUniformLoc("gRotations");
		m_pQuadProgram->m_LocOffsets = m_pQuadProgram->GetUniformLoc("gOffsets");
		m_pQuadProgram->m_LocQuadOffset = m_pQuadProgram->GetUniformLoc("gQuadOffset");
		m_pQuadProgram->m_LocDither = m_pQuadProgram->GetUniformLoc("gDitherBand");
	}
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_QUAD_TEXTURED", "");
		ShaderCompiler.AddDefine("TW_MAX_QUADS", std::to_string(m_MaxQuadsAtOnce).c_str());
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pQuadProgramTextured, VertexShader, FragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pQuadProgramTextured);

		m_pQuadProgramTextured->m_LocPos = m_pQuadProgramTextured->GetUniformLoc("gPos");
		m_pQuadProgramTextured->m_LocTextureSampler = m_pQuadProgramTextured->GetUniformLoc("gTextureSampler");
		m_pQuadProgramTextured->m_LocColors = m_pQuadProgramTextured->GetUniformLoc("gVertColors");
		m_pQuadProgramTextured->m_LocRotations = m_pQuadProgramTextured->GetUniformLoc("gRotations");
		m_pQuadProgramTextured->m_LocOffsets = m_pQuadProgramTextured->GetUniformLoc("gOffsets");
		m_pQuadProgramTextured->m_LocQuadOffset = m_pQuadProgramTextured->GetUniformLoc("gQuadOffset");
	}
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_QUAD_GROUPED", "");
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pQuadProgramGrouped, VertexShader, FragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pQuadProgramGrouped);

		m_pQuadProgramGrouped->m_LocPos = m_pQuadProgramGrouped->GetUniformLoc("gPos");
		m_pQuadProgramGrouped->m_LocColors = m_pQuadProgramGrouped->GetUniformLoc("gVertColors");
		m_pQuadProgramGrouped->m_LocRotations = m_pQuadProgramGrouped->GetUniformLoc("gRotations");
		m_pQuadProgramGrouped->m_LocOffsets = m_pQuadProgramGrouped->GetUniformLoc("gOffsets");
		m_pQuadProgramGrouped->m_LocDither = m_pQuadProgramGrouped->GetUniformLoc("gDitherBand");
	}
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		ShaderCompiler.AddDefine("TW_QUAD_TEXTURED", "");
		ShaderCompiler.AddDefine("TW_QUAD_GROUPED", "");
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/quad.frag", GL_FRAGMENT_SHADER);
		ShaderCompiler.ClearDefines();

		if(!LinkProgram(*m_pQuadProgramTexturedGrouped, VertexShader, FragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pQuadProgramTexturedGrouped);

		m_pQuadProgramTexturedGrouped->m_LocPos = m_pQuadProgramTexturedGrouped->GetUniformLoc("gPos");
		m_pQuadProgramTexturedGrouped->m_LocTextureSampler = m_pQuadProgramTexturedGrouped->GetUniformLoc("gTextureSampler");
		m_pQuadProgramTexturedGrouped->m_LocColors = m_pQuadProgramTexturedGrouped->GetUniformLoc("gVertColors");
		m_pQuadProgramTexturedGrouped->m_LocRotations = m_pQuadProgramTexturedGrouped->GetUniformLoc("gRotations");
		m_pQuadProgramTexturedGrouped->m_LocOffsets = m_pQuadProgramTexturedGrouped->GetUniformLoc("gOffsets");
	}
	{
		CGLSL VertexShader;
		CGLSL FragmentShader;
		VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/text.vert", GL_VERTEX_SHADER);
		FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/text.frag", GL_FRAGMENT_SHADER);

		if(!LinkProgram(*m_pTextProgram, VertexShader, FragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pTextProgram);

		InitTextUniforms(*m_pTextProgram);
	}
	if(!InitPrimExProgram(m_pPrimitiveExProgram, &ShaderCompiler, pCommand->m_pStorage, false, false) ||
		!InitPrimExProgram(m_pPrimitiveExProgramTextured, &ShaderCompiler, pCommand->m_pStorage, true, false) ||
		!InitPrimExProgram(m_pPrimitiveExProgramRotationless, &ShaderCompiler, pCommand->m_pStorage, false, true) ||
		!InitPrimExProgram(m_pPrimitiveExProgramTexturedRotationless, &ShaderCompiler, pCommand->m_pStorage, true, true))
		return FailOpenGLInit(pCommand, pShaderInitError);
	{
		CGLSL PrimitiveVertexShader;
		CGLSL PrimitiveFragmentShader;
		PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/spritemulti.vert", GL_VERTEX_SHADER);
		PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/spritemulti.frag", GL_FRAGMENT_SHADER);

		if(!LinkProgram(*m_pSpriteProgramMultiple, PrimitiveVertexShader, PrimitiveFragmentShader))
			return FailOpenGLInit(pCommand, pShaderInitError);

		UseProgram(m_pSpriteProgramMultiple);

		m_pSpriteProgramMultiple->m_LocPos = m_pSpriteProgramMultiple->GetUniformLoc("gPos");
		m_pSpriteProgramMultiple->m_LocTextureSampler = m_pSpriteProgramMultiple->GetUniformLoc("gTextureSampler");
		m_pSpriteProgramMultiple->m_LocRSP = m_pSpriteProgramMultiple->GetUniformLoc("gRSP[0]");
		m_pSpriteProgramMultiple->m_LocCenter = m_pSpriteProgramMultiple->GetUniformLoc("gCenter");
		m_pSpriteProgramMultiple->m_LocVertciesColor = m_pSpriteProgramMultiple->GetUniformLoc("gVerticesColor");

		float aCenter[2] = {0.f, 0.f};
		m_pSpriteProgramMultiple->SetUniformVec2(m_pSpriteProgramMultiple->m_LocCenter, 1, aCenter);
	}
	LoadQmPrograms(pCommand, ShaderCompiler, ShaderMajor, ShaderMinor, ShaderPatch);
	InitInstancedPrograms(pCommand, ShaderCompiler, VertexUniformComponents);

	m_LastStreamBuffer = 0;

	if(m_ProceduralRingProgramValid || m_ProceduralEntityProgramValid)
	{
		// WebGL 也需要至少一个非实例属性。四个纹理坐标只创建一次，所有批次共用。
		constexpr GLubyte aCorners[] = {0, 0, 1, 0, 1, 1, 0, 1};
		glGenBuffers(1, &m_InstanceUvBuffer);
		GLint UvBytes = 0;
		if(m_InstanceUvBuffer)
		{
			glBindBuffer(GL_ARRAY_BUFFER, m_InstanceUvBuffer);
			glBufferData(GL_ARRAY_BUFFER, sizeof(aCorners), aCorners, GL_STATIC_DRAW);
			glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &UvBytes);
		}
		const auto PrepareArrays = [UvBytes](auto &aArrays) {
			if(UvBytes != static_cast<GLint>(sizeof(aCorners)))
				return false;
			glGenVertexArrays(MAX_STREAM_BUFFER_COUNT, aArrays);
			return std::find(std::begin(aArrays), std::end(aArrays), 0) == std::end(aArrays);
		};
		m_ProceduralRingProgramValid = m_ProceduralRingProgramValid && PrepareArrays(m_aRingVertexArrays);
		m_ProceduralEntityProgramValid = m_ProceduralEntityProgramValid && PrepareArrays(m_aEntityVertexArrays);
	}

	glGenBuffers(MAX_STREAM_BUFFER_COUNT, m_aPrimitiveDrawBufferId);
	glGenVertexArrays(MAX_STREAM_BUFFER_COUNT, m_aPrimitiveDrawVertexId);
	glGenVertexArrays(MAX_STREAM_BUFFER_COUNT, m_aSolidVertexArrays);
#if !defined(CONF_PLATFORM_EMSCRIPTEN) && defined(GL_TEXTURE_SWIZZLE_A)
	const auto &Caps = *pCommand->m_pCapabilities;
	pCommand->m_pCapabilities->m_MaskTextures = Caps.m_ContextMajor > 3 || (Caps.m_ContextMajor == 3 && (m_IsOpenGLES || Caps.m_ContextMinor >= 3));
#endif
	pCommand->m_pCapabilities->m_SolidStream = std::find(std::begin(m_aSolidVertexArrays), std::end(m_aSolidVertexArrays), 0) == std::end(m_aSolidVertexArrays);
	glGenBuffers(1, &m_PrimitiveDrawBufferIdTex3D);
	glGenVertexArrays(1, &m_PrimitiveDrawVertexIdTex3D);
	// 只依赖 gl_VertexID 的绘制共用无顶点属性的 VAO，避免占用流式缓冲区。
	glGenVertexArrays(1, &m_QuadVertexArray);
	if(std::find(std::begin(m_aPrimitiveDrawBufferId), std::end(m_aPrimitiveDrawBufferId), 0) != std::end(m_aPrimitiveDrawBufferId) ||
		std::find(std::begin(m_aPrimitiveDrawVertexId), std::end(m_aPrimitiveDrawVertexId), 0) != std::end(m_aPrimitiveDrawVertexId) ||
		m_PrimitiveDrawBufferIdTex3D == 0 || m_PrimitiveDrawVertexIdTex3D == 0 || m_QuadVertexArray == 0)
		return FailOpenGLInit(pCommand, "Could not create OpenGL stream buffers.");

	for(int i = 0; i < MAX_STREAM_BUFFER_COUNT; ++i)
	{
		glBindBuffer(GL_ARRAY_BUFFER, m_aPrimitiveDrawBufferId[i]);
		glBindVertexArray(m_aPrimitiveDrawVertexId[i]);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glEnableVertexAttribArray(2);

		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(CCommandBuffer::SVertex), 0);
		glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(CCommandBuffer::SVertex), (void *)(sizeof(float) * 2));
		glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(CCommandBuffer::SVertex), (void *)(sizeof(float) * 4));

		m_aLastIndexBufferBound[i] = 0;

		if(pCommand->m_pCapabilities->m_SolidStream)
		{
			glBindVertexArray(m_aSolidVertexArrays[i]);
			glEnableVertexAttribArray(0);
			glEnableVertexAttribArray(2);
			glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(GL_SSolidVertex), nullptr);
			glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GL_SSolidVertex), reinterpret_cast<void *>(offsetof(GL_SSolidVertex, m_Color)));
		}
		if(m_ProceduralEntityProgramValid)
			SetupEntityArray(m_aEntityVertexArrays[i], m_aPrimitiveDrawBufferId[i]);
		if(m_ProceduralRingProgramValid)
		{
			using T = CGLSLProceduralRingProgram;
			using SInstance = CCommandBuffer::SCommand_RenderProceduralRing::SInstance;
			BindInstanceArray(m_aRingVertexArrays[i], m_aPrimitiveDrawBufferId[i], T::ATTR_COLOR);
			glVertexAttribPointer(T::ATTR_POS_01, 4, GL_FLOAT, GL_FALSE, sizeof(SInstance), nullptr);
			glVertexAttribPointer(T::ATTR_POS_23, 4, GL_FLOAT, GL_FALSE, sizeof(SInstance), reinterpret_cast<void *>(offsetof(SInstance, m_Pos23)));
			glVertexAttribPointer(T::ATTR_RING, 4, GL_FLOAT, GL_FALSE, sizeof(SInstance), reinterpret_cast<void *>(offsetof(SInstance, m_Ring)));
			glVertexAttribPointer(T::ATTR_COLOR, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(SInstance), reinterpret_cast<void *>(offsetof(SInstance, m_Color)));
		}
		if(m_pTextStreamProgram)
		{
			// 文字和色块共用流式 VBO，各自绑定独立视图。颜色沿用普通文字的无符号字节归一化，四角独立插值。
			using SGlyph = CCommandBuffer::SCommand_RenderText::SGlyph;
			static_assert(sizeof(SGlyph) == 48);
			glBindVertexArray(m_aTextStreamVertexArrays[i]);
			for(unsigned Attribute = 0; Attribute < 6; ++Attribute)
			{
				glEnableVertexAttribArray(Attribute);
				glVertexAttribDivisor(Attribute, 1);
			}
			glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(SGlyph), nullptr);
			glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SGlyph), reinterpret_cast<void *>(offsetof(SGlyph, m_Uv)));
			for(unsigned Corner = 0; Corner < 4; ++Corner)
				glVertexAttribPointer(2 + Corner, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(SGlyph), reinterpret_cast<void *>(offsetof(SGlyph, m_aColors) + Corner * sizeof(uint32_t)));
		}
	}
	pCommand->m_pCapabilities->m_TextStream = m_pTextStreamProgram != nullptr;
	pCommand->m_pCapabilities->m_ProceduralRing.store(m_ProceduralRingProgramValid, std::memory_order_release);
	pCommand->m_pCapabilities->m_ProceduralEntityBatch.store(m_ProceduralEntityProgramValid, std::memory_order_release);

	glBindBuffer(GL_ARRAY_BUFFER, m_PrimitiveDrawBufferIdTex3D);
	glBindVertexArray(m_PrimitiveDrawVertexIdTex3D);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glEnableVertexAttribArray(2);

	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(CCommandBuffer::SVertexTex3DStream), 0);
	glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(CCommandBuffer::SVertexTex3DStream), (void *)(sizeof(float) * 2));
	glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(CCommandBuffer::SVertexTex3DStream), (void *)(sizeof(float) * 2 + sizeof(unsigned char) * 4));

	glBindVertexArray(0);
	glGenBuffers(1, &m_QuadDrawIndexBufferId);
	if(m_QuadDrawIndexBufferId == 0)
		return FailOpenGLInit(pCommand, "Could not create the OpenGL quad index buffer.");
	glBindBuffer(BUFFER_INIT_INDEX_TARGET, m_QuadDrawIndexBufferId);

	uint32_t aIndices[CCommandBuffer::MAX_VERTICES / 4 * 6];
	if(!FillGraphicsQuadIndices(aIndices))
		return FailOpenGLInit(pCommand, "Invalid initial OpenGL quad index count.");
	glBufferData(BUFFER_INIT_INDEX_TARGET, sizeof(aIndices), aIndices, GL_STATIC_DRAW);
	GLint InitialIndexBytes = 0;
	glGetBufferParameteriv(BUFFER_INIT_INDEX_TARGET, GL_BUFFER_SIZE, &InitialIndexBytes);
	if(InitialIndexBytes != static_cast<GLint>(sizeof(aIndices)))
		return FailOpenGLInit(pCommand, "Could not allocate the OpenGL quad index buffer.");

	m_CurrentIndicesInBuffer = CCommandBuffer::MAX_VERTICES / 4 * 6;

	if(m_MaterialGrid.m_pProgram || m_pTextGridProgram)
	{
		glGenBuffers(1, &m_MaterialIndexBuffer);
		GLint Bytes = 0;
		if(m_MaterialIndexBuffer)
		{
			const auto &Grid = SDeviceMaterialIndices::Shared();
			glBindVertexArray(m_QuadVertexArray);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_MaterialIndexBuffer);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(Grid), &Grid, GL_STATIC_DRAW);
			glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &Bytes);
			glBindVertexArray(0);
		}
		if(Bytes != static_cast<GLint>(sizeof(SDeviceMaterialIndices)))
		{
			// 仅撤销网格能力。前端仍可按原有密度展开顶点，普通精灵继续实例化。
			glDeleteBuffers(1, &m_MaterialIndexBuffer);
			m_MaterialIndexBuffer = 0;
			pCommand->m_pCapabilities->m_MaterialGridVectors = 0;
			pCommand->m_pCapabilities->m_MaterialTextureSlots = 1;
		}
	}
	if(m_MaterialIndexBuffer)
		pCommand->m_pCapabilities->m_TextGridVectors = m_TextGridVectors;
	m_vTextures.resize(CCommandBuffer::MAX_TEXTURES);

	m_ClearColor.r = m_ClearColor.g = m_ClearColor.b = -1.f;

	return true;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_Shutdown(const SCommand_Shutdown *pCommand)
{
	if(m_pBackendCapabilities != nullptr)
	{
		m_pBackendCapabilities->m_SpriteTextureSlots = 0;
		m_pBackendCapabilities->m_MaterialGridVectors = 0;
		m_pBackendCapabilities->m_MaterialTextureSlots = 1;
		m_pBackendCapabilities->m_TextOutlines = false;
		m_pBackendCapabilities->m_SolidStream = false;
		m_pBackendCapabilities->m_MaskTextures = false;
		m_pBackendCapabilities->m_TextStream = false;
		m_pBackendCapabilities->m_TextGridVectors = 0;
		m_pBackendCapabilities->m_ColoredSprites = false;
		m_pBackendCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
		m_pBackendCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
		m_pBackendCapabilities->m_Render3D.store(false, std::memory_order_release);
		m_pBackendCapabilities = nullptr;
	}

	if(m_LastProgramId != 0)
	{
		glUseProgram(0);
		m_LastProgramId = 0;
	}
	DestroyBackbufferCaptureResolveTarget();

	// 部分初始化仅释放已创建对象；program 析构负责其 GL 句柄。
	delete std::exchange(m_pPrimitiveProgram, nullptr);
	delete std::exchange(m_pPrimitiveProgramTextured, nullptr);
	delete std::exchange(m_pBorderTileProgram, nullptr);
	delete std::exchange(m_pBorderTileProgramTextured, nullptr);
	delete std::exchange(m_pQuadProgram, nullptr);
	delete std::exchange(m_pQuadProgramTextured, nullptr);
	delete std::exchange(m_pQuadProgramGrouped, nullptr);
	delete std::exchange(m_pQuadProgramTexturedGrouped, nullptr);
	delete std::exchange(m_pTileProgram, nullptr);
	delete std::exchange(m_pTileProgramTextured, nullptr);
	delete std::exchange(m_pPrimitive3DProgram, nullptr);
	delete std::exchange(m_pPrimitive3DProgramTextured, nullptr);
	delete std::exchange(m_pTextProgram, nullptr);
	delete std::exchange(m_pTextStreamProgram, nullptr);
	delete std::exchange(m_pTextGridProgram, nullptr);
	m_LocTextGrid = -1;
	m_TextGridVectors = 0;
	delete std::exchange(m_pTextOutlineProgram, nullptr);
	m_LocTextOutlines = -1;
	delete std::exchange(m_pPrimitiveExProgram, nullptr);
	delete std::exchange(m_pPrimitiveExProgramTextured, nullptr);
	delete std::exchange(m_pPrimitiveExProgramRotationless, nullptr);
	delete std::exchange(m_pPrimitiveExProgramTexturedRotationless, nullptr);
	delete std::exchange(m_pSpriteProgramMultiple, nullptr);
	delete std::exchange(m_pColoredSpriteProgram, nullptr);
	delete m_SpriteLayers.m_pProgram;
	m_SpriteLayers = {};
	delete m_MaterialGrid.m_pProgram;
	m_MaterialGrid = {};
	FreeQmPrograms();

	for(int i = 0; i < MAX_STREAM_BUFFER_COUNT; ++i)
	{
		if(m_aSolidVertexArrays[i] != 0)
		{
			glDeleteVertexArrays(1, &m_aSolidVertexArrays[i]);
			m_aSolidVertexArrays[i] = 0;
		}
		if(m_aEntityVertexArrays[i] != 0)
		{
			glDeleteVertexArrays(1, &m_aEntityVertexArrays[i]);
			m_aEntityVertexArrays[i] = 0;
		}
		if(m_aRingVertexArrays[i] != 0)
		{
			glDeleteVertexArrays(1, &m_aRingVertexArrays[i]);
			m_aRingVertexArrays[i] = 0;
		}
		if(m_aTextStreamVertexArrays[i] != 0)
		{
			glDeleteVertexArrays(1, &m_aTextStreamVertexArrays[i]);
			m_aTextStreamVertexArrays[i] = 0;
		}
		if(m_aPrimitiveDrawVertexId[i] != 0)
			glDeleteVertexArrays(1, &m_aPrimitiveDrawVertexId[i]);
		if(m_aPrimitiveDrawBufferId[i] != 0)
			glDeleteBuffers(1, &m_aPrimitiveDrawBufferId[i]);
	}
	for(auto &Entry : m_aEntityBuffers)
	{
		if(Entry.m_Array)
			glDeleteVertexArrays(1, &Entry.m_Array);
		if(Entry.m_Buffer)
			glDeleteBuffers(1, &Entry.m_Buffer);
		Entry = {};
	}
	m_NextEntityBuffer = 0;
	if(m_InstanceUvBuffer)
	{
		glDeleteBuffers(1, &m_InstanceUvBuffer);
		m_InstanceUvBuffer = 0;
	}
	if(m_MaterialIndexBuffer)
	{
		glDeleteBuffers(1, &m_MaterialIndexBuffer);
		m_MaterialIndexBuffer = 0;
	}
	if(m_QuadVertexArray != 0)
	{
		glDeleteVertexArrays(1, &m_QuadVertexArray);
		m_QuadVertexArray = 0;
	}
	if(m_PrimitiveDrawVertexIdTex3D != 0)
		glDeleteVertexArrays(1, &m_PrimitiveDrawVertexIdTex3D);
	if(m_PrimitiveDrawBufferIdTex3D != 0)
		glDeleteBuffers(1, &m_PrimitiveDrawBufferIdTex3D);
	if(m_QuadDrawIndexBufferId != 0)
		glDeleteBuffers(1, &m_QuadDrawIndexBufferId);

	for(int i = 0; i < (int)m_vTextures.size(); ++i)
	{
		DestroyTexture(i);
	}

	for(size_t i = 0; i < m_vBufferContainers.size(); ++i)
	{
		DestroyBufferContainer(i);
	}

	m_vBufferContainers.clear();
}

void CCommandProcessorFragment_OpenGL3_3::UpdateBoundTexture(int Slot, int X, int Y, int Width, int Height, int GLFormat, const uint8_t *pPixels)
{
	CGraphicsUploadData<uint8_t> pResized;

	if(m_vTextures[Slot].m_RescaleCount > 0)
	{
		const int OldWidth = Width;
		const int OldHeight = Height;
		for(int i = 0; i < m_vTextures[Slot].m_RescaleCount; ++i)
		{
			Width >>= 1;
			Height >>= 1;

			X /= 2;
			Y /= 2;
		}

		pResized.reset(ResizeImage(pPixels, OldWidth, OldHeight, Width, Height, GLFormatToPixelSize(GLFormat)));
		if(pResized == nullptr)
			return;
		pPixels = pResized.get();
	}

	glTexSubImage2D(GL_TEXTURE_2D, 0, X, Y, Width, Height, GLFormat, GL_UNSIGNED_BYTE, pPixels);
}

void CCommandProcessorFragment_OpenGL3_3::TextureCreate(int Slot, int Width, int Height, int GLFormat, int GLStoreFormat, int Flags, CGraphicsUploadData<uint8_t> pTexData)
{
	while(Slot >= (int)m_vTextures.size())
		m_vTextures.resize(m_vTextures.size() * 2);

	// resample if needed
	int RescaleCount = 0;
	const bool Mask = (Flags & (TextureFlag::ALPHA_MASK | TextureFlag::GRAY_ALPHA_MASK)) != 0;
	const size_t PixelSize = GLFormat == GL_RG ? 2 : GLFormatToPixelSize(GLFormat);
	if(GLFormat == GL_RGBA || Mask)
	{
		if(Width > m_MaxTexSize || Height > m_MaxTexSize)
		{
			const int OldWidth = Width;
			const int OldHeight = Height;
			do
			{
				Width >>= 1;
				Height >>= 1;
				++RescaleCount;
			} while(Width > m_MaxTexSize || Height > m_MaxTexSize);

			pTexData.reset(ResizeImage(pTexData.get(), OldWidth, OldHeight, Width, Height, PixelSize));
			if(pTexData == nullptr)
				return;
		}
	}
	m_vTextures[Slot].m_Width = Width;
	m_vTextures[Slot].m_Height = Height;
	m_vTextures[Slot].m_RescaleCount = RescaleCount;

	if(GLStoreFormat == GL_RED)
		GLStoreFormat = GL_R8;

	if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
	{
		glGenTextures(1, &m_vTextures[Slot].m_Tex);
		glGenSamplers(1, &m_vTextures[Slot].m_Sampler);
		BindSampledTexture(0, GL_TEXTURE_2D, m_vTextures[Slot].m_Tex, m_vTextures[Slot].m_Sampler);
#if !defined(CONF_PLATFORM_EMSCRIPTEN) && defined(GL_TEXTURE_SWIZZLE_A)
		if(Mask)
		{
			const GLint Gray = GLFormat == GL_RG ? GL_RED : GL_ONE;
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, Gray);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, Gray);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, Gray);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GLFormat == GL_RG ? GL_GREEN : GL_RED);
		}
#endif
	}

	if(Flags & TextureFlag::NO_MIPMAPS)
	{
		if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexImage2D(GL_TEXTURE_2D, 0, GLStoreFormat, Width, Height, 0, GLFormat, GL_UNSIGNED_BYTE, pTexData.get());
		}
	}
	else
	{
		if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
		{
			glSamplerParameteri(m_vTextures[Slot].m_Sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
#if !defined(BACKEND_AS_OPENGL_ES) && defined(GL_TEXTURE_MAX_ANISOTROPY_EXT)
			if(m_MaxTextureAnisotropy > 1.0f && !m_IsOpenGLES)
				glSamplerParameterf(m_vTextures[Slot].m_Sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT, m_MaxTextureAnisotropy);
#endif

#ifndef BACKEND_AS_OPENGL_ES
			if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
				glSamplerParameterf(m_vTextures[Slot].m_Sampler, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

			// prevent mipmap display bugs, when zooming out far
			if(Width >= 1024 && Height >= 1024)
			{
				glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 5.f);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LOD, 5);
			}
			glTexImage2D(GL_TEXTURE_2D, 0, GLStoreFormat, Width, Height, 0, GLFormat, GL_UNSIGNED_BYTE, pTexData.get());
			glGenerateMipmap(GL_TEXTURE_2D);
		}

		if((Flags & TextureFlag::TO_2D_ARRAY_TEXTURE) != 0)
		{
			glGenTextures(1, &m_vTextures[Slot].m_Tex2DArray);
			glGenSamplers(1, &m_vTextures[Slot].m_Sampler2DArray);
			BindSampledTexture(0, GL_TEXTURE_2D_ARRAY, m_vTextures[Slot].m_Tex2DArray, m_vTextures[Slot].m_Sampler2DArray);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

#ifndef BACKEND_AS_OPENGL_ES
			if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
				glSamplerParameterf(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

			int ConvertWidth = Width;
			int ConvertHeight = Height;

			if(ConvertWidth == 0 || (ConvertWidth % 16) != 0 || ConvertHeight == 0 || (ConvertHeight % 16) != 0)
			{
				int NewWidth = std::max<int>(HighestBit(ConvertWidth), 16);
				int NewHeight = std::max<int>(HighestBit(ConvertHeight), 16);
				CGraphicsUploadData<uint8_t> pNewTexData(ResizeImage(pTexData.get(), ConvertWidth, ConvertHeight, NewWidth, NewHeight, PixelSize));
				log_debug("gfx/opengl", "3D/2D array texture was resized. Slot=%d Size=(%d, %d) Resized=(%d, %d)", Slot, ConvertWidth, ConvertHeight, NewWidth, NewHeight);

				ConvertWidth = NewWidth;
				ConvertHeight = NewHeight;

				pTexData = std::move(pNewTexData);
				if(pTexData == nullptr)
				{
					return;
				}
			}

			size_t Image3DDataSize = 0;
			if(!TextureBufferSize(ConvertWidth, ConvertHeight, PixelSize, Image3DDataSize))
			{
				return;
			}
			CGraphicsUploadData<uint8_t> pImageData3D(static_cast<uint8_t *>(malloc(Image3DDataSize)));
			if(!pImageData3D)
			{
				return;
			}

			int Image3DWidth, Image3DHeight;

			Texture2DTo3D(pTexData.get(), ConvertWidth, ConvertHeight, PixelSize, 16, 16, pImageData3D.get(), Image3DWidth, Image3DHeight);
			glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GLStoreFormat, Image3DWidth, Image3DHeight, 256, 0, GLFormat, GL_UNSIGNED_BYTE, pImageData3D.get());
			glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
		}
	}

	// This is the initial value for the wrap modes
	m_vTextures[Slot].m_LastWrapMode = EWrapMode::REPEAT;

	// calculate memory usage
	m_vTextures[Slot].m_MemSize = (size_t)Width * Height * PixelSize;
	while(Width > 2 && Height > 2)
	{
		Width >>= 1;
		Height >>= 1;
		m_vTextures[Slot].m_MemSize += (size_t)Width * Height * PixelSize;
	}
	m_pTextureMemoryUsage->store(m_pTextureMemoryUsage->load(std::memory_order_relaxed) + m_vTextures[Slot].m_MemSize, std::memory_order_relaxed);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand)
{
	auto Release = TakeGraphicsUploadRelease(pCommand->m_Release);
	const int Flags = pCommand->m_Flags;
	const int Format = Flags & TextureFlag::ALPHA_MASK ? GL_RED : Flags & TextureFlag::GRAY_ALPHA_MASK ? GL_RG : GL_RGBA;
	TextureCreate(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, Format, Format == GL_RG ? GL_RG8 : Format, Flags, TakeGraphicsUpload(pCommand->m_pData));
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_Texture_Update(const CCommandBuffer::SCommand_Texture_Update *pCommand)
{
	const int Slot = pCommand->m_Slot;
	BindSampledTexture(0, GL_TEXTURE_2D, m_vTextures[Slot].m_Tex, m_vTextures[Slot].m_Sampler);
	pCommand->ConsumePixels([&](const uint8_t *pPixels) {
		UpdateBoundTexture(Slot, pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height, GL_RGBA, pPixels);
	});
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand)
{
	auto pData = TakeGraphicsUpload(pCommand->m_pData);
	const int Slot = pCommand->m_Slot;
	BindSampledTexture(0, GL_TEXTURE_2D, m_vTextures[Slot].m_Tex, m_vTextures[Slot].m_Sampler);
	pCommand->View(pData.get()).Visit([&](const auto &Region, const uint8_t *pPixels) {
		UpdateBoundTexture(Slot, Region.m_X, Region.m_Y, Region.m_Width, Region.m_Height, GL_RED, pPixels);
		return true;
	});
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_TextTextures_Destroy(const CCommandBuffer::SCommand_TextTextures_Destroy *pCommand)
{
	DestroyTexture(pCommand->m_Slot);
	DestroyTexture(pCommand->m_SlotOutline);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand)
{
	auto pTextData = TakeGraphicsUpload(pCommand->m_pTextData);
	auto pOutlineData = TakeGraphicsUpload(pCommand->m_pTextOutlineData);
	TextureCreate(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, GL_RED, GL_RED, TextureFlag::NO_MIPMAPS, std::move(pTextData));
	TextureCreate(pCommand->m_SlotOutline, pCommand->m_Width, pCommand->m_Height, GL_RED, GL_RED, TextureFlag::NO_MIPMAPS, std::move(pOutlineData));
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand)
{
	// if clip is still active, force disable it for clearing, enable it again afterwards
	bool ClipWasEnabled = m_LastClipEnable;
	if(ClipWasEnabled)
	{
		glDisable(GL_SCISSOR_TEST);
	}
	if(m_HasDisplayCutout)
	{
		glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
		m_ClearColor.r = m_ClearColor.g = m_ClearColor.b = 0.0f;
		glClear(GL_COLOR_BUFFER_BIT);
		SetScissor(m_ViewportX, m_ViewportY, m_CanvasWidth, m_CanvasHeight);
		glEnable(GL_SCISSOR_TEST);
	}
	if(pCommand->m_Color.r != m_ClearColor.r || pCommand->m_Color.g != m_ClearColor.g || pCommand->m_Color.b != m_ClearColor.b)
	{
		glClearColor(pCommand->m_Color.r, pCommand->m_Color.g, pCommand->m_Color.b, 0.0f);
		m_ClearColor = pCommand->m_Color;
	}
	glClear(GL_COLOR_BUFFER_BIT);
	if(ClipWasEnabled)
	{
		glEnable(GL_SCISSOR_TEST);
	}
	else if(m_HasDisplayCutout)
	{
		glDisable(GL_SCISSOR_TEST);
	}
}

void CCommandProcessorFragment_OpenGL3_3::BindInstanceArray(TWGLuint Array, TWGLuint Buffer, int LastAttribute)
{
	static_assert(CGLSLProceduralRingProgram::ATTR_UV == 0 && CGLSLProceduralEntityProgram::ATTR_UV == 0);
	glBindVertexArray(Array);
	glBindBuffer(GL_ARRAY_BUFFER, m_InstanceUvBuffer);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_UNSIGNED_BYTE, GL_FALSE, 2, nullptr);
	glBindBuffer(GL_ARRAY_BUFFER, Buffer);
	for(int Attribute = 1; Attribute <= LastAttribute; ++Attribute)
	{
		glEnableVertexAttribArray(Attribute);
		glVertexAttribDivisor(Attribute, 1);
	}
}

void CCommandProcessorFragment_OpenGL3_3::SetupEntityArray(TWGLuint Array, TWGLuint Buffer)
{
	using T = CGLSLProceduralEntityProgram;
	using SInstance = CCommandBuffer::SCommand_RenderProceduralEntityBatch::SInstance;
	BindInstanceArray(Array, Buffer, T::ATTR_MATERIAL);
	glVertexAttribPointer(T::ATTR_BOUNDS, 4, GL_FLOAT, GL_FALSE, sizeof(SInstance), nullptr);
	glVertexAttribPointer(T::ATTR_MATERIAL, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(SInstance), reinterpret_cast<void *>(offsetof(SInstance, m_Material)));
}

bool CCommandProcessorFragment_OpenGL3_3::BindEntitySurface(const CGraphicsStreamRun::SDraw &Draw)
{
	for(const auto &Entry : m_aEntityBuffers)
	{
		if(Entry.m_Key != Draw.m_CacheKey)
			continue;
		glBindVertexArray(Entry.m_Array);
		return true;
	}

	// 先建立新缓冲再替换旧对象。分配失败仍走即时上传，旧数据不会被误当成新视图。
	auto &Entry = m_aEntityBuffers[m_NextEntityBuffer];
	if(!Entry.m_Array)
		glGenVertexArrays(1, &Entry.m_Array);
	if(!Entry.m_Array)
		return false;
	TWGLuint Buffer = 0;
	glGenBuffers(1, &Buffer);
	if(!Buffer)
		return false;
	glBindBuffer(GL_ARRAY_BUFFER, Buffer);
	glBufferData(GL_ARRAY_BUFFER, Draw.m_UploadBytes, Draw.m_pVertices, GL_STATIC_DRAW);
	GLint Size = 0;
	glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &Size);
	if(Size != static_cast<GLint>(Draw.m_UploadBytes))
	{
		glDeleteBuffers(1, &Buffer);
		return false;
	}
	SetupEntityArray(Entry.m_Array, Buffer);
	if(Entry.m_Buffer)
		glDeleteBuffers(1, &Entry.m_Buffer);
	Entry.m_Buffer = Buffer;
	Entry.m_Key = Draw.m_CacheKey;
	m_NextEntityBuffer = (m_NextEntityBuffer + 1) % m_aEntityBuffers.size();
	return true;
}

void CCommandProcessorFragment_OpenGL3_3::DrawStream(const CCommandBuffer::SCommand &Command)
{
	const auto Draw = m_StreamRun.Take(Command);
	if(!Draw.m_Count)
		return;

	if(Draw.m_CacheKey && BindEntitySurface(Draw))
	{
		glDrawArraysInstanced(GL_TRIANGLE_FAN, 0, 4, Draw.m_Count);
		return;
	}

	const bool Tex3D = Draw.m_Layout == CGraphicsStreamRun::ELayout::TEX3D;
	const bool Solid = Draw.m_Layout == CGraphicsStreamRun::ELayout::SOLID;
	if(Draw.m_UploadBytes)
	{
		if(!Tex3D)
		{
			m_CurrentStreamBuffer = m_LastStreamBuffer;
			m_LastStreamBuffer = (m_LastStreamBuffer + 1) % MAX_STREAM_BUFFER_COUNT;
		}
		glBindBuffer(GL_ARRAY_BUFFER, Tex3D ? m_PrimitiveDrawBufferIdTex3D : m_aPrimitiveDrawBufferId[m_CurrentStreamBuffer]);
		glBufferData(GL_ARRAY_BUFFER, Draw.m_UploadBytes, Draw.m_pVertices, GL_STREAM_DRAW);
	}

	const int Slot = m_CurrentStreamBuffer;
	if(Draw.Instanced())
	{
		glBindVertexArray(Draw.m_Layout == CGraphicsStreamRun::ELayout::RING ? m_aRingVertexArrays[Slot] : m_aEntityVertexArrays[Slot]);
		glDrawArraysInstanced(GL_TRIANGLE_FAN, 0, 4, Draw.m_Count);
		return;
	}
	glBindVertexArray(Tex3D ? m_PrimitiveDrawVertexIdTex3D : Solid ? m_aSolidVertexArrays[Slot] : m_aPrimitiveDrawVertexId[Slot]);
	if(Draw.m_Layout == CGraphicsStreamRun::ELayout::SURFACE)
	{
		const auto &Surface = static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw &>(Command);
		if(m_aLastIndexBufferBound[Slot] != m_MaterialIndexBuffer)
		{
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_MaterialIndexBuffer);
			m_aLastIndexBufferBound[Slot] = m_MaterialIndexBuffer;
		}
		const uintptr_t Offset = SDeviceMaterialIndices::SurfaceFirst(Surface.m_Pattern) * sizeof(uint16_t);
		glDrawElements(GL_TRIANGLES, Surface.m_PrimCount * 6, GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(Offset));
	}
	else if(Draw.m_Primitive == EPrimitiveType::QUADS)
	{
		// 共用索引表的偏移按四边形计，兼容没有 BaseVertex 的 GLES 和 WebGL。
		if(Tex3D || Solid)
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		else if(m_aLastIndexBufferBound[Slot] != m_QuadDrawIndexBufferId)
		{
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
			m_aLastIndexBufferBound[Slot] = m_QuadDrawIndexBufferId;
		}
		glDrawElements(GL_TRIANGLES, Draw.m_Count / 4 * 6, GL_UNSIGNED_INT, GraphicsQuadIndexOffset(Draw.m_First / 4));
	}
	else
		glDrawArrays(Draw.m_Primitive == EPrimitiveType::LINES ? GL_LINES : GL_TRIANGLES, Draw.m_First, Draw.m_Count);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand)
{
	CGLSLTWProgram *pProgram = m_pPrimitiveProgram;
	if(IsTexturedState(pCommand->m_State))
		pProgram = m_pPrimitiveProgramTextured;
	UseProgram(pProgram);
	SetState(pCommand->m_State, pProgram);
	if(pProgram == m_pPrimitiveProgramTextured && m_pPrimitiveProgramTextured->m_LocDither >= 0)
		m_pPrimitiveProgramTextured->SetUniform(m_pPrimitiveProgramTextured->m_LocDither, 0.0f);

	DrawStream(*pCommand);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand)
{
	CGLSLPrimitiveProgram *pProg = m_pPrimitive3DProgram;
	if(IsTexturedState(pCommand->m_State))
		pProg = m_pPrimitive3DProgramTextured;
	UseProgram(pProg);
	SetState(pCommand->m_State, pProg, true);

	DrawStream(*pCommand);
}

void CCommandProcessorFragment_OpenGL3_3::DestroyBufferContainer(int Index, bool DeleteBOs)
{
	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId != 0)
		glDeleteVertexArrays(1, &BufferContainer.m_VertArrayId);

	// all buffer objects can deleted automatically, so the program doesn't need to deal with them (e.g. causing crashes because of driver bugs)
	if(DeleteBOs)
	{
		int VertBufferId = BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex;
		if(VertBufferId != -1)
		{
			glDeleteBuffers(1, &m_vBufferObjectIndices[VertBufferId]);
		}
	}

	BufferContainer.m_LastIndexBufferBound = 0;
	BufferContainer.m_ContainerInfo.m_vAttributes.clear();
}

void CCommandProcessorFragment_OpenGL3_3::AppendIndices(unsigned int NewIndicesCount)
{
	if(NewIndicesCount <= m_CurrentIndicesInBuffer)
		return;
	const uint64_t NewSize = static_cast<uint64_t>(NewIndicesCount) * sizeof(uint32_t);
	if(!GraphicsQuadIndexRangeValid(NewIndicesCount) || NewSize > static_cast<uint64_t>(std::numeric_limits<GLsizeiptr>::max()))
	{
		m_Error.m_ErrorType = GFX_ERROR_TYPE_RENDER_CMD_FAILED;
		log_error("gfx/opengl", "Invalid OpenGL quad index count: %u.", NewIndicesCount);
		return;
	}
	const unsigned int AddCount = NewIndicesCount - m_CurrentIndicesInBuffer;
	const std::unique_ptr<uint32_t[]> pIndices(new(std::nothrow) uint32_t[AddCount]);
	if(!pIndices || !FillGraphicsQuadIndices({pIndices.get(), AddCount}, m_CurrentIndicesInBuffer / 6))
	{
		m_Error.m_ErrorType = GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER;
		log_error("gfx/opengl", "Could not prepare OpenGL quad indices.");
		return;
	}

	GLuint NewIndexBufferId = 0;
	glGenBuffers(1, &NewIndexBufferId);
	if(NewIndexBufferId == 0)
	{
		m_Error.m_ErrorType = GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER;
		log_error("gfx/opengl", "Could not create a larger OpenGL quad index buffer.");
		return;
	}
	GLint PreviousIndexBinding = 0;
	glGetIntegerv(BUFFER_INIT_INDEX_BINDING, &PreviousIndexBinding);
	glBindBuffer(BUFFER_INIT_INDEX_TARGET, NewIndexBufferId);
	constexpr GLsizeiptr Size = sizeof(uint32_t);
	glBufferData(BUFFER_INIT_INDEX_TARGET, static_cast<GLsizeiptr>(NewSize), nullptr, GL_STATIC_DRAW);
	GLint64 AllocatedBytes = 0;
	glGetBufferParameteri64v(BUFFER_INIT_INDEX_TARGET, GL_BUFFER_SIZE, &AllocatedBytes);
	if(AllocatedBytes != static_cast<GLint64>(NewSize))
	{
		glBindBuffer(BUFFER_INIT_INDEX_TARGET, PreviousIndexBinding);
		glDeleteBuffers(1, &NewIndexBufferId);
		m_Error.m_ErrorType = GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER;
		log_error("gfx/opengl", "Could not allocate a larger OpenGL quad index buffer.");
		return;
	}
	glBindBuffer(GL_COPY_READ_BUFFER, m_QuadDrawIndexBufferId);
	glCopyBufferSubData(GL_COPY_READ_BUFFER, BUFFER_INIT_INDEX_TARGET, 0, 0, (GLsizeiptr)m_CurrentIndicesInBuffer * Size);
	glBufferSubData(BUFFER_INIT_INDEX_TARGET, (GLsizeiptr)m_CurrentIndicesInBuffer * Size, (GLsizeiptr)AddCount * Size, pIndices.get());
	glBindBuffer(BUFFER_INIT_INDEX_TARGET, 0);
	glBindBuffer(GL_COPY_READ_BUFFER, 0);

	glDeleteBuffers(1, &m_QuadDrawIndexBufferId);
	m_QuadDrawIndexBufferId = NewIndexBufferId;

	std::fill(std::begin(m_aLastIndexBufferBound), std::end(m_aLastIndexBufferBound), 0);
	for(auto &BufferContainer : m_vBufferContainers)
	{
		BufferContainer.m_LastIndexBufferBound = 0;
	}

	m_CurrentIndicesInBuffer = NewIndicesCount;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
	const int Index = pCommand->m_BufferIndex;
	// create necessary space
	if((size_t)Index >= m_vBufferObjectIndices.size())
	{
		m_vBufferObjectIndices.resize(Index + 1, 0);
	}

	GLuint VertBufferId = 0;

	glGenBuffers(1, &VertBufferId);
	glBindBuffer(BUFFER_INIT_VERTEX_TARGET, VertBufferId);
	glBufferData(BUFFER_INIT_VERTEX_TARGET, (GLsizeiptr)(pCommand->m_DataSize), pUploadData, GL_STATIC_DRAW);

	m_vBufferObjectIndices[Index] = VertBufferId;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
	int Index = pCommand->m_BufferIndex;

	glBindBuffer(BUFFER_INIT_VERTEX_TARGET, m_vBufferObjectIndices[Index]);
	glBufferData(BUFFER_INIT_VERTEX_TARGET, (GLsizeiptr)(pCommand->m_DataSize), pUploadData, GL_STATIC_DRAW);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
	int Index = pCommand->m_BufferIndex;

	glBindBuffer(BUFFER_INIT_VERTEX_TARGET, m_vBufferObjectIndices[Index]);
	glBufferSubData(BUFFER_INIT_VERTEX_TARGET, static_cast<GLintptr>(pCommand->m_Offset), (GLsizeiptr)(pCommand->m_DataSize), pUploadData);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand)
{
	int Index = pCommand->m_BufferIndex;

	glDeleteBuffers(1, &m_vBufferObjectIndices[Index]);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand)
{
	const int Index = pCommand->m_BufferContainerIndex;
	// create necessary space
	if((size_t)Index >= m_vBufferContainers.size())
	{
		SBufferContainer Container;
		Container.m_ContainerInfo.m_Stride = 0;
		Container.m_ContainerInfo.m_VertBufferBindingIndex = -1;
		m_vBufferContainers.resize(Index + 1, Container);
	}

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	glGenVertexArrays(1, &BufferContainer.m_VertArrayId);
	glBindVertexArray(BufferContainer.m_VertArrayId);

	BufferContainer.m_LastIndexBufferBound = 0;

	for(size_t i = 0; i < pCommand->m_AttrCount; ++i)
	{
		glEnableVertexAttribArray((GLuint)i);

		glBindBuffer(GL_ARRAY_BUFFER, m_vBufferObjectIndices[pCommand->m_VertBufferBindingIndex]);

		SBufferContainerInfo::SAttribute &Attr = pCommand->m_pAttributes[i];

		if(Attr.m_FuncType == 0)
			glVertexAttribPointer((GLuint)i, Attr.m_DataTypeCount, Attr.m_Type, (GLboolean)Attr.m_Normalized, pCommand->m_Stride, Attr.m_pOffset);
		else if(Attr.m_FuncType == 1)
			glVertexAttribIPointer((GLuint)i, Attr.m_DataTypeCount, Attr.m_Type, pCommand->m_Stride, Attr.m_pOffset);

		BufferContainer.m_ContainerInfo.m_vAttributes.push_back(Attr);
	}

	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = pCommand->m_VertBufferBindingIndex;
	BufferContainer.m_ContainerInfo.m_Stride = pCommand->m_Stride;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand)
{
	SBufferContainer &BufferContainer = m_vBufferContainers[pCommand->m_BufferContainerIndex];

	glBindVertexArray(BufferContainer.m_VertArrayId);

	// disable all old attributes
	for(size_t i = 0; i < BufferContainer.m_ContainerInfo.m_vAttributes.size(); ++i)
	{
		glDisableVertexAttribArray((GLuint)i);
	}
	BufferContainer.m_ContainerInfo.m_vAttributes.clear();

	for(size_t i = 0; i < pCommand->m_AttrCount; ++i)
	{
		glEnableVertexAttribArray((GLuint)i);

		glBindBuffer(GL_ARRAY_BUFFER, m_vBufferObjectIndices[pCommand->m_VertBufferBindingIndex]);
		SBufferContainerInfo::SAttribute &Attr = pCommand->m_pAttributes[i];
		if(Attr.m_FuncType == 0)
			glVertexAttribPointer((GLuint)i, Attr.m_DataTypeCount, Attr.m_Type, Attr.m_Normalized, pCommand->m_Stride, Attr.m_pOffset);
		else if(Attr.m_FuncType == 1)
			glVertexAttribIPointer((GLuint)i, Attr.m_DataTypeCount, Attr.m_Type, pCommand->m_Stride, Attr.m_pOffset);

		BufferContainer.m_ContainerInfo.m_vAttributes.push_back(Attr);
	}

	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = pCommand->m_VertBufferBindingIndex;
	BufferContainer.m_ContainerInfo.m_Stride = pCommand->m_Stride;
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand)
{
	DestroyBufferContainer(pCommand->m_BufferContainerIndex, pCommand->m_DestroyAllBO);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand)
{
	if(pCommand->m_RequiredIndicesNum > m_CurrentIndicesInBuffer)
		AppendIndices(pCommand->m_RequiredIndicesNum);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	CGLSLTileProgram *pProgram = NULL;
	if(IsTexturedState(pCommand->m_State))
		pProgram = m_pBorderTileProgramTextured;
	else
		pProgram = m_pBorderTileProgram;
	UseProgram(pProgram);

	SetState(pCommand->m_State, pProgram, true);
	pProgram->SetUniformVec4(pProgram->m_LocColor, 1, (float *)&pCommand->m_Color);

	pProgram->SetUniformVec2(pProgram->m_LocOffset, 1, (float *)&pCommand->m_Offset);
	pProgram->SetUniformVec2(pProgram->m_LocScale, 1, (float *)&pCommand->m_Scale);

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}
	glDrawElements(GL_TRIANGLES, pCommand->m_DrawNum * 6, GL_UNSIGNED_INT, pCommand->m_pIndicesOffset);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	if(pCommand->m_IndicesDrawNum == 0)
	{
		return; // nothing to draw
	}

	CGLSLTileProgram *pProgram = NULL;
	if(IsTexturedState(pCommand->m_State))
	{
		pProgram = m_pTileProgramTextured;
	}
	else
	{
		pProgram = m_pTileProgram;
	}

	UseProgram(pProgram);

	SetState(pCommand->m_State, pProgram, true);
	pProgram->SetUniformVec4(pProgram->m_LocColor, 1, (float *)&pCommand->m_Color);

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}
	for(int i = 0; i < pCommand->m_IndicesDrawNum; ++i)
	{
		glDrawElements(GL_TRIANGLES, pCommand->m_pDrawCount[i], GL_UNSIGNED_INT, pCommand->m_pIndicesOffsets[i]);
	}
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderQuadLayer(const CCommandBuffer::SCommand_RenderQuadLayer *pCommand, bool Grouped)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	if(pCommand->m_QuadNum == 0)
	{
		return; // nothing to draw
	}

	CGLSLQuadProgram *pProgram = NULL;
	if(Grouped)
	{
		if(IsTexturedState(pCommand->m_State))
		{
			pProgram = m_pQuadProgramTexturedGrouped;
		}
		else
		{
			pProgram = m_pQuadProgramGrouped;
		}
	}
	else
	{
		if(IsTexturedState(pCommand->m_State))
		{
			pProgram = m_pQuadProgramTextured;
		}
		else
		{
			pProgram = m_pQuadProgram;
		}
	}

	UseProgram(pProgram);
	SetState(pCommand->m_State, pProgram);
	if(pProgram->m_LocDither >= 0)
		pProgram->SetUniform(pProgram->m_LocDither, pCommand->m_DitherBand ? 1.0f : 0.0f);

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}

	int QuadsLeft = pCommand->m_QuadNum;
	size_t QuadOffset = 0;
	// the extra offset is not related to the information from the command, but an actual offset in the buffer
	size_t QuadOffsetExtra = pCommand->m_QuadOffset;

	if(!Grouped)
	{
		ColorRGBA aColors[ms_MaxQuadsPossible];
		vec2 aOffsets[ms_MaxQuadsPossible];
		float aRotations[ms_MaxQuadsPossible];

		while(QuadsLeft > 0)
		{
			int ActualQuadCount = std::min<int>(QuadsLeft, m_MaxQuadsAtOnce);
			for(size_t i = 0; i < (size_t)ActualQuadCount; ++i)
			{
				aColors[i] = pCommand->m_pQuadInfo[i + QuadOffset].m_Color;
				aOffsets[i] = pCommand->m_pQuadInfo[i + QuadOffset].m_Offsets;
				aRotations[i] = pCommand->m_pQuadInfo[i + QuadOffset].m_Rotation;
			}

			pProgram->SetUniformVec4(pProgram->m_LocColors, ActualQuadCount, (float *)aColors);
			pProgram->SetUniformVec2(pProgram->m_LocOffsets, ActualQuadCount, (float *)aOffsets);
			pProgram->SetUniform(pProgram->m_LocRotations, ActualQuadCount, (float *)aRotations);
			pProgram->SetUniform(pProgram->m_LocQuadOffset, (int)(QuadOffset + QuadOffsetExtra));
			glDrawElements(GL_TRIANGLES, ActualQuadCount * 6, GL_UNSIGNED_INT, (void *)((QuadOffset + QuadOffsetExtra) * 6 * sizeof(unsigned int)));

			QuadsLeft -= ActualQuadCount;
			QuadOffset += (size_t)ActualQuadCount;
		}
	}
	else
	{
		ColorRGBA Colors = pCommand->m_pQuadInfo[0].m_Color;
		vec2 Offsets = pCommand->m_pQuadInfo[0].m_Offsets;
		float Rotations = pCommand->m_pQuadInfo[0].m_Rotation;

		pProgram->SetUniformVec4(pProgram->m_LocColors, 1, (float *)(&Colors));
		pProgram->SetUniformVec2(pProgram->m_LocOffsets, 1, (float *)(&Offsets));
		pProgram->SetUniform(pProgram->m_LocRotations, 1, &Rotations);
		glDrawElements(GL_TRIANGLES, QuadsLeft * 6, GL_UNSIGNED_INT, (void *)((QuadOffset + QuadOffsetExtra) * 6 * sizeof(unsigned int)));
	}
}

void CCommandProcessorFragment_OpenGL3_3::SetTextState(CGLSLTextProgram *pProgram, const CCommandBuffer::SCommand_RenderText &Command)
{
	UseProgram(pProgram);
	SetState(Command.m_State, pProgram);

	constexpr int SlotText = 0;
	constexpr int SlotTextOutline = 1;
	const auto &Text = m_vTextures[Command.m_TextTextureIndex];
	const auto &Outline = m_vTextures[Command.m_TextOutlineTextureIndex];
	BindSampledTexture(SlotText, GL_TEXTURE_2D, Text.m_Tex, Text.m_Sampler);
	BindSampledTexture(SlotTextOutline, GL_TEXTURE_2D, Outline.m_Tex, Outline.m_Sampler);
	SelectTextureUnit(0);

	if(pProgram->m_LastTextSampler != SlotText)
	{
		pProgram->SetUniform(pProgram->m_LocTextSampler, SlotText);
		pProgram->m_LastTextSampler = SlotText;
	}
	if(pProgram->m_LastTextOutlineSampler != SlotTextOutline)
	{
		pProgram->SetUniform(pProgram->m_LocTextOutlineSampler, SlotTextOutline);
		pProgram->m_LastTextOutlineSampler = SlotTextOutline;
	}
	const int Discard = Command.MayDiscardTransparent() ? 1 : 0;
	if(pProgram->m_LocDiscardTransparent >= 0 && pProgram->m_LastDiscardTransparent != Discard)
	{
		pProgram->SetUniform(pProgram->m_LocDiscardTransparent, Discard);
		pProgram->m_LastDiscardTransparent = Discard;
	}
	if(pProgram->m_LastTextureSize != Command.m_TextureSize)
	{
		pProgram->SetUniform(pProgram->m_LocTextureSize, static_cast<float>(Command.m_TextureSize));
		pProgram->m_LastTextureSize = Command.m_TextureSize;
	}
	if(pProgram->m_LastOutlineColor != Command.m_TextOutlineColor)
	{
		pProgram->SetUniformVec4(pProgram->m_LocOutlineColor, 1, &Command.m_TextOutlineColor.r);
		pProgram->m_LastOutlineColor = Command.m_TextOutlineColor;
	}
	if(pProgram->m_LastColor != Command.m_TextColor)
	{
		pProgram->SetUniformVec4(pProgram->m_LocColor, 1, &Command.m_TextColor.r);
		pProgram->m_LastColor = Command.m_TextColor;
	}
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderText(const CCommandBuffer::SCommand_RenderText *pCommand)
{
	using TCommand = CCommandBuffer::SCommand_RenderText;
	if(pCommand->m_DrawNum <= 0 || pCommand->m_TextureSize <= 0 ||
		static_cast<size_t>(pCommand->m_TextOutlineTextureIndex) >= m_vTextures.size() ||
		((!pCommand->m_pOutlines || pCommand->m_BodyAfterOutlines) && static_cast<size_t>(pCommand->m_TextTextureIndex) >= m_vTextures.size()))
		return;
	if(!pCommand->m_Grid.m_Words.empty())
	{
		const auto Grid = pCommand->m_Grid;
		if(!m_pTextGridProgram || !m_MaterialIndexBuffer || !Grid.Valid(m_TextGridVectors) || !pCommand->MayDiscardTransparent())
			return;
		SetTextState(m_pTextGridProgram, *pCommand);
		glUniform4uiv(m_LocTextGrid, static_cast<GLsizei>(Grid.m_Words.size() / 4), Grid.m_Words.data());
		glBindVertexArray(m_QuadVertexArray);
#if defined(CONF_PLATFORM_EMSCRIPTEN)
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_MaterialIndexBuffer);
#endif
		const uintptr_t Offset = SDeviceMaterialIndices::TextFirst(Grid) * sizeof(uint16_t);
		glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(Grid.IndexCount()), GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(Offset), static_cast<GLsizei>(Grid.Count()));
		return;
	}
	if(pCommand->m_pFreeform)
	{
		SetTextState(m_pTextProgram, *pCommand);
		DrawStream(*pCommand);
		return;
	}
	if(pCommand->m_pGlyphs)
	{
		const int Count = pCommand->m_DrawNum / 6;
		if(!m_pTextStreamProgram || pCommand->m_pOutlines || pCommand->m_DrawNum % 6 || Count > static_cast<int>(TCommand::MAX_GLYPHS))
			return;
		SetTextState(m_pTextStreamProgram, *pCommand);
		glBindVertexArray(m_aTextStreamVertexArrays[m_LastStreamBuffer]);
		glBindBuffer(GL_ARRAY_BUFFER, m_aPrimitiveDrawBufferId[m_LastStreamBuffer]);
		glBufferData(GL_ARRAY_BUFFER, sizeof(TCommand::SGlyph) * Count, pCommand->m_pGlyphs, GL_STREAM_DRAW);
		glDrawArraysInstanced(GL_TRIANGLE_FAN, 0, 4, Count);
		m_LastStreamBuffer = (m_LastStreamBuffer + 1) % MAX_STREAM_BUFFER_COUNT;
		return;
	}

	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}

	if(pCommand->m_pOutlines)
	{
		static_assert(sizeof(TCommand::SOutline) == 8 * sizeof(float));
		auto *pProgram = m_pTextOutlineProgram;
		if(!pProgram || !pCommand->m_OutlineCount || pCommand->m_OutlineCount > TCommand::MAX_OUTLINES)
			return;

		UseProgram(pProgram);
		SetBlendAndClip(pCommand->m_State);
		const auto &Texture = m_vTextures[pCommand->m_TextOutlineTextureIndex];
		// 正文也在单元 1 读取描边。连续名牌的正文与发光层无需来回替换单元 0 的填充图集。
		constexpr int SlotTextOutline = 1;
		BindSampledTexture(SlotTextOutline, GL_TEXTURE_2D, Texture.m_Tex, Texture.m_Sampler);
		SelectTextureUnit(0);
		if(pProgram->m_LastTextOutlineSampler != SlotTextOutline)
		{
			pProgram->SetUniform(pProgram->m_LocTextOutlineSampler, SlotTextOutline);
			pProgram->m_LastTextOutlineSampler = SlotTextOutline;
		}
		if(pProgram->m_LastTextureSize != pCommand->m_TextureSize)
		{
			pProgram->SetUniform(pProgram->m_LocTextureSize, static_cast<float>(pCommand->m_TextureSize));
			pProgram->m_LastTextureSize = pCommand->m_TextureSize;
		}
		pProgram->SetUniformVec4(m_LocTextOutlines, static_cast<int>(pCommand->m_OutlineCount * 2), &pCommand->m_pOutlines[0].m_Transform.x);
		glDrawElementsInstanced(GL_TRIANGLES, pCommand->m_DrawNum, GL_UNSIGNED_INT, nullptr, pCommand->m_OutlineCount);
		if(!pCommand->m_BodyAfterOutlines)
			return;
	}
	SetTextState(m_pTextProgram, *pCommand);
	glDrawElements(GL_TRIANGLES, pCommand->m_DrawNum, GL_UNSIGNED_INT, nullptr);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderQuadContainer(const CCommandBuffer::SCommand_RenderQuadContainer *pCommand)
{
	if(pCommand->m_DrawNum == 0)
	{
		return; // nothing to draw
	}

	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}

	CGLSLTWProgram *pProgram = m_pPrimitiveProgram;
	if(IsTexturedState(pCommand->m_State))
		pProgram = m_pPrimitiveProgramTextured;
	UseProgram(pProgram);
	SetState(pCommand->m_State, pProgram);
	if(pProgram == m_pPrimitiveProgramTextured && m_pPrimitiveProgramTextured->m_LocDither >= 0)
		m_pPrimitiveProgramTextured->SetUniform(m_pPrimitiveProgramTextured->m_LocDither, 0.0f);

	glDrawElements(GL_TRIANGLES, pCommand->m_DrawNum, GL_UNSIGNED_INT, pCommand->m_pOffset);
}

void CCommandProcessorFragment_OpenGL3_3::RenderSpriteLayers(const CCommandBuffer::SState &State, const CCommandBuffer::SCommand_RenderQuadContainerEx::SBatch &Batch)
{
	using TCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	static_assert(TCommand::SBatch::SLOT_BITS == 4);
	const unsigned N = Batch.m_GridDivisions;
	auto &Pipeline = N ? m_MaterialGrid : m_SpriteLayers;
	if(!Pipeline.m_pProgram || !Batch.m_Count ||
		!Batch.m_NumTextures || Batch.m_NumTextures > Pipeline.m_Slots)
		return;
	if(N)
	{
		static_assert(sizeof(vec4) == 4 * sizeof(float));
		if(!m_MaterialIndexBuffer || !Batch.ValidGrid(Pipeline.m_Capacity * 4))
			return;
	}
	else if(!Batch.m_pLayers || Batch.m_Count > TCommand::MAX_LAYERS)
		return;
	for(unsigned i = 0; i < Batch.m_NumTextures; ++i)
	{
		if(static_cast<size_t>(Batch.m_aTextures[i]) >= m_vTextures.size())
			return;
	}

	UseProgram(Pipeline.m_pProgram);
	SetBlendAndClip(State);
	if(!Pipeline.m_SplitByTexture)
	{
		for(unsigned i = 0; i < Batch.m_NumTextures; ++i)
			BindTexture2D(m_vTextures[Batch.m_aTextures[i]], State.m_WrapMode, i);
		SelectTextureUnit(0);
		if(Pipeline.m_BoundSlots != Batch.m_NumTextures)
		{
			// 未使用的采样器也要指向有效纹理，防止 WebGL 校验到未绑定的纹理单元。
			std::array<GLint, TCommand::MAX_TEXTURES> aUnits{};
			for(unsigned i = 1; i < Batch.m_NumTextures; ++i)
				aUnits[i] = static_cast<GLint>(i);
			glUniform1iv(Pipeline.m_pProgram->m_LocTextureSampler, Pipeline.m_Slots, aUnits.data());
			Pipeline.m_BoundSlots = Batch.m_NumTextures;
		}
	}

	glBindVertexArray(m_QuadVertexArray);
	if(N)
	{
		Pipeline.m_pProgram->SetUniformVec4(Pipeline.m_Data, static_cast<int>(Batch.GridVectorCount()), &Batch.m_pGridData[0].x);
#if defined(CONF_PLATFORM_EMSCRIPTEN)
		// WebGL 扩大普通四边形的索引缓冲时可能改写当前 VAO 的绑定。
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_MaterialIndexBuffer);
#endif
		const auto Offset = static_cast<uintptr_t>(SMaterialIndices::First(N)) * sizeof(uint16_t);
		glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(SMaterialIndices::Count(N)), GL_UNSIGNED_SHORT,
			reinterpret_cast<const void *>(Offset), static_cast<GLsizei>(Batch.GridInstanceCount()));
		return;
	}
	for(unsigned First = 0; First < Batch.m_Count;)
	{
		const auto *pLayers = Batch.m_pLayers + First * Batch.LayerStride();
		unsigned Count = std::min(Batch.m_Count - First, Pipeline.m_Capacity);
		if(Pipeline.m_SplitByTexture)
		{
			// ES 通过 texture 的第三个参数偏置 LOD。整次绘制绑定同一张贴图以保持隐式导数。
			const unsigned Slot = Batch.LayerSlot(First);
			if(Slot >= Batch.m_NumTextures)
				return;
			BindTexture2D(m_vTextures[Batch.m_aTextures[Slot]], State.m_WrapMode, 0);
			unsigned Run = 1;
			while(Run < Count && Batch.LayerSlot(First + Run) == Slot)
				++Run;
			Count = Run;
		}
		Pipeline.m_pProgram->SetUniformVec4(Pipeline.m_Data, static_cast<int>(Count * Batch.LayerStride()), &pLayers[0].x);
		glDrawArraysInstanced(GL_TRIANGLE_FAN, 0, 4, Count);
		First += Count;
	}
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderQuadContainerEx(const CCommandBuffer::SCommand_RenderQuadContainerEx *pCommand)
{
	if(pCommand->m_DrawNum == 0)
	{
		return; // nothing to draw
	}

	if(pCommand->m_pBatch)
	{
		RenderSpriteLayers(pCommand->m_State, *pCommand->m_pBatch);
		return;
	}

	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}

	CGLSLPrimitiveExProgram *pProgram = m_pPrimitiveExProgramRotationless;
	if(IsTexturedState(pCommand->m_State))
	{
		if(pCommand->m_Rotation != 0.0f)
			pProgram = m_pPrimitiveExProgramTextured;
		else
			pProgram = m_pPrimitiveExProgramTexturedRotationless;
	}
	else
	{
		if(pCommand->m_Rotation != 0.0f)
			pProgram = m_pPrimitiveExProgram;
	}

	UseProgram(pProgram);
	SetState(pCommand->m_State, pProgram);

	if(pCommand->m_Rotation != 0.0f && pProgram->m_LastCenter != pCommand->m_Center)
	{
		pProgram->SetUniformVec2(pProgram->m_LocCenter, 1, (float *)&pCommand->m_Center);
		pProgram->m_LastCenter = pCommand->m_Center;
	}

	if(pProgram->m_LastRotation != pCommand->m_Rotation)
	{
		pProgram->SetUniform(pProgram->m_LocRotation, pCommand->m_Rotation);
		pProgram->m_LastRotation = pCommand->m_Rotation;
	}

	if(pProgram->m_LastVerticesColor != pCommand->m_VertexColor)
	{
		pProgram->SetUniformVec4(pProgram->m_LocVertciesColor, 1, (float *)&pCommand->m_VertexColor);
		pProgram->m_LastVerticesColor = pCommand->m_VertexColor;
	}

	glDrawElements(GL_TRIANGLES, pCommand->m_DrawNum, GL_UNSIGNED_INT, pCommand->m_pOffset);
}

void CCommandProcessorFragment_OpenGL3_3::Cmd_RenderQuadContainerAsSpriteMultiple(const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *pCommand)
{
	if(pCommand->m_DrawNum == 0 || pCommand->m_DrawCount == 0)
	{
		return; // nothing to draw
	}

	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	if(BufferContainer.m_VertArrayId == 0)
		return;

	glBindVertexArray(BufferContainer.m_VertArrayId);
	if(BufferContainer.m_LastIndexBufferBound != m_QuadDrawIndexBufferId)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_QuadDrawIndexBufferId);
		BufferContainer.m_LastIndexBufferBound = m_QuadDrawIndexBufferId;
	}

	const bool Colored = pCommand->m_pColoredSprites != nullptr;
	auto *pProgram = Colored ? m_pColoredSpriteProgram : m_pSpriteProgramMultiple;
	if(!pProgram || (!Colored && !pCommand->m_pRenderInfo))
		return;
	UseProgram(pProgram);
	SetState(pCommand->m_State, pProgram);
	if(pProgram->m_LastCenter != pCommand->m_Center)
	{
		pProgram->SetUniformVec2(pProgram->m_LocCenter, 1, &pCommand->m_Center.x);
		pProgram->m_LastCenter = pCommand->m_Center;
	}
	if(!Colored && pProgram->m_LastVerticesColor != pCommand->m_VertexColor)
	{
		pProgram->SetUniformVec4(pProgram->m_LocVertciesColor, 1, &pCommand->m_VertexColor.r);
		pProgram->m_LastVerticesColor = pCommand->m_VertexColor;
	}

	// 两种着色器共享 228 个 vec4 的上限。颜色紧随每个实例的变换，切片不会改变混合顺序。
	static_assert(sizeof(IGraphics::SColoredSprite) == 8 * sizeof(float));
	static_assert(sizeof(IGraphics::SRenderSpriteInfo) == 4 * sizeof(float));
	const unsigned VectorsPerSprite = Colored ? 2u : 1u;
	const unsigned Limit = 228 / VectorsPerSprite;
	for(unsigned First = 0; First < pCommand->m_DrawCount;)
	{
		const unsigned Count = std::min(pCommand->m_DrawCount - First, Limit);
		const float *pData = Colored ? &pCommand->m_pColoredSprites[First].m_Sprite.m_Pos.x : &pCommand->m_pRenderInfo[First].m_Pos.x;
		pProgram->SetUniformVec4(pProgram->m_LocRSP, static_cast<int>(Count * VectorsPerSprite), pData);
		glDrawElementsInstanced(GL_TRIANGLES, pCommand->m_DrawNum, GL_UNSIGNED_INT, pCommand->m_pOffset, Count);
		First += Count;
	}
}

#endif
