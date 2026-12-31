// A lost device: the driver crashed or was updated, or the card went away. d3d9 has a game release what it made and call
// Reset, Vulkan wants everything made again on another VkDevice. The CVkDevice stays, and so do the resources somebody
// still holds, with new memory

#include "vkdevice.h"

#include <new>

#include "vk_mem_alloc.h"

#include "tier0/dbg.h"

VkResult CVkDevice::Said( VkResult res )
{
	if ( res == VK_ERROR_DEVICE_LOST )
		Lose();
	return res;
}

void CVkDevice::Lose()
{
	VK_LOCK();
	if ( m_bLost )
		return;
	VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	for ( VkCommandBuffer cmd : m_LostCmds )
	{
		if ( cmd )
			vkBeginCommandBuffer( cmd, &bi );
	}
	m_bLost = true;
	Warning( "vk13: lost the device\n" );
}

void CVkDevice::Remake( D3DPRESENT_PARAMETERS *pParams )
{
	static double s_flFirst = 0.0;
	static int s_nLost = 0;
	const double flStarted = Plat_FloatTime();
	if ( !s_nLost || flStarted - s_flFirst > 60.0 )
	{
		s_flFirst = flStarted;
		s_nLost = 0;
	}
	if ( ++s_nLost > 5 )
		Error( "The graphics driver keeps crashing.\n" );

	std::unique_lock filling( g_VkFilling );
	VK_LOCK();
	CVkAdapters *pAdapters = m_pAdapters;
	UINT nAdapter = m_nAdapter;
	const HWND hWnd = m_Window.hWnd;
	// submissions go on counting, what waits for an old one doesn't have to
	const uint64_t nSubmission = m_nSubmission + 1;
	const int nBlocks = m_WorldBlocks.Count();
	const bool bGammaIdentity = m_bGammaIdentity;
	std::vector<float> ramp( &m_GammaRamp[0][0], &m_GammaRamp[0][0] + sizeof( m_GammaRamp ) / sizeof( float ) );
	Shutdown();
	CUtlVector<CVkTexture *> textures;
	CUtlVector<CVkBuffer *> buffers;
	CUtlVector<CVkShader *> shaders;
	CUtlVector<CVkQuery *> queries;
	textures.Swap( m_Textures );
	buffers.Swap( m_Buffers );
	shaders.Swap( m_Shaders );
	queries.Swap( m_Queries );

	for ( int nTry = 0;; nTry++ )
	{
		this->~CVkDevice();
		::new ( this ) CVkDevice;
		m_nSubmission = nSubmission;
		m_nCompleted = nSubmission - 1;
		m_nFirstBlock = nBlocks;
		for ( int i = 0; i < nBlocks; i++ )
			m_WorldBlocks.AddToTail( WorldBlock_t{} );
		if ( nAdapter < pAdapters->GetAdapterCount() && Init( pAdapters, nAdapter, hWnd, pParams ) && !m_bLost )
			break;
		Shutdown();
		if ( nTry == 40 )
			Error( "The graphics driver crashed and didn't come back.\n" );
		// it can take the driver seconds, and one that was updated needs a new instance
		Sleep( 250 );
		pAdapters->Shutdown();
		pAdapters->Init();
		if ( nAdapter >= pAdapters->GetAdapterCount() )
			nAdapter = 0;
	}

	memcpy( m_GammaRamp, ramp.data(), sizeof( m_GammaRamp ) );
	m_bGammaIdentity = bGammaIdentity;
	for ( CVkShader *p : shaders )
		p->m_nMade = m_Shaders.AddToTail( p );
	for ( CVkQuery *p : queries )
		p->m_nMade = m_Queries.AddToTail( p );
	int nTextures = 0;
	for ( CVkTexture *p : textures )
	{
		p->m_nMade = m_Textures.AddToTail( p );
		nTextures += p->m_Pool != D3DPOOL_SYSTEMMEM && p->m_Pool != D3DPOOL_SCRATCH;
		p->Restore();
	}
	for ( CVkBuffer *p : buffers )
	{
		p->m_nMade = m_Buffers.AddToTail( p );
		p->Restore();
	}
	Warning( "vk13: made another device in %.1f seconds, %d textures and %d buffers were still held\n", Plat_FloatTime() - flStarted, nTextures, buffers.Count() );
}

