#ifndef ENGINE_CLIENT_BACKEND_VULKAN_BACKEND_VULKAN_QM_PIPELINES_IMPL_H
#define ENGINE_CLIENT_BACKEND_VULKAN_BACKEND_VULKAN_QM_PIPELINES_IMPL_H

// 仅由 backend_vulkan.cpp 在后端类定义后包含，共用其私有 GPU 资源与命令状态。

inline qm_vulkan_ext::EEnhancedMode CCommandProcessorFragment_Vulkan::QmEnhancedMode() const
{
	// SDF 已常驻；保留 AUTO 语义仅用于可选管线失败时的会话内熔断。
	return qm_vulkan_ext::EEnhancedMode::AUTO;
}

inline bool CCommandProcessorFragment_Vulkan::QmEnhancedShouldLoad() const
{
	return qm_vulkan_ext::ShouldLoadEnhancedPipelines(QmEnhancedMode(), m_QmEnhancedSessionDisabled);
}

inline void CCommandProcessorFragment_Vulkan::QmEnhancedMarkDisabled(const qm_vulkan_ext::EDisableReason Reason) noexcept
{
	m_QmEnhancedSessionDisabled = true;
	m_QmEnhancedDisableReason = Reason;
	m_QmMediaIslandSdfPipelineValid = false;
	m_ProceduralRingPipelineValid = false;
	SyncProceduralRingCapability();
	m_ProceduralEntityBatchPipelineValid = false;
	SyncProceduralEntityBatchCapability();
	if(m_pBackendCapabilities != nullptr)
	{
		m_pBackendCapabilities->m_MediaIslandSdf.store(false, std::memory_order_release);
	}
	try
	{
		log_info("vulkan", "Qm optional enhanced pipelines disabled: %s", qm_vulkan_ext::DisableReasonLabel(Reason));
	}
	catch(...)
	{
		// 诊断失败不能打断已经发布的禁用状态或异常收尾。
	}
}

inline void CCommandProcessorFragment_Vulkan::ApplyDeferredQmDeviceLoss() noexcept
{
	m_QmDeferredDeviceLoss.ConsumeAfterRecording(m_QmEnhancedSessionDisabled, [this]() noexcept { return QmEnhancedMode(); }, [this](qm_vulkan_ext::EDisableReason Reason) noexcept { QmEnhancedMarkDisabled(Reason); });
}

inline void CCommandProcessorFragment_Vulkan::SyncProceduralRingCapability()
{
	if(m_pBackendCapabilities != nullptr)
		m_pBackendCapabilities->m_ProceduralRing.store(m_ProceduralRingPipelineValid, std::memory_order_release);
}

inline void CCommandProcessorFragment_Vulkan::SyncProceduralEntityBatchCapability()
{
	if(m_pBackendCapabilities != nullptr)
		m_pBackendCapabilities->m_ProceduralEntityBatch.store(m_ProceduralEntityBatchPipelineValid, std::memory_order_release);
}

inline bool CCommandProcessorFragment_Vulkan::CreateMediaIslandSdfGraphicsPipeline(const char *pVertName, const char *pFragName)
{
	std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
	aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

	std::array<VkDescriptorSetLayout, 2> aSetLayouts = {m_StandardTexturedDescriptorSetLayout, m_QuadUniformDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformGPos)};

	for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
	{
		for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
		{
			if(!CreateGraphicsPipeline<true>(pVertName, pFragName, m_MediaIslandSdfPipeline, sizeof(CCommandBuffer::SVertex), aAttributeDescriptions, aSetLayouts, aPushConstants, VULKAN_BACKEND_TEXTURE_MODE_TEXTURED, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), false, VK_NULL_HANDLE, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, QmEnhancedMode() == qm_vulkan_ext::EEnhancedMode::ON))
				return false;
		}
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::CreateRoundedRectSdfGraphicsPipeline(const char *pVertName, const char *pFragName)
{
	std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
	aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

	std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_QuadUniformDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformGPos)};

	for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
	{
		for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
		{
			if(!CreateGraphicsPipeline<true>(pVertName, pFragName, m_RoundedRectSdfPipeline, sizeof(CCommandBuffer::SVertex), aAttributeDescriptions, aSetLayouts, aPushConstants, VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), false, VK_NULL_HANDLE, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, QmEnhancedMode() == qm_vulkan_ext::EEnhancedMode::ON))
				return false;
		}
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::CreateRoundedRectSdfTextureGraphicsPipeline(const char *pVertName, const char *pFragName)
{
	std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
	aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

	// 与无纹理变体的唯一区别：描述符集多一个图片采样器（set 0 binding 0）。
	std::array<VkDescriptorSetLayout, 2> aSetLayouts = {m_StandardTexturedDescriptorSetLayout, m_QuadUniformDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformGPos)};

	for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
	{
		for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
		{
			if(!CreateGraphicsPipeline<true>(pVertName, pFragName, m_RoundedRectSdfTexturePipeline, sizeof(CCommandBuffer::SVertex), aAttributeDescriptions, aSetLayouts, aPushConstants, VULKAN_BACKEND_TEXTURE_MODE_TEXTURED, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), false, VK_NULL_HANDLE, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, QmEnhancedMode() == qm_vulkan_ext::EEnhancedMode::ON))
				return false;
		}
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::CreateProceduralRingGraphicsPipeline(const char *pVertName, const char *pFragName)
{
	std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
	aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

	std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_QuadUniformDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformGPos)};

	for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
	{
		for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
		{
			if(!CreateGraphicsPipeline<true>(pVertName, pFragName, m_ProceduralRingPipeline, sizeof(CCommandBuffer::SVertex), aAttributeDescriptions, aSetLayouts, aPushConstants, VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), false, VK_NULL_HANDLE, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, false))
				return false;
		}
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::CreateProceduralEntityBatchGraphicsPipeline(const char *pVertName, const char *pFragName)
{
	std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
	aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

	std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_QuadUniformDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformGPos)};

	for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
	{
		for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
		{
			if(!CreateGraphicsPipeline<true>(pVertName, pFragName, m_ProceduralEntityBatchPipeline, sizeof(CCommandBuffer::SVertex), aAttributeDescriptions, aSetLayouts, aPushConstants, VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), false, VK_NULL_HANDLE, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, false))
				return false;
		}
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::CreateGaussianBlurGraphicsPipeline(const char *pVertName, const char *pFragName)
{
	std::array<VkVertexInputAttributeDescription, 2> aAttributeDescriptions{};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
	std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_StandardTexturedDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SUniformGaussianBlur)};
	return CreateGraphicsPipeline<true>(pVertName, pFragName, m_GaussianBlurPipeline, sizeof(CCommandBuffer::SVertex), aAttributeDescriptions, aSetLayouts, aPushConstants,
		VULKAN_BACKEND_TEXTURE_MODE_TEXTURED, VULKAN_BACKEND_BLEND_MODE_NONE, VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT, false,
		m_VKRenderTargetRenderPass, VK_SAMPLE_COUNT_1_BIT, false, false);
}

