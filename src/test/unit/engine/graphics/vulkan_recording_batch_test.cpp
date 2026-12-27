#include <engine/client/backend/vulkan/vulkan_recording_batch.h>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <future>
#include <limits>
#include <mutex>
#include <new>
#include <thread>

namespace
{
	using TDrawConstants = CVulkanDrawConstants<unsigned, unsigned>;
	constexpr uint32_t VERTEX = 1;
	constexpr uint32_t FRAGMENT = 16;

	class VulkanRecordingBatch : public ::testing::Test
	{
	protected:
		std::vector<int> m_vCommands{1, 2, 3};
		std::vector<int> m_vRecorded;
		std::atomic<bool> m_HasError{false};
		bool m_IsRendering = true;
		std::condition_variable m_Cond;
		int m_FinishCount = 0;
		int m_AbortCount = 0;
		bool m_Exception = false;

		template<typename TRecord, typename TFinish>
		void Run(TRecord &&Record, TFinish &&Finish)
		{
			RunVulkanRecordingBatch(m_vCommands, m_HasError, m_IsRendering, m_Cond, Record, Finish, [&](bool Exception) noexcept {
				++m_AbortCount;
				m_Exception = Exception;
				m_HasError = true;
			});
			EXPECT_FALSE(m_IsRendering);
			EXPECT_TRUE(m_vCommands.empty());
		}

		template<typename TRecord>
		void Run(TRecord &&Record)
		{
			Run(Record, [&] {
				++m_FinishCount;
				return true;
			});
		}
	};
}

TEST(VulkanVertexBinding, ConsecutiveDrawsReuseTheBindingAndFetchTheirOwnVertices)
{
	const auto Line = SVulkanVertexBinding::ForVertices<GL_SVertex>(0, 2);
	const auto Triangle = SVulkanVertexBinding::ForVertices<GL_SVertex>(40, 3);
	const auto Quad = SVulkanVertexBinding::ForVertices<GL_SVertex>(100, 4);
	EXPECT_EQ(Line.m_ByteOffset, 0u);
	EXPECT_EQ(Triangle.m_ByteOffset, Line.m_ByteOffset);
	EXPECT_EQ(Quad.m_ByteOffset, Line.m_ByteOffset);
	EXPECT_EQ(Line.m_FirstVertex, 0);
	EXPECT_EQ(Triangle.m_FirstVertex, 2);
	EXPECT_EQ(Quad.m_FirstVertex, 5);
}

TEST(VulkanVertexBinding, MixedStridesKeepTheByteRemainderAndBothEndsOfTheDraw)
{
	// 前一批 2D 四边形占 80 字节，随后的两个 3D 四边形使用 24 字节步长。
	const auto First = SVulkanVertexBinding::ForVertices<GL_SVertexTex3DStream>(80, 4);
	const auto Second = SVulkanVertexBinding::ForVertices<GL_SVertexTex3DStream>(176, 4);
	EXPECT_EQ(First.m_ByteOffset, 8u);
	EXPECT_EQ(First.m_ByteOffset, Second.m_ByteOffset);
	EXPECT_EQ(First.m_ByteOffset + First.m_FirstVertex * sizeof(GL_SVertexTex3DStream), 80u);
	EXPECT_EQ(Second.m_ByteOffset + (Second.m_FirstVertex + 3) * sizeof(GL_SVertexTex3DStream), 248u);
	const auto Line = SVulkanVertexBinding::ForVertices<GL_SVertex>(272, 2);
	EXPECT_EQ(Line.m_ByteOffset, 12u);
	EXPECT_EQ(Line.m_FirstVertex, 13);
}

TEST(VulkanVertexBinding, TextIndicesAddressFourVerticesPerGlyph)
{
	const auto Text = SVulkanVertexBinding::ForText(96, 12);
	EXPECT_EQ(Text.m_ByteOffset, 16u);
	EXPECT_EQ(Text.m_FirstVertex, 4);
	EXPECT_EQ(Text.m_ByteOffset + (Text.m_FirstVertex + 7) * sizeof(GL_SVertex), 236u);
	for(int IndexCount : {-6, 0, 7})
	{
		const auto Original = SVulkanVertexBinding::ForText(96, IndexCount);
		EXPECT_EQ(Original.m_ByteOffset, 96u);
		EXPECT_EQ(Original.m_FirstVertex, 0);
	}
}

