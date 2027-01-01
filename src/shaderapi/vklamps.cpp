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
#include "groundnoise.h"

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
// Tiles whose sums fit beside each other
static const int LAMP_PARTS_ACROSS = ( LAMP_TEXELS + 2 ) / ( LAMP_TILE + 2 ), LAMP_PARTS = LAMP_PARTS_ACROSS * LAMP_PARTS_ACROSS;
// What's drawn into the squares a frame, in texels and about. The coarsest get theirs first, and the finest wait
static const double LAMP_WORK = 2e6;
// and with what changed
static const double LAMP_CHANGE_WORK = 6e6;
// What changed while lights only come on or go off one after the other. That's little from one frame to the next, and all of it for a minute
static const double LAMP_SLOW_WORK = 1.5e6;
// The most of them that do in a frame, and how many frames anything else is hurried for
static const float LAMP_SLOW = 0.02f;
static const uint32_t LAMP_HURRY = 120;
// Frames a changed tile waits until it counts as half as far off
static const double LAMP_PATIENCE = 16.0;
// Windows are hundreds of times as bright as a road under a lamp, which a screen can't show. Their light is this much stronger than
// they look
static const float GLOW_LIGHT = 16.0f;
// Views whose places are kept, for the frames the card's still on
static const uint32_t LAMP_VIEWS = 256, LAMP_VIEW_SIZE = 1024;
static_assert( LAMP_WIDER == 2 && GMX_LIGHT_FINE_REACH == LAMP_TEXEL * LAMP_TEXELS / 2 * ( 1 << ( GMX_LIGHT_FINE_SQUARES - 1 ) ) );
static const VkFormat LAMP_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
// Heights are the map's own: a half has only 32 units a step from 32768 on, and ends at 65504
static const VkFormat LAMP_HEIGHT_FORMAT = VK_FORMAT_R32G32_SFLOAT;
static const VkFormat LAMP_SUM_FORMATS[3] = { LAMP_FORMAT, LAMP_FORMAT, LAMP_HEIGHT_FORMAT };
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
	int to[2], size[2], start[2];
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
	VkDescriptorSetLayoutBinding b[7] = {};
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
	const VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, ARRAYSIZE( m_LampSets ) }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6 * ARRAYSIZE( m_LampSets ) } };
	VkDescriptorPoolCreateInfo pci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = ARRAYSIZE( m_LampSets );
	pci.poolSizeCount = ARRAYSIZE( sizes );
	pci.pPoolSizes = sizes;
	VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.addressModeU = sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VkSamplerCreateInfo nci = sci;
	nci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	nci.maxLod = VK_LOD_CLAMP_NONE;
	nci.maxAnisotropy = MIN( 8.0f, m_Props.limits.maxSamplerAnisotropy );
	nci.anisotropyEnable = nci.maxAnisotropy > 1.0f;
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = LAMP_VIEWS * LAMP_VIEW_SIZE;
	bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo info = {};
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_LampSetLayout ) != VK_SUCCESS || vkCreateDescriptorPool( m_Device, &pci, nullptr, &m_LampPool ) != VK_SUCCESS ||
		vkCreateSampler( m_Device, &sci, nullptr, &m_LampSampler ) != VK_SUCCESS || vkCreateSampler( m_Device, &nci, nullptr, &m_GroundNoiseSampler ) != VK_SUCCESS || vmaCreateBuffer( m_Allocator, &bi, &ai, &m_LampViews, &m_LampViewsAlloc, &info ) != VK_SUCCESS )
		return false;
	m_pLampViews = (unsigned char *)info.pMappedData;
	memset( m_pLampViews, 0, LAMP_VIEW_SIZE );
	VkDescriptorSetLayout layouts[ARRAYSIZE( m_LampSets )];
	for ( VkDescriptorSetLayout &layout : layouts )
		layout = m_LampSetLayout;
	VkDescriptorSetAllocateInfo di = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	di.descriptorPool = m_LampPool;
	di.descriptorSetCount = ARRAYSIZE( m_LampSets );
	di.pSetLayouts = layouts;
	if ( vkAllocateDescriptorSets( m_Device, &di, m_LampSets ) != VK_SUCCESS || !MakeAirImage( m_LampNone, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, 1, 1, 1, 1 ) )
		return false;
	WriteLampSet( 0 );
	return true;
}

