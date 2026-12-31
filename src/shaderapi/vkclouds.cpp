// Clouds. A quarter of a half size picture is gone through each time (clouds.comp), put together with the last ones
// (clouds_keep.comp) and laid over what's drawn (clouds.frag)

#include "vkair.h"
#include <vk_mem_alloc.h>

#include "cloud_shapes_comp.h"
#include "cloud_edges_comp.h"
#include "clouds_comp.h"
#include "clouds_samples_comp.h"
#include "clouds_keep_comp.h"
#include "clouds_keep_samples_comp.h"
#include "clouds_shadow_comp.h"
#include "clouds_around_comp.h"

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

// clouds.glsl's Clouds
struct CloudConstants_t
{
	struct
	{
		float shell[4], look[4], color[4], rows[3][4], places[5][4];
	} clouds[GMX_CLOUDS];
	float past[3][4];
	float pastView[4];
	float depths[4];
	int port[4];
	int sizes[4];
	int count[4];
	float quality[4];
	float shadowAcross[4], shadowUp[4], shadowMiddle[3][4], shadowWide[4];
	int slice[4];
};

struct CloudQuality_t
{
	float steps, growth, lightSteps;
};

static const CloudQuality_t s_CloudQualities[] = { { 96.0f, 0.02f, 3.0f }, { 192.0f, 0.012f, 4.0f }, { 320.0f, 0.008f, 5.0f } };

// The sky around, for the sea
static const uint32_t AROUND_SIZE[2] = { 256, 128 };
static const uint32_t NOISE_SIZE = 128, SHADOW_SIZE = 256, SHADOWS = 3;
// How many clouds wide half of each is
static const double s_ShadowWidths[SHADOWS] = { 3.5, 16.0, 90.0 };

// How many clouds wide the noises are: where there are any, twice, a cloud's shape, its edges and systems of them
static const double s_Repeats[5] = { 17.0, 59.0, 2.9, 0.62, 640.0 };
// clouds.glsl's Askew and AskewMore
static const double s_Turns[5][2] = { { 1.0, 0.0 }, { 0.8, 0.6 }, { 1.0, 0.0 }, { 1.0, 0.0 }, { 0.28, -0.96 } };

bool CVkDevice::MakeCloudNoise( AirImage_t &image, uint32_t nSize, CloudPass_t pass )
{
	EndRendering();
	uint32_t nLevels = 1;
	while ( ( nSize >> nLevels ) >= 4 )
		nLevels++;
	VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = VK_IMAGE_TYPE_3D;
	ci.format = VK_FORMAT_R8G8B8A8_UNORM;
	ci.extent = { nSize, nSize, nSize };
	ci.mipLevels = nLevels;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( vmaCreateImage( m_Allocator, &ci, &ai, &image.image, &image.alloc, nullptr ) != VK_SUCCESS )
	{
		image = {};
		return false;
	}
	VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = image.image;
	vci.viewType = VK_IMAGE_VIEW_TYPE_3D;
	vci.format = ci.format;
	vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, nLevels, 0, 1 };
	AirImage_t first = {};
	if ( vkCreateImageView( m_Device, &vci, nullptr, &image.view ) != VK_SUCCESS )
		return false;
	vci.subresourceRange.levelCount = 1;
	if ( vkCreateImageView( m_Device, &vci, nullptr, &first.view ) != VK_SUCCESS )
		return false;
	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = image.image;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, nLevels, 0, 1 };
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;
	VkCommandBuffer cmd = Cmd();
	vkCmdPipelineBarrier2( cmd, &dep );
	const AirImage_t *made[2] = { &first };
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CloudPipelines[pass] );
	PushClouds( VK_PIPELINE_BIND_POINT_COMPUTE, nullptr, nullptr, made, nullptr );
	vkCmdDispatch( cmd, nSize / 8, nSize / 8, nSize / 4 );
	FullBarrier();
	for ( uint32_t l = 1; l < nLevels; l++ )
	{
		VkImageBlit blit = {};
		blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1 };
		blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 };
		const int32_t from = nSize >> ( l - 1 ), to = nSize >> l;
		blit.srcOffsets[1] = { from, from, from };
		blit.dstOffsets[1] = { to, to, to };
		vkCmdBlitImage( cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR );
		FullBarrier();
	}
	DestroyLater( first.view );
	return true;
}

