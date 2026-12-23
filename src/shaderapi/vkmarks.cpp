// An editor's marks: a mesh's faces, edges and vertices drawn over it in their own colours, from the world meshes'
// buffers

#include "vkdevice.h"
#include "marks_FACES_vert.h"
#include "marks_FACES_frag.h"
#include "marks_LINES_vert.h"
#include "marks_LINES_frag.h"
#include "marks_DOTS_vert.h"
#include "marks_DOTS_frag.h"

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

// marks.vert's
struct MarkConstants_t
{
	float toClip[16];
	float pixel[2];
	float size;
	float nearer;
	float push;
	float fade;
	int reversed;
	int linear;
};

void CVkDevice::DestroyMarks()
{
	for ( MarkPipeline_t &p : m_MarkPipelines )
		vkDestroyPipeline( m_Device, p.pipeline, nullptr );
	m_MarkPipelines.RemoveAll();
	for ( auto &stages : m_MarkModules )
	{
		for ( VkShaderModule &module : stages )
		{
			if ( module )
				vkDestroyShaderModule( m_Device, module, nullptr );
			module = VK_NULL_HANDLE;
		}
	}
	if ( m_MarkLayout )
		vkDestroyPipelineLayout( m_Device, m_MarkLayout, nullptr );
	m_MarkLayout = VK_NULL_HANDLE;
}

VkPipeline CVkDevice::MarkPipeline( int nKind, VkFormat color, VkFormat depth, bool bStencil, uint32_t nSamples )
{
	for ( const MarkPipeline_t &p : m_MarkPipelines )
	{
		if ( p.kind == nKind && p.color == color && p.depth == depth && p.samples == nSamples )
			return p.pipeline;
	}
	if ( !m_MarkLayout )
	{
		const VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( MarkConstants_t ) };
		VkPipelineLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		ci.pushConstantRangeCount = 1;
		ci.pPushConstantRanges = &range;
		if ( vkCreatePipelineLayout( m_Device, &ci, nullptr, &m_MarkLayout ) != VK_SUCCESS )
			return VK_NULL_HANDLE;
	}
	static const struct { const uint32_t *code; size_t size; } shaders[GMX_MARK_KINDS][2] = {
		{ { g_MarksFACESVS, sizeof( g_MarksFACESVS ) }, { g_MarksFACESPS, sizeof( g_MarksFACESPS ) } },
		{ { g_MarksLINESVS, sizeof( g_MarksLINESVS ) }, { g_MarksLINESPS, sizeof( g_MarksLINESPS ) } },
		{ { g_MarksDOTSVS, sizeof( g_MarksDOTSVS ) }, { g_MarksDOTSPS, sizeof( g_MarksDOTSPS ) } },
	};
	VkPipelineShaderStageCreateInfo stages[2] = {};
	for ( int i = 0; i < 2; i++ )
	{
		VkShaderModule &module = m_MarkModules[nKind][i];
		if ( !module )
		{
			VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
			ci.codeSize = shaders[nKind][i].size;
			ci.pCode = shaders[nKind][i].code;
			if ( vkCreateShaderModule( m_Device, &ci, nullptr, &module ) != VK_SUCCESS )
				return VK_NULL_HANDLE;
		}
		stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
		stages[i].module = module;
		stages[i].pName = "main";
	}

	const VkVertexInputBindingDescription binding = { 0, (uint32_t)( nKind == GMX_MARK_LINES ? 2 : 1 ) * sizeof( GmxMark ),
		nKind == GMX_MARK_FACES ? VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE };
	const VkVertexInputAttributeDescription attributes[4] = {
		{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
		{ 1, 0, VK_FORMAT_B8G8R8A8_UNORM, offsetof( GmxMark, color ) },
		{ 2, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof( GmxMark ) },
		{ 3, 0, VK_FORMAT_B8G8R8A8_UNORM, sizeof( GmxMark ) + offsetof( GmxMark, color ) },
	};
	VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &binding;
	vi.vertexAttributeDescriptionCount = nKind == GMX_MARK_LINES ? 4 : 2;
	vi.pVertexAttributeDescriptions = attributes;
	VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vp.viewportCount = 1;
	vp.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rast = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rast.polygonMode = VK_POLYGON_MODE_FILL;
	rast.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = (VkSampleCountFlagBits)nSamples;
	VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	VkPipelineColorBlendAttachmentState att = {};
	att.blendEnable = VK_TRUE;
	att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
	att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	att.colorWriteMask = 0xF;
	VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cb.attachmentCount = 1;
	cb.pAttachments = &att;
	static const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
		VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
		VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE };
	VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = ARRAYSIZE( dyn );
	dy.pDynamicStates = dyn;
	VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
	rci.colorAttachmentCount = 1;
	rci.pColorAttachmentFormats = &color;
	rci.depthAttachmentFormat = depth;
	if ( bStencil )
		rci.stencilAttachmentFormat = depth;
	VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gci.pNext = &rci;
	gci.stageCount = 2;
	gci.pStages = stages;
	gci.pVertexInputState = &vi;
	gci.pInputAssemblyState = &ia;
	gci.pViewportState = &vp;
	gci.pRasterizationState = &rast;
	gci.pMultisampleState = &ms;
	gci.pDepthStencilState = &ds;
	gci.pColorBlendState = &cb;
	gci.pDynamicState = &dy;
	gci.layout = m_MarkLayout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	if ( vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &pipeline ) != VK_SUCCESS )
		Warning( "vk13: couldn't make the marks' pipeline\n" );
	m_MarkPipelines.AddToTail( { nKind, color, depth, nSamples, pipeline } );
	return pipeline;
}

