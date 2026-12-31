#include "vkdevice.h"

#include <string.h>
#include "vk_mem_alloc.h"
#include "vkshaderc.h"
#include "vkcache.h"
#include "spirvkills.h"

#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/strtools.h"
#include <stdio.h>

#include "tier0/memdbgon.h"

CVkMutex g_VkMutex;

ULONG CVkResource::AddRef()
{
	VK_LOCK();
	return ++m_nRef;
}

ULONG CVkResource::Release()
{
	VK_LOCK();
	ULONG n = --m_nRef;
	if ( !n )
		delete this;
	return n;
}

//-----------------------------------------------------------------------------
// Textures
//-----------------------------------------------------------------------------
CVkTexture::CVkTexture( CVkDevice *pDevice ) : m_pDevice( pDevice )
{
	m_nMade = pDevice->m_Textures.AddToTail( this );
	m_Layout = VK_IMAGE_LAYOUT_UNDEFINED;
	m_Type = D3DRTYPE_TEXTURE;
	m_Format = D3DFMT_UNKNOWN;
	m_pInfo = nullptr;
	m_Pool = D3DPOOL_DEFAULT;
	m_Usage = 0;
	m_nWidth = m_nHeight = m_nDepth = m_nLevels = 1;
	m_MultiSample = D3DMULTISAMPLE_NONE;
	m_bAutoGen = false;
	m_bUnused = m_bCleared = false;
	m_ClearedTo = {};
	m_pExternalHost = nullptr;
	memset( m_HostStale, 0, sizeof( m_HostStale ) );
	m_nHost = -1;
	m_nHostLocks = 0;
	m_flHostUse = 0.0;
	m_Image = VK_NULL_HANDLE;
	m_Allocation = nullptr;
	m_View[0] = m_View[1] = VK_NULL_HANDLE;
	memset( m_LockedMask, 0, sizeof( m_LockedMask ) );
	memset( m_LockFlags, 0, sizeof( m_LockFlags ) );
	memset( m_LockRegion, 0, sizeof( m_LockRegion ) );
}

CVkTexture::~CVkTexture()
{
	CVkDevice::Forget( m_pDevice, &CVkDevice::m_Textures, this );
	FreeHost();
	for ( CVkSurface *p : m_Surfaces )
		delete p;
	for ( VkImageView v : m_View )
	{
		if ( v )
			m_pDevice->DestroyLater( v );
	}
	for ( VkImageView v : m_AttachmentViews )
	{
		if ( v )
			m_pDevice->DestroyLater( v );
	}
	if ( m_Image )
		m_pDevice->DestroyLater( m_Image, m_Allocation );
}

bool CVkTexture::Need()
{
	if ( !m_bUnused )
		return m_Image != VK_NULL_HANDLE;
	VK_LOCK();
	if ( m_bUnused )
	{
		if ( !Allocate() )
			m_pDevice->Lose();
		m_bUnused = false;
	}
	return m_Image != VK_NULL_HANDLE;
}

bool CVkTexture::Allocate()
{
	VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = m_Type == D3DRTYPE_VOLUMETEXTURE ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	ci.format = m_pInfo->format;
	ci.extent = { m_nWidth, m_nHeight, m_nDepth };
	ci.mipLevels = m_nLevels;
	ci.arrayLayers = Layers();
	ci.samples = m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES ? (VkSampleCountFlagBits)m_MultiSample : VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if ( ci.samples == VK_SAMPLE_COUNT_1_BIT || m_pInfo->reversed )
		ci.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
	if ( m_Usage & D3DUSAGE_RENDERTARGET )
		ci.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	if ( m_Usage & D3DUSAGE_DEPTHSTENCIL )
		ci.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	if ( m_Type == D3DRTYPE_CUBETEXTURE )
		ci.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	VkFormat viewFormats[2] = { m_pInfo->format, m_pInfo->srgb };
	VkImageFormatListCreateInfo list = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO };
	if ( m_pInfo->srgb != VK_FORMAT_UNDEFINED )
	{
		ci.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
		list.viewFormatCount = 2;
		list.pViewFormats = viewFormats;
		ci.pNext = &list;
	}
	ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( m_Usage & ( D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL ) )
		ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
	VkResult res = vmaCreateImage( m_pDevice->Allocator(), &ci, &ai, &m_Image, &m_Allocation, nullptr );
	if ( res != VK_SUCCESS && m_pDevice->FreeGarbage() )
		res = vmaCreateImage( m_pDevice->Allocator(), &ci, &ai, &m_Image, &m_Allocation, nullptr );
	if ( res == VK_SUCCESS )
		return true;
	m_Image = VK_NULL_HANDLE;
	m_Allocation = nullptr;
	// Restore makes a lost device's
	return m_pDevice->IsLost();
}