// Each set that has those, now that they're there. None of them has been bound yet
void CVkDevice::WriteLampSets( int nWith )
{
	const bool bLamps = m_LampLight.view && m_LampFrom.view && m_LampHigh.view;
	for ( int i = 0; i < ARRAYSIZE( m_LampSets ); i++ )
	{
		if ( ( i & 3 & nWith ) == ( nWith & 3 ) && ( nWith < 4 || i >> 2 == nWith >> 2 ) && ( !( i & 1 ) || bLamps ) && ( !( i & 2 ) || m_GroundNoise.view ) && ( i < 4 || m_LeafMaps[( i >> 2 ) - 1].image.view ) )
			WriteLampSet( i );
	}
}

void CVkDevice::WriteLampSet( int nSet )
{
	const VkImageView none = m_LampNone.view;
	const bool bLamps = nSet & 1;
	const VkDescriptorBufferInfo views = { m_LampViews, 0, sizeof( GmxLamps_t ) };
	const VkDescriptorImageInfo images[6] = { { m_LampSampler, bLamps ? m_LampLight.view : none, VK_IMAGE_LAYOUT_GENERAL }, { m_LampSampler, bLamps ? m_LampFrom.view : none, VK_IMAGE_LAYOUT_GENERAL },
		{ m_LampSampler, bLamps ? m_LampHigh.view : none, VK_IMAGE_LAYOUT_GENERAL }, { m_LampSampler, bLamps && m_LampShadowPipeline ? m_LampShadowMaps.view : none, VK_IMAGE_LAYOUT_GENERAL },
		{ m_GroundNoiseSampler, nSet & 2 ? m_GroundNoise.view : none, VK_IMAGE_LAYOUT_GENERAL }, { m_LampSampler, nSet >= 4 ? m_LeafMaps[( nSet >> 2 ) - 1].image.view : none, VK_IMAGE_LAYOUT_GENERAL } };
	VkWriteDescriptorSet writes[7];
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

void CVkDevice::InitGroundNoise()
{
	if ( m_bGroundNoiseTried || m_bLost )
		return;
	m_bGroundNoiseTried = true;
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = GROUND_NOISE_TEXELS * GROUND_NOISE_TEXELS;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer;
	VmaAllocation alloc;
	VmaAllocationInfo info;
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buffer, &alloc, &info ) != VK_SUCCESS )
		return;
	AirImage_t made = {};
	uint32_t nLevels = 1;
	while ( GROUND_NOISE_TEXELS >> nLevels )
		nLevels++;
	if ( MakeAirImage( made, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R8_UNORM, GROUND_NOISE_TEXELS, GROUND_NOISE_TEXELS, 1, 1, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, nLevels ) )
	{
		FillGroundNoise( (unsigned char *)info.pMappedData );
		vmaFlushAllocation( m_Allocator, alloc, 0, VK_WHOLE_SIZE );
		VkCommandBuffer cmd = Cmd();
		VkBufferImageCopy copy = {};
		copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copy.imageExtent = { GROUND_NOISE_TEXELS, GROUND_NOISE_TEXELS, 1 };
		vkCmdCopyBufferToImage( cmd, buffer, made.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy );
		FullBarrier();
		for ( uint32_t l = 1; l < nLevels; l++ )
		{
			VkImageBlit blit = {};
			blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1 };
			blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 };
			const int32_t from = GROUND_NOISE_TEXELS >> ( l - 1 ), to = GROUND_NOISE_TEXELS >> l;
			blit.srcOffsets[1] = { from, from, 1 };
			blit.dstOffsets[1] = { to, to, 1 };
			vkCmdBlitImage( cmd, made.image, VK_IMAGE_LAYOUT_GENERAL, made.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR );
			FullBarrier();
		}
		// the sets with it haven't been bound yet
		m_GroundNoise = made;
		WriteLampSets( 2 );
		m_bLampViewSet = true;
	}
	DestroyLater( buffer, alloc );
}

