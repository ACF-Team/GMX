// Water's surface. What's drawn so far is copied, and the water drawn over it reads that and the depth buffer (water.hlsl).
// Then it goes into the depth buffer itself

#include "vkwater.h"
#include <vk_mem_alloc.h>

#include "water_vert.h"
#include "water_frag.h"
#include "water_samples_frag.h"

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
	WATER_SAMPLERS = 20,
};

enum WaterSampler_t
{
	WATER_WRAPPED,
	WATER_CLAMPED,
	WATER_AROUND,
	WATER_COMPARED,
	WATER_SAMPLER_COUNT
};

// water.hlsl's PIECES
static const uint32_t PIECES = 8;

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
		if ( i >= WATER_TEXTURES + GMX_WATER_TEXTURES && i < WATER_SAMPLERS )
			continue;
		VkDescriptorSetLayoutBinding &binding = b[n++];
		binding.binding = i;
		binding.descriptorCount = 1;
		binding.stageFlags = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		binding.descriptorType = i <= WATER_MATERIAL ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i >= WATER_SAMPLERS ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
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
	return true;
}

void CVkDevice::ShutdownWater()
{
	for ( WaterPipeline_t &p : m_WaterPipelines )
		vkDestroyPipeline( m_Device, p.pipeline, nullptr );
	m_WaterPipelines.RemoveAll();
	for ( WaterBehind_t &p : m_WaterBehind )
		FreeWaterBehind( p );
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
	behind = {};
}

// A picture as big as the target for what's behind the water. Views go into targets of a few sizes, and it's kept for the biggest
CVkDevice::WaterBehind_t *CVkDevice::WaterBehind( const VkFormatInfo_t *pInfo, uint32_t w, uint32_t h )
{
	WaterBehind_t *pBehind = &m_WaterBehind[0];
	for ( WaterBehind_t &p : m_WaterBehind )
	{
		if ( p.format == pInfo->format )
		{
			if ( p.size.width >= w && p.size.height >= h )
				return &p;
			w = MAX( w, p.size.width );
			h = MAX( h, p.size.height );
			pBehind = &p;
			break;
		}
		if ( !p.image )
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
	if ( vkCreateImageView( m_Device, &vci, nullptr, &pBehind->view ) != VK_SUCCESS )
	{
		FreeWaterBehind( *pBehind );
		return nullptr;
	}
	pBehind->format = pInfo->format;
	pBehind->size = { w, h };
	return pBehind;
}

VkPipeline CVkDevice::WaterPipeline( VkFormat color, VkFormat depth, bool bStencil, uint32_t nSamples )
{
	for ( const WaterPipeline_t &p : m_WaterPipelines )
	{
		if ( p.color == color && p.depth == depth && p.samples == nSamples )
			return p.pipeline;
	}
	const struct { const uint32_t *code; size_t size; } shaders[3] = { { g_WaterVS, sizeof( g_WaterVS ) }, { g_WaterPS, sizeof( g_WaterPS ) }, { g_WaterSamplesPS, sizeof( g_WaterSamplesPS ) } };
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
	const VkVertexInputBindingDescription binding = { 0, sizeof( WaterCorner_t ), VK_VERTEX_INPUT_RATE_INSTANCE };
	const VkVertexInputAttributeDescription attributes[2] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32_SFLOAT, offsetof( WaterCorner_t, height ) } };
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
	if ( bStencil )
		rci.stencilAttachmentFormat = depth;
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
	m_WaterPipelines.AddToTail( { color, depth, nSamples, pipeline } );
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
	static const double sizes[GMX_WATER_RIPPLES] = { 1.0, 2.618, 6.854, 17.944 }, turns[GMX_WATER_RIPPLES] = { 0.35, -0.55, 0.9, -0.15 }, ways[GMX_WATER_RIPPLES] = { 0.2, 2.9, -0.7, 0.9 };
	const double wide = MAX( (double)look.ripples[1], 1.0 );
	for ( int i = 0; i < GMX_WATER_RIPPLES; i++ )
	{
		const double size = wide * sizes[i], c = cos( turns[i] ) / size, s = sin( turns[i] ) / size;
		// waves of a length go as fast as its square root
		const double gone = look.ripples[2] * sqrt( size ) * time / size;
		m.ripples[i][0] = (float)c;
		m.ripples[i][1] = (float)s;
		m.ripples[i][2] = (float)Part( c * origin[0] - s * origin[1] + cos( ways[i] ) * gone );
		m.ripples[i][3] = (float)Part( s * origin[0] + c * origin[1] + sin( ways[i] ) * gone );
	}
	const double foam = MAX( (double)look.foamMore[1], 1.0 );
	m.foam[0] = (float)( 1.0 / foam );
	m.foam[1] = (float)Part( origin[0] / foam );
	m.foam[2] = (float)Part( origin[1] / foam );
}

