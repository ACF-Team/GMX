// A map's street lamps, as a map of their light seen from above: squares round the eye, each LAMP_WIDER times as wide as the one
// before. A lamp is drawn into one once, as its place comes into it, and a surface reads one place however many lamps there
// are (gmx_lamps.slang)

#include "vkdevice.h"
#include <vk_mem_alloc.h>

#include "lamps_vert.h"
#include "lamps_frag.h"
#include "lamps_keep_comp.h"

#include "tier0/dbg.h"

#include <algorithm>

#include "tier0/memdbgon.h"

// Texels across a square, and how wide the nearest one's are, in units
static const int LAMP_TEXELS = 512, LAMP_WIDER = 2;
static const double LAMP_TEXEL = 64.0;
// How far the eye gets from a square's middle before the square goes along, in texels. Cameras near each other share it as it is
static const int64_t LAMP_SLACK = 32;
// Views whose places are kept, for the frames the card's still on
static const uint32_t LAMP_VIEWS = 256, LAMP_VIEW_SIZE = 256;
static const VkFormat LAMP_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
static_assert( sizeof( GmxLamps_t ) <= LAMP_VIEW_SIZE );

// lamps.vert's
struct LampKind_t
{
	float light[3];
	float high, reach, flux, wallFlux, back;
};
struct LampConstants_t
{
	uint64_t kinds, lamps;
	float corner[2], size[2];
	float texel, amount;
	int distant;
};
// lamps_keep.comp's
struct LampKeep_t
{
	int to[2], size[2];
	int square, distant;
	float slack, brightest;
};
static_assert( sizeof( GmxLamp ) == 16 );

// The set every draw's pipeline can read, before there are any lamps
bool CVkDevice::InitLampSet()
{
	VkDescriptorSetLayoutBinding b[3] = {};
	for ( uint32_t i = 0; i < ARRAYSIZE( b ); i++ )
	{
		b[i].binding = i;
		b[i].descriptorCount = 1;
		b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		b[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
	}
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = ARRAYSIZE( b );
	lci.pBindings = b;
	const VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2 }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 } };
	VkDescriptorPoolCreateInfo pci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = 2;
	pci.poolSizeCount = ARRAYSIZE( sizes );
	pci.pPoolSizes = sizes;
	VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.addressModeU = sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = LAMP_VIEWS * LAMP_VIEW_SIZE;
	bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo info = {};
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_LampSetLayout ) != VK_SUCCESS || vkCreateDescriptorPool( m_Device, &pci, nullptr, &m_LampPool ) != VK_SUCCESS ||
		vkCreateSampler( m_Device, &sci, nullptr, &m_LampSampler ) != VK_SUCCESS || vmaCreateBuffer( m_Allocator, &bi, &ai, &m_LampViews, &m_LampViewsAlloc, &info ) != VK_SUCCESS )
		return false;
	m_pLampViews = (unsigned char *)info.pMappedData;
	memset( m_pLampViews, 0, LAMP_VIEW_SIZE );
	const VkDescriptorSetLayout layouts[2] = { m_LampSetLayout, m_LampSetLayout };
	VkDescriptorSetAllocateInfo di = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	di.descriptorPool = m_LampPool;
	di.descriptorSetCount = 2;
	di.pSetLayouts = layouts;
	if ( vkAllocateDescriptorSets( m_Device, &di, m_LampSets ) != VK_SUCCESS || !MakeAirImage( m_LampNone, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, 1, 1, 1, 1 ) )
		return false;
	WriteLampSet( 0, m_LampNone, m_LampNone );
	return true;
}

void CVkDevice::WriteLampSet( int nSet, const AirImage_t &light, const AirImage_t &from )
{
	const VkDescriptorBufferInfo views = { m_LampViews, 0, sizeof( GmxLamps_t ) };
	const VkDescriptorImageInfo images[2] = { { m_LampSampler, light.view, VK_IMAGE_LAYOUT_GENERAL }, { m_LampSampler, from.view, VK_IMAGE_LAYOUT_GENERAL } };
	VkWriteDescriptorSet writes[3];
	for ( uint32_t i = 0; i < 3; i++ )
	{
		writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		writes[i].dstSet = m_LampSets[nSet];
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		writes[i].pBufferInfo = i ? nullptr : &views;
		writes[i].pImageInfo = i ? &images[i - 1] : nullptr;
	}
	vkUpdateDescriptorSets( m_Device, ARRAYSIZE( writes ), writes, 0, nullptr );
}

