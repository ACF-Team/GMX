// The light of a map's lamps and glowing walls, as a map of it seen from above: squares round the eye, each LAMP_WIDER times
// as wide as the one before. A lamp is drawn into one once, as its place comes into it, and a surface reads one place however many
// lamps there are (gmx_lamps.slang)

#include "vkdevice.h"
#include <vk_mem_alloc.h>

#include "lamps_vert.h"
#include "lamps_frag.h"
#include "lamps_keep_comp.h"
#include "lamp_shadow_comp.h"
#include "glow_walls_vert.h"
#include "glow_walls_frag.h"

#include "tier0/dbg.h"

#include <algorithm>

#include "tier0/memdbgon.h"

// Texels across a square, and how wide the nearest one's are, in units
static const int LAMP_TEXELS = 512, LAMP_WIDER = 2;
static const double LAMP_TEXEL = 64.0;
// How far the eye gets from a square's middle before the square goes along, in texels. Cameras near each other share it as it is
static const int64_t LAMP_SLACK = 32;
// How many of its texels the shaders use a square up to, from its middle: GMX_LAMP_REACH
static const int64_t LAMP_REACH = 205;
// What changed is made again this many texels a side at a time
static const int LAMP_TILE_BITS = 5, LAMP_TILE = 1 << LAMP_TILE_BITS;
// What's drawn into the squares a frame, in texels and about. The coarsest get theirs first, and the finest wait
static const double LAMP_WORK = 2e6;
// Windows are hundreds of times as bright as a road under a lamp, which a screen can't show. Their light is this much stronger than
// they look
static const float GLOW_LIGHT = 16.0f;
// Views whose places are kept, for the frames the card's still on
static const uint32_t LAMP_VIEWS = 256, LAMP_VIEW_SIZE = 1024;
static const VkFormat LAMP_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
static_assert( sizeof( GmxLamps_t ) <= LAMP_VIEW_SIZE );

// lamps.glsl's
struct LampKind_t
{
	GmxLampKind kind;
	GmxLampAmount amount;
};
static_assert( sizeof( LampKind_t ) == 80 );
struct LampConstants_t
{
	uint64_t kinds, lamps;
	float corner[2], size[2];
	float texel;
	int distant;
};
// glow_walls.glsl's
struct GlowWallConstants_t
{
	uint64_t walls, lights;
	float corner[2], size[2];
	float texel, base, strength;
	int distant;
};
static_assert( sizeof( GmxGlowWall ) == 32 && sizeof( GmxGlowLight ) == 1072 );
// lamps_keep.comp's
struct LampKeep_t
{
	int to[2], size[2];
	int square, distant;
	float slack, brightest;
};
static_assert( sizeof( GmxLamp ) == 20 );
// lamp_shadow.comp's
struct LampShadowConstants_t
{
	float nearest, farthest;
	int map, reversed, moves;
};
static_assert( GMX_LAMP_SHADOWS == GMX_LAMP_SHADOWS_MOST );

// The set every draw's pipeline can read, before there are any lamps
bool CVkDevice::InitLampSet()
{
	VkDescriptorSetLayoutBinding b[5] = {};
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
	const VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2 }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 } };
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
	WriteLampSet( 0, m_LampNone, m_LampNone, m_LampNone, m_LampNone );
	return true;
}