//-----------------------------------------------------------------------------
// Resources
//-----------------------------------------------------------------------------
void CVkTexture::Drop()
{
	const VkDevice device = m_pDevice->Device();
	for ( VkImageView &v : m_View )
	{
		if ( v )
			vkDestroyImageView( device, v, nullptr );
		v = VK_NULL_HANDLE;
	}
	for ( VkImageView v : m_AttachmentViews )
	{
		if ( v )
			vkDestroyImageView( device, v, nullptr );
	}
	m_AttachmentViews.RemoveAll();
	if ( m_Image )
		vmaDestroyImage( m_pDevice->Allocator(), m_Image, m_Allocation );
	m_Image = VK_NULL_HANDLE;
	m_Allocation = nullptr;
	m_Layout = VK_IMAGE_LAYOUT_UNDEFINED;
	if ( m_nHost < 0 )
		return;
	CUtlVector<CVkTexture *> &hosts = m_pDevice->m_Hosts;
	hosts.Tail()->m_nHost = m_nHost;
	hosts.FastRemove( m_nHost );
	m_nHost = -1;
}

// Its picture is gone, but for the levels the CPU has
void CVkTexture::Restore()
{
	if ( m_Pool == D3DPOOL_SYSTEMMEM || m_Pool == D3DPOOL_SCRATCH || m_bUnused || !Allocate() || !m_Image || !m_Host.Count() )
		return;
	m_nHost = m_pDevice->m_Hosts.AddToTail( this );
	for ( UINT layer = 0; layer < Layers(); layer++ )
	{
		for ( UINT level = 0; level < m_nLevels; level++ )
		{
			if ( !( m_HostStale[layer] & ( 1u << level ) ) )
				m_pDevice->UploadToTexture( this, layer, level, { 0, 0, Width( level ), Height( level ), 0, Depth( level ) } );
		}
	}
}

void CVkBuffer::Drop()
{
	if ( m_Buffer )
		vmaDestroyBuffer( m_pDevice->Allocator(), m_Buffer, m_Allocation );
	m_Buffer = VK_NULL_HANDLE;
	m_Allocation = nullptr;
	m_pMapped = nullptr;
	m_nLastUse = 0;
	if ( m_nShadow < 0 )
		return;
	CUtlVector<CVkBuffer *> &shadows = m_pDevice->m_Shadows;
	shadows.Tail()->m_nShadow = m_nShadow;
	shadows.FastRemove( m_nShadow );
	m_nShadow = -1;
}

// All zeros without a shadow, which draws nothing
void CVkBuffer::Restore()
{
	if ( m_pShadow )
		m_nShadow = m_pDevice->m_Shadows.AddToTail( this );
	if ( !Allocate() )
		return;
	if ( m_bStatic )
		m_pDevice->UploadToBuffer( this, 0, m_nSize );
	else if ( m_pShadow )
		memcpy( m_pMapped, m_pShadow, m_nSize );
	else
		memset( m_pMapped, 0, m_nSize );
	if ( !m_nLocks || !m_bStatic )
		FreeShadow();
}

void CVkShader::Drop()
{
	for ( const Variant_t &v : m_Variants )
	{
		if ( v.module )
			vkDestroyShaderModule( m_pDevice->Device(), v.module, nullptr );
		if ( v.whole )
			vkDestroyShaderModule( m_pDevice->Device(), v.whole, nullptr );
	}
	m_Variants.RemoveAll();
	m_pModuleOf = nullptr;
	m_Module = VK_NULL_HANDLE;
}

void CVkQuery::Drop()
{
	m_Slots.RemoveAll();
	m_bSlotOpen = m_bBegun = false;
}
