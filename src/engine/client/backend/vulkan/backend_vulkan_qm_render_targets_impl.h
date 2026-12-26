#ifndef ENGINE_CLIENT_BACKEND_VULKAN_BACKEND_VULKAN_QM_RENDER_TARGETS_IMPL_H
#define ENGINE_CLIENT_BACKEND_VULKAN_BACKEND_VULKAN_QM_RENDER_TARGETS_IMPL_H

// 仅由 backend_vulkan.cpp 在后端类定义后包含，共用其私有 GPU 资源与命令状态。

inline VkFormat CCommandProcessorFragment_Vulkan::RenderTargetReadbackFormat() const
{
	return VK_FORMAT_R8G8B8A8_UNORM;
}

inline bool CCommandProcessorFragment_Vulkan::CreateRenderTargetDescriptorSet(SRenderTarget &Target, size_t DescrIndex)
{
	auto &DescrSet = Target.m_aVKStandardTexturedDescrSets[DescrIndex];
	VkDescriptorSetAllocateInfo DesAllocInfo{};
	DesAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	if(!GetDescriptorPoolForAlloc(DesAllocInfo.descriptorPool, m_StandardTextureDescrPool, &DescrSet, 1, &m_FrameProfileStats))
		return false;
	DesAllocInfo.descriptorSetCount = 1;
	DesAllocInfo.pSetLayouts = &m_StandardTexturedDescriptorSetLayout;
	if(vkAllocateDescriptorSets(m_VKDevice, &DesAllocInfo, &DescrSet.m_Descriptor) != VK_SUCCESS)
	{
		FreeDescriptorSetFromPool(DescrSet);
		return false;
	}
	m_FrameProfileStats.m_DescriptorAllocations++;

	VkDescriptorImageInfo ImageInfo{};
	ImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	ImageInfo.imageView = Target.m_ImageView;
	ImageInfo.sampler = m_aSamplers[SUPPORTED_SAMPLER_TYPE_CLAMP_TO_EDGE];

	VkWriteDescriptorSet DescriptorWrite{};
	DescriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	DescriptorWrite.dstSet = DescrSet.m_Descriptor;
	DescriptorWrite.dstBinding = 0;
	DescriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	DescriptorWrite.descriptorCount = 1;
	DescriptorWrite.pImageInfo = &ImageInfo;
	vkUpdateDescriptorSets(m_VKDevice, 1, &DescriptorWrite, 0, nullptr);
	return true;
}

inline void CCommandProcessorFragment_Vulkan::DestroyRenderTarget(SRenderTarget &Target)
{
	for(auto &DescrSet : Target.m_aVKStandardTexturedDescrSets)
	{
		FreeDescriptorSetFromPool(DescrSet);
		DescrSet = {};
	}
	if(Target.m_Framebuffer != VK_NULL_HANDLE)
		vkDestroyFramebuffer(m_VKDevice, Target.m_Framebuffer, nullptr);
	if(Target.m_DepthImageView != VK_NULL_HANDLE)
		vkDestroyImageView(m_VKDevice, Target.m_DepthImageView, nullptr);
	if(Target.m_DepthImage != VK_NULL_HANDLE)
	{
		FreeImageMemBlock(Target.m_DepthImageMem);
		vkDestroyImage(m_VKDevice, Target.m_DepthImage, nullptr);
	}
	if(Target.m_AttachmentImageView != VK_NULL_HANDLE)
		vkDestroyImageView(m_VKDevice, Target.m_AttachmentImageView, nullptr);
	if(Target.m_ImageView != VK_NULL_HANDLE)
		vkDestroyImageView(m_VKDevice, Target.m_ImageView, nullptr);
	if(Target.m_ResolveImage != VK_NULL_HANDLE)
	{
		FreeImageMemBlock(Target.m_ResolveImageMem);
		vkDestroyImage(m_VKDevice, Target.m_ResolveImage, nullptr);
	}
	if(Target.m_Image != VK_NULL_HANDLE)
	{
		FreeImageMemBlock(Target.m_ImageMem);
		vkDestroyImage(m_VKDevice, Target.m_Image, nullptr);
	}
	Target = {};
}

