#include <engine/client/backend/opengl/backend_opengl3.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
	class COpenGLStartupAccess : public CCommandProcessorFragment_OpenGL3_3
	{
	public:
		using CCommandProcessorFragment_OpenGL2::AttachProgramStages;
		using CCommandProcessorFragment_OpenGL2::CreateTileProbePixels;
		using CCommandProcessorFragment_OpenGL3_3::ForEachQuadBatch;
		using CCommandProcessorFragment_OpenGL3_3::QuadBatchCapacity;
		using CCommandProcessorFragment_OpenGL3_3::RoundedBatchCapacity;
	};

	struct SShader
	{
		bool m_Loaded = true;
		unsigned int m_Id = 0;

		bool IsLoaded() const { return m_Loaded; }
		unsigned int GetShaderId() const { return m_Id; }
	};

	struct SProgram
	{
		unsigned int m_Id = 1;
		int m_CreateCalls = 0;
		std::vector<unsigned int> m_vAttached;

		void CreateProgram() { ++m_CreateCalls; }
		unsigned int GetProgramId() const { return m_Id; }
		bool AddShader(const SShader *pShader)
		{
			m_vAttached.push_back(pShader->GetShaderId());
			return true;
		}
	};
} // namespace

TEST(OpenGLStartup, TileProbeReportsAllocationFailure)
{
	const auto pPixels = COpenGLStartupAccess::CreateTileProbePixels([](size_t) -> void * { return nullptr; });
	EXPECT_EQ(pPixels, nullptr);
}

TEST(OpenGLStartup, TileProbeInitializesEveryUploadedLayer)
{
	constexpr size_t LayerBytes = 64 * 64 * 4;
	const auto pPixels = COpenGLStartupAccess::CreateTileProbePixels([](size_t Bytes) -> void * {
		EXPECT_EQ(Bytes, 256 * LayerBytes);
		void *pData = std::malloc(Bytes);
		if(pData != nullptr)
			std::memset(pData, 0xA5, Bytes);
		return pData;
	});
	ASSERT_NE(pPixels, nullptr);
	EXPECT_EQ(std::memcmp(pPixels.get(), "\x19\x19\x19\xFF", 4), 0);
	EXPECT_EQ(std::memcmp(pPixels.get() + LayerBytes, "\x19\x19\x4B\xFF", 4), 0);
	EXPECT_EQ(std::memcmp(pPixels.get() + 125 * LayerBytes - 4, "\xE1\xE1\xE1\xFF", 4), 0);
	EXPECT_TRUE(std::all_of(pPixels.get() + 125 * LayerBytes, pPixels.get() + 256 * LayerBytes, [](uint8_t Byte) { return Byte == 0; }));
}

TEST(OpenGLStartup, MissingShaderStagePreventsProgramCreation)
{
	SShader Vertex{true, 27};
	SShader Fragment{false, 31};
	SProgram Program;
	EXPECT_FALSE(COpenGLStartupAccess::AttachProgramStages(Program, Vertex, Fragment));
	EXPECT_EQ(Program.m_CreateCalls, 0);
	EXPECT_TRUE(Program.m_vAttached.empty());
}

TEST(OpenGLStartup, ZeroShaderHandlePreventsProgramCreation)
{
	SShader Vertex{true, 0};
	SShader Fragment{true, 31};
	SProgram Program;
	EXPECT_FALSE(COpenGLStartupAccess::AttachProgramStages(Program, Vertex, Fragment));
	EXPECT_EQ(Program.m_CreateCalls, 0);
}

TEST(OpenGLStartup, ZeroProgramHandlePreventsShaderAttachment)
{
	SShader Vertex{true, 27};
	SShader Fragment{true, 31};
	SProgram Program;
	Program.m_Id = 0;
	EXPECT_FALSE(COpenGLStartupAccess::AttachProgramStages(Program, Vertex, Fragment));
	EXPECT_EQ(Program.m_CreateCalls, 1);
	EXPECT_TRUE(Program.m_vAttached.empty());
}

TEST(OpenGLStartup, CompleteShaderPairAttachesBothStages)
{
	SShader Vertex{true, 27};
	SShader Fragment{true, 31};
	SProgram Program;
	EXPECT_TRUE(COpenGLStartupAccess::AttachProgramStages(Program, Vertex, Fragment));
	EXPECT_EQ(Program.m_CreateCalls, 1);
	EXPECT_EQ(Program.m_vAttached, (std::vector<unsigned int>{27, 31}));
}