void CVkDevice::ShutdownLamps()
{
	ShutdownLeaves();
	for ( AirImage_t *pImage : { &m_LampNone, &m_LampSums[0], &m_LampSums[1], &m_LampSums[2], &m_LampLight, &m_LampFrom, &m_LampHigh, &m_LampShadowStill, &m_LampShadowMaps, &m_GroundNoise } )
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
	if ( m_GroundNoiseSampler )
		vkDestroySampler( m_Device, m_GroundNoiseSampler, nullptr );
	if ( m_LampPool )
		vkDestroyDescriptorPool( m_Device, m_LampPool, nullptr );
	if ( m_LampSetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_LampSetLayout, nullptr );
	m_LampPipeline = m_LampKeepPipeline = m_GlowWallPipeline = m_LampShadowPipeline = VK_NULL_HANDLE;
	m_LampPipelineLayout = m_LampKeepLayout = m_GlowWallLayout = m_LampShadowLayout = VK_NULL_HANDLE;
	m_LampKeepSetLayout = m_LampShadowSetLayout = VK_NULL_HANDLE;
	m_nLampShadows = 0;
	m_LampViews = VK_NULL_HANDLE;
	m_LampSampler = m_GroundNoiseSampler = VK_NULL_HANDLE;
	m_bGroundNoiseTried = false;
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
	for ( int i = 0; i < ARRAYSIZE( LAMP_SUM_FORMATS ); i++ )
	{
		if ( !MakeAirImage( m_LampSums[i], VK_IMAGE_VIEW_TYPE_2D, LAMP_SUM_FORMATS[i], LAMP_TEXELS + 2, LAMP_TEXELS + 2, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) )
			return false;
	}
	if ( !MakeAirImage( m_LampLight, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_SQUARES ) ||
		!MakeAirImage( m_LampFrom, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_NEAR ) ||
		!MakeAirImage( m_LampHigh, VK_IMAGE_VIEW_TYPE_2D_ARRAY, LAMP_HEIGHT_FORMAT, LAMP_TEXELS, LAMP_TEXELS, 1, GMX_LAMP_NEAR ) )
		return false;
	if ( !InitLampShadows() )
		Warning( "vk13: lamps throw no shadows, their maps couldn't be made\n" );
	WriteLampSets( 1 );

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
	VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
	rci.colorAttachmentCount = ARRAYSIZE( LAMP_SUM_FORMATS );
	rci.pColorAttachmentFormats = LAMP_SUM_FORMATS;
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
	m_LampAmounts.RemoveAll();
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
	bool bSlow = m_LampAmounts.Count() == nKinds;
	for ( int i = 0; i < nKinds; i++ )
	{
		pOut[i] = { m_LampKinds[i], pAmounts[i] };
		bSlow = bSlow && m_LampAmounts[i].bright == pAmounts[i].bright && fabsf( m_LampAmounts[i].lit - pAmounts[i].lit ) <= LAMP_SLOW;
	}
	m_LampAmounts.CopyArray( pAmounts, nKinds );
	if ( !bSlow )
		m_nLampHurried = m_nLampFrame + LAMP_HURRY;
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
	for ( int n = change.first; n < MIN( change.squares, GMX_LAMP_SQUARES ); n++ )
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
				uint32_t &nSince = m_nLampTileSince[n][y & ( LAMP_TILES - 1 )][x & ( LAMP_TILES - 1 )];
				m_nLampTiles += !nSince;
				nSince = nSince ? nSince : m_nLampFrame;
			}
		}
	}
}

// The tiles that changed, no more than LAMP_PARTS: the nearest ones first, in their own size, or those further off that have waited for
// long. Lamps that come on one after the other change all the coarse ones every frame. The fine ones come first, a lamp's light would
// be cut off at their edges
int CVkDevice::ChangedLampTiles( const GmxLampView &view, LampPart_t *pTiles )
{
	static_assert( LAMP_TEXELS / LAMP_TILE + 1 < LAMP_TILES );
	struct Found_t
	{
		float rank;
		int square;
		int64_t at[2];
	};
	static CUtlVector<Found_t> found;	// the device's lock is held
	found.RemoveAll();
	for ( int n = 0; n < GMX_LAMP_SQUARES && m_nLampTiles; n++ )
	{
		const double tile = LAMP_TEXEL * pow( (double)LAMP_WIDER, n ) * LAMP_TILE, own = n < GMX_LIGHT_FINE_SQUARES ? 0.05 * ( 1 << n ) : 1.0;
		const int64_t *corner = m_nLampCorners[n];
		for ( int64_t y = corner[1] >> LAMP_TILE_BITS; y <= ( corner[1] + LAMP_TEXELS - 1 ) >> LAMP_TILE_BITS; y++ )
		{
			for ( int64_t x = corner[0] >> LAMP_TILE_BITS; x <= ( corner[0] + LAMP_TEXELS - 1 ) >> LAMP_TILE_BITS; x++ )
			{
				const uint32_t nSince = m_nLampTileSince[n][y & ( LAMP_TILES - 1 )][x & ( LAMP_TILES - 1 )];
				if ( !nSince )
					continue;
				const double away = MAX( fabs( ( x + 0.5 ) * tile - view.eye[0] ), fabs( ( y + 0.5 ) * tile - view.eye[1] ) ) / tile;
				found.AddToTail( { (float)( own * ( 1.0 + away ) / ( 1.0 + ( m_nLampFrame - nSince ) / LAMP_PATIENCE ) ), n, { x, y } } );
			}
		}
	}
	const int nTiles = MIN( found.Count(), LAMP_PARTS );
	std::partial_sort( found.begin(), found.begin() + nTiles, found.end(), []( const Found_t &a, const Found_t &b ) { return a.rank < b.rank; } );
	for ( int i = 0; i < nTiles; i++ )
	{
		pTiles[i].square = found[i].square;
		for ( int k = 0; k < 2; k++ )
		{
			pTiles[i].from[k] = MAX( found[i].at[k] * LAMP_TILE, m_nLampCorners[found[i].square][k] );
			pTiles[i].to[k] = MIN( ( found[i].at[k] + 1 ) * LAMP_TILE, m_nLampCorners[found[i].square][k] + LAMP_TEXELS );
		}
	}
	if ( !nTiles )
	{
		// the squares have gone from the rest
		memset( m_nLampTileSince, 0, sizeof( m_nLampTileSince ) );
		m_nLampTiles = 0;
	}
	return nTiles;
}