UINT CVkTexture::Width( UINT level ) const
{
	VK_LOCK();
	return MAX( 1u, m_nWidth >> level );
}

UINT CVkTexture::Height( UINT level ) const
{
	VK_LOCK();
	return MAX( 1u, m_nHeight >> level );
}

UINT CVkTexture::Depth( UINT level ) const
{
	VK_LOCK();
	return MAX( 1u, m_nDepth >> level );
}

VkImageAspectFlags CVkTexture::Aspect() const
{
	VK_LOCK();
	if ( !m_pInfo->depth )
		return VK_IMAGE_ASPECT_COLOR_BIT;
	return VK_IMAGE_ASPECT_DEPTH_BIT | ( m_pInfo->stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0 );
}

size_t CVkTexture::LevelSize( UINT level, UINT *pPitch, UINT *pSlicePitch ) const
{
	VK_LOCK();
	UINT bs = m_pInfo->blockSize;
	UINT bw = ( Width( level ) + bs - 1 ) / bs;
	UINT bh = ( Height( level ) + bs - 1 ) / bs;
	UINT pitch = bw * m_pInfo->bytesPerBlock;
	if ( pPitch )
		*pPitch = pitch;
	if ( pSlicePitch )
		*pSlicePitch = pitch * bh;
	return (size_t)pitch * bh * Depth( level );
}

unsigned char *CVkTexture::HostLevel( UINT layer, UINT level, UINT *pPitch, UINT *pSlicePitch )
{
	VK_LOCK();
	if ( m_pExternalHost )
	{
		LevelSize( level, pPitch, pSlicePitch );
		return m_pExternalHost;
	}
	m_flHostUse = Plat_FloatTime();
	if ( !m_Host.Count() )
	{
		if ( !IsHostOnly() )
			m_nHost = m_pDevice->m_Hosts.AddToTail( this );
		size_t total = 0;
		m_HostOffsets.SetCount( Layers() * m_nLevels );
		for ( UINT l = 0; l < Layers(); l++ )
		{
			for ( UINT m = 0; m < m_nLevels; m++ )
			{
				m_HostOffsets[l * m_nLevels + m] = total;
				total += ( LevelSize( m, nullptr, nullptr ) + 15 ) & ~(size_t)15;
			}
		}
		m_Host.SetCount( (int)total );
		memset( m_Host.Base(), 0, total );
	}
	LevelSize( level, pPitch, pSlicePitch );
	return m_Host.Base() + m_HostOffsets[layer * m_nLevels + level];
}

void CVkTexture::FreeHost()
{
	m_Host.Purge();
	memset( m_HostStale, 0xff, sizeof( m_HostStale ) );
	if ( m_nHost < 0 )
		return;
	CUtlVector<CVkTexture *> &hosts = m_pDevice->m_Hosts;
	hosts.Tail()->m_nHost = m_nHost;
	hosts.FastRemove( m_nHost );
	m_nHost = -1;
}

HRESULT CVkTexture::GetLevelDesc( UINT level, D3DSURFACE_DESC *pDesc )
{
	VK_LOCK();
	if ( level >= m_nLevels )
		return D3DERR_INVALIDCALL;
	pDesc->Format = m_Format;
	pDesc->Type = D3DRTYPE_SURFACE;
	pDesc->Usage = m_Usage;
	pDesc->Pool = m_Pool;
	pDesc->MultiSampleType = m_MultiSample;
	pDesc->MultiSampleQuality = 0;
	pDesc->Width = Width( level );
	pDesc->Height = Height( level );
	return D3D_OK;
}

HRESULT CVkTexture::GetLevelDesc( UINT level, D3DVOLUME_DESC *pDesc )
{
	VK_LOCK();
	if ( level >= m_nLevels )
		return D3DERR_INVALIDCALL;
	pDesc->Format = m_Format;
	pDesc->Type = D3DRTYPE_VOLUME;
	pDesc->Usage = m_Usage;
	pDesc->Pool = m_Pool;
	pDesc->Width = Width( level );
	pDesc->Height = Height( level );
	pDesc->Depth = Depth( level );
	return D3D_OK;
}