void CVkDevice::WriteLampSet( int nSet, const AirImage_t &light, const AirImage_t &from, const AirImage_t &high, const AirImage_t &shadows )
{
	const VkDescriptorBufferInfo views = { m_LampViews, 0, sizeof( GmxLamps_t ) };
	const VkDescriptorImageInfo images[4] = { { m_LampSampler, light.view, VK_IMAGE_LAYOUT_GENERAL }, { m_LampSampler, from.view, VK_IMAGE_LAYOUT_GENERAL },
		{ m_LampSampler, high.view, VK_IMAGE_LAYOUT_GENERAL }, { m_LampSampler, shadows.view, VK_IMAGE_LAYOUT_GENERAL } };
	VkWriteDescriptorSet writes[5];
	for ( uint32_t i = 0; i < ARRAYSIZE( writes ); i++ )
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
	for ( AirImage_t *pImage : { &m_LampNone, &m_LampSums[0], &m_LampSums[1], &m_LampSums[2], &m_LampLight, &m_LampFrom, &m_LampHigh, &m_LampShadowStill, &m_LampShadowMaps } )
		FreeAirImage( *pImage );
	if ( m_LampBuffer.buffer )
		DestroyLater( m_LampBuffer.buffer, m_LampBuffer.alloc );
	if ( m_GlowLights.buffer )
		DestroyLater( m_GlowLights.buffer, m_GlowLights.alloc );
	m_LampBuffer = m_GlowLights = {};
	for ( VkPipeline pipeline : { m_LampPipeline, m_LampKeepPipeline, m_GlowWallPipeline, m_LampShadowPipeline } )
	{
		if ( pipeline )
			vkDestroyPipeline( m_Device, pipeline, nullptr );
	}
	for ( VkPipelineLayout layout : { m_LampPipelineLayout, m_LampKeepLayout, m_GlowWallLayout, m_LampShadowLayout } )
	{
		if ( layout )
			vkDestroyPipelineLayout( m_Device, layout, nullptr );
	}
	for ( VkDescriptorSetLayout layout : { m_LampKeepSetLayout, m_LampShadowSetLayout } )
	{
		if ( layout )
			vkDestroyDescriptorSetLayout( m_Device, layout, nullptr );
	}
	if ( m_LampViews )
		vmaDestroyBuffer( m_Allocator, m_LampViews, m_LampViewsAlloc );
	if ( m_LampSampler )
		vkDestroySampler( m_Device, m_LampSampler, nullptr );
	if ( m_LampPool )
		vkDestroyDescriptorPool( m_Device, m_LampPool, nullptr );
	if ( m_LampSetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_LampSetLayout, nullptr );
	m_LampPipeline = m_LampKeepPipeline = m_GlowWallPipeline = m_LampShadowPipeline = VK_NULL_HANDLE;
	m_LampPipelineLayout = m_LampKeepLayout = m_GlowWallLayout = m_LampShadowLayout = VK_NULL_HANDLE;
	m_LampKeepSetLayout = m_LampShadowSetLayout = VK_NULL_HANDLE;
	m_nLampShadows = 0;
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
		return m_LampPipeline && m_GlowWallPipeline;
	m_bLampsTried = true;
	for ( AirImage_t &sums : m_LampSums )
	{
		if ( !MakeAirImage( sums, VK_IMAGE_VIEW_TYPE_2D, LAMP_FORMAT, LAMP_TEXELS + 2, LAMP_TEXELS + 2, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) )
			return false;
	}
	if ( !MakeAirImage( m_LampLight, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_SQUARES ) ||
		!MakeAirImage( m_LampFrom, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_NEAR ) ||
		!MakeAirImage( m_LampHigh, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R16G16_SFLOAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_NEAR ) )
		return false;
	if ( !InitLampShadows() )
		Warning( "vk13: lamps throw no shadows, their maps couldn't be made\n" );
	WriteLampSet( 1, m_LampLight, m_LampFrom, m_LampHigh, m_LampShadowPipeline ? m_LampShadowMaps : m_LampNone );

	VkDescriptorSetLayoutBinding b[6] = {};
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

	m_LampPipeline = LampPipeline( g_LampsVS, sizeof( g_LampsVS ), g_LampsPS, sizeof( g_LampsPS ), sizeof( LampConstants_t ), m_LampPipelineLayout );
	m_GlowWallPipeline = LampPipeline( g_GlowWallsVS, sizeof( g_GlowWallsVS ), g_GlowWallsPS, sizeof( g_GlowWallsPS ), sizeof( GlowWallConstants_t ), m_GlowWallLayout );
	return m_LampPipeline && m_GlowWallPipeline;
}

