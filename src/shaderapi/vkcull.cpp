// Leaves out the pieces of GMX's world meshes hidden behind the rest, all on the gpu: what was seen the last time is
// drawn, the farthest depth of that is kept in a pyramid, and what's left is drawn where its box isn't behind it

#include "vkdevice.h"
#include <vk_mem_alloc.h>

#include "tier0/dbg.h"
#include "tier1/convar.h"

#include "cull_comp.h"
#include "cull_water_comp.h"
#include "pyramid_comp.h"
#include "pyramid_samples_comp.h"

#include "tier0/memdbgon.h"

static ConVar gmx_occlusion( "gmx_occlusion", "1", 0, "Leave out what's hidden behind the rest of a GMX map's roads and buildings" );

static_assert( sizeof( GmxWorldPiece ) == 32, "cull.comp's Piece" );

struct CullDraw_t
{
	float offset[3];
	uint32_t firstIndex;
	uint64_t pieces;
	int vertexOffset;
	uint32_t group;
};

struct CullChunk_t
{
	uint32_t draw, first, count, base;
};

struct CullConstants_t
{
	float clip[3][4];
	uint64_t chunks, draws, counts, commands;
	float view[2];
	float nearRow[2];
	int again;				// or how many draws of water
	int levels;
};

struct PyramidConstants_t
{
	int corner[2];
	int size[2];
	int samples;
};

static const uint32_t CHUNK = 64;

void CVkDevice::FullBarrier()
{
	VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
	b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &b;
	vkCmdPipelineBarrier2( Cmd(), &dep );
}

VkPipeline CVkDevice::ComputePipeline( const uint32_t *pCode, size_t size, VkPipelineLayout layout )
{
	VkShaderModuleCreateInfo mci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	mci.codeSize = size;
	mci.pCode = pCode;
	VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
	ci.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
	ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	ci.stage.pName = "main";
	ci.layout = layout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	if ( vkCreateShaderModule( m_Device, &mci, nullptr, &ci.stage.module ) != VK_SUCCESS )
		return VK_NULL_HANDLE;
	if ( vkCreateComputePipelines( m_Device, m_PipelineCache, 1, &ci, nullptr, &pipeline ) != VK_SUCCESS )
		pipeline = VK_NULL_HANDLE;
	vkDestroyShaderModule( m_Device, ci.stage.module, nullptr );
	return pipeline;
}

void CVkDevice::InitCull()
{
	if ( !m_bCullFeatures )
		return;
	VkDescriptorSetLayoutBinding b[2] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT },
		{ 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT },
	};
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = ARRAYSIZE( b );
	lci.pBindings = b;
	VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( CullConstants_t ) };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.maxLod = VK_LOD_CLAMP_NONE;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_CullSetLayout ) != VK_SUCCESS )
		return;
	pci.pSetLayouts = &m_CullSetLayout;
	if ( vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_CullLayout ) != VK_SUCCESS || vkCreateSampler( m_Device, &sci, nullptr, &m_CullSampler ) != VK_SUCCESS )
		return;
	m_CullPipelines[0] = ComputePipeline( g_CullCS, sizeof( g_CullCS ), m_CullLayout );
	m_CullPipelines[1] = ComputePipeline( g_PyramidCS, sizeof( g_PyramidCS ), m_CullLayout );
	m_CullPipelines[2] = ComputePipeline( g_PyramidSamplesCS, sizeof( g_PyramidSamplesCS ), m_CullLayout );
	m_CullPipelines[3] = ComputePipeline( g_CullWaterCS, sizeof( g_CullWaterCS ), m_CullLayout );
	m_bCullReady = m_CullPipelines[0] && m_CullPipelines[1] && m_CullPipelines[2] && m_CullPipelines[3] && InitPlants();
	if ( !m_bCullReady )
		Warning( "vk13: no compute pipelines, nothing hidden is left out\n" );
}

void CVkDevice::FreePyramid()
{
	for ( VkImageView view : m_PyramidViews )
		DestroyLater( view );
	m_PyramidViews.RemoveAll();
	if ( m_PyramidView )
		DestroyLater( m_PyramidView );
	if ( m_Pyramid )
		DestroyLater( m_Pyramid, m_PyramidAlloc );
	m_PyramidView = VK_NULL_HANDLE;
	m_Pyramid = VK_NULL_HANDLE;
	m_PyramidSize = {};
}

