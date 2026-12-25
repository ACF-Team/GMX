#include "vkdevice.h"

#include <dxgi1_4.h>
#include <string.h>

#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/strtools.h"

#include "tier0/memdbgon.h"

CVkAdapters *g_pVkAdapters;

// usage bits of the d3d9 answer table
enum
{
	VKQ_BASE = 1 << 0,
	VKQ_RT = 1 << 1,
	VKQ_DS = 1 << 2,
	VKQ_DYNAMIC = 1 << 3,
	VKQ_AUTOGEN = 1 << 4,
	VKQ_FILTER = 1 << 5,
	VKQ_SRGBREAD = 1 << 6,
	VKQ_SRGBWRITE = 1 << 7,
	VKQ_VERTEXTEXTURE = 1 << 8,
	VKQ_PPBLEND = 1 << 9,
	VKQ_WRAPANDMIP = 1 << 10,
	VKQ_LEGACYBUMP = 1 << 11,
};

struct D3D9Answer_t
{
	D3DFORMAT format;
	D3DRESOURCETYPE type;
	unsigned int usage;
};

static const D3D9Answer_t s_D3D9Answers[] = {
#include "vkformattable.inc"
};

// what a D3D9 driver says for a DX10+ class gpu, the Vulkan limits get applied on top
static void FillReferenceCaps( D3DCAPS9 &c )
{
	memset( &c, 0, sizeof( c ) );
	c.DeviceType = D3DDEVTYPE_HAL;
	c.Caps = 0x00020000;
	c.Caps2 = 0xe0020000;
	c.Caps3 = 0x000003a0;
	c.PresentationIntervals = 0x8000000f;
	c.CursorCaps = 0x00000001;
	c.DevCaps = 0x001bbef0;
	c.PrimitiveMiscCaps = 0x002fcef2;
	c.RasterCaps = 0x07732191;
	c.ZCmpCaps = 0xff;
	c.SrcBlendCaps = 0x3fff;
	c.DestBlendCaps = 0x3fff;
	c.AlphaCmpCaps = 0xff;
	c.ShadeCaps = 0x00084208;
	c.TextureCaps = 0x0001ecc5;
	c.TextureFilterCaps = 0x03030700;
	c.CubeTextureFilterCaps = 0x03030300;
	c.VolumeTextureFilterCaps = 0x03030300;
	c.TextureAddressCaps = 0x3f;
	c.VolumeTextureAddressCaps = 0x3f;
	c.LineCaps = 0x1f;
	c.MaxTextureWidth = 16384;
	c.MaxTextureHeight = 16384;
	c.MaxVolumeExtent = 2048;
	c.MaxTextureRepeat = 8192;
	c.MaxTextureAspectRatio = 16384;
	c.MaxAnisotropy = 16;
	c.MaxVertexW = 1e10f;
	c.GuardBandLeft = -1e8f;
	c.GuardBandTop = -1e8f;
	c.GuardBandRight = 1e8f;
	c.GuardBandBottom = 1e8f;
	c.ExtentsAdjust = 0.0f;
	c.StencilCaps = 0x1ff;
	c.FVFCaps = 0x00180008;
	c.TextureOpCaps = 0x03feffff;
	c.MaxTextureBlendStages = 8;
	c.MaxSimultaneousTextures = 8;
	c.VertexProcessingCaps = 0x13b;
	c.MaxActiveLights = 8;
	c.MaxUserClipPlanes = 8;
	c.MaxVertexBlendMatrices = 4;
	c.MaxVertexBlendMatrixIndex = 0;
	c.MaxPointSize = 8192.0f;
	c.MaxPrimitiveCount = 0x00ffffff;
	c.MaxVertexIndex = 0x00ffffff;
	c.MaxStreams = 16;
	c.MaxStreamStride = 255;
	c.VertexShaderVersion = 0xfffe0300;
	c.MaxVertexShaderConst = 256;
	c.PixelShaderVersion = 0xffff0300;
	c.PixelShader1xMaxValue = 65504.0f;
	c.DevCaps2 = 0x51;
	c.MaxNpatchTessellationLevel = 0.0f;
	c.NumberOfAdaptersInGroup = 1;
	c.DeclTypes = 0x30f;
	c.NumSimultaneousRTs = 4;
	c.StretchRectFilterCaps = 0x03000300;
	c.VS20Caps.Caps = 1;
	c.VS20Caps.DynamicFlowControlDepth = 24;
	c.VS20Caps.NumTemps = 32;
	c.VS20Caps.StaticFlowControlDepth = 4;
	c.PS20Caps.Caps = 0x1f;
	c.PS20Caps.DynamicFlowControlDepth = 24;
	c.PS20Caps.NumTemps = 32;
	c.PS20Caps.StaticFlowControlDepth = 4;
	c.PS20Caps.NumInstructionSlots = 512;
	c.VertexTextureFilterCaps = 0x03030700;
	c.MaxVShaderInstructionsExecuted = 65535;
	c.MaxPShaderInstructionsExecuted = 65535;
	c.MaxVertexShader30InstructionSlots = 4096;
	c.MaxPixelShader30InstructionSlots = 4096;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL VkDebugCallback( VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
	const VkDebugUtilsMessengerCallbackDataEXT *pData, void *pUser )
{
	if ( severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT )
		Warning( "vulkan: %s\n", pData->pMessage );
	else if ( severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT )
		DevWarning( "vulkan: %s\n", pData->pMessage );
	return VK_FALSE;
}

bool CVkAdapters::Init()
{
	if ( m_Instance )
		return true;

	m_bValidation = CommandLine()->FindParm( "-vkvalidate" ) != 0;

	VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	app.pApplicationName = "shaderapivk13";
	app.pEngineName = "Source";
	app.apiVersion = VK_API_VERSION_1_3;

	CUtlVector<const char *> layers, exts;
	if ( m_bValidation )
	{
		layers.AddToTail( "VK_LAYER_KHRONOS_validation" );
		exts.AddToTail( VK_EXT_DEBUG_UTILS_EXTENSION_NAME );
	}
	exts.AddToTail( VK_KHR_SURFACE_EXTENSION_NAME );
	exts.AddToTail( "VK_KHR_win32_surface" );
	uint32_t nAvail = 0;
	vkEnumerateInstanceExtensionProperties( nullptr, &nAvail, nullptr );
	CUtlVector<VkExtensionProperties> avail;
	avail.SetCount( nAvail );
	vkEnumerateInstanceExtensionProperties( nullptr, &nAvail, avail.Base() );
	m_bSurfaceCaps2 = false;
	for ( const VkExtensionProperties &e : avail )
		m_bSurfaceCaps2 = m_bSurfaceCaps2 || !V_strcmp( e.extensionName, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME );
	if ( m_bSurfaceCaps2 )
		exts.AddToTail( VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME );

	VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	ci.pApplicationInfo = &app;
	ci.enabledLayerCount = layers.Count();
	ci.ppEnabledLayerNames = layers.Base();
	ci.enabledExtensionCount = exts.Count();
	ci.ppEnabledExtensionNames = exts.Base();
	VkResult res = vkCreateInstance( &ci, nullptr, &m_Instance );
	if ( res != VK_SUCCESS && m_bValidation )
	{
		Warning( "vulkan: no validation layer, going on without it\n" );
		m_bValidation = false;
		ci.enabledLayerCount = 0;
		ci.enabledExtensionCount = exts.Count() - 1;
		ci.ppEnabledExtensionNames = exts.Base() + 1;
		res = vkCreateInstance( &ci, nullptr, &m_Instance );
	}
	if ( res != VK_SUCCESS )
	{
		Warning( "vkCreateInstance failed (%d)\n", res );
		return false;
	}

	if ( m_bValidation )
	{
		Msg( "vulkan: validation layer on\n" );
		auto create = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr( m_Instance, "vkCreateDebugUtilsMessengerEXT" );
		VkDebugUtilsMessengerCreateInfoEXT mci = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
		mci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		mci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		mci.pfnUserCallback = VkDebugCallback;
		if ( create )
			create( m_Instance, &mci, nullptr, &m_Messenger );
	}

	uint32_t nPhys = 0;
	vkEnumeratePhysicalDevices( m_Instance, &nPhys, nullptr );
	CUtlVector<VkPhysicalDevice> phys;
	phys.SetCount( nPhys );
	vkEnumeratePhysicalDevices( m_Instance, &nPhys, phys.Base() );

	// d3d9 has an adapter per monitor, in DXGI's order. Each one maps to the Vulkan device with the same LUID.
	IDXGIFactory1 *pFactory = nullptr;
	if ( FAILED( CreateDXGIFactory1( __uuidof( IDXGIFactory1 ), (void **)&pFactory ) ) )
		pFactory = nullptr;

	for ( UINT a = 0; pFactory; a++ )
	{
		IDXGIAdapter1 *pAdapter = nullptr;
		if ( pFactory->EnumAdapters1( a, &pAdapter ) == DXGI_ERROR_NOT_FOUND )
			break;
		DXGI_ADAPTER_DESC1 desc;
		pAdapter->GetDesc1( &desc );

		VkPhysicalDevice match = VK_NULL_HANDLE;
		VkPhysicalDeviceIDProperties ids = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
		for ( VkPhysicalDevice p : phys )
		{
			VkPhysicalDeviceProperties2 props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
			ids = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
			props.pNext = &ids;
			vkGetPhysicalDeviceProperties2( p, &props );
			if ( ids.deviceLUIDValid && memcmp( ids.deviceLUID, &desc.AdapterLuid, VK_LUID_SIZE ) == 0 && props.properties.apiVersion >= VK_API_VERSION_1_3 )
			{
				match = p;
				break;
			}
		}

		LARGE_INTEGER umd = {};
		pAdapter->CheckInterfaceSupport( __uuidof( IDXGIDevice ), &umd );

		for ( UINT o = 0; match; o++ )
		{
			IDXGIOutput *pOutput = nullptr;
			if ( pAdapter->EnumOutputs( o, &pOutput ) == DXGI_ERROR_NOT_FOUND )
				break;
			DXGI_OUTPUT_DESC od;
			pOutput->GetDesc( &od );
			pOutput->Release();
			if ( !od.AttachedToDesktop )
				continue;

			Adapter_t &ad = m_Adapters[m_Adapters.AddToTail()];
			memset( &ad, 0, sizeof( ad ) );
			ad.physical = match;
			vkGetPhysicalDeviceProperties( match, &ad.props );
			vkGetPhysicalDeviceMemoryProperties( match, &ad.memory );
			ad.ids = ids;
			ad.dxgi = desc;
			ad.driverVersion = umd;
			ad.monitor = od.Monitor;
			wcsncpy( ad.outputName, od.DeviceName, ARRAYSIZE( ad.outputName ) );

			uint32_t nFamilies = 0;
			vkGetPhysicalDeviceQueueFamilyProperties( match, &nFamilies, nullptr );
			CUtlVector<VkQueueFamilyProperties> families;
			families.SetCount( nFamilies );
			vkGetPhysicalDeviceQueueFamilyProperties( match, &nFamilies, families.Base() );
			ad.queueFamily = 0;
			for ( uint32_t q = 0; q < nFamilies; q++ )
			{
				if ( families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT )
				{
					ad.queueFamily = q;
					break;
				}
			}
		}
		pAdapter->Release();
	}
	if ( pFactory )
		pFactory->Release();

	// d3d9 puts the primary monitor first
	for ( int i = 1; i < m_Adapters.Count(); i++ )
	{
		MONITORINFO mi = { sizeof( mi ) };
		if ( GetMonitorInfo( m_Adapters[i].monitor, &mi ) && ( mi.dwFlags & MONITORINFOF_PRIMARY ) )
		{
			Adapter_t primary = m_Adapters[i];
			m_Adapters.Remove( i );
			m_Adapters.InsertBefore( 0, primary );
			break;
		}
	}

	if ( !m_Adapters.Count() )
	{
		Warning( "vulkan: no Vulkan 1.3 device drives a monitor\n" );
		return false;
	}

	bool bFloatDepth = false;
	for ( int i = 0; i < m_Adapters.Count(); i++ )
	{
		for ( VkFormat format : { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_X8_D24_UNORM_PACK32 } )
			bFloatDepth |= !FormatSupported( i, format, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, VK_IMAGE_TYPE_2D,
				VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT );
	}
	VkUseFloatDepth( bFloatDepth );
	return true;
}

void CVkAdapters::Shutdown()
{
	m_Adapters.RemoveAll();
	if ( m_Messenger )
	{
		auto destroy = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr( m_Instance, "vkDestroyDebugUtilsMessengerEXT" );
		if ( destroy )
			destroy( m_Instance, m_Messenger, nullptr );
		m_Messenger = VK_NULL_HANDLE;
	}
	if ( m_Instance )
	{
		vkDestroyInstance( m_Instance, nullptr );
		m_Instance = VK_NULL_HANDLE;
	}
}

HRESULT CVkAdapters::GetAdapterIdentifier( UINT adapter, DWORD flags, D3DADAPTER_IDENTIFIER9 *pIdent )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	const Adapter_t &ad = m_Adapters[adapter];
	memset( pIdent, 0, sizeof( *pIdent ) );
	WideCharToMultiByte( CP_ACP, 0, ad.dxgi.Description, -1, pIdent->Description, sizeof( pIdent->Description ), nullptr, nullptr );
	WideCharToMultiByte( CP_ACP, 0, ad.outputName, -1, pIdent->DeviceName, sizeof( pIdent->DeviceName ), nullptr, nullptr );
	V_strncpy( pIdent->Driver, "shaderapivk13", sizeof( pIdent->Driver ) );
	pIdent->DriverVersion = ad.driverVersion;
	pIdent->VendorId = ad.dxgi.VendorId;
	pIdent->DeviceId = ad.dxgi.DeviceId;
	pIdent->SubSysId = ad.dxgi.SubSysId;
	pIdent->Revision = ad.dxgi.Revision;
	memcpy( &pIdent->DeviceIdentifier, ad.ids.deviceUUID, sizeof( GUID ) );
	pIdent->WHQLLevel = 1;
	return D3D_OK;
}