// Rectangles whose light is added to the sums
VkPipeline CVkDevice::LampPipeline( const uint32_t *pVertex, size_t nVertex, const uint32_t *pPixel, size_t nPixel, uint32_t nConstants, VkPipelineLayout &layout )
{
	const VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, nConstants };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	if ( vkCreatePipelineLayout( m_Device, &pci, nullptr, &layout ) != VK_SUCCESS )
		return VK_NULL_HANDLE;
	VkPipelineShaderStageCreateInfo stages[2] = {};
	const struct { const uint32_t *code; size_t size; } shaders[2] = { { pVertex, nVertex }, { pPixel, nPixel } };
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
	VkPipelineColorBlendAttachmentState att[3] = {};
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
	const VkFormat formats[3] = { LAMP_FORMAT, LAMP_FORMAT, LAMP_FORMAT };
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
	gci.layout = layout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	if ( vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &pipeline ) != VK_SUCCESS )
		pipeline = VK_NULL_HANDLE;
	for ( VkPipelineShaderStageCreateInfo &stage : stages )
		vkDestroyShaderModule( m_Device, stage.module, nullptr );
	return pipeline;
}

void CVkDevice::SetLampList( const GmxLampKind *pKinds, int nKinds, const GmxLamp *pLamps, int nLamps, const GmxLampCell *pCells, int nCells )
{
	VK_LOCK();
	m_nLamps = 0;
	m_bLampSquaresFilled = false;
	m_LampCells.RemoveAll();
	if ( nLamps <= 0 || nKinds <= 0 || nKinds > 65536 || !m_bCullFeatures || !InitLamps() )
		return;
	const VkDeviceSize kindsSize = ( nKinds * sizeof( LampKind_t ) + 255 ) & ~(VkDeviceSize)255, size = kindsSize + (VkDeviceSize)nLamps * sizeof( GmxLamp );
	if ( !GrowCullBuffer( m_LampBuffer, size ) )
		return;
	UploadSlice_t slice = Upload( size, 16 );
	LampKind_t *pOut = (LampKind_t *)slice.ptr;
	m_flLampReach = 0.0f;
	m_flLampBrightest = GLOW_LIGHT * 0.5f;
	for ( int i = 0; i < nKinds; i++ )
	{
		pOut[i] = { pKinds[i], { 1.0f, 1.0f } };
		m_flLampBrightest = MAX( m_flLampBrightest, pKinds[i].most );
	}
	for ( int i = 0; i < nCells; i++ )
		m_flLampReach = MAX( m_flLampReach, pCells[i].reach );
	memcpy( (unsigned char *)slice.ptr + kindsSize, pLamps, (size_t)nLamps * sizeof( GmxLamp ) );
	EndRendering();
	FullBarrier();
	const VkBufferCopy copy = { slice.offset, 0, size };
	vkCmdCopyBuffer( Cmd(), slice.buffer, m_LampBuffer.buffer, 1, &copy );
	FullBarrier();
	m_LampCells.CopyArray( pCells, nCells );
	m_LampKinds.CopyArray( pKinds, nKinds );
	m_nLampsAt = kindsSize;
	m_nLamps = nLamps;
}

void CVkDevice::SetLampAmounts( const GmxLampAmount *pAmounts, int nKinds, const GmxLightChange *pChanges, int nChanges )
{
	VK_LOCK();
	if ( !m_nLamps || nKinds != m_LampKinds.Count() )
		return;
	const VkDeviceSize size = nKinds * sizeof( LampKind_t );
	UploadSlice_t slice = Upload( size, 16 );
	LampKind_t *pOut = (LampKind_t *)slice.ptr;
	for ( int i = 0; i < nKinds; i++ )
		pOut[i] = { m_LampKinds[i], pAmounts[i] };
	EndRendering();
	FullBarrier();
	const VkBufferCopy copy = { slice.offset, 0, size };
	vkCmdCopyBuffer( Cmd(), slice.buffer, m_LampBuffer.buffer, 1, &copy );
	FullBarrier();
	for ( int i = 0; i < nChanges && m_bLampSquaresFilled; i++ )
		ChangeLampTiles( pChanges[i] );
}

