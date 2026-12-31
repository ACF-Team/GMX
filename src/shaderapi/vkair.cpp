// Atmospheres: their tables, what the air does in each view, and the sky. A view's haze is a volume in front of the eye
// that every pixel shader looks itself up in at its end (dx9.slang's GmxAir, and vkdxso.cpp's for translated ones)

#include "vkair.h"
#include "inativeshaders.h"
#include <vk_mem_alloc.h>

#include "air_through_comp.h"
#include "air_again_comp.h"
#include "air_skylight_comp.h"
#include "air_sky_comp.h"
#include "air_volume_comp.h"
#include "space_comp.h"
#include "sky_vert.h"
#include "sky_frag.h"
#include "clouds_frag.h"
#include "clouds_samples_frag.h"

#include "tier0/dbg.h"
#include "tier1/strtools.h"

#include "tier0/memdbgon.h"

// air_tables.comp's
struct AirTableConstants_t
{
	float ground[4];
	float radius, top, layer;
	int target;
};

struct AirQuality_t
{
	uint32_t volume[3];
	uint32_t sky[2];
	float steps;
};

static const AirQuality_t s_AirQualities[] = {
	{ { 40, 24, 33 }, { 192, 128 }, 24.0f },
	{ { 64, 40, 49 }, { 256, 192 }, 40.0f },
	{ { 96, 64, 65 }, { 384, 256 }, 64.0f },
};

static const uint32_t THROUGH_SIZE[2] = { 256, 64 }, AGAIN_SIZE[2] = { 64, 32 }, SPACE_SIZE = 512;

// what's already hazed in what they read, or isn't in the view at all
static bool HasOwnAir( const char *pName )
{
	static const char *const names[] = { "refract_", "sky_", "g_", "cloak_", "vortwarp_", "portal_refract_", "warp_", "bufferclear", "depthwrite_", "writez_",
		"shadowbuild", "shadowmodel_", "morph", "debugmorph", "engine_post_", "bloom", "blurfilter_", "downsample", "copy_fp_rt_", "floattoscreen", "floatcombine",
		"motion_blur_", "colorcorrection_", "accumbuff", "sample4x4", "hdr", "hsl_", "luminance_", "introscreenspaceeffect_", "rendertargetblit_", "screenspaceeffect_",
		"filmgrain_", "filmdust_", "haloadd", "sfm_", "lpreview", "constant_color_", "aftershock_" };
	for ( const char *p : names )
	{
		if ( !V_strncmp( pName, p, V_strlen( p ) ) )
			return true;
	}
	return false;
}

int CVkShader::OwnAir() const
{
	if ( m_nOwnAir < 0 )
	{
		m_nOwnAir = m_pNative && HasOwnAir( m_pNative->name );
		// a sea's reflection and refraction are hazed all the way already
		if ( m_pNative && !V_strncmp( m_pNative->name, "water_", 6 ) )
		{
			for ( int i = 0; i < m_pNative->nCombos; i++ )
			{
				if ( ( !V_strcmp( m_pNative->combos[i].name, "REFLECT" ) || !V_strcmp( m_pNative->combos[i].name, "REFRACT" ) ) && m_SpecValues[i] )
					m_nOwnAir = 2;
			}
		}
	}
	return m_nOwnAir;
}

bool CVkDevice::MakeAirImage( AirImage_t &image, VkImageViewType type, VkFormat format, uint32_t w, uint32_t h, uint32_t d, uint32_t layers, VkImageUsageFlags moreUses, uint32_t levels )
{
	EndRendering();
	VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = type == VK_IMAGE_VIEW_TYPE_3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	ci.format = format;
	ci.extent = { w, h, d };
	ci.mipLevels = levels;
	ci.arrayLayers = layers;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	// one with smaller levels is copied into, its format can be one shaders don't write
	ci.usage = ( levels == 1 ? VK_IMAGE_USAGE_STORAGE_BIT : 0 ) | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | moreUses;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( vmaCreateImage( m_Allocator, &ci, &ai, &image.image, &image.alloc, nullptr ) != VK_SUCCESS )
	{
		image = {};
		return false;
	}
	VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = image.image;
	vci.viewType = type;
	vci.format = format;
	vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers };
	if ( vkCreateImageView( m_Device, &vci, nullptr, &image.view ) != VK_SUCCESS )
		return false;
	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = image.image;
	b.subresourceRange = vci.subresourceRange;
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;
	vkCmdPipelineBarrier2( Cmd(), &dep );
	return true;
}

void CVkDevice::FreeAirImage( AirImage_t &image )
{
	if ( image.view )
		DestroyLater( image.view );
	if ( image.image )
		DestroyLater( image.image, image.alloc );
	image = {};
}

// The layout both the compute passes and the sky's have
bool CVkDevice::InitAir()
{
	if ( m_bAirTried )
		return m_AirLayout != VK_NULL_HANDLE;
	m_bAirTried = true;
	for ( AirView_t &view : m_AirViews )
		view.pConstants = new AirConstants_t(), view.pHaze = new AirConstants_t();
	for ( AirSky_t &sky : m_AirSkies )
	{
		sky.pShown = new AirConstants_t();
		sky.pNext = new AirConstants_t();
	}
	VkFormatProperties format;
	vkGetPhysicalDeviceFormatProperties( m_Physical, VK_FORMAT_R32G32B32A32_SFLOAT, &format );
	if ( !( format.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ) || !( format.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT ) )
	{
		Warning( "vk13: no atmospheres, the graphics card doesn't filter 32 bit floats\n" );
		return false;
	}
	VkDescriptorSetLayoutBinding b[10] = {};
	for ( uint32_t i = 0; i < ARRAYSIZE( b ); i++ )
	{
		b[i].binding = i;
		b[i].descriptorCount = 1;
		b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		b[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i >= 4 && i < 8 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	}
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = ARRAYSIZE( b );
	lci.pBindings = b;
	const VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( AirTableConstants_t ) };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pSetLayouts = &m_AirSetLayout;
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_AirSetLayout ) != VK_SUCCESS || vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_AirLayout ) != VK_SUCCESS )
		return false;
	VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	vkCreateSampler( m_Device, &sci, nullptr, &m_AirSampler );
	// the sky's table goes all the way around
	sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	vkCreateSampler( m_Device, &sci, nullptr, &m_AirSkySampler );
	const struct { const uint32_t *code; size_t size; } passes[AIR_PASSES] = {
		{ g_AirThroughCS, sizeof( g_AirThroughCS ) }, { g_AirAgainCS, sizeof( g_AirAgainCS ) }, { g_AirSkylightCS, sizeof( g_AirSkylightCS ) },
		{ g_AirSkyCS, sizeof( g_AirSkyCS ) }, { g_AirVolumeCS, sizeof( g_AirVolumeCS ) }, { g_SpaceCS, sizeof( g_SpaceCS ) } };
	bool bMade = m_AirSampler && m_AirSkySampler;
	for ( int i = 0; i < AIR_PASSES && bMade; i++ )
	{
		m_AirPipelines[i] = ComputePipeline( passes[i].code, passes[i].size, m_AirLayout );
		bMade = m_AirPipelines[i] != VK_NULL_HANDLE;
	}
	bMade = bMade && MakeAirImage( m_AirHeights, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R32G32B32A32_SFLOAT, GMX_AIR_HEIGHTS, 1, 1, GMX_AIRS * 3 ) &&
		MakeAirImage( m_AirThroughs, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R32G32B32A32_SFLOAT, THROUGH_SIZE[0], THROUGH_SIZE[1], 1, GMX_AIRS ) &&
		MakeAirImage( m_AirAgains, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R32G32B32A32_SFLOAT, AGAIN_SIZE[0], AGAIN_SIZE[1], 1, GMX_AIRS * 2 ) &&
		MakeUsualSpace();
	if ( !bMade )
	{
		Warning( "vk13: no atmospheres, their passes couldn't be made\n" );
		ShutdownAir();
	}
	return bMade;
}

