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
	if ( vkCreateQueryPool( m_Device, &ci, nullptr, &m_OcclusionPool ) != VK_SUCCESS )
		return false;

	m_bGpuTiming = m_bGpuFrameOpen = m_bGpuDoneNew = false;
	m_nGpuFrame = 0;
	m_nGpuDoneSubmission = 0;
	memset( m_GpuFrames, 0, sizeof( m_GpuFrames ) );
	memset( m_GpuCounts, 0, sizeof( m_GpuCounts ) );
	m_TimestampPool = VK_NULL_HANDLE;
	// no timing without timestamps on the graphics queue
	if ( m_Props.limits.timestampComputeAndGraphics )
	{
		VkQueryPoolCreateInfo ti = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
		ti.queryType = VK_QUERY_TYPE_TIMESTAMP;
		ti.queryCount = GPU_TIME_FRAMES * GPU_TIME_STAMPS;
		if ( vkCreateQueryPool( m_Device, &ti, nullptr, &m_TimestampPool ) != VK_SUCCESS )
			m_TimestampPool = VK_NULL_HANDLE;
	}
	return true;
}

void CVkDevice::ShutdownQueries()
{
	VK_LOCK();
	if ( m_OcclusionPool )
		vkDestroyQueryPool( m_Device, m_OcclusionPool, nullptr );
	m_OcclusionPool = VK_NULL_HANDLE;
	if ( m_TimestampPool )
		vkDestroyQueryPool( m_Device, m_TimestampPool, nullptr );
	m_TimestampPool = VK_NULL_HANDLE;
	m_bGpuTiming = m_bGpuFrameOpen = false;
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

//-----------------------------------------------------------------------------
// GMX's frame timing. A frame's stamps go from just after one present to just before the next, in its own stretch of
// the pool, reset from the host once the submission that last wrote it is done
//-----------------------------------------------------------------------------
void CVkDevice::GpuTiming( bool bOn )
{
	VK_LOCK();
	m_bGpuTiming = bOn && m_TimestampPool;
	if ( !m_bGpuTiming )
		m_bGpuFrameOpen = false;
}

void CVkDevice::GpuStamp( int part, bool end )
{
	VK_LOCK();
	if ( !m_bGpuFrameOpen )
		return;
	GpuTimeFrame_t &frame = m_GpuFrames[m_nGpuFrame];
	if ( frame.stamps >= GPU_TIME_STAMPS - 1 )		// the last is the frame's end
		return;
	vkCmdWriteTimestamp2( Cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_TimestampPool, m_nGpuFrame * GPU_TIME_STAMPS + frame.stamps );
	frame.part[frame.stamps] = (int8_t)part;
	frame.end[frame.stamps] = end;
	frame.stamps++;
}

void CVkDevice::GpuFrameStart()
{
	VK_LOCK();
	memset( m_GpuCounts, 0, sizeof( m_GpuCounts ) );
	m_bGpuFrameOpen = false;
	if ( !m_bGpuTiming )
		return;
	GpuFramesRead();
	int next = ( m_nGpuFrame + 1 ) % GPU_TIME_FRAMES;
	GpuTimeFrame_t &frame = m_GpuFrames[next];
	// still on the GPU, or not read yet: this frame goes untimed
	if ( frame.pending )
		return;
	m_nGpuFrame = next;
	vkResetQueryPool( m_Device, m_TimestampPool, next * GPU_TIME_STAMPS, GPU_TIME_STAMPS );
	frame.stamps = 0;
	m_bGpuFrameOpen = true;
	GpuStamp( -1, false );
}

void CVkDevice::GpuFrameEnd()
{
	VK_LOCK();
	if ( !m_bGpuFrameOpen )
		return;
	GpuTimeFrame_t &frame = m_GpuFrames[m_nGpuFrame];
	vkCmdWriteTimestamp2( Cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_TimestampPool, m_nGpuFrame * GPU_TIME_STAMPS + frame.stamps );
	frame.part[frame.stamps] = -1;
	frame.end[frame.stamps] = true;
	frame.stamps++;
	frame.submission = m_nSubmission;
	memcpy( frame.counts, m_GpuCounts, sizeof( frame.counts ) );
	frame.pending = true;
	m_bGpuFrameOpen = false;
}

void CVkDevice::GpuFramesRead()
{
	VK_LOCK();
	const double msPerTick = m_Props.limits.timestampPeriod / 1.0e6;
	for ( int f = 0; f < GPU_TIME_FRAMES; f++ )
	{
		GpuTimeFrame_t &frame = m_GpuFrames[f];
		if ( !frame.pending || !IsSubmissionDone( frame.submission ) )
			continue;
		frame.pending = false;
		uint64_t ticks[GPU_TIME_STAMPS];
		if ( vkGetQueryPoolResults( m_Device, m_TimestampPool, f * GPU_TIME_STAMPS, frame.stamps, sizeof( ticks ), ticks, sizeof( uint64_t ),
				 VK_QUERY_RESULT_64_BIT ) != VK_SUCCESS )
			continue;
		if ( frame.submission < m_nGpuDoneSubmission )
			continue;
		GmxGpuFrame done = {};
		uint64_t started[GMX_GPU_PARTS] = {};
		bool open[GMX_GPU_PARTS] = {};
		for ( uint32_t i = 0; i < frame.stamps; i++ )
		{
			int part = frame.part[i];
			if ( part < 0 )
			{
				if ( frame.end[i] )
					done.frame = (float)( ( ticks[i] - ticks[0] ) * msPerTick );
				continue;
			}
			if ( !frame.end[i] )
			{
				started[part] = ticks[i];
				open[part] = true;
			}
			else if ( open[part] )
			{
				done.parts[part] += (float)( ( ticks[i] - started[part] ) * msPerTick );
				open[part] = false;
			}
		}
		done.draws = frame.counts[0];
		done.scopes = frame.counts[1];
		done.transitions = frame.counts[2];
		done.submits = frame.counts[3];
		m_GpuDone = done;
		m_nGpuDoneSubmission = frame.submission;
		m_bGpuDoneNew = true;
	}
}

bool CVkDevice::GpuFrameDone( GmxGpuFrame &frame )
{
	VK_LOCK();
	GpuFramesRead();
	if ( !m_bGpuDoneNew )
		return false;
	frame = m_GpuDone;
	m_bGpuDoneNew = false;
	return true;
}
