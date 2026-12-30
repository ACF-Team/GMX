// Water's surface. What's drawn so far is copied, and the water drawn over it reads that and the depth buffer (water.hlsl).
// Then it goes into the depth buffer itself

#include "vkwater.h"
#include "vkwatershader.h"
#include "hardwareconfig.h"
#include <vk_mem_alloc.h>

#include "water_vert.h"
#include "water_frag.h"
#include "water_samples_frag.h"
#include "water_mirror_comp.h"
#include "water_mirror_samples_comp.h"
#include "water_mirror_less_comp.h"
#include "water_foam_comp.h"

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

enum WaterBinding_t
{
	WATER_VIEW,
	WATER_MATERIAL,
	WATER_BEHIND,
	WATER_DEPTH,
	WATER_AIR,
	WATER_AIR_AROUND = WATER_AIR + 2,
	WATER_CASCADES,
	WATER_TEXTURES = WATER_CASCADES + GMX_SUN_CASCADES,
	WATER_SKY = WATER_TEXTURES + GMX_WATER_TEXTURES,
	WATER_MIRROR,
	WATER_SOFT = WATER_MIRROR + 2,
	WATER_MIRROR_MADE,
	WATER_SAMPLERS = 26,
};

enum WaterSampler_t
{
	WATER_WRAPPED,
	WATER_CLAMPED,
	WATER_AROUND,
	WATER_COMPARED,
	WATER_SAMPLER_COUNT
};

// A wide piece is drawn in this many each way, for a world that's bent
static const uint32_t PARTS = 8;
static uint32_t PartsOf( const GmxWaterPiece &piece )
{
	const float wide = MAX( fabsf( piece.corners[1][0] - piece.corners[3][0] ), fabsf( piece.corners[1][1] - piece.corners[3][1] ) );
	return MAX( wide, fabsf( piece.corners[2][0] - piece.corners[0][0] ) ) > 2048.0f ? PARTS : 1;
}
// water.hlsl's SQUARE
static const double SQUARE = 4096.0;
// and PATCH
static const double PATCH = 0.7;
// How often the half size picture of what's behind it is halved again
static const uint32_t MIRROR_LEVELS = 7;
static const uint32_t FOAM_SIZE = 1024, FOAM_LEVELS = 9;

// The usual foam, for a material without its own
bool CVkDevice::MakeWaterFoam()
{
	const VkPipeline pipeline = m_WaterMirrorPipelines[3] = ComputePipeline( g_WaterFoamCS, sizeof( g_WaterFoamCS ), m_WaterLayout );
	VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_R8G8B8A8_UNORM;
	ci.extent = { FOAM_SIZE, FOAM_SIZE, 1 };
	ci.mipLevels = FOAM_LEVELS;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( !pipeline || vmaCreateImage( m_Allocator, &ci, &ai, &m_WaterFoam.image, &m_WaterFoam.alloc, nullptr ) != VK_SUCCESS )
	{
		m_WaterFoam = {};
		return false;
	}
	VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = m_WaterFoam.image;
	vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vci.format = ci.format;
	vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, FOAM_LEVELS, 0, 1 };
	VkImageView first = VK_NULL_HANDLE;
	bool bMade = vkCreateImageView( m_Device, &vci, nullptr, &m_WaterFoam.view ) == VK_SUCCESS;
	vci.subresourceRange.levelCount = 1;
	bMade = bMade && vkCreateImageView( m_Device, &vci, nullptr, &first ) == VK_SUCCESS;
	if ( bMade )
	{
		VkCommandBuffer cmd = Cmd();
		VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
		b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = m_WaterFoam.image;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, FOAM_LEVELS, 0, 1 };
		VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
		dep.imageMemoryBarrierCount = 1;
		dep.pImageMemoryBarriers = &b;
		vkCmdPipelineBarrier2( cmd, &dep );
		const VkDescriptorImageInfo image = { VK_NULL_HANDLE, first, VK_IMAGE_LAYOUT_GENERAL };
		VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		write.dstBinding = WATER_MIRROR_MADE + 1;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		write.pImageInfo = &image;
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline );
		m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_WaterLayout, 0, 1, &write );
		vkCmdDispatch( cmd, FOAM_SIZE / 8, FOAM_SIZE / 8, 1 );
		FullBarrier();
		for ( uint32_t l = 1; l < FOAM_LEVELS; l++ )
		{
			VkImageBlit blit = { { VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1 }, {}, { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, {} };
			const int32_t from = FOAM_SIZE >> ( l - 1 ), to = FOAM_SIZE >> l;
			blit.srcOffsets[1] = { from, from, 1 };
			blit.dstOffsets[1] = { to, to, 1 };
			vkCmdBlitImage( cmd, m_WaterFoam.image, VK_IMAGE_LAYOUT_GENERAL, m_WaterFoam.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR );
			FullBarrier();
		}
	}
	if ( first )
		DestroyLater( first );
	return bMade;
}