TEST(VulkanVertexBinding, UnalignedOrEmptyDrawsKeepTheOriginalByteOffset)
{
	const auto Unaligned = SVulkanVertexBinding::ForVertices<GL_SVertex>(82, 4);
	EXPECT_EQ(Unaligned.m_ByteOffset, 82u);
	EXPECT_EQ(Unaligned.m_FirstVertex, 0);
	const auto Empty = SVulkanVertexBinding::ForVertices<GL_SVertex>(80, 0);
	EXPECT_EQ(Empty.m_ByteOffset, 80u);
	EXPECT_EQ(Empty.m_FirstVertex, 0);
}

TEST(VulkanVertexBinding, RejectsOverflowOfTheFirstOrLastVertexWithoutNarrowingTheOffset)
{
	constexpr uint64_t Last = std::numeric_limits<int32_t>::max();
	constexpr uint64_t Offset = (Last - 3) * sizeof(GL_SVertex);
	const auto Fits = SVulkanVertexBinding::ForText(Offset, 6);
	EXPECT_EQ(Fits.m_ByteOffset, 0u);
	EXPECT_EQ(Fits.m_FirstVertex, std::numeric_limits<int32_t>::max() - 3);
	const auto TooLong = SVulkanVertexBinding::ForText(Offset, 12);
	EXPECT_EQ(TooLong.m_ByteOffset, Offset);
	EXPECT_EQ(TooLong.m_FirstVertex, 0);
	constexpr uint64_t Beyond = (Last + 1) * sizeof(GL_SVertex);
	const auto TooFar = SVulkanVertexBinding::ForVertices<GL_SVertex>(Beyond, 1);
	EXPECT_EQ(TooFar.m_ByteOffset, Beyond);
	EXPECT_EQ(TooFar.m_FirstVertex, 0);
	const auto Huge = SVulkanVertexBinding::ForVertices<GL_SVertex>(80, std::numeric_limits<uint64_t>::max());
	EXPECT_EQ(Huge.m_ByteOffset, 80u);
	EXPECT_EQ(Huge.m_FirstVertex, 0);
}

TEST(VulkanSpritePush, ShortBatchesRetainEveryTransformAndClearUnusedInstances)
{
	SVulkanSpritePush Push;
	const std::array<float, 8> aProjection{1, 2, 3, 4, 5, 6, 7, 8};
	const vec2 Center(3, -2);
	const IGraphics::SRenderSpriteInfo aSprites[] = {
		{vec2(8, 5), 1.0f, 0.0f},
		{vec2(18, 5), 0.75f, 1.5f},
		{vec2(-2, 5), 0.55f, -1.5f},
		{vec2(8, 15), 0.25f, 5.0f},
		{vec2(8, -5), 1.5f, 3.0f},
	};
	for(size_t Count : {4u, 1u, 3u, 2u})
	{
		ASSERT_TRUE(Push.TryPack(aProjection, Center, {aSprites, Count}));
		EXPECT_EQ(Push.m_aPos, aProjection);
		EXPECT_EQ(Push.m_Center, Center);
		EXPECT_EQ(Push.m_Padding, vec2(0, 0));
		for(size_t i = 0; i < Count; ++i)
		{
			EXPECT_EQ(Push.m_aSprites[i].m_Pos, aSprites[i].m_Pos);
			EXPECT_EQ(Push.m_aSprites[i].m_Scale, aSprites[i].m_Scale);
			EXPECT_EQ(Push.m_aSprites[i].m_Rotation, aSprites[i].m_Rotation);
		}
		for(size_t i = Count; i < Push.m_aSprites.size(); ++i)
		{
			EXPECT_EQ(Push.m_aSprites[i].m_Pos, vec2(0, 0));
			EXPECT_EQ(Push.m_aSprites[i].m_Scale, 0.0f);
			EXPECT_EQ(Push.m_aSprites[i].m_Rotation, 0.0f);
		}
	}
	EXPECT_FALSE(Push.TryPack(aProjection, Center, {}));
	EXPECT_FALSE(Push.TryPack(aProjection, Center, aSprites));
}