DWORD CVkTexture::GetLevelCount() const
{
	VK_LOCK();
	// autogen textures look single level to the app
	return m_bAutoGen ? 1 : m_nLevels;
}

CVkSurface *CVkTexture::Surface( UINT layer, UINT level )
{
	VK_LOCK();
	if ( !m_Surfaces.Count() )
	{
		m_Surfaces.SetCount( Layers() * m_nLevels );
		for ( CVkSurface *&p : m_Surfaces )
			p = nullptr;
	}
	CVkSurface *&p = m_Surfaces[layer * m_nLevels + level];
	if ( !p )
		p = new CVkSurface( this, layer, level );
	return p;
}

HRESULT CVkTexture::GetSurfaceLevel( UINT level, CVkSurface **ppSurface )
{
	VK_LOCK();
	if ( level >= m_nLevels || m_Type != D3DRTYPE_TEXTURE )
		return D3DERR_INVALIDCALL;
	*ppSurface = Surface( 0, level );
	AddRef();
	return D3D_OK;
}

HRESULT CVkTexture::GetCubeMapSurface( D3DCUBEMAP_FACES face, UINT level, CVkSurface **ppSurface )
{
	VK_LOCK();
	if ( level >= m_nLevels || m_Type != D3DRTYPE_CUBETEXTURE || (UINT)face >= 6 )
		return D3DERR_INVALIDCALL;
	*ppSurface = Surface( (UINT)face, level );
	AddRef();
	return D3D_OK;
}

HRESULT CVkTexture::Lock( UINT layer, UINT level, const RECT *pRect, const D3DBOX *pBox, DWORD flags, void **ppBits, INT *pPitch, INT *pSlicePitch )
{
	VK_LOCK();
	if ( level >= m_nLevels || layer >= Layers() )
		return D3DERR_INVALIDCALL;
	if ( m_LockedMask[layer] & ( 1u << level ) )
		return D3DERR_INVALIDCALL;

	// some lock only a part, or read what's there
	m_nHostLocks++;
	if ( !IsHostOnly() && ( m_HostStale[layer] & ( 1u << level ) ) )
	{
		m_HostStale[layer] &= ~( 1u << level );
		if ( !( flags & D3DLOCK_DISCARD ) )
			m_pDevice->ReadBack( this, layer, level, this, layer, level );
	}
	UINT pitch, slice;
	unsigned char *p = HostLevel( layer, level, &pitch, &slice );

	D3DBOX &box = m_LockRegion[layer][level];
	box.Left = box.Top = box.Front = 0;
	box.Right = Width( level );
	box.Bottom = Height( level );
	box.Back = Depth( level );
	if ( pRect )
	{
		box.Left = pRect->left;
		box.Top = pRect->top;
		box.Right = pRect->right;
		box.Bottom = pRect->bottom;
	}
	if ( pBox )
		box = *pBox;

	UINT bs = m_pInfo->blockSize;
	p += (size_t)box.Front * slice + (size_t)( box.Top / bs ) * pitch + (size_t)( box.Left / bs ) * m_pInfo->bytesPerBlock;

	m_LockedMask[layer] |= 1u << level;
	m_LockFlags[layer][level] = flags;
	*ppBits = p;
	*pPitch = (INT)pitch;
	if ( pSlicePitch )
		*pSlicePitch = (INT)slice;
	return D3D_OK;
}

HRESULT CVkTexture::Unlock( UINT layer, UINT level )
{
	VK_LOCK();
	if ( level >= m_nLevels || layer >= Layers() || !( m_LockedMask[layer] & ( 1u << level ) ) )
		return D3DERR_INVALIDCALL;
	m_LockedMask[layer] &= ~( 1u << level );
	if ( !IsHostOnly() && !( m_LockFlags[layer][level] & D3DLOCK_READONLY ) )
		m_pDevice->UploadToTexture( this, layer, level, m_LockRegion[layer][level] );
	return D3D_OK;
}

HRESULT CVkTexture::LockRect( UINT level, D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags )
{
	VK_LOCK();
	return Lock( 0, level, pRect, nullptr, flags, &pLocked->pBits, &pLocked->Pitch, nullptr );
}

HRESULT CVkTexture::UnlockRect( UINT level )
{
	VK_LOCK();
	return Unlock( 0, level );
}

