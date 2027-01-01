// GMX's trees and bushes: each view's are picked, counted and placed on the gpu, then drawn a material at a time in place
// of a mesh of the material system's, as vkworld.cpp's world meshes are

#include "vkdevice.h"
#include <vk_mem_alloc.h>

#include "tier0/dbg.h"

#include "plants_comp.h"

#include "tier0/memdbgon.h"

struct PlantCell_t
{
	float corner[3];
	float step;
	uint64_t plants;
	uint32_t unused[2];
};

struct PlantChunk_t
{
	uint32_t cell, first, count, place;
};

struct PlantModel_t
{
	float middle, radius, height;
	uint32_t levels;
};

struct PlantPart_t
{
	uint32_t run, indexCount, firstIndex;
	int vertexOffset;
};

struct PlantView_t
{
	float clip[3][4];
	uint64_t cells, chunks, models, parts, counts, picks, commands, instances;
	float view[2];
	float nearRow[2];
	float levelPixels[4];
	float pixels;
	int hides;
	int pyramidLevels;
	uint32_t runCount;
	uint32_t partCount;
	uint32_t leastLevel;
	uint32_t unused[2];
};

struct PlantConstants_t
{
	uint64_t view;
	uint32_t pass;
	uint32_t unused;
};

static const uint32_t CHUNK = 64, LEVELS = 4;

bool CVkDevice::InitPlants()
{
	m_PlantPipeline = ComputePipeline( g_PlantsCS, sizeof( g_PlantsCS ), m_CullLayout );
	return m_PlantPipeline != VK_NULL_HANDLE;
}

void CVkDevice::SetPlantModels( const GmxPlantModel *pModels, int nModels, const GmxPlantPart *pParts, int nParts )
{
	VK_LOCK();
	m_PlantModels.CopyArray( pModels, nModels );
	m_PlantParts.CopyArray( pParts, nParts );
	m_nPlants = 0;
}