bool CVkDevice::MakeUsualSpace()
{
	FreeAirImage( m_AirSpace );
	if ( !MakeAirImage( m_AirSpace, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R16G16B16A16_SFLOAT, SPACE_SIZE, SPACE_SIZE, 1, 6 ) )
		return false;
	const AirImage_t *made[4] = { &m_AirSpace };
	VkCommandBuffer cmd = Cmd();
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_AirPipelines[AIR_SPACE] );
	PushAir( VK_PIPELINE_BIND_POINT_COMPUTE, nullptr, false, made, nullptr );
	vkCmdDispatch( cmd, SPACE_SIZE / 8, SPACE_SIZE / 8, 6 );
	FullBarrier();
	return true;
}

void CVkDevice::SetSpace( const unsigned short *pSides, int nSize )
{
	VK_LOCK();
	if ( !InitAir() )
		return;
	EndRendering();
	if ( !pSides )
	{
		MakeUsualSpace();
		return;
	}
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = (VkDeviceSize)nSize * nSize * 6 * 8;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer;
	VmaAllocation alloc;
	VmaAllocationInfo info;
	AirImage_t made = {};
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buffer, &alloc, &info ) != VK_SUCCESS )
		return;
	if ( MakeAirImage( made, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R16G16B16A16_SFLOAT, nSize, nSize, 1, 6 ) )
	{
		memcpy( info.pMappedData, pSides, bi.size );
		vmaFlushAllocation( m_Allocator, alloc, 0, VK_WHOLE_SIZE );
		VkBufferImageCopy copy = {};
		copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6 };
		copy.imageExtent = { (uint32_t)nSize, (uint32_t)nSize, 1 };
		vkCmdCopyBufferToImage( Cmd(), buffer, made.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy );
		FullBarrier();
		FreeAirImage( m_AirSpace );
		m_AirSpace = made;
	}
	DestroyLater( buffer, alloc );
}

void CVkDevice::ShutdownAir()
{
	ShutdownClouds();
	for ( AirImage_t *p : { &m_AirHeights, &m_AirThroughs, &m_AirAgains, &m_AirSpace, &m_AirSkies[0].images[0], &m_AirSkies[0].images[1], &m_AirSkies[1].images[0],
			 &m_AirSkies[1].images[1], &m_AirViews[0].lights, &m_AirViews[0].lefts, &m_AirViews[1].lights, &m_AirViews[1].lefts } )
		FreeAirImage( *p );
	for ( VkPipeline &p : m_AirPipelines )
	{
		vkDestroyPipeline( m_Device, p, nullptr );
		p = VK_NULL_HANDLE;
	}
	for ( SkyPipeline_t &p : m_SkyPipelines )
		vkDestroyPipeline( m_Device, p.pipeline, nullptr );
	m_SkyPipelines.RemoveAll();
	vkDestroySampler( m_Device, m_AirSampler, nullptr );
	vkDestroySampler( m_Device, m_AirSkySampler, nullptr );
	vkDestroyPipelineLayout( m_Device, m_AirLayout, nullptr );
	vkDestroyDescriptorSetLayout( m_Device, m_AirSetLayout, nullptr );
	m_AirSampler = m_AirSkySampler = VK_NULL_HANDLE;
	m_AirLayout = VK_NULL_HANDLE;
	m_AirSetLayout = VK_NULL_HANDLE;
	delete m_pAir;
	for ( AirView_t &view : m_AirViews )
	{
		delete view.pConstants;
		delete view.pHaze;
		view = {};
	}
	for ( AirSky_t &sky : m_AirSkies )
	{
		delete sky.pShown;
		delete sky.pNext;
		sky = {};
	}
	m_pAir = nullptr;
	m_bAir = false;
}

void CVkDevice::SetAir( const GmxAir *pAir, int nQuality )
{
	VK_LOCK();
	m_bAir = pAir && nQuality > 0 && InitAir();
	if ( !m_bAir )
		return;
	if ( !m_pAir )
		m_pAir = new GmxAir();
	else if ( m_nAirQuality == nQuality && !memcmp( m_pAir, pAir, sizeof( GmxAir ) ) )
		return;
	*m_pAir = *pAir;
	m_nAirQuality = nQuality;
	for ( AirView_t &view : m_AirViews )
		view.made = false;
}

void CVkDevice::PushAir( VkPipelineBindPoint point, const VkDescriptorBufferInfo *pConstants, bool bTables, const AirImage_t *const *ppMade, const AirImage_t *pSky )
{
	VkWriteDescriptorSet writes[10];
	VkDescriptorImageInfo images[10];
	uint32_t n = 0;
	auto write = [&]( uint32_t binding, VkDescriptorType type ) -> VkWriteDescriptorSet & {
		VkWriteDescriptorSet &w = writes[n++];
		w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		w.dstBinding = binding;
		w.descriptorCount = 1;
		w.descriptorType = type;
		return w;
	};
	auto image = [&]( uint32_t binding, VkDescriptorType type, VkSampler sampler, const AirImage_t &from ) {
		images[binding] = { sampler, from.view, VK_IMAGE_LAYOUT_GENERAL };
		write( binding, type ).pImageInfo = &images[binding];
	};
	if ( pConstants )
		write( 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ).pBufferInfo = pConstants;
	if ( bTables )
	{
		image( 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_AirSampler, m_AirHeights );
		image( 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_AirSampler, m_AirThroughs );
		image( 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_AirSampler, m_AirAgains );
	}
	for ( int i = 0; ppMade && i < 4; i++ )
	{
		if ( ppMade[i] )
			image( 4 + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, *ppMade[i] );
	}
	if ( pSky )
	{
		image( 8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_AirSkySampler, *pSky );
		image( 9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_AirSampler, m_AirSpace );
	}
	m_pfnPushDescriptorSet( Cmd(), point, m_AirLayout, 0, n, writes );
}

