// Plants' leaves as the sun sees them. A shadow map only has whether something's in the way, and a leaf smaller than its texels is
// or isn't from one turn of the sun to the next. Here they're added up as how much light they take and where, which is smooth.
// A layer goes with each of the first cascades, half as many texels across and 1024 at most

#include "vkdevice.h"
#include <vk_mem_alloc.h>

#include "leaves_vert.h"
#include "leaves_frag.h"

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

// How spread out they are is a small part of what's added up, a half's rounding shows in it
static const VkFormat LEAF_FORMAT = VK_FORMAT_R32G32B32A32_SFLOAT;
static const uint32_t LEAF_SMALLEST = 512;
// gmx_sun.slang's
static const float LEAVES_MIDDLE = 65535.0f;

// leaves.glsl's
struct LeafConstants_t
{
	float rows[3][4];
	float eye[4];
};

// Which of the sun's cascades is being drawn into, or -1
int CVkDevice::SunCascadeTarget() const
{
	if ( !m_bRenderingDepth || ( m_pLampDepth && m_pDepthStencil->Texture() == m_pLampDepth ) )
		return -1;
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
	{
		if ( m_pGmxCascadeTargets[i] && m_pDepthStencil->Texture() == m_pGmxCascadeTargets[i] )
			return i;
	}
	return -1;
}

// How many of the first cascades a draw reads have their leaves apart
int CVkDevice::LeafCascades() const
{
	int n = 0;
	while ( m_GmxSun.mode[3] > 0.5f && n < LEAF_LAYERS && m_pGmxCascades[n] && m_pGmxCascades[n] == m_pLeavesOf[n] )
		n++;
	return n;
}

bool CVkDevice::InitLeaves()
{
	if ( m_bLeavesTried )
		return m_LeafPipeline != VK_NULL_HANDLE;
	m_bLeavesTried = true;
	VkFormatProperties format;
	vkGetPhysicalDeviceFormatProperties( m_Physical, LEAF_FORMAT, &format );
	const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
	if ( ( format.optimalTilingFeatures & needed ) != needed || !m_PlantPipeline )
		return false;
	VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT };
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = 1;
	lci.pBindings = &b;
	const VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( LeafConstants_t ) };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pSetLayouts = &m_LeafSetLayout;
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_LeafSetLayout ) != VK_SUCCESS || vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_LeafLayout ) != VK_SUCCESS )
		return false;

	VkPipelineShaderStageCreateInfo stages[2] = {};
	const struct { const uint32_t *code; size_t size; } shaders[2] = { { g_LeavesVS, sizeof( g_LeavesVS ) }, { g_LeavesPS, sizeof( g_LeavesPS ) } };
	for ( int i = 0; i < 2; i++ )
	{
		VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		ci.codeSize = shaders[i].size;
		ci.pCode = shaders[i].code;
		stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
		stages[i].pName = "main";
		vkCreateShaderModule( m_Device, &ci, nullptr, &stages[i].module );
	}
	const VkVertexInputBindingDescription streams[2] = { { WORLD_STREAM, sizeof( GmxWorldVertex ), VK_VERTEX_INPUT_RATE_VERTEX }, { WORLD_OFFSET_STREAM, 4 * sizeof( float ), VK_VERTEX_INPUT_RATE_INSTANCE } };
	const VkVertexInputAttributeDescription inputs[3] = { { 0, WORLD_STREAM, VK_FORMAT_R32G32B32_SFLOAT, offsetof( GmxWorldVertex, position ) },
		{ 1, WORLD_STREAM, VK_FORMAT_R32G32_SFLOAT, offsetof( GmxWorldVertex, uv ) }, { 2, WORLD_OFFSET_STREAM, VK_FORMAT_R32G32B32A32_SFLOAT, 0 } };
	VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vi.vertexBindingDescriptionCount = ARRAYSIZE( streams );
	vi.pVertexBindingDescriptions = streams;
	vi.vertexAttributeDescriptionCount = ARRAYSIZE( inputs );
	vi.pVertexAttributeDescriptions = inputs;
	VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vp.viewportCount = vp.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rast = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rast.polygonMode = VK_POLYGON_MODE_FILL;
	rast.cullMode = VK_CULL_MODE_NONE;
	rast.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineColorBlendAttachmentState att = {};
	att.blendEnable = VK_TRUE;
	att.srcColorBlendFactor = att.dstColorBlendFactor = att.srcAlphaBlendFactor = att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	att.colorWriteMask = 0xF;
	VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cb.attachmentCount = 1;
	cb.pAttachments = &att;
	const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE };
	VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = ARRAYSIZE( dyn );
	dy.pDynamicStates = dyn;
	VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
	rci.colorAttachmentCount = 1;
	rci.pColorAttachmentFormats = &LEAF_FORMAT;
	VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gci.pNext = &rci;
	gci.stageCount = 2;
	gci.pStages = stages;
	gci.pVertexInputState = &vi;
	gci.pInputAssemblyState = &ia;
	gci.pViewportState = &vp;
	gci.pRasterizationState = &rast;
	gci.pMultisampleState = &ms;
	gci.pColorBlendState = &cb;
	gci.pDynamicState = &dy;
	gci.layout = m_LeafLayout;
	if ( vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &m_LeafPipeline ) != VK_SUCCESS )
		m_LeafPipeline = VK_NULL_HANDLE;
	for ( VkPipelineShaderStageCreateInfo &stage : stages )
		vkDestroyShaderModule( m_Device, stage.module, nullptr );
	return m_LeafPipeline != VK_NULL_HANDLE;
}