// Once, outside of a rendering scope
bool CVkDevice::InitWater()
{
	if ( m_bWaterTried )
		return m_WaterLayout != VK_NULL_HANDLE;
	m_bWaterTried = true;
	VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.maxLod = VK_LOD_CLAMP_NONE;
	sci.maxAnisotropy = MIN( 8.0f, m_Props.limits.maxSamplerAnisotropy );
	sci.anisotropyEnable = sci.maxAnisotropy > 1.0f;
	if ( vkCreateSampler( m_Device, &sci, nullptr, &m_WaterSampler[0] ) != VK_SUCCESS )
		return false;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.anisotropyEnable = VK_FALSE;
	if ( vkCreateSampler( m_Device, &sci, nullptr, &m_WaterSampler[1] ) != VK_SUCCESS )
		return false;

	VkDescriptorSetLayoutBinding b[WATER_SAMPLERS + WATER_SAMPLER_COUNT] = {};
	uint32_t n = 0;
	for ( uint32_t i = 0; i < ARRAYSIZE( b ); i++ )
	{
		if ( i >= WATER_MIRROR_MADE + 3 && i < WATER_SAMPLERS )
			continue;
		VkDescriptorSetLayoutBinding &binding = b[n++];
		binding.binding = i;
		binding.descriptorCount = 1;
		binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT | ( i == WATER_VIEW ? VK_SHADER_STAGE_VERTEX_BIT : 0 );
		binding.descriptorType = i <= WATER_MATERIAL ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i >= WATER_SAMPLERS ? VK_DESCRIPTOR_TYPE_SAMPLER :
			i >= WATER_MIRROR_MADE ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
	}
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = n;
	lci.pBindings = b;
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pSetLayouts = &m_WaterSetLayout;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_WaterSetLayout ) != VK_SUCCESS ||
		vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_WaterLayout ) != VK_SUCCESS )
	{
		Warning( "vk13: no water, its layout couldn't be made\n" );
		m_WaterLayout = VK_NULL_HANDLE;
		return false;
	}
	m_WaterMirrorPipelines[0] = ComputePipeline( g_WaterMirrorCS, sizeof( g_WaterMirrorCS ), m_WaterLayout );
	m_WaterMirrorPipelines[1] = ComputePipeline( g_WaterMirrorSamplesCS, sizeof( g_WaterMirrorSamplesCS ), m_WaterLayout );
	m_WaterMirrorPipelines[2] = ComputePipeline( g_WaterMirrorLessCS, sizeof( g_WaterMirrorLessCS ), m_WaterLayout );
	if ( !MakeWaterFoam() )
		Warning( "vk13: no foam on water\n" );
	return true;
}

void CVkDevice::ShutdownWater()
{
	WaterShaderIdle();
	for ( WaterPipeline_t &p : m_WaterPipelines )
		vkDestroyPipeline( m_Device, p.pipeline, nullptr );
	m_WaterPipelines.RemoveAll();
	for ( VkPipeline &p : m_WaterMirrorPipelines )
	{
		vkDestroyPipeline( m_Device, p, nullptr );
		p = VK_NULL_HANDLE;
	}
	for ( WaterBehind_t &p : m_WaterBehind )
		FreeWaterBehind( p );
	FreeAirImage( m_WaterFoam );
	for ( VkSampler &p : m_WaterSampler )
	{
		vkDestroySampler( m_Device, p, nullptr );
		p = VK_NULL_HANDLE;
	}
	vkDestroyPipelineLayout( m_Device, m_WaterLayout, nullptr );
	vkDestroyDescriptorSetLayout( m_Device, m_WaterSetLayout, nullptr );
	m_WaterLayout = VK_NULL_HANDLE;
	m_WaterSetLayout = VK_NULL_HANDLE;
	m_bWaterTried = false;
}

void CVkDevice::FreeWaterBehind( WaterBehind_t &behind )
{
	if ( behind.view )
		DestroyLater( behind.view );
	if ( behind.image )
		DestroyLater( behind.image, behind.alloc );
	for ( VkImageView view : { behind.mirrorWhole[0], behind.mirrorWhole[1], behind.mirrorFirst[0], behind.mirrorFirst[1], behind.nearnessWhole } )
	{
		if ( view )
			DestroyLater( view );
	}
	for ( VkImageView view : behind.nearnessLevels )
	{
		if ( view )
			DestroyLater( view );
	}
	for ( int i = 0; i < 2; i++ )
	{
		if ( behind.mirror[i] )
			DestroyLater( behind.mirror[i], behind.mirrorAlloc[i] );
	}
	if ( behind.nearness )
		DestroyLater( behind.nearness, behind.nearnessAlloc );
	behind = {};
}

