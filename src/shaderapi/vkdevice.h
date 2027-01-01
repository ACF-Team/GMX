// The Vulkan side of shaderapivk13. CVkAdapters stands in for IDirect3D9 and CVkDevice for
// IDirect3DDevice9, but only with the calls the shaderapi makes. Same method names as D3D9
// so the forked code reads the same, D3D enums are kept as the state values.

#pragma once

#include <atomic>
#include <windows.h>
#include <d3d9types.h>
#include <d3d9caps.h>
#include <dxgi.h>
#include <vulkan/vulkan.h>
#include <string>

#include "tier1/utlvector.h"
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>
#include "vkdxso.h"
#include "gmx_shaderapi.h"

VK_DEFINE_HANDLE( VmaAllocator )
VK_DEFINE_HANDLE( VmaAllocation )
VK_DEFINE_HANDLE( VmaVirtualBlock )
VK_DEFINE_NON_DISPATCHABLE_HANDLE( VmaVirtualAllocation )

class CVkDevice;
class CVkTexture;

// d3d9.h's error codes, without d3d9.h
#ifndef D3DERR_INVALIDCALL
#define _FACD3D 0x876
#define MAKE_D3DHRESULT( code ) MAKE_HRESULT( 1, _FACD3D, code )
#define MAKE_D3DSTATUS( code ) MAKE_HRESULT( 0, _FACD3D, code )
#define D3D_OK S_OK
#define D3DERR_WRONGTEXTUREFORMAT MAKE_D3DHRESULT(2072)
#define D3DERR_UNSUPPORTEDCOLOROPERATION MAKE_D3DHRESULT(2073)
#define D3DERR_UNSUPPORTEDCOLORARG MAKE_D3DHRESULT(2074)
#define D3DERR_UNSUPPORTEDALPHAOPERATION MAKE_D3DHRESULT(2075)
#define D3DERR_UNSUPPORTEDALPHAARG MAKE_D3DHRESULT(2076)
#define D3DERR_TOOMANYOPERATIONS MAKE_D3DHRESULT(2077)
#define D3DERR_CONFLICTINGTEXTUREFILTER MAKE_D3DHRESULT(2078)
#define D3DERR_UNSUPPORTEDFACTORVALUE MAKE_D3DHRESULT(2079)
#define D3DERR_CONFLICTINGRENDERSTATE MAKE_D3DHRESULT(2081)
#define D3DERR_UNSUPPORTEDTEXTUREFILTER MAKE_D3DHRESULT(2082)
#define D3DERR_CONFLICTINGTEXTUREPALETTE MAKE_D3DHRESULT(2086)
#define D3DERR_DRIVERINTERNALERROR MAKE_D3DHRESULT(2087)
#define D3DERR_NOTFOUND MAKE_D3DHRESULT(2150)
#define D3DERR_MOREDATA MAKE_D3DHRESULT(2151)
#define D3DERR_DEVICELOST MAKE_D3DHRESULT(2152)
#define D3DERR_DEVICENOTRESET MAKE_D3DHRESULT(2153)
#define D3DERR_NOTAVAILABLE MAKE_D3DHRESULT(2154)
#define D3DERR_OUTOFVIDEOMEMORY MAKE_D3DHRESULT(380)
#define D3DERR_INVALIDDEVICE MAKE_D3DHRESULT(2155)
#define D3DERR_INVALIDCALL MAKE_D3DHRESULT(2156)
#define D3DERR_DRIVERINVALIDCALL MAKE_D3DHRESULT(2157)
#define D3DERR_WASSTILLDRAWING MAKE_D3DHRESULT(540)
#define D3DOK_NOAUTOGEN MAKE_D3DSTATUS(2159)
#define D3DERR_DEVICEREMOVED MAKE_D3DHRESULT(2160)
#define S_NOT_RESIDENT MAKE_D3DSTATUS(2165)
#define S_RESIDENT_IN_SHARED_MEMORY MAKE_D3DSTATUS(2166)
#define S_PRESENT_MODE_CHANGED MAKE_D3DSTATUS(2167)
#define S_PRESENT_OCCLUDED MAKE_D3DSTATUS(2168)
#define D3DERR_DEVICEHUNG MAKE_D3DHRESULT(2164)
#define D3DERR_UNSUPPORTEDOVERLAY MAKE_D3DHRESULT(2171)
#define D3DERR_UNSUPPORTEDOVERLAYFORMAT MAKE_D3DHRESULT(2172)
#define D3DERR_CANNOTPROTECTCONTENT MAKE_D3DHRESULT(2173)
#define D3DERR_UNSUPPORTEDCRYPTO MAKE_D3DHRESULT(2174)
#define D3DERR_PRESENT_STATISTICS_DISJOINT MAKE_D3DHRESULT(2180)
#define D3DADAPTER_DEFAULT 0
#define D3DENUM_WHQL_LEVEL 0x00000002L
#define D3DCREATE_FPU_PRESERVE 0x00000002L
#define D3DCREATE_MULTITHREADED 0x00000004L
#define D3DCREATE_PUREDEVICE 0x00000010L
#define D3DCREATE_SOFTWARE_VERTEXPROCESSING 0x00000020L
#define D3DCREATE_HARDWARE_VERTEXPROCESSING 0x00000040L
#define D3DCREATE_MIXED_VERTEXPROCESSING 0x00000080L
#define D3DSGR_NO_CALIBRATION 0x00000000L
#define D3DSGR_CALIBRATE 0x00000001L
#define D3DCURSOR_IMMEDIATE_UPDATE 0x00000001L
#endif

// NVIDIA/ATI fourcc formats d3d9 drivers answer for
#define VKFMT_NULL ( (D3DFORMAT)MAKEFOURCC( 'N', 'U', 'L', 'L' ) )
#define VKFMT_INTZ ( (D3DFORMAT)MAKEFOURCC( 'I', 'N', 'T', 'Z' ) )
// D24S8 and D24X8 for a depth surface, kept as float and 1 at the near plane. Nothing reads those as textures
#define VKFMT_RD32S8 ( (D3DFORMAT)MAKEFOURCC( 'R', 'D', '3', 'S' ) )
#define VKFMT_RD32 ( (D3DFORMAT)MAKEFOURCC( 'R', 'D', '3', '2' ) )
#define VKFMT_RAWZ ( (D3DFORMAT)MAKEFOURCC( 'R', 'A', 'W', 'Z' ) )
#define VKFMT_DF16 ( (D3DFORMAT)MAKEFOURCC( 'D', 'F', '1', '6' ) )
#define VKFMT_DF24 ( (D3DFORMAT)MAKEFOURCC( 'D', 'F', '2', '4' ) )
#define VKFMT_ATI1N ( (D3DFORMAT)MAKEFOURCC( 'A', 'T', 'I', '1' ) )
#define VKFMT_ATI2N ( (D3DFORMAT)MAKEFOURCC( 'A', 'T', 'I', '2' ) )

//-----------------------------------------------------------------------------
// Formats
//-----------------------------------------------------------------------------
struct VkFormatInfo_t
{
	D3DFORMAT d3d;
	VkFormat format;
	VkFormat srgb;			// VK_FORMAT_UNDEFINED if there's no srgb twin
	VkComponentMapping swizzle;
	int bytesPerBlock;
	int blockSize;			// 1 for uncompressed, 4 for BC
	bool depth, stencil;
	bool reversed;			// depth is 1 at the near plane, 0 at the far one
};

const VkFormatInfo_t *VkFormatInfo( D3DFORMAT fmt );
/// The 24-bit depth formats are kept as float, before anything is made
void VkUseFloatDepth( bool bUse );

//-----------------------------------------------------------------------------
// Refcounted base, D3D9 style lifetime without COM
//-----------------------------------------------------------------------------
// The device and its resources are reached from more than one thread: the game loads textures and models on its main
// thread while the render thread draws, as d3d9 allows a D3DCREATE_MULTITHREADED device. Every entry point takes this
class CVkMutex
{
public:
	void lock()
	{
		const DWORD nThread = GetCurrentThreadId();
		if ( m_nOwner.load( std::memory_order_relaxed ) != nThread )
		{
			AcquireSRWLockExclusive( &m_Lock );
			m_nOwner.store( nThread, std::memory_order_relaxed );
		}
		m_nDepth++;
	}
	void unlock()
	{
		if ( --m_nDepth )
			return;
		m_nOwner.store( 0, std::memory_order_relaxed );
		ReleaseSRWLockExclusive( &m_Lock );
	}

private:
	SRWLOCK m_Lock = SRWLOCK_INIT;
	std::atomic<DWORD> m_nOwner = 0;
	int m_nDepth = 0;
};
extern CVkMutex g_VkMutex;
#define VK_LOCK() std::lock_guard<CVkMutex> vkLock( g_VkMutex )

/// World meshes are filled outside VK_LOCK, by several threads. One that takes the device apart takes this first, alone
extern std::shared_mutex g_VkFilling;

class CVkResource
{
public:
	virtual ULONG AddRef();
	virtual ULONG Release();

protected:
	CVkResource() : m_nRef( 1 ) {}
	virtual ~CVkResource() {}

private:
	ULONG m_nRef;
};

//-----------------------------------------------------------------------------
// One VkImage, 2D, cube or volume. Systemmem/scratch ones only live in host memory.
//-----------------------------------------------------------------------------
class CVkSurface;

class CVkTexture : public CVkResource
{
public:
	/// The material system deleted it
	std::atomic<bool> m_bLetGo = false;

	D3DRESOURCETYPE GetType() const { return m_Type; }
	DWORD GetLevelCount() const;
	HRESULT GetLevelDesc( UINT level, D3DSURFACE_DESC *pDesc );
	HRESULT GetLevelDesc( UINT level, D3DVOLUME_DESC *pDesc );

	HRESULT GetSurfaceLevel( UINT level, CVkSurface **ppSurface );
	HRESULT GetCubeMapSurface( D3DCUBEMAP_FACES face, UINT level, CVkSurface **ppSurface );