void CVkDevice::ShutdownCull()
{
	FreePyramid();
	for ( CullBuffer_t *p : { &m_CullInput, &m_CullOutput, &m_CullWater, &m_PlantInput, &m_PlantOutput } )
	{
		if ( p->buffer )
			DestroyLater( p->buffer, p->alloc );
		*p = {};
	}
	for ( VkPipeline &p : m_CullPipelines )
	{
		vkDestroyPipeline( m_Device, p, nullptr );
		p = VK_NULL_HANDLE;
	}
	if ( m_pPlantAlphaShader )
		m_pPlantAlphaShader->Release();
	m_pPlantAlphaShader = nullptr;
	vkDestroyPipeline( m_Device, m_PlantPipeline, nullptr );
	m_PlantPipeline = VK_NULL_HANDLE;
	vkDestroySampler( m_Device, m_CullSampler, nullptr );
	vkDestroyPipelineLayout( m_Device, m_CullLayout, nullptr );
	vkDestroyDescriptorSetLayout( m_Device, m_CullSetLayout, nullptr );
	m_CullSampler = VK_NULL_HANDLE;
	m_CullLayout = VK_NULL_HANDLE;
	m_CullSetLayout = VK_NULL_HANDLE;
	m_bCullReady = false;
}

bool CVkDevice::CullsWorld() const
{
	return m_bCullReady && gmx_occlusion.GetBool();
}

bool CVkDevice::GrowCullBuffer( CullBuffer_t &buf, VkDeviceSize size )
{
	if ( buf.size >= size )
		return true;
	if ( buf.buffer )
		DestroyLater( buf.buffer, buf.alloc );
	buf = {};
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = MAX( size + size / 2, (VkDeviceSize)( 1 << 20 ) );
	bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
		VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buf.buffer, &buf.alloc, nullptr ) != VK_SUCCESS )
	{
		buf = {};
		return false;
	}
	buf.size = bi.size;
	VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
	info.buffer = buf.buffer;
	buf.address = vkGetBufferDeviceAddress( m_Device, &info );
	return true;
}

void CVkDevice::PushPyramid( bool bRead )
{
	VkDescriptorImageInfo image = { m_CullSampler, m_PyramidView, VK_IMAGE_LAYOUT_GENERAL };
	// the shaders name it even where they don't read it
	if ( !bRead )
		image = { m_CullSampler, m_pDummyTextures[DXSO_SAMPLER_2D]->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
	w.descriptorCount = 1;
	w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	w.pImageInfo = &image;
	m_pfnPushDescriptorSet( Cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, m_CullLayout, 0, 1, &w );
}

void CVkDevice::DispatchCull( bool bAgain )
{
	CullConstants_t c = {};
	memcpy( c.clip, m_CullClip, sizeof( c.clip ) );
	c.chunks = m_CullInput.address + m_nCullChunksAt;
	c.draws = m_CullInput.address;
	c.counts = m_CullOutput.address + ( bAgain ? m_nCullCountsSize : 0 );
	c.commands = m_CullOutput.address + CullCommandsAt( bAgain );
	c.view[0] = (float)m_Viewport.Width;
	c.view[1] = (float)m_Viewport.Height;
	c.nearRow[0] = m_DepthRow[2];
	c.nearRow[1] = m_DepthRow[3];
	c.again = bAgain;
	c.levels = m_PyramidViews.Count();
	VkCommandBuffer cmd = Cmd();
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CullPipelines[0] );
	PushPyramid( bAgain );
	vkCmdPushConstants( cmd, m_CullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( c ), &c );
	vkCmdDispatch( cmd, m_nCullChunks, 1, 1 );
	FullBarrier();
}