HRESULT CVkTexture::LockRect( D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags )
{
	VK_LOCK();
	return Lock( (UINT)face, level, pRect, nullptr, flags, &pLocked->pBits, &pLocked->Pitch, nullptr );
}

HRESULT CVkTexture::UnlockRect( D3DCUBEMAP_FACES face, UINT level )
{
	VK_LOCK();
	return Unlock( (UINT)face, level );
}

HRESULT CVkTexture::LockBox( UINT level, D3DLOCKED_BOX *pLocked, const D3DBOX *pBox, DWORD flags )
{
	VK_LOCK();
	return Lock( 0, level, nullptr, pBox, flags, &pLocked->pBits, &pLocked->RowPitch, &pLocked->SlicePitch );
}

HRESULT CVkTexture::UnlockBox( UINT level )
{
	VK_LOCK();
	return Unlock( 0, level );
}

VkImageView CVkTexture::MakeView( bool bSRGB )
{
	VK_LOCK();
	if ( bSRGB && m_pInfo->srgb == VK_FORMAT_UNDEFINED )
		bSRGB = false;
	VkImageView &view = m_View[bSRGB];
	if ( view || !Need() )
		return view;

	VkImageViewCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	ci.image = m_Image;
	ci.viewType = m_Type == D3DRTYPE_CUBETEXTURE ? VK_IMAGE_VIEW_TYPE_CUBE : m_Type == D3DRTYPE_VOLUMETEXTURE ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
	ci.format = bSRGB ? m_pInfo->srgb : m_pInfo->format;
	ci.components = m_pInfo->swizzle;
	// samplers read depth, never stencil
	ci.subresourceRange.aspectMask = m_pInfo->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	ci.subresourceRange.levelCount = m_nLevels;
	ci.subresourceRange.layerCount = Layers();
	vkCreateImageView( m_pDevice->Device(), &ci, nullptr, &view );
	return view;
}

VkImageView CVkTexture::AttachmentView( UINT layer, UINT level, bool bSRGB )
{
	VK_LOCK();
	if ( bSRGB && m_pInfo->srgb == VK_FORMAT_UNDEFINED )
		bSRGB = false;
	if ( !m_AttachmentViews.Count() )
	{
		m_AttachmentViews.SetCount( Layers() * m_nLevels * 2 );
		for ( VkImageView &v : m_AttachmentViews )
			v = VK_NULL_HANDLE;
	}
	VkImageView &view = m_AttachmentViews[( layer * m_nLevels + level ) * 2 + bSRGB];
	if ( view || !Need() )
		return view;

	VkImageViewCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	ci.image = m_Image;
	ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ci.format = bSRGB ? m_pInfo->srgb : m_pInfo->format;
	ci.subresourceRange.aspectMask = Aspect();
	ci.subresourceRange.baseMipLevel = level;
	ci.subresourceRange.levelCount = 1;
	ci.subresourceRange.baseArrayLayer = layer;
	ci.subresourceRange.layerCount = 1;
	vkCreateImageView( m_pDevice->Device(), &ci, nullptr, &view );
	return view;
}

void CVkTexture::GenerateMipSubLevels()
{
	VK_LOCK();
	m_pDevice->GenerateMips( this );
}

//-----------------------------------------------------------------------------
// Surfaces
//-----------------------------------------------------------------------------
CVkSurface::CVkSurface( CVkTexture *pTexture, UINT layer, UINT level ) : m_pTexture( pTexture ), m_nLayer( layer ), m_nLevel( level )
{
}

HRESULT CVkSurface::GetDesc( D3DSURFACE_DESC *pDesc )
{
	VK_LOCK();
	return m_pTexture->GetLevelDesc( m_nLevel, pDesc );
}

HRESULT CVkSurface::LockRect( D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags )
{
	VK_LOCK();
	return m_pTexture->Lock( m_nLayer, m_nLevel, pRect, nullptr, flags, &pLocked->pBits, &pLocked->Pitch, nullptr );
}

HRESULT CVkSurface::UnlockRect()
{
	VK_LOCK();
	return m_pTexture->Unlock( m_nLayer, m_nLevel );
}