inline bool CCommandProcessorFragment_Vulkan::CreateRender3DGraphicsPipelines()
{
	std::array<VkVertexInputAttributeDescription, 5> aAttributeDescriptions{};
	aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t)offsetof(GL_SVertex3D, m_Pos)};
	aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t)offsetof(GL_SVertex3D, m_Normal)};
	aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, (uint32_t)offsetof(GL_SVertex3D, m_Tex)};
	aAttributeDescriptions[3] = {3, 0, VK_FORMAT_R8G8B8A8_UNORM, (uint32_t)offsetof(GL_SVertex3D, m_Color)};
	aAttributeDescriptions[4] = {4, 0, VK_FORMAT_R32_SFLOAT, (uint32_t)offsetof(GL_SVertex3D, m_KeyIndex)};

	std::array<VkDescriptorSetLayout, 2> aSetLayouts = {m_StandardTexturedDescriptorSetLayout, m_QuadUniformDescriptorSetLayout};
	std::array<VkPushConstantRange, 1> aPushConstants{};
	aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SUniformRender3DPush)};

	const char *pVertName = "shader/vulkan/prim3d_lit.vert.spv";
	const char *pFragName = "shader/vulkan/prim3d_lit.frag.spv";

	const std::array<EVulkanBackendBlendModes, 2> aBlendModes = {
		VULKAN_BACKEND_BLEND_MODE_ALPHA,
		VULKAN_BACKEND_BLEND_MODE_ADDITATIVE,
	};

	for(size_t MsaaIdx = 0; MsaaIdx < 2; ++MsaaIdx)
	{
		const bool IsMsaa = MsaaIdx == 1;
		if(IsMsaa && (!HasMultiSampling() || m_VKRenderTargetMsaaRenderPass == VK_NULL_HANDLE))
			continue;
		const VkSampleCountFlagBits SampleCount = IsMsaa ? GetSampleCount() : VK_SAMPLE_COUNT_1_BIT;

		for(size_t CullIdx = 0; CullIdx < 2; ++CullIdx)
		{
			const VkCullModeFlags CullMode = CullIdx == 1 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
			for(size_t DepthMode = 0; DepthMode < 4; ++DepthMode)
			{
				if(DepthMode > 0 && !SupportsRenderTargetDepth())
					continue;
				if(DepthMode > 0 && IsMsaa && m_VKRenderTargetDepthMsaaRenderPass == VK_NULL_HANDLE)
					continue;

				const VkRenderPass RenderPass = DepthMode == 0 ?
									(IsMsaa ? m_VKRenderTargetMsaaRenderPass : m_VKRenderTargetRenderPass) :
									(IsMsaa ? m_VKRenderTargetDepthMsaaRenderPass : m_VKRenderTargetDepthRenderPass);
				if(RenderPass == VK_NULL_HANDLE)
					return false;

				VkPipelineDepthStencilStateCreateInfo DepthStencil{};
				DepthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
				if(DepthMode == 1)
				{
					DepthStencil.depthTestEnable = VK_FALSE;
					DepthStencil.depthWriteEnable = VK_FALSE;
					DepthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
				}
				else if(DepthMode == 2)
				{
					DepthStencil.depthTestEnable = VK_TRUE;
					DepthStencil.depthWriteEnable = VK_TRUE;
					DepthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
				}
				else if(DepthMode == 3)
				{
					DepthStencil.depthTestEnable = VK_TRUE;
					DepthStencil.depthWriteEnable = VK_FALSE;
					DepthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
				}
				const VkPipelineDepthStencilStateCreateInfo *pDepthStencil = DepthMode == 0 ? nullptr : &DepthStencil;

				for(const EVulkanBackendBlendModes BlendMode : aBlendModes)
				{
					if(!CreateGraphicsPipeline<true>(
						   pVertName,
						   pFragName,
						   m_aaaRender3DPipelines[MsaaIdx][CullIdx][DepthMode],
						   sizeof(GL_SVertex3D),
						   aAttributeDescriptions,
						   aSetLayouts,
						   aPushConstants,
						   VULKAN_BACKEND_TEXTURE_MODE_TEXTURED,
						   BlendMode,
						   VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT,
						   false,
						   RenderPass,
						   SampleCount,
						   true,
						   false,
						   pDepthStencil,
						   CullMode,
						   VK_FRONT_FACE_COUNTER_CLOCKWISE))
					{
						return false;
					}
				}
			}
		}
	}
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::EnsureRender3DFallbackTexture()
{
	if(m_Render3DFallbackTexture.m_aVKStandardTexturedDescrSets[1].m_Descriptor != VK_NULL_HANDLE)
		return true;

	static constexpr uint8_t s_aWhitePixel[4] = {255, 255, 255, 255};
	SMemoryBlock<STAGING_BUFFER_IMAGE_CACHE_ID> StagingBuffer;
	if(!GetStagingBufferImage(StagingBuffer, s_aWhitePixel, sizeof(s_aWhitePixel)))
		return false;
	UploadAndFreeStagingImageMemBlock(StagingBuffer);

	if(!CreateImage(1, 1, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL, m_Render3DFallbackTexture.m_Img, m_Render3DFallbackTexture.m_ImgMem))
		return false;
	if(!ImageBarrier(m_Render3DFallbackTexture.m_Img, 0, 1, 0, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
		return false;
	if(!CopyBufferToImage(StagingBuffer.m_Buffer, StagingBuffer.m_HeapData.m_OffsetToAlign, m_Render3DFallbackTexture.m_Img, 0, 0, 1, 1, 1))
		return false;
	if(!ImageBarrier(m_Render3DFallbackTexture.m_Img, 0, 1, 0, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
		return false;

	m_Render3DFallbackTexture.m_ImgView = CreateTextureImageView(m_Render3DFallbackTexture.m_Img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
	if(m_Render3DFallbackTexture.m_ImgView == VK_NULL_HANDLE)
		return false;
	m_Render3DFallbackTexture.m_aSamplers[1] = GetTextureSampler(SUPPORTED_SAMPLER_TYPE_CLAMP_TO_EDGE);

	auto &DescrSet = m_Render3DFallbackTexture.m_aVKStandardTexturedDescrSets[1];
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
	ImageInfo.imageView = m_Render3DFallbackTexture.m_ImgView;
	ImageInfo.sampler = m_Render3DFallbackTexture.m_aSamplers[1];

	VkWriteDescriptorSet DescriptorWrite{};
	DescriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	DescriptorWrite.dstSet = DescrSet.m_Descriptor;
	DescriptorWrite.dstBinding = 0;
	DescriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	DescriptorWrite.descriptorCount = 1;
	DescriptorWrite.pImageInfo = &ImageInfo;
	vkUpdateDescriptorSets(m_VKDevice, 1, &DescriptorWrite, 0, nullptr);
	m_FrameProfileStats.m_DescriptorUpdates++;
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_CreateMesh3D(const CCommandBuffer::SCommand_CreateMesh3D *pCommand)
{
	const GL_SVertex3D *pVertices = pCommand->m_pVertices;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pVertices, pCommand->m_DeletePointer);
	if(pCommand->m_MeshId < 0)
		return true;
	const size_t MeshIndex = (size_t)pCommand->m_MeshId;
	while(MeshIndex >= m_vMeshes3D.size())
		m_vMeshes3D.resize((m_vMeshes3D.size() * 2) + 1);

	SMesh3DVk &Mesh = m_vMeshes3D[MeshIndex];
	if(Mesh.m_Valid)
		FreeVertexMemBlock(Mesh.m_Mem);
	Mesh = {};

	if(pVertices == nullptr || pCommand->m_VertexCount <= 0)
		return true;

	const VkDeviceSize BufferDataSize = (VkDeviceSize)pCommand->m_VertexCount * sizeof(GL_SVertex3D);
	SMemoryBlock<STAGING_BUFFER_CACHE_ID> StagingBuffer;
	if(!GetStagingBuffer(StagingBuffer, pVertices, BufferDataSize))
		return false;
	UploadAndFreeStagingMemBlock(StagingBuffer);

	SMemoryBlock<VERTEX_BUFFER_CACHE_ID> Mem;
	if(!GetVertexBuffer(Mem, BufferDataSize))
		return false;

	if(!MemoryBarrier(Mem.m_Buffer, Mem.m_HeapData.m_OffsetToAlign, BufferDataSize, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, true))
		return false;
	if(!CopyBuffer(StagingBuffer.m_Buffer, Mem.m_Buffer, StagingBuffer.m_HeapData.m_OffsetToAlign, Mem.m_HeapData.m_OffsetToAlign, BufferDataSize))
		return false;
	if(!MemoryBarrier(Mem.m_Buffer, Mem.m_HeapData.m_OffsetToAlign, BufferDataSize, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false))
		return false;

	Mesh.m_Mem = Mem;
	Mesh.m_Buffer = Mem.m_Buffer;
	Mesh.m_Offset = Mem.m_HeapData.m_OffsetToAlign;
	Mesh.m_VertexCount = (uint32_t)pCommand->m_VertexCount;
	Mesh.m_Valid = true;
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_DeleteMesh3D(const CCommandBuffer::SCommand_DeleteMesh3D *pCommand)
{
	if(pCommand->m_MeshId < 0 || (size_t)pCommand->m_MeshId >= m_vMeshes3D.size())
		return true;
	SMesh3DVk &Mesh = m_vMeshes3D[pCommand->m_MeshId];
	if(Mesh.m_Valid)
		FreeVertexMemBlock(Mesh.m_Mem);
	Mesh = {};
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_Begin3D(const CCommandBuffer::SCommand_Begin3D *pCommand)
{
	m_In3DPass = false;
	if(m_RenderingPaused || !m_Render3DPipelinesValid || !m_RenderTargetActive || pCommand->m_pView == nullptr)
		return true;
	if(!EnsureRender3DFallbackTexture())
		return false;

	const auto &View = *pCommand->m_pView;
	m_Active3DState = pCommand->m_State;
	m_Active3DPressScale = View.m_PressScale;
	m_Active3DAtlasTexture = View.m_AtlasTexture;

	for(size_t i = 0; i < 16; ++i)
		m_Active3DViewUniform.m_aViewProj[i] = View.m_aViewProj[i];
	m_Active3DViewUniform.m_aCameraPosExposure[0] = View.m_CameraPos.x;
	m_Active3DViewUniform.m_aCameraPosExposure[1] = View.m_CameraPos.y;
	m_Active3DViewUniform.m_aCameraPosExposure[2] = View.m_CameraPos.z;
	m_Active3DViewUniform.m_aCameraPosExposure[3] = View.m_Exposure;

	m_Active3DViewUniform.m_aLightDirKeyBrightness[0] = View.m_LightDir.x;
	m_Active3DViewUniform.m_aLightDirKeyBrightness[1] = View.m_LightDir.y;
	m_Active3DViewUniform.m_aLightDirKeyBrightness[2] = View.m_LightDir.z;
	m_Active3DViewUniform.m_aLightDirKeyBrightness[3] = View.m_KeyBrightness;

	m_Active3DViewUniform.m_aLightColorHoverKey[0] = View.m_LightColor.x;
	m_Active3DViewUniform.m_aLightColorHoverKey[1] = View.m_LightColor.y;
	m_Active3DViewUniform.m_aLightColorHoverKey[2] = View.m_LightColor.z;
	m_Active3DViewUniform.m_aLightColorHoverKey[3] = (float)View.m_HoverKey;

	m_Active3DViewUniform.m_aSkyColorSelectedKey[0] = View.m_SkyColor.x;
	m_Active3DViewUniform.m_aSkyColorSelectedKey[1] = View.m_SkyColor.y;
	m_Active3DViewUniform.m_aSkyColorSelectedKey[2] = View.m_SkyColor.z;
	m_Active3DViewUniform.m_aSkyColorSelectedKey[3] = (float)View.m_SelectedKey;

	m_Active3DViewUniform.m_aGroundColorPad[0] = View.m_GroundColor.x;
	m_Active3DViewUniform.m_aGroundColorPad[1] = View.m_GroundColor.y;
	m_Active3DViewUniform.m_aGroundColorPad[2] = View.m_GroundColor.z;
	m_Active3DViewUniform.m_aGroundColorPad[3] = (float)View.m_KeyCount;

	for(size_t i = 0; i < 32; ++i)
	{
		for(size_t c = 0; c < 4; ++c)
			m_Active3DViewUniform.m_aKeyPress[i][c] = View.m_aKeyPress[i * 4 + c];
	}
	for(size_t i = 0; i < IGraphics::S3DView::MAX_KEYS; ++i)
	{
		m_Active3DViewUniform.m_aKeyColor[i][0] = View.m_aKeyColor[i].r;
		m_Active3DViewUniform.m_aKeyColor[i][1] = View.m_aKeyColor[i].g;
		m_Active3DViewUniform.m_aKeyColor[i][2] = View.m_aKeyColor[i].b;
		m_Active3DViewUniform.m_aKeyColor[i][3] = View.m_aKeyColor[i].a;
	}

	if(!GetUniformBufferObject(MAIN_THREAD_INDEX, true, m_Active3DViewDescriptorSet, 1, &m_Active3DViewUniform, sizeof(m_Active3DViewUniform)))
		return false;

	m_In3DPass = true;
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_DrawMesh3D(const CCommandBuffer::SCommand_DrawMesh3D *pCommand)
{
	if(m_RenderingPaused || !m_In3DPass || !m_Render3DPipelinesValid || !m_RenderTargetActive)
		return true;
	if(pCommand->m_MeshId < 0 || (size_t)pCommand->m_MeshId >= m_vMeshes3D.size())
		return true;
	const SMesh3DVk &Mesh = m_vMeshes3D[pCommand->m_MeshId];
	if(!Mesh.m_Valid || Mesh.m_VertexCount == 0 || m_ActiveRenderTargetId < 0 || (size_t)m_ActiveRenderTargetId >= m_vRenderTargets.size())
		return true;

	const SRenderTarget &Target = m_vRenderTargets[m_ActiveRenderTargetId];
	const size_t MsaaIdx = Target.m_SampleCount > 1 ? 1 : 0;
	const size_t CullIdx = pCommand->m_Options.m_CullBackface ? 1 : 0;
	size_t DepthMode = 0;
	if(Target.m_HasDepth)
	{
		if(!pCommand->m_Options.m_DepthTest)
			DepthMode = 1;
		else
			DepthMode = pCommand->m_Options.m_DepthWrite ? 2 : 3;
	}

	const size_t BlendModeIndex = pCommand->m_Options.m_Additive ? VULKAN_BACKEND_BLEND_MODE_ADDITATIVE : VULKAN_BACKEND_BLEND_MODE_ALPHA;
	auto &Container = m_aaaRender3DPipelines[MsaaIdx][CullIdx][DepthMode];
	VkPipeline &PipeLine = Container.m_aaaPipelines[BlendModeIndex][VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT][1];
	VkPipelineLayout &PipeLayout = GetPipeLayout(Container, true, BlendModeIndex, VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT);
	if(PipeLine == VK_NULL_HANDLE || PipeLayout == VK_NULL_HANDLE)
		return true;

	VkCommandBuffer *pCommandBuffer = nullptr;
	if(!GetGraphicCommandBuffer(pCommandBuffer, MAIN_THREAD_INDEX))
		return false;
	VkCommandBuffer &CommandBuffer = *pCommandBuffer;

	SRenderCommandExecuteBuffer ExecBuffer{};
	ExecBuffer.m_ThreadIndex = MAIN_THREAD_INDEX;
	ExecBufferFillDynamicStates(m_Active3DState, ExecBuffer);
	// 强制设置动态视口与裁剪框，保证未启用 2D Clip 的 3D 渲染也能命中动态管线状态。
	VkViewport Viewport{};
	Viewport.x = (float)m_DynamicViewportOffset.x;
	Viewport.y = (float)m_DynamicViewportOffset.y;
	Viewport.width = (float)m_DynamicViewportSize.width;
	Viewport.height = (float)m_DynamicViewportSize.height;
	Viewport.minDepth = 0.0f;
	Viewport.maxDepth = 1.0f;
	VkRect2D Scissor{};
	Scissor.offset = m_DynamicViewportOffset;
	Scissor.extent = m_DynamicViewportSize;
	if(m_Active3DState.m_ClipEnable)
		Scissor = ExecBuffer.m_Scissor;

	if(m_vLastPipeline[MAIN_THREAD_INDEX] != PipeLine)
	{
		vkCmdBindPipeline(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, PipeLine);
		m_vLastPipeline[MAIN_THREAD_INDEX] = PipeLine;
		DrawProfileStats(MAIN_THREAD_INDEX).m_PipelineBinds++;
	}
	vkCmdSetViewport(CommandBuffer, 0, 1, &Viewport);
	vkCmdSetScissor(CommandBuffer, 0, 1, &Scissor);
	if(MAIN_THREAD_INDEX < m_vDrawCommandStates.size())
		m_vDrawCommandStates[MAIN_THREAD_INDEX].m_HasDynamicViewportScissor = false;

	BindVertexBuffer(MAIN_THREAD_INDEX, CommandBuffer, Mesh.m_Buffer, Mesh.m_Offset);

	VkDescriptorSet TexDescriptor = m_Render3DFallbackTexture.m_aVKStandardTexturedDescrSets[1].m_Descriptor;
	bool UseAtlas = false;
	if(m_Active3DAtlasTexture >= 0 && (size_t)m_Active3DAtlasTexture < m_vTextures.size() &&
		m_vTextures[m_Active3DAtlasTexture].m_aVKStandardTexturedDescrSets[1].m_Descriptor != VK_NULL_HANDLE)
	{
		TexDescriptor = m_vTextures[m_Active3DAtlasTexture].m_aVKStandardTexturedDescrSets[1].m_Descriptor;
		UseAtlas = true;
	}
	BindDescriptorSet(MAIN_THREAD_INDEX, CommandBuffer, PipeLayout, 0, TexDescriptor);
	BindDescriptorSet(MAIN_THREAD_INDEX, CommandBuffer, PipeLayout, 1, m_Active3DViewDescriptorSet.m_Descriptor);

	SUniformRender3DPush PushConstants{};
	for(size_t i = 0; i < 16; ++i)
		PushConstants.m_aModel[i] = pCommand->m_Options.m_aModel[i];
	PushConstants.m_PressScale = m_Active3DPressScale;
	PushConstants.m_UseAtlas = (UseAtlas && pCommand->m_Options.m_UseAtlas) ? 1 : 0;
	vkCmdPushConstants(CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants), &PushConstants);
	vkCmdDraw(CommandBuffer, Mesh.m_VertexCount, 1, 0, 0);
	DrawProfileStats(MAIN_THREAD_INDEX).m_DrawCalls++;
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_End3D(const CCommandBuffer::SCommand_End3D *pCommand)
{
	(void)pCommand;
	m_In3DPass = false;
	ResetDrawCommandState(MAIN_THREAD_INDEX);
	if(MAIN_THREAD_INDEX < m_vLastPipeline.size())
		m_vLastPipeline[MAIN_THREAD_INDEX] = VK_NULL_HANDLE;
	return true;
}

inline void CCommandProcessorFragment_Vulkan::Cmd_RenderMediaIslandSdf_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand)
{
	const size_t AddressModeIndex = GetAddressModeIndex(pCommand->m_State);
	if(pCommand->m_BackdropTargetId >= 0 && (size_t)pCommand->m_BackdropTargetId < m_vRenderTargets.size() &&
		m_vRenderTargets[pCommand->m_BackdropTargetId].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor != VK_NULL_HANDLE)
	{
		ExecBuffer.m_TextureDescriptor = m_vRenderTargets[pCommand->m_BackdropTargetId].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor;
	}
	else if(pCommand->m_State.m_Texture >= 0 && (size_t)pCommand->m_State.m_Texture < m_vTextures.size())
	{
		ExecBuffer.m_TextureDescriptor = m_vTextures[pCommand->m_State.m_Texture].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor;
	}
	ExecBuffer.m_IndexBuffer = m_IndexBuffer;
	ExecBuffer.m_EstimatedRenderCallCount = 1;
	ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
}

inline void CCommandProcessorFragment_Vulkan::Cmd_RenderRoundedRectSdf_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand)
{
	// 纹理变体需要图片描述符；无纹理变体保持占位，执行阶段不会取用它。
	if(pCommand->m_Params.m_TextureParams0.x > 0.5f && pCommand->m_State.m_Texture >= 0 && (size_t)pCommand->m_State.m_Texture < m_vTextures.size())
	{
		const size_t AddressModeIndex = GetAddressModeIndex(pCommand->m_State);
		ExecBuffer.m_TextureDescriptor = m_vTextures[pCommand->m_State.m_Texture].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor;
	}
	ExecBuffer.m_IndexBuffer = m_IndexBuffer;
	ExecBuffer.m_EstimatedRenderCallCount = 1;
	ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
}

inline void CCommandProcessorFragment_Vulkan::Cmd_RenderProceduralRing_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderProceduralRing *pCommand)
{
	ExecBuffer.m_IndexBuffer = m_IndexBuffer;
	ExecBuffer.m_EstimatedRenderCallCount = 1;
	ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
}

inline void CCommandProcessorFragment_Vulkan::Cmd_RenderProceduralEntityBatch_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand)
{
	ExecBuffer.m_IndexBuffer = m_IndexBuffer;
	ExecBuffer.m_EstimatedRenderCallCount = 1;
	ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderMediaIslandSdf(const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
{
	if(!m_QmMediaIslandSdfPipelineValid)
		return true;
	static_assert(sizeof(IGraphics::SMediaIslandSdfParams) <= 512 * sizeof(IGraphics::SRenderSpriteInfo));

	std::array<float, (size_t)4 * 2> m;
	GetStateMatrix(pCommand->m_State, m);

	bool IsTextured;
	size_t BlendModeIndex;
	size_t DynamicIndex;
	size_t AddressModeIndex;
	GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
	if(!IsTextured)
		return false;
	(void)AddressModeIndex;
	auto &PipeLayout = GetPipeLayout(m_MediaIslandSdfPipeline, true, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetPipeline(m_MediaIslandSdfPipeline, true, BlendModeIndex, DynamicIndex);

	VkCommandBuffer *pCommandBuffer;
	if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
		return false;
	auto &CommandBuffer = *pCommandBuffer;
	BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine, pCommand->m_State);

	VkBuffer VKBuffer;
	SDeviceMemoryBlock VKBufferMem;
	size_t BufferOff = 0;
	if(!CreateStreamVertexBuffer(ExecBuffer.m_ThreadIndex, VKBuffer, VKBufferMem, BufferOff, pCommand->m_pVertices, sizeof(CCommandBuffer::SVertex) * pCommand->m_PrimCount * 4))
		return false;
	BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, VKBuffer, (VkDeviceSize)BufferOff);
	BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);
	BindDescriptorSet(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, 0, ExecBuffer.m_TextureDescriptor);

	SDeviceDescriptorSet UniDescrSet;
	if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, true, UniDescrSet, 1, &pCommand->m_Params, sizeof(pCommand->m_Params)))
		return false;
	BindDescriptorSet(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, 1, UniDescrSet.m_Descriptor);
	PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, m.data(), 0.0f);
	DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, 6, 1, 0, 0, 0);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderRoundedRectSdf(const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
{
	if(!m_QmRoundedRectSdfPipelineValid)
		return true;
	std::array<float, (size_t)4 * 2> m;
	GetStateMatrix(pCommand->m_State, m);

	bool IsTextured;
	size_t BlendModeIndex;
	size_t DynamicIndex;
	size_t AddressModeIndex;
	GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
	// 带纹理的命令走纹理变体：唯一的差别是描述符集里多一张图片。
	const bool Textured = pCommand->m_Params.m_TextureParams0.x > 0.5f;
	if(Textured && (!m_QmRoundedRectSdfTexturePipelineValid || !IsTextured))
		// 纹理变体不可用时不画：退回纯色会把方角画出来，正是要修的问题。
		return true;
	auto &Container = Textured ? m_RoundedRectSdfTexturePipeline : m_RoundedRectSdfPipeline;
	auto &PipeLayout = GetPipeLayout(Container, Textured, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetPipeline(Container, Textured, BlendModeIndex, DynamicIndex);

	VkCommandBuffer *pCommandBuffer;
	if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
		return false;
	auto &CommandBuffer = *pCommandBuffer;
	BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine, pCommand->m_State);

	VkBuffer VKBuffer;
	SDeviceMemoryBlock VKBufferMem;
	size_t BufferOff = 0;
	if(!CreateStreamVertexBuffer(ExecBuffer.m_ThreadIndex, VKBuffer, VKBufferMem, BufferOff, pCommand->m_pVertices, sizeof(CCommandBuffer::SVertex) * pCommand->m_PrimCount * 4))
		return false;
	BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, VKBuffer, (VkDeviceSize)BufferOff);
	BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

	// 纹理变体把图片采样器放在 set 0，参数 UBO 落在 set 1；无纹理变体只有 set 0。
	const uint32_t ParamSet = Textured ? 1u : 0u;
	if(Textured)
		BindDescriptorSet(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, 0, ExecBuffer.m_TextureDescriptor);
	SDeviceDescriptorSet UniDescrSet;
	if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, true, UniDescrSet, 1, &pCommand->m_Params, sizeof(pCommand->m_Params)))
		return false;
	BindDescriptorSet(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, ParamSet, UniDescrSet.m_Descriptor);
	PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, m.data(), 0.0f);
	DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, 6, 1, 0, 0, 0);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderProceduralRing(const CCommandBuffer::SCommand_RenderProceduralRing *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
{
	if(!m_ProceduralRingPipelineValid)
		return true;

	std::array<float, (size_t)4 * 2> m;
	GetStateMatrix(pCommand->m_State, m);

	bool IsTextured;
	size_t BlendModeIndex;
	size_t DynamicIndex;
	size_t AddressModeIndex;
	GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
	(void)IsTextured;
	(void)AddressModeIndex;
	auto &PipeLayout = GetPipeLayout(m_ProceduralRingPipeline, false, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetPipeline(m_ProceduralRingPipeline, false, BlendModeIndex, DynamicIndex);

	VkCommandBuffer *pCommandBuffer;
	if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
		return false;
	auto &CommandBuffer = *pCommandBuffer;
	BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine, pCommand->m_State);

	VkBuffer VKBuffer;
	SDeviceMemoryBlock VKBufferMem;
	size_t BufferOff = 0;
	if(!CreateStreamVertexBuffer(ExecBuffer.m_ThreadIndex, VKBuffer, VKBufferMem, BufferOff, pCommand->m_pVertices, sizeof(CCommandBuffer::SVertex) * pCommand->m_PrimCount * 4))
		return false;
	BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, VKBuffer, (VkDeviceSize)BufferOff);
	BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

	SDeviceDescriptorSet UniDescrSet;
	if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, true, UniDescrSet, 1, &pCommand->m_RingParams, sizeof(pCommand->m_RingParams)))
		return false;
	BindDescriptorSet(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, 0, UniDescrSet.m_Descriptor);
	PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, m.data(), 0.0f);
	DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, 6, 1, 0, 0, 0);
	return true;
}