TEST(OpenGLStartup, InsufficientVertexUniformsAllowNoQuadBatch)
{
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(0), 0);
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(27), 0);
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(28), 1);
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(35), 1);
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(36), 2);
}

TEST(OpenGLStartup, RoundedBatchUsesSmallerShaderBudgetAndKeepsSingleInstanceFallback)
{
	EXPECT_EQ(COpenGLStartupAccess::RoundedBatchCapacity(256, 224), 12u);
	EXPECT_EQ(COpenGLStartupAccess::RoundedBatchCapacity(4096, 4096), 12u);
	EXPECT_EQ(COpenGLStartupAccess::RoundedBatchCapacity(40, 224), 2u);
	EXPECT_EQ(COpenGLStartupAccess::RoundedBatchCapacity(256, 54), 2u);
	EXPECT_EQ(COpenGLStartupAccess::RoundedBatchCapacity(256, 55), 3u);
	EXPECT_EQ(COpenGLStartupAccess::RoundedBatchCapacity(0, 0), 1u);
}

TEST(OpenGLStartup, QuadBatchCapacityRespectsUniformAndShaderLimits)
{
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(1024), 125);
	EXPECT_EQ(COpenGLStartupAccess::QuadBatchCapacity(4096), 256);
}

TEST(OpenGLStartup, QuadUniformChunksPreserveSourceAndAbsoluteDrawOffsets)
{
	std::array<SQuadRenderInfo, 251> aInfo{};
	CCommandBuffer::SCommand_RenderQuadLayer Command(false);
	Command.m_QuadOffset = 17;
	Command.m_QuadNum = aInfo.size();
	Command.m_pQuadInfo = aInfo.data();
	const int Capacity = COpenGLStartupAccess::QuadBatchCapacity(1024);
	int Batches = 0;
	COpenGLStartupAccess::ForEachQuadBatch(Command, false, Capacity, [&](int First, int Count, const SQuadRenderInfo *pInfo, int Vectors) {
		ASSERT_LT(Batches, 3);
		EXPECT_EQ(First, 17 + 125 * Batches);
		EXPECT_EQ(Count, Batches < 2 ? 125 : 1);
		EXPECT_EQ(Vectors, Batches < 2 ? 250 : 2);
		EXPECT_EQ(pInfo, aInfo.data() + 125 * Batches);
		++Batches;
	});
	EXPECT_EQ(Batches, 3);
}

TEST(OpenGLStartup, GroupedQuadUniformsNeverReadPastTheirSingleRecord)
{
	SQuadRenderInfo Info;
	EXPECT_EQ(Info.m_Padding, 0.f);
	CCommandBuffer::SCommand_RenderQuadLayer Command(true);
	Command.m_QuadOffset = 31;
	Command.m_QuadNum = 8192;
	Command.m_pQuadInfo = &Info;
	int Batches = 0;
	COpenGLStartupAccess::ForEachQuadBatch(Command, true, 1, [&](int First, int Count, const SQuadRenderInfo *pInfo, int Vectors) {
		EXPECT_EQ(First, 31);
		EXPECT_EQ(Count, 8192);
		EXPECT_EQ(Vectors, 2);
		EXPECT_EQ(pInfo, &Info);
		++Batches;
	});
	EXPECT_EQ(Batches, 1);
}

TEST(OpenGLStartup, InvalidQuadRangesDoNotPublishPartialDraws)
{
	SQuadRenderInfo Info{};
	CCommandBuffer::SCommand_RenderQuadLayer Command(false);
	Command.m_QuadOffset = 0;
	Command.m_QuadNum = 1;
	Command.m_pQuadInfo = &Info;
	const auto Reject = [](int, int, const SQuadRenderInfo *, int) { FAIL() << "unexpected draw"; };
	COpenGLStartupAccess::ForEachQuadBatch(Command, false, 0, Reject);
	Command.m_QuadOffset = -1;
	COpenGLStartupAccess::ForEachQuadBatch(Command, false, 1, Reject);
	Command.m_QuadOffset = 1;
	Command.m_QuadNum = GRAPHICS_MAX_CONTAINER_QUADS;
	COpenGLStartupAccess::ForEachQuadBatch(Command, true, 1, Reject);
	Command.m_QuadNum = 1;
	Command.m_pQuadInfo = nullptr;
	COpenGLStartupAccess::ForEachQuadBatch(Command, false, 1, Reject);
}