//-----------------------------------------------------------------------------
// Buffers
//-----------------------------------------------------------------------------
CVkBuffer::CVkBuffer( CVkDevice *pDevice ) : m_pDevice( pDevice )
{
	m_nMade = pDevice->m_Buffers.AddToTail( this );
	m_bIndex = false;
	m_Format = D3DFMT_UNKNOWN;
	m_Usage = m_FVF = 0;
	m_Pool = D3DPOOL_DEFAULT;
	m_nSize = 0;
	m_Buffer = VK_NULL_HANDLE;
	m_Allocation = nullptr;
	m_pMapped = nullptr;
	m_nLastUse = 0;
	m_nLocks = 0;
	m_bStatic = false;
	m_pShadow = nullptr;
	m_flShadowUse = 0.0;
	m_nShadow = -1;
	m_nDirtyFrom = m_nDirtyTo = 0;
}

CVkBuffer::~CVkBuffer()
{
	VK_LOCK();
	CVkDevice::Forget( m_pDevice, &CVkDevice::m_Buffers, this );
	if ( m_Buffer )
		m_pDevice->DestroyLater( m_Buffer, m_Allocation );
	FreeShadow();
}

bool CVkBuffer::MakeShadow( bool bRead )
{
	m_flShadowUse = Plat_FloatTime();
	if ( m_pShadow )
		return true;
	m_pShadow = (unsigned char *)calloc( m_nSize, 1 );
	if ( !m_pShadow )
		return false;
	m_nShadow = m_pDevice->m_Shadows.AddToTail( this );
	if ( bRead )
		m_pDevice->ReadBuffer( this, m_pShadow );
	return true;
}

void CVkBuffer::FreeShadow()
{
	free( m_pShadow );
	m_pShadow = nullptr;
	if ( m_nShadow < 0 )
		return;
	CUtlVector<CVkBuffer *> &shadows = m_pDevice->m_Shadows;
	shadows.Tail()->m_nShadow = m_nShadow;
	shadows.FastRemove( m_nShadow );
	m_nShadow = -1;
}

bool CVkBuffer::Allocate()
{
	VK_LOCK();
	m_bStatic = !( m_Usage & D3DUSAGE_DYNAMIC );
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = m_nSize;
	bi.usage = ( m_bIndex ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT ) | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo ai = {};
	VmaAllocationInfo info;
	// a lost device's is only a shadow until Restore
	auto lost = [&] {
		m_bStatic = true;
		return m_pDevice->IsLost() && MakeShadow( false );
	};
	if ( m_pDevice->IsLost() )
		return lost();
	if ( m_bStatic )
	{
		// the small heap the CPU can map would fill and spill to system memory, read across PCIe by every draw
		ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		VkResult res = vmaCreateBuffer( m_pDevice->Allocator(), &bi, &ai, &m_Buffer, &m_Allocation, &info );
		if ( res != VK_SUCCESS && m_pDevice->FreeGarbage() )
			res = vmaCreateBuffer( m_pDevice->Allocator(), &bi, &ai, &m_Buffer, &m_Allocation, &info );
		return res == VK_SUCCESS ? MakeShadow( false ) : lost();
	}
	ai.usage = VMA_MEMORY_USAGE_AUTO;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkResult res = vmaCreateBuffer( m_pDevice->Allocator(), &bi, &ai, &m_Buffer, &m_Allocation, &info );
	if ( res != VK_SUCCESS && m_pDevice->FreeGarbage() )
		res = vmaCreateBuffer( m_pDevice->Allocator(), &bi, &ai, &m_Buffer, &m_Allocation, &info );
	if ( res != VK_SUCCESS )
		return lost();
	m_pMapped = (unsigned char *)info.pMappedData;
	return m_pMapped != nullptr;
}