TEST(VulkanDrawConstants, SpriteDataPreservesAdjacentColorButInvalidatesAnOverlappingRange)
{
	TDrawConstants Cache;
	SVulkanSpritePush Push{};
	const ColorRGBA Color(0.1f, 0.2f, 0.3f, 0.4f);
	const auto Vertex = [&] { return Cache.NeedsPush(1, 3, VERTEX, 0, sizeof(Push), &Push); };
	const auto Fragment = [&](uint32_t Offset) { return Cache.NeedsPush(1, 3, FRAGMENT, Offset, sizeof(Color), &Color); };
	EXPECT_TRUE(Fragment(112));
	EXPECT_TRUE(Vertex());
	EXPECT_FALSE(Fragment(112));
	EXPECT_TRUE(Fragment(96));
	EXPECT_TRUE(Vertex());
	EXPECT_TRUE(Fragment(96));
}

TEST(VulkanDrawConstants, ChangingProjectionKeepsTheSeparateColorUntilItsBytesChange)
{
	TDrawConstants Cache;
	std::array<float, 12> aMatrix{};
	std::array<uint32_t, 4> aColor{};
	const auto Projection = [&] { return Cache.NeedsPush(1, 3, VERTEX, 0, sizeof(aMatrix), aMatrix.data()); };
	const auto Color = [&] { return Cache.NeedsPush(1, 3, FRAGMENT, 48, sizeof(aColor), aColor.data()); };
	EXPECT_TRUE(Projection());
	EXPECT_TRUE(Color());
	EXPECT_FALSE(Projection());
	EXPECT_FALSE(Color());
	aMatrix[11] = 1.0f;
	EXPECT_TRUE(Projection());
	EXPECT_FALSE(Color());
	aColor[3] = 0x80000000u;
	EXPECT_TRUE(Color());
	EXPECT_FALSE(Projection());
}

TEST(VulkanDrawConstants, PartialQuadOffsetAndLargerWritesInvalidateOverlappingData)
{
	TDrawConstants Cache;
	std::array<uint32_t, 10> aQuad{};
	const auto Quad = [&] { return Cache.NeedsPush(1, 2, VERTEX | FRAGMENT, 0, sizeof(aQuad), aQuad.data()); };
	const uint32_t Offset = 32;
	EXPECT_TRUE(Quad());
	EXPECT_FALSE(Quad());
	EXPECT_TRUE(Cache.NeedsPush(1, 2, VERTEX, 32, sizeof(Offset), &Offset));
	EXPECT_TRUE(Quad());
	EXPECT_TRUE(Cache.NeedsPush(1, 2, VERTEX, 32, sizeof(Offset), &Offset));
	std::array<uint32_t, 16> aInstances{};
	for(int i = 0; i < 2; ++i)
		EXPECT_TRUE(Cache.NeedsPush(1, 2, VERTEX, 0, sizeof(aInstances), aInstances.data()));
	EXPECT_TRUE(Cache.NeedsPush(1, 2, VERTEX, 32, sizeof(Offset), &Offset));
}

TEST(VulkanDrawConstants, ReusedHandlesStartFreshAfterRecordingReset)
{
	TDrawConstants Main, Worker;
	const uint32_t Value = 1;
	EXPECT_TRUE(Main.NeedsPush(1, 3, VERTEX, 0, 4, &Value));
	EXPECT_TRUE(Worker.NeedsPush(2, 3, VERTEX, 0, 4, &Value));
	EXPECT_FALSE(Main.NeedsPush(1, 3, VERTEX, 0, 4, &Value));
	EXPECT_TRUE(Main.NeedsPush(1, 3, FRAGMENT, 0, 4, &Value));
	EXPECT_TRUE(Main.NeedsPush(1, 4, FRAGMENT, 0, 4, &Value));
	EXPECT_TRUE(Main.NeedsPush(5, 4, FRAGMENT, 0, 4, &Value));
	EXPECT_FALSE(Worker.NeedsPush(2, 3, VERTEX, 0, 4, &Value));
	Worker = {};
	EXPECT_TRUE(Worker.NeedsPush(2, 3, VERTEX, 0, 4, &Value));
}

TEST_F(VulkanRecordingBatch, SuccessfulCommandsAreRecordedInOrderAndFinishedOnce)
{
	Run([&](int Command) {
		m_vRecorded.push_back(Command);
		return true;
	});
	EXPECT_EQ(m_vRecorded, (std::vector<int>{1, 2, 3}));
	EXPECT_EQ(m_FinishCount, 1);
	EXPECT_EQ(m_AbortCount, 0);
	EXPECT_FALSE(m_HasError);
}