inline bool CCommandProcessorFragment_Vulkan::Cmd_RenderProceduralEntityBatch(const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
{
	if(!m_ProceduralEntityBatchPipelineValid)
		return true;

	std::array<float, (size_t)4 * 2> m;
	GetStateMatrix(pCommand->m_State, m);

	bool IsTextured;
	size_t BlendModeIndex;
	size_t DynamicIndex;
	size_t AddressModeIndex;
	GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
	(void)IsTextured;
	(void)AddressModeIndex;
	auto &PipeLayout = GetPipeLayout(m_ProceduralEntityBatchPipeline, false, BlendModeIndex, DynamicIndex);
	auto &PipeLine = GetPipeline(m_ProceduralEntityBatchPipeline, false, BlendModeIndex, DynamicIndex);

	VkCommandBuffer *pCommandBuffer;
	if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
		return false;
	auto &CommandBuffer = *pCommandBuffer;
	BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine, pCommand->m_State);

	VkBuffer VKBuffer;
	SDeviceMemoryBlock VKBufferMem;
	size_t BufferOff = 0;
	if(!CreateStreamVertexBuffer(ExecBuffer.m_ThreadIndex, VKBuffer, VKBufferMem, BufferOff, pCommand->m_pVertices, sizeof(CCommandBuffer::SVertex) * pCommand->m_PrimCount * 4))
		return false;
	BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, VKBuffer, (VkDeviceSize)BufferOff);
	BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

	SDeviceDescriptorSet UniDescrSet;
	if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, true, UniDescrSet, 1, &pCommand->m_Params, sizeof(pCommand->m_Params)))
		return false;
	BindDescriptorSet(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, 0, UniDescrSet.m_Descriptor);
	PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, m.data(), 0.0f);
	DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, pCommand->m_PrimCount * 6, 1, 0, 0, 0);
	return true;
}