HRESULT CVkBuffer::Lock( UINT offset, UINT size, void **ppData, DWORD flags )
{
	VK_LOCK();
	if ( !size )
		size = m_nSize - offset;
	if ( offset + size > m_nSize )
		return D3DERR_INVALIDCALL;

	if ( m_bStatic )
	{
		// the upload goes in order with the drawing, nothing to wait for
		if ( !MakeShadow( !( flags & D3DLOCK_DISCARD ) ) )
			return D3DERR_OUTOFVIDEOMEMORY;
		if ( !( flags & D3DLOCK_READONLY ) )
		{
			if ( m_nDirtyFrom == m_nDirtyTo )
			{
				m_nDirtyFrom = offset;
				m_nDirtyTo = offset + size;
			}
			else
			{
				m_nDirtyFrom = MIN( m_nDirtyFrom, offset );
				m_nDirtyTo = MAX( m_nDirtyTo, offset + size );
			}
		}
		m_nLocks++;
		*ppData = m_pShadow + offset;
		return D3D_OK;
	}

	if ( m_nLastUse && !m_pDevice->IsSubmissionDone( m_nLastUse ) && !( flags & D3DLOCK_NOOVERWRITE ) )
	{
		if ( flags & D3DLOCK_DISCARD )
		{
			// the gpu keeps the old memory, we get a fresh one like d3d9's discard
			CUtlVector<CVkDevice::Spare_t> &spares = m_pDevice->m_Spares;
			spares.AddToTail( { m_nLastUse, Plat_FloatTime(), m_nSize, m_bIndex, m_Buffer, m_Allocation, m_pMapped } );
			m_Buffer = VK_NULL_HANDLE;
			for ( int i = 0; i < spares.Count() && !m_Buffer; i++ )
			{
				const CVkDevice::Spare_t s = spares[i];
				if ( s.nSize != m_nSize || s.bIndex != m_bIndex || !m_pDevice->IsSubmissionDone( s.lastUse ) )
					continue;
				m_Buffer = s.buffer;
				m_Allocation = s.alloc;
				m_pMapped = s.ptr;
				spares.FastRemove( i );
			}
			if ( !m_Buffer && !Allocate() )
				return D3DERR_OUTOFVIDEOMEMORY;
			m_nLastUse = 0;
			if ( m_bStatic )
			{
				m_nLocks++;
				*ppData = m_pShadow + offset;
				return D3D_OK;
			}
		}
		else
		{
			m_pDevice->WaitSubmission( m_nLastUse );
		}
	}

	m_nLocks++;
	*ppData = m_pMapped + offset;
	return D3D_OK;
}

HRESULT CVkBuffer::Unlock()
{
	VK_LOCK();
	if ( !m_nLocks )
		return D3DERR_INVALIDCALL;
	m_nLocks--;
	m_flShadowUse = Plat_FloatTime();
	if ( m_bStatic && !m_nLocks && m_nDirtyTo > m_nDirtyFrom )
	{
		m_pDevice->UploadToBuffer( this, m_nDirtyFrom, m_nDirtyTo - m_nDirtyFrom );
		// written whole, there's likely no more to come
		if ( m_nDirtyFrom == 0 && m_nDirtyTo == m_nSize )
			FreeShadow();
		m_nDirtyFrom = m_nDirtyTo = 0;
	}
	return D3D_OK;
}

HRESULT CVkBuffer::GetDesc( D3DVERTEXBUFFER_DESC *pDesc )
{
	VK_LOCK();
	pDesc->Format = D3DFMT_VERTEXDATA;
	pDesc->Type = D3DRTYPE_VERTEXBUFFER;
	pDesc->Usage = m_Usage;
	pDesc->Pool = m_Pool;
	pDesc->Size = m_nSize;
	pDesc->FVF = m_FVF;
	return D3D_OK;
}

HRESULT CVkBuffer::GetDesc( D3DINDEXBUFFER_DESC *pDesc )
{
	VK_LOCK();
	pDesc->Format = m_Format;
	pDesc->Type = D3DRTYPE_INDEXBUFFER;
	pDesc->Usage = m_Usage;
	pDesc->Pool = m_Pool;
	pDesc->Size = m_nSize;
	return D3D_OK;
}

//-----------------------------------------------------------------------------
// Shaders, declarations
//-----------------------------------------------------------------------------
// Walks to the end token, comments can hold anything so they get skipped by length
static int BytecodeLength( const DWORD *p )
{
	bool bSM1 = ( ( p[0] >> 8 ) & 0xFF ) < 2;
	int n = 1;
	for ( ;; )
	{
		DWORD tok = p[n];
		if ( tok == 0x0000FFFF )
			return n + 1;
		if ( ( tok & 0xFFFF ) == 0xFFFE )
		{
			n += 1 + ( ( tok >> 16 ) & 0x7FFF );
		}
		else if ( !bSM1 )
		{
			n += 1 + ( ( tok >> 24 ) & 0xF );
		}
		else if ( ( tok & 0xFFFF ) == 0x51 )
		{
			// 1.x has no lengths, def is a register and four floats
			n += 6;
		}
		else
		{
			// the rest are params, those always have the top bit set
			n++;
			while ( p[n] & 0x80000000 )
				n++;
		}
	}
}

static uint64_t s_nNextShaderId = 1;

uint64_t VkNextShaderId()
{
	return s_nNextShaderId++;
}

