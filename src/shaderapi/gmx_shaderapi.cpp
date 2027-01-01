// IGmxShaderApi, and the game device as an IDirect3DDevice9 for gmx.dll's own drawing. The D3D9 objects here wrap
// the device's own: GMX draws with them on the render thread, in between the shader API's calls

#include <windows.h>
#include <d3d9.h>

#include "gmx_shaderapi.h"
#include "vkdevice.h"
#include "vkwatershader.h"
#include "quality.h"
#include "hardwareconfig.h"
#include "vk_mem_alloc.h"

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "tier1/convar.h"
#include "tier1/interface.h"
#include "tier1/KeyValues.h"
#include "tier1/strtools.h"
#include "materialsystem/imaterialsystem.h"

#include "tier0/memdbgon.h"

namespace
{
	class D3D9Device;
	D3D9Device *s_pFacade;
	CVkDevice *s_pDevice;
	std::atomic<int> s_nResets;
	void ( *s_pPresentCallback )( void *device );
	thread_local void ( *t_pTextureSeen )( void *context, void *texture );
	thread_local void *t_pTextureContext;
	std::mutex s_WrapMutex;

	HRESULT Unsupported()
	{
		return D3DERR_INVALIDCALL;
	}

	// IUnknown and the private data every D3D9 resource has
	template <class Interface>
	class Wrapper : public Interface
	{
	public:
		HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void **ppv ) override
		{
			if ( !ppv )
				return E_POINTER;
			if ( riid == __uuidof( IUnknown ) || riid == __uuidof( Interface ) )
			{
				AddRef();
				*ppv = this;
				return S_OK;
			}
			*ppv = nullptr;
			return E_NOINTERFACE;
		}
		ULONG STDMETHODCALLTYPE AddRef() override { return ++m_nRef; }
		ULONG STDMETHODCALLTYPE Release() override
		{
			ULONG left = --m_nRef;
			if ( left == 0 )
				Destroy();
			return left;
		}

	protected:
		virtual void Destroy() { delete this; }
		virtual ~Wrapper()
		{
			for ( auto &data : m_PrivateData )
				data.second->Release();
		}

		HRESULT SetData( REFGUID guid, const void *pData, DWORD size, DWORD flags )
		{
			// only the IUnknown kind, which is all GMX keeps
			if ( !( flags & D3DSPD_IUNKNOWN ) || size != sizeof( IUnknown * ) )
				return D3DERR_INVALIDCALL;
			// d3d9 takes the object itself as the data
			IUnknown *pUnknown = (IUnknown *)pData;
			FreeData( guid );
			pUnknown->AddRef();
			m_PrivateData.push_back( { guid, pUnknown } );
			return D3D_OK;
		}
		HRESULT GetData( REFGUID guid, void *pData, DWORD *pSize )
		{
			for ( auto &data : m_PrivateData )
			{
				if ( data.first != guid )
					continue;
				if ( !pData || *pSize < sizeof( IUnknown * ) )
				{
					*pSize = sizeof( IUnknown * );
					return D3DERR_MOREDATA;
				}
				data.second->AddRef();
				*(IUnknown **)pData = data.second;
				return D3D_OK;
			}
			return D3DERR_NOTFOUND;
		}
		HRESULT FreeData( REFGUID guid )
		{
			for ( size_t i = 0; i < m_PrivateData.size(); i++ )
			{
				if ( m_PrivateData[i].first == guid )
				{
					m_PrivateData[i].second->Release();
					m_PrivateData.erase( m_PrivateData.begin() + i );
					return D3D_OK;
				}
			}
			return D3DERR_NOTFOUND;
		}

		std::atomic<ULONG> m_nRef = 1;
		std::vector<std::pair<GUID, IUnknown *>> m_PrivateData;
	};

	HRESULT GetFacade( IDirect3DDevice9 **ppDevice );