void CVkDevice::CullPlants( const GmxPlantCell *pCells, int nCells, const GmxPlantView &view )
{
	VK_LOCK();
	m_nPlants = 0;
	uint32_t nPlants = 0, nChunks = 0;
	for ( int i = 0; i < nCells; i++ )
	{
		nPlants += pCells[i].count;
		nChunks += ( pCells[i].count + CHUNK - 1 ) / CHUNK;
	}
	const uint32_t nRuns = m_PlantModels.Count() * LEVELS, nParts = m_PlantParts.Count();
	if ( !m_PlantPipeline || !nPlants || !nParts || nChunks > m_Props.limits.maxComputeWorkGroupCount[0] )
		return;

	auto aligned = []( VkDeviceSize n ) { return ( n + 255 ) & ~(VkDeviceSize)255; };
	const VkDeviceSize cellsAt = aligned( sizeof( PlantView_t ) ), chunksAt = cellsAt + aligned( nCells * sizeof( PlantCell_t ) ),
		modelsAt = chunksAt + aligned( nChunks * sizeof( PlantChunk_t ) ), partsAt = modelsAt + aligned( m_PlantModels.Count() * sizeof( PlantModel_t ) ),
		inputSize = partsAt + aligned( nParts * sizeof( PlantPart_t ) );
	const VkDeviceSize commandsAt = aligned( nRuns * 2 * sizeof( uint32_t ) ), picksAt = commandsAt + aligned( nParts * sizeof( VkDrawIndexedIndirectCommand ) ),
		instancesAt = picksAt + aligned( nPlants * sizeof( uint32_t ) ), outputSize = instancesAt + nPlants * 2 * sizeof( float ) * 4;	// some are in two
	if ( !GrowCullBuffer( m_PlantInput, inputSize ) || !GrowCullBuffer( m_PlantOutput, outputSize ) )
		return;

	UploadSlice_t slice = Upload( inputSize, 16 );
	unsigned char *pOut = (unsigned char *)slice.ptr;
	PlantView_t &v = *(PlantView_t *)pOut;
	v = {};
	memcpy( v.clip, view.toClip, sizeof( v.clip ) );
	const uint64_t in = m_PlantInput.address, out = m_PlantOutput.address;
	v.cells = in + cellsAt, v.chunks = in + chunksAt, v.models = in + modelsAt, v.parts = in + partsAt;
	v.counts = out, v.picks = out + picksAt, v.commands = out + commandsAt, v.instances = out + instancesAt;
	v.view[0] = (float)m_Viewport.Width;
	v.view[1] = (float)m_Viewport.Height;
	v.nearRow[0] = m_DepthRow[2];
	v.nearRow[1] = m_DepthRow[3];
	memcpy( v.levelPixels, view.levelPixels, sizeof( v.levelPixels ) );
	v.pixels = view.pixels * m_Viewport.Height;
	// the pyramid is of the view CullWorldAgain was for
	v.hides = view.hides && CullsWorld() && m_Pyramid && m_bPyramidKept;
	v.pyramidLevels = m_PyramidViews.Count();
	v.runCount = nRuns;
	v.partCount = nParts;
	v.leastLevel = view.leastLevel;
	PlantChunk_t *pChunk = (PlantChunk_t *)( pOut + chunksAt );
	uint32_t place = 0;
	for ( int i = 0; i < nCells; i++ )
	{
		const GmxPlantCell &cell = pCells[i];
		( (PlantCell_t *)( pOut + cellsAt ) )[i] = { { cell.corner[0], cell.corner[1], cell.corner[2] }, cell.step, cell.plants, {} };
		for ( uint32_t first = 0; first < cell.count; first += CHUNK, pChunk++ )
		{
			*pChunk = { (uint32_t)i, first, MIN( CHUNK, cell.count - first ), place };
			place += pChunk->count;
		}
	}
	for ( int i = 0; i < m_PlantModels.Count(); i++ )
		( (PlantModel_t *)( pOut + modelsAt ) )[i] = { m_PlantModels[i].middle, m_PlantModels[i].radius, m_PlantModels[i].height, (uint32_t)m_PlantModels[i].levels };
	for ( uint32_t i = 0; i < nParts; i++ )
	{
		const GmxPlantPart &part = m_PlantParts[i];
		( (PlantPart_t *)( pOut + partsAt ) )[i] = { part.model * LEVELS + part.level, part.indexCount, part.firstIndex, part.vertexOffset };
	}
	m_nPlantCommandsAt = commandsAt;
	m_nPlantInstancesAt = instancesAt;
	m_nPlants = nPlants;
	memcpy( m_PlantEye, view.eye, sizeof( m_PlantEye ) );

	EndRendering();
	VkCommandBuffer cmd = Cmd();
	FullBarrier();
	VkBufferCopy copy = { slice.offset, 0, inputSize };
	vkCmdCopyBuffer( cmd, slice.buffer, m_PlantInput.buffer, 1, &copy );
	vkCmdFillBuffer( cmd, m_PlantOutput.buffer, 0, commandsAt, 0 );
	FullBarrier();
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_PlantPipeline );
	PushPyramid( v.hides );
	for ( uint32_t nPass = 0; nPass < 3; nPass++ )
	{
		PlantConstants_t c = { in, nPass, 0 };
		vkCmdPushConstants( cmd, m_CullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( c ), &c );
		vkCmdDispatch( cmd, nPass == 1 ? 1 : nChunks, 1, 1 );
		FullBarrier();
	}
}

void CVkDevice::SetPlantDraws( int nBatch )
{
	VK_LOCK();
	m_nPlantBatch = nBatch;
}

// The base texture alone, for its alpha: ps_2_0, texld r0, t0, s0 and mov oC0, r0
static const DWORD s_AlphaOnly[] = { 0xFFFF0200, 0x0200001F, 0x80000000, 0xB0030000, 0x0200001F, 0x90000000, 0xA00F0800, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800,
	0x02000001, 0x800F0800, 0x80E40000, 0x0000FFFF };