HRESULT CVkAdapters::GetDeviceCaps( UINT adapter, D3DDEVTYPE type, D3DCAPS9 *pCaps )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	const Adapter_t &ad = m_Adapters[adapter];
	const VkPhysicalDeviceLimits &lim = ad.props.limits;

	FillReferenceCaps( *pCaps );
	pCaps->AdapterOrdinal = adapter;
	pCaps->MaxTextureWidth = MIN( pCaps->MaxTextureWidth, lim.maxImageDimension2D );
	pCaps->MaxTextureHeight = MIN( pCaps->MaxTextureHeight, lim.maxImageDimension2D );
	pCaps->MaxTextureAspectRatio = MIN( pCaps->MaxTextureAspectRatio, lim.maxImageDimension2D );
	pCaps->MaxVolumeExtent = MIN( pCaps->MaxVolumeExtent, lim.maxImageDimension3D );
	pCaps->MaxAnisotropy = MIN( pCaps->MaxAnisotropy, (DWORD)lim.maxSamplerAnisotropy );
	pCaps->MaxUserClipPlanes = MIN( pCaps->MaxUserClipPlanes, lim.maxClipDistances );
	pCaps->MaxPointSize = MIN( pCaps->MaxPointSize, lim.pointSizeRange[1] );

	// the group is every monitor on the same gpu
	pCaps->NumberOfAdaptersInGroup = 0;
	pCaps->MasterAdapterOrdinal = adapter;
	for ( int i = 0; i < m_Adapters.Count(); i++ )
	{
		if ( m_Adapters[i].physical != ad.physical )
			continue;
		if ( !pCaps->NumberOfAdaptersInGroup )
			pCaps->MasterAdapterOrdinal = i;
		if ( i == (int)adapter )
			pCaps->AdapterOrdinalInGroup = pCaps->NumberOfAdaptersInGroup;
		pCaps->NumberOfAdaptersInGroup++;
	}
	if ( pCaps->MasterAdapterOrdinal != adapter )
		pCaps->NumberOfAdaptersInGroup = 0;
	return D3D_OK;
}