// The GLSL decides the SPIR-V, so its hash names the cached file
static bool CompileCached( const std::string &glsl, bool bPixel, std::vector<uint32_t> &spirv, std::string &error )
{
	char name[64];
	V_snprintf( name, sizeof( name ), "%016llx.spv", (unsigned long long)VkCacheHash( glsl.data(), glsl.size() ) );
	std::vector<uint8_t> data;
	if ( VkCacheLoad( name, data ) && data.size() >= 20 && ( data.size() & 3 ) == 0 && *(const uint32_t *)data.data() == 0x07230203 )
	{
		spirv.resize( data.size() / 4 );
		memcpy( spirv.data(), data.data(), data.size() );
		return true;
	}
	if ( !ShadercCompile( glsl, bPixel, nullptr, spirv, error ) )
		return false;
	VkCacheSave( name, spirv.data(), spirv.size() * 4 );
	return true;
}

// -vkdumpshaders <dir> writes every translated shader out, for reading
static void DumpShader( const std::string &glsl, uint64_t id, const DxsoVariant_t &variant, bool bPixel )
{
	const char *pDir = CommandLine()->ParmValue( "-vkdumpshaders", (const char *)nullptr );
	if ( !pDir )
		return;
	CreateDirectoryA( pDir, nullptr );
	char path[MAX_PATH];
	V_snprintf( path, sizeof( path ), "%s\\%04llu_%08x_%08x.%s", pDir, (unsigned long long)id, variant.depthSamplers, variant.vsOutputs, bPixel ? "frag" : "vert" );
	if ( FILE *f = fopen( path, "wb" ) )
	{
		fwrite( glsl.data(), 1, glsl.size(), f );
		fclose( f );
	}
}

CVkShader::CVkShader( CVkDevice *pDevice, bool bPixel, const DWORD *pFunction ) : m_pDevice( pDevice ), m_bPixel( bPixel )
{
	m_nMade = pDevice->m_Shaders.AddToTail( this );
	m_nId = s_nNextShaderId++;
	m_Code.CopyArray( pFunction, BytecodeLength( pFunction ) );
	std::string error;
	m_bValid = DxsoParse( (const uint32_t *)m_Code.Base(), m_Info, error );
	if ( !m_bValid )
		Warning( "vk13: can't use shader, %s\n", error.c_str() );
	m_nConstants = !bPixel ? 256 : m_Info.major < 3 ? 32 : 224;
	for ( int i = 0; i < 16; i++ )
		m_nSamplers |= m_Info.samplers[i] != DXSO_SAMPLER_NONE ? 1u << i : 0;
}

CVkShader::~CVkShader()
{
	CVkDevice::Forget( m_pDevice, &CVkDevice::m_Shaders, this );
	for ( Variant_t &v : m_Variants )
	{
		if ( v.module )
			vkDestroyShaderModule( m_pDevice->Device(), v.module, nullptr );
		if ( v.whole )
			vkDestroyShaderModule( m_pDevice->Device(), v.whole, nullptr );
	}
}

VkShaderModule CVkShader::Module( const DxsoVariant_t &variant )
{
	VK_LOCK();
	if ( m_pNative )
	{
		const NativeShaderVariant_t *pVariant = NativeVariant( variant.depthSamplers );
		const bool bWhole = variant.whole && !DiscardsWhole( pVariant );
		if ( pVariant != m_pModuleOf || bWhole != m_bModuleWhole )
			m_Module = m_pDevice->NativeModule( m_pNative, pVariant, bWhole );
		m_pModuleOf = pVariant;
		m_bModuleWhole = bWhole;
		return m_Module;
	}
	if ( !m_bValid )
		return VK_NULL_HANDLE;
	for ( Variant_t &v : m_Variants )
	{
		if ( v.key.depthSamplers == variant.depthSamplers && v.key.vsOutputs == variant.vsOutputs && v.key.psReads == variant.psReads && v.key.air == variant.air && v.key.plants == variant.plants && v.key.lamps == variant.lamps )
			return variant.whole && v.whole ? v.whole : v.module;
	}

	Variant_t v;
	v.key = variant;
	v.module = v.whole = VK_NULL_HANDLE;

	std::string glsl, error;
	DxsoShaderInfo_t info;
	std::vector<uint32_t> spirv;
	if ( !DxsoToGLSL( (const uint32_t *)m_Code.Base(), variant, glsl, info, error ) )
	{
		Warning( "vk13: shader translation failed, %s\n", error.c_str() );
	}
	else if ( DumpShader( glsl, m_nId, variant, m_bPixel ), !CompileCached( glsl, m_bPixel, spirv, error ) )
	{
		Warning( "vk13: translated shader didn't compile, %s\n%s\n", error.c_str(), glsl.c_str() );
	}
	else
	{
		VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		ci.codeSize = spirv.size() * 4;
		ci.pCode = spirv.data();
		vkCreateShaderModule( m_pDevice->Device(), &ci, nullptr, &v.module );
		std::vector<uint32_t> whole;
		if ( m_bPixel && !SpirvDiscards( spirv.data(), spirv.size(), { { DXSO_CONSTANT_WHOLE, 1 } } ) )
			whole = SpirvWithoutDiscards( spirv.data(), spirv.size() );
		ci.pCode = whole.data();
		if ( !whole.empty() )
			vkCreateShaderModule( m_pDevice->Device(), &ci, nullptr, &v.whole );
	}
	m_Variants.AddToTail( v );
	return variant.whole && v.whole ? v.whole : v.module;
}