void CVkDevice::ShutdownLamps()
{
	for ( AirImage_t *pImage : { &m_LampNone, &m_LampSums[0], &m_LampSums[1], &m_LampLight, &m_LampFrom } )
		FreeAirImage( *pImage );
	if ( m_LampBuffer.buffer )
		DestroyLater( m_LampBuffer.buffer, m_LampBuffer.alloc );
	m_LampBuffer = {};
	for ( VkPipeline pipeline : { m_LampPipeline, m_LampKeepPipeline } )
	{
		if ( pipeline )
			vkDestroyPipeline( m_Device, pipeline, nullptr );
	}
	for ( VkPipelineLayout layout : { m_LampPipelineLayout, m_LampKeepLayout } )
	{
		if ( layout )
			vkDestroyPipelineLayout( m_Device, layout, nullptr );
	}
	if ( m_LampKeepSetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_LampKeepSetLayout, nullptr );
	if ( m_LampViews )
		vmaDestroyBuffer( m_Allocator, m_LampViews, m_LampViewsAlloc );
	if ( m_LampSampler )
		vkDestroySampler( m_Device, m_LampSampler, nullptr );
	if ( m_LampPool )
		vkDestroyDescriptorPool( m_Device, m_LampPool, nullptr );
	if ( m_LampSetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_LampSetLayout, nullptr );
	m_LampPipeline = m_LampKeepPipeline = VK_NULL_HANDLE;
	m_LampPipelineLayout = m_LampKeepLayout = VK_NULL_HANDLE;
	m_LampKeepSetLayout = VK_NULL_HANDLE;
	m_LampViews = VK_NULL_HANDLE;
	m_LampSampler = VK_NULL_HANDLE;
	m_LampPool = VK_NULL_HANDLE;
	m_LampSetLayout = VK_NULL_HANDLE;
	m_nLamps = 0;
	m_bLamps = false;
}

bool CVkDevice::InitLamps()
{
	if ( m_bLampsTried )
		return m_LampPipeline != VK_NULL_HANDLE;
	m_bLampsTried = true;
	for ( AirImage_t &sums : m_LampSums )
	{
		if ( !MakeAirImage( sums, VK_IMAGE_VIEW_TYPE_2D, LAMP_FORMAT, LAMP_TEXELS + 2, LAMP_TEXELS + 2, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) )
			return false;
	}
	if ( !MakeAirImage( m_LampLight, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_SQUARES ) ||
		!MakeAirImage( m_LampFrom, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_NEAR ) )
		return false;
	WriteLampSet( 1, m_LampLight, m_LampFrom );

	VkDescriptorSetLayoutBinding b[4] = {};
	for ( uint32_t i = 0; i < ARRAYSIZE( b ); i++ )
	{
		b[i].binding = i;
		b[i].descriptorCount = 1;
		b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	}
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = ARRAYSIZE( b );
	lci.pBindings = b;
	const VkPushConstantRange keep = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( LampKeep_t ) };
	VkPipelineLayoutCreateInfo kci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	kci.setLayoutCount = 1;
	kci.pSetLayouts = &m_LampKeepSetLayout;
	kci.pushConstantRangeCount = 1;
	kci.pPushConstantRanges = &keep;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_LampKeepSetLayout ) != VK_SUCCESS || vkCreatePipelineLayout( m_Device, &kci, nullptr, &m_LampKeepLayout ) != VK_SUCCESS )
		return false;
	m_LampKeepPipeline = ComputePipeline( g_LampsKeepCS, sizeof( g_LampsKeepCS ), m_LampKeepLayout );
	if ( !m_LampKeepPipeline )
		return false;

	const VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( LampConstants_t ) };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	if ( vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_LampPipelineLayout ) != VK_SUCCESS )
		return false;
	VkPipelineShaderStageCreateInfo stages[2] = {};
	const struct { const uint32_t *code; size_t size; } shaders[2] = { { g_LampsVS, sizeof( g_LampsVS ) }, { g_LampsPS, sizeof( g_LampsPS ) } };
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
	VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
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
	VkPipelineColorBlendAttachmentState att[2] = {};
	for ( VkPipelineColorBlendAttachmentState &a : att )
	{
		a.blendEnable = VK_TRUE;
		a.srcColorBlendFactor = a.dstColorBlendFactor = a.srcAlphaBlendFactor = a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		a.colorWriteMask = 0xF;
	}
	VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cb.attachmentCount = ARRAYSIZE( att );
	cb.pAttachments = att;
	const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = ARRAYSIZE( dyn );
	dy.pDynamicStates = dyn;
	const VkFormat formats[2] = { LAMP_FORMAT, LAMP_FORMAT };
	VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
	rci.colorAttachmentCount = ARRAYSIZE( formats );
	rci.pColorAttachmentFormats = formats;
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
	gci.layout = m_LampPipelineLayout;
	if ( vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &m_LampPipeline ) != VK_SUCCESS )
		m_LampPipeline = VK_NULL_HANDLE;
	for ( VkPipelineShaderStageCreateInfo &stage : stages )
		vkDestroyShaderModule( m_Device, stage.module, nullptr );
	return m_LampPipeline != VK_NULL_HANDLE;
}