void CVkDevice::CullWorld( const GmxWorldDraw *pDraws, int nDraws, const float *pToClip, bool bBent )
{
	VK_LOCK();
	m_pCullDraws = nullptr;
	m_CullPass = CULL_NONE;
	if ( !pToClip )
		return;
	m_pCullDraws = pDraws;
	m_nCullDraws = nDraws;
	m_bPyramidKept = false;
	m_CullPass = CULL_PLAIN;
	// what hides what goes by where it is, not where it's bent to
	if ( !CullsWorld() || bBent || !m_pDepthStencil || !m_pDepthStencil->Texture()->Info()->reversed )
		return;

	// draws that can be one indirect call are a group
	m_CullGroups.RemoveAll();
	m_CullGroupOf.SetCount( nDraws );
	uint32_t nPieces = 0, nChunks = 0;
	for ( int i = 0; i < nDraws; i++ )
	{
		const GmxWorldDraw &d = pDraws[i];
		if ( !d.pieces )
			return;
		const GmxWorldDraw &last = pDraws[i ? i - 1 : 0];
		if ( !i || d.batch != last.batch || d.block != last.block || d.wide != last.wide || d.bump != last.bump )
			m_CullGroups.AddToTail( { i, nPieces, 0 } );
		m_CullGroupOf[i] = m_CullGroups.Count() - 1;
		m_CullGroups.Tail().commands += d.pieceCount;
		nPieces += d.pieceCount;
		nChunks += ( d.pieceCount + CHUNK - 1 ) / CHUNK;
	}
	if ( nChunks > m_Props.limits.maxComputeWorkGroupCount[0] )
		return;
	memcpy( m_CullClip, pToClip, sizeof( m_CullClip ) );
	m_nCullChunks = nChunks;
	// what's drawn without them hides plants and water all the same
	if ( !nChunks )
	{
		m_CullPass = CULL_FIRST;
		return;
	}

	m_nCullChunksAt = ( nDraws * sizeof( CullDraw_t ) + 255 ) & ~(VkDeviceSize)255;
	m_nCullCountsSize = ( m_CullGroups.Count() * sizeof( uint32_t ) + 255 ) & ~(VkDeviceSize)255;
	m_nCullPieces = nPieces;
	const VkDeviceSize inputSize = m_nCullChunksAt + nChunks * sizeof( CullChunk_t );
	if ( !GrowCullBuffer( m_CullInput, inputSize ) || !GrowCullBuffer( m_CullOutput, CullCommandsAt( true ) + nPieces * sizeof( VkDrawIndexedIndirectCommand ) ) )
		return;

	UploadSlice_t slice = Upload( inputSize, 16 );
	CullDraw_t *pOut = (CullDraw_t *)slice.ptr;
	CullChunk_t *pChunk = (CullChunk_t *)( (unsigned char *)slice.ptr + m_nCullChunksAt );
	for ( int i = 0; i < nDraws; i++ )
	{
		const GmxWorldDraw &d = pDraws[i];
		const uint32_t group = m_CullGroupOf[i];
		pOut[i] = { { d.offset[0], d.offset[1], d.offset[2] }, d.firstIndex, d.pieces, d.vertexOffset, group };
		for ( uint32_t first = 0; first < d.pieceCount; first += CHUNK )
			*pChunk++ = { (uint32_t)i, first, MIN( CHUNK, d.pieceCount - first ), m_CullGroups[group].base };
	}

	EndRendering();
	GpuPassStart( "culled" );
	VkCommandBuffer cmd = Cmd();
	FullBarrier();
	VkBufferCopy copy = { slice.offset, 0, inputSize };
	vkCmdCopyBuffer( cmd, slice.buffer, m_CullInput.buffer, 1, &copy );
	vkCmdFillBuffer( cmd, m_CullOutput.buffer, 0, m_nCullCountsSize * 2, 0 );
	FullBarrier();
	m_CullPass = CULL_FIRST;
	DispatchCull( false );
}