HRESULT CVkAdapters::GetAdapterDisplayMode( UINT adapter, D3DDISPLAYMODE *pMode )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	DEVMODEW dm = { 0 };
	dm.dmSize = sizeof( dm );
	if ( !EnumDisplaySettingsW( m_Adapters[adapter].outputName, ENUM_CURRENT_SETTINGS, &dm ) )
		return D3DERR_NOTAVAILABLE;
	pMode->Width = dm.dmPelsWidth;
	pMode->Height = dm.dmPelsHeight;
	pMode->RefreshRate = dm.dmDisplayFrequency;
	pMode->Format = D3DFMT_X8R8G8B8;
	return D3D_OK;
}

// d3d9 lists 32 bit modes once per size and refresh rate
static bool NthMode( const wchar_t *pOutput, UINT n, D3DDISPLAYMODE *pMode, UINT *pCount )
{
	UINT found = 0;
	DEVMODEW dm = { 0 };
	dm.dmSize = sizeof( dm );
	struct Seen_t
	{
		DWORD w, h, hz;
	};
	CUtlVector<Seen_t> seen;
	for ( DWORD i = 0; EnumDisplaySettingsW( pOutput, i, &dm ); i++ )
	{
		if ( dm.dmBitsPerPel != 32 )
			continue;
		bool bDup = false;
		for ( const Seen_t &s : seen )
			bDup |= s.w == dm.dmPelsWidth && s.h == dm.dmPelsHeight && s.hz == dm.dmDisplayFrequency;
		if ( bDup )
			continue;
		seen.AddToTail( { dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency } );
		if ( pMode && found == n )
		{
			pMode->Width = dm.dmPelsWidth;
			pMode->Height = dm.dmPelsHeight;
			pMode->RefreshRate = dm.dmDisplayFrequency;
			pMode->Format = D3DFMT_X8R8G8B8;
			return true;
		}
		found++;
	}
	if ( pCount )
		*pCount = found;
	return false;
}