// What only goes by what an atmosphere is made of. In hundredths of its own height, per as much
void CVkDevice::MakeAirTables( int nLayer )
{
	const GmxAtmosphere &air = m_pAir->atmospheres[nLayer];
	const float flUnit = (float)( air.top / 100.0 );
	UploadSlice_t slice = Upload( GMX_AIR_HEIGHTS * 3 * sizeof( float ) * 4, 16 );
	float *pOut = (float *)slice.ptr;
	for ( int i = 0; i < GMX_AIR_HEIGHTS; i++ )
	{
		const GmxAirHeight &h = air.heights[i];
		for ( int c = 0; c < 3; c++ )
		{
			pOut[i * 4 + c] = h.gas[c] * flUnit;
			pOut[( GMX_AIR_HEIGHTS + i ) * 4 + c] = h.haze[c] * flUnit;
			pOut[( GMX_AIR_HEIGHTS * 2 + i ) * 4 + c] = h.lost[c] * flUnit;
		}
		pOut[i * 4 + 3] = 0.0f;
		pOut[( GMX_AIR_HEIGHTS * 2 + i ) * 4 + 3] = h.hazeBlue;
		pOut[( GMX_AIR_HEIGHTS + i ) * 4 + 3] = h.hazeForward;
	}
	VkCommandBuffer cmd = Cmd();
	FullBarrier();
	VkBufferImageCopy copy = {};
	copy.bufferOffset = slice.offset;
	copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)nLayer * 3, 3 };
	copy.imageExtent = { GMX_AIR_HEIGHTS, 1, 1 };
	vkCmdCopyBufferToImage( cmd, slice.buffer, m_AirHeights.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy );
	FullBarrier();

	AirTableConstants_t c = { { m_pAir->ground[0], m_pAir->ground[1], m_pAir->ground[2], 0.0f }, (float)( air.radius / air.top * 100.0 ), 100.0f, (float)nLayer, nLayer };
	for ( int i = 0; i <= AIR_SKYLIGHT; i++ )
	{
		const AirImage_t *made[4] = { i == AIR_THROUGH ? &m_AirThroughs : &m_AirAgains };
		c.target = i == AIR_SKYLIGHT ? nLayer + GMX_AIRS : nLayer;
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_AirPipelines[i] );
		PushAir( VK_PIPELINE_BIND_POINT_COMPUTE, nullptr, true, made, nullptr );
		vkCmdPushConstants( cmd, m_AirLayout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( c ), &c );
		if ( i == AIR_THROUGH )
			vkCmdDispatch( cmd, THROUGH_SIZE[0] / 8, THROUGH_SIZE[1] / 8, 1 );
		else
			vkCmdDispatch( cmd, AGAIN_SIZE[0] / 4, AGAIN_SIZE[1] / 4, 1 );
		FullBarrier();
	}
}

struct AirSeen_t
{
	int index;
	double local[3];
	double up[3];
	double height;
	bool in;
};

static AirSeen_t SeeAir( const GmxAtmosphere &air, int index, const double ( &eye )[3] )
{
	AirSeen_t s = { index };
	for ( int i = 0; i < 3; i++ )
		s.local[i] = air.place[i][0] * eye[0] + air.place[i][1] * eye[1] + air.place[i][2] * eye[2] + air.place[i][3];
	double from[3] = { 0.0, 0.0, 1.0 };
	if ( air.shape == GMX_AIR_PLANET )
	{
		const double away = sqrt( s.local[0] * s.local[0] + s.local[1] * s.local[1] + s.local[2] * s.local[2] );
		for ( int i = 0; i < 3 && away > 0.0; i++ )
			from[i] = s.local[i] / away;
		s.height = MAX( away - air.seaLevel, 0.0 );
	}
	else // under the sea is where a sea's reflection is seen from
		s.height = air.shape == GMX_AIR_FLAT ? s.local[2] - air.seaLevel : fabs( s.local[2] - air.seaLevel );
	if ( fabs( s.height ) < air.top * 1e-6 )
		s.height = air.top * 1e-6;
	for ( int i = 0; i < 3; i++ )
		s.up[i] = air.place[0][i] * from[0] + air.place[1][i] * from[1] + air.place[2][i] * from[2];
	s.in = s.height < air.top;
	if ( air.shape == GMX_AIR_BOX )
		s.in = s.in && fabs( s.local[0] ) < air.extents[0] && fabs( s.local[1] ) < air.extents[1] && fabs( s.local[2] ) < air.extents[2];
	else if ( air.shape == GMX_AIR_ISLAND )
		s.in = s.in && s.local[0] * s.local[0] + s.local[1] * s.local[1] + s.local[2] * s.local[2] < air.extents[0] * air.extents[0];
	return s;
}

// How far a star can move before the air's light around the eye has changed by a step of 255: a twentieth of a degree, but
// for around sunset, when it's from 2 degrees over the horizon to 10 under it
static float StarMoves( const AirConstants_t &c, const float ( &way )[4], float away )
{
	const auto &air = c.airs[0];
	const float over = ( way[0] * air.up[0] + way[1] * air.up[1] + way[2] * air.up[2] ) / MAX( away, 1e-6f );
	// from high up the horizon is further down
	return c.count[1] > 0 && air.up[3] < 20.0f && ( over > 0.035f || over < -0.175f ) ? 9e-4f : 3e-4f;
}

// Whether two views' haze is the same but for what can't be seen: only the stars may have moved
static bool SameHaze( const AirConstants_t &a, const AirConstants_t &b )
{
	AirConstants_t still = a;
	for ( int i = 0; i < a.count[2]; i++ )
	{
		const auto &x = a.stars[i], &y = b.stars[i];
		const float away = x.way[3] != 0.0f ? sqrtf( x.way[0] * x.way[0] + x.way[1] * x.way[1] + x.way[2] * x.way[2] ) : 1.0f, moves = StarMoves( a, x.way, away ) * away;
		for ( int k = 0; k < 3; k++ )
		{
			if ( fabsf( x.way[k] - y.way[k] ) > moves || fabsf( x.light[k] - y.light[k] ) > 0.003f * fabsf( x.light[k] ) )
				return false;
			still.stars[i].way[k] = y.way[k];
			still.stars[i].light[k] = y.light[k];
		}
	}
	return !memcmp( &still, &b, sizeof( still ) );
}