void CVkDevice::SetLampList( const GmxLampKind *pKinds, int nKinds, const GmxLamp *pLamps, int nLamps, const GmxLampCell *pCells, int nCells )
{
	VK_LOCK();
	m_nLamps = 0;
	m_bLampSquaresFilled = false;
	m_LampCells.RemoveAll();
	if ( nLamps <= 0 || nKinds <= 0 || nKinds > 256 || !m_bCullFeatures || !InitLamps() )
		return;
	const VkDeviceSize kindsSize = ( nKinds * sizeof( LampKind_t ) + 255 ) & ~(VkDeviceSize)255, size = kindsSize + (VkDeviceSize)nLamps * sizeof( GmxLamp );
	if ( !GrowCullBuffer( m_LampBuffer, size ) )
		return;
	UploadSlice_t slice = Upload( size, 16 );
	LampKind_t *pOut = (LampKind_t *)slice.ptr;
	m_flLampReach = 0.0f;
	m_flLampBrightest = 1e-3f;
	for ( int i = 0; i < nKinds; i++ )
	{
		const GmxLampKind &k = pKinds[i];
		pOut[i] = { { k.light[0], k.light[1], k.light[2] }, k.high, k.reach, k.flux, k.wallFlux, k.back };
		m_flLampReach = MAX( m_flLampReach, k.reach );
		m_flLampBrightest = MAX( m_flLampBrightest, 0.2126f * k.light[0] + 0.7152f * k.light[1] + 0.0722f * k.light[2] );
	}
	memcpy( (unsigned char *)slice.ptr + kindsSize, pLamps, (size_t)nLamps * sizeof( GmxLamp ) );
	EndRendering();
	FullBarrier();
	const VkBufferCopy copy = { slice.offset, 0, size };
	vkCmdCopyBuffer( Cmd(), slice.buffer, m_LampBuffer.buffer, 1, &copy );
	FullBarrier();
	m_LampCells.CopyArray( pCells, nCells );
	m_nLampsAt = kindsSize;
	m_nLamps = nLamps;
}

