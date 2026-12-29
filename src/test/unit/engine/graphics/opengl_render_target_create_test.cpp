#include <base/borrowed_allocator.h>

#include <engine/client/backend/opengl/render_target_create.h>
#include <engine/client/backend/opengl/render_target_state.h>

#include <gtest/gtest.h>
#include <test/support/tracked_allocation_resource.h>

#include <array>
#include <limits>
#include <vector>

namespace
{
	using STarget = opengl_render_target::STarget;
	using SBindings = opengl_render_target::SBindings;
	using TTransfer = opengl_render_target::SCaptureTransfer;
	using EResolve = TTransfer::EResolve;
	constexpr STarget OLD{5, 7, 32, 16};

	class COperations : public opengl_render_target::IOperations
	{
	public:
		SBindings m_Bindings{40, 41, 42};
		bool m_FailTexture = false;
		bool m_FailFramebuffer = false;
		bool m_Complete = true;
		int m_Snapshots = 0, m_TextureCreates = 0, m_FramebufferCreates = 0, m_Checks = 0, m_Restores = 0;
		int m_FramebufferDeletes = 0, m_TextureDeletes = 0;
		std::array<TWGLuint, 8> m_aDeletedFramebuffers{}, m_aDeletedTextures{};
		SBindings GetBindings() noexcept override
		{
			++m_Snapshots;
			return m_Bindings;
		}
		TWGLuint CreateTexture(int, int) noexcept override
		{
			++m_TextureCreates;
			if(m_FailTexture)
				return 0;
			m_Bindings.m_Texture = 21;
			return 21;
		}
		TWGLuint CreateFramebuffer(TWGLuint) noexcept override
		{
			++m_FramebufferCreates;
			if(m_FailFramebuffer)
				return 0;
			m_Bindings.m_DrawFramebuffer = m_Bindings.m_ReadFramebuffer = 22;
			return 22;
		}
		bool IsFramebufferComplete() noexcept override
		{
			++m_Checks;
			return m_Complete;
		}
		bool m_MultisampleComplete = true;
		int m_RenderbufferDeletes = 0;
		TWGLuint m_LastDeletedRenderbuffer = 0;
		bool CreateMultisample(STarget &Target, int) noexcept override
		{
			Target.m_MultisampleFramebuffer = 23;
			Target.m_MultisampleRenderbuffer = 24;
			m_Bindings.m_DrawFramebuffer = m_Bindings.m_ReadFramebuffer = 23;
			m_Bindings.m_Renderbuffer = 24;
			return m_MultisampleComplete;
		}
		void DeleteRenderbuffer(TWGLuint Id) noexcept override
		{
			++m_RenderbufferDeletes;
			m_LastDeletedRenderbuffer = Id;
			if(m_Bindings.m_Renderbuffer == Id)
				m_Bindings.m_Renderbuffer = 0;
		}
		void RestoreBindings(const SBindings &Bindings) noexcept override
		{
			++m_Restores;
			m_Bindings = Bindings;
		}
		void DeleteFramebuffer(TWGLuint Id) noexcept override
		{
			m_aDeletedFramebuffers[m_FramebufferDeletes++] = Id;
			if(m_Bindings.m_DrawFramebuffer == Id)
				m_Bindings.m_DrawFramebuffer = 0;
			if(m_Bindings.m_ReadFramebuffer == Id)
				m_Bindings.m_ReadFramebuffer = 0;
		}
		void DeleteTexture(TWGLuint Id) noexcept override
		{
			m_aDeletedTextures[m_TextureDeletes++] = Id;
			if(m_Bindings.m_Texture == Id)
				m_Bindings.m_Texture = 0;
		}
	};

	class OpenGLRenderTargetCreate : public ::testing::Test
	{
	protected:
		COperations m_Operations;
		std::vector<STarget> m_vTargets{OLD};
		void ExpectOld()
		{
			ASSERT_EQ(m_vTargets.size(), 1u);
			EXPECT_EQ(m_vTargets[0].m_Framebuffer, OLD.m_Framebuffer);
			EXPECT_EQ(m_vTargets[0].m_Texture, OLD.m_Texture);
			EXPECT_EQ(m_vTargets[0].m_Width, OLD.m_Width);
			EXPECT_EQ(m_vTargets[0].m_Height, OLD.m_Height);
		}
		void ExpectOriginalBindings()
		{
			EXPECT_EQ(m_Operations.m_Bindings.m_DrawFramebuffer, 40u);
			EXPECT_EQ(m_Operations.m_Bindings.m_ReadFramebuffer, 41u);
			EXPECT_EQ(m_Operations.m_Bindings.m_Texture, 42u);
		}
	};

	class OpenGLRenderTargetAllocation : public ::testing::Test
	{
	protected:
		CTrackedAllocationResource m_Memory;
		COperations m_Operations;
		std::vector<STarget, CBorrowedAllocator<STarget>> m_vTargets{CBorrowedAllocator<STarget>{&m_Memory}};
		int m_LiveBeforeGrow = 0;
		void SetUp() override
		{
			m_vTargets.push_back(OLD);
			ASSERT_LT(m_vTargets.capacity(), static_cast<size_t>(std::numeric_limits<int>::max()));
			m_LiveBeforeGrow = m_Memory.m_Live;
			m_Memory.m_FailAt = m_Memory.m_Allocations + 1;
		}
		int GrowthIndex() const { return static_cast<int>(m_vTargets.capacity()); }
		void ExpectUnchanged()
		{
			ASSERT_EQ(m_vTargets.size(), 1u);
			EXPECT_EQ(m_vTargets[0].m_Texture, OLD.m_Texture);
			EXPECT_EQ(m_vTargets[0].m_Framebuffer, OLD.m_Framebuffer);
			EXPECT_EQ(m_Operations.m_Snapshots, 0);
			EXPECT_EQ(m_Operations.m_TextureCreates, 0);
			EXPECT_EQ(m_Memory.m_Live, m_LiveBeforeGrow);
		}
	};
}