// Whether the sky around an eye is the same but for what can't be seen, from another height or with the stars elsewhere.
// slack for how many times that
static bool SameSky( const AirConstants_t &a, const AirConstants_t &b, float slack )
{
	auto near_ = [slack]( float x, float y, float by ) { return fabsf( x - y ) <= by * slack; };
	if ( a.count[1] != b.count[1] || a.count[2] != b.count[2] || a.volume[3] != b.volume[3] || memcmp( a.night, b.night, sizeof( float ) * 3 ) ||
		memcmp( a.ground, b.ground, sizeof( float ) * 3 ) )
		return false;
	for ( int i = 0; i < a.count[1]; i++ )
	{
		const auto &x = a.airs[i], &y = b.airs[i];
		if ( memcmp( x.size, y.size, sizeof( x.size ) ) || memcmp( x.extents, y.extents, sizeof( x.extents ) ) || ( x.up[3] < 0.0f ) != ( y.up[3] < 0.0f ) ||
			!near_( x.up[3], y.up[3], 0.003f * ( fabsf( x.up[3] ) + 0.3f ) ) )
			return false;
		const bool bWide = x.size[2] == GMX_AIR_FLAT || x.size[2] == GMX_AIR_PLANET;
		for ( int k = 0; k < 3; k++ )
		{
			if ( !near_( x.up[k], y.up[k], 1e-4f ) )
				return false;
			// a round one is the same all around
			for ( int j = 0; j < 4 && !bWide; j++ )
			{
				if ( !near_( x.rows[k][j], y.rows[k][j], j < 3 ? 1e-4f : 0.002f * x.extents[0] ) )
					return false;
			}
		}
	}
	for ( int i = 0; i < a.count[2]; i++ )
	{
		const auto &x = a.stars[i], &y = b.stars[i];
		const float away = x.way[3] != 0.0f ? sqrtf( x.way[0] * x.way[0] + x.way[1] * x.way[1] + x.way[2] * x.way[2] ) : 1.0f;
		const float moves = MAX( StarMoves( a, x.way, away ), 3e-4f * slack ) * away;
		if ( x.way[3] != y.way[3] || x.light[3] != y.light[3] )
			return false;
		for ( int k = 0; k < 3; k++ )
		{
			if ( fabsf( x.way[k] - y.way[k] ) > moves || !near_( x.light[k], y.light[k], 0.003f * fabsf( x.light[k] ) ) )
				return false;
		}
	}
	return true;
}

// The sky around the eye, when the one there is doesn't do
void CVkDevice::MakeAirSky( const AirConstants_t &now, int nIn, const int *pAirs, uint32_t w, uint32_t h )
{
	m_pAirView->sky = now.airs[0].up[3] < 0.0f;
	AirSky_t &sky = m_AirSkies[m_pAirView->sky];
	bool bSameTables = true;
	for ( int i = 0; i < nIn; i++ )
	{
		bSameTables = bSameTables && sky.made[i] == m_pAir->atmospheres[pAirs[i]].made;
		sky.made[i] = m_pAir->atmospheres[pAirs[i]].made;
	}
	// what changes slowly is made a slice each time, and isn't seen before it's whole
	const bool bNear = bSameTables && SameSky( now, *sky.pShown, 20.0f );
	if ( !bNear )
	{
		sky.slices = 0;
		// what's mirrored has none until there are some again
		if ( !m_pAirView->sky )
			m_flCloudAround = m_nCloudSlices = 0;
	}
	else if ( !sky.slices && SameSky( now, *sky.pShown, 1.0f ) )
		return;
	if ( !sky.slices )
		*sky.pNext = now;
	const int slice[2] = { bNear ? AIR_SKY_SLICES : 1, sky.slices };
	UploadSlice_t upload = Upload( sizeof( now ), MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment ) );
	memcpy( upload.ptr, sky.pNext, sizeof( now ) );
	const VkDescriptorBufferInfo constants = { upload.buffer, upload.offset, sizeof( now ) };
	const AirImage_t *made[4] = { nullptr, &sky.images[!sky.shown] };
	VkCommandBuffer cmd = Cmd();
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_AirPipelines[AIR_SKY] );
	PushAir( VK_PIPELINE_BIND_POINT_COMPUTE, &constants, true, made, nullptr );
	vkCmdPushConstants( cmd, m_AirLayout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( slice ), slice );
	vkCmdDispatch( cmd, ( w / slice[0] + 7 ) / 8, ( h + 7 ) / 8, 1 );
	if ( ++sky.slices < slice[0] )
		return;
	sky.slices = 0;
	sky.shown = !sky.shown;
	V_swap( sky.pShown, sky.pNext );
}

