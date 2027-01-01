// Draws: d3d9 state turned into Vulkan pipelines, dynamic state and push descriptors

#include "vkdevice.h"
#include "plain_frag.h"

#include <string.h>
#include <string>
#include <unordered_map>
#include "vk_mem_alloc.h"
#include "vkcache.h"

#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "mathlib/mathlib.h"

#include "tier0/memdbgon.h"

// slot of the binding that feeds shader inputs the vertex declaration doesn't have
static const uint32_t DUMMY_STREAM = 15;

struct VsConstBlock_t
{
	float c[256][4];
	int i[16][4];
	uint32_t b[16];
};

struct PsConstBlock_t
{
	float c[224][4];
	int i[16][4];
	uint32_t b[16];
};

#pragma pack( push, 1 )
struct PipelineKey_t
{
	uint64_t vs, ps;
	DxsoVariant_t vsVariant, psVariant;
	uint32_t inputs;		// in DrawCache_t::inputs
	uint32_t color[4];
	uint32_t depth;
	uint32_t samples;
	struct Blend_t
	{
		uint8_t enable, src, dst, op, srcA, dstA, opA, mask;
	} blend[4];
	uint8_t topologyClass, fillMode, plain;
	uint8_t unused[5];
	uint32_t instanceMask;		// streams stepped per instance
};

// What a vertex shader reads from the streams
struct VertexInputs_t
{
	struct Attrib_t
	{
		uint8_t location, binding;
		uint16_t offset;
		uint32_t format;
	} attribs[16];
	uint32_t nAttribs;
	uint32_t bindingMask;
};
#pragma pack( pop )
static_assert( sizeof( PipelineKey_t ) % 8 == 0, "PipelineHash_t goes by eights" );

struct PipelineHash_t
{
	size_t operator()( const PipelineKey_t &key ) const
	{
		uint64_t words[sizeof( PipelineKey_t ) / 8], hash = 0;
		memcpy( words, &key, sizeof( words ) );
		for ( uint64_t w : words )
		{
			hash = ( hash ^ w ) * 0x9E3779B97F4A7C15ull;
			hash ^= hash >> 32;
		}
		return (size_t)hash;
	}
};

struct PipelineSame_t
{
	bool operator()( const PipelineKey_t &a, const PipelineKey_t &b ) const { return !memcmp( &a, &b, sizeof( a ) ); }
};

// plain.frag's
struct PlainConstants_t
{
	float tint[4];
	float view[4];
	float range;
	int clay;
};

// A draw's dynamic state
struct DrawState_t
{
	VkViewport viewport;
	VkRect2D scissor;
	VkCullModeFlags cull;
	VkPrimitiveTopology topology;
	VkBool32 depthTest, depthWrite, depthBias, stencilTest;
	VkCompareOp depthCompare;
	float bias, slope;
	VkStencilOpState stencil[2];
	uint32_t stencilMask, stencilWriteMask, stencilRef;
	float blendConst[4];
};

struct CVkDevice::DrawCache_t
{
	std::unordered_map<PipelineKey_t, VkPipeline, PipelineHash_t, PipelineSame_t> pipelines;
	std::unordered_map<std::string, VkSampler> samplers;

	// the last draw's pipeline
	PipelineKey_t key;
	VkPipeline pipeline = VK_NULL_HANDLE;

	// every different one, and which one a shader and a declaration make
	std::vector<VertexInputs_t> inputs;
	struct InputsOf_t
	{
		uint64_t vs, decl;
		uint32_t inputs;
	} inputsOf[256] = {};
	uint32_t FindInputs( const VertexInputs_t &in )
	{
		for ( uint32_t i = 0; i < inputs.size(); i++ )
		{
			if ( !memcmp( &inputs[i], &in, sizeof( in ) ) )
				return i;
		}
		inputs.push_back( in );
		return (uint32_t)inputs.size() - 1;
	}

	// what the command buffer has: a draw sets only what's different
	VkPipeline boundPipeline;
	DrawState_t state;
	VkDescriptorBufferInfo buffers[DXSO_BINDING_COUNT];
	VkDescriptorImageInfo images[DXSO_BINDING_COUNT];
	uint32_t bindings;		// which of those are pushed
	struct Stream_t
	{
		VkBuffer buffer;
		VkDeviceSize offset, stride;
	} streams[16];
	Stream_t indices;		// the stride is its VkIndexType
	DxsoState_t shaderState;
	bool bPlainState;
	UploadSlice_t shaderStateSlice;
	GmxSun_t sun;
	UploadSlice_t sunSlice;
	GmxGroundConstants ground;
	UploadSlice_t groundSlice;
	GmxGlowConstants glow;
	UploadSlice_t glowSlice;	// none until something glows
};

static float DwordToFloat( DWORD d )
{
	float f;
	memcpy( &f, &d, 4 );
	return f;
}