	HRESULT LockRect( UINT level, D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags );
	HRESULT UnlockRect( UINT level );
	HRESULT LockRect( D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags );
	HRESULT UnlockRect( D3DCUBEMAP_FACES face, UINT level );
	HRESULT LockBox( UINT level, D3DLOCKED_BOX *pLocked, const D3DBOX *pBox, DWORD flags );
	HRESULT UnlockBox( UINT level );

	void GenerateMipSubLevels();
	DWORD SetPriority( DWORD priority ) { return 0; }

	// Vulkan side
	D3DFORMAT Format() const { return m_Format; }
	const VkFormatInfo_t *Info() const { return m_pInfo; }
	UINT Width( UINT level = 0 ) const;
	UINT Height( UINT level = 0 ) const;
	UINT Depth( UINT level = 0 ) const;
	UINT Layers() const { return m_Type == D3DRTYPE_CUBETEXTURE ? 6 : 1; }
	bool IsHostOnly() const { return m_Image == VK_NULL_HANDLE && !m_bUnused; }
	VkImage Image() { return Need() ? m_Image : VK_NULL_HANDLE; }
	VkImageView View( bool bSRGB ) { return m_View[bSRGB] ? m_View[bSRGB] : MakeView( bSRGB ); }
	VkImageView AttachmentView( UINT layer, UINT level, bool bSRGB );
	VkImageAspectFlags Aspect() const;
	CVkSurface *Surface( UINT layer, UINT level );

	// whole image layout, every barrier moves all subresources
	VkImageLayout m_Layout;

	// host copy for systemmem surfaces, also what Lock writes into before upload
	unsigned char *HostLevel( UINT layer, UINT level, UINT *pPitch, UINT *pSlicePitch );
	void FreeHost();

private:
	friend class CVkDevice;
	friend class CVkSurface;
	CVkTexture( CVkDevice *pDevice );
	~CVkTexture();

	HRESULT Lock( UINT layer, UINT level, const RECT *pRect, const D3DBOX *pBox, DWORD flags, void **ppBits, INT *pPitch, INT *pSlicePitch );
	HRESULT Unlock( UINT layer, UINT level );
	VkImageView MakeView( bool bSRGB );
	size_t LevelSize( UINT level, UINT *pPitch, UINT *pSlicePitch ) const;
	bool Allocate();
	bool Need();
	// what a lost device had, and the same on a new one (vklost.cpp)
	void Drop();
	void Restore();

	CVkDevice *m_pDevice;
	D3DRESOURCETYPE m_Type;
	D3DFORMAT m_Format;
	const VkFormatInfo_t *m_pInfo;
	D3DPOOL m_Pool;
	DWORD m_Usage;
	UINT m_nWidth, m_nHeight, m_nDepth, m_nLevels;
	D3DMULTISAMPLE_TYPE m_MultiSample;
	bool m_bAutoGen;
	bool m_bUnused;								// one to draw into that nothing was drawn into yet has no memory
	bool m_bCleared;							// it's to be m_ClearedTo when it gets some
	VkClearValue m_ClearedTo;

	VkImage m_Image;
	VmaAllocation m_Allocation;
	VkImageView m_View[2];
	CUtlVector<VkImageView> m_AttachmentViews;	// layer * levels * 2 (srgb)
	CUtlVector<CVkSurface *> m_Surfaces;		// layer * levels, made on first ask

	// systemmem copy, or the staging data of a lock in flight
	CUtlVector<unsigned char> m_Host;
	unsigned char *m_pExternalHost;			// d3d9ex systemmem textures can wrap the caller's memory
	CUtlVector<size_t> m_HostOffsets;			// per layer * level
	unsigned int m_HostStale[6];				// levels per layer the image has something newer of
	int m_nHost;								// in the device's m_Hosts, or -1
	int m_nMade;								// in its m_Textures
	int m_nHostLocks;
	double m_flHostUse;
	unsigned int m_LockedMask[6];				// levels locked per layer
	DWORD m_LockFlags[6][16];
	D3DBOX m_LockRegion[6][16];
};

//-----------------------------------------------------------------------------
// A mip/face of a texture. Standalone render targets and depth buffers own their texture.
//-----------------------------------------------------------------------------
// d3d9 hands out the same surface object every time and its refcount is the texture's,
// the shaderapi compares surfaces by pointer
class CVkSurface : public CVkResource
{
public:
	ULONG AddRef() override { return m_pTexture->AddRef(); }
	ULONG Release() override { return m_pTexture->Release(); }

	HRESULT GetDesc( D3DSURFACE_DESC *pDesc );
	HRESULT LockRect( D3DLOCKED_RECT *pLocked, const RECT *pRect, DWORD flags );
	HRESULT UnlockRect();

	CVkTexture *Texture() const { return m_pTexture; }
	UINT Layer() const { return m_nLayer; }
	UINT Level() const { return m_nLevel; }
	UINT Width() const { return m_pTexture->Width( m_nLevel ); }
	UINT Height() const { return m_pTexture->Height( m_nLevel ); }

private:
	friend class CVkDevice;
	friend class CVkTexture;
	CVkSurface( CVkTexture *pTexture, UINT layer, UINT level );
	~CVkSurface() {}

	CVkTexture *m_pTexture;
	UINT m_nLayer, m_nLevel;
};

//-----------------------------------------------------------------------------
// Vertex or index buffer
//-----------------------------------------------------------------------------
class CVkBuffer : public CVkResource
{
public:
	HRESULT Lock( UINT offset, UINT size, void **ppData, DWORD flags );
	HRESULT Unlock();
	HRESULT GetDesc( D3DVERTEXBUFFER_DESC *pDesc );
	HRESULT GetDesc( D3DINDEXBUFFER_DESC *pDesc );

	VkBuffer Buffer() const { return m_Buffer; }
	D3DFORMAT IndexFormat() const { return m_Format; }
	UINT Size() const { return m_nSize; }

private:
	friend class CVkDevice;
	CVkBuffer( CVkDevice *pDevice );
	~CVkBuffer();

	bool Allocate();
	void Drop();
	void Restore();

	CVkDevice *m_pDevice;
	int m_nMade;			// in its m_Buffers
	bool m_bIndex;
	D3DFORMAT m_Format;
	DWORD m_Usage, m_FVF;
	D3DPOOL m_Pool;
	UINT m_nSize;
	VkBuffer m_Buffer;
	VmaAllocation m_Allocation;
	unsigned char *m_pMapped;
	int m_nLocks;
	// not D3DUSAGE_DYNAMIC: in video memory the CPU can't see, locks get m_pShadow and the unlock uploads what they spanned.
	// One that hasn't been locked in a while has none, the next lock reads it back
	bool m_bStatic;
	unsigned char *m_pShadow;
	double m_flShadowUse;
	int m_nShadow;			// in the device's m_Shadows
	bool MakeShadow( bool bRead );
	void FreeShadow();
	UINT m_nDirtyFrom, m_nDirtyTo;

public:
	// last submission that read it, set when a draw binds it
	uint64_t m_nLastUse;
};

//-----------------------------------------------------------------------------
// DX9 shader bytecode, translated when it gets used
//-----------------------------------------------------------------------------
class CVkShader : public CVkResource
{
public:
	bool IsPixelShader() const { return m_bPixel; }
	const DWORD *Bytecode() const { return m_Code.Base(); }
	int BytecodeDwords() const { return m_Code.Count(); }
	const DxsoShaderInfo_t &Info() const { return m_Info; }
	uint64_t Id() const { return m_nId; }
	uint32_t Samplers() const { return m_nSamplers; }		// a bit each
	int Constants() const { return m_nConstants; }			// it reads float ones from c0 up to this

	// translated + compiled on first use of each variant, null if that failed
	VkShaderModule Module( const DxsoVariant_t &variant );

	// native ones come from stdshader, their combo is in the specialization constants
	bool IsNative() const { return m_pNative != nullptr; }
	// combo values plus what's decided per draw, null for a shader that has none
	struct SpecData_t
	{
		VkSpecializationMapEntry entries[68];
		int32_t values[68];
		VkSpecializationInfo info;
	};
	const VkSpecializationInfo *SpecInfo( SpecData_t &data, bool bAir, int nGlow = 0, int nLamps = 0, bool bWhole = false ) const;
	uint32_t NativeReads() const;
	const struct NativeShaderVariant_t *NativeVariant( uint32_t depthSamplers ) const;
	const char *NativeName() const;
	// LightmappedGeneric's, which gmx_glow.slang adds to
	bool Glows() const { return m_bGlows; }
	// The ones gmx_lamps.slang adds to
	bool TakesLamps() const { return m_bLamps; }
	// 1: it isn't hazed, what it reads already is or it isn't of the view's. 2: the same, but it goes by the air's light
	int OwnAir() const;

private:
	friend class CVkDevice;
	CVkShader( CVkDevice *pDevice, bool bPixel, const DWORD *pFunction );
	CVkShader( CVkDevice *pDevice, const struct NativeShader_t *pNative, int nCombo );
	~CVkShader();

	struct Variant_t
	{
		DxsoVariant_t key;
		VkShaderModule module, whole;	// whole: without its discards, null when that's not known to be the same
	};

	void Drop();

	CVkDevice *m_pDevice;
	int m_nMade;			// in its m_Shaders
	bool m_bPixel;
	uint64_t m_nId;
	CUtlVector<DWORD> m_Code;
	DxsoShaderInfo_t m_Info;
	uint32_t m_nSamplers = 0;
	int m_nConstants = 0;
	bool m_bValid;
	CUtlVector<Variant_t> m_Variants;

	const struct NativeShader_t *m_pNative = nullptr;
	const struct NativeShaderVariant_t *m_pNativeVariant = nullptr;
	CUtlVector<int32_t> m_SpecValues;
	const struct NativeShaderVariant_t *m_pModuleOf = nullptr;	// what m_Module was made from
	bool m_bModuleWhole = false;
	VkShaderModule m_Module = VK_NULL_HANDLE;
	bool DiscardsWhole( const struct NativeShaderVariant_t *pVariant );
	int m_nDiscardsWhole[2] = { -1, -1 };	// whether it discards without an alpha test, for m_pNativeVariant and its depth compile. -1 not known yet
	mutable int m_nOwnAir = -1;		// not known yet
	bool m_bGlows = false, m_bLamps = false;
};