CVkVertexDecl::CVkVertexDecl( const D3DVERTEXELEMENT9 *pElements )
{
	m_nId = VkNextShaderId();
	for ( const D3DVERTEXELEMENT9 *p = pElements; p->Stream != 0xFF; p++ )
		m_Elements.AddToTail( *p );
}

//-----------------------------------------------------------------------------
// Queries
//-----------------------------------------------------------------------------
CVkQuery::CVkQuery( CVkDevice *pDevice, D3DQUERYTYPE type ) : m_pDevice( pDevice ), m_Type( type )
{
	m_nMade = pDevice->m_Queries.AddToTail( this );
	m_nSubmission = 0;
	m_bIssued = m_bBegun = false;
	m_bSlotOpen = false;
}

CVkQuery::~CVkQuery()
{
	const bool bHeld = m_nMade >= 0;
	CVkDevice::Forget( m_pDevice, &CVkDevice::m_Queries, this );
	if ( bHeld && m_Type == D3DQUERYTYPE_OCCLUSION )
	{
		if ( m_bBegun )
			m_pDevice->EndOcclusion( this );
		m_pDevice->ReleaseOcclusionSlots( this );
	}
}

HRESULT CVkQuery::Issue( DWORD flags )
{
	VK_LOCK();
	if ( m_Type == D3DQUERYTYPE_OCCLUSION )
	{
		if ( flags & D3DISSUE_BEGIN )
		{
			// starting again throws the old counts away
			if ( m_bBegun )
				m_pDevice->EndOcclusion( this );
			m_pDevice->ReleaseOcclusionSlots( this );
			m_bIssued = false;
			m_bBegun = true;
			m_pDevice->BeginOcclusion( this );
		}
		if ( ( flags & D3DISSUE_END ) && m_bBegun )
		{
			m_pDevice->EndOcclusion( this );
			m_bBegun = false;
			m_nSubmission = m_pDevice->CurrentSubmission();
			m_bIssued = true;
		}
		return D3D_OK;
	}
	if ( flags & D3DISSUE_END )
	{
		m_nSubmission = m_pDevice->LastSubmission();
		m_bIssued = true;
	}
	return D3D_OK;
}

void CVkQuery::Wait( uint64_t nanoseconds )
{
	VK_LOCK();
	if ( m_bIssued )
		m_pDevice->WaitSubmission( m_nSubmission, nanoseconds );
}

HRESULT CVkQuery::GetData( void *pData, DWORD size, DWORD flags )
{
	VK_LOCK();
	if ( !m_bIssued )
		return D3DERR_INVALIDCALL;
	if ( !m_pDevice->IsSubmissionDone( m_nSubmission ) )
	{
		if ( flags & D3DGETDATA_FLUSH && m_nSubmission == m_pDevice->CurrentSubmission() )
			m_pDevice->Submit();
		return S_FALSE;
	}
	if ( m_Type == D3DQUERYTYPE_EVENT && pData && size >= sizeof( BOOL ) )
	{
		*(BOOL *)pData = TRUE;
	}
	else if ( m_Type == D3DQUERYTYPE_OCCLUSION && pData && size >= sizeof( DWORD ) )
	{
		uint64_t samples = 0;
		if ( !m_pDevice->OcclusionResult( this, &samples ) )
			return D3DERR_NOTAVAILABLE;
		*(DWORD *)pData = (DWORD)samples;
	}
	return D3D_OK;
}
