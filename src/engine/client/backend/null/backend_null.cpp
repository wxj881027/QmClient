#include "backend_null.h"

#include <engine/client/backend_sdl.h>

#if defined(CONF_PLATFORM_EMSCRIPTEN)
#include <emscripten/emscripten.h>
#endif

ERunCommandReturnTypes CCommandProcessorFragment_Null::RunCommand(const CCommandBuffer::SCommand *pBaseCommand)
{
	switch(pBaseCommand->m_Cmd)
	{
	case CCommandProcessorFragment_Null::CMD_INIT:
		Cmd_Init(static_cast<const SCommand_Init *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXTURE_CREATE:
		Cmd_Texture_Create(static_cast<const CCommandBuffer::SCommand_Texture_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXTURE_UPDATE:
		Cmd_Texture_Update(static_cast<const CCommandBuffer::SCommand_Texture_Update *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURES_CREATE:
		Cmd_TextTextures_Create(static_cast<const CCommandBuffer::SCommand_TextTextures_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURE_UPDATE:
		Cmd_TextTexture_Update(static_cast<const CCommandBuffer::SCommand_TextTexture_Update *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_SWAP:
		Cmd_Swap(static_cast<const CCommandBuffer::SCommand_Swap *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_CREATE_MESH_3D:
	{
		const auto *pCommand = static_cast<const CCommandBuffer::SCommand_CreateMesh3D *>(pBaseCommand);
		TakeGraphicsUpload(pCommand->m_pVertices, pCommand->m_DeletePointer);
		break;
	}
	}
	return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_HANDLED;
}

bool CCommandProcessorFragment_Null::Cmd_Init(const SCommand_Init *pCommand)
{
	pCommand->m_pCapabilities->m_TileBuffering = false;
	pCommand->m_pCapabilities->m_QuadBuffering = false;
	pCommand->m_pCapabilities->m_TextBuffering = false;
	pCommand->m_pCapabilities->m_QuadContainerBuffering = false;

	pCommand->m_pCapabilities->m_MipMapping = false;
	pCommand->m_pCapabilities->m_NPOTTextures = false;
	pCommand->m_pCapabilities->m_3DTextures = false;
	pCommand->m_pCapabilities->m_2DArrayTextures = false;
	pCommand->m_pCapabilities->m_2DArrayTexturesAsExtension = false;
	pCommand->m_pCapabilities->m_ShaderSupport = false;
	pCommand->m_pCapabilities->m_RenderTargets = false;
	pCommand->m_pCapabilities->m_RenderTargetDepth = false;
	pCommand->m_pCapabilities->m_RenderTargetGaussianBlur = false;
	pCommand->m_pCapabilities->m_Render3D = false;
	pCommand->m_pCapabilities->m_BackbufferCapture = false;
	pCommand->m_pCapabilities->m_RenderTargetExternalPassRequiresSingleSample = false;

	pCommand->m_pCapabilities->m_TrianglesAsQuads = false;

	pCommand->m_pCapabilities->m_ContextMajor = 0;
	pCommand->m_pCapabilities->m_ContextMinor = 0;
	pCommand->m_pCapabilities->m_ContextPatch = 0;
	pCommand->m_pCapabilities->m_DetectedContextMajor = 0;
	pCommand->m_pCapabilities->m_DetectedContextMinor = 0;
	pCommand->m_pCapabilities->m_DetectedContextPatch = 0;
	return false;
}

void CCommandProcessorFragment_Null::Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand)
{
	auto Release = TakeGraphicsUploadRelease(pCommand->m_Release);
	auto pData = TakeGraphicsUpload(pCommand->m_pData);
}

void CCommandProcessorFragment_Null::Cmd_Texture_Update(const CCommandBuffer::SCommand_Texture_Update *pCommand)
{
	auto pData = TakeGraphicsUpload(pCommand->m_pData);
}

void CCommandProcessorFragment_Null::Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand)
{
	auto pTextData = TakeGraphicsUpload(pCommand->m_pTextData);
	auto pTextOutlineData = TakeGraphicsUpload(pCommand->m_pTextOutlineData);
}

void CCommandProcessorFragment_Null::Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand)
{
	auto pData = TakeGraphicsUpload(pCommand->m_pData);
}

void CCommandProcessorFragment_Null::Cmd_Swap(const CCommandBuffer::SCommand_Swap *pCommand)
{
#if defined(CONF_PLATFORM_EMSCRIPTEN)
	// Return control to the browser's main thread. This is normally done in SDL_GL_SwapWindow,
	// but with headless graphics we do not have a GL context to call this function.
	emscripten_sleep(0);
#endif
}