inline int CCommandProcessorFragment_Vulkan::InitQmPipelines()
{
	m_LastPipelineCreateResult = VK_SUCCESS;
	// ==== QmVulkan 扩展管线：增强效果与核心 UI AA 分开创建 ====
	m_QmMediaIslandSdfPipelineValid = false;
	m_QmRoundedRectSdfPipelineValid = false;
	m_QmRoundedRectSdfTexturePipelineValid = false;
	m_ProceduralRingPipelineValid = false;
	m_ProceduralEntityBatchPipelineValid = false;
	m_GaussianBlurPipelineValid = false;
	// 圆角 SDF 是普通 UI 的核心 AA 路径，不能随增强渲染开关一起停用：
	// 关闭后 UI 会退回几何圆角，只能依赖全屏 FSAA 补边，既贵又与模糊捕获冲突。
	m_QmRoundedRectSdfPipelineValid = CreateRoundedRectSdfGraphicsPipeline("shader/vulkan/rounded_rect_sdf.vert.spv", "shader/vulkan/rounded_rect_sdf.frag.spv");
	if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
		return -1;
	if(!m_QmRoundedRectSdfPipelineValid)
	{
		m_RoundedRectSdfPipeline.Destroy(m_VKDevice);
		SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED, "Rounded-rect SDF pipeline unavailable, falling back to geometry.");
	}
	// 圆角容器放图的纹理变体：失败只影响「圆角里放图」这条能力位，
	// 普通圆角控件继续走上面那条无纹理管线。
	if(m_QmRoundedRectSdfPipelineValid)
	{
		m_QmRoundedRectSdfTexturePipelineValid = CreateRoundedRectSdfTextureGraphicsPipeline("shader/vulkan/rounded_rect_sdf.vert.spv", "shader/vulkan/rounded_rect_sdf_textured.frag.spv");
		if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
			return -1;
		if(!m_QmRoundedRectSdfTexturePipelineValid)
			m_RoundedRectSdfTexturePipeline.Destroy(m_VKDevice);
	}
	if(m_pBackendCapabilities != nullptr)
	{
		m_pBackendCapabilities->m_RoundedRectSdfTexture.store(m_QmRoundedRectSdfTexturePipelineValid, std::memory_order_release);
		// 交换链重建也要发布纯色管线的结果，失败后前端才能改用几何绘制。
		m_pBackendCapabilities->m_RoundedRectSdf.store(m_QmRoundedRectSdfPipelineValid, std::memory_order_release);
	}
	if(QmEnhancedShouldLoad())
	{
		// SDF 常驻：Media Island 与圆角使用同一类自定义管线，失败只回退几何，不关闭 SDF。
		m_QmMediaIslandSdfPipelineValid = CreateMediaIslandSdfGraphicsPipeline("shader/vulkan/media_island_sdf.vert.spv", "shader/vulkan/media_island_sdf.frag.spv");
		if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
			return -1;
		if(!m_QmMediaIslandSdfPipelineValid)
		{
			m_MediaIslandSdfPipeline.Destroy(m_VKDevice);
			QmEnhancedMarkDisabled(qm_vulkan_ext::EDisableReason::PIPELINE_CREATE_FAILED);
		}
		if(!m_QmEnhancedSessionDisabled && g_Config.m_QmEnhancedProceduralRing)
		{
			m_ProceduralRingPipelineValid = CreateProceduralRingGraphicsPipeline("shader/vulkan/procedural_ring.vert.spv", "shader/vulkan/procedural_ring.frag.spv");
			SyncProceduralRingCapability();
			if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
				return -1;
			if(!m_ProceduralRingPipelineValid)
			{
				m_ProceduralRingPipeline.Destroy(m_VKDevice);
				if(m_ProceduralRingPipelineRequired)
				{
					SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Recreating the procedural ring pipeline failed.");
					return -1;
				}
				SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED, "Procedural ring pipeline unavailable, falling back to geometry.");
			}
			else
			{
				m_ProceduralRingPipelineRequired = true;
			}
		}
		else
		{
			SyncProceduralRingCapability();
		}
		if(!m_QmEnhancedSessionDisabled)
		{
			m_ProceduralEntityBatchPipelineValid = CreateProceduralEntityBatchGraphicsPipeline("shader/vulkan/procedural_entities.vert.spv", "shader/vulkan/procedural_entities.frag.spv");
			SyncProceduralEntityBatchCapability();
			if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
				return -1;
			if(!m_ProceduralEntityBatchPipelineValid)
			{
				m_ProceduralEntityBatchPipeline.Destroy(m_VKDevice);
				if(m_ProceduralEntityBatchPipelineRequired)
				{
					SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Recreating the procedural entity batch pipeline failed.");
					return -1;
				}
				SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED, "Procedural entity batch pipeline unavailable, falling back to geometry.");
			}
			else
			{
				m_ProceduralEntityBatchPipelineRequired = true;
			}
		}
		else
		{
			SyncProceduralEntityBatchCapability();
		}
	}
	else
	{
		SyncProceduralRingCapability();
		SyncProceduralEntityBatchCapability();
	}
	// 背景模糊独立于 SDF/圆环增强模式，管线预备好后由 UI 总开关即时控制。
	m_GaussianBlurPipelineValid = CreateGaussianBlurGraphicsPipeline("shader/vulkan/gaussian_blur.vert.spv", "shader/vulkan/gaussian_blur.frag.spv");
	if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
		return -1;
	if(!m_GaussianBlurPipelineValid)
	{
		m_GaussianBlurPipeline.Destroy(m_VKDevice);
		SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED, "Gaussian blur pipeline unavailable, falling back to unblurred rendering.");
	}

	m_Render3DPipelinesValid = CreateRender3DGraphicsPipelines();
	if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
		return -1;
	if(!m_Render3DPipelinesValid)
	{
		for(auto &aaCull : m_aaaRender3DPipelines)
			for(auto &aDepth : aaCull)
				for(auto &Pipe : aDepth)
					Pipe.Destroy(m_VKDevice);
		SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED, "3D mesh pipeline unavailable, disabling 3D viewport.");
	}
	if(m_pBackendCapabilities != nullptr)
		m_pBackendCapabilities->m_Render3D.store(m_Render3DPipelinesValid && SupportsRenderTargetDepth(), std::memory_order_release);

	return 0;
}