TEST_F(OpenGLRenderTargetCreate, NewTargetPreservesIndependentReadDrawAndTextureBindings)
{
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 1, 64, 48, m_Operations));
	ASSERT_EQ(m_vTargets.size(), 2u);
	EXPECT_EQ(m_vTargets[1].m_Framebuffer, 22u);
	EXPECT_EQ(m_vTargets[1].m_Texture, 21u);
	EXPECT_EQ(m_vTargets[1].m_Width, 64);
	EXPECT_EQ(m_vTargets[1].m_Height, 48);
	ExpectOriginalBindings();
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 0);
	EXPECT_EQ(m_Operations.m_TextureDeletes, 0);
}

TEST_F(OpenGLRenderTargetCreate, SuccessfulReplacementReleasesOnlyThePreviousNativeObjects)
{
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	EXPECT_EQ(m_vTargets[0].m_Framebuffer, 22u);
	EXPECT_EQ(m_vTargets[0].m_Texture, 21u);
	EXPECT_EQ(m_Operations.m_Checks, 1);
	ASSERT_EQ(m_Operations.m_FramebufferDeletes, 1);
	ASSERT_EQ(m_Operations.m_TextureDeletes, 1);
	EXPECT_EQ(m_Operations.m_aDeletedFramebuffers[0], OLD.m_Framebuffer);
	EXPECT_EQ(m_Operations.m_aDeletedTextures[0], OLD.m_Texture);
	ExpectOriginalBindings();
}

TEST_F(OpenGLRenderTargetCreate, MultisampleTargetPreservesThePreviousRenderbufferBinding)
{
	m_Operations.m_Bindings.m_Renderbuffer = 43;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 1, 64, 48, m_Operations, 4));
	EXPECT_EQ(m_vTargets[1].m_SampleCount, 4);
	EXPECT_EQ(m_vTargets[1].m_MultisampleFramebuffer, 23u);
	EXPECT_EQ(m_vTargets[1].m_MultisampleRenderbuffer, 24u);
	EXPECT_EQ(m_Operations.m_Bindings.m_Renderbuffer, 43u);
	ExpectOriginalBindings();
}

TEST_F(OpenGLRenderTargetCreate, FailedMultisampleAttachmentFallsBackAndReleasesBothCandidates)
{
	m_Operations.m_Bindings.m_Renderbuffer = 43;
	m_Operations.m_MultisampleComplete = false;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 1, 64, 48, m_Operations, 4));
	EXPECT_EQ(m_vTargets[1].m_SampleCount, 1);
	EXPECT_EQ(m_vTargets[1].m_MultisampleFramebuffer, 0u);
	EXPECT_EQ(m_vTargets[1].m_MultisampleRenderbuffer, 0u);
	ASSERT_EQ(m_Operations.m_FramebufferDeletes, 1);
	EXPECT_EQ(m_Operations.m_aDeletedFramebuffers[0], 23u);
	EXPECT_EQ(m_Operations.m_RenderbufferDeletes, 1);
	EXPECT_EQ(m_Operations.m_LastDeletedRenderbuffer, 24u);
	EXPECT_EQ(m_Operations.m_Bindings.m_Renderbuffer, 43u);
	ExpectOriginalBindings();
}

TEST_F(OpenGLRenderTargetCreate, BoundMultisampleFramebufferCannotBeReplaced)
{
	m_vTargets[0].m_MultisampleFramebuffer = 8;
	m_vTargets[0].m_MultisampleRenderbuffer = 9;
	m_Operations.m_Bindings.m_ReadFramebuffer = 8;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations, 4));
	EXPECT_EQ(m_vTargets[0].m_MultisampleFramebuffer, 8u);
	EXPECT_EQ(m_Operations.m_TextureCreates, 0);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 0);
}

TEST_F(OpenGLRenderTargetCreate, ReplacingMultisampleTargetReleasesOldAttachmentsAndRemapsBoundRenderbuffer)
{
	m_vTargets[0].m_MultisampleFramebuffer = 8;
	m_vTargets[0].m_MultisampleRenderbuffer = 9;
	m_Operations.m_Bindings.m_Renderbuffer = 9;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations, 4));
	EXPECT_EQ(m_Operations.m_Bindings.m_Renderbuffer, 24u);
	EXPECT_EQ(m_Operations.m_RenderbufferDeletes, 1);
	EXPECT_EQ(m_Operations.m_LastDeletedRenderbuffer, 9u);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 2);
}

TEST_F(OpenGLRenderTargetCreate, ZeroTextureKeepsThePreviousTargetWithoutCreatingAFramebuffer)
{
	m_Operations.m_FailTexture = true;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	ExpectOld();
	ExpectOriginalBindings();
	EXPECT_EQ(m_Operations.m_FramebufferCreates, 0);
	EXPECT_EQ(m_Operations.m_TextureDeletes, 0);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 0);
}

TEST_F(OpenGLRenderTargetCreate, ZeroFramebufferReleasesTheCandidateTextureAndSkipsDefaultFramebufferValidation)
{
	m_Operations.m_FailFramebuffer = true;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	ExpectOld();
	ExpectOriginalBindings();
	EXPECT_EQ(m_Operations.m_Checks, 0);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 0);
	ASSERT_EQ(m_Operations.m_TextureDeletes, 1);
	EXPECT_EQ(m_Operations.m_aDeletedTextures[0], 21u);
}