class CVkVertexDecl : public CVkResource
{
public:
	const D3DVERTEXELEMENT9 *Elements() const { return m_Elements.Base(); }
	int ElementCount() const { return m_Elements.Count(); }
	uint64_t Id() const { return m_nId; }

private:
	friend class CVkDevice;
	CVkVertexDecl( const D3DVERTEXELEMENT9 *pElements );
	~CVkVertexDecl() {}

	uint64_t m_nId;
	CUtlVector<D3DVERTEXELEMENT9> m_Elements;
};

class CVkQuery : public CVkResource
{
public:
	HRESULT Issue( DWORD flags );
	HRESULT GetData( void *pData, DWORD size, DWORD flags );
	void Wait( uint64_t nanoseconds );	// for the submission it finishes with, that long at most
	D3DQUERYTYPE GetType() const { return m_Type; }

private:
	friend class CVkDevice;
	CVkQuery( CVkDevice *pDevice, D3DQUERYTYPE type );
	~CVkQuery();
	void Drop();

	CVkDevice *m_pDevice;
	int m_nMade;				// in its m_Queries
	D3DQUERYTYPE m_Type;
	uint64_t m_nSubmission;		// event and occlusion queries finish when this submission does
	bool m_bIssued, m_bBegun;

	// a d3d9 occlusion query can span render target changes, Vulkan's can't leave a
	// rendering scope, so it gets a pool slot per scope and the counts add up
	CUtlVector<uint32_t> m_Slots;
	bool m_bSlotOpen;
};

//-----------------------------------------------------------------------------
// IDirect3D9's job: adapters, caps, format support
//-----------------------------------------------------------------------------
class CVkAdapters
{
public:
	bool Init();
	void Shutdown();

	VkInstance Instance() const { return m_Instance; }
	VkPhysicalDevice PhysicalDevice( UINT adapter ) const { return m_Adapters[adapter].physical; }
	uint32_t QueueFamily( UINT adapter ) const { return m_Adapters[adapter].queueFamily; }
	const VkPhysicalDeviceProperties &Props( UINT adapter ) const { return m_Adapters[adapter].props; }
	VkDeviceSize DeviceLocalBytes( UINT adapter ) const;
	bool ValidationEnabled() const { return m_bValidation; }
	// VK_EXT_full_screen_exclusive needs it
	bool HasSurfaceCaps2() const { return m_bSurfaceCaps2; }

	UINT GetAdapterCount() const { return m_Adapters.Count(); }
	HRESULT GetAdapterIdentifier( UINT adapter, DWORD flags, D3DADAPTER_IDENTIFIER9 *pIdent );
	HRESULT GetDeviceCaps( UINT adapter, D3DDEVTYPE type, D3DCAPS9 *pCaps );
	HRESULT GetAdapterDisplayMode( UINT adapter, D3DDISPLAYMODE *pMode );
	UINT GetAdapterModeCount( UINT adapter, D3DFORMAT format );
	HRESULT EnumAdapterModes( UINT adapter, D3DFORMAT format, UINT mode, D3DDISPLAYMODE *pMode );
	HRESULT CheckDeviceType( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, D3DFORMAT backBufferFormat, BOOL bWindowed );
	HRESULT CheckDeviceFormat( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, DWORD usage, D3DRESOURCETYPE rtype, D3DFORMAT format );
	HRESULT CheckDeviceMultiSampleType( UINT adapter, D3DDEVTYPE type, D3DFORMAT format, BOOL bWindowed, D3DMULTISAMPLE_TYPE samples, DWORD *pQualityLevels );
	HRESULT CheckDepthStencilMatch( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, D3DFORMAT rtFormat, D3DFORMAT dsFormat );

	HRESULT CreateDevice( UINT adapter, D3DDEVTYPE type, HWND hFocusWindow, DWORD flags, D3DPRESENT_PARAMETERS *pParams, CVkDevice **ppDevice );

private:
	struct Adapter_t
	{
		VkPhysicalDevice physical;
		VkPhysicalDeviceProperties props;
		VkPhysicalDeviceMemoryProperties memory;
		VkPhysicalDeviceIDProperties ids;
		uint32_t queueFamily;
		DXGI_ADAPTER_DESC1 dxgi;
		LARGE_INTEGER driverVersion;
		HMONITOR monitor;
		wchar_t outputName[32];
	};
	bool FormatSupported( UINT adapter, VkFormat format, VkFormatFeatureFlags features, VkImageType type, VkImageUsageFlags usage );

	VkInstance m_Instance = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT m_Messenger = VK_NULL_HANDLE;
	bool m_bValidation = false;
	bool m_bSurfaceCaps2 = false;
	CUtlVector<Adapter_t> m_Adapters;
};

//-----------------------------------------------------------------------------
// IDirect3DDevice9's job
//-----------------------------------------------------------------------------
class CVkDevice
{
public:
	ULONG Release();

	HRESULT TestCooperativeLevel() { return m_bLost ? D3DERR_DEVICENOTRESET : D3D_OK; }
	HRESULT Reset( D3DPRESENT_PARAMETERS *pParams );
	// The driver crashed, or was updated or taken away: nothing's drawn until Reset makes another VkDevice
	bool IsLost() const { return m_bLost; }
	// what a Vulkan call gave, which can be that the device is lost
	VkResult Said( VkResult res );
	HRESULT Present( const RECT *pSourceRect, const RECT *pDestRect, HWND hDestWindowOverride, const RGNDATA *pDirtyRegion );
	// more windows Present can go to
	bool AddWindow( HWND hWnd );
	void RemoveWindow( HWND hWnd );
	HRESULT BeginScene() { return D3D_OK; }
	HRESULT EndScene() { return D3D_OK; }
	HRESULT EvictManagedResources() { return D3D_OK; }
	HRESULT ValidateDevice( DWORD *pNumPasses );
	void SetGammaRamp( UINT swapChain, DWORD flags, const D3DGAMMARAMP *pRamp );
	BOOL ShowCursor( BOOL bShow ) { return FALSE; }
	HRESULT GetDeviceCaps( D3DCAPS9 *pCaps );

	// resources
	HRESULT CreateTexture( UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkTexture **ppTexture, HANDLE *pShared );
	HRESULT CreateCubeTexture( UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkTexture **ppTexture, HANDLE *pShared );
	HRESULT CreateVolumeTexture( UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkTexture **ppTexture, HANDLE *pShared );
	HRESULT CreateRenderTarget( UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL bLockable, CVkSurface **ppSurface, HANDLE *pShared );
	HRESULT CreateDepthStencilSurface( UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL bDiscard, CVkSurface **ppSurface, HANDLE *pShared );
	HRESULT CreateOffscreenPlainSurface( UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool, CVkSurface **ppSurface, HANDLE *pShared );
	HRESULT CreateVertexBuffer( UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, CVkBuffer **ppBuffer, HANDLE *pShared );
	HRESULT CreateIndexBuffer( UINT length, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkBuffer **ppBuffer, HANDLE *pShared );
	HRESULT CreateVertexShader( const DWORD *pFunction, CVkShader **ppShader );
	HRESULT CreatePixelShader( const DWORD *pFunction, CVkShader **ppShader );
	HRESULT CreateVertexDeclaration( const D3DVERTEXELEMENT9 *pElements, CVkVertexDecl **ppDecl );
	HRESULT CreateQuery( D3DQUERYTYPE type, CVkQuery **ppQuery );
	HRESULT CreateNativeShader( const struct NativeShader_t *pNative, int nCombo, CVkShader **ppShader );
	VkShaderModule NativeModule( const struct NativeShader_t *pNative, const struct NativeShaderVariant_t *pVariant, bool bWhole );

	// copies
	HRESULT StretchRect( CVkSurface *pSrc, const RECT *pSrcRect, CVkSurface *pDst, const RECT *pDstRect, D3DTEXTUREFILTERTYPE filter );
	HRESULT GetRenderTargetData( CVkSurface *pRenderTarget, CVkSurface *pDest );
	HRESULT UpdateSurface( CVkSurface *pSrc, const RECT *pSrcRect, CVkSurface *pDst, const POINT *pDstPoint );
	HRESULT UpdateTexture( CVkTexture *pSrc, CVkTexture *pDst );
	HRESULT GetFrontBufferData( UINT swapChain, CVkSurface *pDest );

	// targets
	HRESULT SetRenderTarget( DWORD index, CVkSurface *pSurface );
	HRESULT GetRenderTarget( DWORD index, CVkSurface **ppSurface );
	HRESULT SetDepthStencilSurface( CVkSurface *pSurface );
	HRESULT GetDepthStencilSurface( CVkSurface **ppSurface );
	HRESULT Clear( DWORD count, const D3DRECT *pRects, DWORD flags, D3DCOLOR color, float z, DWORD stencil );
	HRESULT SetViewport( const D3DVIEWPORT9 *pViewport );
	HRESULT GetViewport( D3DVIEWPORT9 *pViewport );
	HRESULT SetScissorRect( const RECT *pRect );
	HRESULT GetScissorRect( RECT *pRect ) { *pRect = m_Scissor; return D3D_OK; }
	DWORD GetRenderState( D3DRENDERSTATETYPE state ) const { return (UINT)state < ARRAYSIZE( m_RenderStates ) ? m_RenderStates[state] : 0; }

	// state
	HRESULT SetRenderState( D3DRENDERSTATETYPE state, DWORD value );
	HRESULT SetSamplerState( DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value );
	HRESULT SetTextureStageState( DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value );
	HRESULT SetTexture( DWORD stage, CVkTexture *pTexture );
	HRESULT GetTexture( DWORD stage, CVkTexture **ppTexture );
	HRESULT SetTransform( D3DTRANSFORMSTATETYPE state, const D3DMATRIX *pMatrix );
	HRESULT SetLight( DWORD index, const D3DLIGHT9 *pLight );
	HRESULT LightEnable( DWORD index, BOOL bEnable );
	HRESULT SetMaterial( const D3DMATERIAL9 *pMaterial );
	HRESULT SetClipPlane( DWORD index, const float *pPlane );
	// the same one as the view has it, until the next SetClipPlane
	void SetClipPlaneInView( DWORD index, const float *pPlane );