// A picture as big as the view for what's behind the water, or blurring it would take in what's past the view's edges. A frame
// has views of a few sizes
CVkDevice::WaterBehind_t *CVkDevice::WaterBehind( const VkFormatInfo_t *pInfo, uint32_t w, uint32_t h )
{
	WaterBehind_t *pBehind = &m_WaterBehind[0];
	for ( WaterBehind_t &p : m_WaterBehind )
	{
		if ( p.format == pInfo->format && p.size.width == w && p.size.height == h )
		{
			p.used = m_nSubmission;
			return &p;
		}
		if ( p.used < pBehind->used )
			pBehind = &p;
	}
	FreeWaterBehind( *pBehind );
	VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.flags = pInfo->srgb ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = pInfo->format;
	ci.extent = { w, h, 1 };
	ci.mipLevels = 1;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( vmaCreateImage( m_Allocator, &ci, &ai, &pBehind->image, &pBehind->alloc, nullptr ) != VK_SUCCESS )
	{
		*pBehind = {};
		return nullptr;
	}
	VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = pBehind->image;
	vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vci.format = pInfo->srgb ? pInfo->srgb : pInfo->format;
	vci.components = pInfo->swizzle;
	vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	bool bMade = vkCreateImageView( m_Device, &vci, nullptr, &pBehind->view ) == VK_SUCCESS;
	pBehind->mirrorSize = { ( w + 1 ) / 2, ( h + 1 ) / 2 };
	ci.flags = 0;
	ci.format = vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
	ci.extent = { pBehind->mirrorSize.width, pBehind->mirrorSize.height, 1 };
	ci.mipLevels = 1;
	while ( ci.mipLevels < MIRROR_LEVELS && MIN( ci.extent.width, ci.extent.height ) >> ci.mipLevels )
		ci.mipLevels++;
	ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	vci.components = {};
	for ( uint32_t i = 0; i < 2 && bMade; i++ )
	{
		bMade = vmaCreateImage( m_Allocator, &ci, &ai, &pBehind->mirror[i], &pBehind->mirrorAlloc[i], nullptr ) == VK_SUCCESS;
		vci.image = pBehind->mirror[i];
		vci.subresourceRange.levelCount = ci.mipLevels;
		bMade = bMade && vkCreateImageView( m_Device, &vci, nullptr, &pBehind->mirrorWhole[i] ) == VK_SUCCESS;
		vci.subresourceRange.levelCount = 1;
		bMade = bMade && vkCreateImageView( m_Device, &vci, nullptr, &pBehind->mirrorFirst[i] ) == VK_SUCCESS;
	}
	const uint32_t nLevels = ci.mipLevels;
	ci.format = vci.format = VK_FORMAT_R32_SFLOAT;
	ci.mipLevels = WATER_NEARNESS_LEVELS;
	// a level is never nothing across
	ci.extent = { MAX( ci.extent.width, 1u << ( WATER_NEARNESS_LEVELS - 1 ) ), MAX( ci.extent.height, 1u << ( WATER_NEARNESS_LEVELS - 1 ) ), 1 };
	ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	bMade = bMade && vmaCreateImage( m_Allocator, &ci, &ai, &pBehind->nearness, &pBehind->nearnessAlloc, nullptr ) == VK_SUCCESS;
	vci.image = pBehind->nearness;
	for ( uint32_t i = 0; i <= WATER_NEARNESS_LEVELS && bMade; i++ )
	{
		const bool bAll = i == WATER_NEARNESS_LEVELS;
		vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, bAll ? 0 : i, bAll ? WATER_NEARNESS_LEVELS : 1, 0, 1 };
		bMade = vkCreateImageView( m_Device, &vci, nullptr, bAll ? &pBehind->nearnessWhole : &pBehind->nearnessLevels[i] ) == VK_SUCCESS;
	}
	if ( !bMade )
	{
		FreeWaterBehind( *pBehind );
		return nullptr;
	}
	pBehind->format = pInfo->format;
	pBehind->size = { w, h };
	pBehind->levels = nLevels;
	pBehind->used = m_nSubmission;
	return pBehind;
}

// The one for a target, with an artist's look or the usual one. An artist's is made on another thread, null until it's there
VkPipeline CVkDevice::WaterPipeline( VkFormat color, VkFormat depth, uint32_t nSamples, int nShader )
{
	{
		std::lock_guard<std::mutex> lock( m_WaterPipelineMutex );
		for ( const WaterPipeline_t &p : m_WaterPipelines )
		{
			if ( p.color == color && p.depth == depth && p.samples == nSamples && p.shader == nShader )
				return p.pipeline;
		}
	}
	const std::vector<uint32_t> *pCode = nullptr;
	if ( nShader && !( pCode = WaterShaderCode( nShader, nSamples > 1 ) ) )
		return VK_NULL_HANDLE;
	int nPlace;
	{
		std::lock_guard<std::mutex> lock( m_WaterPipelineMutex );
		nPlace = m_WaterPipelines.AddToTail( { color, depth, nSamples, nShader, VK_NULL_HANDLE } );
	}
	auto make = [=] {
		const VkPipeline pipeline = MakeWaterPipeline( color, depth, nSamples, pCode ? pCode->data() : nullptr, pCode ? pCode->size() * 4 : 0 );
		std::lock_guard<std::mutex> lock( m_WaterPipelineMutex );
		m_WaterPipelines[nPlace].pipeline = pipeline;
	};
	if ( pCode )
		WaterShaderQueue( make );
	else
		make();
	std::lock_guard<std::mutex> lock( m_WaterPipelineMutex );
	return m_WaterPipelines[nPlace].pipeline;
}

