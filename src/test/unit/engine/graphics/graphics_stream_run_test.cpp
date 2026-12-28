#include <engine/client/backend/graphics_stream_run.h>

#include <gtest/gtest.h>

#include <limits>
#include <type_traits>

namespace
{
	using T = CCommandBuffer;
	using ELayout = CGraphicsStreamRun::ELayout;

	template<typename TCommand>
	bool Record(T &Buffer, TCommand &Command, unsigned Count)
	{
		using TVertex = std::remove_pointer_t<decltype(Command.m_pVertices)>;
		Command.m_pVertices = static_cast<TVertex *>(Buffer.m_DataBuffer.Alloc(Count * sizeof(TVertex), alignof(TVertex)));
		return Command.m_pVertices && Buffer.AddCommandUnsafe(Command);
	}

	T::SCommand_Render Quad(int Texture = -1)
	{
		T::SCommand_Render Cmd{};
		Cmd.m_PrimType = EPrimitiveType::QUADS;
		Cmd.m_PrimCount = 1;
		Cmd.m_State.m_Texture = Texture;
		return Cmd;
	}
}

TEST(GraphicsStreamRun, DifferentTexturesAndProgramsShareOnlyVertexUpload)
{
	T Buffer(8192, 4096);
	auto First = Quad(2);
	auto Last = Quad(7);
	T::SCommand_RenderRoundedRectSdf Rounded;
	T::SCommand_RenderTarget_Draw Target;
	Target.m_PrimCount = 2;
	ASSERT_TRUE(Record(Buffer, First, 4));
	ASSERT_TRUE(Record(Buffer, Rounded, 4));
	ASSERT_TRUE(Record(Buffer, Target, 8));
	ASSERT_TRUE(Record(Buffer, Last, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	const auto Start = Stream.Take(*p);
	EXPECT_EQ(Start.m_UploadBytes, 20 * sizeof(T::SVertex));
	EXPECT_EQ(Start.m_pVertices, First.m_pVertices);
	EXPECT_EQ(Start.m_First, 0u);
	// 圆角纹理无效，后端直接跳过，下一次绘制仍使用正确的起始索引。
	p = p->m_pNext->m_pNext;
	const auto Next = Stream.Take(*p);
	EXPECT_EQ(Next.m_UploadBytes, 0u);
	EXPECT_EQ(Next.m_Count, 8u);
	EXPECT_EQ(Next.m_First, 8u);
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_First, 16u);
}

TEST(GraphicsStreamRun, IndexedPanelsUploadOnlyUniquePointsBetweenRegularQuads)
{
	T Buffer(4096, 32768);
	auto First = Quad();
	auto Last = Quad();
	T::SCommand_RenderTarget_Draw Panel;
	Panel.m_Pattern = material::ESurfacePattern::FEATHER_GRID;
	const auto &Layout = material::surface::Layout(Panel.m_Pattern);
	Panel.m_PrimCount = Layout.m_Quads * 2;
	ASSERT_TRUE(Record(Buffer, First, 4));
	ASSERT_TRUE(Record(Buffer, Panel, Layout.m_Vertices * 2));
	ASSERT_TRUE(Record(Buffer, Last, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	const auto Surface = Stream.Take(*p->m_pNext);
	EXPECT_EQ(Surface.m_Layout, ELayout::SURFACE);
	EXPECT_EQ(Surface.m_First, 0u);
	EXPECT_EQ(Surface.m_UploadBytes, 2 * Layout.m_Vertices * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, SeparateLayoutsNeverShareADeviceBinding)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	auto B = Quad();
	T::SCommand_RenderTex3D Tiles{};
	Tiles.m_PrimType = EPrimitiveType::QUADS;
	Tiles.m_PrimCount = 1;
	ASSERT_TRUE(Record(Buffer, A, 4));
	B.m_pSolid = static_cast<GL_SSolidVertex *>(Buffer.AllocData(4 * sizeof(GL_SSolidVertex)));
	ASSERT_NE(B.m_pSolid, nullptr);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(B));
	ASSERT_TRUE(Record(Buffer, Tiles, 4));
	ASSERT_TRUE(Record(Buffer, Tiles, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	const auto Solid = Stream.Take(*p);
	EXPECT_EQ(Solid.m_Layout, ELayout::SOLID);
	EXPECT_EQ(Solid.m_UploadBytes, 4 * sizeof(GL_SSolidVertex));
	p = p->m_pNext;
	const auto TileDraw = Stream.Take(*p);
	EXPECT_EQ(TileDraw.m_Layout, ELayout::TEX3D);
	EXPECT_EQ(TileDraw.m_UploadBytes, 8 * sizeof(T::SVertexTex3DStream));
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_First, 4u);
}

TEST(GraphicsStreamRun, QuadsRequireAnAlignedStartButArraysMayFollowQuads)
{
	T Buffer(4096, 4096);
	auto Line = Quad();
	Line.m_PrimType = EPrimitiveType::LINES;
	auto A = Quad();
	ASSERT_TRUE(Record(Buffer, Line, 2));
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Record(Buffer, Line, 2));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 2 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 6 * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_First, 4u);
}

TEST(GraphicsStreamRun, DataGapsAndNonDrawCommandsSplitRuns)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_NE(Buffer.AllocData(16), nullptr);
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Buffer.AddCommandUnsafe(T::SCommand_RenderTarget_End{}));
	ASSERT_TRUE(Record(Buffer, A, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, OnlyBorrowFromCurrentSubmission)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	T::SVertex aExternal[8]{};
	A.m_pVertices = aExternal;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(A));
	A.m_pVertices = aExternal + 4;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(A));
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Record(Buffer, A, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 8 * sizeof(T::SVertex));
	Stream.Begin(Buffer);
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, SplitAtEndOfSharedQuadIndexBuffer)
{
	T Buffer(4096, (T::MAX_VERTICES + 4) * sizeof(T::SVertex));
	auto A = Quad();
	auto B = Quad();
	A.m_PrimCount = T::MAX_VERTICES / 4;
	ASSERT_TRUE(Record(Buffer, A, T::MAX_VERTICES));
	ASSERT_TRUE(Record(Buffer, B, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, T::MAX_VERTICES * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, RejectInvalidPrimitiveCountsBeforeByteArithmetic)
{
	CGraphicsStreamRun Stream;
	auto Cmd = Quad();
	Cmd.m_PrimCount = 3;
	T::SVertex aVertices[12]{};
	Cmd.m_pVertices = aVertices;
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 12u);
	Cmd.m_PrimType = EPrimitiveType::LINES;
	Cmd.m_PrimCount = 4;
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 8u);
	Cmd.m_PrimType = EPrimitiveType::TRIANGLES;
	Cmd.m_PrimCount = std::numeric_limits<unsigned>::max();
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 0u);
	Cmd.m_PrimCount = 0;
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 0u);
}

TEST(GraphicsStreamRun, FailedReservationForcesAnotherUpload)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Record(Buffer, A, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 8 * sizeof(T::SVertex));
	Stream.Discard();
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, UniformReuseDependsOnViewAndDither)
{
	const CGraphicsStreamRun::SProjection View{{10, -2}, {20, 50}, false};
	auto Other = View;
	EXPECT_EQ(View, Other);
	Other.m_Dither = true;
	EXPECT_NE(View, Other);
	Other = View;
	Other.m_TopLeft.x += 1;
	EXPECT_NE(View, Other);
	Other = View;
	Other.m_BottomRight.y += 1;
	EXPECT_NE(View, Other);
}