TEST_F(OpenGLRenderTargetCreate, IncompleteFramebufferReleasesBothCandidatesAndKeepsThePreviousTarget)
{
	m_Operations.m_Complete = false;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	ExpectOld();
	ExpectOriginalBindings();
	ASSERT_EQ(m_Operations.m_FramebufferDeletes, 1);
	ASSERT_EQ(m_Operations.m_TextureDeletes, 1);
	EXPECT_EQ(m_Operations.m_aDeletedFramebuffers[0], 22u);
	EXPECT_EQ(m_Operations.m_aDeletedTextures[0], 21u);
}

TEST_F(OpenGLRenderTargetCreate, ReplacingTheCurrentlyBoundDrawTargetIsRejectedBeforeNativeCreation)
{
	m_Operations.m_Bindings.m_DrawFramebuffer = OLD.m_Framebuffer;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	ExpectOld();
	EXPECT_EQ(m_Operations.m_Bindings.m_DrawFramebuffer, OLD.m_Framebuffer);
	EXPECT_EQ(m_Operations.m_TextureCreates, 0);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 0);
}

TEST_F(OpenGLRenderTargetCreate, ReplacingTheCurrentlyBoundReadTargetIsRejectedBeforeNativeCreation)
{
	m_Operations.m_Bindings.m_ReadFramebuffer = OLD.m_Framebuffer;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	ExpectOld();
	EXPECT_EQ(m_Operations.m_Bindings.m_ReadFramebuffer, OLD.m_Framebuffer);
	EXPECT_EQ(m_Operations.m_TextureCreates, 0);
}

TEST_F(OpenGLRenderTargetCreate, ReplacingTheBoundOldTextureRestoresTheNewLogicalTargetsTexture)
{
	m_Operations.m_Bindings.m_Texture = OLD.m_Texture;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	EXPECT_EQ(m_Operations.m_Bindings.m_Texture, 21u);
	EXPECT_EQ(m_Operations.m_Bindings.m_DrawFramebuffer, 40u);
	EXPECT_EQ(m_Operations.m_Bindings.m_ReadFramebuffer, 41u);
}

TEST_F(OpenGLRenderTargetCreate, InvalidIndexOrDimensionsDoNotTouchPoolOrDevice)
{
	const std::array<std::array<int, 3>, 3> aCases{{{-1, 64, 48}, {0, 0, 48}, {0, 64, -1}}};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case[0]);
		EXPECT_FALSE(opengl_render_target::Create(m_vTargets, Case[0], Case[1], Case[2], m_Operations));
	}
	ExpectOld();
	EXPECT_EQ(m_Operations.m_Snapshots, 0);
}

TEST_F(OpenGLRenderTargetCreate, FailedNewSlotRestoresThePreviousPoolSizeAndOtherTargets)
{
	m_Operations.m_Complete = false;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, 3, 64, 48, m_Operations));
	ExpectOld();
	ExpectOriginalBindings();
	EXPECT_EQ(m_Operations.m_TextureDeletes, 1);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 1);
}

TEST_F(OpenGLRenderTargetCreate, FailedReplacementCanRetryWithoutDestroyingThePreviousObjectsTwice)
{
	m_Operations.m_Complete = false;
	ASSERT_FALSE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	m_Operations.m_Complete = true;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	ASSERT_EQ(m_Operations.m_FramebufferDeletes, 2);
	ASSERT_EQ(m_Operations.m_TextureDeletes, 2);
	EXPECT_EQ(m_Operations.m_aDeletedFramebuffers[1], OLD.m_Framebuffer);
	EXPECT_EQ(m_Operations.m_aDeletedTextures[1], OLD.m_Texture);
	EXPECT_EQ(m_vTargets[0].m_Width, 64);
}

TEST_F(OpenGLRenderTargetCreate, CreatingFromDefaultBindingsRestoresZeroInsteadOfLeavingTheCandidateBound)
{
	m_Operations.m_Bindings = {};
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 1, 64, 48, m_Operations));
	EXPECT_EQ(m_Operations.m_Bindings.m_DrawFramebuffer, 0u);
	EXPECT_EQ(m_Operations.m_Bindings.m_ReadFramebuffer, 0u);
	EXPECT_EQ(m_Operations.m_Bindings.m_Texture, 0u);
}

TEST_F(OpenGLRenderTargetCreate, CreatingAnotherSlotDuringAnExistingPassPreservesItsBoundTarget)
{
	m_Operations.m_Bindings = {OLD.m_Framebuffer, 41, OLD.m_Texture};
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 1, 64, 48, m_Operations));
	EXPECT_EQ(m_vTargets[0].m_Framebuffer, OLD.m_Framebuffer);
	EXPECT_EQ(m_vTargets[0].m_Width, OLD.m_Width);
	EXPECT_EQ(m_Operations.m_Bindings.m_DrawFramebuffer, OLD.m_Framebuffer);
	EXPECT_EQ(m_Operations.m_Bindings.m_ReadFramebuffer, 41u);
	EXPECT_EQ(m_Operations.m_Bindings.m_Texture, OLD.m_Texture);
}

TEST_F(OpenGLRenderTargetAllocation, FailedPoolGrowthLeavesOldStateWithoutCallingTheDevice)
{
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, GrowthIndex(), 64, 48, m_Operations));
	ExpectUnchanged();
}

TEST_F(OpenGLRenderTargetAllocation, NullPoolAllocationReturnsFailureWithoutCallingTheDevice)
{
	m_Memory.m_ReturnNull = true;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, GrowthIndex(), 64, 48, m_Operations));
	ExpectUnchanged();
}