inline void CCommandProcessorFragment_Vulkan::CleanupQmPipelines()
{
	m_MediaIslandSdfPipeline.Destroy(m_VKDevice);
	m_RoundedRectSdfPipeline.Destroy(m_VKDevice);
	m_QmMediaIslandSdfPipelineValid = false;
	m_QmRoundedRectSdfPipelineValid = false;
	m_RoundedRectSdfTexturePipeline.Destroy(m_VKDevice);
	m_QmRoundedRectSdfTexturePipelineValid = false;
	m_ProceduralRingPipeline.Destroy(m_VKDevice);
	m_ProceduralRingPipelineValid = false;
	SyncProceduralRingCapability();
	m_ProceduralEntityBatchPipeline.Destroy(m_VKDevice);
	m_ProceduralEntityBatchPipelineValid = false;
	SyncProceduralEntityBatchCapability();
	m_GaussianBlurPipeline.Destroy(m_VKDevice);
	m_GaussianBlurPipelineValid = false;
	for(auto &aaCull : m_aaaRender3DPipelines)
		for(auto &aDepth : aaCull)
			for(auto &Pipe : aDepth)
				Pipe.Destroy(m_VKDevice);
	m_Render3DPipelinesValid = false;
	if(m_pBackendCapabilities != nullptr)
		m_pBackendCapabilities->m_Render3D.store(false, std::memory_order_release);
}

