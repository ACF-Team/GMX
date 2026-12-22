// GMX's world meshes: many in a few big buffers, drawn a material's at a time in place of a mesh of the material
// system's

#include "vkdevice.h"
#include <vk_mem_alloc.h>

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

// a material's draws are an indirect call for each block they're in, so there are few
static const VkDeviceSize WORLD_BLOCK = 128 << 20;

static_assert( sizeof( GmxWorldVertex ) == 28 && sizeof( GmxWorldBumpVertex ) == 36, "they're what PrepareDraw's attributes take them for" );

bool CVkDevice::MakeWorldMesh( const void *pVertices, int nVertices, bool bBump, const unsigned int *pIndices, int nIndices, const GmxWorldPiece *pPieces, int nPieces, GmxWorldMesh &mesh )
{
	mesh = {};
	if ( nVertices <= 0 || nIndices <= 0 )
		return false;
	mesh.wide = nVertices > 65536;
	mesh.bump = bBump;
	const VkDeviceSize indexSize = mesh.wide ? 4 : 2, stride = bBump ? sizeof( GmxWorldBumpVertex ) : sizeof( GmxWorldVertex );
	const VkDeviceSize vertexBytes = nVertices * stride, piecesAt = ( vertexBytes + nIndices * indexSize + 3 ) & ~(VkDeviceSize)3;
	const VkDeviceSize bytes = piecesAt + nPieces * sizeof( GmxWorldPiece );

	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	VmaAllocationCreateInfo ai = {};
	WorldStaging_t staging = {};
	int nStaging = -1;
	{
		VK_LOCK();
		for ( int i = 0; i < m_WorldStaging.Count(); i++ )
		{
			const WorldStaging_t &s = m_WorldStaging[i];
			// the smallest it fits
			if ( s.size >= bytes && s.lastUse <= m_nCompleted && ( nStaging < 0 || s.size < m_WorldStaging[nStaging].size ) )
				nStaging = i;
		}
		if ( nStaging >= 0 )
		{
			m_WorldStaging[nStaging].lastUse = ~0ull;
			staging = m_WorldStaging[nStaging];
		}
	}
	if ( nStaging < 0 )
	{
		staging.size = 1 << 20;
		while ( staging.size < bytes )
			staging.size *= 2;
		staging.lastUse = ~0ull;
		bi.size = staging.size;
		bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
		ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo info;
		if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &staging.buffer, &staging.alloc, &info ) != VK_SUCCESS )
			return false;
		staging.ptr = (unsigned char *)info.pMappedData;
		VK_LOCK();
		nStaging = m_WorldStaging.AddToTail( staging );
	}

	// filled outside the lock
	unsigned char *pOut = staging.ptr;
	memcpy( pOut, pVertices, (size_t)vertexBytes );
	pOut += vertexBytes;
	if ( mesh.wide )
		memcpy( pOut, pIndices, nIndices * sizeof( unsigned int ) );
	else
	{
		unsigned short *pShorts = (unsigned short *)pOut;
		for ( int i = 0; i < nIndices; i++ )
			pShorts[i] = (unsigned short)pIndices[i];
	}
	memcpy( staging.ptr + piecesAt, pPieces, nPieces * sizeof( GmxWorldPiece ) );
	vmaFlushAllocation( m_Allocator, staging.alloc, 0, bytes );

	VK_LOCK();
	// room to start on a whole vertex
	VmaVirtualAllocationCreateInfo vai = {};
	vai.size = bytes + stride;
	vai.alignment = 4;
	VmaVirtualAllocation place = VK_NULL_HANDLE;
	VkDeviceSize at = 0;
	int nBlock = -1, nFree = -1;
	for ( int i = 0; i < m_WorldBlocks.Count() && nBlock < 0; i++ )
	{
		if ( !m_WorldBlocks[i].buffer )
			nFree = i;
		else if ( vmaVirtualAllocate( m_WorldBlocks[i].space, &vai, &place, &at ) == VK_SUCCESS )
			nBlock = i;
	}
	if ( nBlock < 0 )
	{
		WorldBlock_t block = {};
		bi.size = MAX( WORLD_BLOCK, vai.size );
		bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		if ( m_bCullFeatures )
			bi.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
		VmaVirtualBlockCreateInfo vbi = {};
		vbi.size = bi.size;
		if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &block.buffer, &block.alloc, nullptr ) != VK_SUCCESS )
		{
			m_WorldStaging[nStaging].lastUse = 0;
			return false;
		}
		if ( m_bCullFeatures )
		{
			VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
			info.buffer = block.buffer;
			block.address = vkGetBufferDeviceAddress( m_Device, &info );
		}
		vmaCreateVirtualBlock( &vbi, &block.space );
		vmaVirtualAllocate( block.space, &vai, &place, &at );
		if ( nFree >= 0 )
		{
			m_WorldBlocks[nFree] = block;
			nBlock = nFree;
		}
		else
			nBlock = m_WorldBlocks.AddToTail( block );
	}
	const VkDeviceSize first = ( at + stride - 1 ) / stride;
	mesh.block = nBlock;
	mesh.place = (unsigned long long)place;
	mesh.vertexOffset = (int)first;
	// the indices follow, on a whole one of theirs
	mesh.firstIndex = (unsigned int)( ( first * stride + vertexBytes ) / indexSize );
	if ( nPieces && m_WorldBlocks[nBlock].address )
		mesh.pieces = m_WorldBlocks[nBlock].address + first * stride + piecesAt;

	if ( !m_UploadCmd )
		m_UploadCmd = NewCmd();
	VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
	b.srcStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT;
	b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &b;
	vkCmdPipelineBarrier2( m_UploadCmd, &dep );
	VkBufferCopy copy = { 0, first * stride, bytes };
	vkCmdCopyBuffer( m_UploadCmd, staging.buffer, m_WorldBlocks[nBlock].buffer, 1, &copy );
	m_WorldStaging[nStaging].lastUse = m_nSubmission;
	return true;
}