	HRESULT SetVertexShader( CVkShader *pShader );
	HRESULT SetPixelShader( CVkShader *pShader );
	HRESULT SetVertexShaderConstantF( UINT start, const float *pData, UINT count );
	HRESULT SetVertexShaderConstantI( UINT start, const int *pData, UINT count );
	HRESULT SetVertexShaderConstantB( UINT start, const BOOL *pData, UINT count );
	HRESULT SetPixelShaderConstantF( UINT start, const float *pData, UINT count );
	HRESULT SetPixelShaderConstantI( UINT start, const int *pData, UINT count );
	HRESULT SetPixelShaderConstantB( UINT start, const BOOL *pData, UINT count );

	HRESULT SetVertexDeclaration( CVkVertexDecl *pDecl );
	HRESULT SetFVF( DWORD fvf );
	HRESULT GetFVF( DWORD *pFVF );
	HRESULT SetStreamSource( UINT stream, CVkBuffer *pBuffer, UINT offset, UINT stride );
	HRESULT GetStreamSource( UINT stream, CVkBuffer **ppBuffer, UINT *pOffset, UINT *pStride );
	HRESULT SetIndices( CVkBuffer *pBuffer );
	HRESULT GetIndices( CVkBuffer **ppBuffer );
	// d3d9 instancing: stream 0 D3DSTREAMSOURCE_INDEXEDDATA | count, the instance streams D3DSTREAMSOURCE_INSTANCEDATA | 1
	HRESULT SetStreamSourceFreq( UINT stream, UINT setting );

	// what a D3DSBT_ALL state block keeps, everything but the targets. Saved states hold references
	struct SavedState_t
	{
		DWORD renderStates[256];
		DWORD samplerStates[20][14];
		CVkTexture *pTextures[20];
		CVkShader *pVertexShader, *pPixelShader;
		CVkVertexDecl *pDecl;
		struct
		{
			CVkBuffer *pBuffer;
			UINT offset, stride, freq;
		} streams[16];
		CVkBuffer *pIndices;
		float vsConstF[256][4];
		int vsConstI[16][4];
		BOOL vsConstB[16];
		float psConstF[224][4];
		int psConstI[16][4];
		BOOL psConstB[16];
		float clipPlanes[8][4], clipPlanesInView[8][4];
		uint32_t nClipPlanesInView;
		D3DVIEWPORT9 viewport;
		RECT scissor;
	};
	void SaveState( SavedState_t &state );
	void RestoreState( const SavedState_t &state );
	static void ReleaseState( SavedState_t &state );

	// the projection the vertex shader constants are from, transposed as they are
	void SetDepthProjection( const float *pMatrix );
	// the view they're from, the same way
	void SetAirView( const float *pMatrix );
	// draws the draws after it this share of their distance nearer
	void SetDepthNearer( float share ) { m_flDepthNearer = share; }
	void SetPlainLook( const GmxPlainLook *look );
	bool IsDepthReversed() const { return m_bRenderingDepth && m_pDepthStencil->Texture()->Info()->reversed; }

	// GMX's sun: what every draw gets at DXSO_BINDING_GMX_SUN, cascades null while they aren't bound
	void SetGmxSun( const GmxSun_t &sun, CVkTexture *const *ppCascades );
	// the sun as set, and its cascades at the pixel samplers from nFirstSampler on, read as depth. False while they
	// aren't bound
	bool GmxSunForShaders( GmxSun_t &sun, int nFirstSampler );
	// What every draw gets at DXSO_BINDING_GMX_GROUND, null for none
	void SetGmxGround( const GmxGroundConstants *pGround );
	// What a LightmappedGeneric one gets there in its place, with the mask at GMX_GLOW_SAMPLER. Null for no glow
	void SetGmxGlow( const GmxGlowConstants *pGlow, CVkTexture *pMask );
	// The map's lamps, none until it's called. Then where a view is, for the draws after it, or null for no light of theirs
	void SetLampList( const GmxLampKind *pKinds, int nKinds, const GmxLamp *pLamps, int nLamps, const GmxLampCell *pCells, int nCells );
	void SetLamps( const GmxLampView *pView );
	void SetLampAmounts( const GmxLampAmount *pAmounts, int nKinds, const GmxLightChange *pChanges, int nChanges );
	void LampsForShaders( int nSampler ) { m_nLampSampler = nSampler; }
	void SetStreet( bool bStreet ) { m_bStreet = bStreet; }
	void BeginLampShadow( CVkTexture *pDepth ) { m_pLampDepth = pDepth; }
	void EndLampShadow( int nMap, float flNearest, float flFarthest, bool bMoves );
	void SetLampShadows( const GmxLampShadow *pLamps, int nLamps );
	void SetGlowWalls( const GmxGlowLight *pLights, int nLights, const GmxGlowWalls *pWalls, int nWalls, const GmxLightChange *pChanges, int nChanges );
	// whether the depth target is one of the sun's cascades
	bool IsGmxCascadeTarget() const;
	// whether a directional light going this way is the engine's sun, which the shaders draw themselves
	bool IsGmxSunLight( const float *pDirection ) const;
	// whether the engine found the sun reaching the model drawn next
	void SetGmxSunOnModel( bool bOn );

	// GMX's frame timing on the GPU, in vkquery.cpp
	void GpuTiming( bool bOn, bool bShaders );
	void GpuStamp( int part, bool end );
	bool GpuFrameDone( GmxGpuFrame &frame );
	int GpuPasses( GmxGpuPass *passes, int max );
	void CountSeen( bool bEnd );
	void SetHazeByVertex( bool bByVertex ) { m_bHazeByVertex = bByVertex; }
	long long Seen() const { return m_nSeen; }

	CVkSurface *BackBuffer() const { return m_pBackBuffer; }
	UINT AdapterIndex() const { return m_nAdapter; }
	const D3DPRESENT_PARAMETERS &PresentParams() const { return m_Params; }

	HRESULT DrawPrimitive( D3DPRIMITIVETYPE type, UINT startVertex, UINT primCount );
	HRESULT DrawIndexedPrimitive( D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices, UINT startIndex, UINT primCount );
	HRESULT DrawPrimitiveUP( D3DPRIMITIVETYPE type, UINT primCount, const void *pVertexData, UINT stride );
	HRESULT DrawIndexedPrimitiveUP( D3DPRIMITIVETYPE type, UINT minIndex, UINT numVertices, UINT primCount, const void *pIndexData, D3DFORMAT indexFormat, const void *pVertexData, UINT stride );

	// Vulkan side, for the resources
	VkDevice Device() const { return m_Device; }
	VmaAllocator Allocator() const { return m_Allocator; }
	const VkPhysicalDeviceProperties &Props() const { return m_Props; }

	// work recorded so far, started on demand
	VkCommandBuffer Cmd();
	// submits what's recorded, returns the submission number
	uint64_t Submit( VkSemaphore wait = VK_NULL_HANDLE, VkSemaphore signal = VK_NULL_HANDLE );
	void WaitSubmission( uint64_t n );
	void WaitSubmission( uint64_t n, uint64_t nanoseconds );
	bool IsSubmissionDone( uint64_t n );
	uint64_t CurrentSubmission() const { return m_nSubmission; }
	// the one that finishes what was drawn so far
	uint64_t LastSubmission() const { return m_nDrawsRecorded ? m_nSubmission : m_nSubmission - 1; }

	void Transition( CVkTexture *pTex, VkImageLayout layout );
	bool ClearLater( DWORD flags, const VkClearColorValue &color, const VkClearDepthStencilValue &depth );
	void EndRendering();
	void UploadToTexture( CVkTexture *pTex, UINT layer, UINT level, const D3DBOX &box );
	// a static buffer's CPU copy to its video memory, from offset for size bytes
	void UploadToBuffer( CVkBuffer *pBuf, UINT offset, UINT size );
	// after a draw: hands over what's recorded every so many, the gpu works on it while the rest is
	void DrawRecorded();
	// all of a static buffer to the CPU, waits for it
	void ReadBuffer( CVkBuffer *pBuf, void *pOut );
	void FreeOldShadows();
	void FreeOldHosts();
	bool FreeGarbage();

	// GMX's world meshes (vkworld.cpp)
	bool MakeWorldMesh( const void *pVertices, int nVertices, bool bBump, const unsigned int *pIndices, int nIndices, const GmxWorldPiece *pPieces, int nPieces, GmxWorldMesh &mesh );
	bool MakeWaterMesh( const GmxWaterCorner *pCorners, int nCorners, const unsigned int *pIndices, int nIndices, GmxWorldMesh &mesh );
	bool MakeMesh( const void *pVertices, int nVertices, VkDeviceSize stride, const unsigned int *pIndices, int nIndices, const GmxWorldPiece *pPieces, int nPieces, GmxWorldMesh &mesh );
	void FreeWorldMesh( const GmxWorldMesh &mesh );
	bool MakeMarks( const GmxMark *pMarks, int nMarks, GmxMarks &made );
	void FreeMarks( const GmxMarks &marks );
	void DrawMarks( const GmxMarkDraw *pDraws, int nDraws );
	void DestroyMarks();
	VkPipeline MarkPipeline( int nKind, VkFormat color, VkFormat depth, bool bStencil, uint32_t nSamples );
	void SetWorldDraws( const GmxWorldDraw *pDraws, int nDraws );
	void DrawWorld();
	void RetireWorld( bool bAll );

	// leaves out what's hidden (vkcull.cpp)
	bool CullsWorld() const;
	void CullWorld( const GmxWorldDraw *pDraws, int nDraws, const float *pToClip, bool bBent );
	void CullWorldAgain();