TEST_F(OpenGLRenderTargetAllocation, UnknownPoolAllocationExceptionReturnsFailureWithoutCallingTheDevice)
{
	m_Memory.m_ThrowUnknown = true;
	EXPECT_FALSE(opengl_render_target::Create(m_vTargets, GrowthIndex(), 64, 48, m_Operations));
	ExpectUnchanged();
}

TEST_F(OpenGLRenderTargetAllocation, ExistingSlotReplacementDoesNotAllocateAnotherPoolBuffer)
{
	const int Allocations = m_Memory.m_Allocations;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, 0, 64, 48, m_Operations));
	EXPECT_EQ(m_Memory.m_Allocations, Allocations);
	EXPECT_EQ(m_vTargets[0].m_Framebuffer, 22u);
}

TEST_F(OpenGLRenderTargetAllocation, FailedPoolGrowthCanRetryWithoutLosingTheExistingTarget)
{
	const int Index = GrowthIndex();
	ASSERT_FALSE(opengl_render_target::Create(m_vTargets, Index, 64, 48, m_Operations));
	ExpectUnchanged();
	m_Memory.m_FailAt = -1;
	ASSERT_TRUE(opengl_render_target::Create(m_vTargets, Index, 64, 48, m_Operations));
	EXPECT_EQ(m_vTargets[0].m_Framebuffer, OLD.m_Framebuffer);
	EXPECT_EQ(m_vTargets[0].m_Texture, OLD.m_Texture);
	EXPECT_EQ(m_vTargets[Index].m_Width, 64);
	EXPECT_EQ(m_Operations.m_FramebufferDeletes, 0);
	EXPECT_EQ(m_Operations.m_TextureDeletes, 0);
}

TEST(OpenGLCaptureTransfer, WindowCopyOnlyTouchesTextureWhenSizesMatch)
{
	const opengl_render_target::SWindowState Window{0, 17, {7, 9, 320, 180}};
	const STarget Destination{5, 7, 320, 180};
	const TTransfer Copy(Window, 0, TTransfer::SelectMode(Window, 0, Destination, false), {}, ivec2(Window.m_aViewport[2], Window.m_aViewport[3]));
	EXPECT_TRUE(Copy.m_CopyTexture);
	EXPECT_FALSE(Copy.m_Intermediate);
	EXPECT_FALSE(Copy.m_CreateResolve);
	EXPECT_TRUE(Copy.ChangesTexture());
	EXPECT_FALSE(Copy.ChangesFramebuffers());

	const TTransfer Resolve(Window, 4, TTransfer::SelectMode(Window, 4, Destination, false), {}, ivec2(Window.m_aViewport[2], Window.m_aViewport[3]));
	EXPECT_FALSE(Resolve.m_CopyTexture);
	EXPECT_FALSE(Resolve.m_CreateResolve);
	EXPECT_FALSE(Resolve.ChangesTexture());
	EXPECT_TRUE(Resolve.ChangesFramebuffers());
}

TEST(OpenGLCaptureTransfer, SelectionFollowsTheReadFramebufferAndViewport)
{
	const opengl_render_target::SWindowState Window{7, 0, {19, 0, 960, 540}};
	const STarget Destination{5, 7, 960, 540};
	const TTransfer Custom(Window, 0, TTransfer::SelectMode(Window, 0, Destination, false), {}, ivec2(Window.m_aViewport[2], Window.m_aViewport[3]));
	EXPECT_FALSE(Custom.m_CopyTexture);
	EXPECT_TRUE(Custom.ChangesFramebuffers());
	EXPECT_FALSE(Custom.ChangesTexture());

	const STarget Small{6, 9, 480, 270};
	const TTransfer Scaled(Window, 0, TTransfer::SelectMode(Window, 0, Small, false), {}, ivec2(Window.m_aViewport[2], Window.m_aViewport[3]));
	EXPECT_TRUE(Scaled.m_CopyTexture);
	EXPECT_TRUE(Scaled.m_Intermediate);
	EXPECT_TRUE(Scaled.m_CreateResolve);
	EXPECT_TRUE(Scaled.ChangesFramebuffers());
	EXPECT_TRUE(Scaled.ChangesTexture());
}

TEST(OpenGLCaptureTransfer, MultisampleScalingReusesBothObjectsUntilAResize)
{
	opengl_render_target::SWindowState Window{0, 0, {0, 0, 961, 541}};
	STarget Scratch{4, 5, 961, 541};
	const STarget Small{7, 8, 481, 271};
	const TTransfer Cached(Window, 4, TTransfer::SelectMode(Window, 4, Small, false), Scratch, ivec2(Window.m_aViewport[2], Window.m_aViewport[3]));
	EXPECT_TRUE(Cached.m_Intermediate);
	EXPECT_FALSE(Cached.m_CreateResolve);
	EXPECT_TRUE(Cached.ChangesFramebuffers());
	EXPECT_FALSE(Cached.ChangesTexture());

	Window.m_aViewport[2] = 962;
	const TTransfer Resize(Window, 4, TTransfer::SelectMode(Window, 4, Small, false), Scratch, ivec2(Window.m_aViewport[2], Window.m_aViewport[3]));
	EXPECT_TRUE(Resize.m_CreateResolve);
	EXPECT_TRUE(Resize.ChangesTexture());
	Scratch.m_Width = 962;
	Scratch.m_Texture = 0;
	EXPECT_TRUE(TTransfer(Window, 4, TTransfer::SelectMode(Window, 4, Small, false), Scratch, ivec2(Window.m_aViewport[2], Window.m_aViewport[3])).m_CreateResolve);
}