// Has the tiles this is in made again
void CVkDevice::ChangeLampTiles( const GmxLightChange &change )
{
	for ( int n = 0; n < MIN( change.squares, GMX_LAMP_SQUARES ); n++ )
	{
		const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, n ), tile = texel * LAMP_TILE;
		int64_t from[2], to[2];
		for ( int i = 0; i < 2; i++ )
		{
			// a texel's light is in its neighbours too
			from[i] = (int64_t)floor( MAX( change.low[i] - texel, m_nLampCorners[n][i] * texel ) / tile );
			to[i] = (int64_t)floor( MIN( change.high[i] + texel, ( m_nLampCorners[n][i] + LAMP_TEXELS - 1 ) * texel ) / tile );
		}
		for ( int64_t y = from[1]; y <= to[1]; y++ )
		{
			for ( int64_t x = from[0]; x <= to[0]; x++ )
			{
				bool &bChanged = m_bLampTiles[n][y & ( LAMP_TILES - 1 )][x & ( LAMP_TILES - 1 )];
				m_nLampTiles += !bChanged;
				bChanged = true;
			}
		}
	}
}

// Takes the tile that changed and is the nearest one, in its own size
bool CVkDevice::NearestLampTile( const GmxLampView &view, LampPart_t &part )
{
	static_assert( LAMP_TEXELS / LAMP_TILE + 1 < LAMP_TILES );
	double best = DBL_MAX;
	int64_t nearest[2] = {};
	for ( int n = 0; n < GMX_LAMP_SQUARES && m_nLampTiles; n++ )
	{
		const double tile = LAMP_TEXEL * pow( (double)LAMP_WIDER, n ) * LAMP_TILE;
		const int64_t *corner = m_nLampCorners[n];
		for ( int64_t y = corner[1] >> LAMP_TILE_BITS; y <= ( corner[1] + LAMP_TEXELS - 1 ) >> LAMP_TILE_BITS; y++ )
		{
			for ( int64_t x = corner[0] >> LAMP_TILE_BITS; x <= ( corner[0] + LAMP_TEXELS - 1 ) >> LAMP_TILE_BITS; x++ )
			{
				if ( !m_bLampTiles[n][y & ( LAMP_TILES - 1 )][x & ( LAMP_TILES - 1 )] )
					continue;
				const double away = MAX( fabs( ( x + 0.5 ) * tile - view.eye[0] ), fabs( ( y + 0.5 ) * tile - view.eye[1] ) ) / tile;
				if ( away >= best )
					continue;
				best = away;
				part.square = n;
				nearest[0] = x;
				nearest[1] = y;
			}
		}
	}
	if ( best == DBL_MAX )
	{
		// the squares have gone from the rest
		memset( m_bLampTiles, 0, sizeof( m_bLampTiles ) );
		m_nLampTiles = 0;
		return false;
	}
	m_bLampTiles[part.square][nearest[1] & ( LAMP_TILES - 1 )][nearest[0] & ( LAMP_TILES - 1 )] = false;
	m_nLampTiles--;
	for ( int i = 0; i < 2; i++ )
	{
		part.from[i] = MAX( nearest[i] * LAMP_TILE, m_nLampCorners[part.square][i] );
		part.to[i] = MIN( ( nearest[i] + 1 ) * LAMP_TILE, m_nLampCorners[part.square][i] + LAMP_TEXELS );
	}
	return true;
}

void CVkDevice::SetGlowWalls( const GmxGlowLight *pLights, int nLights, const GmxGlowWalls *pWalls, int nWalls, const GmxLightChange *pChanges, int nChanges )
{
	VK_LOCK();
	m_GlowWalls.RemoveAll();
	if ( nLights <= 0 || nWalls <= 0 || !m_bCullFeatures || !InitLamps() || !GrowCullBuffer( m_GlowLights, nLights * sizeof( GmxGlowLight ) ) )
		return;
	const VkDeviceSize size = nLights * sizeof( GmxGlowLight );
	UploadSlice_t slice = Upload( size, 16 );
	memcpy( slice.ptr, pLights, (size_t)size );
	EndRendering();
	FullBarrier();
	const VkBufferCopy copy = { slice.offset, 0, size };
	vkCmdCopyBuffer( Cmd(), slice.buffer, m_GlowLights.buffer, 1, &copy );
	FullBarrier();
	m_GlowWalls.CopyArray( pWalls, nWalls );
	const int squares = GMX_GLOW_SQUARES * GMX_GLOW_SQUARES + 1;
	m_GlowWallFirsts.SetCount( nWalls * squares );
	for ( int i = 0; i < nWalls; i++ )
	{
		memcpy( &m_GlowWallFirsts[i * squares], pWalls[i].first, squares * sizeof( unsigned int ) );
		m_GlowWalls[i].first = &m_GlowWallFirsts[i * squares];
	}
	if ( m_bLampSquaresFilled )
	{
		for ( int i = 0; i < nChanges; i++ )
			ChangeLampTiles( pChanges[i] );
	}
}