// Any thread. Without pCode the usual look's
VkPipeline CVkDevice::MakeWaterPipeline( VkFormat color, VkFormat depth, uint32_t nSamples, const uint32_t *pCode, size_t nSize )
{
	struct { const uint32_t *code; size_t size; } shaders[3] = { { g_WaterVS, sizeof( g_WaterVS ) }, { g_WaterPS, sizeof( g_WaterPS ) }, { g_WaterSamplesPS, sizeof( g_WaterSamplesPS ) } };
	if ( pCode )
		shaders[1] = shaders[2] = { pCode, nSize };
	const uint32_t nStages = color ? 2 : 1;
	VkPipelineShaderStageCreateInfo stages[2] = {};
	bool bMade = true;
	for ( uint32_t i = 0; i < nStages; i++ )
	{
		const auto &shader = shaders[i && nSamples > 1 ? 2 : i];
		VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		ci.codeSize = shader.size;
		ci.pCode = shader.code;
		stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
		stages[i].pName = "main";
		bMade = vkCreateShaderModule( m_Device, &ci, nullptr, &stages[i].module ) == VK_SUCCESS && bMade;
	}
	const VkVertexInputBindingDescription binding = { 0, sizeof( WaterPiece_t ), VK_VERTEX_INPUT_RATE_INSTANCE };
	const VkVertexInputAttributeDescription attributes[3] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16 },
		{ 2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof( WaterPiece_t, height ) } };
	VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &binding;
	vi.vertexAttributeDescriptionCount = ARRAYSIZE( attributes );
	vi.pVertexAttributeDescriptions = attributes;
	VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vp.viewportCount = 1;
	vp.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rast = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rast.polygonMode = VK_POLYGON_MODE_FILL;
	rast.cullMode = VK_CULL_MODE_NONE;
	rast.lineWidth = 1.0f;
	// the near plane doesn't cut a hole into it right over the surface
	rast.depthClampEnable = m_bDepthClamp;
	VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = (VkSampleCountFlagBits)nSamples;
	VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	ds.depthTestEnable = VK_TRUE;
	ds.depthWriteEnable = !color;
	VkPipelineColorBlendAttachmentState att = {};
	// alpha has the picture's own uses
	att.colorWriteMask = 0x7;
	VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cb.attachmentCount = color ? 1 : 0;
	cb.pAttachments = &att;
	static const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP };
	VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = ARRAYSIZE( dyn );
	dy.pDynamicStates = dyn;
	VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
	rci.colorAttachmentCount = cb.attachmentCount;
	rci.pColorAttachmentFormats = &color;
	rci.depthAttachmentFormat = depth;
	VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gci.pNext = &rci;
	gci.stageCount = nStages;
	gci.pStages = stages;
	gci.pVertexInputState = &vi;
	gci.pInputAssemblyState = &ia;
	gci.pViewportState = &vp;
	gci.pRasterizationState = &rast;
	gci.pMultisampleState = &ms;
	gci.pDepthStencilState = &ds;
	gci.pColorBlendState = &cb;
	gci.pDynamicState = &dy;
	gci.layout = m_WaterLayout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	if ( !bMade || vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &pipeline ) != VK_SUCCESS )
		Warning( "vk13: couldn't make the water's pipeline\n" );
	for ( uint32_t i = 0; i < nStages; i++ )
		vkDestroyShaderModule( m_Device, stages[i].module, nullptr );
	return pipeline;
}

static double Part( double x )
{
	return x - floor( x );
}

// What goes by the place and the time, in doubles: a float has lost where it is a long way from the origin, or after days
static void PutRipples( WaterMaterial_t &m, const GmxWaterLook &look, const double ( &origin )[3], double time )
{
	// each larger one is as much larger as it can be without coming round together with the ones before it, and goes its own way
	static const double sizes[GMX_WATER_RIPPLES] = { 1.0, 2.618, 7.93, 25.1 }, turns[GMX_WATER_RIPPLES] = { 0.35, -0.55, 0.9, -0.15 }, ways[GMX_WATER_RIPPLES] = { 0.2, 2.9, -0.7, 0.9 };
	const double wide = MAX( (double)look.ripples[1], 1.0 );
	for ( int i = 0; i < GMX_WATER_RIPPLES; i++ )
	{
		const double size = wide * sizes[i], c = cos( turns[i] ) / size, s = sin( turns[i] ) / size;
		// waves of a length go as fast as its square root
		const double gone = look.ripples[2] * sqrt( size ) * time / size;
		m.ripples[i][0] = (float)c;
		m.ripples[i][1] = (float)s;
		const double at[2] = { c * origin[0] - s * origin[1] + cos( ways[i] ) * gone, s * origin[0] + c * origin[1] + sin( ways[i] ) * gone };
		m.ripples[i][2] = (float)Part( at[0] );
		m.ripples[i][3] = (float)Part( at[1] );
		if ( i < GMX_WATER_RIPPLES - 2 )
			continue;
		// the two largest have patches, PATCH of a texture's width, which come round after 256
		float *pPatch = m.patches + ( i - GMX_WATER_RIPPLES + 2 ) * 2;
		pPatch[0] = (float)( Part( at[0] * PATCH / 256.0 ) * 256.0 );
		pPatch[1] = (float)( Part( at[1] * PATCH / 256.0 ) * 256.0 );
	}
	const double foam = MAX( (double)look.foamMore[1], 1.0 );
	m.foam[0] = (float)( 1.0 / foam );
	m.foam[1] = (float)Part( origin[0] / foam );
	m.foam[2] = (float)Part( origin[1] / foam );
	for ( int i = 0; i < 2; i++ )
	{
		m.places[i] = (float)floor( origin[i] / SQUARE );
		m.places[2 + i] = (float)( origin[i] - floor( origin[i] / SQUARE ) * SQUARE );
	}
}