// The farthest depth in the view, each level half the one before
void CVkDevice::BuildPyramid()
{
	CVkTexture *pDepth = m_pDepthStencil->Texture();
	uint32_t w = 1, h = 1;
	while ( w * 2 < m_Viewport.Width )
		w *= 2;
	while ( h * 2 < m_Viewport.Height )
		h *= 2;
	VkCommandBuffer cmd = Cmd();
	if ( m_PyramidSize.width != w || m_PyramidSize.height != h )
	{
		FreePyramid();
		uint32_t levels = 1;
		while ( ( MAX( w, h ) >> levels ) > 0 )
			levels++;
		VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
		ci.imageType = VK_IMAGE_TYPE_2D;
		ci.format = VK_FORMAT_R32_SFLOAT;
		ci.extent = { w, h, 1 };
		ci.mipLevels = levels;
		ci.arrayLayers = 1;
		ci.samples = VK_SAMPLE_COUNT_1_BIT;
		ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		VmaAllocationCreateInfo ai = {};
		ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if ( vmaCreateImage( m_Allocator, &ci, &ai, &m_Pyramid, &m_PyramidAlloc, nullptr ) != VK_SUCCESS )
		{
			m_Pyramid = VK_NULL_HANDLE;
			return;
		}
		m_PyramidSize = { w, h };
		VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
		vci.image = m_Pyramid;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = ci.format;
		vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 };
		vkCreateImageView( m_Device, &vci, nullptr, &m_PyramidView );
		vci.subresourceRange.levelCount = 1;
		for ( uint32_t l = 0; l < levels; l++ )
		{
			vci.subresourceRange.baseMipLevel = l;
			VkImageView view = VK_NULL_HANDLE;
			vkCreateImageView( m_Device, &vci, nullptr, &view );
			m_PyramidViews.AddToTail( view );
		}
		VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
		b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = m_Pyramid;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 };
		VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
		dep.imageMemoryBarrierCount = 1;
		dep.pImageMemoryBarriers = &b;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	Transition( pDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	const bool bSamples = pDepth->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES;
	PyramidConstants_t c = { { (int)m_Viewport.X, (int)m_Viewport.Y }, { (int)m_Viewport.Width, (int)m_Viewport.Height }, bSamples ? (int)pDepth->m_MultiSample : 1 };
	for ( int l = 0; l < m_PyramidViews.Count(); l++ )
	{
		if ( l < 2 )
			vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CullPipelines[l == 0 && bSamples ? 2 : 1] );
		VkDescriptorImageInfo from = { m_CullSampler, l ? m_PyramidViews[l - 1] : pDepth->View( false ), l ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		VkDescriptorImageInfo to = { VK_NULL_HANDLE, m_PyramidViews[l], VK_IMAGE_LAYOUT_GENERAL };
		VkWriteDescriptorSet writes[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
		writes[0].descriptorCount = writes[1].descriptorCount = 1;
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[0].pImageInfo = &from;
		writes[1].dstBinding = 1;
		writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		writes[1].pImageInfo = &to;
		m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CullLayout, 0, 2, writes );
		vkCmdPushConstants( cmd, m_CullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( c ), &c );
		const int lw = MAX( 1, (int)w >> l ), lh = MAX( 1, (int)h >> l );
		vkCmdDispatch( cmd, ( lw + 7 ) / 8, ( lh + 7 ) / 8, 1 );
		FullBarrier();
		c = { { 0, 0 }, { lw, lh }, 1 };
	}
}

void CVkDevice::CullWorldAgain()
{
	VK_LOCK();
	if ( m_CullPass == CULL_PLAIN )
		m_CullPass = CULL_DONE;
	if ( m_CullPass != CULL_FIRST )
		return;
	m_CullPass = CULL_AGAIN;
	EndRendering();
	GpuPassEnd();
	GpuPassStart( "what hides" );
	BuildPyramid();
	GpuPassEnd();
	GpuPassStart( "culled again" );
	m_bPyramidKept = m_Pyramid != VK_NULL_HANDLE;
	if ( m_Pyramid && m_nCullChunks )
		DispatchCull( true );
	else
		m_CullPass = CULL_DONE;
}