// Calls lamps( first, count, how far they reach ) with each run of lamps that can have light in this, and walls( which, first, count ) of m_GlowWalls'
template <class Lamps, class Walls>
static void ForEachLampRun( const CUtlVector<GmxLampCell> &cells, const CUtlVector<GmxGlowWalls> &sets, bool glow, double lampReach, double texel, const double ( &corner )[2], const double ( &size )[2],
	Lamps &&lamps, Walls &&walls )
{
	const double reach = lampReach + texel;
	const double low[2] = { corner[0] - reach, corner[1] - reach }, most[2] = { corner[0] + size[0] + reach, corner[1] + size[1] + reach };
	uint32_t first = 0, count = 0;
	float around = 0.0f;
	const GmxLampCell *pCell = cells.Base(), *pEnd = pCell + cells.Count();
	for ( pCell = std::partition_point( pCell, pEnd, [&]( const GmxLampCell &cell ) { return cell.high[1] < low[1]; } ); pCell != pEnd && pCell->low[1] <= most[1]; pCell++ )
	{
		const double own = pCell->reach + texel;
		if ( pCell->low[0] - own > corner[0] + size[0] || pCell->high[0] + own < corner[0] || pCell->low[1] - own > corner[1] + size[1] || pCell->high[1] + own < corner[1] )
			continue;
		if ( first + count != pCell->first )
		{
			if ( count )
				lamps( first, count, around );
			first = pCell->first;
			count = 0;
			around = 0.0f;
		}
		count += pCell->count;
		around = MAX( around, pCell->reach );
	}
	if ( count )
		lamps( first, count, around );
	for ( int i = 0; i < sets.Count() && glow; i++ )
	{
		const GmxGlowWalls &set = sets[i];
		if ( set.low[0] - texel > corner[0] + size[0] || set.high[0] + texel < corner[0] || set.low[1] - texel > corner[1] + size[1] || set.high[1] + texel < corner[1] )
			continue;
		int from[2], to[2];
		for ( int k = 0; k < 2; k++ )
		{
			const double around = set.around + texel;
			from[k] = (int)clamp( floor( ( corner[k] - around - set.corner[k] ) / set.square ), 0.0, GMX_GLOW_SQUARES - 1.0 );
			to[k] = (int)clamp( floor( ( corner[k] + size[k] + around - set.corner[k] ) / set.square ), 0.0, GMX_GLOW_SQUARES - 1.0 );
		}
		for ( int y = from[1]; y <= to[1]; y++ )
		{
			const uint32_t start = set.first[y * GMX_GLOW_SQUARES + from[0]], end = set.first[y * GMX_GLOW_SQUARES + to[0] + 1];
			if ( end > start )
				walls( i, start, end - start );
		}
	}
}

// How much there is to draw into it, as LAMP_WORK counts
double CVkDevice::LampsIn( const LampPart_t &part ) const
{
	const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, part.square );
	const double corner[2] = { ( part.from[0] - 1 ) * texel, ( part.from[1] - 1 ) * texel };
	const double size[2] = { ( part.to[0] - part.from[0] + 2 ) * texel, ( part.to[1] - part.from[1] + 2 ) * texel };
	// what one covers of it, and as much again as a texel or so for being there
	auto texels = [&]( double around ) {
		const double across = around / texel + 2.0;
		return MIN( across, size[0] / texel ) * MIN( across, size[1] / texel ) * 0.5 + 8.0;
	};
	double all = 0.0;
	ForEachLampRun( m_LampCells, m_GlowWalls, m_flGlowLight > 0.0f, m_flLampReach, texel, corner, size, [&]( uint32_t, uint32_t count, float around ) { all += count * texels( around ); },
		[&]( int which, uint32_t, uint32_t count ) { all += count * texels( m_GlowWalls[which].around ); } );
	return all;
}