void CVkDevice::SetGlowWalls( const GmxGlowLight *pLights, int nLights, const GmxGlowWalls *pWalls, int nWalls, const GmxLightChange *pChanges, int nChanges )
{
	VK_LOCK();
	// the same walls with a few more or fewer of their windows lit
	bool bSlow = m_GlowWalls.Count() == nWalls && m_GlowLightsWere.Count() == nLights, bSame = bSlow;
	for ( int i = 0; i < nLights && bSlow; i++ )
	{
		GmxGlowLight was = m_GlowLightsWere[i];
		bSame = bSame && was.amount == pLights[i].amount;
		bSlow = fabsf( was.amount - pLights[i].amount ) <= LAMP_SLOW;
		was.amount = pLights[i].amount;
		bSlow = bSlow && !memcmp( &was, &pLights[i], sizeof( was ) );
	}
	if ( !bSlow || bSame )
		m_nLampHurried = m_nLampFrame + LAMP_HURRY;
	m_GlowLightsWere.CopyArray( pLights, MAX( nLights, 0 ) );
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

// All at once: their sums are beside each other
void CVkDevice::DrawLampsInto( const LampPart_t *pParts, int nParts )
{
	// with a texel more on every side
	VkRect2D rects[LAMP_PARTS];
	Assert( nParts <= LAMP_PARTS );
	VkRect2D all = {};
	for ( int i = 0; i < nParts; i++ )
	{
		const LampPart_t &part = pParts[i];
		rects[i].offset = { ( i % LAMP_PARTS_ACROSS ) * ( LAMP_TILE + 2 ), ( i / LAMP_PARTS_ACROSS ) * ( LAMP_TILE + 2 ) };
		rects[i].extent = { (uint32_t)( part.to[0] - part.from[0] ) + 2, (uint32_t)( part.to[1] - part.from[1] ) + 2 };
		all.extent.width = MAX( all.extent.width, rects[i].offset.x + rects[i].extent.width );
		all.extent.height = MAX( all.extent.height, rects[i].offset.y + rects[i].extent.height );
	}
	VkCommandBuffer cmd = Cmd();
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
	ri.renderArea = all;
	ri.layerCount = 1;
	ri.colorAttachmentCount = 3;
	ri.pColorAttachments = colors;
	vkCmdBeginRendering( cmd, &ri );
	// lamps, then walls
	for ( int nPass = 0; nPass < 2; nPass++ )
	{
		const bool bWalls = nPass == 1;
		if ( bWalls ? !m_GlowWalls.Count() || m_flGlowLight <= 0.0f : !m_nLamps )
			continue;
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bWalls ? m_GlowWallPipeline : m_LampPipeline );
		for ( int i = 0; i < nParts; i++ )
		{
			const LampPart_t &part = pParts[i];
			const double texel = LAMP_TEXEL * pow( (double)LAMP_WIDER, part.square );
			const bool bFar = part.square >= GMX_LAMP_NEAR;
			const double corner[2] = { ( part.from[0] - 1 ) * texel, ( part.from[1] - 1 ) * texel };
			const double wide[2] = { rects[i].extent.width * texel, rects[i].extent.height * texel };
			const VkViewport viewport = { (float)rects[i].offset.x, (float)rects[i].offset.y, (float)rects[i].extent.width, (float)rects[i].extent.height, 0.0f, 1.0f };
			vkCmdSetViewport( cmd, 0, 1, &viewport );
			vkCmdSetScissor( cmd, 0, 1, &rects[i] );
			if ( !bWalls )
			{
				const LampConstants_t c = { m_LampBuffer.address, m_LampBuffer.address + m_nLampsAt, { (float)corner[0], (float)corner[1] }, { (float)wide[0], (float)wide[1] }, (float)texel, bFar };
				vkCmdPushConstants( cmd, m_LampPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( c ), &c );
				ForEachLampRun( m_LampCells, m_GlowWalls, false, m_flLampReach, texel, corner, wide, [&]( uint32_t first, uint32_t count, float ) { vkCmdDraw( cmd, 6, count, 0, first ); }, []( int, uint32_t, uint32_t ) {} );
				continue;
			}
			int nBound = -1;
			ForEachLampRun( m_LampCells, m_GlowWalls, true, m_flLampReach, texel, corner, wide, []( uint32_t, uint32_t, float ) {}, [&]( int which, uint32_t first, uint32_t count ) {
				if ( nBound != which )
				{
					const GmxGlowWalls &walls = m_GlowWalls[which];
					GlowWallConstants_t w = {};
					w.walls = walls.walls;
					w.lights = m_GlowLights.address;
					for ( int k = 0; k < 2; k++ )
					{
						w.corner[k] = (float)( corner[k] - walls.corner[k] );
						w.size[k] = (float)wide[k];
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
		}
	}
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
	for ( int i = 0; i < nParts; i++ )
	{
		const LampPart_t &part = pParts[i];
		LampKeep_t k = {};
		for ( int n = 0; n < 2; n++ )
		{
			k.to[n] = (int)( ( part.from[n] % LAMP_TEXELS + LAMP_TEXELS ) % LAMP_TEXELS );
			k.size[n] = (int)( part.to[n] - part.from[n] );
		}
		k.start[0] = rects[i].offset.x + 1;
		k.start[1] = rects[i].offset.y + 1;
		k.square = part.square;
		k.distant = part.square >= GMX_LAMP_NEAR;
		k.slack = (float)( LAMP_TEXEL * pow( (double)LAMP_WIDER, part.square ) * 0.1 );
		k.brightest = m_flLampBrightest;
		vkCmdPushConstants( cmd, m_LampKeepLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( k ), &k );
		vkCmdDispatch( cmd, ( k.size[0] + 7 ) / 8, ( k.size[1] + 7 ) / 8, 1 );
	}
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
	m_nLampFrame = MAX( m_nLampFrame + 1, 1u );
	double flLeft = LAMP_WORK;
	bool bBegun = false;
	auto draw = [&]( const LampPart_t *pParts, int nParts ) {
		if ( !bBegun )
		{
			EndRendering();
			FullBarrier();
		}
		bBegun = true;
		DrawLampsInto( pParts, nParts );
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
			draw( &parts[i], 1 );
		was[0] = now[0];
		was[1] = now[1];
	}
	if ( !m_bLampSquaresFilled )
	{
		memset( m_nLampTileSince, 0, sizeof( m_nLampTileSince ) );
		m_nLampTiles = 0;
	}
	m_bLampSquaresFilled = true;
	LampPart_t tiles[LAMP_PARTS];
	flLeft = m_nLampFrame < m_nLampHurried ? flLeft + LAMP_CHANGE_WORK - LAMP_WORK : LAMP_SLOW_WORK;
	const int nChanged = flLeft > 0.0 && m_nLampTiles ? ChangedLampTiles( view, tiles ) : 0;
	int nTiles = 0;
	while ( flLeft > 0.0 && nTiles < nChanged )
	{
		const LampPart_t &tile = tiles[nTiles++];
		m_nLampTileSince[tile.square][( tile.from[1] >> LAMP_TILE_BITS ) & ( LAMP_TILES - 1 )][( tile.from[0] >> LAMP_TILE_BITS ) & ( LAMP_TILES - 1 )] = 0;
		m_nLampTiles--;
		// an empty one takes its time too
		flLeft -= LampsIn( tile ) + LAMP_WORK / 80.0;
	}
	if ( nTiles )
		draw( tiles, nTiles );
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
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_PipelineLayout, 1, 1, &m_LampSets[( m_bLamps ? 1 : 0 ) + ( m_GroundNoise.view ? 2 : 0 ) + 4 * ( m_nLeafMap + 1 )], 1, &offset );
	m_bLampViewSet = false;
}