// The part of a square from these of its texels in the world on, up to those
void CVkDevice::DrawLampsInto( int nSquare, const int64_t from[2], const int64_t to[2], float flAmount )
{
	const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, nSquare );
	const int32_t size[2] = { (int32_t)( to[0] - from[0] ), (int32_t)( to[1] - from[1] ) };
	const bool bFar = nSquare >= GMX_LAMP_NEAR;
	VkCommandBuffer cmd = Cmd();

	// their sums, with a texel more on every side
	const VkRect2D rect = { {}, { (uint32_t)size[0] + 2, (uint32_t)size[1] + 2 } };
	VkRenderingAttachmentInfo colors[2];
	for ( int i = 0; i < 2; i++ )
	{
		colors[i] = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
		colors[i].imageView = m_LampSums[i].view;
		colors[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		colors[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	}
	VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	ri.renderArea = rect;
	ri.layerCount = 1;
	ri.colorAttachmentCount = 2;
	ri.pColorAttachments = colors;
	vkCmdBeginRendering( cmd, &ri );
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_LampPipeline );
	const VkViewport viewport = { 0.0f, 0.0f, (float)rect.extent.width, (float)rect.extent.height, 0.0f, 1.0f };
	vkCmdSetViewport( cmd, 0, 1, &viewport );
	vkCmdSetScissor( cmd, 0, 1, &rect );
	LampConstants_t c = {};
	c.kinds = m_LampBuffer.address;
	c.lamps = m_LampBuffer.address + m_nLampsAt;
	const double corner[2] = { ( from[0] - 1 ) * texel, ( from[1] - 1 ) * texel };
	for ( int i = 0; i < 2; i++ )
	{
		c.corner[i] = (float)corner[i];
		c.size[i] = (float)( ( size[i] + 2 ) * texel );
	}
	c.texel = (float)texel;
	c.amount = flAmount;
	c.distant = bFar;
	vkCmdPushConstants( cmd, m_LampPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( c ), &c );
	// the runs of cells it can have light from
	const double reach = m_flLampReach + texel;
	const double low[2] = { corner[0] - reach, corner[1] - reach }, most[2] = { corner[0] + c.size[0] + reach, corner[1] + c.size[1] + reach };
	uint32_t first = 0, count = 0;
	auto draw = [&] {
		if ( count )
			vkCmdDraw( cmd, 6, count, 0, first );
	};
	const GmxLampCell *pCell = m_LampCells.Base(), *pEnd = pCell + m_LampCells.Count();
	for ( pCell = std::partition_point( pCell, pEnd, [&]( const GmxLampCell &cell ) { return cell.high[1] < low[1]; } ); pCell != pEnd && pCell->low[1] <= most[1]; pCell++ )
	{
		if ( pCell->low[0] > most[0] || pCell->high[0] < low[0] )
			continue;
		if ( first + count != pCell->first )
		{
			draw();
			first = pCell->first;
			count = 0;
		}
		count += pCell->count;
	}
	draw();
	vkCmdEndRendering( cmd );
	FullBarrier();

	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_LampKeepPipeline );
	const AirImage_t *images[4] = { &m_LampSums[0], &m_LampSums[1], &m_LampLight, &m_LampFrom };
	VkDescriptorImageInfo infos[4];
	VkWriteDescriptorSet writes[4];
	for ( uint32_t i = 0; i < ARRAYSIZE( writes ); i++ )
	{
		infos[i] = { VK_NULL_HANDLE, images[i]->view, VK_IMAGE_LAYOUT_GENERAL };
		writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		writes[i].pImageInfo = &infos[i];
	}
	m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_LampKeepLayout, 0, ARRAYSIZE( writes ), writes );
	LampKeep_t k = {};
	for ( int i = 0; i < 2; i++ )
	{
		k.to[i] = (int)( ( from[i] % LAMP_TEXELS + LAMP_TEXELS ) % LAMP_TEXELS );
		k.size[i] = size[i];
	}
	k.square = nSquare;
	k.distant = bFar;
	k.slack = (float)( texel * 0.1 );
	k.brightest = m_flLampBrightest;
	vkCmdPushConstants( cmd, m_LampKeepLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( k ), &k );
	vkCmdDispatch( cmd, ( size[0] + 7 ) / 8, ( size[1] + 7 ) / 8, 1 );
	FullBarrier();
}