	// GMX's trees and bushes (vkplants.cpp)
	bool PlantsReady() const { return m_bCullReady; }
	void SetPlantModels( const GmxPlantModel *pModels, int nModels, const GmxPlantPart *pParts, int nParts );
	void CullPlants( const GmxPlantCell *pCells, int nCells, const GmxPlantView &view );
	void SetPlantDraws( int nBatch );
	void DrawPlants();
	// atmospheres (vkair.cpp)
	void SetAir( const GmxAir *pAir, int nQuality );
	void SetUnderWater( bool bUnder ) { VK_LOCK(); m_bUnderWater = bUnder; }
	void SetWaterFromUnder( bool bOn ) { VK_LOCK(); m_bWaterFromUnder = bOn; }
	void SetSpace( const unsigned short *pSides, int nSize );
	bool MakeUsualSpace();
	void DrawAirSky( const float *pView, const float *pProjection, float flScale );
	void DrawClouds( const GmxClouds &clouds, const float *pView, const float *pProjection, float flScale );
	// water's surface (vkwater.cpp)
	void DrawWater( const GmxWater &water, const float *pView, const float *pProjection, float flScale );
	void GenerateMips( CVkTexture *pTex );
	void DestroyLater( VkImage image, VmaAllocation alloc );
	void DestroyLater( VkBuffer buffer, VmaAllocation alloc );
	void DestroyLater( VkImageView view );

private:
	friend class CVkAdapters;
	CVkDevice();
	~CVkDevice();
	bool Init( CVkAdapters *pAdapters, UINT adapter, HWND hWnd, D3DPRESENT_PARAMETERS *pParams );
	void Shutdown();
	void Lose();
	void Remake( D3DPRESENT_PARAMETERS *pParams );
	std::atomic<bool> m_bLost = false;
	VkCommandBuffer m_LostCmds[2] = {};		// what's still recorded goes into, for nobody
	std::vector<std::unique_ptr<unsigned char[]>> m_LostUploads;
	// all there are
	CUtlVector<CVkTexture *> m_Textures;
	CUtlVector<CVkBuffer *> m_Buffers;
	CUtlVector<CVkShader *> m_Shaders;
	CUtlVector<CVkQuery *> m_Queries;
	// one that's outlived the device has no place
	template <class T> static void Forget( CVkDevice *pDevice, CUtlVector<T *> CVkDevice::*pAll, T *p )
	{
		if ( p->m_nMade < 0 )
			return;
		CUtlVector<T *> &all = pDevice->*pAll;
		all.Tail()->m_nMade = p->m_nMade;
		all.FastRemove( p->m_nMade );
	}
	bool CreateBackBuffer( D3DPRESENT_PARAMETERS *pParams );
	void ResetState();
	HRESULT CreateTextureInternal( D3DRESOURCETYPE type, UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
		D3DMULTISAMPLE_TYPE ms, CVkTexture **ppTexture );
	void ReadBack( CVkTexture *pSrc, UINT layer, UINT level, CVkTexture *pDst, UINT dstLayer, UINT dstLevel );
	CVkSurface *Resolved( CVkSurface *pSrc );
	CVkTexture *m_pResolveTemp;
	void BeginRendering();
	void Retire( bool bNow = true );
	void FreeDone();
	double m_flRetired = 0.0;

	struct Submission_t
	{
		uint64_t n;
		VkCommandBuffer cmd;
		VkFence fence;
		VkCommandBuffer upload;
	};

	struct Garbage_t
	{
		uint64_t n;
		VkImage image;
		VkBuffer buffer;
		VkImageView view;
		VmaAllocation alloc;
	};

	CVkAdapters *m_pAdapters;
	UINT m_nAdapter;
	VkPhysicalDevice m_Physical;
	VkPhysicalDeviceProperties m_Props;
	VkDevice m_Device;
	VkQueue m_Queue;
	uint32_t m_QueueFamily;
	VmaAllocator m_Allocator;
	// each has a pool of its own, which goes back faster than the buffer does
	struct CmdPool_t
	{
		VkCommandBuffer cmd;
		VkCommandPool pool;
	};
	CUtlVector<CmdPool_t> m_CmdPools;

