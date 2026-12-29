// This file can be included several times.
#if (!defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL3_H)) || \
	(defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL3_H_AS_ES))

#if !defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL3_H)
#define ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL3_H
#endif

#if defined(BACKEND_AS_OPENGL_ES) && !defined(ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL3_H_AS_ES)
#define ENGINE_CLIENT_BACKEND_OPENGL_BACKEND_OPENGL3_H_AS_ES
#endif

#include "backend_opengl.h"

#include <engine/client/backend/graphics_stream_run.h>
#include <engine/client/quad_container_render.h>

#include <algorithm>
#include <array>

class CGLSLPrimitiveExProgram;
class CGLSLQuadProgram;
class CGLSLSpriteMultipleProgram;
class CGLSLTextProgram;
class CGLSLMediaIslandSdfProgram;
class CGLSLRoundedRectSdfProgram;
class CGLSLProceduralRingProgram;
class CGLSLProceduralEntityProgram;
class CGLSLGaussianBlurProgram;
class CGLSLRender3DProgram;

#define MAX_STREAM_BUFFER_COUNT 10

// takes care of opengl 3.3+ related rendering
class CCommandProcessorFragment_OpenGL3_3 : public CCommandProcessorFragment_OpenGL3
{
protected:
	int m_MaxQuadsAtOnce = 0;
	static constexpr int ms_MaxQuadsPossible = 256;

	static constexpr int QuadBatchCapacity(int VertexUniformComponents)
	{
		// 投影最多占四个向量，段起点再占一个。颜色和偏移旋转各占一个向量。
		constexpr int OtherUniformComponents = 5 * 4;
		constexpr int ComponentsPerQuad = 2 * 4;
		if(VertexUniformComponents < OtherUniformComponents)
			return 0;
		return std::min((VertexUniformComponents - OtherUniformComponents) / ComponentsPerQuad, ms_MaxQuadsPossible);
	}

	// 索引按地图中的绝对位置绘制，参数数组始终从本条命令开始。共享参数组只读一条记录。
	template<typename F>
	static void ForEachQuadBatch(const CCommandBuffer::SCommand_RenderQuadLayer &Command, bool Grouped, int Capacity, F &&Draw)
	{
		if(!Command.m_QuadNum || !Command.m_pQuadInfo || Capacity <= 0 || Command.m_QuadOffset < 0 ||
			Command.m_QuadNum > GRAPHICS_MAX_CONTAINER_QUADS || static_cast<size_t>(Command.m_QuadOffset) > GRAPHICS_MAX_CONTAINER_QUADS - Command.m_QuadNum)
			return;
		if(Grouped)
		{
			Draw(Command.m_QuadOffset, static_cast<int>(Command.m_QuadNum), Command.m_pQuadInfo, 2);
			return;
		}
		const size_t Limit = static_cast<size_t>(std::min(Capacity, ms_MaxQuadsPossible));
		for(size_t First = 0; First < Command.m_QuadNum;)
		{
			const int Count = static_cast<int>(std::min(Command.m_QuadNum - First, Limit));
			Draw(Command.m_QuadOffset + static_cast<int>(First), Count, Command.m_pQuadInfo + First, Count * 2);
			First += Count;
		}
	}

	// 投影和旋转中心最多占五个向量。旧资源固定声明 228 项，驱动链接或末项检查失败时重试旧容量。
	template<typename F>
	static unsigned SelectSpriteVectors(int VertexUniformComponents, F &&TryLink)
	{
		constexpr unsigned Legacy = 228;
		constexpr unsigned MaxVectors = 2u * IGraphics::MAX_COLORED_SPRITES;
		const unsigned Available = static_cast<unsigned>(std::max(0, VertexUniformComponents / 4 - 5));
		const unsigned Vectors = std::min(Available, MaxVectors);
		if(Vectors >= 2 && TryLink(Vectors))
			return Vectors;
		return Vectors > Legacy && TryLink(Legacy) ? Legacy : 0;
	}

	template<typename F>
	static void ForEachSpriteBatch(const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple &Command, unsigned VectorCapacity, F &&Draw)
	{
		static_assert(sizeof(IGraphics::SColoredSprite) == 8 * sizeof(float));
		static_assert(sizeof(IGraphics::SRenderSpriteInfo) == 4 * sizeof(float));
		const bool Colored = Command.m_pColoredSprites != nullptr;
		const unsigned Stride = Colored ? 2u : 1u;
		const unsigned Limit = VectorCapacity / Stride;
		if(!Limit || (!Colored && !Command.m_pRenderInfo))
			return;

		for(unsigned First = 0; First < Command.m_DrawCount;)
		{
			const unsigned Count = std::min(Command.m_DrawCount - First, Limit);
			const float *pData = Colored ? &Command.m_pColoredSprites[First].m_Sprite.m_Pos.x : &Command.m_pRenderInfo[First].m_Pos.x;
			Draw(pData, Count, Count * Stride);
			First += Count;
		}
	}