// What the air does in the view that's drawn now, when that isn't there yet
bool CVkDevice::AirView()
{
	if ( !m_bAir || !m_bDepthRow || !m_bViewRow )
		return false;
	AirProjection_t now = { { 1.0f / m_Projection[0], 1.0f / m_Projection[1] }, { m_Projection[2], m_Projection[3] } };
	// the frame after the setting changes has its far plane still where it was
	const double flFarPlane = m_DepthRow[2] != 0.0f ? fabs( (double)m_DepthRow[1] / m_DepthRow[2] ) : 1e30;
	const float flEnd = flFarPlane < GmxViewEnd() * 1.01 ? GmxViewEnd() : 0.0f;
	for ( AirView_t &view : m_AirViews )
	{
		if ( !view.made || view.end != flEnd || memcmp( view.row, m_ViewRow, sizeof( m_ViewRow ) ) )
			continue;
		// the viewmodel's own field of view has a part of the view's
		bool bCovers = true;
		for ( int i = 0; i < 2; i++ )
			bCovers = bCovers && ( 1.0f + fabsf( now.middle[i] ) ) * now.half[i] <= ( 1.0f + fabsf( view.projection.middle[i] ) ) * view.projection.half[i] * 1.0001f;
		if ( bCovers && ( now.half[0] > view.projection.half[0] * 0.5f || !memcmp( &now, &view.projection, sizeof( now ) ) ) )
		{
			m_pAirView = &view;
			view.used = ++m_nAirViewsUsed;
			return true;
		}
	}
	// the one that's been left the longest
	m_pAirView = &m_AirViews[m_AirViews[1].used < m_AirViews[0].used];
	AirView_t &view = *m_pAirView;
	view.used = ++m_nAirViewsUsed;
	const GmxAir &air = *m_pAir;
	const AirQuality_t &quality = s_AirQualities[clamp( m_nAirQuality, 1, 3 ) - 1];

	EndRendering();
	GpuStamp( GMX_GPU_AIR, false );
	for ( int i = 0; i < air.atmosphereCount; i++ )
	{
		const bool bGround = memcmp( m_AirMadeGround, air.ground, sizeof( air.ground ) ) != 0;
		if ( m_AirMade[i] != air.atmospheres[i].made || bGround )
		{
			MakeAirTables( i );
			m_AirViews[0].haze = m_AirViews[1].haze = false;
		}
		m_AirMade[i] = air.atmospheres[i].made;
	}
	memcpy( m_AirMadeGround, air.ground, sizeof( air.ground ) );
	if ( m_nAirSized != m_nAirQuality )
	{
		for ( AirImage_t *p : { &m_AirSkies[0].images[0], &m_AirSkies[0].images[1], &m_AirSkies[1].images[0], &m_AirSkies[1].images[1],
				 &m_AirViews[0].lights, &m_AirViews[0].lefts, &m_AirViews[1].lights, &m_AirViews[1].lefts } )
			FreeAirImage( *p );
		const uint32_t *v = quality.volume;
		bool bMade = true;
		for ( AirSky_t &sky : m_AirSkies )
		{
			for ( AirImage_t &image : sky.images )
				bMade = bMade && MakeAirImage( image, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, quality.sky[0], quality.sky[1], 1, 1 );
			memset( sky.pShown, 0, sizeof( *sky.pShown ) );
			sky.slices = 0;
		}
		for ( AirView_t &each : m_AirViews )
		{
			bMade = bMade && MakeAirImage( each.lights, VK_IMAGE_VIEW_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, v[0], v[1], v[2], 1 ) &&
				MakeAirImage( each.lefts, VK_IMAGE_VIEW_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, v[0], v[1], v[2], 1 );
			each.made = each.haze = false;
		}
		if ( !bMade )
		{
			m_bAir = false;
			return false;
		}
		m_nAirSized = m_nAirQuality;
	}

	const float *row = m_ViewRow;
	double eye[3];
	for ( int i = 0; i < 3; i++ )
		eye[i] = -( (double)row[i] * row[3] + (double)row[4 + i] * row[7] + (double)row[8 + i] * row[11] );
	// flat ones first, what's in them is in all of the view
	AirSeen_t seen[GMX_AIRS];
	int nSeen = 0, nIn = 0;
	for ( int nPass = 0; nPass < 3; nPass++ )
	{
		for ( int i = 0; i < air.atmosphereCount; i++ )
		{
			const AirSeen_t s = SeeAir( air.atmospheres[i], i, eye );
			const bool bWide = air.atmospheres[i].shape == GMX_AIR_FLAT || air.atmospheres[i].shape == GMX_AIR_PLANET;
			if ( ( !s.in ? 2 : bWide ? 0 : 1 ) != nPass )
				continue;
			seen[nSeen++] = s;
			nIn += s.in;
		}
	}
	AirConstants_t &c = *view.pConstants;
	memset( &c, 0, sizeof( c ) );
	// each atmosphere's tables are in its own hundredths
	const double flScale = nSeen ? 100.0 / air.atmospheres[seen[0].index].top : 1.0;
	// where there's nothing more to see, or the far plane: past the horizon
	double flFar = 8388608.0;
	double flFirst = 1e30, flLast = 0.0;
	for ( int i = 0; i < nSeen; i++ )
	{
		const AirSeen_t &s = seen[i];
		const GmxAtmosphere &a = air.atmospheres[s.index];
		auto &out = c.airs[i];
		for ( int k = 0; k < 3; k++ )
		{
			out.up[k] = (float)s.up[k];
			for ( int j = 0; j < 3; j++ )
				out.rows[k][j] = (float)a.place[k][j];
			out.rows[k][3] = (float)( s.local[k] * flScale );
			out.extents[k] = (float)( a.extents[k] * flScale );
		}
		out.up[3] = (float)( s.height * flScale );
		out.size[0] = (float)( a.radius * flScale );
		out.size[1] = (float)( a.top * flScale );
		out.size[2] = (float)a.shape;
		out.size[3] = (float)s.index;
		out.extents[3] = (float)( a.sideFade * flScale );
		double near_ = 0.0, far_ = 2.0 * sqrt( a.top * ( a.top + 2.0 * a.radius ) );
		if ( !s.in )
		{
			double away = s.height - a.top;
			if ( a.shape == GMX_AIR_ISLAND || a.shape == GMX_AIR_BOX )
			{
				const double reach = a.shape == GMX_AIR_ISLAND ? a.extents[0] : sqrt( a.extents[0] * a.extents[0] + a.extents[1] * a.extents[1] + a.extents[2] * a.extents[2] );
				away = sqrt( s.local[0] * s.local[0] + s.local[1] * s.local[1] + s.local[2] * s.local[2] ) - reach;
				far_ = 2.0 * reach;
			}
			near_ = MAX( away, 0.0 );
		}
		const bool bWide = a.shape == GMX_AIR_FLAT || a.shape == GMX_AIR_PLANET;
		flFar = MAX( flFar, bWide ? 1.2 * sqrt( MAX( s.height, 0.0 ) * ( MAX( s.height, 0.0 ) + 2.0 * a.radius ) ) : near_ + far_ );
		flFirst = MIN( flFirst, near_ );
		flLast = MAX( flLast, near_ + far_ );
	}
	for ( int i = 0; i < air.starCount; i++ )
	{
		const GmxAirStar &s = air.stars[i];
		double way[3];
		for ( int k = 0; k < 3; k++ )
			way[k] = s.distant ? s.place[k] : ( s.place[k] - eye[k] ) * flScale;
		for ( int k = 0; k < 3; k++ )
		{
			c.stars[i].way[k] = (float)way[k];
			c.stars[i].light[k] = s.light[k];
		}
		c.stars[i].way[3] = s.distant ? 0.0f : 1.0f;
		c.stars[i].light[3] = s.size;
	}
	view.projection = now;
	view.end = flEnd;
	const float ahead = m_flViewAhead;
	for ( int k = 0; k < 3; k++ )
	{
		c.view[0][k] = row[k];
		c.view[1][k] = row[4 + k];
		c.view[2][k] = row[8 + k] * ahead;
	}
	c.view[0][3] = now.half[0];
	c.view[1][3] = now.half[1];
	c.middle[0] = now.middle[0];
	c.middle[1] = now.middle[1];
	const double flCorner = sqrt( 1.0 + (double)now.half[0] * now.half[0] + (double)now.half[1] * now.half[1] );
	flFar = MIN( flFar, flFarPlane );
	// a round one is gone through from where it's come into to the ground, and only the nearest 2^23 units for less
	const bool bRound = nSeen && c.airs[0].size[0] > 0.0f && ( air.atmospheres[seen[0].index].shape == GMX_AIR_FLAT || air.atmospheres[seen[0].index].shape == GMX_AIR_PLANET ) &&
		( seen[0].in || nSeen == 1 );
	memset( view.shell, 0, sizeof( view.shell ) );
	if ( bRound )
	{
		const double h = seen[0].height, r = air.atmospheres[seen[0].index].radius, top = air.atmospheres[seen[0].index].top;
		for ( int k = 0; k < 3; k++ )
			view.shell[0][k] = (float)( ( c.airs[0].up[0] * c.view[k][0] + c.airs[0].up[1] * c.view[k][1] + c.airs[0].up[2] * c.view[k][2] ) * ( r + h ) );
		view.shell[0][3] = (float)flFar;
		view.shell[1][0] = (float)( ( h - top ) * ( h + top + 2.0 * r ) );
		view.shell[1][1] = (float)( h * ( h + 2.0 * r ) );
		view.shell[1][2] = 8388608.0f;
		view.shell[1][3] = 1.0f;
	}
	flFirst = MIN( flFirst, flFar );
	flLast = MIN( flLast, flFar * flCorner );
	view.volume[0] = (float)flFirst;
	view.volume[1] = (float)( 1.0 / MAX( flLast - flFirst, 1.0 ) );
	view.volume[2] = (float)( quality.volume[2] - 1 );
	c.volume[0] = (float)( flFirst * flScale );
	c.volume[1] = (float)( MAX( flLast - flFirst, 1.0 ) * flScale );
	if ( bRound )
	{
		c.volume[0] = (float)( flFar * flScale );
		c.volume[1] = (float)( -8388608.0 * flScale );
	}
	c.volume[2] = view.volume[2];
	c.volume[3] = quality.steps;
	for ( int k = 0; k < 3; k++ )
	{
		c.night[k] = air.night[k];
		c.ground[k] = air.ground[k];
		for ( int j = 0; j < 3; j++ )
			c.space[k][j] = air.spaceTurn[k][j];
		c.space[k][3] = air.space[k];
	}
	// a way in the view is across, up and one ahead
	view.volume[3] = nIn ? air.landFade : 0.0f;
	for ( int i = 0; i < 2 && view.volume[3] > 0.0f; i++ )
	{
		const double half = MAX( ( air.landMax[i] - air.landMin[i] ) * 0.5, 1.0 ), middle = ( air.landMax[i] + air.landMin[i] ) * 0.5;
		for ( int k = 0; k < 3; k++ )
			view.land[i][k] = (float)( c.view[k][i] / half );
		view.land[i][3] = (float)( ( eye[i] - middle ) / half );
	}
	view.skyAxes[0][3] = 0.0f;
	const bool bCutShort = nIn && view.end > 0.0f;
	view.worldAxes[0][3] = nIn ? 1.0f : 0.0f;
	if ( nIn )
	{
		// air_march.glsl's SkyAcross and HorizonDip
		const auto &a = c.airs[0];
		float x[3], y[3];
		for ( int row = 0; row < 2; row++ )
		{
			for ( int k = 0; k < 3; k++ )
				x[k] = ( k == row ? 1.0f : 0.0f ) - a.up[k] * a.up[row];
			const float length = x[0] * x[0] + x[1] * x[1] + x[2] * x[2];
			for ( float &v : x )
				v /= sqrtf( MAX( length, 1e-12f ) );
			if ( length > 0.01f )
				break;
		}
		y[0] = a.up[1] * x[2] - a.up[2] * x[1];
		y[1] = a.up[2] * x[0] - a.up[0] * x[2];
		y[2] = a.up[0] * x[1] - a.up[1] * x[0];
		const float *axes[3] = { x, y, a.up };
		for ( int i = 0; i < 3; i++ )
		{
			memcpy( view.worldAxes[i], axes[i], sizeof( float ) * 3 );
			for ( int k = 0; k < 3; k++ )
				view.skyAxes[i][k] = axes[i][0] * c.view[k][0] + axes[i][1] * c.view[k][1] + axes[i][2] * c.view[k][2];
		}
		// a small map ends before its view does
		view.skyAxes[0][3] = bCutShort ? (float)( -1.0 / flFar ) : flFar > 1e6 ? (float)( 1.0 / flFar ) : 0.0f;
		view.skyAxes[1][3] = atan2f( sqrtf( MAX( a.up[3] * ( a.up[3] + 2.0f * a.size[0] ), 0.0f ) ), a.size[0] );
	}
	// where gas scatters more blue than green, and haze is grey
	float flEarthly = 1.0f;
	for ( int i = 0; i < air.atmosphereCount; i++ )
	{
		const GmxAirHeight &h = air.atmospheres[i].heights[0];
		flEarthly = MIN( flEarthly, clamp( ( h.gas[2] - h.gas[1] ) / MAX( h.gas[2] * 0.4f, 1e-20f ), 0.0f, 1.0f ) );
		flEarthly = MIN( flEarthly, clamp( 11.0f - 10.0f * h.haze[1] / MAX( MAX( h.haze[0], h.haze[2] ), 1e-20f ), 0.0f, 1.0f ) );
	}
	c.target[3] = view.skyAxes[2][3] = flEarthly;
	c.night[3] = air.starlight;
	c.count[0] = nSeen;
	c.count[1] = nIn;
	c.count[2] = air.starCount;
	c.count[3] = bCutShort;
	memcpy( view.row, m_ViewRow, sizeof( m_ViewRow ) );
	view.made = true;
	view.seen = nSeen;
	if ( nSeen )
	{
		UploadSlice_t slice = Upload( sizeof( c ), MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment ) );
		memcpy( slice.ptr, &c, sizeof( c ) );
		const VkDescriptorBufferInfo constants = { slice.buffer, slice.offset, sizeof( c ) };
		VkCommandBuffer cmd = Cmd();
		FullBarrier();
		if ( nIn )
		{
			int airs[GMX_AIRS];
			for ( int i = 0; i < nIn; i++ )
				airs[i] = seen[i].index;
			MakeAirSky( c, nIn, airs, quality.sky[0], quality.sky[1] );
		}
		if ( !view.haze || !SameHaze( c, *view.pHaze ) )
		{
			const AirImage_t *made[4] = { nullptr, nullptr, &view.lights, &view.lefts };
			vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_AirPipelines[AIR_VOLUME] );
			PushAir( VK_PIPELINE_BIND_POINT_COMPUTE, &constants, true, made, nullptr );
			vkCmdDispatch( cmd, ( quality.volume[0] + 7 ) / 8, ( quality.volume[1] + 7 ) / 8, 1 );
			*view.pHaze = c;
			view.haze = true;
		}
		FullBarrier();
	}
	GpuStamp( GMX_GPU_AIR, true );
	return true;
}

