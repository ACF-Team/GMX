// Occlusion queries. Slots come from one pool and get reset from the host, a slot is only
// handed out again once the submission that last wrote it is done.

#include "vkdevice.h"

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

static const uint32_t OCCLUSION_SLOTS = 4096;

bool CVkDevice::InitQueries()
{
	VK_LOCK();
	m_pActiveOcclusion = nullptr;
	m_nNextQuerySlot = 0;
	VkQueryPoolCreateInfo ci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
	ci.queryType = VK_QUERY_TYPE_OCCLUSION;
	ci.queryCount = OCCLUSION_SLOTS;
	return vkCreateQueryPool( m_Device, &ci, nullptr, &m_OcclusionPool ) == VK_SUCCESS;
}

void CVkDevice::ShutdownQueries()
{
	VK_LOCK();
	if ( m_OcclusionPool )
		vkDestroyQueryPool( m_Device, m_OcclusionPool, nullptr );
	m_OcclusionPool = VK_NULL_HANDLE;
	m_FreeQuerySlots.RemoveAll();
}

void CVkDevice::BeginOcclusion( CVkQuery *pQuery )
{
	VK_LOCK();
	// Vulkan has one occlusion query running at a time
	if ( m_pActiveOcclusion && m_pActiveOcclusion != pQuery )
		EndOcclusion( m_pActiveOcclusion );
	m_pActiveOcclusion = pQuery;
	if ( m_bRendering )
		OpenOcclusionSlot( pQuery );
}

void CVkDevice::EndOcclusion( CVkQuery *pQuery )
{
	VK_LOCK();
	if ( pQuery->m_bSlotOpen )
		CloseOcclusionSlot( pQuery );
	if ( m_pActiveOcclusion == pQuery )
		m_pActiveOcclusion = nullptr;
}

void CVkDevice::OpenOcclusionSlot( CVkQuery *pQuery )
{
	VK_LOCK();
	uint32_t slot = UINT32_MAX;
	for ( int i = 0; i < m_FreeQuerySlots.Count(); i++ )
	{
		if ( IsSubmissionDone( m_FreeQuerySlots[i].lastUse ) )
		{
			slot = m_FreeQuerySlots[i].slot;
			m_FreeQuerySlots.FastRemove( i );
			break;
		}
	}
	if ( slot == UINT32_MAX )
	{
		if ( m_nNextQuerySlot >= OCCLUSION_SLOTS )
		{
			VK_TODO();	// out of slots, this scope goes uncounted
			return;
		}
		slot = m_nNextQuerySlot++;
	}
	vkResetQueryPool( m_Device, m_OcclusionPool, slot, 1 );
	vkCmdBeginQuery( Cmd(), m_OcclusionPool, slot, m_bPreciseOcclusion ? VK_QUERY_CONTROL_PRECISE_BIT : 0 );
	pQuery->m_Slots.AddToTail( slot );
	pQuery->m_bSlotOpen = true;
}

void CVkDevice::CloseOcclusionSlot( CVkQuery *pQuery )
{
	VK_LOCK();
	vkCmdEndQuery( Cmd(), m_OcclusionPool, pQuery->m_Slots.Tail() );
	pQuery->m_bSlotOpen = false;
}

void CVkDevice::ReleaseOcclusionSlots( CVkQuery *pQuery )
{
	VK_LOCK();
	for ( uint32_t slot : pQuery->m_Slots )
		m_FreeQuerySlots.AddToTail( { slot, m_nSubmission } );
	pQuery->m_Slots.RemoveAll();
}

bool CVkDevice::OcclusionResult( CVkQuery *pQuery, uint64_t *pSamples )
{
	VK_LOCK();
	uint64_t total = 0;
	for ( uint32_t slot : pQuery->m_Slots )
	{
		uint64_t n = 0;
		if ( vkGetQueryPoolResults( m_Device, m_OcclusionPool, slot, 1, sizeof( n ), &n, sizeof( n ), VK_QUERY_RESULT_64_BIT ) != VK_SUCCESS )
			return false;
		total += n;
	}
	*pSamples = total;
	return true;
}