	static constexpr unsigned RoundedBatchCapacity(int VertexVectors, int FragmentVectors)
	{
		// 投影矩阵最多占四个向量，片元为纹理采样器留一项。未知上限时尝试单矩形。
		if(VertexVectors < 4 || FragmentVectors < 1)
			return 1;
		const int Available = std::min(VertexVectors - 4, FragmentVectors - 1);
		return std::clamp(Available / 18, 1, static_cast<int>(CCommandBuffer::SCommand_RenderRoundedRectSdf::MAX_INSTANCES));
	}

	CGLSLPrimitiveProgram *m_pPrimitiveProgram = nullptr;
	CGLSLPrimitiveProgram *m_pPrimitiveProgramTextured = nullptr;
	CGLSLQuadProgram *m_pQuadProgram = nullptr;
	CGLSLQuadProgram *m_pQuadProgramTextured = nullptr;
	CGLSLQuadProgram *m_pQuadProgramGrouped = nullptr;
	CGLSLQuadProgram *m_pQuadProgramTexturedGrouped = nullptr;
	CGLSLTextProgram *m_pTextProgram = nullptr;
	CGLSLTextProgram *m_pTextStreamProgram = nullptr;
	CGLSLTextProgram *m_pTextGridProgram = nullptr;
	int m_LocTextGrid = -1;
	unsigned m_TextGridVectors = 0;
	TWGLuint m_aSolidVertexArrays[MAX_STREAM_BUFFER_COUNT] = {};
	TWGLuint m_aTextStreamVertexArrays[MAX_STREAM_BUFFER_COUNT] = {};
	TWGLuint m_aRingVertexArrays[MAX_STREAM_BUFFER_COUNT] = {};
	TWGLuint m_aEntityVertexArrays[MAX_STREAM_BUFFER_COUNT] = {};
	TWGLuint m_InstanceUvBuffer = 0;
	struct SEntityBuffer
	{
		TWGLuint m_Array = 0;
		TWGLuint m_Buffer = 0;
		uint64_t m_Key = 0;
	};
	std::array<SEntityBuffer, 4> m_aEntityBuffers{};
	size_t m_NextEntityBuffer = 0;
	void BindInstanceArray(TWGLuint Array, TWGLuint Buffer, int LastAttribute);
	void SetupEntityArray(TWGLuint Array, TWGLuint Buffer);
	bool BindEntitySurface(const CGraphicsStreamRun::SDraw &Draw);
	CGLSLTextProgram *m_pTextOutlineProgram = nullptr;
	int m_LocTextOutlines = -1;
	CGLSLPrimitiveExProgram *m_pPrimitiveExProgram = nullptr;
	CGLSLPrimitiveExProgram *m_pPrimitiveExProgramTextured = nullptr;
	CGLSLPrimitiveExProgram *m_pPrimitiveExProgramRotationless = nullptr;
	CGLSLPrimitiveExProgram *m_pPrimitiveExProgramTexturedRotationless = nullptr;
	CGLSLSpriteMultipleProgram *m_pSpriteProgramMultiple = nullptr;
	CGLSLSpriteMultipleProgram *m_pColoredSpriteProgram = nullptr;
	struct SSpriteLayerProgram
	{
		CGLSLTWProgram *m_pProgram = nullptr;
		int m_Data = -1;
		unsigned m_VectorCapacity = 0;
		unsigned m_Slots = 0;
		unsigned m_BoundSlots = 0;
		bool m_SplitByTexture = false;