bool CVkDevice::InitClouds()
{
	if ( m_bCloudsTried )
		return m_CloudEdges.view != VK_NULL_HANDLE;
	m_bCloudsTried = true;
	VkDescriptorSetLayoutBinding b[16] = {};
	for ( uint32_t i = 0; i < ARRAYSIZE( b ); i++ )
	{
		b[i].binding = i;
		b[i].descriptorCount = 1;
		b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		b[i].descriptorType = i == 0 || i == 6 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i == 10 || i == 11 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	}
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = ARRAYSIZE( b );
	lci.pBindings = b;
	const VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( float ) };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pSetLayouts = &m_CloudSetLayout;
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.maxLod = VK_LOD_CLAMP_NONE;
	bool bMade = vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_CloudSetLayout ) == VK_SUCCESS &&
		vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_CloudLayout ) == VK_SUCCESS && vkCreateSampler( m_Device, &sci, nullptr, &m_CloudSampler ) == VK_SUCCESS;
	const struct { const uint32_t *code; size_t size; } passes[CLOUD_PASSES] = {
		{ g_CloudShapesCS, sizeof( g_CloudShapesCS ) }, { g_CloudEdgesCS, sizeof( g_CloudEdgesCS ) }, { g_CloudsCS, sizeof( g_CloudsCS ) },
		{ g_CloudsSamplesCS, sizeof( g_CloudsSamplesCS ) }, { g_CloudsKeepCS, sizeof( g_CloudsKeepCS ) }, { g_CloudsKeepSamplesCS, sizeof( g_CloudsKeepSamplesCS ) },
		{ g_CloudsShadowCS, sizeof( g_CloudsShadowCS ) },
		{ g_CloudsAroundCS, sizeof( g_CloudsAroundCS ) } };
	for ( int i = 0; i < CLOUD_PASSES && bMade; i++ )
	{
		m_CloudPipelines[i] = ComputePipeline( passes[i].code, passes[i].size, m_CloudLayout );
		bMade = m_CloudPipelines[i] != VK_NULL_HANDLE;
	}
	bMade = bMade && MakeAirImage( m_CloudShadow, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R16_SFLOAT, SHADOW_SIZE, SHADOW_SIZE * SHADOWS, 1, 1 );
	for ( AirImage_t &around : m_CloudAround )
		bMade = bMade && MakeAirImage( around, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, AROUND_SIZE[0], AROUND_SIZE[1], 1, 1 );
	bMade = bMade && MakeCloudNoise( m_CloudShapes, NOISE_SIZE, CLOUD_SHAPES ) && MakeCloudNoise( m_CloudEdges, NOISE_SIZE, CLOUD_EDGES );
	if ( !bMade )
	{
		Warning( "vk13: no clouds, their passes couldn't be made\n" );
		FreeAirImage( m_CloudEdges );
	}
	return bMade;
}

void CVkDevice::ShutdownClouds()
{
	for ( AirImage_t *p : { &m_CloudShapes, &m_CloudEdges, &m_CloudShadow, &m_CloudAround[0], &m_CloudAround[1], &m_CloudTraced[0], &m_CloudTraced[1], &m_CloudKept[0][0], &m_CloudKept[0][1], &m_CloudKept[1][0], &m_CloudKept[1][1] } )
		FreeAirImage( *p );
	for ( VkPipeline &p : m_CloudPipelines )
	{
		vkDestroyPipeline( m_Device, p, nullptr );
		p = VK_NULL_HANDLE;
	}
	vkDestroySampler( m_Device, m_CloudSampler, nullptr );
	vkDestroyPipelineLayout( m_Device, m_CloudLayout, nullptr );
	vkDestroyDescriptorSetLayout( m_Device, m_CloudSetLayout, nullptr );
	m_CloudSampler = VK_NULL_HANDLE;
	m_CloudLayout = VK_NULL_HANDLE;
	m_CloudSetLayout = VK_NULL_HANDLE;
	m_CloudSize = {};
	m_CloudPast.there = false;
	m_flCloudAround = 0.0;
	m_nCloudSlices = 0;
}