UINT CVkAdapters::GetAdapterModeCount( UINT adapter, D3DFORMAT format )
{
	if ( adapter >= (UINT)m_Adapters.Count() || format != D3DFMT_X8R8G8B8 )
		return 0;
	UINT n = 0;
	NthMode( m_Adapters[adapter].outputName, 0, nullptr, &n );
	return n;
}

HRESULT CVkAdapters::EnumAdapterModes( UINT adapter, D3DFORMAT format, UINT mode, D3DDISPLAYMODE *pMode )
{
	if ( adapter >= (UINT)m_Adapters.Count() || format != D3DFMT_X8R8G8B8 )
		return D3DERR_INVALIDCALL;
	return NthMode( m_Adapters[adapter].outputName, mode, pMode, nullptr ) ? D3D_OK : D3DERR_INVALIDCALL;
}

HRESULT CVkAdapters::CheckDeviceType( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, D3DFORMAT backBufferFormat, BOOL bWindowed )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	if ( backBufferFormat == D3DFMT_UNKNOWN )
		backBufferFormat = adapterFormat;
	bool ok = ( backBufferFormat == D3DFMT_X8R8G8B8 || backBufferFormat == D3DFMT_A8R8G8B8 ) && adapterFormat == D3DFMT_X8R8G8B8;
	return ok ? D3D_OK : D3DERR_NOTAVAILABLE;
}