TEST(OpenGLCaptureTransfer, OnlyMultisampledEsCopiesRequireIdenticalAbsoluteCoordinates)
{
	const STarget Full{3, 7, 320, 180}, Small{4, 8, 160, 90};
	opengl_render_target::SWindowState Window{0, 0, {0, 0, 320, 180}};
	EXPECT_EQ(TTransfer::SelectMode(Window, 4, Full, true), EResolve::DIRECT);
	EXPECT_EQ(TTransfer::SelectMode(Window, 4, Small, true), EResolve::ABSOLUTE);
	EXPECT_EQ(TTransfer::SelectMode(Window, 0, Small, true), EResolve::PACKED);
	EXPECT_EQ(TTransfer::SelectMode(Window, 4, Small, false), EResolve::PACKED);
	Window.m_aViewport[0] = 23;
	const auto Mode = TTransfer::SelectMode(Window, 4, Full, true);
	ASSERT_EQ(Mode, EResolve::ABSOLUTE);
	const TTransfer Shift(Window, 4, Mode, {1, 2, 320, 180}, ivec2(343, 180));
	EXPECT_TRUE(Shift.m_Intermediate);
	EXPECT_TRUE(Shift.m_CreateResolve);
	EXPECT_FALSE(Shift.m_CopyTexture);
	EXPECT_EQ(TTransfer::SelectMode(Window, 0, Full, true), EResolve::DIRECT);
	EXPECT_EQ(TTransfer::SelectMode(Window, 4, Full, false), EResolve::DIRECT);
	Window.m_aViewport = {0, 9, 320, 180};
	EXPECT_EQ(TTransfer::SelectMode(Window, 4, Full, true), EResolve::ABSOLUTE);
}

TEST(OpenGLResolveLayout, MultisampledEsKeepsGapsAndViewportOffsetsUntilTheSecondBlit)
{
	const ivec2 Source(1024, 512), Origin(21, 15);
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.125f, 0.125f, 0.25f, 0.25f}));
	ASSERT_TRUE(Regions.Add({0.75f, 0.625f, 0.875f, 0.75f}));
	for(const auto Size : {Source, ivec2(512, 256)})
	{
		const SBackdropCapture Plan(Regions, Source, Size);
		ASSERT_EQ(Plan.m_Target.m_Count, 2);
		opengl_render_target::CResolveLayout Layout;
		const auto Required = Layout.PlaceAtSource(Plan, Origin);
		EXPECT_EQ(Required.x, Origin.x + Plan.SourceRect(1).m_X1);
		EXPECT_EQ(Required.y, Origin.y + Plan.SourceRect(1).m_Y1);
		EXPECT_LT(Required.x, Source.x);
		EXPECT_LT(Required.y, Source.y);
		for(int i = 0; i < 2; ++i)
		{
			const auto Rect = Plan.SourceRect(i);
			const auto &Target = Plan.m_Target.m_aRects[i];
			int Copies = 0;
			Layout.Blit(i, Target, [&](const auto &From, const auto &To, bool Linear) {
				++Copies;
				EXPECT_EQ(From.m_X0, Origin.x + Rect.m_X0);
				EXPECT_EQ(From.m_Y0, Origin.y + Rect.m_Y0);
				EXPECT_EQ(From.m_X1, Origin.x + Rect.m_X1);
				EXPECT_EQ(From.m_Y1, Origin.y + Rect.m_Y1);
				EXPECT_EQ(To.m_X0, Target.m_X0);
				EXPECT_EQ(To.m_Y0, Target.m_Y0);
				EXPECT_EQ(To.m_X1, Target.m_X1);
				EXPECT_EQ(To.m_Y1, Target.m_Y1);
				EXPECT_EQ(Linear, Source != Size);
			});
			EXPECT_EQ(Copies, 1);
		}
	}
}

TEST(OpenGLResolveLayout, ShiftedUpscaleClampsBothLeadingEdgesAndPinsTheOppositeEdges)
{
	const ivec2 Source(80, 60), Target(320, 120), Origin(9, 15);
	const SBackdropCapture Plan({}, Source, Target);
	opengl_render_target::CResolveLayout Layout;
	const auto Required = Layout.PlaceAtSource(Plan, Origin);
	ASSERT_EQ(Required, ivec2(89, 75));
	using TBudget = opengl_render_target::CResolveBudget;
	EXPECT_TRUE(TBudget::Fits({2, 3, 89, 75}, Required, Source, Target));
	EXPECT_FALSE(TBudget::Fits({2, 3, 90, 75}, Required, Source, Target));
	EXPECT_FALSE(TBudget::Fits({2, 3, 89, 76}, Required, Source, Target));
	// 横向四倍放大时前两列需要钳位，纵向两倍时只有首行需要钳位。
	struct SBlit
	{
		SBackdropCapture::SRect m_From, m_To;
		bool m_Linear;
	};
	std::vector<SBlit> vCopies;
	Layout.Blit(0, Plan.m_Target.m_aRects[0], [&](const auto &From, const auto &To, bool Linear) {
		vCopies.push_back({From, To, Linear});
	});
	ASSERT_EQ(vCopies.size(), 5u);
	EXPECT_TRUE(vCopies[0].m_Linear);
	for(int i = 1; i <= 2; ++i)
	{
		EXPECT_EQ(vCopies[i].m_From.m_X0, 9);
		EXPECT_EQ(vCopies[i].m_From.m_X1, 10);
		EXPECT_EQ(vCopies[i].m_To.m_X0, i - 1);
		EXPECT_EQ(vCopies[i].m_To.m_X1, i);
		EXPECT_TRUE(vCopies[i].m_Linear);
	}
	EXPECT_EQ(vCopies[3].m_From.m_Y0, 15);
	EXPECT_EQ(vCopies[3].m_From.m_Y1, 16);
	EXPECT_EQ(vCopies[3].m_To.m_Y1, 1);
	EXPECT_FALSE(vCopies[4].m_Linear);
	EXPECT_EQ(vCopies[4].m_To.m_X1, 2);
	EXPECT_EQ(vCopies[4].m_To.m_Y1, 1);
}