// The commands for what's seen of water into m_CullWater, a run's one after the other, and how many of each run there are. False when
// nobody knows what hides in a view with those rows
bool CVkDevice::CullWater( const WaterCullDraw_t *pDraws, uint32_t nDraws, uint32_t nRuns, const float ( &clip )[3][4] )
{
	if ( !CullsWorld() || !m_Pyramid || !m_bPyramidKept )
		return false;
	for ( int i = 0; i < 12; i++ )
	{
		if ( fabsf( clip[i / 4][i % 4] - m_CullClip[i / 4][i % 4] ) > 0.001f )
			return false;
	}
	auto aligned = []( VkDeviceSize n ) { return ( n + 255 ) & ~(VkDeviceSize)255; };
	const VkDeviceSize drawsSize = nDraws * sizeof( WaterCullDraw_t ), bitsSize = ( nDraws + 31 ) / 32 * sizeof( uint32_t );
	m_nCullWaterCountsAt = aligned( nDraws * sizeof( VkDrawIndexedIndirectCommand ) );
	const VkDeviceSize bitsAt = m_nCullWaterCountsAt + aligned( nRuns * sizeof( uint32_t ) ), drawsAt = bitsAt + aligned( bitsSize );
	if ( !GrowCullBuffer( m_CullWater, drawsAt + drawsSize ) )
		return false;
	const UploadSlice_t slice = Upload( drawsSize, 16 );
	memcpy( slice.ptr, pDraws, drawsSize );
	CullConstants_t c = {};
	memcpy( c.clip, m_CullClip, sizeof( c.clip ) );
	c.chunks = m_CullWater.address + bitsAt;
	c.draws = m_CullWater.address + drawsAt;
	c.counts = m_CullWater.address + m_nCullWaterCountsAt;
	c.commands = m_CullWater.address;
	c.view[0] = (float)m_Viewport.Width;
	c.view[1] = (float)m_Viewport.Height;
	c.nearRow[0] = m_DepthRow[2];
	c.nearRow[1] = m_DepthRow[3];
	c.again = nDraws;
	c.levels = m_PyramidViews.Count();
	VkCommandBuffer cmd = Cmd();
	FullBarrier();
	const VkBufferCopy copy = { slice.offset, drawsAt, drawsSize };
	vkCmdCopyBuffer( cmd, slice.buffer, m_CullWater.buffer, 1, &copy );
	vkCmdFillBuffer( cmd, m_CullWater.buffer, bitsAt, bitsSize, 0 );
	FullBarrier();
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_CullPipelines[3] );
	PushPyramid( true );
	for ( int nPass = 0; nPass < 2; nPass++ )
	{
		vkCmdPushConstants( cmd, m_CullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( c ), &c );
		vkCmdDispatch( cmd, ( nDraws + CHUNK - 1 ) / CHUNK, 1, 1 );
		FullBarrier();
		c.levels = 0;
	}
	return true;
}

// The commands for a run of the draws CullWorld was given
void CVkDevice::DrawCulled( int first, int count )
{
	if ( m_CullPass == CULL_DONE || !PrepareDraw( D3DPT_TRIANGLELIST ) )
		return;
	const bool bAgain = m_CullPass == CULL_AGAIN;
	VkCommandBuffer cmd = Cmd();
	VkDeviceSize zero = 0, stride = sizeof( CullDraw_t );
	vkCmdBindVertexBuffers2( cmd, WORLD_OFFSET_STREAM, 1, &m_CullInput.buffer, &zero, nullptr, &stride );
	int nGroups = 0;
	for ( int g = m_CullGroupOf[first]; g < m_CullGroups.Count() && m_CullGroups[g].draw < first + count; g++, nGroups++ )
	{
		const CullGroup_t &group = m_CullGroups[g];
		const GmxWorldDraw &d = m_pCullDraws[group.draw];
		VkDeviceSize vertex = d.bump ? sizeof( GmxWorldBumpVertex ) : sizeof( GmxWorldVertex );
		vkCmdBindVertexBuffers2( cmd, WORLD_STREAM, 1, &m_WorldBlocks[d.block].buffer, &zero, nullptr, &vertex );
		vkCmdBindIndexBuffer( cmd, m_WorldBlocks[d.block].buffer, 0, d.wide ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
		vkCmdDrawIndexedIndirectCount( cmd, m_CullOutput.buffer, CullCommandsAt( bAgain ) + group.base * sizeof( VkDrawIndexedIndirectCommand ),
			m_CullOutput.buffer, ( bAgain ? m_nCullCountsSize : 0 ) + g * sizeof( uint32_t ), group.commands, sizeof( VkDrawIndexedIndirectCommand ) );
	}
	m_nDrawsRecorded += nGroups;
	DrawRecorded();
}