bool CVkAdapters::FormatSupported( UINT adapter, VkFormat format, VkFormatFeatureFlags features, VkImageType type, VkImageUsageFlags usage )
{
	// test aid: a card without the 24-bit depth formats
	static const bool s_bNo24 = CommandLine()->FindParm( "-gmx_test_no_d24" ) != 0;
	if ( s_bNo24 && ( format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_X8_D24_UNORM_PACK32 ) )
		return false;
	VkFormatProperties props;
	vkGetPhysicalDeviceFormatProperties( m_Adapters[adapter].physical, format, &props );
	if ( ( props.optimalTilingFeatures & features ) != features )
		return false;
	VkImageFormatProperties ifp;
	return vkGetPhysicalDeviceImageFormatProperties( m_Adapters[adapter].physical, format, type, VK_IMAGE_TILING_OPTIMAL, usage, 0, &ifp ) == VK_SUCCESS;
}

HRESULT CVkAdapters::CheckDeviceFormat( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, DWORD usage, D3DRESOURCETYPE rtype, D3DFORMAT format )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;

	// first what the d3d9 driver would say
	unsigned int want = 0;
	if ( usage & D3DUSAGE_RENDERTARGET ) want |= VKQ_RT;
	if ( usage & D3DUSAGE_DEPTHSTENCIL ) want |= VKQ_DS;
	if ( usage & D3DUSAGE_DYNAMIC ) want |= VKQ_DYNAMIC;
	if ( usage & D3DUSAGE_AUTOGENMIPMAP ) want |= VKQ_AUTOGEN;
	if ( usage & D3DUSAGE_QUERY_FILTER ) want |= VKQ_FILTER;
	if ( usage & D3DUSAGE_QUERY_SRGBREAD ) want |= VKQ_SRGBREAD;
	if ( usage & D3DUSAGE_QUERY_SRGBWRITE ) want |= VKQ_SRGBWRITE;
	if ( usage & D3DUSAGE_QUERY_VERTEXTEXTURE ) want |= VKQ_VERTEXTEXTURE;
	if ( usage & D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING ) want |= VKQ_PPBLEND;
	if ( usage & D3DUSAGE_QUERY_WRAPANDMIP ) want |= VKQ_WRAPANDMIP;
	if ( usage & D3DUSAGE_QUERY_LEGACYBUMPMAP ) want |= VKQ_LEGACYBUMP;
	if ( !want )
		want = VKQ_BASE;

	const D3D9Answer_t *pAnswer = nullptr;
	for ( const D3D9Answer_t &a : s_D3D9Answers )
	{
		if ( a.format == format && a.type == rtype )
			pAnswer = &a;
	}
	if ( !pAnswer || ( pAnswer->usage & want ) != want )
		return D3DERR_NOTAVAILABLE;

	// fourcc hacks with no image behind them, NVIDIA's driver exposes these
	const VkFormatInfo_t *pInfo = VkFormatInfo( format );
	if ( !pInfo )
		return m_Adapters[adapter].props.vendorID == 0x10de ? D3D_OK : D3DERR_NOTAVAILABLE;

	// then whether Vulkan can do it
	VkImageType imageType = rtype == D3DRTYPE_VOLUMETEXTURE ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	VkFormatFeatureFlags feats = 0;
	VkImageUsageFlags iu = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if ( rtype != D3DRTYPE_SURFACE || !( want & ( VKQ_RT | VKQ_DS ) ) )
	{
		feats |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
		iu |= VK_IMAGE_USAGE_SAMPLED_BIT;
	}
	if ( want & VKQ_FILTER )
		feats |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
	if ( want & VKQ_RT )
	{
		feats |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
		iu |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}
	if ( want & VKQ_PPBLEND && want & VKQ_RT )
		feats |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
	if ( want & VKQ_DS )
	{
		feats |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
		iu |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	}
	if ( want & VKQ_AUTOGEN )
		feats |= VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
	if ( !FormatSupported( adapter, pInfo->format, feats, imageType, iu ) )
		return D3DERR_NOTAVAILABLE;
	if ( ( want & ( VKQ_SRGBREAD | VKQ_SRGBWRITE ) ) && pInfo->srgb != VK_FORMAT_UNDEFINED )
	{
		VkFormatFeatureFlags sf = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
		if ( want & VKQ_SRGBWRITE )
			sf |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
		if ( !FormatSupported( adapter, pInfo->srgb, sf, imageType, VK_IMAGE_USAGE_SAMPLED_BIT ) )
			return D3DERR_NOTAVAILABLE;
	}
	return D3D_OK;
}