void CVkDevice::DrawWater( const GmxWater &water, const float *pView, const float *pProjection, float flScale )
{
	VK_LOCK();
	SetDepthProjection( pProjection );
	SetAirView( pView );
	// an orthographic view has none
	if ( water.squareCount <= 0 || !m_bDepthRow || !m_pRenderTargets[0] || !m_bRenderingDepth || !m_Viewport.Width || !m_Viewport.Height || !InitWater() )
		return;
	CVkTexture *pTarget = m_pRenderTargets[0]->Texture(), *pDepth = m_pDepthStencil->Texture();
	const VkFormatInfo_t *pInfo = pTarget->Info(), *pDepthInfo = pDepth->Info();
	const uint32_t nSamples = pTarget->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? pTarget->m_MultiSample : 1;
	const uint32_t nDepthSamples = pDepth->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? pDepth->m_MultiSample : 1;
	if ( pTarget->Format() == VKFMT_NULL || nSamples != nDepthSamples )
		return;
	VkPipeline pipeline = WaterPipeline( pInfo->srgb ? pInfo->srgb : pInfo->format, pDepthInfo->format, false, nSamples );
	VkPipeline depthPipeline = WaterPipeline( VK_FORMAT_UNDEFINED, pDepthInfo->format, false, nSamples );
	WaterBehind_t *pBehind = WaterBehind( pInfo, m_pRenderTargets[0]->Width(), m_pRenderTargets[0]->Height() );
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
	c.depths[0] = c.depthRow[1];
	c.depths[1] = c.depthRow[0];
	c.depths[2] = m_DepthRow[2] != 0.0f ? (float)( fabs( (double)m_DepthRow[1] / m_DepthRow[2] ) * 0.98 ) : 1e30f;
	c.depths[3] = (float)nSamples;
	const bool bFloat = pTarget->Format() == D3DFMT_A16B16G16R16F;
	c.light[0] = flScale;
	c.light[1] = pInfo->srgb || bFloat ? 1.0f : 0.0f;
	c.light[2] = bFloat ? 0.0f : 1.0f / 255.0f;
	c.light[3] = (float)fmod( water.time, 3600.0 );
	c.ground[0][0] = c.ground[1][1] = c.ground[2][2] = 1.0f;

	EndRendering();
	GpuStamp( GMX_GPU_WATER, false );
	const VkDeviceSize nAlign = MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment );
	UploadSlice_t view = Upload( sizeof( c ), nAlign );
	memcpy( view.ptr, &c, sizeof( c ) );
	UploadSlice_t corners = Upload( sizeof( WaterCorner_t ) * water.squareCount, 16 );
	WaterCorner_t *pCorners = (WaterCorner_t *)corners.ptr;
	for ( int i = 0; i < water.squareCount; i++ )
	{
		// from the eye
		const GmxWaterSquare &from = water.squares[i];
		pCorners[i] = { { (float)( from.min[0] - eye[0] ), (float)( from.min[1] - eye[1] ), (float)( from.max[0] - eye[0] ), (float)( from.max[1] - eye[1] ) }, (float)( from.height - eye[2] ) };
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
				m.has[k] = pTexture != nullptr;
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
	const VkRect2D area = { { (int32_t)m_Viewport.X, (int32_t)m_Viewport.Y },
		{ MIN( m_Viewport.Width, m_pRenderTargets[0]->Width() - MIN( m_pRenderTargets[0]->Width(), m_Viewport.X ) ),
			MIN( m_Viewport.Height, m_pRenderTargets[0]->Height() - MIN( m_pRenderTargets[0]->Height(), m_Viewport.Y ) ) } };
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
		const VkImageResolve resolve = { from, corner, to, corner, { area.extent.width, area.extent.height, 1 } };
		vkCmdResolveImage( cmd, pTarget->Image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pBehind->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &resolve );
	}
	else
	{
		const VkImageCopy copy = { from, corner, to, corner, { area.extent.width, area.extent.height, 1 } };
		vkCmdCopyImage( cmd, pTarget->Image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pBehind->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy );
	}
	b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
	b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
	b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier2( cmd, &dep );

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
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bColor ? pipeline : depthPipeline );
		vkCmdSetViewport( cmd, 0, 1, &viewport );
		vkCmdSetScissor( cmd, 0, 1, &area );
		vkCmdSetDepthCompareOp( cmd, bReversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL );
		vkCmdBindVertexBuffers( cmd, 0, 1, &corners.buffer, &corners.offset );
		for ( int i = 0; i < water.squareCount; )
		{
			const int nLook = water.squares[i].look, first = i;
			while ( i < water.squareCount && water.squares[i].look == nLook )
				i++;
			PushWater( { view.buffer, view.offset, sizeof( c ) }, { materials[nLook].buffer, materials[nLook].offset, sizeof( WaterMaterial_t ) }, *pBehind, bAir, pCascades, &textures[nLook * GMX_WATER_TEXTURES] );
			vkCmdDraw( cmd, PIECES * PIECES * 6, i - first, 0, first );
		}
		vkCmdEndRendering( cmd );
	};
	draw( true );
	draw( false );
	GpuStamp( GMX_GPU_WATER, true );
	m_bStateLost = true;
	DrawRecorded();
}

void CVkDevice::PushWater( const VkDescriptorBufferInfo &view, const VkDescriptorBufferInfo &material, const WaterBehind_t &behind, bool bAir, CVkTexture *const *ppCascades, CVkTexture *const *ppTextures )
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
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
		image( WATER_CASCADES + i, ppCascades[i]->View( false ), read );
	for ( int i = 0; i < GMX_WATER_TEXTURES; i++ )
		image( WATER_TEXTURES + i, ppTextures[i] ? ppTextures[i]->View( i == GMX_WATER_FOAM ) : flat, read );
	const VkSampler samplers[WATER_SAMPLER_COUNT] = { m_WaterSampler[0], m_WaterSampler[1], bAir ? m_AirSkySampler : m_WaterSampler[1], m_GmxCompareSampler };
	for ( int i = 0; i < WATER_SAMPLER_COUNT; i++ )
	{
		images[WATER_SAMPLERS + i] = { samplers[i], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
		write( WATER_SAMPLERS + i, VK_DESCRIPTOR_TYPE_SAMPLER ).pImageInfo = &images[WATER_SAMPLERS + i];
	}
	m_pfnPushDescriptorSet( Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, m_WaterLayout, 0, n, writes );
}