		template<typename F>
		void ForEachLayerBatch(const CCommandBuffer::SCommand_RenderQuadContainerEx::SBatch &Batch, F &&Draw) const
		{
			const unsigned Stride = Batch.LayerStride();
			const unsigned Limit = m_VectorCapacity / Stride;
			if(!Limit || !Batch.m_pLayers)
				return;
			for(unsigned First = 0; First < Batch.m_Count;)
			{
				unsigned Count = std::min(Batch.m_Count - First, Limit);
				unsigned Slot = 0;
				if(m_SplitByTexture)
				{
					// ES 带 LOD 偏置时单次绘制只采样一张贴图，不能把不相邻的同纹理图层重新排序。
					Slot = Batch.LayerSlot(First);
					if(Slot >= Batch.m_NumTextures)
						return;
					unsigned Run = 1;
					while(Run < Count && Batch.LayerSlot(First + Run) == Slot)
						++Run;
					Count = Run;
				}
				Draw(Slot, Batch.m_pLayers + First * Stride, Count, Count * Stride);
				First += Count;
			}
		}
	};
	SSpriteLayerProgram m_SpriteLayers;
	SSpriteLayerProgram m_MaterialGrid;
	CGLSLMediaIslandSdfProgram *m_pMediaIslandSdfProgram = nullptr;
	bool m_MediaIslandSdfProgramValid = false;
	CGLSLRoundedRectSdfProgram *m_pRoundedRectSdfProgram = nullptr;
	bool m_RoundedRectSdfProgramValid = false;
	// 圆角容器放图专用变体：唯一区别是片段着色器额外采样一张图片。
	CGLSLRoundedRectSdfProgram *m_pRoundedRectSdfTexturedProgram = nullptr;
	bool m_RoundedRectSdfTexturedProgramValid = false;
	CGLSLProceduralRingProgram *m_pProceduralRingProgram = nullptr;
	bool m_ProceduralRingProgramValid = false;
	CGLSLProceduralEntityProgram *m_pProceduralEntityProgram = nullptr;
	bool m_ProceduralEntityProgramValid = false;
	CGLSLGaussianBlurProgram *m_pGaussianBlurProgram = nullptr;
	bool m_GaussianBlurProgramValid = false;
	CGLSLRender3DProgram *m_pRender3DProgram = nullptr;
	bool m_Render3DProgramValid = false;
	bool m_In3DPass = false;
	bool m_HasActive3DAtlas = false;

	struct SMesh3DGl
	{
		TWGLuint m_Vao = 0;
		TWGLuint m_Vbo = 0;
		int m_VertexCount = 0;
	};
	std::vector<SMesh3DGl> m_vMeshes3D;

	TWGLuint m_LastProgramId = 0;

	TWGLuint m_aPrimitiveDrawVertexId[MAX_STREAM_BUFFER_COUNT] = {};
	TWGLuint m_PrimitiveDrawVertexIdTex3D = 0;
	TWGLuint m_QuadVertexArray = 0;
	TWGLuint m_MaterialIndexBuffer = 0;
	TWGLuint m_aPrimitiveDrawBufferId[MAX_STREAM_BUFFER_COUNT] = {};
	TWGLuint m_PrimitiveDrawBufferIdTex3D = 0;

	TWGLuint m_aLastIndexBufferBound[MAX_STREAM_BUFFER_COUNT];

	int m_LastStreamBuffer;
	int m_CurrentStreamBuffer = 0;
	bool m_BaseInstance = false;
	bool m_BaseVertex = false;
	CGraphicsStreamRun m_StreamRun;

	TWGLuint m_QuadDrawIndexBufferId = 0;
	unsigned int m_CurrentIndicesInBuffer;
	TWGLuint m_BackbufferCaptureResolveFramebuffer = 0;
	TWGLuint m_BackbufferCaptureResolveTexture = 0;
	int m_BackbufferCaptureResolveWidth = 0;
	int m_BackbufferCaptureResolveHeight = 0;
	bool m_BackbufferCaptureMultisampleResolveSupported = false;

	void BindRenderTargetTexture(TWGLuint Texture);
	void DestroyBufferContainer(int Index, bool DeleteBOs = true);
	void DestroyBackbufferCaptureResolveTarget();
	bool EnsureBackbufferCaptureResolveTarget(int Width, int Height);

	void AppendIndices(unsigned int NewIndicesCount);

	struct SBufferContainer
	{
		SBufferContainer() :
			m_VertArrayId(0), m_LastIndexBufferBound(0) {}
		TWGLuint m_VertArrayId;
		TWGLuint m_LastIndexBufferBound;
		SBufferContainerInfo m_ContainerInfo;
	};
	std::vector<SBufferContainer> m_vBufferContainers;

	std::vector<TWGLuint> m_vBufferObjectIndices;

	CCommandBuffer::SColorf m_ClearColor;
	float m_MaxTextureAnisotropy = 1.0f;