inline void CCommandProcessorFragment_Vulkan::RegisterQmPipelineCommands()
{
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_MEDIA_ISLAND_SDF)] = {true, [this](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) { Cmd_RenderMediaIslandSdf_FillExecuteBuffer(ExecBuffer, static_cast<const CCommandBuffer::SCommand_RenderMediaIslandSdf *>(pBaseCommand)); }, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderMediaIslandSdf(static_cast<const CCommandBuffer::SCommand_RenderMediaIslandSdf *>(pBaseCommand), ExecBuffer); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_ROUNDED_RECT_SDF)] = {true, [this](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) { Cmd_RenderRoundedRectSdf_FillExecuteBuffer(ExecBuffer, static_cast<const CCommandBuffer::SCommand_RenderRoundedRectSdf *>(pBaseCommand)); }, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderRoundedRectSdf(static_cast<const CCommandBuffer::SCommand_RenderRoundedRectSdf *>(pBaseCommand), ExecBuffer); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_PROCEDURAL_RING)] = {true, [this](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) { Cmd_RenderProceduralRing_FillExecuteBuffer(ExecBuffer, static_cast<const CCommandBuffer::SCommand_RenderProceduralRing *>(pBaseCommand)); }, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderProceduralRing(static_cast<const CCommandBuffer::SCommand_RenderProceduralRing *>(pBaseCommand), ExecBuffer); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_RENDER_PROCEDURAL_ENTITY_BATCH)] = {true, [this](SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand *pBaseCommand) { Cmd_RenderProceduralEntityBatch_FillExecuteBuffer(ExecBuffer, static_cast<const CCommandBuffer::SCommand_RenderProceduralEntityBatch *>(pBaseCommand)); }, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &ExecBuffer) { return Cmd_RenderProceduralEntityBatch(static_cast<const CCommandBuffer::SCommand_RenderProceduralEntityBatch *>(pBaseCommand), ExecBuffer); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_CREATE_MESH_3D)] = {false, [](SRenderCommandExecuteBuffer &, const CCommandBuffer::SCommand *) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &) { return Cmd_CreateMesh3D(static_cast<const CCommandBuffer::SCommand_CreateMesh3D *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_DELETE_MESH_3D)] = {false, [](SRenderCommandExecuteBuffer &, const CCommandBuffer::SCommand *) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &) { return Cmd_DeleteMesh3D(static_cast<const CCommandBuffer::SCommand_DeleteMesh3D *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_BEGIN_3D)] = {false, [](SRenderCommandExecuteBuffer &, const CCommandBuffer::SCommand *) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &) { return Cmd_Begin3D(static_cast<const CCommandBuffer::SCommand_Begin3D *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_DRAW_MESH_3D)] = {false, [](SRenderCommandExecuteBuffer &, const CCommandBuffer::SCommand *) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &) { return Cmd_DrawMesh3D(static_cast<const CCommandBuffer::SCommand_DrawMesh3D *>(pBaseCommand)); }};
	m_aCommandCallbacks[CommandBufferCMDOff(CCommandBuffer::CMD_END_3D)] = {false, [](SRenderCommandExecuteBuffer &, const CCommandBuffer::SCommand *) {}, [this](const CCommandBuffer::SCommand *pBaseCommand, SRenderCommandExecuteBuffer &) { return Cmd_End3D(static_cast<const CCommandBuffer::SCommand_End3D *>(pBaseCommand)); }};
}

#endif