// A cascade is made anew, its leaves too
void CVkDevice::ClearLeaves( int nCascade )
{
	if ( nCascade < 0 || nCascade >= LEAF_LAYERS )
		return;
	CVkTexture *pCascade = m_pDepthStencil->Texture();
	if ( m_pLeavesOf[nCascade] == pCascade && m_GmxSun.mode[3] < 0.5f )
		m_pLeavesOf[nCascade] = nullptr;
	if ( m_GmxSun.mode[3] < 0.5f || !InitLeaves() )
		return;
	int nMap = 0;
	while ( nMap + 1 < LEAF_SIZES && ( LEAF_SMALLEST << nMap ) * 2 < m_pDepthStencil->Width() )
		nMap++;
	LeafMap_t &map = m_LeafMaps[nMap];
	if ( !map.image.view )
	{
		const uint32_t nTexels = LEAF_SMALLEST << nMap;
		if ( map.image.image || !MakeAirImage( map.image, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LEAF_FORMAT, nTexels, nTexels, 1, LEAF_LAYERS, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) )
			return;
		for ( uint32_t i = 0; i < LEAF_LAYERS; i++ )
		{
			VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
			vci.image = map.image.image;
			vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
			vci.format = LEAF_FORMAT;
			vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, i, 1 };
			vkCreateImageView( m_Device, &vci, nullptr, &map.layers[i] );
		}
		WriteLampSets( 4 * ( nMap + 1 ) );
	}
	if ( nMap != m_nLeafMap )
	{
		m_nLeafMap = nMap;
		memset( m_pLeavesOf, 0, sizeof( m_pLeavesOf ) );
		m_nLeavesOld = 0;
		m_bLampViewSet = true;
	}
	m_pLeavesOf[nCascade] = pCascade;
	m_nLeavesOld |= 1u << nCascade;
}

// Cascades without a plant in them have empty layers
void CVkDevice::FillLeaves()
{
	for ( int i = 0; i < LEAF_LAYERS && m_nLeavesOld; i++ )
	{
		if ( m_nLeavesOld & ( 1u << i ) )
		{
			OpenLeaves( i );
			EndLeaves();
		}
	}
}

// Only what draws waits for what draws, a frame's other work goes on
void CVkDevice::LeafBarrier( bool bDrawn )
{
	const VkPipelineStageFlags2 reads = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, writes = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
	b.srcStageMask = bDrawn ? writes : reads | writes;
	b.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
	b.dstStageMask = bDrawn ? reads | writes : writes;
	b.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | ( bDrawn ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0 );
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &b;
	vkCmdPipelineBarrier2( Cmd(), &dep );
}