	VkCommandBuffer m_Cmd;					// recording, or null
	VkCommandBuffer m_UploadCmd;			// copies into buffers m_Cmd's draws don't read, submitted ahead of it, or null
	VkCommandBuffer NewCmd( bool bUpload );
	VkCommandBuffer MakeCmd();
	uint64_t m_nSubmission;					// number the recording one will get
	uint64_t m_nCompleted;
	CUtlVector<Submission_t> m_InFlight;
	CUtlVector<VkCommandBuffer> m_FreeCmds;
	CUtlVector<VkFence> m_FreeFences;
	CUtlVector<Garbage_t> m_Garbage;
	// a buffer world meshes are in, and what of it is taken
	struct WorldBlock_t
	{
		VkBuffer buffer;
		VmaAllocation alloc;
		VmaVirtualBlock space;
		VkDeviceAddress address;
	};
	struct WorldGarbage_t
	{
		uint64_t n;
		int block;
		VmaVirtualAllocation place;
	};
	CUtlVector<WorldBlock_t> m_WorldBlocks;
	int m_nFirstBlock = 0;			// the ones before it were a lost device's, and stay empty
	CUtlVector<WorldGarbage_t> m_WorldGarbage;
	// what world meshes are copied from, used again and again: giving one back takes the driver milliseconds
	struct WorldStaging_t
	{
		VkBuffer buffer;
		VmaAllocation alloc;
		unsigned char *ptr;
		VkDeviceSize size;
		VkDeviceSize used;		// from its start, for one mesh after another
		int filling;			// threads that are at it
		uint64_t lastUse;
	};
	CUtlVector<WorldStaging_t> m_WorldStaging;
	// Room for bytes in a world block, starting on a whole stride, filled by fill and copied there with the frame's uploads
	template <class Fill>
	bool PlaceInWorld( VkDeviceSize bytes, VkDeviceSize stride, Fill &&fill, int &nBlock, unsigned long long &nPlace, VkDeviceSize &first );
	const GmxWorldDraw *m_pWorldDraws = nullptr;
	int m_nWorldDraws = 0;
	// culling (vkcull.cpp)
	enum CullPass_t
	{
		CULL_NONE,		// no draws given
		CULL_PLAIN,		// can't be, they're all drawn the first time
		CULL_FIRST,
		CULL_AGAIN,
		CULL_DONE,		// drawn already
	};
	struct CullGroup_t
	{
		int draw;				// its first
		uint32_t base;			// of its commands
		uint32_t commands;		// at most
	};
	struct CullBuffer_t
	{
		VkBuffer buffer;
		VmaAllocation alloc;
		VkDeviceSize size;
		VkDeviceAddress address;
	};
	void FullBarrier();
	void PushPyramid( bool bRead );
	void InitCull();
	void ShutdownCull();
	void FreePyramid();
	void BuildPyramid();
	void DispatchCull( bool bAgain );
	void DrawCulled( int first, int count );
	bool GrowCullBuffer( CullBuffer_t &buf, VkDeviceSize size );
	struct WaterCullDraw_t						// cull.comp's WaterDraw
	{
		float middle[3];
		uint32_t run;
		float extent[3];
		int count;
		uint32_t indexCount, firstIndex;
		int vertexOffset;
		uint32_t unused;
	};
	bool CullWater( const WaterCullDraw_t *pDraws, uint32_t nDraws, uint32_t nRuns, const float ( &clip )[3][4] );
	VkPipeline ComputePipeline( const uint32_t *pCode, size_t size, VkPipelineLayout layout );
	// in m_CullOutput: a count for each group and pass, then each pass's commands
	VkDeviceSize CullCommandsAt( bool bAgain ) const { return m_nCullCountsSize * 2 + ( bAgain ? m_nCullPieces * sizeof( VkDrawIndexedIndirectCommand ) : 0 ); }
	bool m_bCullFeatures = false, m_bCullReady = false;
	VkDescriptorSetLayout m_CullSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_CullLayout = VK_NULL_HANDLE;
	VkSampler m_CullSampler = VK_NULL_HANDLE;
	VkPipeline m_CullPipelines[4] = {};		// cull, pyramid, its first level from a multisampled depth buffer, cull for water
	CullPass_t m_CullPass = CULL_NONE;
	const GmxWorldDraw *m_pCullDraws = nullptr;
	int m_nCullDraws = 0;
	CUtlVector<CullGroup_t> m_CullGroups;
	CUtlVector<int> m_CullGroupOf;
	CullBuffer_t m_CullInput = {}, m_CullOutput = {};	// draws and chunks, counts and commands
	CullBuffer_t m_CullWater = {};				// commands, counts, bits and draws
	VkDeviceSize m_nCullWaterCountsAt = 0;
	VkDeviceSize m_nCullChunksAt = 0, m_nCullCountsSize = 0;
	uint32_t m_nCullPieces = 0, m_nCullChunks = 0;
	float m_CullClip[3][4];
	VkImage m_Pyramid = VK_NULL_HANDLE;
	VmaAllocation m_PyramidAlloc = nullptr;
	VkImageView m_PyramidView = VK_NULL_HANDLE;
	CUtlVector<VkImageView> m_PyramidViews;		// a level each
	VkExtent2D m_PyramidSize = {};
	bool m_bPyramidKept = false;	// it's of the view being drawn
	struct AirImage_t
	{
		VkImage image;
		VmaAllocation alloc;
		VkImageView view;
	};
	struct AirProjection_t
	{
		float half[2];			// of the picture, one unit ahead
		float middle[2];		// where ahead is in it
	};
	enum AirPass_t
	{
		AIR_THROUGH,
		AIR_AGAIN,
		AIR_SKYLIGHT,
		AIR_SKY,
		AIR_VOLUME,
		AIR_SPACE,
		AIR_PASSES
	};
	bool InitAir();
	void ShutdownAir();
	bool MakeAirImage( AirImage_t &image, VkImageViewType type, VkFormat format, uint32_t w, uint32_t h, uint32_t d, uint32_t layers, VkImageUsageFlags moreUses = 0, uint32_t levels = 1 );
	void FreeAirImage( AirImage_t &image );
	void PushAir( VkPipelineBindPoint point, const VkDescriptorBufferInfo *pConstants, bool bTables, const AirImage_t *const *ppMade, const AirImage_t *pSky );
	void MakeAirTables( int nLayer );
	bool AirView();
	bool AirForDraw( DxsoState_t &state );
	void AirInto( DxsoState_t &state, int nMode );
	void BendForDraw( DxsoState_t &state );
	VkPipeline SkyPipeline( VkFormat color, VkFormat depth, bool bStencil, uint32_t nSamples, bool bClouds );
	bool m_bAir = false, m_bAirTried = false;
	GmxAir *m_pAir = nullptr;
	int m_nAirQuality = 0, m_nAirSized = 0;			// what the view's images are made for
	unsigned long long m_AirMade[GMX_AIRS] = {};	// what each layer of the tables is of
	float m_AirMadeGround[3] = {};
	AirImage_t m_AirHeights = {}, m_AirThroughs = {}, m_AirAgains = {}, m_AirSpace = {};
	VkDescriptorSetLayout m_AirSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_AirLayout = VK_NULL_HANDLE;
	VkSampler m_AirSampler = VK_NULL_HANDLE, m_AirSkySampler = VK_NULL_HANDLE;
	VkPipeline m_AirPipelines[AIR_PASSES] = {};
	struct SkyPipeline_t
	{
		VkFormat color, depth;
		uint32_t samples;
		bool clouds;
		VkPipeline pipeline;
	};
	CUtlVector<SkyPipeline_t> m_SkyPipelines;
	// A sky around the eye, and the next one, which is made a slice at a time
	enum { AIR_SKY_SLICES = 8 };
	struct AirSky_t
	{
		AirImage_t images[2];
		int shown;
		struct AirConstants_t *pShown, *pNext;	// what they're made for
		unsigned long long made[GMX_AIRS];
		int slices;								// of the next one there are, 0 without one
	};
	AirSky_t m_AirSkies[2] = {};				// the second is seen from under the sea
	const AirImage_t &AirSky() const { return m_AirSkies[m_pAirView->sky].images[m_AirSkies[m_pAirView->sky].shown]; }
	void MakeAirSky( const struct AirConstants_t &constants, int nIn, const int *pAirs, uint32_t w, uint32_t h );
	// What the air does in one view. A frame has the game's and what its water mirrors
	struct AirView_t
	{
		AirImage_t lights, lefts;
		bool made;
		float row[12];
		AirProjection_t projection;
		float end;														// GmxViewEnd when it ends the view, else 0
		float volume[4], shell[2][4], land[2][4], skyAxes[3][4], worldAxes[3][4];	// DxsoState_t's
		int seen;
		int sky;														// in m_AirSkies
		struct AirConstants_t *pConstants, *pHaze;						// the second is what lights and lefts are made for, when they are
		bool haze;
		uint32_t used;
	};
	AirView_t m_AirViews[2] = {};
	AirView_t *m_pAirView = &m_AirViews[0];		// the last one drawn into
	uint32_t m_nAirViewsUsed = 0;
	enum CloudPass_t
	{
		CLOUD_SHAPES,
		CLOUD_EDGES,
		CLOUD_TRACE,
		CLOUD_TRACE_SAMPLES,
		CLOUD_KEEP,
		CLOUD_KEEP_SAMPLES,
		CLOUD_SHADOW,
		CLOUD_AROUND,
		CLOUD_PASSES
	};
	bool InitClouds();
	void ShutdownClouds();
	bool MakeCloudNoise( AirImage_t &image, uint32_t size, CloudPass_t pass );
	void PushClouds( VkPipelineBindPoint point, const VkDescriptorBufferInfo *pAir, const VkDescriptorBufferInfo *pClouds, const AirImage_t *const *ppMade, const AirImage_t *pRead );
	bool m_bCloudsTried = false;
	VkDescriptorSetLayout m_CloudSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_CloudLayout = VK_NULL_HANDLE;
	VkSampler m_CloudSampler = VK_NULL_HANDLE;
	VkPipeline m_CloudPipelines[CLOUD_PASSES] = {};
	AirImage_t m_CloudShapes = {}, m_CloudEdges = {};
	// The colour, then how far off the clouds and what's behind them are
	AirImage_t m_CloudTraced[2] = {}, m_CloudKept[2][2] = {}, m_CloudShadow = {}, m_CloudAround[2] = {};
	int m_nCloudAround = 0, m_nCloudSlices = 0;	// the one that's whole, and how much of the other there is
	double m_flCloudAround = 0.0;				// when it was last worked on, 0 while there's none
	// The sky for what mirrors it, with clouds when there are any
	double m_flMirrored = 0.0;					// the last time something did
	static constexpr double CLOUDS_AROUND_KEPT = 4.0;
	const AirImage_t &MirroredSky() { m_flMirrored = Plat_FloatTime(); return m_flCloudAround && m_flMirrored - m_flCloudAround < CLOUDS_AROUND_KEPT ? m_CloudAround[m_nCloudAround] : AirSky(); }
	VkExtent2D m_CloudSize = {};			// of what's kept
	int m_nCloudShown = 0;
	struct
	{
		bool there;
		uint32_t picture;
		double eye[3], rows[3][3];			// in the first atmosphere
		float view[3][3];
		AirProjection_t projection;
	} m_CloudPast = {};
	// Water (vkwater.cpp)
	struct WaterPipeline_t
	{
		VkFormat color, depth;		// no colour for what only goes into the depth buffer
		uint32_t samples;
		int shader;
		bool mesh;					// for GmxWaterDraws
		VkPipeline pipeline;
	};
	static const uint32_t WATER_NEARNESS_LEVELS = 6;
	struct WaterBehind_t
	{
		VkFormat format;
		VkExtent2D size;
		uint32_t levels;
		uint64_t used;			// the submission it was last in
		VkImage image;
		VmaAllocation alloc;
		VkImageView view;
		// half as big, what's over the water and all of it, with what the sky leaves of that
		VkExtent2D mirrorSize;
		VkImage mirror[2];
		VmaAllocation mirrorAlloc[2];
		VkImageView mirrorWhole[2], mirrorFirst[2];	// all their levels, and the first
		VkImage nearness;			// the nearest there, with levels too
		VmaAllocation nearnessAlloc;
		VkImageView nearnessWhole, nearnessLevels[WATER_NEARNESS_LEVELS];
		VkImage surface;			// the water's own depth, as big as they are
		VmaAllocation surfaceAlloc;
		VkImageView surfaceView;
	};
	bool InitWater();
	bool MakeWaterFoam();
	void ShutdownWater();
	WaterBehind_t *WaterBehind( const VkFormatInfo_t *pInfo, uint32_t w, uint32_t h );
	void FreeWaterBehind( WaterBehind_t &behind );
	VkPipeline WaterPipeline( VkFormat color, VkFormat depth, uint32_t nSamples, int nShader, bool bMesh );
	VkPipeline MakeWaterPipeline( VkFormat color, VkFormat depth, uint32_t nSamples, bool bMesh, const uint32_t *pCode, size_t nSize );
	void PushWater( const VkDescriptorBufferInfo &view, const VkDescriptorBufferInfo &material, const WaterBehind_t &behind, bool bAir, CVkTexture *pSky, CVkTexture *const *ppCascades, CVkTexture *const *ppTextures, uint32_t nAsTheyAre );
	void PushWaterMirror( const VkDescriptorBufferInfo &view, const WaterBehind_t &behind, uint32_t nLevel );
	bool m_bWaterTried = false, m_bDepthClamp = false;
	AirImage_t m_WaterFoam = {};
	VkPipeline m_WaterMirrorPipelines[4] = {};	// its first level, that from a multisampled depth buffer, the others, and the foam
	VkDescriptorSetLayout m_WaterSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_WaterLayout = VK_NULL_HANDLE;
	VkSampler m_WaterSampler[2] = {};		// going on past its edges, and not
	CUtlVector<WaterPipeline_t> m_WaterPipelines;
	std::mutex m_WaterPipelineMutex;		// what their pipelines are, and adding one
	WaterBehind_t m_WaterBehind[4] = {};
	bool m_bViewRow = false;
	float m_ViewRow[12] = {};		// the view matrix, its rows
	float m_Projection[4] = {};		// across, up, and where ahead is
	float m_flViewAhead = -1.0f;	// 1 when it looks down its z
	// vklamps.cpp
	bool InitLampSet();
	bool InitLamps();
	VkPipeline LampPipeline( const uint32_t *pVertex, size_t nVertex, const uint32_t *pPixel, size_t nPixel, uint32_t nConstants, VkPipelineLayout &layout );
	void ShutdownLamps();
	void InitGroundNoise();
	void WriteLampSet( int nSet );
	void WriteLampSets( int nWith );
	bool InitLampShadows();
	void BindLampSet( VkCommandBuffer cmd );
	void FillLampSquares( const GmxLampView &view );
	// Part of a square, in its texels in the world
	struct LampPart_t
	{
		int square;
		int64_t from[2], to[2];
	};
	double LampsIn( const LampPart_t &part ) const;
	void DrawLampsInto( const LampPart_t *pParts, int nParts );
	VkDescriptorSetLayout m_LampSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool m_LampPool = VK_NULL_HANDLE;
	// With no lamps, with them, both again with the ground's noise, and all four again with each size of the leaves' map
	static const int LEAF_SIZES = 2, LEAF_LAYERS = 3;
	VkDescriptorSet m_LampSets[4 + 4 * LEAF_SIZES] = {};
	VkSampler m_LampSampler = VK_NULL_HANDLE, m_GroundNoiseSampler = VK_NULL_HANDLE;
	AirImage_t m_GroundNoise = {};				// the tints'
	bool m_bGroundNoiseTried = false;
	VkBuffer m_LampViews = VK_NULL_HANDLE;		// a GmxLamps_t for each of the last views
	VmaAllocation m_LampViewsAlloc = VK_NULL_HANDLE;
	unsigned char *m_pLampViews = nullptr;
	uint32_t m_nLampView = 0;
	bool m_bLamps = false, m_bLampViewSet = true, m_bLampsTried = false;
	int m_nLampSampler = -1;
	bool m_bUnderWater = false;					// what's drawn is in water: no air's haze goes on it, no sky or clouds behind it
	bool m_bWaterFromUnder = false;				// it's water's surface, which clip plane 0 doesn't cut
	AirImage_t m_LampShadowStill = {}, m_LampShadowMaps = {};	// of what stands still, and with what moves
	VkPipeline m_LampShadowPipeline = VK_NULL_HANDLE;
	VkPipelineLayout m_LampShadowLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_LampShadowSetLayout = VK_NULL_HANDLE;
	CVkTexture *m_pLampDepth = nullptr;			// what a lamp's shadow map is being drawn into
	GmxLampShadow m_LampShadows[GMX_LAMP_SHADOWS] = {};
	int m_nLampShadows = 0;
	bool m_bStreet = false;
	VkPipelineLayout m_LampPipelineLayout = VK_NULL_HANDLE, m_LampKeepLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_LampKeepSetLayout = VK_NULL_HANDLE;
	VkPipeline m_LampPipeline = VK_NULL_HANDLE, m_LampKeepPipeline = VK_NULL_HANDLE;
	AirImage_t m_LampNone = {}, m_LampSums[3] = {}, m_LampLight = {}, m_LampFrom = {}, m_LampHigh = {};
	CullBuffer_t m_LampBuffer = {};				// the kinds, then the lamps
	VkDeviceSize m_nLampsAt = 0;
	int m_nLamps = 0;
	CUtlVector<GmxLampKind> m_LampKinds;
	CUtlVector<GmxLampCell> m_LampCells;
	float m_flLampReach = 0.0f, m_flLampBrightest = 4.0f;
	bool m_bLampSquaresFilled = false;			// with m_flLampAmount of them, from these texels of the world on
	float m_flLampAmount = 0.0f;
	int64_t m_nLampCorners[GMX_LAMP_SQUARES][2] = {};
	double m_LampEye[2] = {};					// they're round
	int m_nLampFirst = 0;						// the finest one that's kept up with it
	// Glowing walls, whose light is on it too
	VkPipelineLayout m_GlowWallLayout = VK_NULL_HANDLE;
	VkPipeline m_GlowWallPipeline = VK_NULL_HANDLE;
	CUtlVector<GmxGlowWalls> m_GlowWalls;
	CUtlVector<unsigned int> m_GlowWallFirsts;	// each one's GmxGlowWalls::first after the other's
	CullBuffer_t m_GlowLights = {};
	float m_flGlowLight = 1.0f;					// how strong it was made
	// the squares' tiles that have to be made again, by their place in the world in LAMP_TILEs, going round
	static const int LAMP_TILES = 32;
	uint32_t m_nLampTileSince[GMX_LAMP_SQUARES][LAMP_TILES][LAMP_TILES] = {};	// the m_nLampFrame it changed in, 0 for one that hasn't
	uint32_t m_nLampFrame = 1, m_nLampHurried = 0;	// up to which one what changed is hurried
	CUtlVector<GmxLampAmount> m_LampAmounts;
	CUtlVector<GmxGlowLight> m_GlowLightsWere;
	int m_nLampTiles = 0;
	void ChangeLampTiles( const GmxLightChange &change );
	int ChangedLampTiles( const GmxLampView &view, LampPart_t *pTiles );
	bool InitPlants();
	void DrawPlantBatch();
	void DrawPlantParts( VkCommandBuffer cmd );
	// vkleaves.cpp
	int SunCascadeTarget() const;
	int LeafCascades() const;
	bool InitLeaves();
	void ClearLeaves( int nCascade );
	void DrawLeaves( int nCascade );
	void EndLeaves();
	void OpenLeaves( int nCascade );
	void FillLeaves();
	void LeafBarrier( bool bDrawn );
	void ShutdownLeaves();
	struct LeafMap_t
	{
		AirImage_t image;
		VkImageView layers[LEAF_LAYERS];
	};
	LeafMap_t m_LeafMaps[LEAF_SIZES] = {};			// 512 texels across, and 1024
	int m_nLeafMap = -1;							// the one that's in use
	CVkTexture *m_pLeavesOf[LEAF_LAYERS] = {};		// the cascades its layers go with, only to compare
	float m_PlantEye[3] = {};
	int m_nLeafDraws = -1;							// the layer that's being drawn into
	uint32_t m_nLeavesOld = 0;						// the layers that are still as they were for the cascade before
	VkDescriptorSetLayout m_LeafSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_LeafLayout = VK_NULL_HANDLE;
	VkPipeline m_LeafPipeline = VK_NULL_HANDLE;
	bool m_bLeavesTried = false;
	CVkShader *m_pPlantAlphaShader = nullptr;
	VkPipeline m_PlantPipeline = VK_NULL_HANDLE;
	CUtlVector<GmxPlantModel> m_PlantModels;
	CUtlVector<GmxPlantPart> m_PlantParts;			// a batch's together
	CullBuffer_t m_PlantInput = {}, m_PlantOutput = {};
	VkDeviceSize m_nPlantCommandsAt = 0, m_nPlantInstancesAt = 0;
	uint32_t m_nPlants = 0;		// CullPlants was given, 0 for none to draw
	int m_nPlantBatch = -1;		// what's drawn in a mesh's place, or -1
	// the vertex streams a world draw has
	static const uint32_t WORLD_OFFSET_STREAM = 13, WORLD_STREAM = 14;
	friend class CVkBuffer;
	friend class CVkTexture;
	friend class CVkShader;
	friend class CVkQuery;
	// buffers with an m_pShadow, and where FreeOldShadows goes on from
	CUtlVector<CVkBuffer *> m_Shadows;
	// the same for textures with an m_Host the image has too
	CUtlVector<CVkTexture *> m_Hosts;
	int m_nHostNext = 0;
	// memory dynamic buffers discarded while the gpu had it, for the next discard once it doesn't: allocating it and
	// giving it back takes the driver milliseconds
	struct Spare_t
	{
		uint64_t lastUse;
		double flSince;
		UINT nSize;
		bool bIndex;
		VkBuffer buffer;
		VmaAllocation alloc;
		unsigned char *ptr;
	};
	CUtlVector<Spare_t> m_Spares;
	int m_nShadowNext = 0;