TEST(OpenGLCaptureTransfer, RejectsInvalidAbsoluteExtentsBeforeAddingTheOrigin)
{
	const ivec2 Source(320, 180);
	EXPECT_TRUE(TTransfer::ValidViewport(ivec2(17, 8), Source));
	EXPECT_TRUE(TTransfer::ValidViewport(ivec2(-3, 0), Source));
	EXPECT_FALSE(TTransfer::ValidViewport(ivec2(-320, 0), Source));
	EXPECT_FALSE(TTransfer::ValidViewport(ivec2(10, std::numeric_limits<int>::max()), Source));
}

TEST(OpenGLResolveLayout, OppositeCornersOnlyReserveTheirUsedRowsAndColumns)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.f, 0.f, 0.125f, 0.125f}));
	ASSERT_TRUE(Regions.Add({0.875f, 0.875f, 1.f, 1.f}));
	const SBackdropCapture Plan(Regions, ivec2(1024, 1024), ivec2(512, 512));
	ASSERT_EQ(Plan.m_Target.m_Count, 2);
	opengl_render_target::CResolveLayout Layout;
	// 两个角落各需 64 个目标像素和一层双线性边带。两倍解析后每轴只占 260。
	EXPECT_EQ(Layout.Pack(Plan), ivec2(260, 260));
	EXPECT_EQ(Layout.Rect(0).m_X0, 0);
	EXPECT_EQ(Layout.Rect(0).m_Y0, 0);
	EXPECT_EQ(Layout.Rect(0).m_X1, 130);
	EXPECT_EQ(Layout.Rect(0).m_Y1, 130);
	EXPECT_EQ(Layout.Rect(1).m_X0, 130);
	EXPECT_EQ(Layout.Rect(1).m_Y0, 130);
	EXPECT_EQ(Layout.Rect(1).m_X1, 260);
	EXPECT_EQ(Layout.Rect(1).m_Y1, 260);
}

TEST(OpenGLResolveLayout, MixedAxesPreserveEveryBlitExtentAndNeverOverlap)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.f, 0.f, 0.125f, 0.125f}));
	ASSERT_TRUE(Regions.Add({0.0625f, 0.875f, 0.25f, 1.f}));
	ASSERT_TRUE(Regions.Add({0.75f, 0.25f, 0.875f, 0.375f}));
	const SBackdropCapture Plan(Regions, ivec2(192, 256), ivec2(128, 128));
	ASSERT_EQ(Plan.m_Target.m_Count, 3);
	opengl_render_target::CResolveLayout Layout;
	const ivec2 Size = Layout.Pack(Plan);
	EXPECT_LT(Size.x, 192);
	EXPECT_LT(Size.y, 256);
	for(int i = 0; i < Plan.m_Target.m_Count; ++i)
	{
		const auto &Rect = Layout.Rect(i);
		const auto From = Plan.SourceRect(i);
		EXPECT_GE(Rect.m_X0, 0);
		EXPECT_GE(Rect.m_Y0, 0);
		EXPECT_LE(Rect.m_X1, Size.x);
		EXPECT_LE(Rect.m_Y1, Size.y);
		EXPECT_EQ(Rect.m_X1 - Rect.m_X0, From.m_X1 - From.m_X0);
		EXPECT_EQ(Rect.m_Y1 - Rect.m_Y0, From.m_Y1 - From.m_Y0);
		for(int j = 0; j < i; ++j)
		{
			const auto &Other = Layout.Rect(j);
			EXPECT_TRUE(Other.m_X0 >= Rect.m_X1 || Other.m_X1 <= Rect.m_X0 || Other.m_Y0 >= Rect.m_Y1 || Other.m_Y1 <= Rect.m_Y0);
		}
	}
}

TEST(OpenGLResolveLayout, UpscaledAxisKeepsTextureEdgeClamp)
{
	const ivec2 Source(320, 900), Destination(640, 600);
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.125f, 0.25f, 0.25f, 0.5f}));
	const SBackdropCapture Plan(Regions, Source, Destination);
	opengl_render_target::CResolveLayout Layout;
	const ivec2 Required = Layout.Pack(Plan);
	EXPECT_EQ(Required, ivec2(320, 231));
	EXPECT_EQ(Layout.Rect(0).m_X0, 0);
	EXPECT_EQ(Layout.Rect(0).m_Y0, 0);
	using TBudget = opengl_render_target::CResolveBudget;
	EXPECT_TRUE(TBudget::Fits({5, 6, 320, 256}, Required, Source, Destination));
	EXPECT_FALSE(TBudget::Fits({5, 6, 321, 256}, Required, Source, Destination));
	EXPECT_FALSE(TBudget::Fits({5, 6, 320, 230}, Required, Source, Destination));
	EXPECT_FALSE(TBudget::Fits({5, 0, 320, 256}, Required, Source, Destination));
}