void CVkDevice::DrawLampsInto( const LampPart_t &part )
{
	const int nSquare = part.square;
	const int64_t *from = part.from, *to = part.to;
	const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, nSquare );
	const int32_t size[2] = { (int32_t)( to[0] - from[0] ), (int32_t)( to[1] - from[1] ) };
	const bool bFar = nSquare >= GMX_LAMP_NEAR;
	VkCommandBuffer cmd = Cmd();

	// their sums, with a texel more on every side
	const VkRect2D rect = { {}, { (uint32_t)size[0] + 2, (uint32_t)size[1] + 2 } };
	VkRenderingAttachmentInfo colors[3];
	for ( int i = 0; i < 3; i++ )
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
	ri.colorAttachmentCount = 3;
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
	c.distant = bFar;
	vkCmdPushConstants( cmd, m_LampPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( c ), &c );
	const double wide[2] = { ( size[0] + 2 ) * texel, ( size[1] + 2 ) * texel };
	int nBound = -1;
	ForEachLampRun( m_LampCells, m_GlowWalls, m_flGlowLight > 0.0f, m_flLampReach, texel, corner, wide, [&]( uint32_t first, uint32_t count, float ) { vkCmdDraw( cmd, 6, count, 0, first ); },
		[&]( int which, uint32_t first, uint32_t count ) {
			if ( nBound < 0 )
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_GlowWallPipeline );
			if ( nBound != which )
			{
				const GmxGlowWalls &walls = m_GlowWalls[which];
				GlowWallConstants_t w = {};
				w.walls = walls.walls;
				w.lights = m_GlowLights.address;
				for ( int i = 0; i < 2; i++ )
				{
					w.corner[i] = (float)( corner[i] - walls.corner[i] );
					w.size[i] = (float)wide[i];
				}
				w.texel = (float)texel;
				w.base = (float)walls.corner[2];
				w.strength = GLOW_LIGHT * m_flGlowLight;
				w.distant = bFar;
				vkCmdPushConstants( cmd, m_GlowWallLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( w ), &w );
			}
			nBound = which;
			vkCmdDraw( cmd, 6, count, 0, first );
		} );
	vkCmdEndRendering( cmd );
	FullBarrier();

	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_LampKeepPipeline );
	const AirImage_t *images[6] = { &m_LampSums[0], &m_LampSums[1], &m_LampSums[2], &m_LampLight, &m_LampFrom, &m_LampHigh };
	VkDescriptorImageInfo infos[6];
	VkWriteDescriptorSet writes[6];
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
	if ( m_bLampSquaresFilled && m_flGlowLight != view.glow )
	{
		const GmxLightChange everywhere = { { -DBL_MAX, -DBL_MAX }, { DBL_MAX, DBL_MAX }, GMX_LAMP_SQUARES };
		ChangeLampTiles( everywhere );
	}
	m_flLampAmount = view.amount;
	m_flGlowLight = view.glow;
	double flLeft = LAMP_WORK;
	bool bBegun = false;
	auto draw = [&]( const LampPart_t &part ) {
		if ( !bBegun )
		{
			EndRendering();
			FullBarrier();
		}
		bBegun = true;
		DrawLampsInto( part );
	};
	m_LampEye[0] = view.eye[0];
	m_LampEye[1] = view.eye[1];
	m_nLampFirst = 0;
	for ( int n = GMX_LAMP_SQUARES - 1; n >= 0; n-- )
	{
		const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, n );
		int64_t now[2], middle[2], *was = m_nLampCorners[n];
		for ( int i = 0; i < 2; i++ )
		{
			middle[i] = (int64_t)floor( view.eye[i] / texel ) - LAMP_TEXELS / 2;
			now[i] = m_bLampSquaresFilled ? clamp( was[i], middle[i] - LAMP_SLACK, middle[i] + LAMP_SLACK ) : middle[i];
		}
		const int64_t moved[2] = { now[0] - was[0], now[1] - was[1] }, end[2] = { now[0] + LAMP_TEXELS, now[1] + LAMP_TEXELS };
		LampPart_t parts[2];
		int nParts = 0;
		if ( !m_bLampSquaresFilled || llabs( moved[0] ) >= LAMP_TEXELS || llabs( moved[1] ) >= LAMP_TEXELS )
			parts[nParts++] = { n, { now[0], now[1] }, { end[0], end[1] } };
		else
		{
			// what came in to a side, then above or below the rest
			if ( moved[0] )
				parts[nParts++] = { n, { moved[0] > 0 ? was[0] + LAMP_TEXELS : now[0], now[1] }, { moved[0] > 0 ? end[0] : was[0], end[1] } };
			if ( moved[1] )
				parts[nParts++] = { n, { MAX( now[0], was[0] ), moved[1] > 0 ? was[1] + LAMP_TEXELS : now[1] }, { MIN( end[0], was[0] + LAMP_TEXELS ), moved[1] > 0 ? end[1] : was[1] } };
		}
		if ( !nParts )
			continue;
		double flWork = 0.0;
		for ( int i = 0; i < nParts; i++ )
			flWork += LampsIn( parts[i] );
		if ( flWork > flLeft && flLeft < LAMP_WORK && m_bLampSquaresFilled )
		{
			// it has to wait. What it has does for as long as it reaches far enough
			if ( llabs( was[0] - middle[0] ) > LAMP_TEXELS / 2 - LAMP_REACH - 2 || llabs( was[1] - middle[1] ) > LAMP_TEXELS / 2 - LAMP_REACH - 2 )
				m_nLampFirst = MAX( m_nLampFirst, n + 1 );
			continue;
		}
		flLeft -= flWork;
		for ( int i = 0; i < nParts; i++ )
			draw( parts[i] );
		was[0] = now[0];
		was[1] = now[1];
	}
	if ( !m_bLampSquaresFilled )
	{
		memset( m_bLampTiles, 0, sizeof( m_bLampTiles ) );
		m_nLampTiles = 0;
	}
	m_bLampSquaresFilled = true;
	LampPart_t tile;
	while ( flLeft > 0.0 && m_nLampTiles && NearestLampTile( view, tile ) )
	{
		// an empty one takes its time too
		flLeft -= LampsIn( tile ) + LAMP_WORK / 16.0;
		draw( tile );
	}
	if ( bBegun )
		m_bStateLost = true;
}