// The haze a draw gets, into its state. False for none
// Flat land from high up as the planet it's a map of. For every draw in a view of the world
void CVkDevice::BendForDraw( DxsoState_t &state )
{
	if ( !m_bAir || !m_pAir->landBends || !m_pAir->atmosphereCount || !m_bDepthRow || !m_bViewRow || !m_pRenderTargets[0] || m_pRenderTargets[0]->Texture()->Format() == VKFMT_NULL ||
		IsGmxCascadeTarget() )
		return;
	const float *row = m_ViewRow;
	double eye[3];
	for ( int i = 0; i < 3; i++ )
		eye[i] = -( (double)row[i] * row[3] + (double)row[4 + i] * row[7] + (double)row[8 + i] * row[11] );
	const GmxAtmosphere &air = m_pAir->atmospheres[0];
	const double height = SeeAir( air, 0, eye ).height;
	const float share = (float)GmxLandBend( height / air.top );
	if ( share <= 0.0f )
		return;
	const float ahead = m_flViewAhead;
	// up, east and north in the view: across, up and ahead
	for ( int k = 0; k < 3; k++ )
	{
		const int axis = k == 0 ? 2 : k - 1;
		state.bend[k][0] = row[axis];
		state.bend[k][1] = row[4 + axis];
		state.bend[k][2] = row[8 + axis] * ahead;
	}
	const double north = ( air.place[1][0] * eye[0] + air.place[1][1] * eye[1] + air.place[1][2] * eye[2] + air.place[1][3] ) / air.radius;
	state.bend[0][3] = share;
	state.bend[1][3] = (float)air.radius;
	state.bend[2][3] = (float)height;
	state.bend[3][0] = (float)sin( north );
	state.bend[3][1] = (float)cos( north );
	state.bend[3][2] = m_pAir->planetSun;
	state.bend[3][3] = m_pAir->planetSky;
	state.bend[4][0] = m_Projection[0];
	state.bend[4][1] = m_Projection[1];
	state.bend[4][2] = m_Projection[2];
	state.bend[4][3] = m_Projection[3];
}