TEST(OpenGLResolveBudget, ExpandsWithRoomForAnimationAndKeepsTheLastPeak)
{
	using TBudget = opengl_render_target::CResolveBudget;
	const ivec2 Source(1920, 1080), Small(160, 250);
	TBudget Budget;
	EXPECT_EQ(Budget.Select(1, {}, Small, Source), Small);
	const auto Expanded = Budget.Select(2, {4, 5, Small.x, Small.y}, ivec2(161, 250), Source);
	EXPECT_GT(Expanded.x, 161);
	EXPECT_LE(Expanded.x, Source.x);
	EXPECT_EQ(Expanded.y, 250);
	EXPECT_EQ(Budget.Select(3, {4, 5, Expanded.x, Expanded.y}, ivec2(162, 250), Source), Expanded);

	const uint64_t Window = TBudget::KEEP_FRAMES;
	const STarget Full{7, 8, Source.x, Source.y};
	ASSERT_EQ(Budget.Select(4, {}, Source, Source), Source);
	EXPECT_EQ(Budget.Select(4 + Window, Full, Small, Source), Source);
	EXPECT_EQ(Budget.Select(4 + 2 * Window, Full, Small, Source), Small);
	EXPECT_FALSE(Budget.Idle(4 + 3 * Window));
	EXPECT_TRUE(Budget.Idle(5 + 3 * Window));
}

TEST(OpenGLResolveBudget, FailedShrinkKeepsUsableStorageAndFailedGrowthRetriesWithoutSlack)
{
	using TBudget = opengl_render_target::CResolveBudget;
	using EChange = TBudget::EChange;
	const ivec2 Source(1920, 1080), Destination(960, 540);
	const ivec2 Small(160, 250), Larger(256, 320);
	int Attempts = 0;
	const auto TryAllocate = [&](ivec2 Size) {
		++Attempts;
		return Size == Small;
	};
	EXPECT_EQ(TBudget::Replace({3, 4, 512, 512}, Small, Larger, Source, Destination, TryAllocate), EChange::REUSED);
	EXPECT_EQ(Attempts, 1);
	EXPECT_EQ(TBudget::Replace({3, 4, 120, 140}, Small, Larger, Source, Destination, TryAllocate), EChange::CREATED);
	EXPECT_EQ(Attempts, 3);
	EXPECT_EQ(TBudget::Replace({}, Larger, Larger, Source, Destination, TryAllocate), EChange::UNAVAILABLE);
	EXPECT_EQ(Attempts, 4);
}

TEST(OpenGLOffscreenState, CaptureAndFiltersShareTheOriginalWindowUntilTheLastPass)
{
	opengl_render_target::COffscreenState State;
	const opengl_render_target::SWindowState Window{12, 23, {4, 7, 1280, 720}};
	State.Begin([&] { return Window; });
	int Queries = 0;
	for(int i = 0; i < 8; ++i)
		State.Begin([&] {
			++Queries;
			return opengl_render_target::SWindowState{};
		});

	int Restores = 0;
	const auto Restore = [&](const opengl_render_target::SWindowState &Saved) {
		++Restores;
		EXPECT_EQ(Saved.m_ReadFramebuffer, 12);
		EXPECT_EQ(Saved.m_DrawFramebuffer, 23);
		EXPECT_EQ(Saved.m_aViewport, Window.m_aViewport);
	};
	const auto UnexpectedClear = [](const std::array<float, 4> &) { ADD_FAILURE() << "untouched clear color"; };
	State.End(Restore, UnexpectedClear);
	State.End(Restore, UnexpectedClear);
	EXPECT_EQ(Queries, 0);
	EXPECT_EQ(Restores, 1);
}

TEST(OpenGLOffscreenState, ARealClearSavesColorOnlyOnceAndReleasesTheSnapshot)
{
	opengl_render_target::COffscreenState State;
	int Queries = 0, Restores = 0;
	for(int Frame = 0; Frame < 2; ++Frame)
	{
		const std::array<float, 4> Color{0.1f, 0.2f, 0.3f, static_cast<float>(Frame)};
		State.Begin([&] { return opengl_render_target::SWindowState{Frame, Frame, {0, 0, 32, 16}}; });
		for(int i = 0; i < 3; ++i)
		{
			State.BeforeClear([&](float *pDestination) {
				++Queries;
				for(size_t Channel = 0; Channel < Color.size(); ++Channel)
					pDestination[Channel] = Color[Channel];
			});
		}
		State.End(
			[&](const auto &Saved) { EXPECT_EQ(Saved.m_DrawFramebuffer, Frame); },
			[&](const auto &Saved) {
				++Restores;
				EXPECT_EQ(Saved, Color);
			});
	}
	EXPECT_EQ(Queries, 2);
	EXPECT_EQ(Restores, 2);
}

TEST(OpenGLRenderTargetResolve, ResolveClearsTheLastDrawScissorBeforeCopyingTheFullTarget)
{
	const STarget Target{5, 7, 32, 16, 23, 24, 4};
	bool ClipEnabled = true;
	bool ClipAtBlit = true;
	int Blits = 0;
	std::array<TWGLuint, 2> aFramebuffers{};
	std::array<int, 2> aSize{};
	opengl_render_target::ResolveMultisample(
		Target, ClipEnabled, [&] { ClipEnabled = false; },
		[&](TWGLuint ReadFramebuffer, TWGLuint DrawFramebuffer, int Width, int Height) {
			++Blits;
			ClipAtBlit = ClipEnabled;
			aFramebuffers = {ReadFramebuffer, DrawFramebuffer};
			aSize = {Width, Height};
		});
	EXPECT_EQ(Blits, 1);
	EXPECT_FALSE(ClipAtBlit);
	EXPECT_EQ(aFramebuffers, (std::array<TWGLuint, 2>{Target.m_MultisampleFramebuffer, Target.m_Framebuffer}));
	EXPECT_EQ(aSize, (std::array<int, 2>{Target.m_Width, Target.m_Height}));
}