inline VkFormat CCommandProcessorFragment_Vulkan::SelectDepthFormat() const
{
	if(m_VKGPU == VK_NULL_HANDLE)
		return VK_FORMAT_UNDEFINED;
	static constexpr std::array<VkFormat, 3> saCandidates = {
		VK_FORMAT_D32_SFLOAT,
		VK_FORMAT_D24_UNORM_S8_UINT,
		VK_FORMAT_D16_UNORM,
	};
	for(const VkFormat Candidate : saCandidates)
	{
		VkFormatProperties Props{};
		vkGetPhysicalDeviceFormatProperties(m_VKGPU, Candidate, &Props);
		if((Props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0)
			return Candidate;
	}
	return VK_FORMAT_UNDEFINED;
}

inline bool CCommandProcessorFragment_Vulkan::SupportsRenderTargetDepth() const
{
	return m_VKDepthFormat != VK_FORMAT_UNDEFINED && m_VKRenderTargetDepthRenderPass != VK_NULL_HANDLE;
}

inline bool CCommandProcessorFragment_Vulkan::CreateRenderTargetDepthRenderPass(VkRenderPass &RenderPass, bool Multisampled, VkFormat ColorFormat, VkFormat DepthFormat)
{
	if(DepthFormat == VK_FORMAT_UNDEFINED)
		return false;

	const VkSampleCountFlagBits ColorSamples = Multisampled ? GetSampleCount() : VK_SAMPLE_COUNT_1_BIT;
	std::array<VkAttachmentDescription, 3> aAttachments{};
	uint32_t AttachmentCount = 0;

	VkAttachmentReference ColorRef{};
	VkAttachmentReference ResolveRef{};
	VkAttachmentReference DepthRef{};

	if(Multisampled)
	{
		aAttachments[0].format = ColorFormat;
		aAttachments[0].samples = ColorSamples;
		aAttachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		aAttachments[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		aAttachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		aAttachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		aAttachments[1].format = ColorFormat;
		aAttachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
		aAttachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		aAttachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		aAttachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		aAttachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		aAttachments[1].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		aAttachments[2].format = DepthFormat;
		aAttachments[2].samples = ColorSamples;
		aAttachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		aAttachments[2].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		aAttachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[2].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		aAttachments[2].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		AttachmentCount = 3;
		ColorRef = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		ResolveRef = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		DepthRef = {2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
	}
	else
	{
		aAttachments[0].format = ColorFormat;
		aAttachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
		aAttachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		aAttachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		aAttachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		aAttachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		aAttachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		aAttachments[1].format = DepthFormat;
		aAttachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
		aAttachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		aAttachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		aAttachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		aAttachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		aAttachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		AttachmentCount = 2;
		ColorRef = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		DepthRef = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
	}

	VkSubpassDescription Subpass{};
	Subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	Subpass.colorAttachmentCount = 1;
	Subpass.pColorAttachments = &ColorRef;
	Subpass.pResolveAttachments = Multisampled ? &ResolveRef : nullptr;
	Subpass.pDepthStencilAttachment = &DepthRef;

	std::array<VkSubpassDependency, 2> aDependencies{};
	aDependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	aDependencies[0].dstSubpass = 0;
	aDependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	aDependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	aDependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	aDependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

	aDependencies[1].srcSubpass = 0;
	aDependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	aDependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	aDependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	aDependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	aDependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

	VkRenderPassCreateInfo CreateInfo{};
	CreateInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	CreateInfo.attachmentCount = AttachmentCount;
	CreateInfo.pAttachments = aAttachments.data();
	CreateInfo.subpassCount = 1;
	CreateInfo.pSubpasses = &Subpass;
	CreateInfo.dependencyCount = 2;
	CreateInfo.pDependencies = aDependencies.data();
	return vkCreateRenderPass(m_VKDevice, &CreateInfo, nullptr, &RenderPass) == VK_SUCCESS;
}

inline bool CCommandProcessorFragment_Vulkan::SupportsRenderTargetReadback() const
{
	return m_VKRenderTargetRenderPass != VK_NULL_HANDLE;
}

inline bool CCommandProcessorFragment_Vulkan::SupportsRenderTargetGaussianBlur() const
{
	return SupportsRenderTargetReadback() && m_GaussianBlurPipelineValid;
}

inline bool CCommandProcessorFragment_Vulkan::SupportsBackbufferCapture() const
{
	// 多采样绘制在交换链通道结束时 resolve，捕获读取的是单采样交换链图像。
	// 背板仅作为 blit 源，sRGB 格式也可由下方的格式能力检查准入。
	const bool CompatibleFormat = m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_UNORM || m_VKSurfFormat.format == VK_FORMAT_R8G8B8A8_UNORM ||
				      m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_SRGB || m_VKSurfFormat.format == VK_FORMAT_R8G8B8A8_SRGB;
	return SupportsRenderTargetReadback() && CompatibleFormat && m_OptimalSwapChainImageBlitting && m_OptimalRGBAImageBlitting;
}

inline const char *CCommandProcessorFragment_Vulkan::RenderTargetReadbackSupportReason() const
{
	if(m_VKRenderTargetRenderPass == VK_NULL_HANDLE)
		return "vulkan_render_target_pass_missing";
	return "supported";
}

inline VkRenderPassBeginInfo CCommandProcessorFragment_Vulkan::SwapPassBeginInfo(bool Load, bool Store) const
{
	VkRenderPassBeginInfo Info{};
	Info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	Info.renderPass = Store ? (Load ? m_VKRenderPassLoad : m_VKRenderPass) : (Load ? m_VKRenderPassLoadDiscard : m_VKRenderPassDiscard);
	Info.framebuffer = m_vFramebufferList[m_CurImageIndex];
	Info.renderArea.extent = m_VKSwapImgAndViewportExtent.m_SwapImageViewport;
	Info.clearValueCount = Load ? 0 : 1;
	Info.pClearValues = &m_SwapPassClearColor;
	return Info;
}

inline void CCommandProcessorFragment_Vulkan::BeginSwapRenderPass(VkRenderPass RenderPass)
{
	// 单线程且无多重采样时，可直接在主缓冲绘制。其余情况等到捕获或帧尾再决定附件的存储规则。
	bool Inline = m_ThreadCount == 1 && !HasMultiSampling() && !m_Headless;
#if defined(QMCLIENT_TRACY_ENABLED)
	Inline = Inline && m_pTracyVkCtx == nullptr;
#endif
	m_SwapPassPlan.Begin(RenderPass == m_VKRenderPassLoad, Inline);
	m_SwapPassClearColor = {{{m_aClearColor[0], m_aClearColor[1], m_aClearColor[2], m_aClearColor[3]}}};
	m_SwapRenderPassActive = true;
	ResetDrawCommandState(0);
}

inline bool CCommandProcessorFragment_Vulkan::FlushSwapRenderPass(bool PreserveMultisampling)
{
	if(m_SwapPassPlan.EndInline())
	{
		vkCmdEndRenderPass(GetMainGraphicCommandBuffer());
		return true;
	}
	bool HasDraws = m_SwapDrawCommandBuffer != VK_NULL_HANDLE;
	for(size_t ThreadIndex = 1; ThreadIndex < m_vvUsedThreadDrawCommandBuffer.size(); ++ThreadIndex)
		HasDraws |= m_vvUsedThreadDrawCommandBuffer[ThreadIndex][m_CurImageIndex];
	return m_SwapPassPlan.Flush(HasDraws, PreserveMultisampling, [&](bool Load, bool Store) {
		auto &CommandBuffer = GetMainGraphicCommandBuffer();
		const auto Info = SwapPassBeginInfo(Load, Store);
		QM_TRACY_GPU_ZONE(_qm_gpu_swap_pass, m_pTracyVkCtx, CommandBuffer, "GpuSwapPass");
		vkCmdBeginRenderPass(CommandBuffer, &Info, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
		if(!ExecutePendingRenderThreadCommandBuffers(CommandBuffer))
			return false;
		vkCmdEndRenderPass(CommandBuffer);
		return true;
	});
}

inline bool CCommandProcessorFragment_Vulkan::EndSwapRenderPassForExternalWork()
{
	FinishRenderThreads();
	if(m_HasError || !FlushSwapRenderPass(true))
		return false;
	m_SwapRenderPassActive = false;
	m_ForceSingleThreadedRender = true;
	ResetDrawCommandState(0);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::SubmitCurrentCommandsAndRestartSwapPass()
{
	if(!EndSwapRenderPassForExternalWork())
		return false;
	UploadNonFlushedBuffers<true>();
	if(m_HasError)
		return false;
	auto &CommandBuffer = GetMainGraphicCommandBuffer();
	if(!CheckVulkanResult(vkEndCommandBuffer(CommandBuffer), GFX_ERROR_TYPE_RENDER_RECORDING, "vkEndCommandBuffer (intermediate frame) failed."))
		return false;

	VkSubmitInfo SubmitInfo{};
	SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	SubmitInfo.commandBufferCount = 1;
	SubmitInfo.pCommandBuffers = &CommandBuffer;
	std::array<VkCommandBuffer, 2> aCommandBuffers = {};
	if(m_vUsedMemoryCommandBuffer[m_CurImageIndex])
	{
		auto &MemoryCommandBuffer = m_vMemoryCommandBuffers[m_CurImageIndex];
		if(!CheckVulkanResult(vkEndCommandBuffer(MemoryCommandBuffer), GFX_ERROR_TYPE_RENDER_RECORDING, "vkEndCommandBuffer (intermediate memory) failed."))
			return false;
		aCommandBuffers[0] = MemoryCommandBuffer;
		aCommandBuffers[1] = CommandBuffer;
		SubmitInfo.commandBufferCount = 2;
		SubmitInfo.pCommandBuffers = aCommandBuffers.data();
		m_vUsedMemoryCommandBuffer[m_CurImageIndex] = false;
	}
	std::array<VkSemaphore, 1> aWaitSemaphores = {m_AcquireImageSemaphore};
	std::array<VkPipelineStageFlags, 1> aWaitStages = {(VkPipelineStageFlags)VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
	if(!m_AcquireSemaphoreConsumed)
	{
		SubmitInfo.waitSemaphoreCount = aWaitSemaphores.size();
		SubmitInfo.pWaitSemaphores = aWaitSemaphores.data();
		SubmitInfo.pWaitDstStageMask = aWaitStages.data();
		m_AcquireSemaphoreConsumed = true;
	}
	VkFence SubmitFence = m_vQueueSubmitFences[m_CurImageIndex];
	VkResult ResetSubmitFenceResult = vkResetFences(m_VKDevice, 1, &SubmitFence);
	if(ResetSubmitFenceResult != VK_SUCCESS)
	{
		const char *pCritErrorMsg = CheckVulkanCriticalError(ResetSubmitFenceResult);
		if(pCritErrorMsg != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Resetting intermediate graphics queue submit fence failed.", pCritErrorMsg);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Resetting intermediate graphics queue submit fence failed.");
		return false;
	}
	VkResult QueueSubmitRes = QueueSubmit(m_VKGraphicsQueue, 1, &SubmitInfo, SubmitFence);
	if(QueueSubmitRes != VK_SUCCESS)
	{
		const char *pCritErrorMsg = CheckVulkanCriticalError(QueueSubmitRes);
		if(pCritErrorMsg != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting intermediate graphics queue command buffer failed.", pCritErrorMsg);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting intermediate graphics queue command buffer failed.");
		return false;
	}
	VkResult WaitSubmitFenceResult = WaitForFences(1, &SubmitFence, VK_TRUE, std::numeric_limits<uint64_t>::max());
	if(WaitSubmitFenceResult != VK_SUCCESS)
	{
		const char *pCritErrorMsg = CheckVulkanCriticalError(WaitSubmitFenceResult);
		if(pCritErrorMsg != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Waiting for intermediate graphics queue submit fence failed.", pCritErrorMsg);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Waiting for intermediate graphics queue submit fence failed.");
		return false;
	}

	if(!CheckVulkanResult(vkResetCommandBuffer(CommandBuffer, VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT), GFX_ERROR_TYPE_RENDER_RECORDING, "vkResetCommandBuffer (intermediate frame) failed."))
		return false;
	VkCommandBufferBeginInfo BeginInfo{};
	BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if(!CheckVulkanResult(vkBeginCommandBuffer(CommandBuffer, &BeginInfo), GFX_ERROR_TYPE_RENDER_RECORDING, "vkBeginCommandBuffer (intermediate frame) failed."))
		return false;
	// 新的交换链段统一清空绑定缓存，不能沿用已重置命令缓冲中的绑定。
	BeginSwapRenderPass(m_VKRenderPassLoad);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_Create(const CCommandBuffer::SCommand_RenderTarget_Create *pCommand)
{
	if(pCommand->m_TargetId < 0 || pCommand->m_Width <= 0 || pCommand->m_Height <= 0 || m_VKRenderTargetRenderPass == VK_NULL_HANDLE)
		return true;
	const size_t TargetId = (size_t)pCommand->m_TargetId;
	while(TargetId >= m_vRenderTargets.size())
		m_vRenderTargets.resize((m_vRenderTargets.size() * 2) + 1);

	SRenderTarget &Target = m_vRenderTargets[TargetId];
	DestroyRenderTarget(Target);
	Target.m_Width = pCommand->m_Width;
	Target.m_Height = pCommand->m_Height;

	const bool WithDepth = pCommand->m_WithDepth && SupportsRenderTargetDepth();
	const VkImageAspectFlags DepthAspectMask = m_VKDepthFormat == VK_FORMAT_D24_UNORM_S8_UINT ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_DEPTH_BIT;
	const bool Multisampled = pCommand->m_SampleCount > 1 && GetSampleCount() != VK_SAMPLE_COUNT_1_BIT && (WithDepth ? (m_VKRenderTargetDepthMsaaRenderPass != VK_NULL_HANDLE) : (m_VKRenderTargetMsaaRenderPass != VK_NULL_HANDLE));
	Target.m_HasDepth = WithDepth;
	if(Multisampled)
	{
		// 背景层复用交换链的附件格式与子通道结构，因此可以直接使用为交换链
		// render pass 创建的普通管线；不能使用只读回读用的 RGBA8 格式。
		Target.m_Format = m_VKSurfFormat.format;
		Target.m_SampleCount = (uint32_t)GetSampleCount();
		if(!CreateImage(Target.m_Width, Target.m_Height, 1, 1, Target.m_Format, VK_IMAGE_TILING_OPTIMAL, Target.m_Image, Target.m_ImageMem, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, GetSampleCount()))
		{
			DestroyRenderTarget(Target);
			return false;
		}
		Target.m_AttachmentImageView = CreateImageView(Target.m_Image, Target.m_Format, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
		if(Target.m_AttachmentImageView == VK_NULL_HANDLE)
		{
			DestroyRenderTarget(Target);
			return false;
		}
		if(!CreateImage(Target.m_Width, Target.m_Height, 1, 1, Target.m_Format, VK_IMAGE_TILING_OPTIMAL, Target.m_ResolveImage, Target.m_ResolveImageMem, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT))
		{
			DestroyRenderTarget(Target);
			return false;
		}
		Target.m_ImageView = CreateImageView(Target.m_ResolveImage, Target.m_Format, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
		if(Target.m_ImageView == VK_NULL_HANDLE)
		{
			DestroyRenderTarget(Target);
			return false;
		}
		if(WithDepth)
		{
			if(!CreateImage(Target.m_Width, Target.m_Height, 1, 1, m_VKDepthFormat, VK_IMAGE_TILING_OPTIMAL, Target.m_DepthImage, Target.m_DepthImageMem, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, GetSampleCount()))
			{
				DestroyRenderTarget(Target);
				return false;
			}
			Target.m_DepthImageView = CreateImageView(Target.m_DepthImage, m_VKDepthFormat, VK_IMAGE_VIEW_TYPE_2D, 1, 1, DepthAspectMask);
			if(Target.m_DepthImageView == VK_NULL_HANDLE)
			{
				DestroyRenderTarget(Target);
				return false;
			}
		}
		std::array<VkImageView, 3> aAttachments = {Target.m_AttachmentImageView, Target.m_ImageView, Target.m_DepthImageView};
		VkFramebufferCreateInfo FramebufferInfo{};
		FramebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		FramebufferInfo.renderPass = WithDepth ? m_VKRenderTargetDepthMsaaRenderPass : m_VKRenderTargetMsaaRenderPass;
		FramebufferInfo.attachmentCount = WithDepth ? 3 : 2;
		FramebufferInfo.pAttachments = aAttachments.data();
		FramebufferInfo.width = Target.m_Width;
		FramebufferInfo.height = Target.m_Height;
		FramebufferInfo.layers = 1;
		if(vkCreateFramebuffer(m_VKDevice, &FramebufferInfo, nullptr, &Target.m_Framebuffer) != VK_SUCCESS)
		{
			DestroyRenderTarget(Target);
			return false;
		}
	}
	else
	{
		Target.m_Format = RenderTargetReadbackFormat();
		Target.m_SampleCount = 1;
		if(!CreateImage(Target.m_Width, Target.m_Height, 1, 1, Target.m_Format, VK_IMAGE_TILING_OPTIMAL, Target.m_Image, Target.m_ImageMem, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT))
		{
			DestroyRenderTarget(Target);
			return false;
		}
		Target.m_ImageView = CreateImageView(Target.m_Image, Target.m_Format, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
		if(Target.m_ImageView == VK_NULL_HANDLE)
		{
			DestroyRenderTarget(Target);
			return false;
		}
		if(WithDepth)
		{
			if(!CreateImage(Target.m_Width, Target.m_Height, 1, 1, m_VKDepthFormat, VK_IMAGE_TILING_OPTIMAL, Target.m_DepthImage, Target.m_DepthImageMem, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SAMPLE_COUNT_1_BIT))
			{
				DestroyRenderTarget(Target);
				return false;
			}
			Target.m_DepthImageView = CreateImageView(Target.m_DepthImage, m_VKDepthFormat, VK_IMAGE_VIEW_TYPE_2D, 1, 1, DepthAspectMask);
			if(Target.m_DepthImageView == VK_NULL_HANDLE)
			{
				DestroyRenderTarget(Target);
				return false;
			}
		}
		std::array<VkImageView, 2> aAttachments = {Target.m_ImageView, Target.m_DepthImageView};
		VkFramebufferCreateInfo FramebufferInfo{};
		FramebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		FramebufferInfo.renderPass = WithDepth ? m_VKRenderTargetDepthRenderPass : m_VKRenderTargetRenderPass;
		FramebufferInfo.attachmentCount = WithDepth ? 2 : 1;
		FramebufferInfo.pAttachments = aAttachments.data();
		FramebufferInfo.width = Target.m_Width;
		FramebufferInfo.height = Target.m_Height;
		FramebufferInfo.layers = 1;
		if(vkCreateFramebuffer(m_VKDevice, &FramebufferInfo, nullptr, &Target.m_Framebuffer) != VK_SUCCESS)
		{
			DestroyRenderTarget(Target);
			return false;
		}
	}
	if(!CreateRenderTargetDescriptorSet(Target, 0) || !CreateRenderTargetDescriptorSet(Target, 1))
	{
		DestroyRenderTarget(Target);
		return false;
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_Destroy(const CCommandBuffer::SCommand_RenderTarget_Destroy *pCommand)
{
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size())
		return true;
	SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(!m_RenderingPaused && m_RenderTargetActive)
	{
		// 渲染目标渲染通道进行中：既不能中途提交当前命令缓冲（会打断渲染通道），
		// 也不能在渲染通道中间结束命令缓冲，延迟到 Cmd_RenderTarget_End 后统一销毁
		if(m_ActiveRenderTargetId == pCommand->m_TargetId)
			return true;
		m_vPendingRenderTargetDestroy.emplace_back(pCommand->m_TargetId, Target.m_Image);
		return true;
	}
	// 获取交换链图像时可能因 surface 丢失直接暂停，先前提交的帧仍可能使用此目标。
	return DestroyQmVulkanRenderTargetAfterUse(m_RenderingPaused, Target.m_Image, [this] { return CheckVulkanResult(DeviceWaitIdle(), GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Waiting for the device before destroying a paused render target failed."); }, [this] { return SubmitCurrentCommandsAndRestartSwapPass(); }, [this, &Target] { DestroyRenderTarget(Target); });
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_TracyGpuMarker(const CCommandBuffer::SCommand_TracyGpuMarker *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
{
#if defined(QMCLIENT_TRACY_ENABLED)
	(void)ExecBuffer;
	if(m_pTracyVkCtx == nullptr || !qm_tracy::Enabled() || pCommand->m_pName == nullptr)
		return true;
	// 命令在多个渲染线程的二级缓冲里执行：区栈必须按线程隔离，标记录进当前执行缓冲。
	static thread_local std::vector<tracy::VkCtxScope *> s_vScopes;
	if(pCommand->m_Begin)
	{
		// 每名称一个静态源位置（Tracy 按指针去重），按字面量指针缓存；
		// 名称指针本身即调用点静态字面量，生命周期与进程一致。
		static thread_local std::unordered_map<const char *, const tracy::SourceLocationData *> s_aLocs;
		auto It = s_aLocs.find(pCommand->m_pName);
		if(It == s_aLocs.end())
		{
			const tracy::SourceLocationData *pLoc = new tracy::SourceLocationData{pCommand->m_pName, "", __FILE__, __LINE__, 0};
			It = s_aLocs.emplace(pCommand->m_pName, pLoc).first;
		}
		VkCommandBuffer *pDrawCommandBuffer = nullptr;
		if(!GetGraphicCommandBuffer(pDrawCommandBuffer, ExecBuffer.m_ThreadIndex) || pDrawCommandBuffer == nullptr)
			return true;
		s_vScopes.push_back(new tracy::VkCtxScope(m_pTracyVkCtx, It->second, *pDrawCommandBuffer, true));
	}
	else if(!s_vScopes.empty())
	{
		delete s_vScopes.back();
		s_vScopes.pop_back();
	}
#else
	(void)pCommand;
	(void)ExecBuffer;
#endif
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_Begin(const CCommandBuffer::SCommand_RenderTarget_Begin *pCommand)
{
	if(m_RenderingPaused)
		return true;
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size() || m_RenderTargetActive)
		return true;
	SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_Framebuffer == VK_NULL_HANDLE)
		return true;
	if(!EndSwapRenderPassForExternalWork())
		return false;
	auto &CommandBuffer = GetMainGraphicCommandBuffer();
	const bool Multisampled = Target.m_SampleCount > 1 && Target.m_ResolveImage != VK_NULL_HANDLE;
	if(Multisampled)
	{
		if(Target.m_MSAALayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && !ImageBarrier(CommandBuffer, Target.m_Image, 0, 1, 0, 1, Target.m_Format, Target.m_MSAALayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL))
			return false;
		Target.m_MSAALayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		if(Target.m_Layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && !ImageBarrier(CommandBuffer, Target.m_ResolveImage, 0, 1, 0, 1, Target.m_Format, Target.m_Layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL))
			return false;
		Target.m_Layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	}
	else
	{
		if(Target.m_Layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && !ImageBarrier(CommandBuffer, Target.m_Image, 0, 1, 0, 1, Target.m_Format, Target.m_Layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL))
			return false;
		Target.m_Layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	}

	VkRenderPassBeginInfo RenderPassInfo{};
	RenderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	RenderPassInfo.renderPass = Multisampled ? (Target.m_HasDepth ? m_VKRenderTargetDepthMsaaRenderPass : m_VKRenderTargetMsaaRenderPass) : (Target.m_HasDepth ? m_VKRenderTargetDepthRenderPass : m_VKRenderTargetRenderPass);
	RenderPassInfo.framebuffer = Target.m_Framebuffer;
	RenderPassInfo.renderArea.offset = {0, 0};
	RenderPassInfo.renderArea.extent = {Target.m_Width, Target.m_Height};
	std::array<VkClearValue, 3> aClearValues{};
	aClearValues[0].color = {{pCommand->m_ClearColor.r, pCommand->m_ClearColor.g, pCommand->m_ClearColor.b, pCommand->m_ClearColor.a}};
	aClearValues[1].color = aClearValues[0].color;
	aClearValues[2].depthStencil = {1.0f, 0};
	if(Target.m_HasDepth && !Multisampled)
		aClearValues[1].depthStencil = {1.0f, 0};
	RenderPassInfo.clearValueCount = Target.m_HasDepth ? (Multisampled ? 3u : 2u) : 1u;
	RenderPassInfo.pClearValues = aClearValues.data();
	vkCmdBeginRenderPass(CommandBuffer, &RenderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
#if defined(QMCLIENT_TRACY_ENABLED)
	// 离屏 RT 区跨 Begin/End 两函数，用成员指针持有（Begin 处创建、End 处析构）。
	if(m_pTracyVkCtx != nullptr && qm_tracy::Enabled() && m_pTracyGpuRtScope == nullptr)
	{
		static constexpr tracy::SourceLocationData s_GpuRtLoc{"GpuRenderTarget", "", __FILE__, __LINE__, 0};
		m_pTracyGpuRtScope = new tracy::VkCtxScope(m_pTracyVkCtx, &s_GpuRtLoc, CommandBuffer, true);
	}
#endif

	m_SavedHasDynamicViewport = m_HasDynamicViewport;
	m_SavedDynamicViewportOffset = m_DynamicViewportOffset;
	m_SavedDynamicViewportSize = m_DynamicViewportSize;
	m_HasDynamicViewport = true;
	m_DynamicViewportOffset = {0, 0};
	m_DynamicViewportSize = {Target.m_Width, Target.m_Height};
	m_RenderTargetActive = true;
	m_ActiveRenderTargetId = pCommand->m_TargetId;
	m_In3DPass = false;
	ResetDrawCommandState(0);
	for(auto &LastPipe : m_vLastPipeline)
		LastPipe = VK_NULL_HANDLE;
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_End(const CCommandBuffer::SCommand_RenderTarget_End *pCommand)
{
	(void)pCommand;
	if(m_RenderingPaused)
		return true;
	if(!m_RenderTargetActive || m_ActiveRenderTargetId < 0 || (size_t)m_ActiveRenderTargetId >= m_vRenderTargets.size())
		return true;
	auto &CommandBuffer = GetMainGraphicCommandBuffer();
	vkCmdEndRenderPass(CommandBuffer);
#if defined(QMCLIENT_TRACY_ENABLED)
	delete m_pTracyGpuRtScope;
	m_pTracyGpuRtScope = nullptr;
#endif
	m_In3DPass = false;
	SRenderTarget &Target = m_vRenderTargets[m_ActiveRenderTargetId];
	// 多采样 render pass 在结束子通道时已完成 resolve，resolve 图从此可被采样；
	// MSAA 附件停留在 COLOR_ATTACHMENT，下一次 Begin 可直接复用。
	Target.m_Layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	if(Target.m_SampleCount > 1 && Target.m_ResolveImage != VK_NULL_HANDLE)
		Target.m_MSAALayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	m_RenderTargetActive = false;
	m_ActiveRenderTargetId = -1;
	m_HasDynamicViewport = m_SavedHasDynamicViewport;
	m_DynamicViewportOffset = m_SavedDynamicViewportOffset;
	m_DynamicViewportSize = m_SavedDynamicViewportSize;
	BeginSwapRenderPass(m_VKRenderPassLoad);

	// 处理渲染目标渲染通道期间收到的销毁请求：先提交并等待 GPU 完成，再逐个销毁
	if(!m_vPendingRenderTargetDestroy.empty())
	{
		if(!SubmitCurrentCommandsAndRestartSwapPass())
			return false;
		for(const auto &PendingDestroy : m_vPendingRenderTargetDestroy)
		{
			if(PendingDestroy.first < m_vRenderTargets.size() && PendingDestroy.second != VK_NULL_HANDLE &&
				m_vRenderTargets[PendingDestroy.first].m_Image == PendingDestroy.second)
				DestroyRenderTarget(m_vRenderTargets[PendingDestroy.first]);
		}
		m_vPendingRenderTargetDestroy.clear();
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_Readback(const CCommandBuffer::SCommand_RenderTarget_Readback *pCommand)
{
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size() || pCommand->m_pImage == nullptr)
		return true;
	if(m_RenderingPaused)
		return true;
	SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	const bool Multisampled = Target.m_SampleCount > 1;
	const VkImage ReadbackImage = Multisampled ? Target.m_ResolveImage : Target.m_Image;
	if(ReadbackImage == VK_NULL_HANDLE || Target.m_Width == 0 || Target.m_Height == 0)
		return true;

	bool IsB8G8R8A8 = Target.m_Format == VK_FORMAT_B8G8R8A8_UNORM || Target.m_Format == VK_FORMAT_B8G8R8A8_SRGB;
	const bool IsR8G8B8A8 = Target.m_Format == VK_FORMAT_R8G8B8A8_UNORM || Target.m_Format == VK_FORMAT_R8G8B8A8_SRGB;
	if(!IsB8G8R8A8 && !IsR8G8B8A8)
		return true;
	if(!SubmitCurrentCommandsAndRestartSwapPass())
		return false;

	if(!BeginReadbackCommandBuffer())
		return false;
	VkCommandBuffer &CommandBuffer = m_ReadbackCommandBuffer;
	uint8_t *pResImageData;
	if(!PreparePresentedImageDataImage(CommandBuffer, pResImageData, Target.m_Width, Target.m_Height))
		return false;
	if(!ImageBarrier(CommandBuffer, ReadbackImage, 0, 1, 0, 1, Target.m_Format, Target.m_Layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL))
		return false;
	Target.m_Layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	if(!ImageBarrier(CommandBuffer, m_GetPresentedImgDataHelperImage, 0, 1, 0, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
		return false;

	// 多采样目标直接复制已 resolve 的 4 字节像素，保留交换链格式的 sRGB 编码。
	if(!Multisampled && m_OptimalSwapChainImageBlitting && m_OptimalRGBAImageBlitting && m_LinearRGBAImageBlitting)
	{
		VkImageBlit ImageBlitRegion{};
		ImageBlitRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ImageBlitRegion.srcSubresource.layerCount = 1;
		ImageBlitRegion.srcOffsets[1] = {(int32_t)Target.m_Width, (int32_t)Target.m_Height, 1};
		ImageBlitRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ImageBlitRegion.dstSubresource.layerCount = 1;
		ImageBlitRegion.dstOffsets[1] = {(int32_t)Target.m_Width, (int32_t)Target.m_Height, 1};
		vkCmdBlitImage(CommandBuffer, ReadbackImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_GetPresentedImgDataHelperImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ImageBlitRegion, VK_FILTER_NEAREST);
		IsB8G8R8A8 = false;
	}
	else
	{
		VkImageCopy ImageCopyRegion{};
		ImageCopyRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ImageCopyRegion.srcSubresource.layerCount = 1;
		ImageCopyRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ImageCopyRegion.dstSubresource.layerCount = 1;
		ImageCopyRegion.extent = {Target.m_Width, Target.m_Height, 1};
		vkCmdCopyImage(CommandBuffer, ReadbackImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_GetPresentedImgDataHelperImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ImageCopyRegion);
	}
	if(!ImageBarrier(CommandBuffer, m_GetPresentedImgDataHelperImage, 0, 1, 0, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL))
		return false;
	if(!ImageBarrier(CommandBuffer, ReadbackImage, 0, 1, 0, 1, Target.m_Format, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
		return false;
	Target.m_Layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	if(!CheckVulkanResult(vkEndCommandBuffer(CommandBuffer), GFX_ERROR_TYPE_RENDER_RECORDING, "vkEndCommandBuffer (render target readback) failed."))
		return false;
	VkSubmitInfo SubmitInfo{};
	SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	SubmitInfo.commandBufferCount = 1;
	SubmitInfo.pCommandBuffers = &CommandBuffer;
	VkResult ResetFenceResult = vkResetFences(m_VKDevice, 1, &m_GetPresentedImgDataHelperFence);
	if(ResetFenceResult != VK_SUCCESS)
	{
		const char *pErr = CheckVulkanCriticalError(ResetFenceResult);
		if(pErr != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Resetting render target readback fence failed: %s.", pErr);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Resetting render target readback fence failed.");
		return false;
	}
	VkResult QueueSubmitResult = QueueSubmit(m_VKGraphicsQueue, 1, &SubmitInfo, m_GetPresentedImgDataHelperFence);
	if(QueueSubmitResult != VK_SUCCESS)
	{
		const char *pErr = CheckVulkanCriticalError(QueueSubmitResult);
		if(pErr != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting render target readback command buffer failed: %s.", pErr);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting render target readback command buffer failed.");
		return false;
	}
	VkResult WaitForFencesResult = WaitForFences(1, &m_GetPresentedImgDataHelperFence, VK_TRUE, std::numeric_limits<uint64_t>::max());
	if(WaitForFencesResult != VK_SUCCESS)
	{
		const char *pErr = CheckVulkanCriticalError(WaitForFencesResult);
		if(pErr != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for render target readback fence failed: %s.", pErr);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for render target readback fence failed.");
		return false;
	}

	const VkMappedMemoryRange MemRange = QmVulkanReadbackMemoryRange(m_GetPresentedImgDataHelperMem.m_Mem);
	VkResult InvalidateResult = InvalidateMappedMemoryRanges(1, &MemRange);
	if(InvalidateResult != VK_SUCCESS)
	{
		const char *pErr = CheckVulkanCriticalError(InvalidateResult);
		if(pErr != nullptr)
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating render target readback memory failed: %s.", pErr);
		else
			SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating render target readback memory failed.");
		return false;
	}

	return CompleteQmVulkanRenderTargetReadback(*pCommand->m_pImage, pResImageData, Target.m_Width, Target.m_Height,
		m_GetPresentedImgDataHelperMappedLayoutPitch, m_GetPresentedImgDataHelperMappedLayoutSize, IsB8G8R8A8, std::malloc);
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand)
{
	if(m_RenderingPaused)
		return true;
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size() || pCommand->m_W <= 0.0f || pCommand->m_H <= 0.0f || pCommand->m_pVertices == nullptr || pCommand->m_PrimCount == 0)
		return true;
	SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	const VkImage SampleImage = Target.m_ResolveImage != VK_NULL_HANDLE ? Target.m_ResolveImage : Target.m_Image;
	if(SampleImage == VK_NULL_HANDLE || Target.m_aVKStandardTexturedDescrSets[0].m_Descriptor == VK_NULL_HANDLE)
		return true;
	FinishRenderThreads();
	if(m_HasError)
		return false;
	// 缓存目标可直接绘制而不先捕获；已结束的 worker secondary 不能再追加绘制。
	m_ForceSingleThreadedRender = true;
	if(Target.m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		if(!EndSwapRenderPassForExternalWork())
			return false;
		if(!ImageBarrier(GetMainGraphicCommandBuffer(), SampleImage, 0, 1, 0, 1, Target.m_Format, Target.m_Layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
			return false;
		Target.m_Layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		BeginSwapRenderPass(m_VKRenderPassLoad);
	}
	VkCommandBuffer *pCommandBuffer;
	if(!GetGraphicCommandBuffer(pCommandBuffer, 0))
		return false;
	auto &CommandBuffer = *pCommandBuffer;

	SRenderCommandExecuteBuffer ExecBuffer;
	ExecBuffer.m_ThreadIndex = 0;
	ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
	const size_t BlendModeIndex = GetBlendModeIndex(pCommand->m_State);
	const size_t DynamicIndex = GetDynamicModeIndexFromExecBuffer(ExecBuffer);
	const size_t AddressModeIndex = GetAddressModeIndex(pCommand->m_State);
	auto &PipeLayout = GetStandardPipeLayout(false, true, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetStandardPipe(false, true, BlendModeIndex, DynamicIndex);
	BindPipeline(0, CommandBuffer, ExecBuffer, PipeLine, pCommand->m_State);

	VkBuffer VKBuffer;
	SDeviceMemoryBlock VKBufferMem;
	size_t BufferOff = 0;
	if(!CreateStreamVertexBuffer(0, VKBuffer, VKBufferMem, BufferOff, pCommand->m_pVertices, sizeof(CCommandBuffer::SVertex) * pCommand->m_PrimCount * 4))
		return false;
	std::array<VkBuffer, 1> aVertexBuffers = {VKBuffer};
	std::array<VkDeviceSize, 1> aOffsets = {(VkDeviceSize)BufferOff};
	vkCmdBindVertexBuffers(CommandBuffer, 0, 1, aVertexBuffers.data(), aOffsets.data());
	vkCmdBindIndexBuffer(CommandBuffer, m_RenderIndexBuffer, 0, VK_INDEX_TYPE_UINT32);
	vkCmdBindDescriptorSets(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, PipeLayout, 0, 1, &Target.m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor, 0, nullptr);

	std::array<float, (size_t)4 * 2> m;
	GetStateMatrix(pCommand->m_State, m);
	// UI 模糊最终全分辨率合成输出到 8-bit 帧缓冲前叠加静态 IGN 抖动；其余离屏合成传 0。
	PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, m.data(), pCommand->m_DitherBand ? 1.0f : 0.0f);
	vkCmdDrawIndexed(CommandBuffer, pCommand->m_PrimCount * 6, 1, 0, 0, 0);
	ResetDrawCommandState(0);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_CaptureBackbuffer(const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *pCommand)
{
	if(!m_CaptureBackbufferProbeDone)
	{
		m_CaptureBackbufferProbeDone = true;
		const bool FormatOk = m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_UNORM || m_VKSurfFormat.format == VK_FORMAT_R8G8B8A8_UNORM ||
				      m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_SRGB || m_VKSurfFormat.format == VK_FORMAT_R8G8B8A8_SRGB;
		const bool Supported = SupportsBackbufferCapture();
		const bool Multisampled = HasMultiSampling();
		const bool CanCapture = !m_RenderingPaused && Supported && !m_RenderTargetActive && m_SwapRenderPassActive &&
					pCommand->m_TargetId >= 0 && (size_t)pCommand->m_TargetId < m_vRenderTargets.size() && m_CurImageIndex < m_vSwapChainImages.size();
		if(!CanCapture || g_Config.m_QmGraphicsTrace >= 1)
			log_info("gfx/vulkan", "backbuffer capture probe: %s (paused=%d supported=%d format=%d format_ok=%d swap_blit=%d rgba_blit=%d multisample=%d target_active=%d swap_pass=%d)",
				CanCapture ? "active" : "skipped",
				(int)m_RenderingPaused, (int)Supported, (int)m_VKSurfFormat.format, (int)FormatOk,
				(int)m_OptimalSwapChainImageBlitting, (int)m_OptimalRGBAImageBlitting,
				(int)Multisampled, (int)m_RenderTargetActive, (int)m_SwapRenderPassActive);
	}
	if(m_RenderingPaused || !SupportsBackbufferCapture() || m_RenderTargetActive || !m_SwapRenderPassActive || pCommand->m_TargetId < 0 ||
		(size_t)pCommand->m_TargetId >= m_vRenderTargets.size() || m_CurImageIndex >= m_vSwapChainImages.size())
	{
		// 静默跳过会让模糊目标保留上一帧的旧内容，是画面闪烁的候选来源之一；
		// 用 trace 开关暴露具体是哪个条件命中
		if(g_Config.m_QmGraphicsTrace >= 1)
			dbg_msg("vulkan", "backbuffer capture skipped: paused=%d capture_supported=%d msaa=%d target_active=%d swap_pass_active=%d",
				m_RenderingPaused ? 1 : 0, SupportsBackbufferCapture() ? 1 : 0, HasMultiSampling() ? 1 : 0,
				m_RenderTargetActive ? 1 : 0, m_SwapRenderPassActive ? 1 : 0);
		return true;
	}
	SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_SampleCount != 1 || Target.m_Image == VK_NULL_HANDLE || Target.m_Width == 0 || Target.m_Height == 0 ||
		(Target.m_Layout != VK_IMAGE_LAYOUT_UNDEFINED && Target.m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
		return true;

	if(!EndSwapRenderPassForExternalWork())
		return false;
	// 结束通道完成 MSAA resolve；恢复 LOAD 通道时保留多采样附件，不能丢失捕获前的画面。
	auto &CommandBuffer = GetMainGraphicCommandBuffer();
	QM_TRACY_GPU_ZONE(_qm_gpu_capture, m_pTracyVkCtx, CommandBuffer, "GpuCaptureBackbuffer");
	VkImage &SwapImage = m_vSwapChainImages[m_CurImageIndex];
	// 捕获的是刚在本命令缓冲写入/resolve 的颜色附件，不是已经由呈现引擎读取的图像。
	// 必须等待 COLOR_ATTACHMENT_OUTPUT 写入；通用 PRESENT barrier 的 MEMORY_READ 不覆盖 resolve 写入。
	const VkImageMemoryBarrier CaptureBarrier = QmVulkanResolvedSwapCaptureBarrier(SwapImage);
	vkCmdPipelineBarrier(CommandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &CaptureBarrier);
	if(!ImageBarrier(CommandBuffer, Target.m_Image, 0, 1, 0, 1, RenderTargetReadbackFormat(), Target.m_Layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
		return false;
	Target.m_Layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

	const VkExtent2D SourceViewport = m_VKSwapImgAndViewportExtent.GetPresentedImageViewport();
	const auto Blits = QmVulkanCaptureBlits(SourceViewport, {Target.m_Width, Target.m_Height}, pCommand->m_Regions);
	vkCmdBlitImage(CommandBuffer, SwapImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		Target.m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, Blits.m_Count, Blits.m_aBlits.data(),
		m_OptimalSwapChainImageLinearBlitting ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

	if(!ImageBarrier(CommandBuffer, Target.m_Image, 0, 1, 0, 1, RenderTargetReadbackFormat(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
		return false;
	Target.m_Layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	if(!ImageBarrier(CommandBuffer, SwapImage, 0, 1, 0, 1, m_VKSurfFormat.format, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR))
		return false;

	BeginSwapRenderPass(m_VKRenderPassLoad);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderTarget_GaussianBlurPass(const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *pCommand)
{
	if(m_RenderingPaused)
		return true;
	// 模糊始终使用单采样离屏管线，交换链的 FSAA 不影响此通道。
	if(!m_GaussianBlurPipelineValid || !m_RenderTargetActive || m_ActiveRenderTargetId < 0 || pCommand->m_SourceTargetId < 0 ||
		(size_t)m_ActiveRenderTargetId >= m_vRenderTargets.size() || (size_t)pCommand->m_SourceTargetId >= m_vRenderTargets.size() ||
		pCommand->m_SourceTargetId == m_ActiveRenderTargetId || pCommand->m_Radius < 1 || pCommand->m_Radius > IGraphics::GAUSSIAN_BLUR_MAX_RADIUS)
		return true;
	SRenderTarget &Source = m_vRenderTargets[pCommand->m_SourceTargetId];
	const SRenderTarget &Destination = m_vRenderTargets[m_ActiveRenderTargetId];
	const bool DualKawase = IGraphics::UsesDualKawasePyramid(pCommand->m_Mode);
	if(Source.m_Image == VK_NULL_HANDLE || Source.m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
		(!DualKawase && (Source.m_Width != Destination.m_Width || Source.m_Height != Destination.m_Height)) ||
		(DualKawase && (pCommand->m_Upsample ? (Source.m_Width >= Destination.m_Width || Source.m_Height >= Destination.m_Height) : (Source.m_Width <= Destination.m_Width || Source.m_Height <= Destination.m_Height))) ||
		Source.m_aVKStandardTexturedDescrSets[VULKAN_BACKEND_ADDRESS_MODE_CLAMP_EDGES].m_Descriptor == VK_NULL_HANDLE)
		return true;

	FinishRenderThreads();
	if(m_HasError)
		return false;
	auto &CommandBuffer = GetMainGraphicCommandBuffer();
	QM_TRACY_GPU_ZONE(_qm_gpu_blur, m_pTracyVkCtx, CommandBuffer, "GpuGaussianBlur");
	if(!ExecutePendingRenderThreadCommandBuffers(CommandBuffer))
		return false;
	CCommandBuffer::SState State{};
	State.m_Texture = -1;
	State.m_BlendMode = EBlendMode::NONE;
	State.m_ClipEnable = false;
	SRenderCommandExecuteBuffer ExecBuffer;
	ExecBuffer.m_ThreadIndex = 0;
	ExecBufferFillDynamicStates(State, ExecBuffer);
	constexpr size_t BlendModeIndex = VULKAN_BACKEND_BLEND_MODE_NONE;
	constexpr size_t DynamicIndex = VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT;
	auto &PipeLayout = GetPipeLayout(m_GaussianBlurPipeline, true, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetPipeline(m_GaussianBlurPipeline, true, BlendModeIndex, DynamicIndex);
	BindPipeline(0, CommandBuffer, ExecBuffer, PipeLine, State);

	CCommandBuffer::SVertex aVertices[4]{};
	aVertices[0].m_Pos = vec2(-1.0f, -1.0f);
	aVertices[0].m_Tex = vec2(0.0f, 0.0f);
	aVertices[1].m_Pos = vec2(1.0f, -1.0f);
	aVertices[1].m_Tex = vec2(1.0f, 0.0f);
	aVertices[2].m_Pos = vec2(1.0f, 1.0f);
	aVertices[2].m_Tex = vec2(1.0f, 1.0f);
	aVertices[3].m_Pos = vec2(-1.0f, 1.0f);
	aVertices[3].m_Tex = vec2(0.0f, 1.0f);
	VkBuffer VertexBuffer;
	SDeviceMemoryBlock VertexBufferMem;
	size_t VertexBufferOffset = 0;
	if(!CreateStreamVertexBuffer(0, VertexBuffer, VertexBufferMem, VertexBufferOffset, aVertices, sizeof(aVertices)))
		return false;
	const std::array<VkBuffer, 1> aVertexBuffers = {VertexBuffer};
	const std::array<VkDeviceSize, 1> aOffsets = {(VkDeviceSize)VertexBufferOffset};
	vkCmdBindVertexBuffers(CommandBuffer, 0, 1, aVertexBuffers.data(), aOffsets.data());
	vkCmdBindIndexBuffer(CommandBuffer, m_RenderIndexBuffer, 0, VK_INDEX_TYPE_UINT32);
	vkCmdBindDescriptorSets(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, PipeLayout, 0, 1,
		&Source.m_aVKStandardTexturedDescrSets[VULKAN_BACKEND_ADDRESS_MODE_CLAMP_EDGES].m_Descriptor, 0, nullptr);

	SUniformGaussianBlur PushConstants{};
	const bool Gaussian = pCommand->m_Mode == IGraphics::EBlurMode::GAUSSIAN;
	PushConstants.m_TexelOffset = vec2(
		Gaussian && !pCommand->m_Horizontal ? 0.0f : 1.0f / Source.m_Width,
		Gaussian && pCommand->m_Horizontal ? 0.0f : 1.0f / Source.m_Height);
	PushConstants.m_Radius = pCommand->m_Radius;
	if(pCommand->m_Mode == IGraphics::EBlurMode::DUAL)
	{
		// Dual 不使用高斯半径。用保留值 0 表示两个方向都严格对齐的两倍缩放，
		// 不改变推送常量布局。奇数取整的层级以及噪声模式仍使用原采样位置。
		const auto &Small = pCommand->m_Upsample ? Source : Destination;
		const auto &Large = pCommand->m_Upsample ? Destination : Source;
		if(Small.m_Width * 2 == Large.m_Width && Small.m_Height * 2 == Large.m_Height)
			PushConstants.m_Radius = 0;
	}
	PushConstants.m_Mode = static_cast<int32_t>(pCommand->m_Mode);
	PushConstants.m_aWeights = pCommand->m_aWeights;
	PushConstants.m_Pass = pCommand->m_Pass;
	vkCmdPushConstants(CommandBuffer, PipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants), &PushConstants);
	// 保留全屏视口、纹理和采样网格，仅限制最终输出的片元范围。
	const auto &Regions = pCommand->m_Regions;
	if(Regions.m_Count == 0)
		vkCmdDrawIndexed(CommandBuffer, 6, 1, 0, 0, 0);
	for(int i = 0; i < Regions.m_Count; ++i)
	{
		const auto Rect = Regions.m_aRects[i].Scissor(Destination.m_Width, Destination.m_Height);
		const VkRect2D Scissor{{Rect.m_X0, Rect.m_Y0}, {(uint32_t)(Rect.m_X1 - Rect.m_X0), (uint32_t)(Rect.m_Y1 - Rect.m_Y0)}};
		vkCmdSetScissor(CommandBuffer, 0, 1, &Scissor);
		vkCmdDrawIndexed(CommandBuffer, 6, 1, 0, 0, 0);
	}
	ResetDrawCommandState(0);
	return true;
}

inline void CCommandProcessorFragment_Vulkan::CleanupQmRenderTargets()
{
	for(auto &RenderTarget : m_vRenderTargets)
		DestroyRenderTarget(RenderTarget);
	m_vRenderTargets.clear();
}

inline void CCommandProcessorFragment_Vulkan::RegisterQmRenderTargetCommands()
{
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_CREATE)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_Create(static_cast<const CCommandBuffer::SCommand_RenderTarget_Create *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_DESTROY)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_Destroy(static_cast<const CCommandBuffer::SCommand_RenderTarget_Destroy *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_BEGIN)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_Begin(static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_END)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_End(static_cast<const CCommandBuffer::SCommand_RenderTarget_End *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_TRACY_GPU_MARKER)] = {true, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_TracyGpuMarker(static_cast<const CCommandBuffer::SCommand_TracyGpuMarker *>(pBaseCommand), ExecBuffer); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_DRAW)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_Draw(static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_CaptureBackbuffer(static_cast<const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_GaussianBlurPass(static_cast<const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_READBACK)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderTarget_Readback(static_cast<const CCommandBuffer::SCommand_RenderTarget_Readback *>(pBaseCommand)); }};
	// Vulkan 的读回在命令内同步完成，没有在途 PBO 需要结算；命令仍需注册成 no-op，
	// 否则命令表出现未初始化回调。
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_TARGET_READBACK_FLUSH)] = {false, [](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) {}, [](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return true; }};
}

#endif