void CVkDevice::SetLamps( const GmxLampView *pView )
{
	VK_LOCK();
	m_bLamps = pView && ( ( m_nLamps && pView->amount > 0.0f ) || ( m_GlowWalls.Count() && pView->glow > 0.0f ) );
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
	for ( int i = 0; i < 2; i++ )
		c.middle[i] = (float)( m_LampEye[i] - pView->frame[i] );
	c.first[0] = m_nLampFirst;
	const bool bLit = m_nLamps && m_flLampAmount > 0.0f;
	c.first[1] = bLit && pView->streets;
	double low[2] = { DBL_MAX, DBL_MAX }, high[2] = { -DBL_MAX, -DBL_MAX };
	for ( int n = 0; n < m_nLampShadows && bLit; n++ )
	{
		const GmxLampShadow &lamp = m_LampShadows[n];
		const GmxLampKind &k = lamp.kind;
		const float bright = ( 0.2126f * k.light[0] + 0.7152f * k.light[1] + 0.0722f * k.light[2] ) * lamp.bright;
		const float out[6][4] = {
			{ (float)( lamp.place[0] - pView->frame[0] ), (float)( lamp.place[1] - pView->frame[1] ), (float)( lamp.place[2] - pView->frame[2] ), bright },
			{ k.constant, k.linear, k.quadratic, k.cap },
			{ k.fadeFrom, k.fadeTo, k.inner, k.outer },
			{ k.exponent, k.ahead, k.down, k.behind },
			{ lamp.front[0], lamp.front[1], lamp.high, lamp.shows },
			{ lamp.spread, lamp.farthest, lamp.wide, 0.0f },
		};
		memcpy( c.lamps[n], out, sizeof( out ) );
		c.first[2] = n + 1;
		for ( int i = 0; i < 2; i++ )
		{
			low[i] = MIN( low[i], lamp.place[i] - k.fadeTo );
			high[i] = MAX( high[i], lamp.place[i] + k.fadeTo );
		}
	}
	if ( c.first[2] )
	{
		const double half = 0.5 * hypot( high[0] - low[0], high[1] - low[1] );
		for ( int i = 0; i < 2; i++ )
			c.round[i] = (float)( ( low[i] + high[i] ) * 0.5 - pView->frame[i] );
		c.round[2] = (float)( half * half );
	}
	c.middle[2] = (float)pView->frame[2];
	c.middle[3] = pView->unit > 0.0f ? (float)( 1.0 / ( pView->unit * MAX( 1u, m_Viewport.Height ) * LAMP_TEXEL ) ) : 0.0f;
	m_nLampView = ( m_nLampView + 1 ) % LAMP_VIEWS;
	memcpy( m_pLampViews + m_nLampView * LAMP_VIEW_SIZE, &c, sizeof( c ) );
	m_bLampViewSet = true;
}