void CVkDevice::FreeWorldMesh( const GmxWorldMesh &mesh )
{
	VK_LOCK();
	if ( mesh.place )
		m_WorldGarbage.AddToTail( { m_nSubmission, mesh.block, (VmaVirtualAllocation)mesh.place } );
}

// Gives back the places no submission reads any more, and blocks with nothing left in them
void CVkDevice::RetireWorld( bool bAll )
{
	VK_LOCK();
	for ( int i = 0; i < m_WorldGarbage.Count(); )
	{
		const WorldGarbage_t g = m_WorldGarbage[i];
		if ( !bAll && g.n > m_nCompleted )
		{
			i++;
			continue;
		}
		m_WorldGarbage.FastRemove( i );
		WorldBlock_t &block = m_WorldBlocks[g.block];
		vmaVirtualFree( block.space, g.place );
		if ( !vmaIsVirtualBlockEmpty( block.space ) )
			continue;
		vmaDestroyVirtualBlock( block.space );
		vmaDestroyBuffer( m_Allocator, block.buffer, block.alloc );
		block = {};
	}
	if ( !bAll )
		return;
	for ( WorldBlock_t &block : m_WorldBlocks )
	{
		if ( !block.buffer )
			continue;
		vmaClearVirtualBlock( block.space );
		vmaDestroyVirtualBlock( block.space );
		vmaDestroyBuffer( m_Allocator, block.buffer, block.alloc );
	}
	m_WorldBlocks.RemoveAll();
	for ( WorldStaging_t &s : m_WorldStaging )
		vmaDestroyBuffer( m_Allocator, s.buffer, s.alloc );
	m_WorldStaging.RemoveAll();
}

void CVkDevice::SetWorldDraws( const GmxWorldDraw *pDraws, int nDraws )
{
	VK_LOCK();
	m_pWorldDraws = pDraws;
	m_nWorldDraws = pDraws ? nDraws : 0;
}

// In place of the mesh the material system draws: its state and shaders, these triangles
void CVkDevice::DrawWorld()
{
	if ( ( m_CullPass != CULL_NONE && m_CullPass != CULL_PLAIN ) && m_pWorldDraws >= m_pCullDraws && m_pWorldDraws < m_pCullDraws + m_nCullDraws )
	{
		DrawCulled( (int)( m_pWorldDraws - m_pCullDraws ), m_nWorldDraws );
		return;
	}
	if ( !PrepareDraw( D3DPT_TRIANGLELIST ) )
		return;
	VkCommandBuffer cmd = Cmd();
	UploadSlice_t offsets = Upload( m_nWorldDraws * sizeof( float ) * 3, 16 );
	float *pOut = (float *)offsets.ptr;
	for ( int i = 0; i < m_nWorldDraws; i++, pOut += 3 )
		memcpy( pOut, m_pWorldDraws[i].offset, sizeof( float ) * 3 );
	VkDeviceSize stride = sizeof( float ) * 3;
	vkCmdBindVertexBuffers2( cmd, WORLD_OFFSET_STREAM, 1, &offsets.buffer, &offsets.offset, nullptr, &stride );
	int nBlock = -1, nWide = -1, nBump = -1;
	for ( int i = 0; i < m_nWorldDraws; i++ )
	{
		const GmxWorldDraw &d = m_pWorldDraws[i];
		if ( d.block != nBlock || (int)d.bump != nBump )
		{
			VkDeviceSize zero = 0, vertex = d.bump ? sizeof( GmxWorldBumpVertex ) : sizeof( GmxWorldVertex );
			vkCmdBindVertexBuffers2( cmd, WORLD_STREAM, 1, &m_WorldBlocks[d.block].buffer, &zero, nullptr, &vertex );
		}
		if ( d.block != nBlock || (int)d.wide != nWide )
			vkCmdBindIndexBuffer( cmd, m_WorldBlocks[d.block].buffer, 0, d.wide ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
		nBlock = d.block;
		nWide = d.wide;
		nBump = d.bump;
		vkCmdDrawIndexed( cmd, d.indexCount, 1, d.firstIndex, d.vertexOffset, i );
	}
	m_nDrawsRecorded += m_nWorldDraws / 2;
	DrawRecorded();
}