	D3DPRESENT_PARAMETERS m_Params;
	CVkSurface *m_pBackBuffer;
	CVkSurface *m_pAutoDepth;

	// targets and the open rendering scope
	CVkSurface *m_pRenderTargets[4];
	CVkSurface *m_pDepthStencil;
	bool m_bRendering, m_bRenderingSRGB;
	bool m_bRenderingDepth;			// with the targets as they're set, there's a depth surface then
	void TargetsChanged();
	VkExtent2D m_RenderSize;
	D3DVIEWPORT9 m_Viewport;
	RECT m_Scissor;

	// d3d9 state as d3d9 sees it
	DWORD m_RenderStates[256];
	bool m_bDrawStateSet = true;		// what DrawState_t and DxsoState_t are made of, since the last draw. Writing the array directly has to set it
	DWORD m_SamplerStates[20][14];
	VkSampler m_SlotSamplers[20][4];	// what Sampler gave for a slot's states, by compare and cube, until they change
	DWORD m_TextureStageStates[8][33];
	CVkTexture *m_pTextures[20];
	CVkShader *m_pVertexShader, *m_pPixelShader;
	CVkVertexDecl *m_pDecl;
	DWORD m_FVF;
	struct Stream_t
	{
		CVkBuffer *pBuffer;
		UINT offset, stride;
	} m_Streams[16];
	UINT m_StreamFreq[16];
	CVkBuffer *m_pIndices;
	float m_VSConstF[256][4];
	int m_VSConstI[16][4];
	BOOL m_VSConstB[16];
	float m_PSConstF[224][4];
	int m_PSConstI[16][4];
	BOOL m_PSConstB[16];
	float m_ClipPlanes[8][4], m_ClipPlanesInView[8][4] = {};
	uint32_t m_nClipPlanesInView = 0;			// a bit each
	float m_DepthRow[4] = {};		// DxsoState_t's depthRow
	bool m_bDepthRow = false;
	float m_flDepthNearer = 0.0f;
	bool m_bPlain = false;
	bool m_bHazeByVertex = false;
	GmxPlainLook m_PlainLook = {};
	VkShaderModule m_PlainModule = VK_NULL_HANDLE;	// made when it's first needed
	// an editor's marks (vkmarks.cpp), made when they're first drawn
	struct MarkPipeline_t
	{
		int kind;
		VkFormat color, depth;
		uint32_t samples;
		VkPipeline pipeline;
	};
	CUtlVector<MarkPipeline_t> m_MarkPipelines;
	VkPipelineLayout m_MarkLayout = VK_NULL_HANDLE;
	VkShaderModule m_MarkModules[GMX_MARK_KINDS][2] = {};
	D3DMATRIX m_Transforms[512];
	D3DLIGHT9 m_Lights[8];
	BOOL m_LightEnabled[8];
	D3DMATERIAL9 m_Material;

	struct NativeModule_t
	{
		const struct NativeShaderVariant_t *pVariant;
		bool bWhole;			// without its discards
		VkShaderModule module;
	};
	CUtlVector<NativeModule_t> m_NativeModules;

	// occlusion queries
public:
	void BeginOcclusion( CVkQuery *pQuery );
	void EndOcclusion( CVkQuery *pQuery );
	void ReleaseOcclusionSlots( CVkQuery *pQuery );
	bool OcclusionResult( CVkQuery *pQuery, uint64_t *pSamples );
private:
	void OpenOcclusionSlot( CVkQuery *pQuery );
	void CloseOcclusionSlot( CVkQuery *pQuery );

	bool InitQueries();
	void ShutdownQueries();