bool CVkDevice::AirForDraw( DxsoState_t &state )
{
	if ( !m_bAir || m_bUnderWater || !m_pPixelShader || !m_pRenderTargets[0] || m_pPixelShader->OwnAir() == 1 || m_pVertexShader->OwnAir() || IsGmxCascadeTarget() ||
		!m_Viewport.Width || !m_Viewport.Height || m_pRenderTargets[0]->Texture()->Format() == VKFMT_NULL || !AirView() || !m_pAirView->seen )
		return false;
	const DWORD *rs = m_RenderStates;
	int mode = GMX_AIR_WHOLE;
	if ( rs[D3DRS_ALPHABLENDENABLE] )
	{
		const DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
		if ( rs[D3DRS_BLENDOP] != D3DBLENDOP_ADD || dst == D3DBLEND_ONE )
			mode = GMX_AIR_ADDED;
		else if ( dst == D3DBLEND_INVSRCALPHA && src == D3DBLEND_ONE )
			mode = GMX_AIR_BY_ALPHA;
		else if ( dst == D3DBLEND_SRCCOLOR )
			mode = src == D3DBLEND_DESTCOLOR ? GMX_AIR_MULTIPLIES_TWICE : GMX_AIR_MULTIPLIES;
		else if ( dst == D3DBLEND_INVSRCCOLOR )
			mode = src == D3DBLEND_ZERO ? GMX_AIR_TAKES : GMX_AIR_ADDED;
		else if ( dst == D3DBLEND_ZERO && src == D3DBLEND_DESTCOLOR )
			mode = GMX_AIR_MULTIPLIES;
	}
	AirInto( state, mode );
	state.air[0] = (float)( m_pPixelShader->OwnAir() ? GMX_AIR_ITS_OWN : mode );
	return true;
}

// What the last AirView found, for something of a target's
void CVkDevice::AirInto( DxsoState_t &state, int nMode )
{
	const D3DFORMAT format = m_pRenderTargets[0]->Texture()->Format();
	const bool bLinear = m_RenderStates[D3DRS_SRGBWRITEENABLE] || format == D3DFMT_A16B16G16R16F;
	state.air[0] = (float)nMode;
	state.air[1] = m_PSConstF[30][0] > 0.0f ? m_PSConstF[30][0] : 1.0f;
	state.air[2] = bLinear ? 1.0f : 0.0f;
	state.air[3] = format == D3DFMT_A16B16G16R16F || nMode != GMX_AIR_WHOLE ? 0.0f : 1.0f / 255.0f;
	// from a pixel to where it is in the volume's picture
	const AirProjection_t &v = m_pAirView->projection;
	const float half[2] = { 1.0f / m_Projection[0], 1.0f / m_Projection[1] }, view[2] = { (float)m_Viewport.Width, (float)m_Viewport.Height },
		corner[2] = { (float)m_Viewport.X, (float)m_Viewport.Y };
	for ( int i = 0; i < 2; i++ )
	{
		const float flip = i ? -1.0f : 1.0f;
		// the way there one unit ahead is ( at * 2 - 1 + middle ) * half
		const float perPixel = 2.0f * flip / view[i] * half[i], first = ( -flip - 2.0f * flip * corner[i] / view[i] + m_Projection[2 + i] ) * half[i];
		state.airPixel[i] = perPixel;
		state.airPixel[2 + i] = first;
		state.airRay[i] = 0.5f * flip / v.half[i];
		state.airRay[2 + i] = 0.5f - 0.5f * flip * v.middle[i];
	}
	memcpy( state.airVolume, m_pAirView->volume, sizeof( m_pAirView->volume ) );
	memcpy( state.airShell, m_pAirView->shell, sizeof( m_pAirView->shell ) );
	memcpy( state.airLand, m_pAirView->land, sizeof( m_pAirView->land ) );
	memcpy( state.airSky, m_pAirView->skyAxes, sizeof( m_pAirView->skyAxes ) );
	memcpy( state.airWorld, m_pAirView->worldAxes, sizeof( m_pAirView->worldAxes ) );
	state.airWorld[2][3] = m_pAir->waterFar;
	// on something facing up
	state.airWorld[1][3] = 1.0f;
	if ( m_GmxSun.sky[3] != 0.0f )
	{
		const float lit[3] = { 0.2126f, 0.7152f, 0.0722f }, up = MAX( m_GmxSun.direction[2], 0.0f );
		float day = 0.0f;
		for ( int i = 0; i < 3; i++ )
			day += lit[i] * ( m_GmxSun.sky[i] + m_GmxSun.colour[i] * up );
		state.airWorld[1][3] = clamp( day, 0.0f, 1.0f );
	}
}