TEST(OpenGLRenderTargetResolve, SingleSampleFallbackDoesNotChangeScissorOrCopy)
{
	bool ScissorChanged = false;
	bool Blitted = false;
	opengl_render_target::ResolveMultisample(
		OLD, true, [&] { ScissorChanged = true; },
		[&](TWGLuint, TWGLuint, int, int) { Blitted = true; });
	EXPECT_FALSE(ScissorChanged);
	EXPECT_FALSE(Blitted);
}

namespace
{
	class CDepthOperations : public COperations
	{
	public:
		bool m_FailDepthRenderbuffer = false;
		int m_DepthRenderbufferCreates = 0;
		int m_DepthDeletesCount = 0;
		std::array<TWGLuint, 8> m_aDeletedRenderbuffers{};

		TWGLuint CreateDepthRenderbuffer(int Width, int Height) noexcept override
		{
			if(m_FailDepthRenderbuffer)
				return 0;
			++m_DepthRenderbufferCreates;
			const TWGLuint Id = 30u + static_cast<TWGLuint>(m_DepthRenderbufferCreates);
			m_Bindings.m_Renderbuffer = Id;
			return Id;
		}

		void DeleteRenderbuffer(TWGLuint Id) noexcept override
		{
			if(m_DepthDeletesCount < static_cast<int>(m_aDeletedRenderbuffers.size()))
				m_aDeletedRenderbuffers[m_DepthDeletesCount++] = Id;
			COperations::DeleteRenderbuffer(Id);
		}

		bool CreateMultisample(STarget &Target, int Samples) noexcept override
		{
			const bool Ok = COperations::CreateMultisample(Target, Samples);
			if(Target.m_HasDepth && Target.m_MultisampleFramebuffer != 0)
				Target.m_MultisampleDepthRenderbuffer = 30u + static_cast<TWGLuint>(++m_DepthRenderbufferCreates);
			return Ok;
		}
	};
} // namespace

TEST(OpenGLRenderTargetDepthCreate, AttachesDepthRenderbufferAndReplacesPreviousDepthAttachment)
{
	std::vector<STarget> vTargets = {OLD};
	CDepthOperations Ops;

	ASSERT_TRUE(opengl_render_target::Create(vTargets, 0, 64, 48, Ops, 1, true));
	EXPECT_TRUE(vTargets[0].m_HasDepth);
	EXPECT_EQ(vTargets[0].m_DepthRenderbuffer, 31u);
	EXPECT_EQ(vTargets[0].m_MultisampleDepthRenderbuffer, 0u);
	EXPECT_EQ(Ops.m_DepthRenderbufferCreates, 1);

	// 当调用前绑定着旧深度 renderbuffer 时，替换后应重映射并释放旧对象。
	Ops.m_Bindings.m_Renderbuffer = 31u;
	ASSERT_TRUE(opengl_render_target::Create(vTargets, 0, 128, 96, Ops, 1, true));
	EXPECT_EQ(vTargets[0].m_DepthRenderbuffer, 32u);
	EXPECT_EQ(Ops.m_Bindings.m_Renderbuffer, 32u);
	ASSERT_EQ(Ops.m_RenderbufferDeletes, 1);
	EXPECT_EQ(Ops.m_LastDeletedRenderbuffer, 31u);
}

TEST(OpenGLRenderTargetDepthCreate, RollsBackCandidateTextureAndDepthOnFailure)
{
	std::vector<STarget> vTargets = {OLD};
	CDepthOperations Ops;
	Ops.m_FailDepthRenderbuffer = true;
	EXPECT_FALSE(opengl_render_target::Create(vTargets, 0, 64, 48, Ops, 1, true));
	EXPECT_EQ(vTargets[0].m_Framebuffer, OLD.m_Framebuffer);
	EXPECT_FALSE(vTargets[0].m_HasDepth);
	EXPECT_EQ(Ops.m_TextureDeletes, 1);
	EXPECT_EQ(Ops.m_FramebufferDeletes, 1);

	CDepthOperations IncompleteOps;
	IncompleteOps.m_Complete = false;
	EXPECT_FALSE(opengl_render_target::Create(vTargets, 0, 64, 48, IncompleteOps, 1, true));
	EXPECT_EQ(IncompleteOps.m_RenderbufferDeletes, 1);
	EXPECT_EQ(IncompleteOps.m_LastDeletedRenderbuffer, 31u);
	EXPECT_EQ(IncompleteOps.m_TextureDeletes, 1);
	EXPECT_EQ(IncompleteOps.m_FramebufferDeletes, 1);
}

TEST(OpenGLRenderTargetDepthCreate, MultisampleDepthFallbackReleasesMultisampleDepthAndKeepsSingleSampleDepth)
{
	std::vector<STarget> vTargets = {OLD};
	CDepthOperations Ops;
	Ops.m_MultisampleComplete = false;

	ASSERT_TRUE(opengl_render_target::Create(vTargets, 0, 64, 48, Ops, 4, true));
	EXPECT_EQ(vTargets[0].m_SampleCount, 1);
	EXPECT_TRUE(vTargets[0].m_HasDepth);
	EXPECT_EQ(vTargets[0].m_DepthRenderbuffer, 31u);
	EXPECT_EQ(vTargets[0].m_MultisampleFramebuffer, 0u);
	EXPECT_EQ(vTargets[0].m_MultisampleRenderbuffer, 0u);
	EXPECT_EQ(vTargets[0].m_MultisampleDepthRenderbuffer, 0u);
	// 24 (multisample color) 与 32 (multisample depth) 均应被释放。
	EXPECT_EQ(Ops.m_RenderbufferDeletes, 2);
	EXPECT_EQ(Ops.m_LastDeletedRenderbuffer, 32u);
}