	VkQueryPool m_OcclusionPool;
	uint32_t m_nNextQuerySlot;
	bool m_bPreciseOcclusion;
	struct QuerySlot_t
	{
		uint32_t slot;
		uint64_t lastUse;
	};
	CUtlVector<QuerySlot_t> m_FreeQuerySlots;
	CVkQuery *m_pActiveOcclusion;

	// frames being timed, each with its own stretch of the timestamp pool
	enum { GPU_TIME_FRAMES = 4, GPU_TIME_STAMPS = 1024, GPU_TIME_PASSES = 384 };
	struct GpuTimePass_t
	{
		char name[64];
		uint32_t from, to;		// stamps
		int draws;				// before it, then in it
	};
	struct GpuTimeFrame_t
	{
		uint64_t submission;
		uint32_t stamps;
		int8_t part[GPU_TIME_STAMPS];		// -1 the frame itself
		bool end[GPU_TIME_STAMPS];
		int counts[4];
		bool pending;
		int passes;
		GpuTimePass_t pass[GPU_TIME_PASSES];
	};
	uint32_t GpuPassStamp();
	void GpuPassStart( const char *pFormat, ... );
	void GpuPassEnd();
	void GpuFrameStart();
	void GpuFrameEnd();
	void GpuFramesRead();
	VkQueryPool m_TimestampPool;
	GpuTimeFrame_t m_GpuFrames[GPU_TIME_FRAMES];
	int m_nGpuFrame;
	bool m_bGpuTiming;
	bool m_bGpuFrameOpen;
	int m_GpuCounts[4];					// draws, scopes, transitions, submits
	GmxGpuFrame m_GpuDone;
	CUtlVector<GmxGpuPass> m_GpuDonePasses;
	CVkQuery *m_pSeen[4] = {};			// CountSeen's, of the last frames
	int m_nSeenQuery = 0;
	bool m_bCountingSeen = false;
	std::atomic<long long> m_nSeen = -1;
	bool m_bGpuPassOpen = false;
	bool m_bGpuShaders = false;			// each pixel shader's draws are a pass
	const void *m_pGpuPassShader = nullptr;
	void GpuPassShader( const char *pWhat );
	bool m_bGpuDoneNew;
	uint64_t m_nGpuDoneSubmission;

	// window output, in vkpresent.cpp
	struct Swapchain_t
	{
		VkSwapchainKHR swapchain;
		VkFormat format;
		VkPresentModeKHR mode;
		VkExtent2D extent;
		CUtlVector<VkImage> images;
		CUtlVector<VkImageView> views;			// made when the gamma pass first needs them
		CUtlVector<VkSemaphore> renderDone;		// one per image
		CUtlVector<VkSemaphore> acquired;		// a ring, one more than the images
		int nAcquire;
		bool bAcquired;							// image is taken, and free to draw on once the fence says so
		uint32_t image;
		VkFence ready;
		bool bReadyUsed;						// the fence is or was waiting for an image
		double flShown;							// when it last showed one
		double flFresh;							// half a refresh of its monitor
		uint64_t lastUse;
	};
	struct Window_t
	{
		HWND hWnd = nullptr;
		HWND hOutput = nullptr;					// a child of hWnd that can be bigger than it, or hWnd itself
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		Swapchain_t *pChain = nullptr;
		bool bOutdated = false;					// pChain has to be made again
		bool bSuboptimal = false;				// the driver said so of the last present
		int nLost = 0;							// how many times in a row pChain went out of date before it showed anything
		uint64_t nFrame = 0;					// the last it was shown in
		uint64_t submissions[2] = {};			// how far the cpu may run ahead
	};
	bool CreateSurface( Window_t &window );
	void GrowOutput( Window_t &window );
	bool CreateSwapchain( Window_t &window );
	void DestroySwapchain( Window_t &window, bool bSurfaceToo );
	void DestroySwapchains();
	void FreeSwapchain( Swapchain_t *pChain );
	void FreeOldSwapchains();
	Window_t &FindWindowFor( HWND hWnd );
	VkPresentModeKHR PresentMode( const Window_t &window );
	bool ShowsNewest( VkPresentModeKHR mode );

	Window_t m_Window;							// the device's own
	CUtlVector<Window_t *> m_Windows;			// the others
	CUtlVector<Swapchain_t *> m_OldSwapchains;	// replaced, freed once the gpu and the display are through with them
	uint64_t m_nWindowFrame;					// a new one starts when a window is shown again
	Window_t *m_pVSyncWindow;					// the one that waits for the monitor
	bool m_bVSync;

	// d3d9's gamma ramp, only shown in fullscreen like d3d9
	bool PresentGamma( VkCommandBuffer cmd, CVkTexture *pBB, Swapchain_t &chain, uint32_t index, const RECT &src, const RECT &dst );
	bool InitGamma();
	void DestroyGamma();
	float m_GammaRamp[256][4];
	bool m_bGammaIdentity;
	VkDescriptorSetLayout m_GammaSetLayout;
	VkPipelineLayout m_GammaLayout;
	VkPipeline m_GammaPipeline;
	VkFormat m_GammaFormat;
	VkSampler m_GammaSamplers[2];				// point, linear

	// blits can't write into multisampled surfaces
	bool DrawCopy( CVkSurface *pSrc, const RECT &src, CVkSurface *pDst, const RECT &dst, bool bLinear );
	struct CopyPipeline_t
	{
		VkFormat format;
		uint32_t samples;
		VkPipeline pipeline;
	};
	CUtlVector<CopyPipeline_t> m_CopyPipelines;

	bool m_bBresenhamLines;
	bool m_bNonSeamlessCube;
	bool m_bFullScreenChoice;		// a swapchain can say whether the driver may take the screen for itself

	// draws, in vkdraw.cpp
public:
	struct UploadSlice_t
	{
		VkBuffer buffer;
		VkDeviceSize offset;
		void *ptr;
	};
	// host visible memory that lives until the recording submission is done
	UploadSlice_t Upload( VkDeviceSize size, VkDeviceSize align );

private:
	struct DrawCache_t;
	struct UploadChunk_t
	{
		VkBuffer buffer;
		VmaAllocation alloc;
		unsigned char *ptr;
		VkDeviceSize size, used;
		uint64_t lastUse;
	};

	bool InitDraw();
	void ShutdownDraw();
	std::string PipelineCacheName() const;
	void SavePipelines( const std::string &name );
	void KeepPipelines();
	bool PrepareDraw( D3DPRIMITIVETYPE type );
	void BindIndices( VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset, VkIndexType type );
	VkSampler Sampler( int slot, bool bCompare, bool bCube );
	CVkTexture *DummyTexture( DxsoSamplerType_t type );

	DrawCache_t *m_pDrawCache;
	bool m_bStateLost;				// the command buffer doesn't have what DrawCache_t says was set
	VkDescriptorSetLayout m_SetLayout;
	VkPipelineLayout m_PipelineLayout;
	VkPipelineCache m_PipelineCache;
	int m_nPipelinesMade;						// since the cache was last saved
	double m_flPipelineMade, m_flPipelinesSaved;
	std::thread m_PipelineSaver;
	PFN_vkCmdPushDescriptorSetKHR m_pfnPushDescriptorSet;
	CUtlVector<UploadChunk_t> m_UploadChunks;
	int m_nUploadChunk;
	// draws recorded since the last submission
	int m_nDrawsRecorded = 0;
	CVkTexture *m_pDummyTextures[4];
	CVkBuffer *m_pDummyVertices;
	bool m_bUPActive;
	UploadSlice_t m_UPSlice;
	UINT m_nUPStride;
	bool m_bVSConstsDirty, m_bPSConstsDirty;
	GmxSun_t m_GmxSun;
	GmxGroundConstants m_GmxGround;
	GmxGlowConstants m_GmxGlow;
	CVkTexture *m_pGmxGlowMask = nullptr;
	int m_nGmxGlow = 0;					// GMX_GLOW_MASK or GMX_GLOW_FAR
	CVkTexture *m_pGmxCascades[GMX_SUN_CASCADES];
	CVkTexture *m_pGmxNoCascade;		// 1x1 depth 1.0, bound while the cascades aren't
	CVkTexture *m_pGmxCascadeTargets[GMX_SUN_CASCADES];	// the cascades last bound, kept while they're drawn again
	bool m_bGmxSunOnModel;
	bool m_bGmxSunSet = true, m_bGmxGroundSet = true, m_bGmxGlowSet = true;	// since a draw last looked
	uint32_t m_nGmxRawCascades;		// pixel samplers that read a cascade's depth as it is, for gmx.dll's own shaders
	VkSampler m_GmxCompareSampler;
	UploadSlice_t m_VSConstSlice, m_PSConstSlice;
	uint64_t m_nVSConstSubmission, m_nPSConstSubmission;
	int m_nVSConstsSent = 0, m_nPSConstsSent = 0;	// float ones, from c0 on
};

extern CVkAdapters *g_pVkAdapters;

// the version token is the first dword
inline DWORD D3DXGetShaderVersion( const DWORD *pFunction )
{
	return pFunction ? pFunction[0] : 0;
}

const struct NativeShader_t *VkFindNativeShader( const char *pName );

// what gmx.dll hears about the device, in gmx_shaderapi.cpp
void GmxDeviceMade( CVkDevice *pDevice );
void GmxDeviceGone( CVkDevice *pDevice );
void GmxBeforePresent( CVkDevice *pDevice );
void GmxDeviceReset();

// A mesh of its own is being drawn, a model or one of Lua's. The map's surfaces never are
extern bool g_bOwnMesh;
// Something else is drawn with the water's reflection
void GmxReflectionUsed();
// gmx_view_distance in units, 0 for all of the map
float GmxViewEnd();
// IGmxShaderApi's KeptShare
float GmxKeptShare();
void GmxCommitViewport();
void GmxTextureMade( CVkTexture *pTexture );
// IGmxShaderApi::TextureNamed's
CVkTexture *GmxFindTexture( const char *pName );
// The device's for one of the material system's handles, null for none
CVkTexture *GmxTextureOf( long long hTexture );

// logs the first time each unimplemented call gets hit
#define VK_TODO() VkTodo( __FUNCTION__ )
void VkTodo( const char *pName );