TEST_F(VulkanRecordingBatch, FailedCommandDiscardsTheTailWithoutFinishing)
{
	Run([&](int Command) {
		m_vRecorded.push_back(Command);
		return Command != 2;
	});
	EXPECT_EQ(m_vRecorded, (std::vector<int>{1, 2}));
	EXPECT_EQ(m_FinishCount, 0);
	EXPECT_EQ(m_AbortCount, 1);
	EXPECT_FALSE(m_Exception);
}

TEST_F(VulkanRecordingBatch, AllocationExceptionStopsTheBatchAndReleasesItsBorrowedCommands)
{
	Run([&](int Command) {
		m_vRecorded.push_back(Command);
		if(Command == 2)
			throw std::bad_alloc();
		return true;
	});
	EXPECT_EQ(m_vRecorded, (std::vector<int>{1, 2}));
	EXPECT_EQ(m_FinishCount, 0);
	EXPECT_EQ(m_AbortCount, 1);
	EXPECT_TRUE(m_Exception);
	EXPECT_TRUE(m_HasError);
}

TEST_F(VulkanRecordingBatch, UnexpectedExceptionAlsoCompletesTheBatch)
{
	Run([](int) -> bool { throw 7; });
	EXPECT_EQ(m_FinishCount, 0);
	EXPECT_EQ(m_AbortCount, 1);
	EXPECT_TRUE(m_Exception);
}

TEST_F(VulkanRecordingBatch, ExistingFrameErrorSkipsRecordingAndFinishing)
{
	m_HasError = true;
	Run([&](int Command) {
		m_vRecorded.push_back(Command);
		return true;
	});
	EXPECT_TRUE(m_vRecorded.empty());
	EXPECT_EQ(m_FinishCount, 0);
	EXPECT_EQ(m_AbortCount, 1);
	EXPECT_FALSE(m_Exception);
}

TEST_F(VulkanRecordingBatch, FrameFailureDuringTheLastCommandPreventsFinishing)
{
	Run([&](int Command) {
		m_vRecorded.push_back(Command);
		if(Command == 3)
			m_HasError = true;
		return true;
	});
	EXPECT_EQ(m_vRecorded.size(), 3U);
	EXPECT_EQ(m_FinishCount, 0);
	EXPECT_EQ(m_AbortCount, 1);
}

TEST_F(VulkanRecordingBatch, FinishFailureDiscardsTheRecordedBatch)
{
	Run([](int) { return true; }, [&] {
		++m_FinishCount;
		return false; });
	EXPECT_EQ(m_FinishCount, 1);
	EXPECT_EQ(m_AbortCount, 1);
	EXPECT_FALSE(m_Exception);
}

TEST_F(VulkanRecordingBatch, FinishExceptionStillCompletesTheBatch)
{
	Run([](int) { return true; }, []() -> bool { throw std::bad_alloc(); });
	EXPECT_EQ(m_AbortCount, 1);
	EXPECT_TRUE(m_Exception);
}

TEST_F(VulkanRecordingBatch, DiscardedCommandsCannotBeReplayedOnAnotherBatch)
{
	Run([](int) -> bool { throw std::bad_alloc(); });
	m_IsRendering = true;
	m_HasError = false;
	Run([&](int Command) {
		m_vRecorded.push_back(Command);
		return true;
	});
	EXPECT_TRUE(m_vRecorded.empty());
	EXPECT_EQ(m_FinishCount, 1);
	EXPECT_EQ(m_AbortCount, 1);
}

TEST_F(VulkanRecordingBatch, ExceptionCompletionWakesAWaitingOwner)
{
	std::mutex Mutex;
	std::promise<void> Waiting;
	auto Ready = Waiting.get_future();
	std::promise<void> Finished;
	auto Done = Finished.get_future();
	bool Completed = false;
	std::thread Owner([&] {
		std::unique_lock<std::mutex> Lock(Mutex);
		Waiting.set_value();
		Completed = m_Cond.wait_for(Lock, std::chrono::seconds(5), [&] { return !m_IsRendering; });
		Finished.set_value();
	});
	const bool OwnerReady = Ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
	{
		std::unique_lock<std::mutex> Lock(Mutex);
		Run([](int) -> bool { throw std::bad_alloc(); });
	}
	// 等待方自身超时后也会重查谓词；提前观察返回，才能发现遗漏通知。
	const bool Notified = Done.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
	Owner.join();
	EXPECT_TRUE(OwnerReady);
	EXPECT_TRUE(Notified);
	EXPECT_TRUE(Completed);
	EXPECT_TRUE(m_HasError);
}