void CVkDevice::PushClouds( VkPipelineBindPoint point, const VkDescriptorBufferInfo *pAir, const VkDescriptorBufferInfo *pClouds, const AirImage_t *const *ppMade, const AirImage_t *pRead )
{
	VkWriteDescriptorSet writes[16];
	VkDescriptorImageInfo images[16];
	uint32_t n = 0;
	auto write = [&]( uint32_t binding, VkDescriptorType type ) -> VkWriteDescriptorSet & {
		VkWriteDescriptorSet &w = writes[n++];
		w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		w.dstBinding = binding;
		w.descriptorCount = 1;
		w.descriptorType = type;
		return w;
	};
	auto image = [&]( uint32_t binding, VkDescriptorType type, VkSampler sampler, VkImageView view, VkImageLayout layout ) {
		if ( !view )
			return;
		images[binding] = { sampler, view, layout };
		write( binding, type ).pImageInfo = &images[binding];
	};
	auto sampled = [&]( uint32_t binding, VkSampler sampler, const AirImage_t &from ) {
		image( binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampler, from.view, VK_IMAGE_LAYOUT_GENERAL );
	};
	if ( pAir )
	{
		write( 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ).pBufferInfo = pAir;
		write( 6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ).pBufferInfo = pClouds;
		sampled( 1, m_AirSampler, m_AirHeights );
		sampled( 2, m_AirSampler, m_AirThroughs );
		sampled( 3, m_AirSampler, m_AirAgains );
		sampled( 4, m_AirSampler, m_pAirView->lights );
		sampled( 5, m_AirSampler, m_pAirView->lefts );
		sampled( 7, m_CloudSampler, m_CloudShapes );
		sampled( 8, m_CloudSampler, m_CloudEdges );
		image( 9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_AirSampler, m_pDepthStencil->Texture()->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		if ( pRead )
			sampled( 12, m_AirSampler, *pRead );
		sampled( 13, m_AirSampler, m_CloudTraced[1] );
		sampled( 14, m_AirSampler, m_CloudKept[m_nCloudShown][0] );
		sampled( 15, m_AirSampler, m_CloudKept[m_nCloudShown][1] );
	}
	for ( int i = 0; ppMade && i < 2; i++ )
	{
		if ( ppMade[i] )
			image( 10 + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, ppMade[i]->view, VK_IMAGE_LAYOUT_GENERAL );
	}
	m_pfnPushDescriptorSet( Cmd(), point, m_CloudLayout, 0, n, writes );
}

static double Fraction( double x )
{
	return x - floor( x );
}

void CVkDevice::DrawClouds( const GmxClouds &clouds, const float *pView, const float *pProjection, float flScale )
{
	VK_LOCK();
	SetDepthProjection( pProjection );
	SetAirView( pView );
	if ( clouds.count <= 0 || !m_bAir || m_bUnderWater || !m_pRenderTargets[0] || !m_pDepthStencil || !m_Viewport.Width || !m_Viewport.Height || !AirView() || !InitClouds() )
		return;
	const AirConstants_t &air = *m_pAirView->pConstants;
	// what water mirrors has none
	if ( m_pAirView->sky )
		return;
	CVkTexture *pTarget = m_pRenderTargets[0]->Texture(), *pDepth = m_pDepthStencil->Texture();
	CloudConstants_t c;
	memset( &c, 0, sizeof( c ) );
	const float *row = m_ViewRow;
	double eye[3];
	for ( int i = 0; i < 3; i++ )
		eye[i] = -( (double)row[i] * row[3] + (double)row[4 + i] * row[7] + (double)row[8 + i] * row[11] );
	double flUnits = 0.0;
	for ( int i = 0; i < air.count[0]; i++ )
	{
		const int nAtmosphere = (int)air.airs[i].size[3];
		const GmxAtmosphere &a = m_pAir->atmospheres[nAtmosphere];
		if ( i == 0 )
			flUnits = 100.0 / a.top;
		for ( int k = 0; k < clouds.count && c.count[0] < GMX_CLOUDS; k++ )
		{
			const GmxCloud &from = clouds.clouds[k];
			if ( from.atmosphere != nAtmosphere || from.cover <= 0.0f || !( from.thickness > 0.0 ) || !( from.size > 0.0 ) )
				continue;
			auto &to = c.clouds[c.count[0]++];
			double local[3], rows[3][3];
			for ( int r = 0; r < 3; r++ )
			{
				local[r] = a.place[r][0] * eye[0] + a.place[r][1] * eye[1] + a.place[r][2] * eye[2] + a.place[r][3];
				for ( int j = 0; j < 3; j++ )
					rows[r][j] = a.place[r][j];
			}
			const bool bPlanet = a.shape == GMX_AIR_PLANET;
			if ( bPlanet )
			{
				// around it
				const double angle = from.drift[0] / MAX( a.seaLevel, 1.0 ), s = sin( -angle ), co = cos( angle );
				const double x = local[0] * co - local[1] * s, y = local[0] * s + local[1] * co;
				local[0] = x;
				local[1] = y;
				for ( int j = 0; j < 3; j++ )
				{
					const double rx = rows[0][j] * co - rows[1][j] * s, ry = rows[0][j] * s + rows[1][j] * co;
					rows[0][j] = rx;
					rows[1][j] = ry;
				}
			}
			else
			{
				for ( int r = 0; r < 3; r++ )
					local[r] -= from.drift[r];
			}
			to.shell[0] = (float)( from.base * flUnits );
			to.shell[1] = (float)( from.thickness * flUnits );
			to.shell[2] = (float)i;
			to.shell[3] = (float)( from.taken / flUnits );
			to.look[0] = MIN( from.cover, 1.0f );
			to.look[1] = clamp( from.kind, 0.0f, 1.0f );
			to.look[2] = clamp( from.dark, 0.0f, 1.0f );
			to.look[3] = clamp( from.torn, 0.0f, 1.0f );
			for ( int r = 0; r < 3; r++ )
			{
				to.color[r] = from.color[r];
				for ( int j = 0; j < 3; j++ )
					to.rows[r][j] = (float)rows[r][j];
			}
			for ( int n = 0; n < 5; n++ )
			{
				const double wide = from.size * s_Repeats[n], *turn = s_Turns[n];
				const double turned[3] = { turn[0] * local[0] - turn[1] * local[1], turn[1] * local[0] + turn[0] * local[1], local[2] };
				for ( int r = 0; r < 3; r++ )
				{
					// on flat land where there are any doesn't go by how high the eye is
					const double at = r == 2 && ( n < 2 || n == 4 ) && !bPlanet ? 0.0 : turned[r] / wide;
					to.places[n][r] = (float)Fraction( at + from.seed * ( 0.3819 + 0.2361 * r ) + 0.17 * n );
				}
				to.places[n][3] = (float)( 1.0 / ( wide * flUnits ) );
			}
		}
	}
	if ( !c.count[0] )
	{
		m_flCloudAround = 0.0;
		return;
	}

	EndRendering();
	GpuStamp( GMX_GPU_CLOUDS, false );
	const VkExtent2D size = { ( m_Viewport.Width + 1 ) / 2, ( m_Viewport.Height + 1 ) / 2 }, traced = { ( size.width + 1 ) / 2, ( size.height + 1 ) / 2 };
	if ( m_CloudSize.width != size.width || m_CloudSize.height != size.height )
	{
		bool bMade = true;
		for ( int i = 0; i < 2; i++ )
		{
			const VkFormat format = i ? VK_FORMAT_R32G32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
			FreeAirImage( m_CloudTraced[i] );
			bMade = bMade && MakeAirImage( m_CloudTraced[i], VK_IMAGE_VIEW_TYPE_2D, format, traced.width, traced.height, 1, 1 );
			for ( int k = 0; k < 2; k++ )
			{
				FreeAirImage( m_CloudKept[k][i] );
				bMade = bMade && MakeAirImage( m_CloudKept[k][i], VK_IMAGE_VIEW_TYPE_2D, format, size.width, size.height, 1, 1 );
			}
		}
		m_CloudSize = bMade ? size : VkExtent2D{};
		m_CloudPast.there = false;
		if ( !bMade )
			return;
	}
	const double flNow = Plat_FloatTime();
	if ( m_flCloudAround && flNow - m_flCloudAround > CLOUDS_AROUND_KEPT )
		m_flCloudAround = m_nCloudSlices = 0;
	c.slice[0] = m_nCloudSlices;
	const CloudQuality_t &quality = s_CloudQualities[clamp( m_nAirQuality, 1, 3 ) - 1];
	const uint32_t nPicture = m_CloudPast.picture + 1;
	static const int order[4] = { 0, 3, 1, 2 };
	c.count[1] = order[nPicture % 4] | ( ( nPicture / 4 ) & 3 ) << 2;
	c.count[2] = pDepth->m_MultiSample;
	c.port[0] = m_Viewport.X;
	c.port[1] = m_Viewport.Y;
	c.port[2] = m_Viewport.Width;
	c.port[3] = m_Viewport.Height;
	c.sizes[0] = traced.width;
	c.sizes[1] = traced.height;
	c.sizes[2] = size.width;
	c.sizes[3] = size.height;
	const bool bReversed = IsDepthReversed();
	c.depths[0] = bReversed ? m_DepthRow[3] : m_DepthRow[1];
	c.depths[1] = bReversed ? m_DepthRow[2] : m_DepthRow[0];
	c.depths[2] = (float)flUnits;
	c.depths[3] = m_DepthRow[2] != 0.0f ? (float)( fabs( (double)m_DepthRow[1] / m_DepthRow[2] ) * flUnits * 0.98 ) : 1e30f;
	c.quality[0] = quality.steps;
	// steps go by what's seen: shorter through a sight
	c.quality[1] = quality.growth * MIN( 1.0f / m_Projection[1], 1.0f );
	c.quality[2] = quality.lightSteps;
	c.quality[3] = (float)Fraction( nPicture * 0.61803399 );

	// the shadows' maps move a texel at a time over flat land
	const float *high = air.airs[0].up;
	float across[3], up[3];
	const int nAside = fabsf( high[0] ) > 0.9f ? 1 : 0;
	float flAcross = 0.0f;
	for ( int k = 0; k < 3; k++ )
	{
		across[k] = ( k == nAside ? 1.0f : 0.0f ) - high[k] * high[nAside];
		flAcross += across[k] * across[k];
	}
	for ( float &v : across )
		v /= sqrtf( flAcross );
	up[0] = high[1] * across[2] - high[2] * across[1];
	up[1] = high[2] * across[0] - high[0] * across[2];
	up[2] = high[0] * across[1] - high[1] * across[0];
	for ( int k = 0; k < 3; k++ )
	{
		c.shadowAcross[k] = across[k];
		c.shadowUp[k] = up[k];
	}
	for ( int i = 0; i < (int)SHADOWS; i++ )
	{
		double wide = s_ShadowWidths[i] / ( c.clouds[0].places[2][3] * s_Repeats[2] );
		// from high up the last has all that's under it, in steps: its texels stay where they are
		const double seen = 2.5 * ( air.airs[0].up[3] - c.clouds[0].shell[0] );
		if ( i == SHADOWS - 1 && seen > wide )
			wide *= exp2( ceil( 2.0 * log2( seen / wide ) ) * 0.5 );
		const double texel = wide * 2.0 / SHADOW_SIZE / flUnits;
		c.shadowWide[i] = (float)wide;
		for ( int r = 0; r < 2; r++ )
		{
			const float *axis = r ? up : across;
			const double there = ( axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2] ) / texel;
			c.shadowMiddle[i][r] = (float)( -Fraction( there ) * texel * flUnits );
		}
	}

	// where it all was in the last picture
	const GmxAtmosphere &first = m_pAir->atmospheres[(int)air.airs[0].size[3]];
	double now[3], turn[3][3];
	for ( int r = 0; r < 3; r++ )
	{
		now[r] = ( first.place[r][0] * eye[0] + first.place[r][1] * eye[1] + first.place[r][2] * eye[2] + first.place[r][3] ) * flUnits;
		for ( int j = 0; j < 3; j++ )
			turn[r][j] = first.place[r][j];
	}
	const double high_ = air.airs[0].up[3];
	const AirProjection_t view = { { 1.0f / m_Projection[0], 1.0f / m_Projection[1] }, { m_Projection[2], m_Projection[3] } };
	auto &past = m_CloudPast;
	if ( past.there )
	{
		double moved = 0.0;
		for ( int i = 0; i < 3; i++ )
		{
			double sums[4] = {};
			for ( int r = 0; r < 3; r++ )
			{
				// the past view's axis in the atmosphere
				const double along = past.view[i][0] * past.rows[r][0] + past.view[i][1] * past.rows[r][1] + past.view[i][2] * past.rows[r][2];
				for ( int j = 0; j < 3; j++ )
					sums[j] += along * turn[r][j];
				sums[3] += along * ( now[r] - past.eye[r] );
			}
			for ( int j = 0; j < 4; j++ )
				c.past[i][j] = (float)sums[j];
			moved += ( now[i] - past.eye[i] ) * ( now[i] - past.eye[i] );
		}
		c.pastView[0] = 1.0f / past.projection.half[0];
		c.pastView[1] = 1.0f / past.projection.half[1];
		c.pastView[2] = past.projection.middle[0];
		// ten clouds off. No view has its middle off up or down
		c.pastView[3] = (float)( 10.0 / ( c.clouds[0].places[2][3] * s_Repeats[2] ) );
		// how many pixels the nearest go by in a picture: a block may wait for twelve
		const float *shell = c.clouds[0].shell;
		const double off = MAX( MAX( shell[0] - high_, high_ - shell[0] - shell[1] ), shell[1] * 0.3 );
		const double by = sqrt( moved ) / off * 0.5 * size.height / view.half[1];
		// none from somewhere else
		c.count[3] = moved >= shell[1] * shell[1] ? 0 : by > 0.3 ? 3 : by > 0.08 ? 2 : 1;
	}
	past.there = true;
	past.picture = nPicture;
	past.projection = view;
	for ( int i = 0; i < 3; i++ )
	{
		past.eye[i] = now[i];
		for ( int j = 0; j < 3; j++ )
		{
			past.rows[i][j] = turn[i][j];
			past.view[i][j] = air.view[i][j];
		}
	}

	AirConstants_t its = air;
	its.view[0][3] = view.half[0];
	its.view[1][3] = view.half[1];
	its.middle[0] = view.middle[0];
	its.middle[1] = view.middle[1];
	its.middle[2] = 2.0f * view.half[1] / size.height;
	const bool bFloat = pTarget->Format() == D3DFMT_A16B16G16R16F;
	its.target[0] = flScale;
	its.target[1] = 1.0f;
	its.target[2] = bFloat ? 0.0f : 1.0f / 255.0f;
	const VkDeviceSize nAlign = MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment );
	UploadSlice_t slices[2] = { Upload( sizeof( its ), nAlign ), Upload( sizeof( c ), nAlign ) };
	memcpy( slices[0].ptr, &its, sizeof( its ) );
	memcpy( slices[1].ptr, &c, sizeof( c ) );
	const VkDescriptorBufferInfo constants[2] = { { slices[0].buffer, slices[0].offset, sizeof( its ) }, { slices[1].buffer, slices[1].offset, sizeof( c ) } };

	const bool bSamples = pDepth->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES;
	VkCommandBuffer cmd = Cmd();
	Transition( pDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	auto timed = [&]( const char *pWhat ) {
		GpuPassEnd();
		GpuPassStart( pWhat );
	};
	timed( "clouds' shadows" );
	const AirImage_t *made[2] = { &m_CloudShadow, nullptr };
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CloudPipelines[CLOUD_SHADOW] );
	PushClouds( VK_PIPELINE_BIND_POINT_COMPUTE, &constants[0], &constants[1], made, nullptr );
	vkCmdDispatch( cmd, SHADOW_SIZE / 8, SHADOW_SIZE * SHADOWS / 8, 1 );
	FullBarrier();
	timed( "clouds around" );
	// while something mirrors it
	if ( air.count[1] && m_flMirrored && flNow - m_flMirrored < 1.0 && nPicture % 4 == 0 )
	{
		const AirImage_t around = AirSky();
		made[0] = &m_CloudAround[!m_nCloudAround];
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CloudPipelines[CLOUD_AROUND] );
		PushClouds( VK_PIPELINE_BIND_POINT_COMPUTE, &constants[0], &constants[1], made, &around );
		vkCmdDispatch( cmd, AROUND_SIZE[0] / 128, AROUND_SIZE[1] / 8, 1 );
		if ( ++m_nCloudSlices == 16 )
		{
			m_nCloudSlices = 0;
			m_nCloudAround = !m_nCloudAround;
			m_flCloudAround = flNow;
		}
		if ( m_flCloudAround )
			m_flCloudAround = flNow;
	}
	timed( "clouds gone through" );
	made[0] = &m_CloudTraced[0];
	made[1] = &m_CloudTraced[1];
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CloudPipelines[bSamples ? CLOUD_TRACE_SAMPLES : CLOUD_TRACE] );
	PushClouds( VK_PIPELINE_BIND_POINT_COMPUTE, &constants[0], &constants[1], made, nullptr );
	vkCmdDispatch( cmd, ( traced.width + 7 ) / 8, ( traced.height + 7 ) / 8, 1 );
	FullBarrier();
	timed( "clouds kept" );
	made[0] = &m_CloudKept[!m_nCloudShown][0];
	made[1] = &m_CloudKept[!m_nCloudShown][1];
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CloudPipelines[bSamples ? CLOUD_KEEP_SAMPLES : CLOUD_KEEP] );
	PushClouds( VK_PIPELINE_BIND_POINT_COMPUTE, &constants[0], &constants[1], made, &m_CloudTraced[0] );
	vkCmdDispatch( cmd, ( size.width + 7 ) / 8, ( size.height + 7 ) / 8, 1 );
	FullBarrier();
	m_nCloudShown = !m_nCloudShown;

	timed( "clouds laid over" );
	// without the depth buffer, it's read
	const VkFormatInfo_t *pInfo = pTarget->Info();
	VkPipeline pipeline = SkyPipeline( pInfo->srgb ? pInfo->srgb : pInfo->format, VK_FORMAT_UNDEFINED, false, pTarget->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? pTarget->m_MultiSample : 1, true );
	if ( pipeline )
	{
		Transition( pTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
		color.imageView = pTarget->AttachmentView( m_pRenderTargets[0]->Layer(), m_pRenderTargets[0]->Level(), pInfo->srgb != VK_FORMAT_UNDEFINED );
		color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
		ri.renderArea.extent = { m_pRenderTargets[0]->Width(), m_pRenderTargets[0]->Height() };
		ri.layerCount = 1;
		ri.colorAttachmentCount = 1;
		ri.pColorAttachments = &color;
		vkCmdBeginRendering( cmd, &ri );
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		PushClouds( VK_PIPELINE_BIND_POINT_GRAPHICS, &constants[0], &constants[1], nullptr, &m_CloudShadow );
		const float w = (float)m_Viewport.Width, h = (float)m_Viewport.Height;
		const VkViewport viewport = { (float)m_Viewport.X, (float)m_Viewport.Y + h, w, -h, 0.0f, 1.0f };
		vkCmdSetViewport( cmd, 0, 1, &viewport );
		const VkRect2D scissor = { { (int32_t)m_Viewport.X, (int32_t)m_Viewport.Y },
			{ MIN( m_Viewport.Width, ri.renderArea.extent.width - MIN( ri.renderArea.extent.width, m_Viewport.X ) ),
				MIN( m_Viewport.Height, ri.renderArea.extent.height - MIN( ri.renderArea.extent.height, m_Viewport.Y ) ) } };
		vkCmdSetScissor( cmd, 0, 1, &scissor );
		vkCmdSetDepthTestEnable( cmd, VK_FALSE );
		vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_ALWAYS );
		const float depth = 0.0f;
		vkCmdPushConstants( cmd, m_CloudLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( depth ), &depth );
		vkCmdDraw( cmd, 3, 1, 0, 0 );
		vkCmdEndRendering( cmd );
	}
	GpuStamp( GMX_GPU_CLOUDS, true );
	m_bStateLost = true;
}