bool CVkDevice::InitLampShadows()
{
	for ( AirImage_t *pMaps : { &m_LampShadowStill, &m_LampShadowMaps } )
	{
		if ( !MakeAirImage( *pMaps, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R16_UNORM, GMX_LAMP_SHADOW_TEXELS, GMX_LAMP_SHADOW_TEXELS, 1, GMX_LAMP_SHADOWS ) )
			return false;
	}
	VkDescriptorSetLayoutBinding b[3] = {};
	for ( uint32_t i = 0; i < ARRAYSIZE( b ); i++ )
		b[i] = { i, i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT };
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = ARRAYSIZE( b );
	lci.pBindings = b;
	const VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( LampShadowConstants_t ) };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pSetLayouts = &m_LampShadowSetLayout;
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_LampShadowSetLayout ) != VK_SUCCESS || vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_LampShadowLayout ) != VK_SUCCESS )
		return false;
	m_LampShadowPipeline = ComputePipeline( g_LampShadowCS, sizeof( g_LampShadowCS ), m_LampShadowLayout );
	return m_LampShadowPipeline != VK_NULL_HANDLE;
}

void CVkDevice::EndLampShadow( int nMap, float flNearest, float flFarthest, bool bMoves )
{
	VK_LOCK();
	CVkTexture *pDrawn = m_pLampDepth;
	m_pLampDepth = nullptr;
	if ( !pDrawn || !m_LampShadowPipeline || nMap < 0 || nMap >= GMX_LAMP_SHADOWS || pDrawn->Width( 0 ) != GMX_LAMP_SHADOW_TEXELS || pDrawn->Height( 0 ) != GMX_LAMP_SHADOW_TEXELS )
		return;
	EndRendering();
	Transition( pDrawn, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	FullBarrier();
	VkCommandBuffer cmd = Cmd();
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_LampShadowPipeline );
	const VkDescriptorImageInfo images[3] = { { m_LampSampler, pDrawn->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
		{ VK_NULL_HANDLE, m_LampShadowStill.view, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, m_LampShadowMaps.view, VK_IMAGE_LAYOUT_GENERAL } };
	VkWriteDescriptorSet writes[3];
	for ( uint32_t i = 0; i < ARRAYSIZE( writes ); i++ )
	{
		writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[i].pImageInfo = &images[i];
	}
	m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_LampShadowLayout, 0, ARRAYSIZE( writes ), writes );
	const LampShadowConstants_t c = { flNearest, flFarthest, nMap, pDrawn->Info()->reversed, bMoves };
	vkCmdPushConstants( cmd, m_LampShadowLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( c ), &c );
	vkCmdDispatch( cmd, GMX_LAMP_SHADOW_TEXELS / 8, GMX_LAMP_SHADOW_TEXELS / 8, 1 );
	FullBarrier();
	m_bStateLost = true;
}

void CVkDevice::SetLampShadows( const GmxLampShadow *pLamps, int nLamps )
{
	VK_LOCK();
	m_nLampShadows = m_LampShadowPipeline ? clamp( nLamps, 0, GMX_LAMP_SHADOWS ) : 0;
	if ( m_nLampShadows )
		memcpy( m_LampShadows, pLamps, m_nLampShadows * sizeof( GmxLampShadow ) );
}

void CVkDevice::BindLampSet( VkCommandBuffer cmd )
{
	const uint32_t offset = m_bLamps ? m_nLampView * LAMP_VIEW_SIZE : 0;
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_PipelineLayout, 1, 1, &m_LampSets[m_bLamps ? 1 : 0], 1, &offset );
	m_bLampViewSet = false;
}