#define GMX_RESOURCE_METHODS( type ) \
	HRESULT STDMETHODCALLTYPE GetDevice( IDirect3DDevice9 **ppDevice ) override { return GetFacade( ppDevice ); } \
	HRESULT STDMETHODCALLTYPE SetPrivateData( REFGUID guid, const void *pData, DWORD size, DWORD flags ) override { return this->SetData( guid, pData, size, flags ); } \
	HRESULT STDMETHODCALLTYPE GetPrivateData( REFGUID guid, void *pData, DWORD *pSize ) override { return this->GetData( guid, pData, pSize ); } \
	HRESULT STDMETHODCALLTYPE FreePrivateData( REFGUID guid ) override { return this->FreeData( guid ); } \
	DWORD STDMETHODCALLTYPE SetPriority( DWORD ) override { return 0; } \
	DWORD STDMETHODCALLTYPE GetPriority() override { return 0; } \
	void STDMETHODCALLTYPE PreLoad() override {} \
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return type; }

	//-----------------------------------------------------------------------------
	// Textures and surfaces, one wrapper per device object while GMX holds it
	//-----------------------------------------------------------------------------
	class D3D9Texture;
	class D3D9Surface;
	std::unordered_map<CVkTexture *, D3D9Texture *> s_Textures;
	std::unordered_map<CVkSurface *, D3D9Surface *> s_Surfaces;

	class D3D9Surface final : public Wrapper<IDirect3DSurface9>
	{
	public:
		// takes over a reference to pSurface
		static D3D9Surface *Wrap( CVkSurface *pSurface )
		{
			if ( !pSurface )
				return nullptr;
			std::scoped_lock lock( s_WrapMutex );
			auto it = s_Surfaces.find( pSurface );
			if ( it != s_Surfaces.end() )
			{
				pSurface->Release();
				it->second->AddRef();
				return it->second;
			}
			D3D9Surface *pWrapper = new D3D9Surface( pSurface );
			s_Surfaces[pSurface] = pWrapper;
			return pWrapper;
		}

		CVkSurface *Vk() const { return m_pSurface; }

		GMX_RESOURCE_METHODS( D3DRTYPE_SURFACE )
		HRESULT STDMETHODCALLTYPE GetContainer( REFIID, void ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetDesc( D3DSURFACE_DESC *pDesc ) override { return m_pSurface->GetDesc( pDesc ); }
		HRESULT STDMETHODCALLTYPE LockRect( D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags ) override { return m_pSurface->LockRect( pLocked, pRect, flags ); }
		HRESULT STDMETHODCALLTYPE UnlockRect() override { return m_pSurface->UnlockRect(); }
		HRESULT STDMETHODCALLTYPE GetDC( HDC * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE ReleaseDC( HDC ) override { return Unsupported(); }

	private:
		explicit D3D9Surface( CVkSurface *pSurface ) : m_pSurface( pSurface ) {}
		void Destroy() override
		{
			{
				std::scoped_lock lock( s_WrapMutex );
				// wrapped again meanwhile
				if ( m_nRef != 0 )
					return;
				s_Surfaces.erase( m_pSurface );
			}
			m_pSurface->Release();
			delete this;
		}

		CVkSurface *m_pSurface;
	};

	class D3D9Texture final : public Wrapper<IDirect3DTexture9>
	{
	public:
		// takes over a reference to pTexture
		static D3D9Texture *Wrap( CVkTexture *pTexture )
		{
			if ( !pTexture )
				return nullptr;
			std::scoped_lock lock( s_WrapMutex );
			auto it = s_Textures.find( pTexture );
			if ( it != s_Textures.end() )
			{
				pTexture->Release();
				it->second->AddRef();
				return it->second;
			}
			D3D9Texture *pWrapper = new D3D9Texture( pTexture );
			s_Textures[pTexture] = pWrapper;
			return pWrapper;
		}

		CVkTexture *Vk() const { return m_pTexture; }

		GMX_RESOURCE_METHODS( D3DRTYPE_TEXTURE )
		DWORD STDMETHODCALLTYPE SetLOD( DWORD ) override { return 0; }
		DWORD STDMETHODCALLTYPE GetLOD() override { return 0; }
		DWORD STDMETHODCALLTYPE GetLevelCount() override { return m_pTexture->GetLevelCount(); }
		HRESULT STDMETHODCALLTYPE SetAutoGenFilterType( D3DTEXTUREFILTERTYPE ) override { return D3D_OK; }
		D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return D3DTEXF_LINEAR; }
		void STDMETHODCALLTYPE GenerateMipSubLevels() override { m_pTexture->GenerateMipSubLevels(); }
		HRESULT STDMETHODCALLTYPE GetLevelDesc( UINT level, D3DSURFACE_DESC *pDesc ) override { return m_pTexture->GetLevelDesc( level, pDesc ); }
		HRESULT STDMETHODCALLTYPE GetSurfaceLevel( UINT level, IDirect3DSurface9 **ppSurface ) override
		{
			CVkSurface *pSurface = nullptr;
			HRESULT hr = m_pTexture->GetSurfaceLevel( level, &pSurface );
			*ppSurface = SUCCEEDED( hr ) ? D3D9Surface::Wrap( pSurface ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE LockRect( UINT level, D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags ) override { return m_pTexture->LockRect( level, pLocked, pRect, flags ); }
		HRESULT STDMETHODCALLTYPE UnlockRect( UINT level ) override { return m_pTexture->UnlockRect( level ); }
		HRESULT STDMETHODCALLTYPE AddDirtyRect( const RECT * ) override { return D3D_OK; }

	private:
		explicit D3D9Texture( CVkTexture *pTexture ) : m_pTexture( pTexture ) {}
		void Destroy() override
		{
			{
				std::scoped_lock lock( s_WrapMutex );
				if ( m_nRef != 0 )
					return;
				s_Textures.erase( m_pTexture );
			}
			m_pTexture->Release();
			delete this;
		}

		CVkTexture *m_pTexture;
	};

	CVkTexture *VkTexture( IDirect3DBaseTexture9 *pTexture )
	{
		return pTexture ? static_cast<D3D9Texture *>( pTexture )->Vk() : nullptr;
	}

	CVkSurface *VkSurface( IDirect3DSurface9 *pSurface )
	{
		return pSurface ? static_cast<D3D9Surface *>( pSurface )->Vk() : nullptr;
	}

	//-----------------------------------------------------------------------------
	// Buffers, shaders and declarations, only ever made through the facade
	//-----------------------------------------------------------------------------
	template <class Interface, D3DRESOURCETYPE Type, class Desc>
	class D3D9Buffer final : public Wrapper<Interface>
	{
	public:
		explicit D3D9Buffer( CVkBuffer *pBuffer ) : m_pBuffer( pBuffer ) {}
		~D3D9Buffer() { m_pBuffer->Release(); }
		CVkBuffer *Vk() const { return m_pBuffer; }

		GMX_RESOURCE_METHODS( Type )
		HRESULT STDMETHODCALLTYPE Lock( UINT offset, UINT size, void **ppData, DWORD flags ) override { return m_pBuffer->Lock( offset, size, ppData, flags ); }
		HRESULT STDMETHODCALLTYPE Unlock() override { return m_pBuffer->Unlock(); }
		HRESULT STDMETHODCALLTYPE GetDesc( Desc *pDesc ) override { return m_pBuffer->GetDesc( pDesc ); }

	private:
		CVkBuffer *m_pBuffer;
	};
	using D3D9VertexBuffer = D3D9Buffer<IDirect3DVertexBuffer9, D3DRTYPE_VERTEXBUFFER, D3DVERTEXBUFFER_DESC>;
	using D3D9IndexBuffer = D3D9Buffer<IDirect3DIndexBuffer9, D3DRTYPE_INDEXBUFFER, D3DINDEXBUFFER_DESC>;

	template <class Interface>
	class D3D9Shader final : public Wrapper<Interface>
	{
	public:
		explicit D3D9Shader( CVkShader *pShader ) : m_pShader( pShader ) {}
		~D3D9Shader() { m_pShader->Release(); }
		CVkShader *Vk() const { return m_pShader; }

		HRESULT STDMETHODCALLTYPE GetDevice( IDirect3DDevice9 **ppDevice ) override { return GetFacade( ppDevice ); }
		HRESULT STDMETHODCALLTYPE GetFunction( void *pData, UINT *pSize ) override
		{
			UINT size = (UINT)m_pShader->BytecodeDwords() * 4;
			if ( pData && *pSize >= size )
				memcpy( pData, m_pShader->Bytecode(), size );
			*pSize = size;
			return D3D_OK;
		}

	private:
		CVkShader *m_pShader;
	};
	using D3D9VertexShader = D3D9Shader<IDirect3DVertexShader9>;
	using D3D9PixelShader = D3D9Shader<IDirect3DPixelShader9>;

	class D3D9VertexDeclaration final : public Wrapper<IDirect3DVertexDeclaration9>
	{
	public:
		explicit D3D9VertexDeclaration( CVkVertexDecl *pDecl ) : m_pDecl( pDecl ) {}
		~D3D9VertexDeclaration() { m_pDecl->Release(); }
		CVkVertexDecl *Vk() const { return m_pDecl; }

		HRESULT STDMETHODCALLTYPE GetDevice( IDirect3DDevice9 **ppDevice ) override { return GetFacade( ppDevice ); }
		HRESULT STDMETHODCALLTYPE GetDeclaration( D3DVERTEXELEMENT9 *pElements, UINT *pCount ) override
		{
			UINT count = (UINT)m_pDecl->ElementCount() + 1;
			if ( pElements )
			{
				memcpy( pElements, m_pDecl->Elements(), ( count - 1 ) * sizeof( D3DVERTEXELEMENT9 ) );
				pElements[count - 1] = D3DDECL_END();
			}
			*pCount = count;
			return D3D_OK;
		}

	private:
		CVkVertexDecl *m_pDecl;
	};

	class D3D9StateBlock final : public Wrapper<IDirect3DStateBlock9>
	{
	public:
		D3D9StateBlock() { memset( &m_State, 0, sizeof( m_State ) ); }
		~D3D9StateBlock() { CVkDevice::ReleaseState( m_State ); }

		HRESULT STDMETHODCALLTYPE GetDevice( IDirect3DDevice9 **ppDevice ) override { return GetFacade( ppDevice ); }
		HRESULT STDMETHODCALLTYPE Capture() override
		{
			if ( !s_pDevice )
				return D3DERR_INVALIDCALL;
			CVkDevice::ReleaseState( m_State );
			s_pDevice->SaveState( m_State );
			m_bCaptured = true;
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE Apply() override
		{
			if ( !s_pDevice || !m_bCaptured )
				return D3DERR_INVALIDCALL;
			s_pDevice->RestoreState( m_State );
			return D3D_OK;
		}

	private:
		CVkDevice::SavedState_t m_State;
		bool m_bCaptured = false;
	};

	//-----------------------------------------------------------------------------
	// IDirect3D9, for the format checks
	//-----------------------------------------------------------------------------
	class D3D9Object final : public Wrapper<IDirect3D9>
	{
	public:
		HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice( void * ) override { return Unsupported(); }
		UINT STDMETHODCALLTYPE GetAdapterCount() override { return g_pVkAdapters ? g_pVkAdapters->GetAdapterCount() : 0; }
		HRESULT STDMETHODCALLTYPE GetAdapterIdentifier( UINT adapter, DWORD flags, D3DADAPTER_IDENTIFIER9 *pIdent ) override { return g_pVkAdapters->GetAdapterIdentifier( adapter, flags, pIdent ); }
		UINT STDMETHODCALLTYPE GetAdapterModeCount( UINT adapter, D3DFORMAT format ) override { return g_pVkAdapters->GetAdapterModeCount( adapter, format ); }
		HRESULT STDMETHODCALLTYPE EnumAdapterModes( UINT adapter, D3DFORMAT format, UINT mode, D3DDISPLAYMODE *pMode ) override { return g_pVkAdapters->EnumAdapterModes( adapter, format, mode, pMode ); }
		HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode( UINT adapter, D3DDISPLAYMODE *pMode ) override { return g_pVkAdapters->GetAdapterDisplayMode( adapter, pMode ); }
		HRESULT STDMETHODCALLTYPE CheckDeviceType( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, D3DFORMAT backBufferFormat, BOOL bWindowed ) override
		{
			return g_pVkAdapters->CheckDeviceType( adapter, type, adapterFormat, backBufferFormat, bWindowed );
		}
		HRESULT STDMETHODCALLTYPE CheckDeviceFormat( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, DWORD usage, D3DRESOURCETYPE rtype, D3DFORMAT format ) override
		{
			return g_pVkAdapters->CheckDeviceFormat( adapter, type, adapterFormat, usage, rtype, format );
		}
		HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType( UINT adapter, D3DDEVTYPE type, D3DFORMAT format, BOOL bWindowed, D3DMULTISAMPLE_TYPE samples, DWORD *pQuality ) override
		{
			return g_pVkAdapters->CheckDeviceMultiSampleType( adapter, type, format, bWindowed, samples, pQuality );
		}
		HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, D3DFORMAT rtFormat, D3DFORMAT dsFormat ) override
		{
			return g_pVkAdapters->CheckDepthStencilMatch( adapter, type, adapterFormat, rtFormat, dsFormat );
		}
		HRESULT STDMETHODCALLTYPE CheckDeviceFormatConversion( UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetDeviceCaps( UINT adapter, D3DDEVTYPE type, D3DCAPS9 *pCaps ) override { return g_pVkAdapters->GetDeviceCaps( adapter, type, pCaps ); }
		HMONITOR STDMETHODCALLTYPE GetAdapterMonitor( UINT ) override { return nullptr; }
		HRESULT STDMETHODCALLTYPE CreateDevice( UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 ** ) override { return Unsupported(); }
	};

	//-----------------------------------------------------------------------------
	// The device
	//-----------------------------------------------------------------------------
	template <class Wrapped, class Object, class Out>
	HRESULT Made( HRESULT hr, Object *pMade, Out **ppOut )
	{
		*ppOut = SUCCEEDED( hr ) && pMade ? new Wrapped( pMade ) : nullptr;
		return hr;
	}

	class D3D9Device final : public Wrapper<IDirect3DDevice9>
	{
	public:
		explicit D3D9Device( CVkDevice *pDevice ) : m_pDevice( pDevice ) {}

		HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override { return D3D_OK; }
		UINT STDMETHODCALLTYPE GetAvailableTextureMem() override { return 0x7fffffff; }
		HRESULT STDMETHODCALLTYPE EvictManagedResources() override { return D3D_OK; }
		HRESULT STDMETHODCALLTYPE GetDirect3D( IDirect3D9 **ppD3D9 ) override
		{
			*ppD3D9 = new D3D9Object;
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE GetDeviceCaps( D3DCAPS9 *pCaps ) override { return m_pDevice->GetDeviceCaps( pCaps ); }
		HRESULT STDMETHODCALLTYPE GetDisplayMode( UINT, D3DDISPLAYMODE *pMode ) override
		{
			const D3DPRESENT_PARAMETERS &params = m_pDevice->PresentParams();
			pMode->Width = params.BackBufferWidth;
			pMode->Height = params.BackBufferHeight;
			pMode->RefreshRate = 0;
			pMode->Format = D3DFMT_X8R8G8B8;
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE GetCreationParameters( D3DDEVICE_CREATION_PARAMETERS *pParams ) override
		{
			pParams->AdapterOrdinal = m_pDevice->AdapterIndex();
			pParams->DeviceType = D3DDEVTYPE_HAL;
			pParams->hFocusWindow = m_pDevice->PresentParams().hDeviceWindow;
			pParams->BehaviorFlags = D3DCREATE_HARDWARE_VERTEXPROCESSING;
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE SetCursorProperties( UINT, UINT, IDirect3DSurface9 * ) override { return Unsupported(); }
		void STDMETHODCALLTYPE SetCursorPosition( int, int, DWORD ) override {}
		BOOL STDMETHODCALLTYPE ShowCursor( BOOL ) override { return FALSE; }
		HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain( D3DPRESENT_PARAMETERS *, IDirect3DSwapChain9 ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetSwapChain( UINT, IDirect3DSwapChain9 ** ) override { return Unsupported(); }
		UINT STDMETHODCALLTYPE GetNumberOfSwapChains() override { return 1; }
		// the shader API resets and presents the device itself
		HRESULT STDMETHODCALLTYPE Reset( D3DPRESENT_PARAMETERS * ) override { return D3DERR_INVALIDCALL; }
		HRESULT STDMETHODCALLTYPE Present( const RECT *, const RECT *, HWND, const RGNDATA * ) override { return D3DERR_INVALIDCALL; }
		HRESULT STDMETHODCALLTYPE GetBackBuffer( UINT swapChain, UINT index, D3DBACKBUFFER_TYPE, IDirect3DSurface9 **ppSurface ) override
		{
			CVkSurface *pBack = m_pDevice->BackBuffer();
			if ( swapChain || index || !pBack )
			{
				*ppSurface = nullptr;
				return D3DERR_INVALIDCALL;
			}
			pBack->AddRef();
			*ppSurface = D3D9Surface::Wrap( pBack );
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE GetRasterStatus( UINT, D3DRASTER_STATUS * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetDialogBoxMode( BOOL ) override { return Unsupported(); }
		void STDMETHODCALLTYPE SetGammaRamp( UINT, DWORD, const D3DGAMMARAMP * ) override {}
		void STDMETHODCALLTYPE GetGammaRamp( UINT, D3DGAMMARAMP * ) override {}

		HRESULT STDMETHODCALLTYPE CreateTexture( UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DTexture9 **ppTexture, HANDLE *pShared ) override
		{
			CVkTexture *pTexture = nullptr;
			HRESULT hr = m_pDevice->CreateTexture( w, h, levels, usage, format, pool, &pTexture, pShared );
			*ppTexture = SUCCEEDED( hr ) ? D3D9Texture::Wrap( pTexture ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE CreateVolumeTexture( UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture9 **ppTexture, HANDLE * ) override
		{
			*ppTexture = nullptr;
			return D3DERR_NOTAVAILABLE;
		}
		HRESULT STDMETHODCALLTYPE CreateCubeTexture( UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9 **ppTexture, HANDLE * ) override
		{
			*ppTexture = nullptr;
			return D3DERR_NOTAVAILABLE;
		}
		HRESULT STDMETHODCALLTYPE CreateVertexBuffer( UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9 **ppBuffer, HANDLE *pShared ) override
		{
			CVkBuffer *pBuffer = nullptr;
			// called before its result is read
			const HRESULT hr = m_pDevice->CreateVertexBuffer( length, usage, fvf, pool, &pBuffer, pShared );
			return Made<D3D9VertexBuffer>( hr, pBuffer, ppBuffer );
		}
		HRESULT STDMETHODCALLTYPE CreateIndexBuffer( UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer9 **ppBuffer, HANDLE *pShared ) override
		{
			CVkBuffer *pBuffer = nullptr;
			// called before its result is read
			const HRESULT hr = m_pDevice->CreateIndexBuffer( length, usage, format, pool, &pBuffer, pShared );
			return Made<D3D9IndexBuffer>( hr, pBuffer, ppBuffer );
		}
		HRESULT STDMETHODCALLTYPE CreateRenderTarget( UINT w, UINT h, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, DWORD quality, BOOL bLockable, IDirect3DSurface9 **ppSurface, HANDLE *pShared ) override
		{
			CVkSurface *pSurface = nullptr;
			HRESULT hr = m_pDevice->CreateRenderTarget( w, h, format, samples, quality, bLockable, &pSurface, pShared );
			*ppSurface = SUCCEEDED( hr ) ? D3D9Surface::Wrap( pSurface ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface( UINT w, UINT h, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, DWORD quality, BOOL bDiscard, IDirect3DSurface9 **ppSurface, HANDLE *pShared ) override
		{
			CVkSurface *pSurface = nullptr;
			HRESULT hr = m_pDevice->CreateDepthStencilSurface( w, h, format, samples, quality, bDiscard, &pSurface, pShared );
			*ppSurface = SUCCEEDED( hr ) ? D3D9Surface::Wrap( pSurface ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE UpdateSurface( IDirect3DSurface9 *pSource, const RECT *pSourceRect, IDirect3DSurface9 *pDest, const POINT *pDestPoint ) override
		{
			return m_pDevice->UpdateSurface( VkSurface( pSource ), pSourceRect, VkSurface( pDest ), pDestPoint );
		}
		HRESULT STDMETHODCALLTYPE UpdateTexture( IDirect3DBaseTexture9 *pSource, IDirect3DBaseTexture9 *pDest ) override
		{
			return m_pDevice->UpdateTexture( VkTexture( pSource ), VkTexture( pDest ) );
		}
		HRESULT STDMETHODCALLTYPE GetRenderTargetData( IDirect3DSurface9 *pTarget, IDirect3DSurface9 *pDest ) override
		{
			return m_pDevice->GetRenderTargetData( VkSurface( pTarget ), VkSurface( pDest ) );
		}
		HRESULT STDMETHODCALLTYPE GetFrontBufferData( UINT, IDirect3DSurface9 * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE StretchRect( IDirect3DSurface9 *pSource, const RECT *pSourceRect, IDirect3DSurface9 *pDest, const RECT *pDestRect, D3DTEXTUREFILTERTYPE filter ) override
		{
			return m_pDevice->StretchRect( VkSurface( pSource ), pSourceRect, VkSurface( pDest ), pDestRect, filter );
		}
		HRESULT STDMETHODCALLTYPE ColorFill( IDirect3DSurface9 *, const RECT *, D3DCOLOR ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface( UINT w, UINT h, D3DFORMAT format, D3DPOOL pool, IDirect3DSurface9 **ppSurface, HANDLE *pShared ) override
		{
			CVkSurface *pSurface = nullptr;
			HRESULT hr = m_pDevice->CreateOffscreenPlainSurface( w, h, format, pool, &pSurface, pShared );
			*ppSurface = SUCCEEDED( hr ) ? D3D9Surface::Wrap( pSurface ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE SetRenderTarget( DWORD index, IDirect3DSurface9 *pSurface ) override { return m_pDevice->SetRenderTarget( index, VkSurface( pSurface ) ); }
		HRESULT STDMETHODCALLTYPE GetRenderTarget( DWORD index, IDirect3DSurface9 **ppSurface ) override
		{
			CVkSurface *pSurface = nullptr;
			HRESULT hr = m_pDevice->GetRenderTarget( index, &pSurface );
			*ppSurface = SUCCEEDED( hr ) ? D3D9Surface::Wrap( pSurface ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE SetDepthStencilSurface( IDirect3DSurface9 *pSurface ) override { return m_pDevice->SetDepthStencilSurface( VkSurface( pSurface ) ); }
		HRESULT STDMETHODCALLTYPE GetDepthStencilSurface( IDirect3DSurface9 **ppSurface ) override
		{
			CVkSurface *pSurface = nullptr;
			HRESULT hr = m_pDevice->GetDepthStencilSurface( &pSurface );
			*ppSurface = SUCCEEDED( hr ) ? D3D9Surface::Wrap( pSurface ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE BeginScene() override { return D3D_OK; }
		HRESULT STDMETHODCALLTYPE EndScene() override { return D3D_OK; }
		HRESULT STDMETHODCALLTYPE Clear( DWORD count, const D3DRECT *pRects, DWORD flags, D3DCOLOR color, float z, DWORD stencil ) override
		{
			return m_pDevice->Clear( count, pRects, flags, color, z, stencil );
		}
		HRESULT STDMETHODCALLTYPE SetTransform( D3DTRANSFORMSTATETYPE state, const D3DMATRIX *pMatrix ) override { return m_pDevice->SetTransform( state, pMatrix ); }
		HRESULT STDMETHODCALLTYPE GetTransform( D3DTRANSFORMSTATETYPE, D3DMATRIX * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE MultiplyTransform( D3DTRANSFORMSTATETYPE, const D3DMATRIX * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetViewport( const D3DVIEWPORT9 *pViewport ) override { return m_pDevice->SetViewport( pViewport ); }
		HRESULT STDMETHODCALLTYPE GetViewport( D3DVIEWPORT9 *pViewport ) override { return m_pDevice->GetViewport( pViewport ); }
		HRESULT STDMETHODCALLTYPE SetMaterial( const D3DMATERIAL9 *pMaterial ) override { return m_pDevice->SetMaterial( pMaterial ); }
		HRESULT STDMETHODCALLTYPE GetMaterial( D3DMATERIAL9 * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetLight( DWORD index, const D3DLIGHT9 *pLight ) override { return m_pDevice->SetLight( index, pLight ); }
		HRESULT STDMETHODCALLTYPE GetLight( DWORD, D3DLIGHT9 * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE LightEnable( DWORD index, BOOL bEnable ) override { return m_pDevice->LightEnable( index, bEnable ); }
		HRESULT STDMETHODCALLTYPE GetLightEnable( DWORD, BOOL * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetClipPlane( DWORD index, const float *pPlane ) override { return m_pDevice->SetClipPlane( index, pPlane ); }
		HRESULT STDMETHODCALLTYPE GetClipPlane( DWORD, float * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetRenderState( D3DRENDERSTATETYPE state, DWORD value ) override { return m_pDevice->SetRenderState( state, value ); }
		HRESULT STDMETHODCALLTYPE GetRenderState( D3DRENDERSTATETYPE state, DWORD *pValue ) override
		{
			*pValue = m_pDevice->GetRenderState( state );
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE CreateStateBlock( D3DSTATEBLOCKTYPE type, IDirect3DStateBlock9 **ppBlock ) override
		{
			if ( type != D3DSBT_ALL )
			{
				*ppBlock = nullptr;
				return D3DERR_INVALIDCALL;
			}
			D3D9StateBlock *pBlock = new D3D9StateBlock;
			pBlock->Capture();
			*ppBlock = pBlock;
			return D3D_OK;
		}
		HRESULT STDMETHODCALLTYPE BeginStateBlock() override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE EndStateBlock( IDirect3DStateBlock9 ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetClipStatus( const D3DCLIPSTATUS9 * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetClipStatus( D3DCLIPSTATUS9 * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetTexture( DWORD stage, IDirect3DBaseTexture9 **ppTexture ) override
		{
			CVkTexture *pTexture = nullptr;
			HRESULT hr = m_pDevice->GetTexture( stage, &pTexture );
			*ppTexture = SUCCEEDED( hr ) ? D3D9Texture::Wrap( pTexture ) : nullptr;
			return hr;
		}
		HRESULT STDMETHODCALLTYPE SetTexture( DWORD stage, IDirect3DBaseTexture9 *pTexture ) override { return m_pDevice->SetTexture( stage, VkTexture( pTexture ) ); }
		HRESULT STDMETHODCALLTYPE GetTextureStageState( DWORD, D3DTEXTURESTAGESTATETYPE, DWORD * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetTextureStageState( DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value ) override { return m_pDevice->SetTextureStageState( stage, type, value ); }
		HRESULT STDMETHODCALLTYPE GetSamplerState( DWORD, D3DSAMPLERSTATETYPE, DWORD * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetSamplerState( DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value ) override { return m_pDevice->SetSamplerState( sampler, type, value ); }
		HRESULT STDMETHODCALLTYPE ValidateDevice( DWORD *pPasses ) override { return m_pDevice->ValidateDevice( pPasses ); }
		HRESULT STDMETHODCALLTYPE SetPaletteEntries( UINT, const PALETTEENTRY * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetPaletteEntries( UINT, PALETTEENTRY * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette( UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette( UINT * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetScissorRect( const RECT *pRect ) override { return m_pDevice->SetScissorRect( pRect ); }
		HRESULT STDMETHODCALLTYPE GetScissorRect( RECT *pRect ) override { return m_pDevice->GetScissorRect( pRect ); }
		HRESULT STDMETHODCALLTYPE SetSoftwareVertexProcessing( BOOL ) override { return Unsupported(); }
		BOOL STDMETHODCALLTYPE GetSoftwareVertexProcessing() override { return FALSE; }
		HRESULT STDMETHODCALLTYPE SetNPatchMode( float ) override { return Unsupported(); }
		float STDMETHODCALLTYPE GetNPatchMode() override { return 0.0f; }
		HRESULT STDMETHODCALLTYPE DrawPrimitive( D3DPRIMITIVETYPE type, UINT start, UINT count ) override { return m_pDevice->DrawPrimitive( type, start, count ); }
		HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive( D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT vertices, UINT startIndex, UINT count ) override
		{
			return m_pDevice->DrawIndexedPrimitive( type, baseVertex, minIndex, vertices, startIndex, count );
		}
		HRESULT STDMETHODCALLTYPE DrawPrimitiveUP( D3DPRIMITIVETYPE type, UINT count, const void *pData, UINT stride ) override { return m_pDevice->DrawPrimitiveUP( type, count, pData, stride ); }
		HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP( D3DPRIMITIVETYPE type, UINT minIndex, UINT vertices, UINT count, const void *pIndices, D3DFORMAT format, const void *pData, UINT stride ) override
		{
			return m_pDevice->DrawIndexedPrimitiveUP( type, minIndex, vertices, count, pIndices, format, pData, stride );
		}
		HRESULT STDMETHODCALLTYPE ProcessVertices( UINT, UINT, UINT, IDirect3DVertexBuffer9 *, IDirect3DVertexDeclaration9 *, DWORD ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE CreateVertexDeclaration( const D3DVERTEXELEMENT9 *pElements, IDirect3DVertexDeclaration9 **ppDecl ) override
		{
			CVkVertexDecl *pDecl = nullptr;
			// called before its result is read
			const HRESULT hr = m_pDevice->CreateVertexDeclaration( pElements, &pDecl );
			return Made<D3D9VertexDeclaration>( hr, pDecl, ppDecl );
		}
		HRESULT STDMETHODCALLTYPE SetVertexDeclaration( IDirect3DVertexDeclaration9 *pDecl ) override
		{
			return m_pDevice->SetVertexDeclaration( pDecl ? static_cast<D3D9VertexDeclaration *>( pDecl )->Vk() : nullptr );
		}
		HRESULT STDMETHODCALLTYPE GetVertexDeclaration( IDirect3DVertexDeclaration9 ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetFVF( DWORD fvf ) override { return m_pDevice->SetFVF( fvf ); }
		HRESULT STDMETHODCALLTYPE GetFVF( DWORD *pFVF ) override { return m_pDevice->GetFVF( pFVF ); }
		HRESULT STDMETHODCALLTYPE CreateVertexShader( const DWORD *pFunction, IDirect3DVertexShader9 **ppShader ) override
		{
			CVkShader *pShader = nullptr;
			// called before its result is read
			const HRESULT hr = m_pDevice->CreateVertexShader( pFunction, &pShader );
			return Made<D3D9VertexShader>( hr, pShader, ppShader );
		}
		HRESULT STDMETHODCALLTYPE SetVertexShader( IDirect3DVertexShader9 *pShader ) override
		{
			return m_pDevice->SetVertexShader( pShader ? static_cast<D3D9VertexShader *>( pShader )->Vk() : nullptr );
		}
		HRESULT STDMETHODCALLTYPE GetVertexShader( IDirect3DVertexShader9 ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetVertexShaderConstantF( UINT start, const float *pData, UINT count ) override { return m_pDevice->SetVertexShaderConstantF( start, pData, count ); }
		HRESULT STDMETHODCALLTYPE GetVertexShaderConstantF( UINT, float *, UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetVertexShaderConstantI( UINT start, const int *pData, UINT count ) override { return m_pDevice->SetVertexShaderConstantI( start, pData, count ); }
		HRESULT STDMETHODCALLTYPE GetVertexShaderConstantI( UINT, int *, UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetVertexShaderConstantB( UINT start, const BOOL *pData, UINT count ) override { return m_pDevice->SetVertexShaderConstantB( start, pData, count ); }
		HRESULT STDMETHODCALLTYPE GetVertexShaderConstantB( UINT, BOOL *, UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetStreamSource( UINT stream, IDirect3DVertexBuffer9 *pBuffer, UINT offset, UINT stride ) override
		{
			return m_pDevice->SetStreamSource( stream, pBuffer ? static_cast<D3D9VertexBuffer *>( pBuffer )->Vk() : nullptr, offset, stride );
		}
		HRESULT STDMETHODCALLTYPE GetStreamSource( UINT, IDirect3DVertexBuffer9 **, UINT *, UINT * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetStreamSourceFreq( UINT stream, UINT setting ) override { return m_pDevice->SetStreamSourceFreq( stream, setting ); }
		HRESULT STDMETHODCALLTYPE GetStreamSourceFreq( UINT, UINT * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetIndices( IDirect3DIndexBuffer9 *pBuffer ) override
		{
			return m_pDevice->SetIndices( pBuffer ? static_cast<D3D9IndexBuffer *>( pBuffer )->Vk() : nullptr );
		}
		HRESULT STDMETHODCALLTYPE GetIndices( IDirect3DIndexBuffer9 ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE CreatePixelShader( const DWORD *pFunction, IDirect3DPixelShader9 **ppShader ) override
		{
			CVkShader *pShader = nullptr;
			// called before its result is read
			const HRESULT hr = m_pDevice->CreatePixelShader( pFunction, &pShader );
			return Made<D3D9PixelShader>( hr, pShader, ppShader );
		}
		HRESULT STDMETHODCALLTYPE SetPixelShader( IDirect3DPixelShader9 *pShader ) override
		{
			return m_pDevice->SetPixelShader( pShader ? static_cast<D3D9PixelShader *>( pShader )->Vk() : nullptr );
		}
		HRESULT STDMETHODCALLTYPE GetPixelShader( IDirect3DPixelShader9 ** ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetPixelShaderConstantF( UINT start, const float *pData, UINT count ) override { return m_pDevice->SetPixelShaderConstantF( start, pData, count ); }
		HRESULT STDMETHODCALLTYPE GetPixelShaderConstantF( UINT, float *, UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetPixelShaderConstantI( UINT start, const int *pData, UINT count ) override { return m_pDevice->SetPixelShaderConstantI( start, pData, count ); }
		HRESULT STDMETHODCALLTYPE GetPixelShaderConstantI( UINT, int *, UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE SetPixelShaderConstantB( UINT start, const BOOL *pData, UINT count ) override { return m_pDevice->SetPixelShaderConstantB( start, pData, count ); }
		HRESULT STDMETHODCALLTYPE GetPixelShaderConstantB( UINT, BOOL *, UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE DrawRectPatch( UINT, const float *, const D3DRECTPATCH_INFO * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE DrawTriPatch( UINT, const float *, const D3DTRIPATCH_INFO * ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE DeletePatch( UINT ) override { return Unsupported(); }
		HRESULT STDMETHODCALLTYPE CreateQuery( D3DQUERYTYPE, IDirect3DQuery9 **ppQuery ) override
		{
			*ppQuery = nullptr;
			return D3DERR_NOTAVAILABLE;
		}

	private:
		// lives as long as the game device
		void Destroy() override {}

		CVkDevice *m_pDevice;
	};

	HRESULT GetFacade( IDirect3DDevice9 **ppDevice )
	{
		*ppDevice = s_pFacade;
		if ( !s_pFacade )
			return D3DERR_INVALIDCALL;
		s_pFacade->AddRef();
		return D3D_OK;
	}
}

//-----------------------------------------------------------------------------
// What the device tells us
//-----------------------------------------------------------------------------
void GmxDeviceMade( CVkDevice *pDevice )
{
	s_pDevice = pDevice;
	s_pFacade = new D3D9Device( pDevice );
}

void GmxDeviceGone( CVkDevice *pDevice )
{
	if ( pDevice != s_pDevice )
		return;
	s_pDevice = nullptr;
	s_pFacade = nullptr;
}

void GmxBeforePresent( CVkDevice *pDevice )
{
	if ( s_pPresentCallback && s_pFacade && pDevice == s_pDevice )
		s_pPresentCallback( static_cast<IDirect3DDevice9 *>( s_pFacade ) );
}

void GmxDeviceReset()
{
	++s_nResets;
}

void GmxTextureMade( CVkTexture *pTexture )
{
	if ( !t_pTextureSeen )
		return;
	pTexture->AddRef();
	D3D9Texture *pWrapper = D3D9Texture::Wrap( pTexture );
	t_pTextureSeen( t_pTextureContext, static_cast<IDirect3DTexture9 *>( pWrapper ) );
	pWrapper->Release();
}

//-----------------------------------------------------------------------------
// IGmxShaderApi
//-----------------------------------------------------------------------------
static ConVar gmx_sun_quality( "gmx_sun_quality", "2", FCVAR_ARCHIVE,
	"The sun's shadows on GMX maps with realtime lighting: 0 none, 1 low (1024, near cascades, 4 taps), 2 medium (2048, 12 taps, far ground shadows), 3 high (4096)",
	true, 0.0f, true, 3.0f );

static ConVar gmx_leaf_shadows( "gmx_leaf_shadows", "1", 0, "Smooth shadows from plants' leaves on GMX maps", true, 0.0f, true, 1.0f );

static ConVar gmx_glow_amount( "gmx_glow_amount", "1", 0, "How much of the self-illuminating materials on GMX maps is lit, 0 to 1", true, 0.0f, true, 1.0f );

static ConVar gmx_glow_light( "gmx_glow_light", "1", 0, "How bright the light of self-illuminating materials is on GMX maps, 0 for none", true, 0.0f, true, 16.0f );

static ConVar gmx_lamp_shadows( "gmx_lamp_shadows", "8", FCVAR_ARCHIVE, "How many of the nearest lamps on GMX maps throw shadows, 0 for none", true, 0.0f, true, (float)GMX_LAMP_SHADOWS );

static ConVar gmx_lamp_heads( "gmx_lamp_heads", "1", 0, "Draw the lamps of far lights on GMX maps" );

static ConVar gmx_lamp_amount( "gmx_lamp_amount", "1", 0, "How many of the lamps that are on are lit on GMX maps, 0 to 1", true, 0.0f, true, 1.0f );

static ConVar gmx_detail_distance( "gmx_detail_distance", "1", FCVAR_ARCHIVE,
	"How far a GMX map's details are drawn, times the map's own distance. 0 draws none", true, 0.0f, true, 4.0f );

static ConVar gmx_sky_quality( "gmx_sky_quality", "2", FCVAR_ARCHIVE, "Atmospheres on GMX maps: 0 none, 1 low, 2 medium, 3 high", true, 0.0f, true, 3.0f );

static ConVar gmx_water_quality( "gmx_water_quality", "2", FCVAR_ARCHIVE, "Water on GMX maps: 0 the game's own, 1 mirrors the sky, 2 mirrors what's on the screen", true, 0.0f, true, 2.0f );

static ConVar gmx_water_shaders( "gmx_water_shaders", "1", FCVAR_ARCHIVE, "Water can have a map's or an addon's own shader", true, 0.0f, true, 1.0f );

static ConVar gmx_view_distance( "gmx_view_distance", "0", FCVAR_ARCHIVE, "How far GMX maps are drawn, in km. 0 for all of it", true, 0.0f, false, 0.0f );

static ConVar gmx_mesh_detail( "gmx_mesh_detail", "1", FCVAR_ARCHIVE, "How far off the detail of a GMX map's ground, meshes and plants goes, times the usual", true, 0.25f, true, 4.0f );

// -1 until StartQuality, on a PC that never had it
static ConVar gmx_automatic_quality( "gmx_automatic_quality", "-1", FCVAR_ARCHIVE, "Pick GMX's quality settings for this PC", true, -1.0f, true, 1.0f );

static ConVar gmx_narrow_reflections( "gmx_narrow_reflections", "1", 0, "Only draw the part of a reflection the water shows" );

// How long after something else was drawn with a reflection it can come back in, in seconds
static const double REFLECTION_KEEP = 1.0;

bool g_bOwnMesh = false;
static std::atomic<double> s_flReflectionUsed = -REFLECTION_KEEP;

float GmxViewEnd()
{
	return gmx_view_distance.GetFloat() * ( 1000.0f / 0.0254f );
}

void GmxReflectionUsed()
{
	s_flReflectionUsed = Plat_FloatTime();
}

// Nothing's made on a lost device or drawn with it, it's all made again after Reset
static bool Drawing()
{
	return s_pDevice && !s_pDevice->IsLost();
}

// The card's own, 0 when it's a processor's
static long long CardMemory()
{
	if ( s_pDevice->Props().deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU )
		return 0;
	const VkPhysicalDeviceMemoryProperties *pMemory = nullptr;
	vmaGetMemoryProperties( s_pDevice->Allocator(), &pMemory );
	VkDeviceSize nMost = 0;
	for ( uint32_t i = 0; i < pMemory->memoryHeapCount; i++ )
	{
		if ( pMemory->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT )
			nMost = MAX( nMost, pMemory->memoryHeaps[i].size );
	}
	return (long long)nMost;
}

static QualityCard_t ThisCard()
{
	const long long nMemory = CardMemory();
	return QualityCard( nMemory, nMemory == 0 );
}

float GmxKeptShare()
{
	return s_pDevice ? QualityKept( ThisCard() ) : 1.0f;
}

class CGmxShaderApi : public IGmxShaderApi
{
public:
	bool VulkanUsable( char *reason, int reasonSize ) override
	{
		CVkAdapters *pAdapters = new CVkAdapters;
		bool bUsable = pAdapters->Init();
		pAdapters->Shutdown();
		delete pAdapters;
		if ( !bUsable && reason && reasonSize > 0 )
			V_strncpy( reason, "no Vulkan 1.3 device drives a monitor", reasonSize );
		return bUsable;
	}

	void *D3D9Device() override
	{
		return static_cast<IDirect3DDevice9 *>( s_pFacade );
	}

	int DeviceResets() override
	{
		return s_nResets;
	}

	void SetPresentCallback( void ( *callback )( void *device ) ) override
	{
		s_pPresentCallback = callback;
	}

	void WatchTexturesMade( void ( *seen )( void *context, void *texture ), void *context ) override
	{
		t_pTextureSeen = seen;
		t_pTextureContext = context;
	}

	void SetSun( const GmxSunConstants &sun, void *const *cascades ) override
	{
		if ( !Drawing() )
			return;
		GmxSun_t constants;
		memcpy( &constants, &sun, sizeof( constants ) );
		if ( !gmx_leaf_shadows.GetBool() )
			constants.mode[3] = 0.0f;
		CVkTexture *pCascades[GMX_SUN_CASCADES];
		for ( int i = 0; i < GMX_SUN_CASCADES && cascades; i++ )
			pCascades[i] = VkTexture( static_cast<IDirect3DBaseTexture9 *>( cascades[i] ) );
		s_pDevice->SetGmxSun( constants, cascades ? pCascades : nullptr );
	}

	void SetGround( const GmxGroundConstants *ground ) override
	{
		if ( Drawing() )
			s_pDevice->SetGmxGround( ground );
	}

	void SetGlow( const GmxGlowConstants *glow, void *mask ) override
	{
		if ( Drawing() )
			s_pDevice->SetGmxGlow( glow, mask ? VkTexture( static_cast<IDirect3DTexture9 *>( mask ) ) : nullptr );
	}

	void *TextureNamed( const char *name ) override
	{
		CVkTexture *pTexture = GmxFindTexture( name );
		if ( !pTexture )
			return nullptr;
		pTexture->AddRef();
		return static_cast<IDirect3DTexture9 *>( D3D9Texture::Wrap( pTexture ) );
	}

	float GlowAmount() override
	{
		return gmx_glow_amount.GetFloat();
	}

	void SetLampList( const GmxLampKind *kinds, int kindCount, const GmxLamp *lamps, int lampCount, const GmxLampCell *cells, int cellCount ) override
	{
		if ( Drawing() )
			s_pDevice->SetLampList( kinds, kindCount, lamps, lampCount, cells, cellCount );
	}

	void SetLamps( const GmxLampView *view ) override
	{
		if ( Drawing() )
			s_pDevice->SetLamps( view );
	}

	float LampAmount() override
	{
		return gmx_lamp_amount.GetFloat();
	}

	void SetGlowWalls( const GmxGlowLight *lights, int lightCount, const GmxGlowWalls *walls, int wallCount, const GmxLightChange *changes, int changeCount ) override
	{
		if ( Drawing() )
			s_pDevice->SetGlowWalls( lights, lightCount, walls, wallCount, changes, changeCount );
	}

	float GlowLight() override
	{
		return gmx_glow_light.GetFloat();
	}

	void SetStreet( bool street ) override
	{
		if ( Drawing() )
			s_pDevice->SetStreet( street );
	}

	bool LampHeads() override
	{
		return gmx_lamp_heads.GetBool();
	}

	void BeginLampShadow( void *depth ) override
	{
		if ( Drawing() )
			s_pDevice->BeginLampShadow( VkTexture( static_cast<IDirect3DTexture9 *>( depth ) ) );
	}

	void EndLampShadow( int map, float nearest, float farthest, bool moves ) override
	{
		if ( Drawing() )
			s_pDevice->EndLampShadow( map, nearest, farthest, moves );
	}

	int LampShadowSide() override
	{
		return GMX_LAMP_SHADOW_TEXELS;
	}

	void SetLampShadows( const GmxLampShadow *lamps, int count ) override
	{
		if ( Drawing() )
			s_pDevice->SetLampShadows( lamps, count );
	}

	void SetLampAmounts( const GmxLampAmount *amounts, int count, const GmxLightChange *changes, int changeCount ) override
	{
		if ( Drawing() )
			s_pDevice->SetLampAmounts( amounts, count, changes, changeCount );
	}

	int LampShadows() override
	{
		return gmx_lamp_shadows.GetInt();
	}

	void LampsForShaders( int sampler ) override
	{
		if ( Drawing() )
			s_pDevice->LampsForShaders( sampler );
	}

	float DetailDistance() override
	{
		return gmx_detail_distance.GetFloat();
	}

	int SunQuality() override
	{
		return gmx_sun_quality.GetInt();
	}

	bool SunForShaders( GmxSunConstants &sun, int firstSampler ) override
	{
		memset( &sun, 0, sizeof( sun ) );
		if ( !Drawing() )
			return false;
		GmxSun_t constants;
		const bool bCascades = s_pDevice->GmxSunForShaders( constants, firstSampler );
		memcpy( &sun, &constants, sizeof( sun ) );
		return bCascades;
	}

	bool MakeWorldMesh( const void *vertices, int vertexCount, bool bump, const unsigned int *indices, int indexCount, const GmxWorldPiece *pieces, int pieceCount, GmxWorldMesh &mesh ) override
	{
		mesh = {};
		return Drawing() && s_pDevice->MakeWorldMesh( vertices, vertexCount, bump, indices, indexCount, pieces, pieceCount, mesh );
	}

	void FreeWorldMesh( const GmxWorldMesh &mesh ) override
	{
		if ( Drawing() )
			s_pDevice->FreeWorldMesh( mesh );
	}

	void SetWorldDraws( const GmxWorldDraw *draws, int count ) override
	{
		if ( Drawing() )
			s_pDevice->SetWorldDraws( draws, count );
	}

	bool MakeMarks( const GmxMark *marks, int count, GmxMarks &made ) override
	{
		made = {};
		return Drawing() && s_pDevice->MakeMarks( marks, count, made );
	}

	void FreeMarks( const GmxMarks &marks ) override
	{
		if ( Drawing() )
			s_pDevice->FreeMarks( marks );
	}

	void DrawMarks( const GmxMarkDraw *draws, int count ) override
	{
		if ( Drawing() )
			s_pDevice->DrawMarks( draws, count );
	}

	int SkyQuality() override
	{
		return gmx_sky_quality.GetInt();
	}

	void SetAir( const GmxAir *air ) override
	{
		if ( Drawing() )
			s_pDevice->SetAir( air, gmx_sky_quality.GetInt() );
	}

	void DrawAirSky( const float *view, const float *projection, float scale ) override
	{
		if ( !Drawing() )
			return;
		GmxCommitViewport();
		s_pDevice->DrawAirSky( view, projection, scale );
	}

	void DrawClouds( const GmxClouds &clouds, const float *view, const float *projection, float scale ) override
	{
		if ( !Drawing() )
			return;
		GmxCommitViewport();
		s_pDevice->DrawClouds( clouds, view, projection, scale );
	}

	int WaterQuality() override
	{
		return gmx_water_quality.GetInt();
	}

	float KeptShare() override
	{
		return GmxKeptShare();
	}

	float ViewDistance() override
	{
		return GmxViewEnd();
	}

	float MeshDetail() override
	{
		return gmx_mesh_detail.GetFloat();
	}

	void SetUnderWater() override
	{
		if ( Drawing() )
			s_pDevice->SetUnderWater( true );
	}

	void SetWaterFromUnder( bool on ) override
	{
		if ( Drawing() )
			s_pDevice->SetWaterFromUnder( on );
	}

	void StartQuality() override;
	bool QualityPicked( const char *setting, float *value ) override;

	bool Card( char *name, int nameSize, long long *memory ) override
	{
		if ( !Drawing() )
			return false;
		V_strncpy( name, s_pDevice->Props().deviceName, nameSize );
		*memory = CardMemory();
		return true;
	}

	bool WaterShaders() override
	{
		return gmx_water_shaders.GetBool();
	}

	int MakeWaterShader( const char *name, const char *text ) override
	{
		return WaterShaderNumber( name, text );
	}

	bool MakeWaterMesh( const GmxWaterCorner *corners, int cornerCount, const unsigned int *indices, int indexCount, GmxWorldMesh &mesh ) override
	{
		mesh = {};
		return Drawing() && s_pDevice->MakeWaterMesh( corners, cornerCount, indices, indexCount, mesh );
	}

	void DrawWater( const GmxWater &water, const float *view, const float *projection, float scale ) override
	{
		if ( !Drawing() )
			return;
		GmxCommitViewport();
		s_pDevice->DrawWater( water, view, projection, scale );
	}

	void *MakeMaterial( void *materials, const char *name, const char *text ) override
	{
		// the material keeps it
		KeyValues *pKeys = new KeyValues( name );
		if ( pKeys->LoadFromBuffer( name, text ) )
			return static_cast<IMaterialSystem *>( materials )->CreateMaterial( name, pKeys );
		pKeys->deleteThis();
		return nullptr;
	}

	void SetPlainLook( const GmxPlainLook *look ) override
	{
		if ( Drawing() )
			s_pDevice->SetPlainLook( look );
	}

	void SetDepthNearer( float share ) override
	{
		if ( Drawing() )
			s_pDevice->SetDepthNearer( share );
	}

	bool CullsWorld() override
	{
		return Drawing() && s_pDevice->CullsWorld();
	}

	void CullWorld( const GmxWorldDraw *draws, int count, const float *toClip, bool bent ) override
	{
		if ( Drawing() )
			s_pDevice->CullWorld( draws, count, toClip, bent );
	}

	void CullWorldAgain() override
	{
		if ( Drawing() )
			s_pDevice->CullWorldAgain();
	}

	bool PlantsReady() override
	{
		return Drawing() && s_pDevice->PlantsReady();
	}

	void SetPlantModels( const GmxPlantModel *models, int modelCount, const GmxPlantPart *parts, int partCount ) override
	{
		if ( Drawing() )
			s_pDevice->SetPlantModels( models, modelCount, parts, partCount );
	}

	void CullPlants( const GmxPlantCell *cells, int count, const GmxPlantView &view ) override
	{
		if ( Drawing() )
			s_pDevice->CullPlants( cells, count, view );
	}

	void SetPlantDraws( int batch ) override
	{
		if ( Drawing() )
			s_pDevice->SetPlantDraws( batch );
	}

	bool VideoMemory( long long *used, long long *budget ) override
	{
		if ( !Drawing() )
			return false;
		VmaBudget budgets[VK_MAX_MEMORY_HEAPS] = {};
		vmaGetHeapBudgets( s_pDevice->Allocator(), budgets );
		const VkPhysicalDeviceMemoryProperties *pMemory = nullptr;
		vmaGetMemoryProperties( s_pDevice->Allocator(), &pMemory );
		*used = *budget = 0;
		for ( uint32_t i = 0; i < pMemory->memoryHeapCount; i++ )
		{
			if ( !( pMemory->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) )
				continue;
			*used += (long long)budgets[i].usage;
			*budget += (long long)budgets[i].budget;
		}
		return true;
	}

	void GpuTiming( bool on, bool shaders ) override
	{
		if ( Drawing() )
			s_pDevice->GpuTiming( on, shaders );
	}

	void GpuTimer( int part, bool end ) override
	{
		if ( Drawing() && part >= 0 && part < GMX_GPU_PARTS )
			s_pDevice->GpuStamp( part, end );
	}

	bool GpuFrameDone( GmxGpuFrame &frame ) override
	{
		return Drawing() && s_pDevice->GpuFrameDone( frame );
	}

	void SetSpace( const unsigned short *sides, int size ) override
	{
		if ( Drawing() )
			s_pDevice->SetSpace( sides, size );
	}

	void SetHdrMap( bool ( *isHdr )() ) override
	{
		SetGmxHdrMap( isHdr );
	}

	bool TextureLetGo( void *texture ) override
	{
		return VkTexture( static_cast<IDirect3DTexture9 *>( texture ) )->m_bLetGo;
	}

	bool VulkanVersions( int installed[2], int card[2] ) override
	{
		uint32_t nInstalled = 0;
		if ( !Drawing() || vkEnumerateInstanceVersion( &nInstalled ) != VK_SUCCESS )
			return false;
		const uint32_t nCard = s_pDevice->Props().apiVersion;
		installed[0] = VK_API_VERSION_MAJOR( nInstalled );
		installed[1] = VK_API_VERSION_MINOR( nInstalled );
		card[0] = VK_API_VERSION_MAJOR( nCard );
		card[1] = VK_API_VERSION_MINOR( nCard );
		return true;
	}

	bool NarrowsReflections() override
	{
		return gmx_narrow_reflections.GetBool() && Plat_FloatTime() - s_flReflectionUsed > REFLECTION_KEEP;
	}

	void SetHazeByVertex( bool byVertex ) override
	{
		if ( Drawing() )
			s_pDevice->SetHazeByVertex( byVertex );
	}

	void CountSeen( bool end ) override
	{
		if ( Drawing() )
			s_pDevice->CountSeen( end );
	}

	long long Seen() override
	{
		return Drawing() ? s_pDevice->Seen() : -1;
	}

	int GpuPasses( GmxGpuPass *passes, int max ) override
	{
		return Drawing() ? s_pDevice->GpuPasses( passes, max ) : 0;
	}

	int MemoryHeaps( GmxMemoryHeap *heaps, int max ) override
	{
		if ( !Drawing() )
			return 0;
		VmaBudget budgets[VK_MAX_MEMORY_HEAPS] = {};
		vmaGetHeapBudgets( s_pDevice->Allocator(), budgets );
		const VkPhysicalDeviceMemoryProperties *pMemory = nullptr;
		vmaGetMemoryProperties( s_pDevice->Allocator(), &pMemory );
		int count = (int)pMemory->memoryHeapCount;
		for ( int i = 0; i < count && i < max; i++ )
		{
			GmxMemoryHeap &heap = heaps[i];
			heap.used = (long long)budgets[i].usage;
			heap.budget = (long long)budgets[i].budget;
			heap.allocated = (long long)budgets[i].statistics.allocationBytes;
			heap.allocations = (int)budgets[i].statistics.allocationCount;
			heap.blocks = (int)budgets[i].statistics.blockCount;
			heap.blockBytes = (long long)budgets[i].statistics.blockBytes;
			heap.deviceLocal = ( pMemory->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) != 0;
		}
		return count;
	}
};

static bool s_bPicking = false;

static void PickQuality()
{
	int nCount;
	const QualityPick_t *pPicks = QualityPicks( nCount );
	const QualityCard_t card = ThisCard();
	s_bPicking = true;
	for ( int i = 0; i < nCount; i++ )
	{
		ConVar *pSetting = g_pCVar->FindVar( pPicks[i].pSetting );
		if ( !pSetting )
			continue;
		// a float is saved as 2.000000
		const float flPick = pPicks[i].flValues[card];
		if ( flPick == (int)flPick )
			pSetting->SetValue( (int)flPick );
		else
			pSetting->SetValue( flPick );
	}
	s_bPicking = false;
}

// someone set one in the console
static void QualityChanged( IConVar *pSetting, const char *, float )
{
	if ( s_bPicking || gmx_automatic_quality.GetInt() != 1 || !Drawing() )
		return;
	const QualityPick_t *pPick = QualityPickFor( pSetting->GetName() );
	if ( pPick && ConVarRef( pSetting ).GetFloat() != pPick->flValues[ThisCard()] )
		gmx_automatic_quality.SetValue( 0 );
}

static void AutomaticQualityChanged( IConVar *, const char *, float )
{
	if ( gmx_automatic_quality.GetInt() == 1 && Drawing() )
		PickQuality();
}

bool CGmxShaderApi::QualityPicked( const char *setting, float *value )
{
	const QualityPick_t *pPick = QualityPickFor( setting );
	if ( !pPick || !Drawing() )
		return false;
	*value = pPick->flValues[ThisCard()];
	return true;
}

void CGmxShaderApi::StartQuality()
{
	static bool s_bStarted = false;
	if ( s_bStarted || !Drawing() )
		return;
	s_bStarted = true;

	int nCount;
	const QualityPick_t *pPicks = QualityPicks( nCount );
	bool bOwn = false;
	for ( int i = 0; i < nCount; i++ )
	{
		if ( ConVar *pSetting = g_pCVar->FindVar( pPicks[i].pSetting ) )
		{
			bOwn |= pSetting->GetFloat() != V_atof( pSetting->GetDefault() );
			pSetting->InstallChangeCallback( QualityChanged );
		}
	}
	// what a player had already chosen stays
	if ( gmx_automatic_quality.GetInt() < 0 )
		gmx_automatic_quality.SetValue( bOwn ? 0 : 1 );
	gmx_automatic_quality.InstallChangeCallback( AutomaticQualityChanged );
	AutomaticQualityChanged( nullptr, nullptr, 0.0f );
}

static_assert( sizeof( GmxSunConstants ) == sizeof( GmxSun_t ), "GmxSunConstants is GmxSun_t" );

static CGmxShaderApi s_GmxShaderApi;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CGmxShaderApi, IGmxShaderApi, GMX_SHADERAPI_INTERFACE_VERSION, s_GmxShaderApi );