	bool InitInstancedPrograms(const SCommand_Init *pCommand, class CGLSLCompiler &Compiler, int VertexUniformComponents);
	void RenderSpriteLayers(const CCommandBuffer::SState &State, const CCommandBuffer::SCommand_RenderQuadContainerEx::SBatch &Batch);
	void AllocateQmPrograms();
	void LoadQmPrograms(const SCommand_Init *pCommand, class CGLSLCompiler &ShaderCompiler, int ShaderMajor, int ShaderMinor, int ShaderPatch);
	void FreeQmPrograms();

	bool InitPrimExProgram(CGLSLPrimitiveExProgram *pProgram, class CGLSLCompiler *pCompiler, class IStorage *pStorage, bool Textured, bool Rotationless);

	bool IsNewApi() override { return true; }

	// OpenGL 3 后端需要用同名 helper 替换基类的非虚实现，避免在热路径里改名扩散。
	void UseProgram(CGLSLTWProgram *pProgram); // NOLINT(bugprone-derived-method-shadowing-base-method)
	void StartCommands(const CCommandBuffer &Buffer) override { m_StreamRun.Begin(Buffer, m_BaseVertex); }
	void DrawStream(const CCommandBuffer::SCommand &Command);
	void DrawStream(const CCommandBuffer::SCommand &Command, const CGraphicsStreamRun::SDraw &Draw);
	void SetTextState(CGLSLTextProgram *pProgram, const CCommandBuffer::SCommand_RenderText &Command);

	// These names intentionally match the base API so the OpenGL 3 backend can override the call sites without broader renaming.
	void UpdateBoundTexture(int Slot, int X, int Y, int Width, int Height, int GLFormat, const uint8_t *pPixels); // NOLINT(bugprone-derived-method-shadowing-base-method)
	void TextureCreate(int Slot, int Width, int Height, int GLFormat, int GLStoreFormat, int Flags, CGraphicsUploadData<uint8_t> pTexData); // NOLINT(bugprone-derived-method-shadowing-base-method)

	bool Cmd_Init(const SCommand_Init *pCommand) override;
	void Cmd_Shutdown(const SCommand_Shutdown *pCommand) override;
	void Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand) override;
	void Cmd_Texture_Update(const CCommandBuffer::SCommand_Texture_Update *pCommand) override;
	void Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand) override;
	void Cmd_TextTextures_Destroy(const CCommandBuffer::SCommand_TextTextures_Destroy *pCommand) override;
	void Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand) override;
	void Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand) override;
	void Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand) override;
	void Cmd_RenderMediaIslandSdf(const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand) override;
	void Cmd_RenderRoundedRectSdf(const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand) override;
	void Cmd_RenderProceduralRing(const CCommandBuffer::SCommand_RenderProceduralRing *pCommand) override;
	void Cmd_RenderProceduralEntityBatch(const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand) override;
	void Cmd_CreateMesh3D(const CCommandBuffer::SCommand_CreateMesh3D *pCommand) override;
	void Cmd_DeleteMesh3D(const CCommandBuffer::SCommand_DeleteMesh3D *pCommand) override;
	void Cmd_Begin3D(const CCommandBuffer::SCommand_Begin3D *pCommand) override;
	void Cmd_DrawMesh3D(const CCommandBuffer::SCommand_DrawMesh3D *pCommand) override;
	void Cmd_End3D(const CCommandBuffer::SCommand_End3D *pCommand) override;
	void Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand) override;
	void Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand) override;
	void Cmd_RenderTarget_CaptureBackbuffer(const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *pCommand) override;
	void Cmd_RenderTarget_GaussianBlurPass(const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *pCommand) override;

	void Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand) override;
	void Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand) override;
	void Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand) override;
	void Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand) override;

	void Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand) override;
	void Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand) override;
	void Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand) override;
	void Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand) override;

	void Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand) override;
	void Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand) override;
	void Cmd_RenderQuadLayer(const CCommandBuffer::SCommand_RenderQuadLayer *pCommand, bool Grouped) override;
	void Cmd_RenderText(const CCommandBuffer::SCommand_RenderText *pCommand) override;
	void Cmd_RenderQuadContainer(const CCommandBuffer::SCommand_RenderQuadContainer *pCommand) override;
	void Cmd_RenderQuadContainerEx(const CCommandBuffer::SCommand_RenderQuadContainerEx *pCommand) override;
	void Cmd_RenderQuadContainerAsSpriteMultiple(const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *pCommand) override;

public:
	CCommandProcessorFragment_OpenGL3_3() = default;
};

#endif