void CVkDevice::DrawMarks( const GmxMarkDraw *pDraws, int nDraws )
{
	VK_LOCK();
	if ( nDraws <= 0 || !m_pRenderTargets[0] )
		return;
	BeginRendering();
	VkCommandBuffer cmd = Cmd();
	const VkFormatInfo_t *pInfo = m_pRenderTargets[0]->Texture()->Info();
	const bool bLinear = m_bRenderingSRGB && pInfo->srgb;
	const VkFormatInfo_t *pDepth = m_bRenderingDepth ? m_pDepthStencil->Texture()->Info() : nullptr;
	const int nTargetSamples = m_pRenderTargets[0]->Texture()->m_MultiSample;
	const uint32_t nSamples = nTargetSamples >= D3DMULTISAMPLE_2_SAMPLES ? nTargetSamples : 1;
	const bool bReversed = IsDepthReversed();
	const float flWidth = (float)MAX( 1u, m_Viewport.Width ), flHeight = (float)MAX( 1u, m_Viewport.Height );

	int nBound = -1, nBlock = -1;
	for ( int i = 0; i < nDraws; i++ )
	{
		const GmxMarkDraw &d = pDraws[i];
		if ( d.kind != nBound )
		{
			VkPipeline pipeline = MarkPipeline( d.kind, bLinear ? pInfo->srgb : pInfo->format, pDepth ? pDepth->format : VK_FORMAT_UNDEFINED, pDepth && pDepth->stencil, nSamples );
			if ( !pipeline )
				continue;
			vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
			if ( nBound < 0 )
			{
				const VkViewport viewport = { (float)m_Viewport.X, (float)m_Viewport.Y + flHeight, flWidth, -flHeight, 0.0f, 1.0f };
				vkCmdSetViewport( cmd, 0, 1, &viewport );
				const VkRect2D scissor = { { (int32_t)m_Viewport.X, (int32_t)m_Viewport.Y },
					{ MIN( m_Viewport.Width, m_RenderSize.width - MIN( m_RenderSize.width, m_Viewport.X ) ), MIN( m_Viewport.Height, m_RenderSize.height - MIN( m_RenderSize.height, m_Viewport.Y ) ) } };
				vkCmdSetScissor( cmd, 0, 1, &scissor );
				vkCmdSetCullMode( cmd, VK_CULL_MODE_NONE );
				vkCmdSetFrontFace( cmd, VK_FRONT_FACE_CLOCKWISE );
				vkCmdSetPrimitiveTopology( cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST );
				vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
				vkCmdSetDepthCompareOp( cmd, bReversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL );
				vkCmdSetStencilTestEnable( cmd, VK_FALSE );
				vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
			}
			nBound = d.kind;
		}
		if ( d.block != nBlock )
		{
			const VkDeviceSize zero = 0;
			vkCmdBindVertexBuffers( cmd, 0, 1, &m_WorldBlocks[d.block].buffer, &zero );
			nBlock = d.block;
		}
		vkCmdSetDepthTestEnable( cmd, !d.over && pDepth );
		MarkConstants_t c;
		memcpy( c.toClip, d.toClip, sizeof( c.toClip ) );
		c.pixel[0] = 2.0f / flWidth;
		c.pixel[1] = 2.0f / flHeight;
		c.size = d.size;
		c.nearer = d.nearer;
		c.push = d.push;
		c.fade = d.fade;
		c.reversed = bReversed;
		c.linear = bLinear;
		vkCmdPushConstants( cmd, m_MarkLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( c ), &c );
		if ( d.kind == GMX_MARK_FACES )
			vkCmdDraw( cmd, d.count, 1, d.first, 0 );
		else if ( d.kind == GMX_MARK_LINES )
			vkCmdDraw( cmd, 6, d.count / 2, 0, d.first / 2 );
		else
			vkCmdDraw( cmd, 6, d.count, 0, d.first );
	}
	// what the material system draws next sets everything again
	m_bStateLost = true;
	DrawRecorded();
}