HRESULT CVkAdapters::CheckDeviceMultiSampleType( UINT adapter, D3DDEVTYPE type, D3DFORMAT format, BOOL bWindowed, D3DMULTISAMPLE_TYPE samples, DWORD *pQualityLevels )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	if ( pQualityLevels )
		*pQualityLevels = 1;
	if ( samples == D3DMULTISAMPLE_NONE )
		return D3D_OK;

	// d3d9 drivers stop at 8x for every format they multisample
	const VkFormatInfo_t *pInfo = VkFormatInfo( format );
	if ( !pInfo || samples > D3DMULTISAMPLE_8_SAMPLES || ( samples & ( samples - 1 ) ) )
		return D3DERR_NOTAVAILABLE;
	const VkPhysicalDeviceLimits &lim = m_Adapters[adapter].props.limits;
	VkSampleCountFlags counts = pInfo->depth ? lim.framebufferDepthSampleCounts : lim.framebufferColorSampleCounts;
	return ( counts & samples ) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT CVkAdapters::CheckDepthStencilMatch( UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFormat, D3DFORMAT rtFormat, D3DFORMAT dsFormat )
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	return CheckDeviceFormat( adapter, type, adapterFormat, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, dsFormat );
}

HRESULT CVkAdapters::CreateDevice( UINT adapter, D3DDEVTYPE type, HWND hFocusWindow, DWORD flags, D3DPRESENT_PARAMETERS *pParams, CVkDevice **ppDevice )
{
	*ppDevice = nullptr;
	if ( adapter >= (UINT)m_Adapters.Count() )
		return D3DERR_INVALIDCALL;
	CVkDevice *pDevice = new CVkDevice;
	HWND hWnd = pParams->hDeviceWindow ? pParams->hDeviceWindow : hFocusWindow;
	if ( !pDevice->Init( this, adapter, hWnd, pParams ) )
	{
		pDevice->Release();
		return D3DERR_NOTAVAILABLE;
	}
	*ppDevice = pDevice;
	GmxDeviceMade( pDevice );
	return D3D_OK;
}

VkDeviceSize CVkAdapters::DeviceLocalBytes( UINT adapter ) const
{
	if ( adapter >= (UINT)m_Adapters.Count() )
		return 0;
	return m_Adapters[adapter].dxgi.DedicatedVideoMemory;
}