VkPipeline CVkDevice::SkyPipeline( VkFormat color, VkFormat depth, bool bStencil, uint32_t nSamples, bool bClouds )
{
	for ( const SkyPipeline_t &p : m_SkyPipelines )
	{
		if ( p.color == color && p.depth == depth && p.samples == nSamples && p.clouds == bClouds )
			return p.pipeline;
	}
	VkPipelineShaderStageCreateInfo stages[2] = {};
	const struct { const uint32_t *code; size_t size; } shaders[4] = { { g_SkyVS, sizeof( g_SkyVS ) }, { g_SkyPS, sizeof( g_SkyPS ) },
		{ g_CloudsPS, sizeof( g_CloudsPS ) }, { g_CloudsSamplesPS, sizeof( g_CloudsSamplesPS ) } };
	for ( int i = 0; i < 2; i++ )
	{
		VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		const auto &shader = shaders[i && bClouds ? nSamples > 1 ? 3 : 2 : i];
		ci.codeSize = shader.size;
		ci.pCode = shader.code;
		stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
		stages[i].pName = "main";
		vkCreateShaderModule( m_Device, &ci, nullptr, &stages[i].module );
	}
	VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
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
	VkPipelineColorBlendAttachmentState att = {};
	att.colorWriteMask = 0xF;
	if ( bClouds )
	{
		// alpha is what they leave of what's behind them
		att.colorWriteMask = 0x7;
		att.blendEnable = VK_TRUE;
		att.srcColorBlendFactor = att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		att.dstColorBlendFactor = att.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	}
	VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cb.attachmentCount = 1;
	cb.pAttachments = &att;
	static const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP };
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
	gci.layout = bClouds ? m_CloudLayout : m_AirLayout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	if ( !stages[0].module || !stages[1].module || vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &pipeline ) != VK_SUCCESS )
		Warning( "vk13: couldn't make the sky's pipeline\n" );
	for ( const auto &stage : stages )
		vkDestroyShaderModule( m_Device, stage.module, nullptr );
	m_SkyPipelines.AddToTail( { color, depth, nSamples, bClouds, pipeline } );
	return pipeline;
}

void CVkDevice::DrawAirSky( const float *pView, const float *pProjection, float flScale )
{
	VK_LOCK();
	// the shader API only has a view's once something's drawn with a material
	SetDepthProjection( pProjection );
	SetAirView( pView );
	if ( !m_bAir || m_bUnderWater || !m_pRenderTargets[0] || !AirView() )
		return;
	const DWORD srgb = m_RenderStates[D3DRS_SRGBWRITEENABLE];
	const VkFormatInfo_t *pInfo = m_pRenderTargets[0]->Texture()->Info();
	const bool bFloat = m_pRenderTargets[0]->Texture()->Format() == D3DFMT_A16B16G16R16F;
	m_RenderStates[D3DRS_SRGBWRITEENABLE] = pInfo->srgb != VK_FORMAT_UNDEFINED;
	BeginRendering();
	GpuStamp( GMX_GPU_AIR, false );
	VkCommandBuffer cmd = Cmd();
	const VkFormatInfo_t *pDepth = m_bRenderingDepth ? m_pDepthStencil->Texture()->Info() : nullptr;
	const int nTargetSamples = m_pRenderTargets[0]->Texture()->m_MultiSample;
	VkPipeline pipeline = SkyPipeline( pInfo->srgb ? pInfo->srgb : pInfo->format, pDepth ? pDepth->format : VK_FORMAT_UNDEFINED, pDepth && pDepth->stencil,
		nTargetSamples >= D3DMULTISAMPLE_2_SAMPLES ? nTargetSamples : 1, false );
	if ( pipeline )
	{
		// its own projection, the volume can be a wider one's
		AirConstants_t c = *m_pAirView->pConstants;
		c.view[0][3] = 1.0f / m_Projection[0];
		c.view[1][3] = 1.0f / m_Projection[1];
		c.middle[0] = m_Projection[2];
		c.middle[1] = m_Projection[3];
		c.ground[3] = 2.0f / m_Projection[1] / MAX( 1u, m_Viewport.Height );
		c.target[0] = flScale;
		c.target[1] = pInfo->srgb || bFloat ? 1.0f : 0.0f;
		c.target[2] = bFloat ? 0.0f : 1.0f / 255.0f;
		UploadSlice_t slice = Upload( sizeof( c ), MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment ) );
		memcpy( slice.ptr, &c, sizeof( c ) );
		const VkDescriptorBufferInfo constants = { slice.buffer, slice.offset, sizeof( c ) };
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		PushAir( VK_PIPELINE_BIND_POINT_GRAPHICS, &constants, true, nullptr, m_pAirView->sky ? &MirroredSky() : &AirSky() );
		const float w = (float)MAX( 1u, m_Viewport.Width ), h = (float)MAX( 1u, m_Viewport.Height );
		const VkViewport viewport = { (float)m_Viewport.X, (float)m_Viewport.Y + h, w, -h, 0.0f, 1.0f };
		vkCmdSetViewport( cmd, 0, 1, &viewport );
		const VkRect2D scissor = { { (int32_t)m_Viewport.X, (int32_t)m_Viewport.Y },
			{ MIN( m_Viewport.Width, m_RenderSize.width - MIN( m_RenderSize.width, m_Viewport.X ) ), MIN( m_Viewport.Height, m_RenderSize.height - MIN( m_RenderSize.height, m_Viewport.Y ) ) } };
		vkCmdSetScissor( cmd, 0, 1, &scissor );
		const bool bReversed = IsDepthReversed();
		vkCmdSetDepthTestEnable( cmd, pDepth != nullptr );
		vkCmdSetDepthCompareOp( cmd, bReversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL );
		const float depth = bReversed ? 0.0f : 1.0f;
		vkCmdPushConstants( cmd, m_AirLayout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( depth ), &depth );
		vkCmdDraw( cmd, 3, 1, 0, 0 );
	}
	GpuStamp( GMX_GPU_AIR, true );
	m_RenderStates[D3DRS_SRGBWRITEENABLE] = srgb;
	m_bStateLost = true;
	DrawRecorded();
}