void CVkDevice::FillLampSquares( const GmxLampView &view )
{
	const bool bAll = !m_bLampSquaresFilled || m_flLampAmount != view.amount;
	bool bBegun = false;
	for ( int n = 0; n < GMX_LAMP_SQUARES; n++ )
	{
		const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, n );
		int64_t now[2], *was = m_nLampCorners[n];
		for ( int i = 0; i < 2; i++ )
		{
			now[i] = (int64_t)floor( view.eye[i] / texel ) - LAMP_TEXELS / 2;
			if ( !bAll )
				now[i] = clamp( was[i], now[i] - LAMP_SLACK, now[i] + LAMP_SLACK );
		}
		const int64_t moved[2] = { now[0] - was[0], now[1] - was[1] };
		if ( !bAll && !moved[0] && !moved[1] )
			continue;
		if ( !bBegun )
		{
			EndRendering();
			FullBarrier();
			bBegun = true;
		}
		const int64_t end[2] = { now[0] + LAMP_TEXELS, now[1] + LAMP_TEXELS };
		if ( bAll || llabs( moved[0] ) >= LAMP_TEXELS || llabs( moved[1] ) >= LAMP_TEXELS )
			DrawLampsInto( n, now, end, view.amount );
		else
		{
			// what came in to a side, then above or below the rest
			if ( moved[0] )
			{
				const int64_t from[2] = { moved[0] > 0 ? was[0] + LAMP_TEXELS : now[0], now[1] }, to[2] = { moved[0] > 0 ? end[0] : was[0], end[1] };
				DrawLampsInto( n, from, to, view.amount );
			}
			if ( moved[1] )
			{
				const int64_t from[2] = { MAX( now[0], was[0] ), moved[1] > 0 ? was[1] + LAMP_TEXELS : now[1] }, to[2] = { MIN( end[0], was[0] + LAMP_TEXELS ), moved[1] > 0 ? end[1] : was[1] };
				DrawLampsInto( n, from, to, view.amount );
			}
		}
		was[0] = now[0];
		was[1] = now[1];
	}
	m_bLampSquaresFilled = true;
	m_flLampAmount = view.amount;
	if ( bBegun )
		m_bStateLost = true;
}

void CVkDevice::SetLamps( const GmxLampView *pView )
{
	VK_LOCK();
	m_bLamps = pView && m_nLamps && pView->amount > 0.0f;
	if ( !m_bLamps )
		return;
	if ( pView->moves || !m_bLampSquaresFilled )
		FillLampSquares( *pView );
	GmxLamps_t c = {};
	for ( int n = 0; n < GMX_LAMP_SQUARES; n++ )
	{
		const double wide = LAMP_TEXEL * pow( (double)LAMP_WIDER, n ) * LAMP_TEXELS;
		for ( int i = 0; i < 2; i++ )
		{
			const double at = pView->frame[i] / wide;
			c.squares[n][i] = (float)( at - floor( at ) );
		}
		c.squares[n][2] = (float)( 1.0 / wide );
		c.squares[n][3] = (float)( LAMP_TEXEL * LAMP_TEXELS / wide );
	}
	// the nearest one's, in the frame. The others' are up to LAMP_SLACK of their own texels off it
	for ( int i = 0; i < 2; i++ )
		c.middle[i] = (float)( ( m_nLampCorners[0][i] + LAMP_TEXELS / 2 ) * LAMP_TEXEL - pView->frame[i] );
	c.middle[2] = (float)pView->frame[2];
	c.middle[3] = pView->unit > 0.0f ? (float)( 1.0 / ( pView->unit * MAX( 1u, m_Viewport.Height ) * LAMP_TEXEL ) ) : 0.0f;
	m_nLampView = ( m_nLampView + 1 ) % LAMP_VIEWS;
	memcpy( m_pLampViews + m_nLampView * LAMP_VIEW_SIZE, &c, sizeof( c ) );
	m_bLampViewSet = true;
}

void CVkDevice::BindLampSet( VkCommandBuffer cmd )
{
	const uint32_t offset = m_bLamps ? m_nLampView * LAMP_VIEW_SIZE : 0;
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_PipelineLayout, 1, 1, &m_LampSets[m_bLamps ? 1 : 0], 1, &offset );
	m_bLampViewSet = false;
}
