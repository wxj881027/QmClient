#include <base/borrowed_allocator.h>

#include <engine/client/backend/opengl/render_target_create.h>

#include <gtest/gtest.h>
#include <test/support/tracked_allocation_resource.h>

#include <array>
#include <limits>
#include <vector>

namespace
{
	using STarget = opengl_render_target::STarget;
	using SBindings = opengl_render_target::SBindings;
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