//-----------------------------------------------------------------------------
// Setup
//-----------------------------------------------------------------------------
bool CVkDevice::InitDraw()
{
	VK_LOCK();
	m_pDrawCache = new DrawCache_t;
	m_nUploadChunk = -1;
	m_bVSConstsDirty = m_bPSConstsDirty = true;
	m_nVSConstSubmission = m_nPSConstSubmission = 0;
	memset( m_pDummyTextures, 0, sizeof( m_pDummyTextures ) );
	m_pDummyVertices = nullptr;
	m_bUPActive = false;

	m_pfnPushDescriptorSet = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr( m_Device, "vkCmdPushDescriptorSetKHR" );
	if ( !m_pfnPushDescriptorSet )
	{
		Warning( "vk13: no VK_KHR_push_descriptor\n" );
		return false;
	}

	VkDescriptorSetLayoutBinding b[DXSO_BINDING_COUNT] = {};
	for ( uint32_t i = 0; i < DXSO_BINDING_COUNT; i++ )
	{
		b[i].binding = i;
		b[i].descriptorCount = 1;
		b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		b[i].descriptorType = ( i < DXSO_BINDING_PS_SAMPLERS || i == DXSO_BINDING_GMX_SUN || i == DXSO_BINDING_GMX_GROUND ) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	}
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = DXSO_BINDING_COUNT;
	lci.pBindings = b;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_SetLayout ) != VK_SUCCESS || !InitLampSet() )
		return false;
	const VkDescriptorSetLayout sets[2] = { m_SetLayout, m_LampSetLayout };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = ARRAYSIZE( sets );
	pci.pSetLayouts = sets;
	const VkPushConstantRange plain = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( PlainConstants_t ) };
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &plain;
	if ( vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_PipelineLayout ) != VK_SUCCESS )
		return false;

	// the driver checks the header and ignores data from another gpu or driver
	std::vector<uint8_t> cached;
	VkCacheLoad( PipelineCacheName(), cached );
	// old shaders' pipelines stay in it
	constexpr size_t MostCached = 256 << 20;
	if ( cached.size() > MostCached )
		cached.clear();
	VkPipelineCacheCreateInfo cci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
	cci.initialDataSize = cached.size();
	cci.pInitialData = cached.empty() ? nullptr : cached.data();
	if ( vkCreatePipelineCache( m_Device, &cci, nullptr, &m_PipelineCache ) != VK_SUCCESS )
	{
		cci.initialDataSize = 0;
		cci.pInitialData = nullptr;
		vkCreatePipelineCache( m_Device, &cci, nullptr, &m_PipelineCache );
	}

	// what d3d9 reads from a sampler with nothing bound
	static const D3DFORMAT dummyFmt = D3DFMT_A8R8G8B8;
	const DWORD black = 0xFF000000;
	for ( int t = DXSO_SAMPLER_2D; t <= DXSO_SAMPLER_VOLUME; t++ )
	{
		CVkTexture *pTex = nullptr;
		D3DRESOURCETYPE type = t == DXSO_SAMPLER_CUBE ? D3DRTYPE_CUBETEXTURE : t == DXSO_SAMPLER_VOLUME ? D3DRTYPE_VOLUMETEXTURE : D3DRTYPE_TEXTURE;
		if ( FAILED( CreateTextureInternal( type, 1, 1, 1, 1, 0, dummyFmt, D3DPOOL_MANAGED, D3DMULTISAMPLE_NONE, &pTex ) ) )
			return false;
		for ( UINT layer = 0; layer < pTex->Layers(); layer++ )
		{
			UINT pitch;
			memcpy( pTex->HostLevel( layer, 0, &pitch, nullptr ), &black, 4 );
			D3DBOX box = { 0, 0, 1, 1, 0, 1 };
			UploadToTexture( pTex, layer, 0, box );
		}
		Transition( pTex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		m_pDummyTextures[t] = pTex;
	}

	// GMX's sun: no cascades bound reads as lit
	memset( &m_GmxSun, 0, sizeof( m_GmxSun ) );
	memset( &m_GmxGround, 0, sizeof( m_GmxGround ) );
	memset( &m_GmxGlow, 0, sizeof( m_GmxGlow ) );
	memset( m_pGmxCascades, 0, sizeof( m_pGmxCascades ) );
	memset( m_pGmxCascadeTargets, 0, sizeof( m_pGmxCascadeTargets ) );
	m_bGmxSunOnModel = false;
	m_nGmxRawCascades = 0;
	if ( FAILED( CreateTextureInternal( D3DRTYPE_TEXTURE, 1, 1, 1, 1, D3DUSAGE_DEPTHSTENCIL, D3DFMT_D24S8, D3DPOOL_DEFAULT, D3DMULTISAMPLE_NONE, &m_pGmxNoCascade ) ) )
		return false;
	Transition( m_pGmxNoCascade, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	VkClearDepthStencilValue cleared = { 1.0f, 0 };
	VkImageSubresourceRange range = { m_pGmxNoCascade->Aspect(), 0, 1, 0, 1 };
	vkCmdClearDepthStencilImage( Cmd(), m_pGmxNoCascade->Image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cleared, 1, &range );
	Transition( m_pGmxNoCascade, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VkSamplerCreateInfo compare = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	compare.magFilter = compare.minFilter = VK_FILTER_LINEAR;
	compare.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	compare.addressModeU = compare.addressModeV = compare.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	compare.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
	compare.compareEnable = VK_TRUE;
	compare.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	compare.maxLod = 0.0f;
	if ( vkCreateSampler( m_Device, &compare, nullptr, &m_GmxCompareSampler ) != VK_SUCCESS )
		return false;

	const float zero[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	if ( FAILED( CreateVertexBuffer( sizeof( zero ), 0, 0, D3DPOOL_DEFAULT, &m_pDummyVertices, nullptr ) ) )
		return false;
	void *p;
	m_pDummyVertices->Lock( 0, 0, &p, 0 );
	memcpy( p, zero, sizeof( zero ) );
	m_pDummyVertices->Unlock();
	return true;
}

std::string CVkDevice::PipelineCacheName() const
{
	VK_LOCK();
	char name[64];
	V_snprintf( name, sizeof( name ), "pipelines_%04x_%04x.bin", m_Props.vendorID, m_Props.deviceID );
	return name;
}

// On its own thread too, while the lock's held: it takes none
void CVkDevice::SavePipelines( const std::string &name )
{
	size_t size = 0;
	vkGetPipelineCacheData( m_Device, m_PipelineCache, &size, nullptr );
	std::vector<uint8_t> data( size );
	if ( size && vkGetPipelineCacheData( m_Device, m_PipelineCache, &size, data.data() ) == VK_SUCCESS )
		VkCacheSave( name, data.data(), size );
}

// Once a frame. The game often ends without shutting this down, and making one again freezes a frame
void CVkDevice::KeepPipelines()
{
	constexpr double Quiet = 2.0, Between = 10.0;
	if ( !m_nPipelinesMade || !VkCacheEnabled() )
		return;
	const double flNow = Plat_FloatTime();
	if ( flNow - m_flPipelineMade < Quiet || flNow - m_flPipelinesSaved < Between )
		return;
	m_nPipelinesMade = 0;
	m_flPipelinesSaved = flNow;
	if ( m_PipelineSaver.joinable() )
		m_PipelineSaver.join();
	m_PipelineSaver = std::thread( [this, name = PipelineCacheName()] { SavePipelines( name ); } );
}

void CVkDevice::ShutdownDraw()
{
	if ( m_PipelineSaver.joinable() )
		m_PipelineSaver.join();
	VK_LOCK();
	if ( m_PipelineCache )
	{
		SavePipelines( PipelineCacheName() );
		vkDestroyPipelineCache( m_Device, m_PipelineCache, nullptr );
		m_PipelineCache = VK_NULL_HANDLE;
	}
	if ( m_pDrawCache )
	{
		for ( auto &kv : m_pDrawCache->pipelines )
			vkDestroyPipeline( m_Device, kv.second, nullptr );
		for ( auto &kv : m_pDrawCache->samplers )
			vkDestroySampler( m_Device, kv.second, nullptr );
		memset( m_SlotSamplers, 0, sizeof( m_SlotSamplers ) );
		delete m_pDrawCache;
		m_pDrawCache = nullptr;
	}
	for ( CVkTexture *&p : m_pGmxCascades )
	{
		if ( p )
			p->Release();
		p = nullptr;
	}
	for ( CVkTexture *&p : m_pGmxCascadeTargets )
	{
		if ( p )
			p->Release();
		p = nullptr;
	}
	if ( m_pGmxGlowMask )
		m_pGmxGlowMask->Release();
	m_pGmxGlowMask = nullptr;
	if ( m_pGmxNoCascade )
		m_pGmxNoCascade->Release();
	m_pGmxNoCascade = nullptr;
	if ( m_GmxCompareSampler )
		vkDestroySampler( m_Device, m_GmxCompareSampler, nullptr );
	m_GmxCompareSampler = VK_NULL_HANDLE;
	for ( CVkTexture *&p : m_pDummyTextures )
	{
		if ( p )
			p->Release();
		p = nullptr;
	}
	if ( m_pDummyVertices )
		m_pDummyVertices->Release();
	m_pDummyVertices = nullptr;
	for ( UploadChunk_t &c : m_UploadChunks )
		vmaDestroyBuffer( m_Allocator, c.buffer, c.alloc );
	m_UploadChunks.RemoveAll();
	if ( m_PlainModule )
		vkDestroyShaderModule( m_Device, m_PlainModule, nullptr );
	m_PlainModule = VK_NULL_HANDLE;
	DestroyMarks();
	ShutdownLamps();
	if ( m_PipelineLayout )
		vkDestroyPipelineLayout( m_Device, m_PipelineLayout, nullptr );
	if ( m_SetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_SetLayout, nullptr );
	m_PipelineLayout = VK_NULL_HANDLE;
	m_SetLayout = VK_NULL_HANDLE;
}

CVkTexture *CVkDevice::DummyTexture( DxsoSamplerType_t type )
{
	VK_LOCK();
	return m_pDummyTextures[type == DXSO_SAMPLER_NONE ? DXSO_SAMPLER_2D : type];
}

//-----------------------------------------------------------------------------
// Upload ring, chunks get reused once the submission that last used them is done
//-----------------------------------------------------------------------------
CVkDevice::UploadSlice_t CVkDevice::Upload( VkDeviceSize size, VkDeviceSize align )
{
	VK_LOCK();
	// something to write to
	auto lost = [&]() -> UploadSlice_t {
		m_LostUploads.push_back( std::make_unique<unsigned char[]>( (size_t)size ) );
		return { m_UploadChunks.Count() ? m_UploadChunks[0].buffer : VK_NULL_HANDLE, 0, m_LostUploads.back().get() };
	};
	if ( m_bLost )
		return lost();
	if ( m_nUploadChunk >= 0 )
	{
		UploadChunk_t &c = m_UploadChunks[m_nUploadChunk];
		VkDeviceSize off = ( c.used + align - 1 ) / align * align;
		if ( off + size <= c.size )
		{
			c.used = off + size;
			c.lastUse = m_nSubmission;
			return { c.buffer, off, c.ptr + off };
		}
	}

	// a free chunk, or a new one
	const VkDeviceSize chunkSize = MAX( (VkDeviceSize)( 4 << 20 ), size );
	int found = -1;
	for ( int i = 0; i < m_UploadChunks.Count(); i++ )
	{
		UploadChunk_t &c = m_UploadChunks[i];
		if ( i != m_nUploadChunk && c.size >= size && IsSubmissionDone( c.lastUse ) )
		{
			found = i;
			break;
		}
	}
	if ( found < 0 )
	{
		UploadChunk_t c = {};
		VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
		bi.size = chunkSize;
		bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		VmaAllocationCreateInfo ai = {};
		ai.usage = VMA_MEMORY_USAGE_AUTO;
		ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo info;
		VkResult res = vmaCreateBuffer( m_Allocator, &bi, &ai, &c.buffer, &c.alloc, &info );
		// not in the middle of a draw's
		if ( res != VK_SUCCESS )
		{
			Warning( "vk13: no memory for a draw's data (%d)\n", res );
			Lose();
			return lost();
		}
		c.ptr = (unsigned char *)info.pMappedData;
		c.size = chunkSize;
		found = m_UploadChunks.AddToTail( c );
	}
	m_nUploadChunk = found;
	UploadChunk_t &c = m_UploadChunks[found];
	c.used = size;
	c.lastUse = m_nSubmission;
	return { c.buffer, 0, c.ptr };
}

//-----------------------------------------------------------------------------
// Samplers
//-----------------------------------------------------------------------------
VkSampler CVkDevice::Sampler( int slot, bool bCompare, bool bCube )
{
	VK_LOCK();
	VkSampler &slotSampler = m_SlotSamplers[slot][( bCompare ? 1 : 0 ) + ( bCube ? 2 : 0 )];
	if ( slotSampler )
		return slotSampler;
	const DWORD *s = m_SamplerStates[slot];
	DWORD key[10] = { s[D3DSAMP_ADDRESSU], s[D3DSAMP_ADDRESSV], s[D3DSAMP_ADDRESSW], s[D3DSAMP_MAGFILTER], s[D3DSAMP_MINFILTER],
		s[D3DSAMP_MIPFILTER], s[D3DSAMP_MIPMAPLODBIAS], s[D3DSAMP_MAXMIPLEVEL], s[D3DSAMP_MAXANISOTROPY], s[D3DSAMP_BORDERCOLOR] };
	std::string k( (const char *)key, sizeof( key ) );
	k += bCompare ? '1' : '0';
	k += bCube ? '1' : '0';
	auto it = m_pDrawCache->samplers.find( k );
	if ( it != m_pDrawCache->samplers.end() )
		return slotSampler = it->second;

	auto filter = []( DWORD f ) { return f == D3DTEXF_POINT || f == D3DTEXF_NONE ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; };
	auto address = []( DWORD a ) { return a >= D3DTADDRESS_WRAP && a <= D3DTADDRESS_MIRRORONCE ? (VkSamplerAddressMode)( a - 1 ) : VK_SAMPLER_ADDRESS_MODE_REPEAT; };

	VkSamplerCreateInfo ci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	if ( m_bNonSeamlessCube )
		ci.flags = VK_SAMPLER_CREATE_NON_SEAMLESS_CUBE_MAP_BIT_EXT;
	ci.magFilter = filter( s[D3DSAMP_MAGFILTER] );
	ci.minFilter = filter( s[D3DSAMP_MINFILTER] );
	ci.mipmapMode = s[D3DSAMP_MIPFILTER] == D3DTEXF_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
	ci.addressModeU = address( s[D3DSAMP_ADDRESSU] );
	ci.addressModeV = address( s[D3DSAMP_ADDRESSV] );
	ci.addressModeW = address( s[D3DSAMP_ADDRESSW] );
	// d3d9 clamps at a cube face's edge whatever the address mode says
	if ( bCube )
		ci.addressModeU = ci.addressModeV = ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	ci.mipLodBias = clamp( DwordToFloat( s[D3DSAMP_MIPMAPLODBIAS] ), -m_Props.limits.maxSamplerLodBias, m_Props.limits.maxSamplerLodBias );
	if ( s[D3DSAMP_MINFILTER] == D3DTEXF_ANISOTROPIC || s[D3DSAMP_MAGFILTER] == D3DTEXF_ANISOTROPIC )
	{
		ci.anisotropyEnable = VK_TRUE;
		ci.maxAnisotropy = clamp( (float)s[D3DSAMP_MAXANISOTROPY], 1.0f, m_Props.limits.maxSamplerAnisotropy );
	}
	ci.compareEnable = bCompare;
	ci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	// d3d9's maxmiplevel is the biggest mip it may use, no mip filter means only that one
	ci.minLod = (float)s[D3DSAMP_MAXMIPLEVEL];
	ci.maxLod = s[D3DSAMP_MIPFILTER] == D3DTEXF_NONE ? ci.minLod : VK_LOD_CLAMP_NONE;
	DWORD border = s[D3DSAMP_BORDERCOLOR];
	ci.borderColor = ( border >> 24 ) < 0x80 ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK :
		( border & 0xFFFFFF ) >= 0x808080 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;

	VkSampler sampler = VK_NULL_HANDLE;
	vkCreateSampler( m_Device, &ci, nullptr, &sampler );
	m_pDrawCache->samplers[k] = sampler;
	return slotSampler = sampler;
}

//-----------------------------------------------------------------------------
// Pipelines
//-----------------------------------------------------------------------------
static VkFormat DeclFormat( BYTE type )
{
	switch ( type )
	{
	case D3DDECLTYPE_FLOAT1: return VK_FORMAT_R32_SFLOAT;
	case D3DDECLTYPE_FLOAT2: return VK_FORMAT_R32G32_SFLOAT;
	case D3DDECLTYPE_FLOAT3: return VK_FORMAT_R32G32B32_SFLOAT;
	case D3DDECLTYPE_FLOAT4: return VK_FORMAT_R32G32B32A32_SFLOAT;
	case D3DDECLTYPE_D3DCOLOR: return VK_FORMAT_B8G8R8A8_UNORM;
	case D3DDECLTYPE_UBYTE4: return VK_FORMAT_R8G8B8A8_USCALED;
	case D3DDECLTYPE_SHORT2: return VK_FORMAT_R16G16_SSCALED;
	case D3DDECLTYPE_SHORT4: return VK_FORMAT_R16G16B16A16_SSCALED;
	case D3DDECLTYPE_UBYTE4N: return VK_FORMAT_R8G8B8A8_UNORM;
	case D3DDECLTYPE_SHORT2N: return VK_FORMAT_R16G16_SNORM;
	case D3DDECLTYPE_SHORT4N: return VK_FORMAT_R16G16B16A16_SNORM;
	case D3DDECLTYPE_USHORT2N: return VK_FORMAT_R16G16_UNORM;
	case D3DDECLTYPE_USHORT4N: return VK_FORMAT_R16G16B16A16_UNORM;
	case D3DDECLTYPE_UDEC3: return VK_FORMAT_A2B10G10R10_USCALED_PACK32;
	case D3DDECLTYPE_DEC3N: return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
	case D3DDECLTYPE_FLOAT16_2: return VK_FORMAT_R16G16_SFLOAT;
	case D3DDECLTYPE_FLOAT16_4: return VK_FORMAT_R16G16B16A16_SFLOAT;
	}
	return VK_FORMAT_UNDEFINED;
}

static VkBlendFactor BlendFactor( DWORD b, bool bNoDestAlpha )
{
	// x8 targets read back alpha as one
	if ( bNoDestAlpha )
	{
		if ( b == D3DBLEND_DESTALPHA ) return VK_BLEND_FACTOR_ONE;
		if ( b == D3DBLEND_INVDESTALPHA ) return VK_BLEND_FACTOR_ZERO;
		if ( b == D3DBLEND_SRCALPHASAT ) return VK_BLEND_FACTOR_ZERO;
	}
	switch ( b )
	{
	case D3DBLEND_ZERO: return VK_BLEND_FACTOR_ZERO;
	case D3DBLEND_ONE: return VK_BLEND_FACTOR_ONE;
	case D3DBLEND_SRCCOLOR: return VK_BLEND_FACTOR_SRC_COLOR;
	case D3DBLEND_INVSRCCOLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
	case D3DBLEND_SRCALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
	case D3DBLEND_INVSRCALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	case D3DBLEND_DESTALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
	case D3DBLEND_INVDESTALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
	case D3DBLEND_DESTCOLOR: return VK_BLEND_FACTOR_DST_COLOR;
	case D3DBLEND_INVDESTCOLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
	case D3DBLEND_SRCALPHASAT: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
	case D3DBLEND_BLENDFACTOR: return VK_BLEND_FACTOR_CONSTANT_COLOR;
	case D3DBLEND_INVBLENDFACTOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
	}
	return VK_BLEND_FACTOR_ONE;
}

static VkBlendOp BlendOp( DWORD op )
{
	switch ( op )
	{
	case D3DBLENDOP_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
	case D3DBLENDOP_REVSUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
	case D3DBLENDOP_MIN: return VK_BLEND_OP_MIN;
	case D3DBLENDOP_MAX: return VK_BLEND_OP_MAX;
	}
	return VK_BLEND_OP_ADD;
}

static bool IsXFormat( D3DFORMAT f )
{
	return f == D3DFMT_X8R8G8B8 || f == D3DFMT_X8B8G8R8 || f == D3DFMT_X1R5G5B5 || f == D3DFMT_R5G6B5;
}

static bool IsShadowFormat( D3DFORMAT f )
{
	return f == D3DFMT_D16 || f == D3DFMT_D24S8 || f == D3DFMT_D24X8 || f == D3DFMT_D16_LOCKABLE || f == D3DFMT_D32F_LOCKABLE;
}

static UINT VertexCount( D3DPRIMITIVETYPE type, UINT prims )
{
	switch ( type )
	{
	case D3DPT_POINTLIST: return prims;
	case D3DPT_LINELIST: return prims * 2;
	case D3DPT_LINESTRIP: return prims + 1;
	case D3DPT_TRIANGLELIST: return prims * 3;
	case D3DPT_TRIANGLESTRIP:
	case D3DPT_TRIANGLEFAN: return prims + 2;
	}
	return 0;
}

static VkPrimitiveTopology Topology( D3DPRIMITIVETYPE type )
{
	switch ( type )
	{
	case D3DPT_POINTLIST: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
	case D3DPT_LINELIST: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	case D3DPT_LINESTRIP: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
	case D3DPT_TRIANGLESTRIP: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	case D3DPT_TRIANGLEFAN: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
	}
	return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

static VkStencilOpState StencilState( const DWORD *rs, bool bBack )
{
	VkStencilOpState s = {};
	s.failOp = (VkStencilOp)( rs[bBack ? D3DRS_CCW_STENCILFAIL : D3DRS_STENCILFAIL] - 1 );
	s.depthFailOp = (VkStencilOp)( rs[bBack ? D3DRS_CCW_STENCILZFAIL : D3DRS_STENCILZFAIL] - 1 );
	s.passOp = (VkStencilOp)( rs[bBack ? D3DRS_CCW_STENCILPASS : D3DRS_STENCILPASS] - 1 );
	s.compareOp = (VkCompareOp)( rs[bBack ? D3DRS_CCW_STENCILFUNC : D3DRS_STENCILFUNC] - 1 );
	return s;
}

void CVkDevice::SetPlainLook( const GmxPlainLook *look )
{
	m_bPlain = look != nullptr;
	if ( !look )
		return;
	m_PlainLook = *look;
	if ( m_PlainModule )
		return;
	VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	ci.codeSize = sizeof( g_PlainPS );
	ci.pCode = g_PlainPS;
	if ( vkCreateShaderModule( m_Device, &ci, nullptr, &m_PlainModule ) != VK_SUCCESS )
		m_bPlain = false;
}

bool CVkDevice::PrepareDraw( D3DPRIMITIVETYPE type )
{
	VK_LOCK();
	if ( m_bLost )
		return false;
	if ( !m_pVertexShader )
	{
		VK_TODO();	// fixed function draws
		return false;
	}
	if ( !m_pDecl )
	{
		VK_TODO();	// fvf draws
		return false;
	}

	// no pixel shader draws depth only, as DepthWrite does when nothing needs its colour
	static const DxsoShaderInfo_t s_NoPixelShader = {};
	bool bDepthOnly = !m_pPixelShader;
	// the world has nothing cut out of it but by the alpha test
	if ( !bDepthOnly && !m_RenderStates[D3DRS_ALPHATESTENABLE] && m_pPixelShader->IsNative() && IsGmxCascadeTarget() &&
		!V_strncmp( m_pPixelShader->NativeName(), "lightmapped", 11 ) )
		bDepthOnly = true;
	const bool bColor = !bDepthOnly && ( m_RenderStates[D3DRS_COLORWRITEENABLE] & 0xF );
	// lines don't hide each other, and what a cut out surface is cut by is in its own shader
	if ( m_bPlain && ( ( bColor && m_RenderStates[D3DRS_ALPHABLENDENABLE] ) || ( !bColor && m_PlainLook.lines ) ) )
		return false;
	const bool bPlain = m_bPlain && bColor && ( m_PlainLook.lines || !m_RenderStates[D3DRS_ALPHATESTENABLE] );
	const DxsoShaderInfo_t &vsInfo = m_pVertexShader->Info();
	const DxsoShaderInfo_t &psInfo = bDepthOnly ? s_NoPixelShader : m_pPixelShader->Info();
	uint32_t psReads = bDepthOnly ? 0 : m_pPixelShader->NativeReads();

	DxsoVariant_t vsVar, psVar;
	psVar.vsOutputs = vsInfo.vsOutputs;
	if ( m_nPlantBatch >= 0 && !bDepthOnly && !m_pPixelShader->IsNative() )
	{
		CVkSurface *pInto = m_pDepthStencil ? m_pDepthStencil : m_pRenderTargets[0];
		psVar.plants = pInto ? MAX( (int)pInto->Texture()->m_MultiSample, 1 ) : 1;
	}
	// a translated vs feeding a native ps writes zeros where d3d9 would have left the varying unset
	if ( !m_pVertexShader->IsNative() )
		vsVar.psReads = psReads & ~vsInfo.vsOutputs;
	const uint32_t psSamplers = bDepthOnly ? 0 : m_pPixelShader->Samplers(), samplers = psSamplers | ( m_pVertexShader->Samplers() & 0xF ) << 16;
	unsigned long i;
	for ( uint32_t left = psSamplers; _BitScanForward( &i, left ); left &= left - 1 )
	{
		if ( psInfo.samplers[i] != DXSO_SAMPLER_2D || !m_pTextures[i] || !IsShadowFormat( m_pTextures[i]->Format() ) )
			continue;
		// a cascade put there for a shader that compares for itself is read as depth
		bool bRaw = false;
		for ( int c = 0; c < GMX_SUN_CASCADES && ( m_nGmxRawCascades & ( 1u << i ) ); c++ )
			bRaw = bRaw || m_pTextures[i] == m_pGmxCascades[c] || m_pTextures[i] == m_pGmxNoCascade;
		if ( !bRaw )
			psVar.depthSamplers |= 1 << i;
	}
	DxsoState_t shaderState;
	// with an atmosphere or a reversed depth it has more in it than the setters know of
	const bool bPlainState = !m_bAir && !IsDepthReversed();
	if ( !bPlainState )
		memset( &shaderState, 0, sizeof( shaderState ) );
	psVar.air = bColor && !bPlain && AirForDraw( shaderState ) ? GMX_AIR_BY_PIXEL : 0;
	if ( psVar.air && m_bHazeByVertex && shaderState.air[0] == GMX_AIR_WHOLE && !m_pVertexShader->IsNative() && !m_pPixelShader->IsNative() )
		vsVar.air = psVar.air = GMX_AIR_BY_VERTEX;
	psVar.whole = !bDepthOnly && !m_RenderStates[D3DRS_ALPHATESTENABLE];
	const bool bGlows = !bDepthOnly && m_pPixelShader->Glows();
	if ( bGlows && bColor && !bPlain )
		psVar.glow = m_nGmxGlow;
	if ( m_bLamps && bColor && !bPlain )
	{
		psVar.lamps = !m_pPixelShader->TakesLamps() ? 0 : m_bStreet ? 2 : 1;
		vsVar.lamps = m_pVertexShader->TakesLamps();
	}
	// the same lookup has how much of the sun's light leaves take
	if ( m_nLampSampler >= 0 && ( m_bLamps || LeafCascades() ) && bColor && !bPlain )
	{
		if ( m_nLampSampler >= D3DVERTEXTEXTURESAMPLER0 && !m_pVertexShader->IsNative() )
			vsVar.lamps = m_nLampSampler - D3DVERTEXTEXTURESAMPLER0 + 1;
		else if ( m_nLampSampler < 16 && !m_pPixelShader->IsNative() )
			psVar.lamps = m_nLampSampler + 1;
	}
	VkShaderModule vs = m_pVertexShader->Module( vsVar );
	VkShaderModule ps = bDepthOnly ? VK_NULL_HANDLE : m_pPixelShader->Module( psVar );
	if ( !vs || ( !ps && !bDepthOnly ) )
	{
		const DxsoShaderInfo_t &bad = vs ? psInfo : vsInfo;
		Warning( "vk13: skipped a draw, its %s_%d_%d shader didn't translate\n", bad.bPixel ? "ps" : "vs", bad.major, bad.minor );
		return false;
	}
	if ( uint32_t missing = psReads & ~( vsInfo.vsOutputs | vsVar.psReads ) )
	{
		static uint32_t s_nWarned;
		if ( !( s_nWarned & missing ) )
			Warning( "vk13: skipped a draw, native %s reads varyings 0x%x the vertex shader doesn't write\n", m_pPixelShader->NativeName(), missing );
		s_nWarned |= missing;
		return false;
	}

	// textures go read only before the rendering scope opens
	CVkTexture *pBound[20];
	for ( uint32_t left = samplers; _BitScanForward( &i, left ); left &= left - 1 )
	{
		DxsoSamplerType_t st = i < 16 ? psInfo.samplers[i] : vsInfo.samplers[i - 16];
		CVkTexture *pTex = m_pTextures[i];
		// d3d9 lets a texture of the wrong type sit there, Vulkan needs the declared one
		D3DRESOURCETYPE want = st == DXSO_SAMPLER_CUBE ? D3DRTYPE_CUBETEXTURE : st == DXSO_SAMPLER_VOLUME ? D3DRTYPE_VOLUMETEXTURE : D3DRTYPE_TEXTURE;
		if ( !pTex || pTex->IsHostOnly() || pTex->GetType() != want )
			pTex = DummyTexture( st );
		pBound[i] = pTex;
		if ( pTex->m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL )
		{
			EndRendering();
			Transition( pTex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
	}
	if ( psVar.glow == GMX_GLOW_MASK && m_pGmxGlowMask->m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL )
	{
		EndRendering();
		Transition( m_pGmxGlowMask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
	CVkTexture *pCascades[GMX_SUN_CASCADES];
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
	{
		pCascades[i] = m_pGmxCascades[i] ? m_pGmxCascades[i] : m_pGmxNoCascade;
		if ( pCascades[i]->m_Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL )
		{
			EndRendering();
			Transition( pCascades[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
	}
	BeginRendering();
	if ( m_bGpuShaders )
		GpuPassShader( m_nPlantBatch >= 0 ? "plants " : m_nWorldDraws ? "world " : "" );
	VkCommandBuffer cmd = Cmd();

	// pipeline
	PipelineKey_t key;
	memset( &key, 0, sizeof( key ) );
	key.vs = m_pVertexShader->Id();
	key.ps = bDepthOnly ? 0 : m_pPixelShader->Id();
	key.vsVariant = vsVar;
	key.psVariant = psVar;
	if ( bPlain )
	{
		key.plain = 1;
		key.ps = 0;
		key.psVariant = DxsoVariant_t();
	}
	DrawCache_t &cache = *m_pDrawCache;
	const bool bPlants = m_nPlantBatch >= 0, bWorld = m_nWorldDraws || bPlants;
	DrawCache_t::InputsOf_t &known = cache.inputsOf[( key.vs * 31 + m_pDecl->Id() ) % ARRAYSIZE( cache.inputsOf )];
	if ( !bWorld && known.vs == key.vs && known.decl == m_pDecl->Id() )
	{
		key.inputs = known.inputs;
	}
	else
	{
		VertexInputs_t made;
		memset( &made, 0, sizeof( made ) );
		uint32_t found = 0;
		if ( bWorld )
		{
			static const struct { uint8_t usage, index; uint32_t stream; VkFormat format; uint16_t offset; } world[] = {
				{ D3DDECLUSAGE_POSITION, 0, WORLD_STREAM, VK_FORMAT_R32G32B32_SFLOAT, offsetof( GmxWorldVertex, position ) },
				{ D3DDECLUSAGE_NORMAL, 0, WORLD_STREAM, VK_FORMAT_R8G8B8A8_SNORM, offsetof( GmxWorldVertex, normal ) },
				{ D3DDECLUSAGE_TEXCOORD, 0, WORLD_STREAM, VK_FORMAT_R32G32_SFLOAT, offsetof( GmxWorldVertex, uv ) },
				{ D3DDECLUSAGE_COLOR, 0, WORLD_STREAM, VK_FORMAT_B8G8R8A8_UNORM, offsetof( GmxWorldVertex, color ) },
				{ D3DDECLUSAGE_TANGENT, 0, WORLD_STREAM, VK_FORMAT_R8G8B8A8_SNORM, offsetof( GmxWorldBumpVertex, tangentS ) },
				{ D3DDECLUSAGE_BINORMAL, 0, WORLD_STREAM, VK_FORMAT_R8G8B8A8_SNORM, offsetof( GmxWorldBumpVertex, tangentT ) },
				// GMX_WORLD_OFFSET
				{ D3DDECLUSAGE_TEXCOORD, 7, WORLD_OFFSET_STREAM, VK_FORMAT_R32G32B32_SFLOAT, 0 },
			};
			for ( const auto &w : world )
			{
				if ( ( w.usage == D3DDECLUSAGE_TANGENT || w.usage == D3DDECLUSAGE_BINORMAL ) && ( bPlants || !m_pWorldDraws[0].bump ) )
					continue;
				for ( const DxsoSemantic_t &in : vsInfo.inputs )
				{
					if ( in.usage != w.usage || in.index != w.index )
						continue;
					found |= 1u << in.reg;
					// a plant's turn and size are its fourth
					const VkFormat format = bPlants && w.stream == WORLD_OFFSET_STREAM ? VK_FORMAT_R32G32B32A32_SFLOAT : w.format;
					made.attribs[made.nAttribs++] = { (uint8_t)in.reg, (uint8_t)w.stream, w.offset, (uint32_t)format };
					made.bindingMask |= 1u << w.stream;
				}
			}
			key.instanceMask |= 1u << WORLD_OFFSET_STREAM;
		}
		for ( int e = 0; !bWorld && e < m_pDecl->ElementCount() && made.nAttribs < 16; e++ )
		{
			const D3DVERTEXELEMENT9 &el = m_pDecl->Elements()[e];
			for ( const DxsoSemantic_t &in : vsInfo.inputs )
			{
				if ( in.usage != el.Usage || in.index != el.UsageIndex || ( found & ( 1u << in.reg ) ) )
					continue;
				found |= 1u << in.reg;
				VertexInputs_t::Attrib_t &a = made.attribs[made.nAttribs++];
				a.location = (uint8_t)in.reg;
				a.binding = (uint8_t)el.Stream;
				a.offset = el.Offset;
				a.format = DeclFormat( el.Type );
				made.bindingMask |= 1u << el.Stream;
			}
		}
		for ( const DxsoSemantic_t &in : vsInfo.inputs )
		{
			if ( ( found & ( 1u << in.reg ) ) || made.nAttribs >= 16 )
				continue;
			VertexInputs_t::Attrib_t &a = made.attribs[made.nAttribs++];
			a.location = (uint8_t)in.reg;
			a.binding = DUMMY_STREAM;
			a.format = VK_FORMAT_R32G32B32A32_SFLOAT;
			made.bindingMask |= 1u << DUMMY_STREAM;
		}
		key.inputs = cache.FindInputs( made );
		if ( !bWorld )
			known = { key.vs, m_pDecl->Id(), key.inputs };
	}
	const uint32_t bindingMask = cache.inputs[key.inputs].bindingMask;

	const DWORD *rs = m_RenderStates;
	for ( int i = 0; i < 4; i++ )
	{
		CVkSurface *pRT = m_pRenderTargets[i];
		if ( !pRT )
			continue;
		const VkFormatInfo_t *pInfo = pRT->Texture()->Info();
		key.color[i] = ( m_bRenderingSRGB && pInfo->srgb ) ? pInfo->srgb : pInfo->format;
		bool bX = IsXFormat( pRT->Texture()->Format() );
		PipelineKey_t::Blend_t &b = key.blend[i];
		b.enable = rs[D3DRS_ALPHABLENDENABLE] != 0;
		b.src = (uint8_t)BlendFactor( rs[D3DRS_SRCBLEND], bX );
		b.dst = (uint8_t)BlendFactor( rs[D3DRS_DESTBLEND], bX );
		b.op = (uint8_t)BlendOp( rs[D3DRS_BLENDOP] );
		bool bSep = rs[D3DRS_SEPARATEALPHABLENDENABLE] != 0;
		b.srcA = (uint8_t)BlendFactor( bSep ? rs[D3DRS_SRCBLENDALPHA] : rs[D3DRS_SRCBLEND], bX );
		b.dstA = (uint8_t)BlendFactor( bSep ? rs[D3DRS_DESTBLENDALPHA] : rs[D3DRS_DESTBLEND], bX );
		b.opA = (uint8_t)BlendOp( bSep ? rs[D3DRS_BLENDOPALPHA] : rs[D3DRS_BLENDOP] );
		static const D3DRENDERSTATETYPE masks[4] = { D3DRS_COLORWRITEENABLE, D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3 };
		b.mask = bDepthOnly ? 0 : (uint8_t)( rs[masks[i]] & 0xF );
	}
	if ( m_bRenderingDepth )
		key.depth = m_pDepthStencil->Texture()->Info()->format;
	key.samples = m_pRenderTargets[0]->Texture()->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? m_pRenderTargets[0]->Texture()->m_MultiSample : 1;
	key.topologyClass = type == D3DPT_POINTLIST ? 0 : ( type == D3DPT_LINELIST || type == D3DPT_LINESTRIP ) ? 1 : 2;
	key.fillMode = bPlain && m_PlainLook.lines ? (uint8_t)D3DFILL_WIREFRAME : (uint8_t)rs[D3DRS_FILLMODE];
	if ( m_StreamFreq[0] & D3DSTREAMSOURCE_INDEXEDDATA )
	{
		for ( uint32_t s = 1; s < 16; s++ )
		{
			if ( ( bindingMask & ( 1u << s ) ) && ( m_StreamFreq[s] & D3DSTREAMSOURCE_INSTANCEDATA ) )
				key.instanceMask |= 1u << s;
		}
	}

	const bool bAll = m_bStateLost;
	m_bStateLost = false;
	if ( bAll )
	{
		cache.boundPipeline = VK_NULL_HANDLE;
		cache.bindings = 0;
		cache.glowSlice = {};
		memset( cache.streams, 0, sizeof( cache.streams ) );
		cache.indices = {};
	}
	// those bind their own
	if ( bWorld )
		cache.streams[WORLD_STREAM] = cache.streams[WORLD_OFFSET_STREAM] = cache.indices = {};
	VkPipeline pipeline = cache.pipeline;
	const bool bSameKey = pipeline && !memcmp( &key, &cache.key, sizeof( key ) );
	bool bNew = false;
	if ( !bSameKey )
	{
		auto it = cache.pipelines.find( key );
		bNew = it == cache.pipelines.end();
		pipeline = bNew ? VK_NULL_HANDLE : it->second;
	}
	if ( bNew )
	{
		VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vs;
		stages[0].pName = "main";
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = ps;
		stages[1].pName = "main";
		CVkShader::SpecData_t vsSpec, psSpec;
		stages[0].pSpecializationInfo = m_pVertexShader->SpecInfo( vsSpec, false, 0, (int)vsVar.lamps );
		if ( bPlain )
			stages[1].module = m_PlainModule;
		else if ( !bDepthOnly )
			stages[1].pSpecializationInfo = m_pPixelShader->SpecInfo( psSpec, psVar.air != 0, (int)psVar.glow, (int)psVar.lamps, psVar.whole != 0 );

		VkVertexInputBindingDescription bindings[16];
		uint32_t nBindings = 0;
		for ( uint32_t s = 0; s < 16; s++ )
		{
			if ( bindingMask & ( 1u << s ) )
				bindings[nBindings++] = { s, 0, ( key.instanceMask & ( 1u << s ) ) ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX };
		}
		VkVertexInputAttributeDescription attribs[16];
		const VertexInputs_t &in = cache.inputs[key.inputs];
		for ( uint32_t a = 0; a < in.nAttribs; a++ )
			attribs[a] = { in.attribs[a].location, in.attribs[a].binding, (VkFormat)in.attribs[a].format, in.attribs[a].offset };
		VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		vi.vertexBindingDescriptionCount = nBindings;
		vi.pVertexBindingDescriptions = bindings;
		vi.vertexAttributeDescriptionCount = in.nAttribs;
		vi.pVertexAttributeDescriptions = attribs;

		VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
		ia.topology = key.topologyClass == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : key.topologyClass == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
		vp.viewportCount = 1;
		vp.scissorCount = 1;
		VkPipelineRasterizationStateCreateInfo rast = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
		rast.polygonMode = key.fillMode == D3DFILL_WIREFRAME ? VK_POLYGON_MODE_LINE : key.fillMode == D3DFILL_POINT ? VK_POLYGON_MODE_POINT : VK_POLYGON_MODE_FILL;
		rast.lineWidth = 1.0f;
		VkPipelineRasterizationLineStateCreateInfoKHR line = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO_KHR };
		if ( m_bBresenhamLines )
		{
			line.lineRasterizationMode = VK_LINE_RASTERIZATION_MODE_BRESENHAM_KHR;
			rast.pNext = &line;
		}
		VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
		ms.rasterizationSamples = (VkSampleCountFlagBits)key.samples;
		VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
		VkPipelineColorBlendAttachmentState att[4] = {};
		uint32_t nColor = 0;
		VkFormat colorFormats[4] = {};
		for ( int i = 0; i < 4; i++ )
		{
			colorFormats[i] = (VkFormat)key.color[i];
			if ( key.color[i] )
				nColor = i + 1;
			const PipelineKey_t::Blend_t &b = key.blend[i];
			att[i].blendEnable = b.enable;
			att[i].srcColorBlendFactor = (VkBlendFactor)b.src;
			att[i].dstColorBlendFactor = (VkBlendFactor)b.dst;
			att[i].colorBlendOp = (VkBlendOp)b.op;
			att[i].srcAlphaBlendFactor = (VkBlendFactor)b.srcA;
			att[i].dstAlphaBlendFactor = (VkBlendFactor)b.dstA;
			att[i].alphaBlendOp = (VkBlendOp)b.opA;
			att[i].colorWriteMask = b.mask;
		}
		VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
		cb.attachmentCount = nColor;
		cb.pAttachments = att;

		static const VkDynamicState dyn[] = {
			VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
			VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
			VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
			VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
			VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,
			VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE,
		};
		VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
		dy.dynamicStateCount = ARRAYSIZE( dyn );
		dy.pDynamicStates = dyn;

		VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
		rci.colorAttachmentCount = nColor;
		rci.pColorAttachmentFormats = colorFormats;
		rci.depthAttachmentFormat = (VkFormat)key.depth;
		if ( key.depth && m_pDepthStencil->Texture()->Info()->stencil )
			rci.stencilAttachmentFormat = (VkFormat)key.depth;

		VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
		gci.pNext = &rci;
		gci.stageCount = bDepthOnly ? 1 : 2;
		gci.pStages = stages;
		gci.pVertexInputState = &vi;
		gci.pInputAssemblyState = &ia;
		gci.pViewportState = &vp;
		gci.pRasterizationState = &rast;
		gci.pMultisampleState = &ms;
		gci.pDepthStencilState = &ds;
		gci.pColorBlendState = &cb;
		gci.pDynamicState = &dy;
		gci.layout = m_PipelineLayout;
		pipeline = VK_NULL_HANDLE;
		if ( vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &pipeline ) != VK_SUCCESS )
			Warning( "vk13: vkCreateGraphicsPipelines failed\n" );
		cache.pipelines[key] = pipeline;
		m_nPipelinesMade++;
		m_flPipelineMade = Plat_FloatTime();
	}
	if ( !pipeline )
	{
		m_bStateLost = bAll;
		return false;
	}
	cache.key = key;
	cache.pipeline = pipeline;
	if ( cache.boundPipeline != pipeline )
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	cache.boundPipeline = pipeline;
	if ( bAll || m_bLampViewSet )
		BindLampSet( cmd );
	if ( bPlain )
	{
		PlainConstants_t plain = {};
		const VkFormatInfo_t *pTarget = m_pRenderTargets[0]->Texture()->Info();
		const bool bLinear = m_bRenderingSRGB && pTarget->srgb;
		for ( int i = 0; i < 4; i++ )
			plain.tint[i] = bLinear && i < 3 ? powf( m_PlainLook.color[i], 2.2f ) : m_PlainLook.color[i];
		plain.view[0] = m_PlainLook.halfSize[0];
		plain.view[1] = m_PlainLook.halfSize[1];
		plain.view[2] = (float)MAX( 1u, m_Viewport.Width );
		plain.view[3] = (float)MAX( 1u, m_Viewport.Height );
		plain.range = IsDepthReversed() ? -m_PlainLook.range : m_PlainLook.range;
		plain.clay = !m_PlainLook.lines;
		vkCmdPushConstants( cmd, m_PipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( plain ), &plain );
	}

	const bool bReversed = IsDepthReversed(), bCascade = IsGmxCascadeTarget();
	auto changed = [&]( const auto &a, const auto &b ) { return bAll || memcmp( &a, &b, sizeof( a ) ) != 0; };
	// dynamic state, y flipped so clip space matches d3d9
	if ( bAll || m_bDrawStateSet || cache.state.topology != Topology( type ) )
	{
		DrawState_t now;
		memset( &now, 0, sizeof( now ) );
		const DrawState_t &was = cache.state;
		VkViewport &vkvp = now.viewport;
		vkvp.x = (float)m_Viewport.X;
		vkvp.y = (float)( m_Viewport.Y + m_Viewport.Height );
		vkvp.width = (float)MAX( 1u, m_Viewport.Width );
		vkvp.height = -(float)MAX( 1u, m_Viewport.Height );
		vkvp.minDepth = bReversed ? 1.0f - m_Viewport.MaxZ : m_Viewport.MinZ;
		vkvp.maxDepth = bReversed ? 1.0f - m_Viewport.MinZ : m_Viewport.MaxZ;
		if ( changed( now.viewport, was.viewport ) )
			vkCmdSetViewport( cmd, 0, 1, &vkvp );

		// d3d9 never draws outside the viewport
		LONG sx0 = (LONG)m_Viewport.X, sy0 = (LONG)m_Viewport.Y;
		LONG sx1 = sx0 + (LONG)m_Viewport.Width, sy1 = sy0 + (LONG)m_Viewport.Height;
		if ( rs[D3DRS_SCISSORTESTENABLE] )
		{
			sx0 = MAX( sx0, m_Scissor.left );
			sy0 = MAX( sy0, m_Scissor.top );
			sx1 = MIN( sx1, m_Scissor.right );
			sy1 = MIN( sy1, m_Scissor.bottom );
		}
		sx0 = clamp( sx0, 0, (LONG)m_RenderSize.width );
		sx1 = clamp( sx1, sx0, (LONG)m_RenderSize.width );
		sy0 = clamp( sy0, 0, (LONG)m_RenderSize.height );
		sy1 = clamp( sy1, sy0, (LONG)m_RenderSize.height );
		now.scissor = { { sx0, sy0 }, { (uint32_t)( sx1 - sx0 ), (uint32_t)( sy1 - sy0 ) } };
		if ( changed( now.scissor, was.scissor ) )
			vkCmdSetScissor( cmd, 0, 1, &now.scissor );

		// d3d9 calls clockwise front, the flipped viewport keeps that winding
		if ( bAll )
			vkCmdSetFrontFace( cmd, VK_FRONT_FACE_CLOCKWISE );
		now.cull = rs[D3DRS_CULLMODE] == D3DCULL_CCW ? VK_CULL_MODE_BACK_BIT : rs[D3DRS_CULLMODE] == D3DCULL_CW ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
		if ( changed( now.cull, was.cull ) )
			vkCmdSetCullMode( cmd, now.cull );
		now.topology = Topology( type );
		if ( changed( now.topology, was.topology ) )
			vkCmdSetPrimitiveTopology( cmd, now.topology );

		now.depthTest = m_bRenderingDepth && rs[D3DRS_ZENABLE] != D3DZB_FALSE;
		now.depthWrite = now.depthTest && rs[D3DRS_ZWRITEENABLE];
		now.depthCompare = (VkCompareOp)( rs[D3DRS_ZFUNC] - 1 );
		if ( bReversed )
		{
			switch ( now.depthCompare )
			{
			case VK_COMPARE_OP_LESS: now.depthCompare = VK_COMPARE_OP_GREATER; break;
			case VK_COMPARE_OP_LESS_OR_EQUAL: now.depthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL; break;
			case VK_COMPARE_OP_GREATER: now.depthCompare = VK_COMPARE_OP_LESS; break;
			case VK_COMPARE_OP_GREATER_OR_EQUAL: now.depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL; break;
			}
		}
		if ( changed( now.depthTest, was.depthTest ) )
			vkCmdSetDepthTestEnable( cmd, now.depthTest );
		if ( changed( now.depthWrite, was.depthWrite ) )
			vkCmdSetDepthWriteEnable( cmd, now.depthWrite );
		if ( changed( now.depthCompare, was.depthCompare ) )
			vkCmdSetDepthCompareOp( cmd, now.depthCompare );

		float bias = DwordToFloat( rs[D3DRS_DEPTHBIAS] ), slope = DwordToFloat( rs[D3DRS_SLOPESCALEDEPTHBIAS] );
		// the flashlight's shadow bias is in depth, which across a cascade's range is tens of units. The world goes in
		// without one and the shaders bias their lookups
		if ( bCascade )
			bias = slope = 0.0f;
		if ( bReversed )
		{
			bias = 0.0f;
			slope = -slope;
		}
		now.depthBias = bias != 0.0f || slope != 0.0f;
		if ( changed( now.depthBias, was.depthBias ) )
			vkCmdSetDepthBiasEnable( cmd, now.depthBias );
		if ( now.depthBias )
		{
			// d3d9 biases in depth units, Vulkan in steps of the depth format
			float scale = 16777216.0f;
			if ( m_bRenderingDepth && m_pDepthStencil->Texture()->Info()->format == VK_FORMAT_D16_UNORM )
				scale = 65536.0f;
			now.bias = bias * scale;
			now.slope = slope;
			if ( changed( now.bias, was.bias ) || changed( now.slope, was.slope ) )
				vkCmdSetDepthBias( cmd, now.bias, 0.0f, now.slope );
		}

		now.stencilTest = m_bRenderingDepth && m_pDepthStencil->Texture()->Info()->stencil && rs[D3DRS_STENCILENABLE];
		if ( changed( now.stencilTest, was.stencilTest ) )
			vkCmdSetStencilTestEnable( cmd, now.stencilTest );
		if ( now.stencilTest )
		{
			now.stencil[0] = StencilState( rs, false );
			now.stencil[1] = StencilState( rs, rs[D3DRS_TWOSIDEDSTENCILMODE] != 0 );
			for ( int side = 0; side < 2; side++ )
			{
				const VkStencilOpState &op = now.stencil[side];
				if ( changed( op, was.stencil[side] ) )
					vkCmdSetStencilOp( cmd, side ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT, op.failOp, op.passOp, op.depthFailOp, op.compareOp );
			}
		}
		now.stencilMask = rs[D3DRS_STENCILMASK] & 0xFF;
		now.stencilWriteMask = rs[D3DRS_STENCILWRITEMASK] & 0xFF;
		now.stencilRef = rs[D3DRS_STENCILREF] & 0xFF;
		if ( changed( now.stencilMask, was.stencilMask ) )
			vkCmdSetStencilCompareMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, now.stencilMask );
		if ( changed( now.stencilWriteMask, was.stencilWriteMask ) )
			vkCmdSetStencilWriteMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, now.stencilWriteMask );
		if ( changed( now.stencilRef, was.stencilRef ) )
			vkCmdSetStencilReference( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, now.stencilRef );

		DWORD bf = rs[D3DRS_BLENDFACTOR];
		for ( int i = 0; i < 4; i++ )
			now.blendConst[i] = ( ( bf >> ( i < 3 ? 16 - i * 8 : 24 ) ) & 0xFF ) / 255.0f;
		if ( changed( now.blendConst, was.blendConst ) )
			vkCmdSetBlendConstants( cmd, now.blendConst );
		cache.state = now;
	}

	// constants, uploaded again when they changed or the submission moved on
	VkDeviceSize uboAlign = MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment );
	if ( m_bVSConstsDirty || m_nVSConstSubmission != m_nSubmission || m_nVSConstsSent < m_pVertexShader->Constants() )
	{
		m_VSConstSlice = Upload( sizeof( VsConstBlock_t ), uboAlign );
		VsConstBlock_t *p = (VsConstBlock_t *)m_VSConstSlice.ptr;
		m_nVSConstsSent = m_pVertexShader->Constants();
		memcpy( p->c, m_VSConstF, m_nVSConstsSent * sizeof( p->c[0] ) );
		memcpy( p->i, m_VSConstI, sizeof( p->i ) );
		for ( int i = 0; i < 16; i++ )
			p->b[i] = m_VSConstB[i] ? 1 : 0;
		m_bVSConstsDirty = false;
		m_nVSConstSubmission = m_nSubmission;
	}
	const int nPSConstants = bDepthOnly ? 0 : m_pPixelShader->Constants();
	if ( m_bPSConstsDirty || m_nPSConstSubmission != m_nSubmission || m_nPSConstsSent < nPSConstants )
	{
		m_PSConstSlice = Upload( sizeof( PsConstBlock_t ), uboAlign );
		PsConstBlock_t *p = (PsConstBlock_t *)m_PSConstSlice.ptr;
		m_nPSConstsSent = nPSConstants;
		memcpy( p->c, m_PSConstF, nPSConstants * sizeof( p->c[0] ) );
		memcpy( p->i, m_PSConstI, sizeof( p->i ) );
		for ( int i = 0; i < 16; i++ )
			p->b[i] = m_PSConstB[i] ? 1 : 0;
		m_bPSConstsDirty = false;
		m_nPSConstSubmission = m_nSubmission;
	}

	if ( bAll || m_bDrawStateSet || !bPlainState || !cache.bPlainState )
	{
		if ( bPlainState )
			memset( &shaderState, 0, sizeof( shaderState ) );
		DxsoState_t *state = &shaderState;
		state->halfPixel[0] = 1.0f / MAX( 1u, m_Viewport.Width );
		state->halfPixel[1] = -1.0f / MAX( 1u, m_Viewport.Height );
		state->halfPixel[2] = (float)m_Viewport.X;
		state->halfPixel[3] = (float)m_Viewport.Y;
		if ( rs[D3DRS_FOGENABLE] )
		{
			DWORD fc = rs[D3DRS_FOGCOLOR];
			state->fogColor[0] = ( ( fc >> 16 ) & 0xFF ) / 255.0f;
			state->fogColor[1] = ( ( fc >> 8 ) & 0xFF ) / 255.0f;
			state->fogColor[2] = ( fc & 0xFF ) / 255.0f;
			float start = DwordToFloat( rs[D3DRS_FOGSTART] ), end = DwordToFloat( rs[D3DRS_FOGEND] );
			state->fogParams[0] = start;
			state->fogParams[1] = end;
			state->fogParams[2] = DwordToFloat( rs[D3DRS_FOGDENSITY] );
			state->fogParams[3] = end != start ? 1.0f / ( end - start ) : 0.0f;
			state->fogMode[0] = rs[D3DRS_FOGTABLEMODE] == D3DFOG_NONE ? 1 : 2;
			state->fogMode[1] = rs[D3DRS_FOGTABLEMODE];
		}
		if ( rs[D3DRS_ALPHATESTENABLE] )
		{
			state->alphaTest[0] = rs[D3DRS_ALPHAFUNC];
			state->alphaRef[0] = ( rs[D3DRS_ALPHAREF] & 0xFF ) / 255.0f;
		}
		// the view's height clip is the first one that's put on
		const uint32_t clips = rs[D3DRS_CLIPPLANEENABLE] & ( m_bWaterFromUnder ? 0xFE : 0xFF );
		state->clipMask[0] = clips;
		memcpy( state->clipPlanes, m_ClipPlanes, sizeof( state->clipPlanes ) );
		// in clip space how far a plane is from the eye is what's left of z and w, which is nothing any more at a million units
		if ( clips && m_bDepthRow && !( clips & ~m_nClipPlanesInView ) )
		{
			state->clipMask[1] = 1;
			for ( int k = 0; k < 8; k++ )
			{
				const float *view = m_ClipPlanesInView[k], x = view[0] / m_Projection[0], y = view[1] / m_Projection[1];
				const float plane[4] = { x, y, view[3], view[2] * m_flViewAhead + x * m_Projection[2] + y * m_Projection[3] };
				memcpy( state->clipPlanes[k], plane, sizeof( plane ) );
			}
		}
		if ( bReversed )
		{
			state->depth[0] = 1.0f;
			state->depth[1] = m_bDepthRow ? 1.0f : 0.0f;
			state->depth[2] = m_flDepthNearer;
			// the constant bias is the vertex shader's: Vulkan's steps get finer with a float's distance
			state->depth[3] = bCascade ? 0.0f : -DwordToFloat( rs[D3DRS_DEPTHBIAS] );
			memcpy( state->depthRow, m_DepthRow, sizeof( state->depthRow ) );
			BendForDraw( *state );
		}
		if ( changed( shaderState, cache.shaderState ) )
		{
			cache.shaderState = shaderState;
			cache.shaderStateSlice = Upload( sizeof( DxsoState_t ), uboAlign );
			memcpy( cache.shaderStateSlice.ptr, &shaderState, sizeof( shaderState ) );
		}
	}
	cache.bPlainState = bPlainState;
	m_bDrawStateSet = false;
	const UploadSlice_t &st = cache.shaderStateSlice;

	VkDescriptorBufferInfo bufs[3] = {
		{ m_VSConstSlice.buffer, m_VSConstSlice.offset, sizeof( VsConstBlock_t ) },
		{ m_PSConstSlice.buffer, m_PSConstSlice.offset, sizeof( PsConstBlock_t ) },
		{ st.buffer, st.offset, sizeof( DxsoState_t ) },
	};
	VkDescriptorImageInfo imgs[20], cascadeImgs[GMX_SUN_CASCADES], airImgs[2];
	VkWriteDescriptorSet writes[DXSO_BINDING_COUNT];
	uint32_t nWrites = 0;
	auto write = [&]( uint32_t binding, VkDescriptorType descriptorType ) -> VkWriteDescriptorSet & {
		VkWriteDescriptorSet &w = writes[nWrites++];
		w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		w.dstBinding = binding;
		w.descriptorCount = 1;
		w.descriptorType = descriptorType;
		cache.bindings |= 1u << binding;
		return w;
	};
	auto buffer = [&]( uint32_t binding, const VkDescriptorBufferInfo &info ) {
		VkDescriptorBufferInfo &has = cache.buffers[binding];
		if ( ( cache.bindings & ( 1u << binding ) ) && has.buffer == info.buffer && has.offset == info.offset )
			return;
		has = info;
		write( binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ).pBufferInfo = &has;
	};
	auto image = [&]( uint32_t binding, const VkDescriptorImageInfo &info ) {
		VkDescriptorImageInfo &has = cache.images[binding];
		if ( ( cache.bindings & ( 1u << binding ) ) && has.sampler == info.sampler && has.imageView == info.imageView )
			return;
		has = info;
		write( binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ).pImageInfo = &has;
	};
	for ( uint32_t i = 0; i < 3; i++ )
		buffer( i, bufs[i] );
	for ( uint32_t left = samplers; _BitScanForward( &i, left ); left &= left - 1 )
	{
		bool bShadow = i < 16 && ( psVar.depthSamplers & ( 1 << i ) );
		bool bSRGB = m_SamplerStates[i][D3DSAMP_SRGBTEXTURE] != 0;
		imgs[i].sampler = Sampler( i, bShadow, pBound[i]->GetType() == D3DRTYPE_CUBETEXTURE );
		imgs[i].imageView = pBound[i]->View( bSRGB );
		imgs[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		image( i < 16 ? DXSO_BINDING_PS_SAMPLERS + i : DXSO_BINDING_VS_SAMPLERS + ( i - 16 ), imgs[i] );
	}
	if ( bAll || m_bGmxSunSet )
	{
		GmxSun_t sun = m_GmxSun;
		sun.mode[2] = m_bGmxSunOnModel ? 1.0f : 0.0f;
		sun.mode[3] = (float)LeafCascades();
		if ( changed( sun, cache.sun ) )
		{
			cache.sun = sun;
			cache.sunSlice = Upload( sizeof( GmxSun_t ), uboAlign );
			memcpy( cache.sunSlice.ptr, &sun, sizeof( sun ) );
		}
		for ( int c = 0; c < GMX_SUN_CASCADES; c++ )
		{
			cascadeImgs[c] = { m_GmxCompareSampler, pCascades[c]->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
			image( DXSO_BINDING_GMX_SUN_CASCADES + c, cascadeImgs[c] );
		}
		m_bGmxSunSet = false;
	}
	buffer( DXSO_BINDING_GMX_SUN, { cache.sunSlice.buffer, cache.sunSlice.offset, sizeof( GmxSun_t ) } );
	if ( ( bAll || m_bGmxGroundSet ) && changed( m_GmxGround, cache.ground ) )
	{
		cache.ground = m_GmxGround;
		cache.groundSlice = Upload( sizeof( GmxGroundConstants ), uboAlign );
		memcpy( cache.groundSlice.ptr, &m_GmxGround, sizeof( m_GmxGround ) );
	}
	m_bGmxGroundSet = false;
	if ( psVar.glow )
	{
		if ( !cache.glowSlice.buffer || ( m_bGmxGlowSet && memcmp( &m_GmxGlow, &cache.glow, sizeof( m_GmxGlow ) ) ) )
		{
			cache.glow = m_GmxGlow;
			cache.glowSlice = Upload( sizeof( GmxGlowConstants ), uboAlign );
			memcpy( cache.glowSlice.ptr, &m_GmxGlow, sizeof( m_GmxGlow ) );
		}
		m_bGmxGlowSet = false;
		buffer( DXSO_BINDING_GMX_GROUND, { cache.glowSlice.buffer, cache.glowSlice.offset, sizeof( GmxGlowConstants ) } );
	}
	else
		buffer( DXSO_BINDING_GMX_GROUND, { cache.groundSlice.buffer, cache.groundSlice.offset, sizeof( GmxGroundConstants ) } );
	const uint32_t glowBinding = DXSO_BINDING_PS_SAMPLERS + GMX_GLOW_SAMPLER;
	// laid and filtered as the material's own texture is
	if ( psVar.glow == GMX_GLOW_MASK )
		image( glowBinding, { Sampler( 0, false, false ), m_pGmxGlowMask->View( true ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } );
	else if ( bGlows && !( cache.bindings & ( 1u << glowBinding ) ) )
		image( glowBinding, { m_GmxCompareSampler, DummyTexture( DXSO_SAMPLER_2D )->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } );
	for ( int i = 0; i < 2; i++ )
	{
		VkDescriptorImageInfo &air = airImgs[i];
		if ( psVar.air )
			air = { m_AirSampler, i ? m_pAirView->lefts.view : m_pAirView->lights.view, VK_IMAGE_LAYOUT_GENERAL };
		else if ( !( cache.bindings & ( 1u << ( DXSO_BINDING_GMX_AIR + i ) ) ) )
			air = { m_GmxCompareSampler, DummyTexture( DXSO_SAMPLER_VOLUME )->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		else
			continue;
		image( DXSO_BINDING_GMX_AIR + i, air );
	}
	if ( psVar.air )
		image( DXSO_BINDING_GMX_SKY, { m_AirSkySampler, ( m_pPixelShader->OwnAir() == 2 ? MirroredSky() : AirSky() ).view, VK_IMAGE_LAYOUT_GENERAL } );
	else if ( !( cache.bindings & ( 1u << DXSO_BINDING_GMX_SKY ) ) )
		image( DXSO_BINDING_GMX_SKY, { m_GmxCompareSampler, DummyTexture( DXSO_SAMPLER_2D )->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } );
	if ( nWrites )
		m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_PipelineLayout, 0, nWrites, writes );

	// vertex streams
	unsigned long s;
	for ( uint32_t left = bWorld ? bindingMask & ( 1u << DUMMY_STREAM ) : bindingMask; _BitScanForward( &s, left ); left &= left - 1 )
	{
		VkBuffer buf;
		VkDeviceSize off, stride;
		if ( s == DUMMY_STREAM )
		{
			buf = m_pDummyVertices->Buffer();
			off = 0;
			stride = 0;
			m_pDummyVertices->m_nLastUse = m_nSubmission;
		}
		else if ( s == 0 && m_bUPActive )
		{
			buf = m_UPSlice.buffer;
			off = m_UPSlice.offset;
			stride = m_nUPStride;
		}
		else
		{
			CVkBuffer *pVB = m_Streams[s].pBuffer;
			if ( !pVB )
			{
				pVB = m_pDummyVertices;
				off = 0;
				stride = 0;
			}
			else
			{
				off = m_Streams[s].offset;
				stride = m_Streams[s].stride;
			}
			buf = pVB->Buffer();
			pVB->m_nLastUse = m_nSubmission;
		}
		DrawCache_t::Stream_t &bound = cache.streams[s];
		if ( bound.buffer == buf && bound.offset == off && bound.stride == stride )
			continue;
		bound = { buf, off, stride };
		vkCmdBindVertexBuffers2( cmd, s, 1, &buf, &off, nullptr, &stride );
	}
	m_GpuCounts[0]++;
	return true;
}

//-----------------------------------------------------------------------------
// The draw calls
//-----------------------------------------------------------------------------
void CVkDevice::BindIndices( VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset, VkIndexType type )
{
	DrawCache_t::Stream_t &bound = m_pDrawCache->indices;
	if ( bound.buffer == buffer && bound.offset == offset && bound.stride == (VkDeviceSize)type )
		return;
	bound = { buffer, offset, (VkDeviceSize)type };
	vkCmdBindIndexBuffer( cmd, buffer, offset, type );
}

HRESULT CVkDevice::DrawPrimitive( D3DPRIMITIVETYPE type, UINT startVertex, UINT primCount )
{
	VK_LOCK();
	if ( !primCount || !PrepareDraw( type ) )
		return D3D_OK;
	vkCmdDraw( Cmd(), VertexCount( type, primCount ), 1, startVertex, 0 );
	m_nDrawsRecorded++;
	return D3D_OK;
}

HRESULT CVkDevice::DrawIndexedPrimitive( D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices, UINT startIndex, UINT primCount )
{
	VK_LOCK();
	if ( primCount && m_nPlantBatch >= 0 )
	{
		DrawPlants();
		return D3D_OK;
	}
	if ( primCount && m_nWorldDraws )
	{
		DrawWorld();
		return D3D_OK;
	}
	if ( !primCount || !m_pIndices || !PrepareDraw( type ) )
		return D3D_OK;
	VkCommandBuffer cmd = Cmd();
	BindIndices( cmd, m_pIndices->Buffer(), 0, m_pIndices->IndexFormat() == D3DFMT_INDEX32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
	m_pIndices->m_nLastUse = m_nSubmission;
	UINT instances = ( m_StreamFreq[0] & D3DSTREAMSOURCE_INDEXEDDATA ) ? ( m_StreamFreq[0] & 0x3fffffff ) : 1;
	vkCmdDrawIndexed( cmd, VertexCount( type, primCount ), instances ? instances : 1, startIndex, baseVertex, 0 );
	DrawRecorded();
	return D3D_OK;
}

HRESULT CVkDevice::DrawPrimitiveUP( D3DPRIMITIVETYPE type, UINT primCount, const void *pVertexData, UINT stride )
{
	VK_LOCK();
	UINT nVerts = VertexCount( type, primCount );
	if ( !nVerts )
		return D3D_OK;
	m_UPSlice = Upload( (VkDeviceSize)nVerts * stride, 16 );
	memcpy( m_UPSlice.ptr, pVertexData, (size_t)nVerts * stride );
	m_nUPStride = stride;
	m_bUPActive = true;
	if ( PrepareDraw( type ) )
	{
		vkCmdDraw( Cmd(), nVerts, 1, 0, 0 );
		m_nDrawsRecorded++;
	}
	m_bUPActive = false;

	// d3d9 unbinds stream 0 after an UP draw
	SetStreamSource( 0, nullptr, 0, 0 );
	return D3D_OK;
}

HRESULT CVkDevice::DrawIndexedPrimitiveUP( D3DPRIMITIVETYPE type, UINT minIndex, UINT numVertices, UINT primCount, const void *pIndexData, D3DFORMAT indexFormat, const void *pVertexData, UINT stride )
{
	VK_LOCK();
	UINT nIndices = VertexCount( type, primCount );
	if ( !nIndices )
		return D3D_OK;
	UINT indexSize = indexFormat == D3DFMT_INDEX32 ? 4 : 2;
	m_UPSlice = Upload( (VkDeviceSize)( minIndex + numVertices ) * stride, 16 );
	memcpy( m_UPSlice.ptr, pVertexData, (size_t)( minIndex + numVertices ) * stride );
	UploadSlice_t indices = Upload( (VkDeviceSize)nIndices * indexSize, 4 );
	memcpy( indices.ptr, pIndexData, (size_t)nIndices * indexSize );
	m_nUPStride = stride;
	m_bUPActive = true;
	if ( PrepareDraw( type ) )
	{
		VkCommandBuffer cmd = Cmd();
		BindIndices( cmd, indices.buffer, indices.offset, indexSize == 4 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
		vkCmdDrawIndexed( cmd, nIndices, 1, 0, 0, 0 );
		m_nDrawsRecorded++;
	}
	m_bUPActive = false;

	SetStreamSource( 0, nullptr, 0, 0 );
	SetIndices( nullptr );
	return D3D_OK;
}

void CVkDevice::SetDepthProjection( const float *pMatrix )
{
	VK_LOCK();
	// a perspective gives a point z = a * w + b, so reversed it's w - z = ( 1 - a ) * w - b, from w alone
	const float *z = pMatrix + 8, *w = pMatrix + 12;
	m_Projection[0] = pMatrix[0];
	m_Projection[1] = pMatrix[5];
	m_Projection[2] = -pMatrix[2] * w[2];
	m_Projection[3] = -pMatrix[6] * w[2];
	m_flViewAhead = w[2];
	m_bDepthRow = z[0] == 0.0f && z[1] == 0.0f && w[0] == 0.0f && w[1] == 0.0f && fabsf( w[2] ) == 1.0f && w[3] == 0.0f && z[3] < 0.0f;
	if ( !m_bDepthRow )
		return;
	float a = z[2] * w[2];
	m_DepthRow[0] = a;
	m_DepthRow[1] = z[3];
	m_DepthRow[2] = 1.0f - a;
	m_DepthRow[3] = -z[3];
}

void CVkDevice::SetAirView( const float *pMatrix )
{
	VK_LOCK();
	memcpy( m_ViewRow, pMatrix, sizeof( m_ViewRow ) );
	// a screen's own coordinates aren't in the world
	static const float none[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
	m_bViewRow = memcmp( m_ViewRow, none, sizeof( none ) ) != 0;
}

void CVkDevice::SetGmxSunOnModel( bool bOn )
{
	VK_LOCK();
	m_bGmxSunSet = m_bGmxSunSet || m_bGmxSunOnModel != bOn;
	m_bGmxSunOnModel = bOn;
}

bool CVkDevice::IsGmxSunLight( const float *pDirection ) const
{
	VK_LOCK();
	if ( m_GmxSun.mode[1] < 0.5f )
		return false;
	const float *pSun = m_GmxSun.engineSun;
	return pDirection[0] * pSun[0] + pDirection[1] * pSun[1] + pDirection[2] * pSun[2] > 0.9999f;
}

bool CVkDevice::IsGmxCascadeTarget() const
{
	VK_LOCK();
	if ( !m_bRenderingDepth )
		return false;
	if ( m_pLampDepth && m_pDepthStencil->Texture() == m_pLampDepth )
		return true;
	for ( CVkTexture *p : m_pGmxCascadeTargets )
	{
		if ( p && m_pDepthStencil->Texture() == p )
			return true;
	}
	return false;
}

bool CVkDevice::GmxSunForShaders( GmxSun_t &sun, int nFirstSampler )
{
	VK_LOCK();
	sun = m_GmxSun;
	sun.mode[3] = (float)LeafCascades();
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
	{
		const DWORD sampler = nFirstSampler + i;
		// read as depth: a translated shader's compiler doesn't keep a lookup's depth to compare with
		if ( sampler < 16 )
			m_nGmxRawCascades |= 1u << sampler;
		SetTexture( sampler, m_pGmxCascades[i] ? m_pGmxCascades[i] : m_pGmxNoCascade );
		SetSamplerState( sampler, D3DSAMP_MINFILTER, D3DTEXF_POINT );
		SetSamplerState( sampler, D3DSAMP_MAGFILTER, D3DTEXF_POINT );
		SetSamplerState( sampler, D3DSAMP_MIPFILTER, D3DTEXF_NONE );
		SetSamplerState( sampler, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP );
		SetSamplerState( sampler, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP );
		SetSamplerState( sampler, D3DSAMP_SRGBTEXTURE, FALSE );
	}
	return m_GmxSun.direction[3] > 0.5f;
}

void CVkDevice::SetGmxGround( const GmxGroundConstants *pGround )
{
	VK_LOCK();
	m_bGmxGroundSet = true;
	if ( pGround )
	{
		InitGroundNoise();
		m_GmxGround = *pGround;
		m_GmxGround.growthFade[2] = m_GroundNoise.view ? 1.0f : 0.0f;
	}
	else
		memset( &m_GmxGround, 0, sizeof( m_GmxGround ) );
}

void CVkDevice::SetGmxGlow( const GmxGlowConstants *pGlow, CVkTexture *pMask )
{
	VK_LOCK();
	// it has to be one that's read by its two coordinates
	if ( pMask && ( pMask->GetType() != D3DRTYPE_TEXTURE || pMask->IsHostOnly() ) )
		pGlow = nullptr;
	m_nGmxGlow = !pGlow ? 0 : pMask ? GMX_GLOW_MASK : GMX_GLOW_FAR;
	if ( !pGlow )
		return;
	m_bGmxGlowSet = true;
	m_GmxGlow = *pGlow;
	if ( pMask == m_pGmxGlowMask )
		return;
	if ( pMask )
		pMask->AddRef();
	if ( m_pGmxGlowMask )
		m_pGmxGlowMask->Release();
	m_pGmxGlowMask = pMask;
}

void CVkDevice::SetGmxSun( const GmxSun_t &sun, CVkTexture *const *ppCascades )
{
	VK_LOCK();
	m_bGmxSunSet = m_bDrawStateSet = true;
	m_GmxSun = sun;
	if ( ppCascades )
		FillLeaves();
	for ( int i = 0; i < GMX_SUN_CASCADES; i++ )
	{
		CVkTexture *pNew = ppCascades ? ppCascades[i] : nullptr;
		if ( pNew )
			pNew->AddRef();
		if ( m_pGmxCascades[i] )
			m_pGmxCascades[i]->Release();
		m_pGmxCascades[i] = pNew;
		if ( pNew && pNew != m_pGmxCascadeTargets[i] )
		{
			pNew->AddRef();
			if ( m_pGmxCascadeTargets[i] )
				m_pGmxCascadeTargets[i]->Release();
			m_pGmxCascadeTargets[i] = pNew;
		}
	}
	m_GmxSun.direction[3] = ppCascades ? 1.0f : 0.0f;
}