// In place of the mesh the material system draws: its state and shaders, the batch's plants. Leaves cover each other many
// times over, so their depth goes in first, and only what's nearest is lit
void CVkDevice::DrawPlants()
{
	if ( !m_nPlants )
		return;
	// the sun's light goes through leaves, they have a map of their own
	const int nCascade = m_RenderStates[D3DRS_ALPHATESTENABLE] ? SunCascadeTarget() : -1;
	if ( nCascade >= 0 && nCascade < LEAF_LAYERS && m_GmxSun.mode[3] > 0.5f && m_pLeavesOf[nCascade] == m_pDepthStencil->Texture() )
	{
		DrawLeaves( nCascade );
		return;
	}
	if ( !m_pPlantAlphaShader && FAILED( CreatePixelShader( s_AlphaOnly, &m_pPlantAlphaShader ) ) )
		return;
	DWORD *rs = m_RenderStates;
	const DWORD colour = rs[D3DRS_COLORWRITEENABLE], func = rs[D3DRS_ZFUNC], write = rs[D3DRS_ZWRITEENABLE], alphaTest = rs[D3DRS_ALPHATESTENABLE];
	CVkShader *pLit = m_pPixelShader;
	const bool bFirst = write && rs[D3DRS_ZENABLE] != D3DZB_FALSE && !rs[D3DRS_ALPHABLENDENABLE];
	if ( bFirst )
	{
		rs[D3DRS_COLORWRITEENABLE] = 0;
		m_pPixelShader = m_pPlantAlphaShader;
		DrawPlantBatch();
		rs[D3DRS_COLORWRITEENABLE] = colour;
		m_pPixelShader = pLit;
	}
	// a cascade only has depth
	if ( !bFirst || !IsGmxCascadeTarget() )
	{
		if ( bFirst )
		{
			rs[D3DRS_ZFUNC] = D3DCMP_EQUAL;
			rs[D3DRS_ZWRITEENABLE] = FALSE;
			rs[D3DRS_ALPHATESTENABLE] = FALSE;
		}
		DrawPlantBatch();
		rs[D3DRS_ZFUNC] = func;
		rs[D3DRS_ZWRITEENABLE] = write;
		rs[D3DRS_ALPHATESTENABLE] = alphaTest;
	}
	m_bDrawStateSet = true;
	DrawRecorded();
}

void CVkDevice::DrawPlantBatch()
{
	m_bDrawStateSet = true;
	if ( !PrepareDraw( D3DPT_TRIANGLELIST ) )
		return;
	DrawPlantParts( Cmd() );
}

void CVkDevice::DrawPlantParts( VkCommandBuffer cmd )
{
	VkDeviceSize stride = sizeof( float ) * 4;
	vkCmdBindVertexBuffers2( cmd, WORLD_OFFSET_STREAM, 1, &m_PlantOutput.buffer, &m_nPlantInstancesAt, nullptr, &stride );
	for ( int i = 0; i < m_PlantParts.Count(); )
	{
		const GmxPlantPart &part = m_PlantParts[i];
		int n = i + 1;
		while ( n < m_PlantParts.Count() && m_PlantParts[n].batch == part.batch && m_PlantParts[n].block == part.block && m_PlantParts[n].wide == part.wide )
			n++;
		if ( part.batch == m_nPlantBatch )
		{
			VkDeviceSize zero = 0, vertex = sizeof( GmxWorldVertex );
			vkCmdBindVertexBuffers2( cmd, WORLD_STREAM, 1, &m_WorldBlocks[part.block].buffer, &zero, nullptr, &vertex );
			vkCmdBindIndexBuffer( cmd, m_WorldBlocks[part.block].buffer, 0, part.wide ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
			vkCmdDrawIndexedIndirect( cmd, m_PlantOutput.buffer, m_nPlantCommandsAt + i * sizeof( VkDrawIndexedIndirectCommand ), n - i, sizeof( VkDrawIndexedIndirectCommand ) );
		}
		i = n;
	}
}
