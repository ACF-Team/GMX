//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: StretchRect into multisampled surfaces, drawn. Blits and resolves can't write into those
//
//=============================================================================//

#include "vkdevice.h"
#include "copy_frag.h"
#include "gamma_vert.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

bool CVkDevice::DrawCopy( CVkSurface *pSrc, const RECT &src, CVkSurface *pDst, const RECT &dst, bool bLinear )
{
	VK_LOCK();
	if ( m_bLost )
		return true;
	CVkTexture *pS = pSrc->Texture(), *pD = pDst->Texture();
	// only a whole texture has a view to read it by
	if ( pS->Info()->depth || pD->Info()->depth || pS->GetType() != D3DRTYPE_TEXTURE || pSrc->Level() || !InitGamma() )
		return false;

	const VkFormat format = pD->Info()->format;
	const uint32_t nSamples = pD->m_MultiSample;
	VkPipeline pipeline = VK_NULL_HANDLE;
	for ( const CopyPipeline_t &p : m_CopyPipelines )
	{
		if ( p.format == format && p.samples == nSamples )
			pipeline = p.pipeline;
	}
	if ( !pipeline )
	{
		VkPipelineShaderStageCreateInfo stages[2] = {};
		const struct { const uint32_t *code; size_t size; } shaders[2] = { { g_GammaVS, sizeof( g_GammaVS ) }, { g_CopyPS, sizeof( g_CopyPS ) } };
		for ( int i = 0; i < 2; i++ )
		{
			VkShaderModuleCreateInfo mci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
			mci.codeSize = shaders[i].size;
			mci.pCode = shaders[i].code;
			stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
			stages[i].pName = "main";
			vkCreateShaderModule( m_Device, &mci, nullptr, &stages[i].module );
		}
		VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
		vp.viewportCount = vp.scissorCount = 1;
		VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
		rs.polygonMode = VK_POLYGON_MODE_FILL;
		rs.cullMode = VK_CULL_MODE_NONE;
		rs.lineWidth = 1.0f;
		VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
		ms.rasterizationSamples = (VkSampleCountFlagBits)nSamples;
		VkPipelineColorBlendAttachmentState att = {};
		att.colorWriteMask = 0xF;
		VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
		cb.attachmentCount = 1;
		cb.pAttachments = &att;
		const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
		ds.dynamicStateCount = 2;
		ds.pDynamicStates = dyn;
		VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
		ri.colorAttachmentCount = 1;
		ri.pColorAttachmentFormats = &format;
		VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
		gci.pNext = &ri;
		gci.stageCount = 2;
		gci.pStages = stages;
		gci.pVertexInputState = &vi;
		gci.pInputAssemblyState = &ia;
		gci.pViewportState = &vp;
		gci.pRasterizationState = &rs;
		gci.pMultisampleState = &ms;
		gci.pColorBlendState = &cb;
		gci.pDynamicState = &ds;
		gci.layout = m_GammaLayout;
		VkResult res = stages[0].module && stages[1].module ? vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &pipeline ) : VK_ERROR_UNKNOWN;
		for ( const VkPipelineShaderStageCreateInfo &stage : stages )
		{
			if ( stage.module )
				vkDestroyShaderModule( m_Device, stage.module, nullptr );
		}
		if ( res != VK_SUCCESS )
		{
			Warning( "vk13: couldn't make the copy pipeline (%d)\n", res );
			return false;
		}
		m_CopyPipelines.AddToTail( { format, nSamples, pipeline } );
	}

	EndRendering();
	Transition( pS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	Transition( pD, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	VkCommandBuffer cmd = Cmd();
	VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
	color.imageView = pD->AttachmentView( pDst->Layer(), pDst->Level(), false );
	color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	ri.renderArea.extent = { pDst->Width(), pDst->Height() };
	ri.layerCount = 1;
	ri.colorAttachmentCount = 1;
	ri.pColorAttachments = &color;
	vkCmdBeginRendering( cmd, &ri );
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );

	VkDescriptorImageInfo image = { m_GammaSamplers[bLinear ? 1 : 0], pS->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &image;
	m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_GammaLayout, 0, 1, &write );
	const float w = (float)pS->Width(), h = (float)pS->Height();
	const float push[4] = { src.left / w, src.top / h, ( src.right - src.left ) / w, ( src.bottom - src.top ) / h };
	vkCmdPushConstants( cmd, m_GammaLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( push ), push );

	const VkViewport viewport = { (float)dst.left, (float)dst.top, (float)( dst.right - dst.left ), (float)( dst.bottom - dst.top ), 0.0f, 1.0f };
	vkCmdSetViewport( cmd, 0, 1, &viewport );
	const LONG x0 = MAX( dst.left, 0L ), y0 = MAX( dst.top, 0L );
	const LONG x1 = MIN( dst.right, (LONG)pDst->Width() ), y1 = MIN( dst.bottom, (LONG)pDst->Height() );
	const VkRect2D scissor = { { x0, y0 }, { (uint32_t)MAX( x1 - x0, 0L ), (uint32_t)MAX( y1 - y0, 0L ) } };
	vkCmdSetScissor( cmd, 0, 1, &scissor );
	vkCmdDraw( cmd, 3, 1, 0, 0 );
	vkCmdEndRendering( cmd );
	m_bStateLost = true;
	return true;
}