void CVkDevice::DrawWater( const GmxWater &water, const float *pView, const float *pProjection, float flScale )
{
	VK_LOCK();
	SetDepthProjection( pProjection );
	SetAirView( pView );
	// an orthographic view has none
	if ( water.pieceCount <= 0 || !m_bDepthRow || !m_pRenderTargets[0] || !m_bRenderingDepth || !m_Viewport.Width || !m_Viewport.Height )
		return;
	WaterShaderSay();
	EndRendering();
	if ( !InitWater() )
		return;
	CVkTexture *pTarget = m_pRenderTargets[0]->Texture(), *pDepth = m_pDepthStencil->Texture();
	const VkFormatInfo_t *pInfo = pTarget->Info(), *pDepthInfo = pDepth->Info();
	const uint32_t nSamples = pTarget->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? pTarget->m_MultiSample : 1;
	const uint32_t nDepthSamples = pDepth->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? pDepth->m_MultiSample : 1;
	if ( pTarget->Format() == VKFMT_NULL || nSamples != nDepthSamples )
		return;
	const VkFormat colorFormat = pInfo->srgb ? pInfo->srgb : pInfo->format;
	VkPipeline pipeline = WaterPipeline( colorFormat, pDepthInfo->format, nSamples, 0 );
	VkPipeline depthPipeline = WaterPipeline( VK_FORMAT_UNDEFINED, pDepthInfo->format, nSamples, 0 );
	const VkRect2D area = { { (int32_t)m_Viewport.X, (int32_t)m_Viewport.Y },
		{ MIN( m_Viewport.Width, m_pRenderTargets[0]->Width() - MIN( m_pRenderTargets[0]->Width(), m_Viewport.X ) ),
			MIN( m_Viewport.Height, m_pRenderTargets[0]->Height() - MIN( m_pRenderTargets[0]->Height(), m_Viewport.Y ) ) } };
	WaterBehind_t *pBehind = area.extent.width && area.extent.height ? WaterBehind( pInfo, area.extent.width, area.extent.height ) : nullptr;
	if ( !pipeline || !depthPipeline || !pBehind )
		return;

	WaterView_t c;
	memset( &c, 0, sizeof( c ) );
	DxsoState_t air;
	memset( &air, 0, sizeof( air ) );
	const bool bAir = AirView() && m_pAirView->seen;
	if ( bAir )
		AirInto( air, GMX_AIR_WHOLE );
	BendForDraw( air );
	memcpy( c.air, air.air, sizeof( c.air ) + sizeof( c.airPixel ) + sizeof( c.airRay ) + sizeof( c.airVolume ) );
	memcpy( c.airShell, air.airShell, sizeof( c.airShell ) );
	memcpy( c.airLand, air.airLand, sizeof( c.airLand ) );
	memcpy( c.airSky, air.airSky, sizeof( c.airSky ) );
	memcpy( c.airWorld, air.airWorld, sizeof( c.airWorld ) );
	memcpy( c.bend, air.bend, sizeof( c.bend ) );
	c.sun = m_GmxSun;
	const float *row = m_ViewRow;
	double eye[3];
	for ( int i = 0; i < 3; i++ )
	{
		eye[i] = -( (double)row[i] * row[3] + (double)row[4 + i] * row[7] + (double)row[8 + i] * row[11] );
		c.across[i] = row[i];
		c.up[i] = row[4 + i];
		c.ahead[i] = row[8 + i] * m_flViewAhead;
	}
	const bool bReversed = pDepthInfo->reversed;
	c.across[3] = 1.0f / m_Projection[0];
	c.up[3] = 1.0f / m_Projection[1];
	c.middle[0] = m_Projection[2];
	c.middle[1] = m_Projection[3];
	c.middle[2] = 1.0f / pBehind->size.width;
	c.middle[3] = 1.0f / pBehind->size.height;
	c.port[0] = (float)m_Viewport.X;
	c.port[1] = (float)m_Viewport.Y;
	c.port[2] = (float)m_Viewport.Width;
	c.port[3] = (float)m_Viewport.Height;
	c.depthRow[0] = bReversed ? m_DepthRow[2] : m_DepthRow[0];
	c.depthRow[1] = bReversed ? m_DepthRow[3] : m_DepthRow[1];
	c.quality[0] = water.mirrorsScreen ? 48.0f : 0.0f;
	// integer HDR draws reflections at a quarter
	c.quality[1] = g_pHardwareConfig->GetHDRType() == HDR_TYPE_INTEGER ? 4.0f : 1.0f;
	CVkTexture *pSky = GmxTextureOf( water.skyCubemap );
	if ( pSky && ( pSky->IsHostOnly() || pSky->GetType() != D3DRTYPE_CUBETEXTURE ) )
		pSky = nullptr;
	if ( pSky )
		Transition( pSky, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	c.quality[2] = water.painted ? 2.0f : pSky ? 1.0f : 0.0f;
	// what cubemaps are multiplied by in the last draw's range
	c.quality[3] = m_PSConstF[30][2] > 0.0f ? m_PSConstF[30][2] : 1.0f;
	memcpy( c.paint, water.paint, sizeof( c.paint ) );
	c.depths[0] = c.depthRow[1];
	c.depths[1] = c.depthRow[0];
	c.depths[2] = m_DepthRow[2] != 0.0f ? (float)( fabs( (double)m_DepthRow[1] / m_DepthRow[2] ) * 0.98 ) : 1e30f;
	c.depths[3] = (float)nSamples;
	const bool bFloat = pTarget->Format() == D3DFMT_A16B16G16R16F;
	c.light[0] = flScale;
	c.light[1] = pInfo->srgb || bFloat ? 1.0f : 0.0f;
	c.light[2] = bFloat ? 0.0f : 1.0f / 255.0f;
	c.light[3] = (float)fmod( water.time, 3600.0 );
	for ( int i = 0; i < 3; i++ )
	{
		c.ground[i][i] = 1.0f;
		c.ground[i][3] = (float)eye[i];
	}
	c.surface[0] = (float)( water.pieces[water.pieceCount - 1].height - eye[2] );

	EndRendering();
	GpuStamp( GMX_GPU_WATER, false );
	const VkDeviceSize nAlign = MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment );
	UploadSlice_t view = Upload( sizeof( c ), nAlign );
	memcpy( view.ptr, &c, sizeof( c ) );
	UploadSlice_t pieces = Upload( sizeof( WaterPiece_t ) * water.pieceCount, 16 );
	WaterPiece_t *pPieces = (WaterPiece_t *)pieces.ptr;
	for ( int i = 0; i < water.pieceCount; i++ )
	{
		// from the eye
		const GmxWaterPiece &from = water.pieces[i];
		WaterPiece_t to;
		for ( int k = 0; k < 4; k++ )
		{
			to.corners[k][0] = (float)( from.corners[k][0] - eye[0] );
			to.corners[k][1] = (float)( from.corners[k][1] - eye[1] );
		}
		to.height = (float)( from.height - eye[2] );
		to.parts = (float)PartsOf( from );
		pPieces[i] = to;
	}
	const double origin[3] = { water.origin[0] + eye[0], water.origin[1] + eye[1], water.origin[2] + eye[2] };
	CUtlVector<UploadSlice_t> materials;
	CUtlVector<CVkTexture *> textures;
	for ( int i = 0; i < water.lookCount; i++ )
	{
		const GmxWaterLook &look = water.looks[i];
		WaterMaterial_t m;
		memset( &m, 0, sizeof( m ) );
		memcpy( m.numbers, &look, sizeof( m.numbers ) );
		memcpy( m.constants, look.constants, sizeof( m.constants ) );
		PutRipples( m, look, origin, water.time );
		for ( int k = 0; k < GMX_WATER_TEXTURES; k++ )
		{
			CVkTexture *pTexture = GmxTextureOf( look.textures[k] );
			if ( pTexture && ( pTexture->IsHostOnly() || pTexture->GetType() != D3DRTYPE_TEXTURE || pTexture == pTarget || pTexture == pDepth ) )
				pTexture = nullptr;
			if ( pTexture )
				Transition( pTexture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			textures.AddToTail( pTexture );
			if ( k < 4 )
				m.has[k] = pTexture != nullptr || ( k == GMX_WATER_FOAM && m_WaterFoam.view );
		}
		const int n = materials.AddToTail( Upload( sizeof( m ), nAlign ) );
		memcpy( materials[n].ptr, &m, sizeof( m ) );
	}
	CVkTexture *pCascades[GMX_SUN_CASCADES];
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
	{
		pCascades[i] = m_pGmxCascades[i] ? m_pGmxCascades[i] : m_pGmxNoCascade;
		Transition( pCascades[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}

	// what's behind it
	VkCommandBuffer cmd = Cmd();
	Transition( pTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	b.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
	b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = pBehind->image;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;
	vkCmdPipelineBarrier2( cmd, &dep );
	const VkImageSubresourceLayers from = { VK_IMAGE_ASPECT_COLOR_BIT, m_pRenderTargets[0]->Level(), m_pRenderTargets[0]->Layer(), 1 }, to = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	const VkOffset3D corner = { area.offset.x, area.offset.y, 0 };
	if ( nSamples > 1 )
	{
		const VkImageResolve resolve = { from, corner, to, { 0, 0, 0 }, { area.extent.width, area.extent.height, 1 } };
		vkCmdResolveImage( cmd, pTarget->Image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pBehind->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &resolve );
	}
	else
	{
		const VkImageCopy copy = { from, corner, to, { 0, 0, 0 }, { area.extent.width, area.extent.height, 1 } };
		vkCmdCopyImage( cmd, pTarget->Image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pBehind->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy );
	}
	b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
	b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier2( cmd, &dep );

	// and half as big, to be mirrored and blurred
	Transition( pDepth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL );
	b.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
	b.srcAccessMask = 0;
	b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	b.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b.subresourceRange.levelCount = pBehind->levels;
	for ( VkImage image : pBehind->mirror )
	{
		b.image = image;
		vkCmdPipelineBarrier2( cmd, &dep );
	}
	b.image = pBehind->nearness;
	b.subresourceRange.levelCount = WATER_NEARNESS_LEVELS;
	vkCmdPipelineBarrier2( cmd, &dep );
	const VkDescriptorBufferInfo viewInfo = { view.buffer, view.offset, sizeof( c ) };
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_WaterMirrorPipelines[nSamples > 1] );
	PushWaterMirror( viewInfo, *pBehind, 0 );
	vkCmdDispatch( cmd, ( pBehind->mirrorSize.width + 7 ) / 8, ( pBehind->mirrorSize.height + 7 ) / 8, 1 );
	FullBarrier();
	for ( uint32_t l = 1; l < MAX( pBehind->levels, WATER_NEARNESS_LEVELS ); l++ )
	{
		if ( l < WATER_NEARNESS_LEVELS )
		{
			vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_WaterMirrorPipelines[2] );
			PushWaterMirror( viewInfo, *pBehind, l );
			vkCmdDispatch( cmd, ( ( pBehind->mirrorSize.width >> l ) + 7 ) / 8, ( ( pBehind->mirrorSize.height >> l ) + 7 ) / 8, 1 );
		}
		if ( l >= pBehind->levels )
		{
			FullBarrier();
			continue;
		}
		VkImageBlit blit = { { VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1 }, {}, { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, {} };
		blit.srcOffsets[1] = { (int32_t)( pBehind->mirrorSize.width >> ( l - 1 ) ), (int32_t)( pBehind->mirrorSize.height >> ( l - 1 ) ), 1 };
		blit.dstOffsets[1] = { (int32_t)( pBehind->mirrorSize.width >> l ), (int32_t)( pBehind->mirrorSize.height >> l ), 1 };
		for ( VkImage image : pBehind->mirror )
			vkCmdBlitImage( cmd, image, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR );
		FullBarrier();
	}

	const float w = (float)m_Viewport.Width, h = (float)m_Viewport.Height;
	const VkViewport viewport = { (float)m_Viewport.X, (float)m_Viewport.Y + h, w, -h, m_Viewport.MinZ, m_Viewport.MaxZ };
	auto draw = [&]( bool bColor ) {
		Transition( pDepth, bColor ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
		VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO }, depth = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
		color.loadOp = depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		color.storeOp = depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depth.imageView = pDepth->AttachmentView( m_pDepthStencil->Layer(), m_pDepthStencil->Level(), false );
		depth.imageLayout = pDepth->m_Layout;
		VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
		ri.renderArea = area;
		ri.layerCount = 1;
		ri.pDepthAttachment = &depth;
		if ( bColor )
		{
			Transition( pTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
			color.imageView = pTarget->AttachmentView( m_pRenderTargets[0]->Layer(), m_pRenderTargets[0]->Level(), pInfo->srgb != VK_FORMAT_UNDEFINED );
			color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			ri.colorAttachmentCount = 1;
			ri.pColorAttachments = &color;
		}
		vkCmdBeginRendering( cmd, &ri );
		VkPipeline bound = bColor ? pipeline : depthPipeline;
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound );
		vkCmdSetViewport( cmd, 0, 1, &viewport );
		vkCmdSetScissor( cmd, 0, 1, &area );
		vkCmdSetDepthCompareOp( cmd, bReversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL );
		vkCmdBindVertexBuffers( cmd, 0, 1, &pieces.buffer, &pieces.offset );
		for ( int i = 0; i < water.pieceCount; )
		{
			const int nLook = water.pieces[i].look, first = i;
			const uint32_t nParts = PartsOf( water.pieces[i] );
			while ( i < water.pieceCount && water.pieces[i].look == nLook && PartsOf( water.pieces[i] ) == nParts )
				i++;
			const GmxWaterLook &look = water.looks[nLook];
			const VkPipeline own = bColor && look.shader && water.shaders ? WaterPipeline( colorFormat, pDepthInfo->format, nSamples, look.shader ) : VK_NULL_HANDLE;
			if ( const VkPipeline its = own ? own : bColor ? pipeline : depthPipeline; its != bound )
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = its );
			PushWater( viewInfo, { materials[nLook].buffer, materials[nLook].offset, sizeof( WaterMaterial_t ) }, *pBehind, bAir, pSky, pCascades, &textures[nLook * GMX_WATER_TEXTURES], look.asTheyAre );
			vkCmdDraw( cmd, nParts * nParts * 6, i - first, 0, first );
		}
		vkCmdEndRendering( cmd );
	};
	draw( true );
	draw( false );
	GpuStamp( GMX_GPU_WATER, true );
	m_bStateLost = true;
	DrawRecorded();
}

void CVkDevice::PushWater( const VkDescriptorBufferInfo &view, const VkDescriptorBufferInfo &material, const WaterBehind_t &behind, bool bAir, CVkTexture *pSky, CVkTexture *const *ppCascades, CVkTexture *const *ppTextures, uint32_t nAsTheyAre )
{
	VkWriteDescriptorSet writes[WATER_SAMPLERS + WATER_SAMPLER_COUNT];
	VkDescriptorImageInfo images[WATER_SAMPLERS + WATER_SAMPLER_COUNT];
	uint32_t n = 0;
	auto write = [&]( uint32_t binding, VkDescriptorType type ) -> VkWriteDescriptorSet & {
		VkWriteDescriptorSet &w = writes[n++];
		w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		w.dstBinding = binding;
		w.descriptorCount = 1;
		w.descriptorType = type;
		return w;
	};
	auto image = [&]( uint32_t binding, VkImageView from, VkImageLayout layout ) {
		images[binding] = { VK_NULL_HANDLE, from, layout };
		write( binding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ).pImageInfo = &images[binding];
	};
	write( WATER_VIEW, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ).pBufferInfo = &view;
	write( WATER_MATERIAL, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ).pBufferInfo = &material;
	const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	image( WATER_BEHIND, behind.view, read );
	image( WATER_DEPTH, m_pDepthStencil->Texture()->View( false ), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL );
	const VkImageView volume = DummyTexture( DXSO_SAMPLER_VOLUME )->View( false ), flat = DummyTexture( DXSO_SAMPLER_2D )->View( false );
	image( WATER_AIR, bAir ? m_pAirView->lights.view : volume, bAir ? VK_IMAGE_LAYOUT_GENERAL : read );
	image( WATER_AIR + 1, bAir ? m_pAirView->lefts.view : volume, bAir ? VK_IMAGE_LAYOUT_GENERAL : read );
	image( WATER_AIR_AROUND, bAir ? MirroredSky().view : flat, bAir ? VK_IMAGE_LAYOUT_GENERAL : read );
	image( WATER_SKY, ( pSky ? pSky : DummyTexture( DXSO_SAMPLER_CUBE ) )->View( pSky && pSky->Info()->srgb ), read );
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
		image( WATER_CASCADES + i, ppCascades[i]->View( false ), read );
	image( WATER_MIRROR, behind.mirrorWhole[0], VK_IMAGE_LAYOUT_GENERAL );
	image( WATER_SOFT, behind.mirrorWhole[1], VK_IMAGE_LAYOUT_GENERAL );
	image( WATER_MIRROR + 1, behind.nearnessWhole, VK_IMAGE_LAYOUT_GENERAL );
	for ( int i = 0; i < GMX_WATER_TEXTURES; i++ )
	{
		const bool bFoam = i == GMX_WATER_FOAM && !ppTextures[i] && m_WaterFoam.view;
		image( WATER_TEXTURES + i, bFoam ? m_WaterFoam.view : ppTextures[i] ? ppTextures[i]->View( i >= GMX_WATER_MIRROR && !( nAsTheyAre & ( 1u << i ) ) ) : flat, bFoam ? VK_IMAGE_LAYOUT_GENERAL : read );
	}
	const VkSampler samplers[WATER_SAMPLER_COUNT] = { m_WaterSampler[0], m_WaterSampler[1], bAir ? m_AirSkySampler : m_WaterSampler[1], m_GmxCompareSampler };
	for ( int i = 0; i < WATER_SAMPLER_COUNT; i++ )
	{
		images[WATER_SAMPLERS + i] = { samplers[i], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
		write( WATER_SAMPLERS + i, VK_DESCRIPTOR_TYPE_SAMPLER ).pImageInfo = &images[WATER_SAMPLERS + i];
	}
	m_pfnPushDescriptorSet( Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, m_WaterLayout, 0, n, writes );
}

// nLevel for one from the level before it
void CVkDevice::PushWaterMirror( const VkDescriptorBufferInfo &view, const WaterBehind_t &behind, uint32_t nLevel )
{
	const VkDescriptorImageInfo images[6] = { { VK_NULL_HANDLE, behind.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
		{ VK_NULL_HANDLE, m_pDepthStencil->Texture()->View( false ), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL },
		{ VK_NULL_HANDLE, behind.nearnessLevels[nLevel ? nLevel - 1 : 0], VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, behind.nearnessLevels[nLevel], VK_IMAGE_LAYOUT_GENERAL },
		{ VK_NULL_HANDLE, behind.mirrorFirst[0], VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, behind.mirrorFirst[1], VK_IMAGE_LAYOUT_GENERAL } };
	static const uint32_t bindings[6] = { WATER_BEHIND, WATER_DEPTH, WATER_MIRROR + 1, WATER_MIRROR_MADE, WATER_MIRROR_MADE + 1, WATER_MIRROR_MADE + 2 };
	VkWriteDescriptorSet writes[7] = {};
	for ( int i = 0; i < 7; i++ )
	{
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstBinding = i ? bindings[i - 1] : WATER_VIEW;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = !i ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i < 4 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		if ( i )
			writes[i].pImageInfo = &images[i - 1];
		else
			writes[i].pBufferInfo = &view;
	}
	m_pfnPushDescriptorSet( Cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, m_WaterLayout, 0, 7, writes );
}