void CVkDevice::OpenLeaves( int nCascade )
{
	EndRendering();
	const uint32_t nTexels = LEAF_SMALLEST << m_nLeafMap;
	VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
	color.imageView = m_LeafMaps[m_nLeafMap].layers[nCascade];
	color.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	color.loadOp = m_nLeavesOld & ( 1u << nCascade ) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	ri.renderArea.extent = { nTexels, nTexels };
	ri.layerCount = 1;
	ri.colorAttachmentCount = 1;
	ri.pColorAttachments = &color;
	LeafBarrier( false );
	GpuPassStart( "leaves %u", nTexels );
	vkCmdBeginRendering( Cmd(), &ri );
	m_nLeavesOld &= ~( 1u << nCascade );
	m_nLeafDraws = nCascade;
}

// The batch's plants into the cascade's layer. It stays open for the next batch
void CVkDevice::DrawLeaves( int nCascade )
{
	if ( !m_pTextures[0] || m_pTextures[0]->IsHostOnly() || m_pTextures[0]->GetType() != D3DRTYPE_TEXTURE )
		return;
	const uint32_t nTexels = LEAF_SMALLEST << m_nLeafMap;
	if ( m_pTextures[0]->m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL )
	{
		EndRendering();
		Transition( m_pTextures[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
	if ( m_nLeafDraws != nCascade )
	{
		OpenLeaves( nCascade );
		VkCommandBuffer cmd = Cmd();
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_LeafPipeline );
		const VkViewport viewport = { 0.0f, 0.0f, (float)nTexels, (float)nTexels, 0.0f, 1.0f };
		vkCmdSetViewport( cmd, 0, 1, &viewport );
		const VkRect2D all = { {}, { nTexels, nTexels } };
		vkCmdSetScissor( cmd, 0, 1, &all );
		LeafConstants_t c = {};
		memcpy( c.rows, m_GmxSun.cascades[nCascade], sizeof( c.rows ) );
		// along the light in units, from the cascade's middle
		float *pAlong = c.rows[2];
		const float flUnits = 1.0f / sqrtf( pAlong[0] * pAlong[0] + pAlong[1] * pAlong[1] + pAlong[2] * pAlong[2] );
		for ( int i = 0; i < 4; i++ )
			pAlong[i] *= flUnits;
		pAlong[3] -= LEAVES_MIDDLE + 0.5f * m_GmxSun.texel[nCascade] / m_GmxSun.quality[0];
		memcpy( c.eye, m_PlantEye, sizeof( m_PlantEye ) );
		vkCmdPushConstants( cmd, m_LeafLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( c ), &c );
	}
	VkCommandBuffer cmd = Cmd();
	const VkDescriptorImageInfo image = { Sampler( 0, false, false ), m_pTextures[0]->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
	w.descriptorCount = 1;
	w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	w.pImageInfo = &image;
	m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_LeafLayout, 0, 1, &w );
	DrawPlantParts( cmd );
	DrawRecorded();
}

void CVkDevice::EndLeaves()
{
	if ( m_nLeafDraws < 0 )
		return;
	m_nLeafDraws = -1;
	vkCmdEndRendering( m_Cmd );
	GpuPassEnd();
	LeafBarrier( true );
	m_bStateLost = m_bDrawStateSet = true;
}

void CVkDevice::ShutdownLeaves()
{
	for ( LeafMap_t &map : m_LeafMaps )
	{
		for ( VkImageView view : map.layers )
		{
			if ( view )
				DestroyLater( view );
		}
		FreeAirImage( map.image );
		map = {};
	}
	if ( m_LeafPipeline )
		vkDestroyPipeline( m_Device, m_LeafPipeline, nullptr );
	if ( m_LeafLayout )
		vkDestroyPipelineLayout( m_Device, m_LeafLayout, nullptr );
	if ( m_LeafSetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_LeafSetLayout, nullptr );
	m_LeafPipeline = VK_NULL_HANDLE;
	m_LeafLayout = VK_NULL_HANDLE;
	m_LeafSetLayout = VK_NULL_HANDLE;
	memset( m_pLeavesOf, 0, sizeof( m_pLeavesOf ) );
	m_nLeafMap = m_nLeafDraws = -1;
	m_nLeavesOld = 0;
	m_bLeavesTried = false;
}
