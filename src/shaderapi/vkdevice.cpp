#include "vkdevice.h"

#include <vulkan/vulkan_win32.h>

#include <string.h>

#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include "vk_mem_alloc.h"

#include "tier0/dbg.h"
#include "tier1/utlstring.h"
#include "tier1/strtools.h"
#include "tier1/utldict.h"

#include "tier0/memdbgon.h"

void VkTodo( const char *pName )
{
	static CUtlDict<int, int> s_Seen;
	if ( s_Seen.Find( pName ) != s_Seen.InvalidIndex() )
		return;
	s_Seen.Insert( pName, 1 );
	Warning( "vk13: %s isn't done yet\n", pName );
}

template <class T> static void SafeAssign( T *&pSlot, T *pNew )
{
	if ( pNew )
		pNew->AddRef();
	if ( pSlot )
		pSlot->Release();
	pSlot = pNew;
}

CVkDevice::CVkDevice()
{
	m_pAdapters = nullptr;
	m_nAdapter = 0;
	m_Physical = VK_NULL_HANDLE;
	m_Device = VK_NULL_HANDLE;
	m_Queue = VK_NULL_HANDLE;
	m_QueueFamily = 0;
	m_Allocator = nullptr;
	m_Cmd = VK_NULL_HANDLE;
	m_UploadCmd = VK_NULL_HANDLE;
	m_nSubmission = 1;
	m_nCompleted = 0;
	m_pBackBuffer = nullptr;
	m_pAutoDepth = nullptr;
	memset( m_pRenderTargets, 0, sizeof( m_pRenderTargets ) );
	m_pDepthStencil = nullptr;
	m_bRendering = false;
	m_bRenderingSRGB = false;
	m_bRenderingDepth = false;
	memset( &m_Viewport, 0, sizeof( m_Viewport ) );
	memset( &m_Scissor, 0, sizeof( m_Scissor ) );
	memset( m_RenderStates, 0, sizeof( m_RenderStates ) );
	memset( m_SamplerStates, 0, sizeof( m_SamplerStates ) );
	memset( m_SlotSamplers, 0, sizeof( m_SlotSamplers ) );
	m_bStateLost = true;
	memset( m_TextureStageStates, 0, sizeof( m_TextureStageStates ) );
	memset( m_pTextures, 0, sizeof( m_pTextures ) );
	m_pVertexShader = m_pPixelShader = nullptr;
	m_pDecl = nullptr;
	m_FVF = 0;
	memset( m_Streams, 0, sizeof( m_Streams ) );
	for ( UINT &f : m_StreamFreq )
		f = 1;
	m_pIndices = nullptr;
	memset( m_VSConstF, 0, sizeof( m_VSConstF ) );
	memset( m_VSConstI, 0, sizeof( m_VSConstI ) );
	memset( m_VSConstB, 0, sizeof( m_VSConstB ) );
	memset( m_PSConstF, 0, sizeof( m_PSConstF ) );
	memset( m_PSConstI, 0, sizeof( m_PSConstI ) );
	memset( m_PSConstB, 0, sizeof( m_PSConstB ) );
	memset( m_ClipPlanes, 0, sizeof( m_ClipPlanes ) );
	memset( m_Transforms, 0, sizeof( m_Transforms ) );
	memset( m_Lights, 0, sizeof( m_Lights ) );
	memset( m_LightEnabled, 0, sizeof( m_LightEnabled ) );
	memset( &m_Material, 0, sizeof( m_Material ) );
	m_pDrawCache = nullptr;
	m_SetLayout = VK_NULL_HANDLE;
	m_PipelineLayout = VK_NULL_HANDLE;
	m_pfnPushDescriptorSet = nullptr;
	m_PipelineCache = VK_NULL_HANDLE;
	m_nPipelinesMade = 0;
	m_flPipelineMade = m_flPipelinesSaved = 0.0;
	m_pResolveTemp = nullptr;
	m_nUploadChunk = -1;
	memset( m_pDummyTextures, 0, sizeof( m_pDummyTextures ) );
	memset( m_pGmxCascades, 0, sizeof( m_pGmxCascades ) );
	m_pGmxNoCascade = nullptr;
	m_GmxCompareSampler = VK_NULL_HANDLE;
	m_pDummyVertices = nullptr;
	m_bUPActive = false;
	m_nUPStride = 0;
	m_bVSConstsDirty = m_bPSConstsDirty = true;
	m_nVSConstSubmission = m_nPSConstSubmission = 0;
	m_nWindowFrame = 1;
	m_pVSyncWindow = &m_Window;
	m_bVSync = true;
	for ( int i = 0; i < 256; i++ )
		m_GammaRamp[i][0] = m_GammaRamp[i][1] = m_GammaRamp[i][2] = m_GammaRamp[i][3] = i / 255.0f;
	m_bGammaIdentity = true;
	m_GammaSetLayout = VK_NULL_HANDLE;
	m_GammaLayout = VK_NULL_HANDLE;
	m_GammaPipeline = VK_NULL_HANDLE;
	m_GammaFormat = VK_FORMAT_UNDEFINED;
	m_GammaSamplers[0] = m_GammaSamplers[1] = VK_NULL_HANDLE;
	m_OcclusionPool = VK_NULL_HANDLE;
	m_nNextQuerySlot = 0;
	m_pActiveOcclusion = nullptr;
	m_bPreciseOcclusion = false;
}

CVkDevice::~CVkDevice()
{
}

// d3d9's defaults, from the docs for each state
void CVkDevice::ResetState()
{
	VK_LOCK();
	static const struct
	{
		D3DRENDERSTATETYPE state;
		DWORD value;
	} s_Defaults[] = {
		{ D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_SHADEMODE, D3DSHADE_GOURAUD },
		{ D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_LASTPIXEL, TRUE },
		{ D3DRS_SRCBLEND, D3DBLEND_ONE }, { D3DRS_DESTBLEND, D3DBLEND_ZERO }, { D3DRS_CULLMODE, D3DCULL_CCW },
		{ D3DRS_ZFUNC, D3DCMP_LESSEQUAL }, { D3DRS_ALPHAREF, 0 }, { D3DRS_ALPHAFUNC, D3DCMP_ALWAYS },
		{ D3DRS_DITHERENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_FOGENABLE, FALSE },
		{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_FOGCOLOR, 0 }, { D3DRS_FOGTABLEMODE, D3DFOG_NONE },
		{ D3DRS_FOGSTART, 0 }, { D3DRS_FOGEND, 0x3f800000 }, { D3DRS_FOGDENSITY, 0x3f800000 },
		{ D3DRS_RANGEFOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE }, { D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP },
		{ D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP }, { D3DRS_STENCILPASS, D3DSTENCILOP_KEEP }, { D3DRS_STENCILFUNC, D3DCMP_ALWAYS },
		{ D3DRS_STENCILREF, 0 }, { D3DRS_STENCILMASK, 0xffffffff }, { D3DRS_STENCILWRITEMASK, 0xffffffff },
		{ D3DRS_TEXTUREFACTOR, 0xffffffff }, { D3DRS_CLIPPING, TRUE }, { D3DRS_LIGHTING, TRUE },
		{ D3DRS_AMBIENT, 0 }, { D3DRS_FOGVERTEXMODE, D3DFOG_NONE }, { D3DRS_COLORVERTEX, TRUE },
		{ D3DRS_LOCALVIEWER, TRUE }, { D3DRS_NORMALIZENORMALS, FALSE }, { D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1 },
		{ D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2 }, { D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL },
		{ D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL }, { D3DRS_VERTEXBLEND, D3DVBF_DISABLE },
		{ D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_POINTSIZE, 0x3f800000 }, { D3DRS_POINTSIZE_MIN, 0x3f800000 },
		{ D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_POINTSCALEENABLE, FALSE }, { D3DRS_POINTSCALE_A, 0x3f800000 },
		{ D3DRS_POINTSCALE_B, 0 }, { D3DRS_POINTSCALE_C, 0 }, { D3DRS_MULTISAMPLEANTIALIAS, TRUE },
		{ D3DRS_MULTISAMPLEMASK, 0xffffffff }, { D3DRS_PATCHEDGESTYLE, D3DPATCHEDGE_DISCRETE },
		{ D3DRS_POINTSIZE_MAX, 0x46000000 }, { D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xf },
		{ D3DRS_TWEENFACTOR, 0 }, { D3DRS_BLENDOP, D3DBLENDOP_ADD }, { D3DRS_POSITIONDEGREE, D3DDEGREE_CUBIC },
		{ D3DRS_NORMALDEGREE, D3DDEGREE_LINEAR }, { D3DRS_SCISSORTESTENABLE, FALSE }, { D3DRS_SLOPESCALEDEPTHBIAS, 0 },
		{ D3DRS_ANTIALIASEDLINEENABLE, FALSE }, { D3DRS_MINTESSELLATIONLEVEL, 0x3f800000 }, { D3DRS_MAXTESSELLATIONLEVEL, 0x3f800000 },
		{ D3DRS_TWOSIDEDSTENCILMODE, FALSE }, { D3DRS_CCW_STENCILFAIL, D3DSTENCILOP_KEEP }, { D3DRS_CCW_STENCILZFAIL, D3DSTENCILOP_KEEP },
		{ D3DRS_CCW_STENCILPASS, D3DSTENCILOP_KEEP }, { D3DRS_CCW_STENCILFUNC, D3DCMP_ALWAYS }, { D3DRS_COLORWRITEENABLE1, 0xf },
		{ D3DRS_COLORWRITEENABLE2, 0xf }, { D3DRS_COLORWRITEENABLE3, 0xf }, { D3DRS_BLENDFACTOR, 0xffffffff },
		{ D3DRS_SRGBWRITEENABLE, 0 }, { D3DRS_DEPTHBIAS, 0 }, { D3DRS_SEPARATEALPHABLENDENABLE, FALSE },
		{ D3DRS_SRCBLENDALPHA, D3DBLEND_ONE }, { D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO }, { D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD },
	};
	for ( auto &d : s_Defaults )
		m_RenderStates[d.state] = d.value;
	m_bDrawStateSet = true;

	memset( m_SlotSamplers, 0, sizeof( m_SlotSamplers ) );
	for ( auto &s : m_SamplerStates )
	{
		s[D3DSAMP_ADDRESSU] = s[D3DSAMP_ADDRESSV] = s[D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
		s[D3DSAMP_BORDERCOLOR] = 0;
		s[D3DSAMP_MAGFILTER] = s[D3DSAMP_MINFILTER] = D3DTEXF_POINT;
		s[D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
		s[D3DSAMP_MIPMAPLODBIAS] = 0;
		s[D3DSAMP_MAXMIPLEVEL] = 0;
		s[D3DSAMP_MAXANISOTROPY] = 1;
		s[D3DSAMP_SRGBTEXTURE] = 0;
		s[D3DSAMP_ELEMENTINDEX] = 0;
		s[D3DSAMP_DMAPOFFSET] = 0;
	}
}

bool CVkDevice::Init( CVkAdapters *pAdapters, UINT adapter, HWND hWnd, D3DPRESENT_PARAMETERS *pParams )
{
	VK_LOCK();
	m_pAdapters = pAdapters;
	m_nAdapter = adapter;
	m_Physical = pAdapters->PhysicalDevice( adapter );
	m_Props = pAdapters->Props( adapter );
	m_QueueFamily = pAdapters->QueueFamily( adapter );
	m_Window.hWnd = hWnd;

	VkPhysicalDeviceFeatures avail;
	vkGetPhysicalDeviceFeatures( m_Physical, &avail );

	VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
	f13.dynamicRendering = VK_TRUE;
	f13.synchronization2 = VK_TRUE;
	f13.maintenance4 = VK_TRUE;
	// texkill keeps helper lanes alive for derivatives, like d3d9
	f13.shaderDemoteToHelperInvocation = VK_TRUE;
	VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
	f12.pNext = &f13;
	f12.timelineSemaphore = VK_TRUE;
	f12.hostQueryReset = VK_TRUE;
	// what vkcull.cpp takes
	VkPhysicalDeviceVulkan12Features avail12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
	VkPhysicalDeviceFeatures2 query12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
	query12.pNext = &avail12;
	vkGetPhysicalDeviceFeatures2( m_Physical, &query12 );
	m_bCullFeatures = avail12.drawIndirectCount && avail12.bufferDeviceAddress && avail.multiDrawIndirect && avail.drawIndirectFirstInstance;
	f12.drawIndirectCount = f12.bufferDeviceAddress = m_bCullFeatures;
	VkPhysicalDeviceFeatures2 feats = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
	feats.pNext = &f12;
	feats.features.samplerAnisotropy = avail.samplerAnisotropy;
	feats.features.fillModeNonSolid = avail.fillModeNonSolid;
	feats.features.depthBiasClamp = avail.depthBiasClamp;
	feats.features.textureCompressionBC = avail.textureCompressionBC;
	feats.features.shaderClipDistance = avail.shaderClipDistance;
	feats.features.independentBlend = avail.independentBlend;
	feats.features.depthClamp = avail.depthClamp;
	m_bDepthClamp = avail.depthClamp;
	feats.features.largePoints = avail.largePoints;
	// d3d9 counts exact samples
	feats.features.occlusionQueryPrecise = avail.occlusionQueryPrecise;
	m_bPreciseOcclusion = avail.occlusionQueryPrecise != 0;
	feats.features.wideLines = avail.wideLines;
	feats.features.multiDrawIndirect = feats.features.drawIndirectFirstInstance = m_bCullFeatures;

	float priority = 1.0f;
	VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
	qci.queueFamilyIndex = m_QueueFamily;
	qci.queueCount = 1;
	qci.pQueuePriorities = &priority;

	CUtlVector<const char *> exts;
	exts.AddToTail( VK_KHR_SWAPCHAIN_EXTENSION_NAME );
	exts.AddToTail( VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME );

	// bresenham lines are closer to d3d9's diamond exit rule than rectangles
	uint32_t nAvail = 0;
	vkEnumerateDeviceExtensionProperties( m_Physical, nullptr, &nAvail, nullptr );
	CUtlVector<VkExtensionProperties> availExts;
	availExts.SetCount( nAvail );
	vkEnumerateDeviceExtensionProperties( m_Physical, nullptr, &nAvail, availExts.Base() );
	VkPhysicalDeviceLineRasterizationFeaturesKHR lineFeats = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_KHR };
	m_bBresenhamLines = false;
	// d3d9 filters each cube face on its own
	VkPhysicalDeviceNonSeamlessCubeMapFeaturesEXT cubeFeats = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NON_SEAMLESS_CUBE_MAP_FEATURES_EXT };
	m_bNonSeamlessCube = false;
	m_bFullScreenChoice = false;
	for ( const VkExtensionProperties &e : availExts )
	{
		if ( !V_strcmp( e.extensionName, VK_KHR_LINE_RASTERIZATION_EXTENSION_NAME ) )
		{
			VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
			VkPhysicalDeviceLineRasterizationFeaturesKHR supported = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_KHR };
			query.pNext = &supported;
			vkGetPhysicalDeviceFeatures2( m_Physical, &query );
			if ( supported.bresenhamLines )
			{
				m_bBresenhamLines = true;
				lineFeats.bresenhamLines = VK_TRUE;
				lineFeats.pNext = feats.pNext;
				feats.pNext = &lineFeats;
				exts.AddToTail( VK_KHR_LINE_RASTERIZATION_EXTENSION_NAME );
			}
		}
		else if ( !V_strcmp( e.extensionName, VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME ) && pAdapters->HasSurfaceCaps2() )
		{
			m_bFullScreenChoice = true;
			exts.AddToTail( VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME );
		}
		else if ( !V_strcmp( e.extensionName, VK_EXT_NON_SEAMLESS_CUBE_MAP_EXTENSION_NAME ) )
		{
			VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
			VkPhysicalDeviceNonSeamlessCubeMapFeaturesEXT supported = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NON_SEAMLESS_CUBE_MAP_FEATURES_EXT };
			query.pNext = &supported;
			vkGetPhysicalDeviceFeatures2( m_Physical, &query );
			if ( supported.nonSeamlessCubeMap )
			{
				m_bNonSeamlessCube = true;
				cubeFeats.nonSeamlessCubeMap = VK_TRUE;
				cubeFeats.pNext = feats.pNext;
				feats.pNext = &cubeFeats;
				exts.AddToTail( VK_EXT_NON_SEAMLESS_CUBE_MAP_EXTENSION_NAME );
			}
		}
	}

	VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
	dci.pNext = &feats;
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = exts.Count();
	dci.ppEnabledExtensionNames = exts.Base();
	VkResult res = vkCreateDevice( m_Physical, &dci, nullptr, &m_Device );
	if ( res != VK_SUCCESS )
	{
		Warning( "vkCreateDevice failed (%d)\n", res );
		return false;
	}
	vkGetDeviceQueue( m_Device, m_QueueFamily, 0, &m_Queue );

	VmaAllocatorCreateInfo aci = {};
	aci.vulkanApiVersion = VK_API_VERSION_1_3;
	aci.physicalDevice = m_Physical;
	aci.device = m_Device;
	aci.instance = pAdapters->Instance();
	if ( m_bCullFeatures )
		aci.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
	// a block goes back to the driver once nothing's in it: as the player moves over a big map, small ones empty sooner
	aci.preferredLargeHeapBlockSize = 32 << 20;
	if ( vmaCreateAllocator( &aci, &m_Allocator ) != VK_SUCCESS )
		return false;

	for ( VkCommandBuffer &cmd : m_LostCmds )
	{
		cmd = MakeCmd();
		if ( !cmd )
			return false;
	}

	ResetState();
	if ( !InitDraw() || !InitQueries() )
		return false;
	InitCull();
	return CreateBackBuffer( pParams );
}

bool CVkDevice::CreateBackBuffer( D3DPRESENT_PARAMETERS *pParams )
{
	VK_LOCK();
	SafeAssign( m_pRenderTargets[0], (CVkSurface *)nullptr );
	SafeAssign( m_pDepthStencil, (CVkSurface *)nullptr );
	TargetsChanged();
	if ( m_pBackBuffer )
	{
		m_pBackBuffer->Release();
		m_pBackBuffer = nullptr;
	}
	if ( m_pAutoDepth )
	{
		m_pAutoDepth->Release();
		m_pAutoDepth = nullptr;
	}

	m_Params = *pParams;
	m_bVSync = m_Params.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
	// made again at the next present with the new size and vsync
	DestroySwapchains();
	if ( m_Params.hDeviceWindow && m_Params.hDeviceWindow != m_Window.hWnd )
	{
		RemoveWindow( m_Params.hDeviceWindow );
		DestroySwapchain( m_Window, true );
		m_Window.hWnd = m_Params.hDeviceWindow;
	}
	if ( !m_Params.BackBufferWidth || !m_Params.BackBufferHeight )
	{
		RECT r;
		GetClientRect( m_Window.hWnd, &r );
		m_Params.BackBufferWidth = MAX( 1, r.right - r.left );
		m_Params.BackBufferHeight = MAX( 1, r.bottom - r.top );
	}
	if ( m_Params.BackBufferFormat == D3DFMT_UNKNOWN )
		m_Params.BackBufferFormat = D3DFMT_X8R8G8B8;
	*pParams = m_Params;

	if ( FAILED( CreateRenderTarget( m_Params.BackBufferWidth, m_Params.BackBufferHeight, m_Params.BackBufferFormat, m_Params.MultiSampleType, 0, FALSE, &m_pBackBuffer, nullptr ) ) )
		return false;
	if ( m_Params.EnableAutoDepthStencil )
	{
		if ( FAILED( CreateDepthStencilSurface( m_Params.BackBufferWidth, m_Params.BackBufferHeight, m_Params.AutoDepthStencilFormat, m_Params.MultiSampleType, 0, FALSE, &m_pAutoDepth, nullptr ) ) )
			return false;
	}

	SetRenderTarget( 0, m_pBackBuffer );
	SetDepthStencilSurface( m_pAutoDepth );
	return true;
}

ULONG CVkDevice::Release()
{
	VK_LOCK();
	GmxDeviceGone( this );
	Shutdown();
	// whoever still has one can let it go later
	for ( CVkTexture *p : m_Textures )
		p->m_nMade = -1;
	for ( CVkBuffer *p : m_Buffers )
		p->m_nMade = -1;
	for ( CVkShader *p : m_Shaders )
		p->m_nMade = -1;
	for ( CVkQuery *p : m_Queries )
		p->m_nMade = -1;
	delete this;
	return 0;
}

// Everything Vulkan has of it, the resources' too
void CVkDevice::Shutdown()
{
	VK_LOCK();
	if ( !m_Device )
		return;
	EndRendering();
	if ( m_Cmd || m_UploadCmd )
		Submit();
	vkDeviceWaitIdle( m_Device );
	// they're through or never will be
	for ( const Submission_t &s : m_InFlight )
		m_FreeFences.AddToTail( s.fence );
	m_InFlight.RemoveAll();
	m_nCompleted = m_nSubmission;

	ShutdownCull();
	ShutdownWater();
	ShutdownAir();
	ShutdownDraw();
	for ( NativeModule_t &m : m_NativeModules )
	{
		if ( m.module )
			vkDestroyShaderModule( m_Device, m.module, nullptr );
	}
	m_NativeModules.RemoveAll();
	ShutdownQueries();
	while ( m_Windows.Count() )
		RemoveWindow( m_Windows.Tail()->hWnd );
	DestroySwapchain( m_Window, true );
	DestroyGamma();

	for ( CVkSurface *&p : m_pRenderTargets )
		SafeAssign( p, (CVkSurface *)nullptr );
	SafeAssign( m_pDepthStencil, (CVkSurface *)nullptr );
	TargetsChanged();
	for ( CVkTexture *&p : m_pTextures )
		SafeAssign( p, (CVkTexture *)nullptr );
	SafeAssign( m_pVertexShader, (CVkShader *)nullptr );
	SafeAssign( m_pPixelShader, (CVkShader *)nullptr );
	SafeAssign( m_pDecl, (CVkVertexDecl *)nullptr );
	for ( Stream_t &s : m_Streams )
		SafeAssign( s.pBuffer, (CVkBuffer *)nullptr );
	SafeAssign( m_pIndices, (CVkBuffer *)nullptr );
	if ( m_pBackBuffer )
		m_pBackBuffer->Release();
	if ( m_pAutoDepth )
		m_pAutoDepth->Release();
	m_pBackBuffer = m_pAutoDepth = nullptr;
	if ( m_pResolveTemp )
		m_pResolveTemp->Release();
	m_pResolveTemp = nullptr;

	for ( CVkTexture *p : m_Textures )
		p->Drop();
	for ( CVkBuffer *p : m_Buffers )
		p->Drop();
	for ( CVkShader *p : m_Shaders )
		p->Drop();
	for ( CVkQuery *p : m_Queries )
		p->Drop();

	for ( VkFence f : m_FreeFences )
		vkDestroyFence( m_Device, f, nullptr );
	m_FreeFences.RemoveAll();
	for ( const CmdPool_t &p : m_CmdPools )
		vkDestroyCommandPool( m_Device, p.pool, nullptr );
	m_CmdPools.RemoveAll();
	if ( m_Allocator )
	{
		FreeDone();
		RetireWorld( true );
		for ( Spare_t &s : m_Spares )
			vmaDestroyBuffer( m_Allocator, s.buffer, s.alloc );
		m_Spares.RemoveAll();
		vmaDestroyAllocator( m_Allocator );
		m_Allocator = nullptr;
	}
	vkDestroyDevice( m_Device, nullptr );
	m_Device = VK_NULL_HANDLE;
}

HRESULT CVkDevice::Reset( D3DPRESENT_PARAMETERS *pParams )
{
	GmxDeviceReset();
	if ( m_bLost )
	{
		Remake( pParams );
		return D3D_OK;
	}
	VK_LOCK();
	EndRendering();
	return CreateBackBuffer( pParams ) ? D3D_OK : D3DERR_DEVICELOST;
}

HRESULT CVkDevice::GetDeviceCaps( D3DCAPS9 *pCaps )
{
	VK_LOCK();
	return m_pAdapters->GetDeviceCaps( m_nAdapter, D3DDEVTYPE_HAL, pCaps );
}

HRESULT CVkDevice::ValidateDevice( DWORD *pNumPasses )
{
	VK_LOCK();
	if ( pNumPasses )
		*pNumPasses = 1;
	return D3D_OK;
}

void CVkDevice::SetGammaRamp( UINT swapChain, DWORD flags, const D3DGAMMARAMP *pRamp )
{
	VK_LOCK();
	if ( !pRamp || swapChain )
		return;
	m_bGammaIdentity = true;
	const WORD *pChannels[3] = { pRamp->red, pRamp->green, pRamp->blue };
	for ( int i = 0; i < 256; i++ )
	{
		for ( int c = 0; c < 3; c++ )
		{
			m_GammaRamp[i][c] = pChannels[c][i] / 65535.0f;
			// what an 8 bit swapchain ends up showing
			if ( (int)( m_GammaRamp[i][c] * 255.0f + 0.5f ) != i )
				m_bGammaIdentity = false;
		}
	}
}


//-----------------------------------------------------------------------------
// Submission
//-----------------------------------------------------------------------------
VkCommandBuffer CVkDevice::Cmd()
{
	VK_LOCK();
	if ( !m_Cmd )
	{
		m_Cmd = NewCmd( false );
		m_bStateLost = true;
	}
	return m_Cmd;
}

VkCommandBuffer CVkDevice::NewCmd( bool bUpload )
{
	VK_LOCK();
	if ( m_bLost )
		return m_LostCmds[bUpload];
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	if ( m_FreeCmds.Count() )
	{
		cmd = m_FreeCmds.Tail();
		m_FreeCmds.RemoveMultipleFromTail( 1 );
		for ( const CmdPool_t &p : m_CmdPools )
		{
			if ( p.cmd == cmd )
				vkResetCommandPool( m_Device, p.pool, 0 );
		}
	}
	else
	{
		cmd = MakeCmd();
	}
	if ( !cmd )
	{
		Lose();
		return m_LostCmds[bUpload];
	}
	VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer( cmd, &bi );
	return cmd;
}

VkCommandBuffer CVkDevice::MakeCmd()
{
	VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
	pci.queueFamilyIndex = m_QueueFamily;
	VkCommandPool pool = VK_NULL_HANDLE;
	if ( vkCreateCommandPool( m_Device, &pci, nullptr, &pool ) != VK_SUCCESS )
		return VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	ai.commandPool = pool;
	ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	ai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	if ( vkAllocateCommandBuffers( m_Device, &ai, &cmd ) != VK_SUCCESS )
	{
		vkDestroyCommandPool( m_Device, pool, nullptr );
		return VK_NULL_HANDLE;
	}
	m_CmdPools.AddToTail( { cmd, pool } );
	return cmd;
}

uint64_t CVkDevice::Submit( VkSemaphore wait, VkSemaphore signal )
{
	VK_LOCK();
	uint64_t n = m_nSubmission;
	EndRendering();
	auto lost = [&] {
		m_Cmd = m_UploadCmd = VK_NULL_HANDLE;
		m_nCompleted = n;
		m_nSubmission++;
		m_nDrawsRecorded = 0;
		return n;
	};
	if ( m_bLost )
		return lost();

	VkFence fence = VK_NULL_HANDLE;
	if ( m_FreeFences.Count() )
	{
		fence = m_FreeFences.Tail();
		m_FreeFences.RemoveMultipleFromTail( 1 );
		vkResetFences( m_Device, 1, &fence );
	}
	else
	{
		VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
		if ( vkCreateFence( m_Device, &fci, nullptr, &fence ) != VK_SUCCESS )
		{
			Lose();
			return lost();
		}
	}

	VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	VkCommandBuffer cmds[2];
	if ( m_UploadCmd )
	{
		// what it copied is read from the vertex input on, or by vkcull.cpp's shaders
		VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
		b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
		b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		b.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		b.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
		VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &b;
		vkCmdPipelineBarrier2( m_UploadCmd, &dep );
		vkEndCommandBuffer( m_UploadCmd );
		cmds[si.commandBufferCount++] = m_UploadCmd;
	}
	if ( m_Cmd )
	{
		vkEndCommandBuffer( m_Cmd );
		cmds[si.commandBufferCount++] = m_Cmd;
	}
	si.pCommandBuffers = cmds;
	VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	if ( wait )
	{
		si.waitSemaphoreCount = 1;
		si.pWaitSemaphores = &wait;
		si.pWaitDstStageMask = &waitStage;
	}
	if ( signal )
	{
		si.signalSemaphoreCount = 1;
		si.pSignalSemaphores = &signal;
	}
	VkResult res = Said( vkQueueSubmit( m_Queue, 1, &si, fence ) );
	// no memory for it, and some may come free with what's under way
	for ( int i = 0; i < 5 && ( res == VK_ERROR_OUT_OF_HOST_MEMORY || res == VK_ERROR_OUT_OF_DEVICE_MEMORY ); i++ )
	{
		Said( vkQueueWaitIdle( m_Queue ) );
		Retire();
		for ( const Spare_t &s : m_Spares )
			DestroyLater( s.buffer, s.alloc );
		m_Spares.RemoveAll();
		Sleep( 10 * i );
		res = m_bLost ? VK_ERROR_DEVICE_LOST : Said( vkQueueSubmit( m_Queue, 1, &si, fence ) );
	}
	if ( res != VK_SUCCESS )
	{
		// the textures and meshes in it won't come again
		Warning( "vkQueueSubmit failed (%d)\n", res );
		m_FreeFences.AddToTail( fence );
		Lose();
		return lost();
	}

	m_InFlight.AddToTail( { n, m_Cmd, fence, m_UploadCmd } );
	m_GpuCounts[3]++;
	m_Cmd = VK_NULL_HANDLE;
	m_UploadCmd = VK_NULL_HANDLE;
	m_nSubmission++;
	m_nDrawsRecorded = 0;
	Retire();
	return n;
}

// Every submission costs the card a wait, a quarter of a millisecond in 4x MSAA
void CVkDevice::DrawRecorded()
{
	if ( ++m_nDrawsRecorded >= 2048 && !m_pActiveOcclusion )
		Submit();
}

void CVkDevice::Retire( bool bNow )
{
	VK_LOCK();
	if ( m_bLost )
		return;
	// the driver takes its time over a fence, and there's no hurry
	const double flNow = Plat_FloatTime();
	if ( !bNow && flNow - m_flRetired < 0.00015 )
		return;
	m_flRetired = flNow;
	while ( m_InFlight.Count() )
	{
		Submission_t &s = m_InFlight[0];
		if ( Said( vkGetFenceStatus( m_Device, s.fence ) ) != VK_SUCCESS )
			break;
		m_nCompleted = s.n;
		m_FreeFences.AddToTail( s.fence );
		if ( s.cmd )
		{
			m_FreeCmds.AddToTail( s.cmd );
		}
		if ( s.upload )
		{
			m_FreeCmds.AddToTail( s.upload );
		}
		m_InFlight.Remove( 0 );
	}
	FreeDone();
}

// What nothing under way needs any more
void CVkDevice::FreeDone()
{
	VK_LOCK();
	for ( int i = 0; i < m_Garbage.Count(); )
	{
		Garbage_t &g = m_Garbage[i];
		if ( g.n > m_nCompleted )
		{
			i++;
			continue;
		}
		if ( g.view )
			vkDestroyImageView( m_Device, g.view, nullptr );
		if ( g.image )
			vmaDestroyImage( m_Allocator, g.image, g.alloc );
		if ( g.buffer )
			vmaDestroyBuffer( m_Allocator, g.buffer, g.alloc );
		m_Garbage.FastRemove( i );
	}
	RetireWorld( false );
}

// For when there's no memory left. A map change lets go of the last map's textures as it makes the next one's
bool CVkDevice::FreeGarbage()
{
	VK_LOCK();
	// a lost device has no memory to give either
	if ( m_bLost || Said( vkQueueSubmit( m_Queue, 0, nullptr, VK_NULL_HANDLE ) ) == VK_ERROR_DEVICE_LOST )
		return false;
	if ( m_pActiveOcclusion || !( m_Garbage.Count() + m_Spares.Count() ) )
		return false;
	for ( const Spare_t &s : m_Spares )
		DestroyLater( s.buffer, s.alloc );
	m_Spares.RemoveAll();
	WaitSubmission( Submit() );
	Retire( true );
	return true;
}

void CVkDevice::WaitSubmission( uint64_t n )
{
	VK_LOCK();
	if ( n >= m_nSubmission )
		Submit();
	for ( Submission_t &s : m_InFlight )
	{
		if ( s.n <= n && !m_bLost )
			Said( vkWaitForFences( m_Device, 1, &s.fence, VK_TRUE, UINT64_MAX ) );
	}
	Retire();
}

void CVkDevice::WaitSubmission( uint64_t n, uint64_t nanoseconds )
{
	VK_LOCK();
	if ( n >= m_nSubmission )
		Submit();
	for ( Submission_t &s : m_InFlight )
	{
		if ( s.n == n && !m_bLost )
			Said( vkWaitForFences( m_Device, 1, &s.fence, VK_TRUE, nanoseconds ) );
	}
	Retire();
}

bool CVkDevice::IsSubmissionDone( uint64_t n )
{
	VK_LOCK();
	if ( n <= m_nCompleted )
		return true;
	Retire( false );
	return m_bLost || n <= m_nCompleted;
}

// Anything the recording submission or an earlier one touched has to outlive it
void CVkDevice::DestroyLater( VkImage image, VmaAllocation alloc )
{
	VK_LOCK();
	m_Garbage.AddToTail( { m_nSubmission, image, VK_NULL_HANDLE, VK_NULL_HANDLE, alloc } );
}

void CVkDevice::DestroyLater( VkBuffer buffer, VmaAllocation alloc )
{
	VK_LOCK();
	m_Garbage.AddToTail( { m_nSubmission, VK_NULL_HANDLE, buffer, VK_NULL_HANDLE, alloc } );
}

void CVkDevice::DestroyLater( VkImageView view )
{
	VK_LOCK();
	m_Garbage.AddToTail( { m_nSubmission, VK_NULL_HANDLE, VK_NULL_HANDLE, view, nullptr } );
}

// What uses an image in this layout
static void LayoutUse( VkImageLayout layout, bool bBefore, VkPipelineStageFlags2 &stages, VkAccessFlags2 &access )
{
	switch ( layout )
	{
	case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
		stages = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | ( bBefore ? 0 : VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT );
		break;
	case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
		stages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
		access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | ( bBefore ? 0 : VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT );
		break;
	case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
		stages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		access = bBefore ? 0 : VK_ACCESS_2_SHADER_READ_BIT;
		break;
	case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
		stages = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
		access = bBefore ? 0 : VK_ACCESS_2_TRANSFER_READ_BIT;
		break;
	case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
		stages = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
		access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		break;
	default:
		stages = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		access = VK_ACCESS_2_MEMORY_WRITE_BIT | ( bBefore ? 0 : VK_ACCESS_2_MEMORY_READ_BIT );
		break;
	}
}

void CVkDevice::Transition( CVkTexture *pTex, VkImageLayout layout )
{
	VK_LOCK();
	// a copy waits for the one before it even when the layout stays
	const bool bCopiedInto = layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL;
	if ( ( pTex->m_Layout == layout && !bCopiedInto ) || m_bLost )
		return;
	if ( pTex->m_bCleared )
	{
		pTex->m_bCleared = false;
		Transition( pTex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
		const VkImageSubresourceRange all = { pTex->Aspect(), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
		if ( pTex->Info()->depth )
			vkCmdClearDepthStencilImage( Cmd(), pTex->Image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &pTex->m_ClearedTo.depthStencil, 1, &all );
		else
			vkCmdClearColorImage( Cmd(), pTex->Image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &pTex->m_ClearedTo.color, 1, &all );
	}
	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	LayoutUse( pTex->m_Layout, true, b.srcStageMask, b.srcAccessMask );
	LayoutUse( layout, false, b.dstStageMask, b.dstAccessMask );
	b.oldLayout = pTex->m_Layout;
	b.newLayout = layout;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = pTex->Image();
	b.subresourceRange.aspectMask = pTex->Aspect();
	b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
	b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;
	vkCmdPipelineBarrier2( Cmd(), &dep );
	m_GpuCounts[2]++;
	pTex->m_Layout = layout;
}

//-----------------------------------------------------------------------------
// Resources
//-----------------------------------------------------------------------------
HRESULT CVkDevice::CreateTextureInternal( D3DRESOURCETYPE type, UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
	D3DMULTISAMPLE_TYPE ms, CVkTexture **ppTexture )
{
	VK_LOCK();
	*ppTexture = nullptr;
	const VkFormatInfo_t *pInfo = VkFormatInfo( fmt );
	if ( !pInfo || !w || !h || !d )
		return D3DERR_INVALIDCALL;

	UINT fullChain = 1;
	for ( UINT m = MAX( MAX( w, h ), d ); m > 1; m >>= 1 )
		fullChain++;
	bool bAutoGen = ( usage & D3DUSAGE_AUTOGENMIPMAP ) != 0;
	if ( !levels || bAutoGen || levels > fullChain )
		levels = fullChain;

	CVkTexture *pTex = new CVkTexture( this );
	pTex->m_Type = type;
	pTex->m_Format = fmt;
	pTex->m_pInfo = pInfo;
	pTex->m_Pool = pool;
	pTex->m_Usage = usage;
	pTex->m_nWidth = w;
	pTex->m_nHeight = h;
	pTex->m_nDepth = d;
	pTex->m_nLevels = levels;
	pTex->m_MultiSample = ms;
	pTex->m_bAutoGen = bAutoGen;

	if ( pool == D3DPOOL_SYSTEMMEM || pool == D3DPOOL_SCRATCH )
	{
		*ppTexture = pTex;
		return D3D_OK;
	}

	// the game makes many as big as the screen that it only sometimes needs
	pTex->m_bUnused = ( usage & ( D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL ) ) != 0;
	if ( !pTex->m_bUnused && !pTex->Allocate() )
	{
		delete pTex;
		return D3DERR_OUTOFVIDEOMEMORY;
	}
	*ppTexture = pTex;
	return D3D_OK;
}

HRESULT CVkDevice::CreateTexture( UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkTexture **ppTexture, HANDLE *pShared )
{
	VK_LOCK();
	HRESULT hr = CreateTextureInternal( D3DRTYPE_TEXTURE, w, h, 1, levels, usage, fmt, pool, D3DMULTISAMPLE_NONE, ppTexture );

	// d3d9ex: a systemmem texture with a handle wraps that memory, one level only
	if ( SUCCEEDED( hr ) && pShared && *pShared && pool == D3DPOOL_SYSTEMMEM && ( *ppTexture )->m_nLevels == 1 )
		( *ppTexture )->m_pExternalHost = (unsigned char *)*pShared;
	if ( SUCCEEDED( hr ) )
		GmxTextureMade( *ppTexture );
	return hr;
}

HRESULT CVkDevice::CreateCubeTexture( UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkTexture **ppTexture, HANDLE *pShared )
{
	VK_LOCK();
	return CreateTextureInternal( D3DRTYPE_CUBETEXTURE, edge, edge, 1, levels, usage, fmt, pool, D3DMULTISAMPLE_NONE, ppTexture );
}

HRESULT CVkDevice::CreateVolumeTexture( UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkTexture **ppTexture, HANDLE *pShared )
{
	VK_LOCK();
	return CreateTextureInternal( D3DRTYPE_VOLUMETEXTURE, w, h, d, levels, usage, fmt, pool, D3DMULTISAMPLE_NONE, ppTexture );
}

HRESULT CVkDevice::CreateRenderTarget( UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL bLockable, CVkSurface **ppSurface, HANDLE *pShared )
{
	VK_LOCK();
	CVkTexture *pTex;
	HRESULT hr = CreateTextureInternal( D3DRTYPE_TEXTURE, w, h, 1, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, ms, &pTex );
	if ( FAILED( hr ) )
		return hr;
	*ppSurface = pTex->Surface( 0, 0 );
	return D3D_OK;
}

HRESULT CVkDevice::CreateDepthStencilSurface( UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL bDiscard, CVkSurface **ppSurface, HANDLE *pShared )
{
	VK_LOCK();
	CVkTexture *pTex;
	D3DFORMAT kept = fmt == D3DFMT_D24S8 ? VKFMT_RD32S8 : fmt == D3DFMT_D24X8 ? VKFMT_RD32 : fmt;
	HRESULT hr = CreateTextureInternal( D3DRTYPE_TEXTURE, w, h, 1, 1, D3DUSAGE_DEPTHSTENCIL, kept, D3DPOOL_DEFAULT, ms, &pTex );
	if ( FAILED( hr ) )
		return hr;
	pTex->m_Format = fmt;
	*ppSurface = pTex->Surface( 0, 0 );
	return D3D_OK;
}

HRESULT CVkDevice::CreateOffscreenPlainSurface( UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool, CVkSurface **ppSurface, HANDLE *pShared )
{
	VK_LOCK();
	CVkTexture *pTex;
	HRESULT hr = CreateTextureInternal( D3DRTYPE_TEXTURE, w, h, 1, 1, 0, fmt, pool, D3DMULTISAMPLE_NONE, &pTex );
	if ( FAILED( hr ) )
		return hr;
	*ppSurface = pTex->Surface( 0, 0 );
	return D3D_OK;
}

HRESULT CVkDevice::CreateVertexBuffer( UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, CVkBuffer **ppBuffer, HANDLE *pShared )
{
	VK_LOCK();
	CVkBuffer *pBuf = new CVkBuffer( this );
	pBuf->m_nSize = length;
	pBuf->m_Usage = usage;
	pBuf->m_FVF = fvf;
	pBuf->m_Pool = pool;
	if ( !pBuf->Allocate() )
	{
		pBuf->Release();
		return D3DERR_OUTOFVIDEOMEMORY;
	}
	*ppBuffer = pBuf;
	return D3D_OK;
}

HRESULT CVkDevice::CreateIndexBuffer( UINT length, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, CVkBuffer **ppBuffer, HANDLE *pShared )
{
	VK_LOCK();
	CVkBuffer *pBuf = new CVkBuffer( this );
	pBuf->m_bIndex = true;
	pBuf->m_nSize = length;
	pBuf->m_Usage = usage;
	pBuf->m_Format = fmt;
	pBuf->m_Pool = pool;
	if ( !pBuf->Allocate() )
	{
		pBuf->Release();
		return D3DERR_OUTOFVIDEOMEMORY;
	}
	*ppBuffer = pBuf;
	return D3D_OK;
}

HRESULT CVkDevice::CreateVertexShader( const DWORD *pFunction, CVkShader **ppShader )
{
	VK_LOCK();
	if ( !pFunction )
		return D3DERR_INVALIDCALL;
	*ppShader = new CVkShader( this, false, pFunction );
	return D3D_OK;
}

HRESULT CVkDevice::CreatePixelShader( const DWORD *pFunction, CVkShader **ppShader )
{
	VK_LOCK();
	if ( !pFunction )
		return D3DERR_INVALIDCALL;
	*ppShader = new CVkShader( this, true, pFunction );
	return D3D_OK;
}

HRESULT CVkDevice::CreateVertexDeclaration( const D3DVERTEXELEMENT9 *pElements, CVkVertexDecl **ppDecl )
{
	VK_LOCK();
	*ppDecl = new CVkVertexDecl( pElements );
	return D3D_OK;
}

HRESULT CVkDevice::CreateQuery( D3DQUERYTYPE type, CVkQuery **ppQuery )
{
	VK_LOCK();
	if ( type != D3DQUERYTYPE_EVENT && type != D3DQUERYTYPE_OCCLUSION )
		return D3DERR_NOTAVAILABLE;
	// d3d9 lets you check support with a null out pointer
	if ( ppQuery )
		*ppQuery = new CVkQuery( this, type );
	return D3D_OK;
}

//-----------------------------------------------------------------------------
// Copies
//-----------------------------------------------------------------------------
static VkImageSubresourceLayers Subresource( CVkSurface *pSurf )
{
	VkImageSubresourceLayers s;
	s.aspectMask = pSurf->Texture()->Aspect();
	s.mipLevel = pSurf->Level();
	s.baseArrayLayer = pSurf->Layer();
	s.layerCount = 1;
	return s;
}

HRESULT CVkDevice::StretchRect( CVkSurface *pSrc, const RECT *pSrcRect, CVkSurface *pDst, const RECT *pDstRect, D3DTEXTUREFILTERTYPE filter )
{
	VK_LOCK();
	if ( m_bLost )
		return D3D_OK;
	if ( !pSrc || !pDst || pSrc->Texture()->IsHostOnly() || pDst->Texture()->IsHostOnly() )
		return D3DERR_INVALIDCALL;
	RECT sr = { 0, 0, (LONG)pSrc->Width(), (LONG)pSrc->Height() };
	RECT dr = { 0, 0, (LONG)pDst->Width(), (LONG)pDst->Height() };
	if ( pSrcRect )
		sr = *pSrcRect;
	if ( pDstRect )
		dr = *pDstRect;
	if ( sr.right <= sr.left || sr.bottom <= sr.top || dr.right <= dr.left || dr.bottom <= dr.top )
		return D3DERR_INVALIDCALL;

	EndRendering();
	CVkTexture *pS = pSrc->Texture(), *pD = pDst->Texture();
	VkCommandBuffer cmd = Cmd();

	if ( pS->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES && pD->m_MultiSample < D3DMULTISAMPLE_2_SAMPLES )
	{
		bool bSameSize = sr.right - sr.left == dr.right - dr.left && sr.bottom - sr.top == dr.bottom - dr.top;
		if ( bSameSize && pS->Format() == pD->Format() )
		{
			Transition( pS, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
			Transition( pD, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			VkImageResolve r = {};
			r.srcSubresource = Subresource( pSrc );
			r.dstSubresource = Subresource( pDst );
			r.srcOffset = { sr.left, sr.top, 0 };
			r.dstOffset = { dr.left, dr.top, 0 };
			r.extent = { (uint32_t)( sr.right - sr.left ), (uint32_t)( sr.bottom - sr.top ), 1 };
			vkCmdResolveImage( cmd, pS->Image(), pS->m_Layout, pD->Image(), pD->m_Layout, 1, &r );
			return D3D_OK;
		}

		// d3d9 resolves and stretches in one go, Vulkan resolves first
		pSrc = Resolved( pSrc );
		pS = pSrc->Texture();
	}
	else if ( pD->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES )
	{
		bool bSameSize = sr.right - sr.left == dr.right - dr.left && sr.bottom - sr.top == dr.bottom - dr.top;
		if ( pS != pD && bSameSize && pS->m_MultiSample == pD->m_MultiSample && pS->Format() == pD->Format() )
		{
			Transition( pS, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
			Transition( pD, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			VkImageCopy c = {};
			c.srcSubresource = Subresource( pSrc );
			c.dstSubresource = Subresource( pDst );
			c.srcOffset = { sr.left, sr.top, 0 };
			c.dstOffset = { dr.left, dr.top, 0 };
			c.extent = { (uint32_t)( sr.right - sr.left ), (uint32_t)( sr.bottom - sr.top ), 1 };
			vkCmdCopyImage( cmd, pS->Image(), pS->m_Layout, pD->Image(), pD->m_Layout, 1, &c );
			return D3D_OK;
		}
		if ( pS->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES )
			pSrc = Resolved( pSrc );
		return DrawCopy( pSrc, sr, pDst, dr, filter == D3DTEXF_LINEAR ) ? D3D_OK : D3DERR_INVALIDCALL;
	}

	if ( pS == pD )
	{
		// same image, so one layout for both ends
		Transition( pS, VK_IMAGE_LAYOUT_GENERAL );
	}
	else
	{
		Transition( pS, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		Transition( pD, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	}
	VkImageBlit b = {};
	b.srcSubresource = Subresource( pSrc );
	b.dstSubresource = Subresource( pDst );
	b.srcOffsets[0] = { sr.left, sr.top, 0 };
	b.srcOffsets[1] = { sr.right, sr.bottom, 1 };
	b.dstOffsets[0] = { dr.left, dr.top, 0 };
	b.dstOffsets[1] = { dr.right, dr.bottom, 1 };
	VkFilter f = ( filter == D3DTEXF_LINEAR && !pS->Info()->depth ) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	vkCmdBlitImage( cmd, pS->Image(), pS->m_Layout, pD->Image(), pD->m_Layout, 1, &b, f );
	return D3D_OK;
}

// A single sample copy of a multisampled surface, for blits and readback
CVkSurface *CVkDevice::Resolved( CVkSurface *pSrc )
{
	VK_LOCK();
	CVkTexture *pS = pSrc->Texture();
	CVkTexture *&pTmp = m_pResolveTemp;
	if ( pTmp && ( pTmp->Format() != pS->Format() || pTmp->Width() != pSrc->Width() || pTmp->Height() != pSrc->Height() ) )
	{
		pTmp->Release();
		pTmp = nullptr;
	}
	if ( !pTmp && FAILED( CreateTextureInternal( D3DRTYPE_TEXTURE, pSrc->Width(), pSrc->Height(), 1, 1, D3DUSAGE_RENDERTARGET, pS->Format(), D3DPOOL_DEFAULT, D3DMULTISAMPLE_NONE, &pTmp ) ) )
		return pSrc;

	EndRendering();
	Transition( pS, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	Transition( pTmp, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	VkImageResolve r = {};
	r.srcSubresource = Subresource( pSrc );
	r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	r.extent = { pSrc->Width(), pSrc->Height(), 1 };
	vkCmdResolveImage( Cmd(), pS->Image(), pS->m_Layout, pTmp->Image(), pTmp->m_Layout, 1, &r );
	return pTmp->Surface( 0, 0 );
}

// gpu image to a host-only surface, waits for it
void CVkDevice::ReadBack( CVkTexture *pSrc, UINT layer, UINT level, CVkTexture *pDst, UINT dstLayer, UINT dstLevel )
{
	VK_LOCK();
	UINT pitch, slice;
	unsigned char *pOut = pDst->HostLevel( dstLayer, dstLevel, &pitch, &slice );
	if ( m_bLost )
		return;
	size_t size = (size_t)slice * pSrc->Depth( level );

	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = size;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buf;
	VmaAllocation alloc;
	VmaAllocationInfo info;
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buf, &alloc, &info ) != VK_SUCCESS )
		return;

	EndRendering();
	Transition( pSrc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy c = {};
	c.imageSubresource.aspectMask = pSrc->Info()->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	c.imageSubresource.mipLevel = level;
	c.imageSubresource.baseArrayLayer = layer;
	c.imageSubresource.layerCount = 1;
	c.imageExtent = { pSrc->Width( level ), pSrc->Height( level ), pSrc->Depth( level ) };
	vkCmdCopyImageToBuffer( Cmd(), pSrc->Image(), pSrc->m_Layout, buf, 1, &c );

	WaitSubmission( Submit() );
	if ( m_bLost )
	{
		DestroyLater( buf, alloc );
		return;
	}
	vmaInvalidateAllocation( m_Allocator, alloc, 0, VK_WHOLE_SIZE );
	memcpy( pOut, info.pMappedData, size );
	vmaDestroyBuffer( m_Allocator, buf, alloc );
}

HRESULT CVkDevice::GetRenderTargetData( CVkSurface *pRenderTarget, CVkSurface *pDest )
{
	VK_LOCK();
	if ( !pRenderTarget || !pDest || !pDest->Texture()->IsHostOnly() || pRenderTarget->Texture()->IsHostOnly() )
		return D3DERR_INVALIDCALL;
	if ( pRenderTarget->Width() != pDest->Width() || pRenderTarget->Height() != pDest->Height() )
		return D3DERR_INVALIDCALL;
	ReadBack( pRenderTarget->Texture(), pRenderTarget->Layer(), pRenderTarget->Level(), pDest->Texture(), pDest->Layer(), pDest->Level() );
	return D3D_OK;
}

HRESULT CVkDevice::GetFrontBufferData( UINT swapChain, CVkSurface *pDest )
{
	VK_LOCK();
	return GetRenderTargetData( m_pBackBuffer, pDest );
}

void CVkDevice::UploadToTexture( CVkTexture *pTex, UINT layer, UINT level, const D3DBOX &box )
{
	VK_LOCK();
	if ( m_bLost )
		return;
	UINT pitch, slice;
	unsigned char *pSrc = pTex->HostLevel( layer, level, &pitch, &slice );
	UINT bs = pTex->Info()->blockSize;
	UINT left = box.Left / bs * bs, top = box.Top / bs * bs;
	UINT right = MIN( pTex->Width( level ), ( box.Right + bs - 1 ) / bs * bs );
	UINT bottom = MIN( pTex->Height( level ), ( box.Bottom + bs - 1 ) / bs * bs );
	if ( right <= left || bottom <= top || box.Back <= box.Front )
		return;

	UINT rowBytes = ( ( right - left + bs - 1 ) / bs ) * pTex->Info()->bytesPerBlock;
	UINT rows = ( bottom - top + bs - 1 ) / bs;
	UINT depth = box.Back - box.Front;
	size_t size = (size_t)rowBytes * rows * depth;

	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = size;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buf;
	VmaAllocation alloc;
	VmaAllocationInfo info;
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buf, &alloc, &info ) != VK_SUCCESS )
		return;

	unsigned char *pOut = (unsigned char *)info.pMappedData;
	for ( UINT z = 0; z < depth; z++ )
	{
		const unsigned char *pSlice = pSrc + (size_t)( box.Front + z ) * slice + (size_t)( top / bs ) * pitch + (size_t)( left / bs ) * pTex->Info()->bytesPerBlock;
		for ( UINT y = 0; y < rows; y++ )
		{
			memcpy( pOut, pSlice + (size_t)y * pitch, rowBytes );
			pOut += rowBytes;
		}
	}
	vmaFlushAllocation( m_Allocator, alloc, 0, VK_WHOLE_SIZE );

	EndRendering();
	Transition( pTex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	VkBufferImageCopy c = {};
	c.imageSubresource.aspectMask = pTex->Info()->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	c.imageSubresource.mipLevel = level;
	c.imageSubresource.baseArrayLayer = layer;
	c.imageSubresource.layerCount = 1;
	c.imageOffset = { (int32_t)left, (int32_t)top, (int32_t)box.Front };
	c.imageExtent = { right - left, bottom - top, depth };
	vkCmdCopyBufferToImage( Cmd(), buf, pTex->Image(), pTex->m_Layout, 1, &c );
	DestroyLater( buf, alloc );

	if ( pTex->m_bAutoGen && level == 0 )
		GenerateMips( pTex );
}

void CVkDevice::UploadToBuffer( CVkBuffer *pBuf, UINT offset, UINT size )
{
	VK_LOCK();
	if ( !size || !pBuf->m_Buffer || m_bLost )
		return;
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = size;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buf;
	VmaAllocation alloc;
	VmaAllocationInfo info;
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buf, &alloc, &info ) != VK_SUCCESS )
		return;
	memcpy( info.pMappedData, pBuf->m_pShadow + offset, size );
	vmaFlushAllocation( m_Allocator, alloc, 0, VK_WHOLE_SIZE );

	VkBufferCopy c = { 0, offset, size };
	// after what read it and what copied into it before
	VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
	b.srcStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT;
	b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &b;
	// no draw recorded since the last submission reads it: the copy goes ahead of them all
	if ( pBuf->m_nLastUse < m_nSubmission )
	{
		if ( !m_UploadCmd )
			m_UploadCmd = NewCmd( true );
		vkCmdPipelineBarrier2( m_UploadCmd, &dep );
		vkCmdCopyBuffer( m_UploadCmd, buf, pBuf->m_Buffer, 1, &c );
		DestroyLater( buf, alloc );
		return;
	}

	// after the draws that read what was there, before the ones that read this
	EndRendering();
	VkCommandBuffer cmd = Cmd();
	vkCmdPipelineBarrier2( cmd, &dep );
	vkCmdCopyBuffer( cmd, buf, pBuf->m_Buffer, 1, &c );
	b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
	b.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
	vkCmdPipelineBarrier2( cmd, &dep );
	DestroyLater( buf, alloc );
}

void CVkDevice::ReadBuffer( CVkBuffer *pBuf, void *pOut )
{
	VK_LOCK();
	if ( m_bLost )
		return;
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = pBuf->m_nSize;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo ai = {};
	ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buf;
	VmaAllocation alloc;
	VmaAllocationInfo info;
	if ( vmaCreateBuffer( m_Allocator, &bi, &ai, &buf, &alloc, &info ) != VK_SUCCESS )
		return;
	EndRendering();
	VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
	b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &b;
	VkCommandBuffer cmd = Cmd();
	vkCmdPipelineBarrier2( cmd, &dep );
	VkBufferCopy c = { 0, 0, pBuf->m_nSize };
	vkCmdCopyBuffer( cmd, pBuf->m_Buffer, buf, 1, &c );
	WaitSubmission( Submit() );
	if ( m_bLost )
	{
		DestroyLater( buf, alloc );
		return;
	}
	vmaInvalidateAllocation( m_Allocator, alloc, 0, VK_WHOLE_SIZE );
	memcpy( pOut, info.pMappedData, pBuf->m_nSize );
	vmaDestroyBuffer( m_Allocator, buf, alloc );
}

// Frees the shadows of buffers nothing has locked for some seconds, a few at a time
void CVkDevice::FreeOldShadows()
{
	VK_LOCK();
	const double flOld = Plat_FloatTime() - 3.0;
	// one a frame of the spares nothing took in a while
	for ( int i = 0; i < m_Spares.Count(); i++ )
	{
		if ( m_Spares[i].flSince > flOld - 7.0 )
			continue;
		DestroyLater( m_Spares[i].buffer, m_Spares[i].alloc );
		m_Spares.FastRemove( i );
		break;
	}
	for ( int i = 0; i < 64 && m_Shadows.Count(); i++ )
	{
		if ( m_nShadowNext >= m_Shadows.Count() )
			m_nShadowNext = 0;
		CVkBuffer *pBuf = m_Shadows[m_nShadowNext];
		// the last one takes its place
		if ( !pBuf->m_nLocks && pBuf->m_flShadowUse < flOld )
			pBuf->FreeShadow();
		else
			m_nShadowNext++;
	}
}

// The same for textures. One that's locked again and again (a lightmap) keeps its copy, reading it back waits for the gpu
void CVkDevice::FreeOldHosts()
{
	VK_LOCK();
	const double flOld = Plat_FloatTime() - 3.0;
	for ( int i = 0; i < 64 && m_Hosts.Count(); i++ )
	{
		if ( m_nHostNext >= m_Hosts.Count() )
			m_nHostNext = 0;
		CVkTexture *pTex = m_Hosts[m_nHostNext];
		bool bKeep = pTex->m_flHostUse > flOld || pTex->m_nHostLocks > (int)( pTex->Layers() * pTex->m_nLevels ) || ( pTex->m_Usage & D3DUSAGE_DYNAMIC );
		for ( UINT layer = 0; layer < pTex->Layers(); layer++ )
			bKeep = bKeep || pTex->m_LockedMask[layer];
		if ( bKeep )
			m_nHostNext++;
		else
			pTex->FreeHost();
	}
}

void CVkDevice::GenerateMips( CVkTexture *pTex )
{
	VK_LOCK();
	if ( pTex->IsHostOnly() || pTex->m_nLevels < 2 || m_bLost )
		return;
	EndRendering();
	Transition( pTex, VK_IMAGE_LAYOUT_GENERAL );
	VkCommandBuffer cmd = Cmd();
	for ( UINT m = 1; m < pTex->m_nLevels; m++ )
	{
		VkImageBlit b = {};
		b.srcSubresource = { pTex->Aspect(), m - 1, 0, pTex->Layers() };
		b.dstSubresource = { pTex->Aspect(), m, 0, pTex->Layers() };
		b.srcOffsets[1] = { (int32_t)pTex->Width( m - 1 ), (int32_t)pTex->Height( m - 1 ), (int32_t)pTex->Depth( m - 1 ) };
		b.dstOffsets[1] = { (int32_t)pTex->Width( m ), (int32_t)pTex->Height( m ), (int32_t)pTex->Depth( m ) };
		vkCmdBlitImage( cmd, pTex->Image(), VK_IMAGE_LAYOUT_GENERAL, pTex->Image(), VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR );

		VkMemoryBarrier2 mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
		mb.srcStageMask = mb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
		VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
	}
}

HRESULT CVkDevice::UpdateSurface( CVkSurface *pSrc, const RECT *pSrcRect, CVkSurface *pDst, const POINT *pDstPoint )
{
	VK_LOCK();
	if ( !pSrc || !pDst || !pSrc->Texture()->IsHostOnly() || pDst->Texture()->IsHostOnly() )
		return D3DERR_INVALIDCALL;
	RECT sr = { 0, 0, (LONG)pSrc->Width(), (LONG)pSrc->Height() };
	if ( pSrcRect )
		sr = *pSrcRect;
	POINT dp = { 0, 0 };
	if ( pDstPoint )
		dp = *pDstPoint;

	CVkTexture *pS = pSrc->Texture(), *pD = pDst->Texture();
	if ( pS->Format() != pD->Format() )
		return D3DERR_INVALIDCALL;
	UINT bs = pS->Info()->blockSize, bpb = pS->Info()->bytesPerBlock;
	UINT sp, dpitch;
	unsigned char *s = pS->HostLevel( pSrc->Layer(), pSrc->Level(), &sp, nullptr );
	unsigned char *d = pD->HostLevel( pDst->Layer(), pDst->Level(), &dpitch, nullptr );
	UINT rowBytes = ( ( sr.right - sr.left + bs - 1 ) / bs ) * bpb;
	for ( LONG y = sr.top; y < sr.bottom; y += bs )
	{
		memcpy( d + (size_t)( ( dp.y + y - sr.top ) / bs ) * dpitch + (size_t)( dp.x / bs ) * bpb,
			s + (size_t)( y / bs ) * sp + (size_t)( sr.left / bs ) * bpb, rowBytes );
	}
	D3DBOX box = { (UINT)dp.x, (UINT)dp.y, (UINT)( dp.x + sr.right - sr.left ), (UINT)( dp.y + sr.bottom - sr.top ), 0, 1 };
	UploadToTexture( pD, pDst->Layer(), pDst->Level(), box );
	return D3D_OK;
}

HRESULT CVkDevice::UpdateTexture( CVkTexture *pSrc, CVkTexture *pDst )
{
	VK_LOCK();
	if ( !pSrc || !pDst || !pSrc->IsHostOnly() || pDst->IsHostOnly() || pSrc->Format() != pDst->Format() || pSrc->GetType() != pDst->GetType() )
		return D3DERR_INVALIDCALL;

	// the source's top level can be bigger, d3d9 matches levels by size
	UINT skip = 0;
	while ( skip < pSrc->m_nLevels && pSrc->Width( skip ) > pDst->Width( 0 ) )
		skip++;
	for ( UINT layer = 0; layer < pDst->Layers(); layer++ )
	{
		for ( UINT m = 0; m < pDst->m_nLevels && m + skip < pSrc->m_nLevels; m++ )
		{
			UINT sp, dp;
			size_t size = pSrc->LevelSize( m + skip, nullptr, nullptr );
			memcpy( pDst->HostLevel( layer, m, &dp, nullptr ), pSrc->HostLevel( layer, m + skip, &sp, nullptr ), size );
			D3DBOX box = { 0, 0, pDst->Width( m ), pDst->Height( m ), 0, pDst->Depth( m ) };
			UploadToTexture( pDst, layer, m, box );
			if ( pDst->m_bAutoGen )
				break;
		}
	}
	return D3D_OK;
}

//-----------------------------------------------------------------------------
// Targets
//-----------------------------------------------------------------------------
HRESULT CVkDevice::SetRenderTarget( DWORD index, CVkSurface *pSurface )
{
	VK_LOCK();
	if ( index >= 4 || ( index == 0 && !pSurface ) )
		return D3DERR_INVALIDCALL;
	if ( m_pRenderTargets[index] != pSurface )
	{
		EndRendering();
		SafeAssign( m_pRenderTargets[index], pSurface );
		TargetsChanged();
	}

	// d3d9 resets the viewport and scissor to the new target
	if ( index == 0 )
	{
		m_Viewport.X = m_Viewport.Y = 0;
		m_Viewport.Width = pSurface->Width();
		m_Viewport.Height = pSurface->Height();
		m_Viewport.MinZ = 0.0f;
		m_Viewport.MaxZ = 1.0f;
		m_Scissor = { 0, 0, (LONG)pSurface->Width(), (LONG)pSurface->Height() };
		m_bDrawStateSet = true;
	}
	return D3D_OK;
}

HRESULT CVkDevice::GetRenderTarget( DWORD index, CVkSurface **ppSurface )
{
	VK_LOCK();
	if ( index >= 4 || !m_pRenderTargets[index] )
	{
		*ppSurface = nullptr;
		return D3DERR_NOTFOUND;
	}
	*ppSurface = m_pRenderTargets[index];
	( *ppSurface )->AddRef();
	return D3D_OK;
}

HRESULT CVkDevice::SetDepthStencilSurface( CVkSurface *pSurface )
{
	VK_LOCK();
	if ( m_pDepthStencil != pSurface )
	{
		EndRendering();
		SafeAssign( m_pDepthStencil, pSurface );
		TargetsChanged();
	}
	return D3D_OK;
}

HRESULT CVkDevice::GetDepthStencilSurface( CVkSurface **ppSurface )
{
	VK_LOCK();
	*ppSurface = m_pDepthStencil;
	if ( !m_pDepthStencil )
		return D3DERR_NOTFOUND;
	m_pDepthStencil->AddRef();
	return D3D_OK;
}

// d3d9 leaves out a depth surface that's smaller than what's drawn to
void CVkDevice::TargetsChanged()
{
	UINT w = UINT_MAX, h = UINT_MAX;
	for ( CVkSurface *p : m_pRenderTargets )
	{
		if ( !p )
			continue;
		w = MIN( w, p->Width() );
		h = MIN( h, p->Height() );
	}
	m_bRenderingDepth = m_pDepthStencil && m_pDepthStencil->Width() >= w && m_pDepthStencil->Height() >= h;
	m_bDrawStateSet = true;
}

void CVkDevice::BeginRendering()
{
	VK_LOCK();
	bool bSRGB = m_RenderStates[D3DRS_SRGBWRITEENABLE] != 0;
	if ( m_bRendering && m_bRenderingSRGB == bSRGB )
		return;
	EndRendering();

	VkRenderingAttachmentInfo color[4] = {};
	VkRenderingAttachmentInfo depth = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
	VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	UINT w = UINT_MAX, h = UINT_MAX;
	for ( int i = 0; i < 4; i++ )
	{
		color[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		CVkSurface *pRT = m_pRenderTargets[i];
		if ( !pRT )
			continue;
		Transition( pRT->Texture(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		color[i].imageView = pRT->Texture()->AttachmentView( pRT->Layer(), pRT->Level(), bSRGB );
		color[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		color[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		color[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		w = MIN( w, pRT->Width() );
		h = MIN( h, pRT->Height() );
		ri.colorAttachmentCount = i + 1;
	}
	ri.pColorAttachments = color;

	CVkSurface *pDS = m_pDepthStencil;
	if ( m_bRenderingDepth )
	{
		Transition( pDS->Texture(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
		depth.imageView = pDS->Texture()->AttachmentView( pDS->Layer(), pDS->Level(), false );
		depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		ri.pDepthAttachment = &depth;
		if ( pDS->Texture()->Info()->stencil )
			ri.pStencilAttachment = &depth;
	}

	ri.renderArea.extent = { w, h };
	ri.layerCount = 1;
	if ( m_bGpuFrameOpen )
	{
		CVkTexture *pInto = m_pRenderTargets[0] ? m_pRenderTargets[0]->Texture() : m_pDepthStencil ? m_pDepthStencil->Texture() : nullptr;
		GpuPassEnd();
		GpuPassStart( "%ux%u x%d format %d", w, h, pInto ? MAX( (int)pInto->m_MultiSample, 1 ) : 0, pInto ? (int)pInto->Format() : 0 );
	}
	vkCmdBeginRendering( Cmd(), &ri );
	m_GpuCounts[1]++;
	m_bRendering = true;
	if ( m_pActiveOcclusion )
		OpenOcclusionSlot( m_pActiveOcclusion );
	m_bRenderingSRGB = bSRGB;
	m_RenderSize = { w, h };
	m_bDrawStateSet = true;
}

void CVkDevice::EndRendering()
{
	VK_LOCK();
	EndLeaves();
	if ( !m_bRendering )
		return;
	if ( m_pActiveOcclusion && m_pActiveOcclusion->m_bSlotOpen )
		CloseOcclusionSlot( m_pActiveOcclusion );
	vkCmdEndRendering( m_Cmd );
	m_bRendering = false;
	GpuPassEnd();
}

static bool IntersectRect( RECT &a, const RECT &b )
{
	a.left = MAX( a.left, b.left );
	a.top = MAX( a.top, b.top );
	a.right = MIN( a.right, b.right );
	a.bottom = MIN( a.bottom, b.bottom );
	return a.right > a.left && a.bottom > a.top;
}

// The material system clears each picture it makes. One that nothing's in yet is cleared when it's first used
bool CVkDevice::ClearLater( DWORD flags, const VkClearColorValue &color, const VkClearDepthStencilValue &depth )
{
	CVkTexture *pTex[5] = {};
	int n = 0;
	for ( int i = 0; i < 4 && ( flags & D3DCLEAR_TARGET ); i++ )
	{
		if ( m_pRenderTargets[i] )
			pTex[n++] = m_pRenderTargets[i]->Texture();
	}
	if ( flags & D3DCLEAR_ZBUFFER )
		pTex[n++] = m_pDepthStencil->Texture();
	else if ( flags & D3DCLEAR_STENCIL )
		return false;
	for ( int i = 0; i < n; i++ )
	{
		if ( !pTex[i]->m_bUnused || pTex[i]->Layers() > 1 || pTex[i]->m_nLevels > 1 || m_Viewport.X || m_Viewport.Y || m_Viewport.Width < pTex[i]->Width() ||
			m_Viewport.Height < pTex[i]->Height() )
			return false;
	}
	for ( int i = 0; i < n; i++ )
	{
		pTex[i]->m_bCleared = true;
		if ( pTex[i]->Info()->depth )
			pTex[i]->m_ClearedTo.depthStencil = depth;
		else
			pTex[i]->m_ClearedTo.color = color;
	}
	return n > 0;
}

HRESULT CVkDevice::Clear( DWORD count, const D3DRECT *pRects, DWORD flags, D3DCOLOR color, float z, DWORD stencil )
{
	VK_LOCK();
	if ( m_bLost )
		return D3D_OK;
	// d3d9 rejects the whole call, color included
	if ( ( flags & ( D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL ) ) && !m_pDepthStencil )
		return D3DERR_INVALIDCALL;
	if ( ( flags & D3DCLEAR_STENCIL ) && !m_pDepthStencil->Texture()->Info()->stencil )
		return D3DERR_INVALIDCALL;

	if ( flags & D3DCLEAR_ZBUFFER )
		ClearLeaves( SunCascadeTarget() );

	const VkClearColorValue cv = { { ( ( color >> 16 ) & 0xff ) / 255.0f, ( ( color >> 8 ) & 0xff ) / 255.0f, ( color & 0xff ) / 255.0f, ( ( color >> 24 ) & 0xff ) / 255.0f } };
	const VkClearDepthStencilValue dv = { m_pDepthStencil && m_pDepthStencil->Texture()->Info()->reversed ? 1.0f - z : z, stencil & 0xff };
	if ( !count && !m_RenderStates[D3DRS_SCISSORTESTENABLE] && ClearLater( flags, cv, dv ) )
		return D3D_OK;

	BeginRendering();

	// d3d9 clears the viewport, cut down by the scissor when that's on
	RECT area = { (LONG)m_Viewport.X, (LONG)m_Viewport.Y, (LONG)( m_Viewport.X + m_Viewport.Width ), (LONG)( m_Viewport.Y + m_Viewport.Height ) };
	RECT target = { 0, 0, (LONG)m_RenderSize.width, (LONG)m_RenderSize.height };
	if ( !IntersectRect( area, target ) )
		return D3D_OK;
	if ( m_RenderStates[D3DRS_SCISSORTESTENABLE] && !IntersectRect( area, m_Scissor ) )
		return D3D_OK;

	CUtlVector<VkClearRect> rects;
	if ( count && pRects )
	{
		for ( DWORD i = 0; i < count; i++ )
		{
			RECT r = { pRects[i].x1, pRects[i].y1, pRects[i].x2, pRects[i].y2 };
			if ( IntersectRect( r, area ) )
				rects.AddToTail( { { { r.left, r.top }, { (uint32_t)( r.right - r.left ), (uint32_t)( r.bottom - r.top ) } }, 0, 1 } );
		}
	}
	else
	{
		rects.AddToTail( { { { area.left, area.top }, { (uint32_t)( area.right - area.left ), (uint32_t)( area.bottom - area.top ) } }, 0, 1 } );
	}
	if ( !rects.Count() )
		return D3D_OK;

	VkClearAttachment atts[5];
	uint32_t n = 0;
	if ( flags & D3DCLEAR_TARGET )
	{
		for ( uint32_t i = 0; i < 4; i++ )
		{
			if ( !m_pRenderTargets[i] )
				continue;
			atts[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			atts[n].colorAttachment = i;
			atts[n].clearValue.color = cv;
			n++;
		}
	}
	VkImageAspectFlags ds = 0;
	if ( m_bRenderingDepth )
	{
		if ( flags & D3DCLEAR_ZBUFFER )
			ds |= VK_IMAGE_ASPECT_DEPTH_BIT;
		if ( ( flags & D3DCLEAR_STENCIL ) && m_pDepthStencil->Texture()->Info()->stencil )
			ds |= VK_IMAGE_ASPECT_STENCIL_BIT;
	}
	if ( ds )
	{
		atts[n].aspectMask = ds;
		atts[n].colorAttachment = 0;
		atts[n].clearValue.depthStencil = dv;
		n++;
	}
	if ( n )
		vkCmdClearAttachments( Cmd(), n, atts, rects.Count(), rects.Base() );
	return D3D_OK;
}

HRESULT CVkDevice::SetViewport( const D3DVIEWPORT9 *pViewport )
{
	VK_LOCK();
	m_Viewport = *pViewport;
	m_bDrawStateSet = true;
	return D3D_OK;
}

HRESULT CVkDevice::GetViewport( D3DVIEWPORT9 *pViewport )
{
	VK_LOCK();
	*pViewport = m_Viewport;
	return D3D_OK;
}

HRESULT CVkDevice::SetScissorRect( const RECT *pRect )
{
	VK_LOCK();
	m_Scissor = *pRect;
	m_bDrawStateSet = true;
	return D3D_OK;
}

//-----------------------------------------------------------------------------
// State, kept as d3d9 sees it until draws turn it into pipelines
//-----------------------------------------------------------------------------
HRESULT CVkDevice::SetRenderState( D3DRENDERSTATETYPE state, DWORD value )
{
	VK_LOCK();
	if ( (UINT)state >= ARRAYSIZE( m_RenderStates ) )
		return D3DERR_INVALIDCALL;
	m_bDrawStateSet = m_bDrawStateSet || m_RenderStates[state] != value;
	m_RenderStates[state] = value;
	return D3D_OK;
}

static int SamplerSlot( DWORD sampler )
{
	// vertex texture samplers come after the 16 pixel ones
	if ( sampler >= D3DVERTEXTEXTURESAMPLER0 && sampler <= D3DVERTEXTEXTURESAMPLER3 )
		return 16 + ( sampler - D3DVERTEXTEXTURESAMPLER0 );
	return sampler < 16 ? (int)sampler : -1;
}

HRESULT CVkDevice::SetSamplerState( DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value )
{
	VK_LOCK();
	int slot = SamplerSlot( sampler );
	if ( slot < 0 || (UINT)type >= 14 )
		return D3DERR_INVALIDCALL;
	if ( m_SamplerStates[slot][type] == value )
		return D3D_OK;
	m_SamplerStates[slot][type] = value;
	memset( m_SlotSamplers[slot], 0, sizeof( m_SlotSamplers[slot] ) );
	return D3D_OK;
}

HRESULT CVkDevice::SetTextureStageState( DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value )
{
	VK_LOCK();
	if ( stage >= 8 || (UINT)type >= 33 )
		return D3DERR_INVALIDCALL;
	m_TextureStageStates[stage][type] = value;
	return D3D_OK;
}

HRESULT CVkDevice::SetTexture( DWORD stage, CVkTexture *pTexture )
{
	VK_LOCK();
	int slot = SamplerSlot( stage );
	if ( slot < 0 )
		return D3DERR_INVALIDCALL;
	SafeAssign( m_pTextures[slot], pTexture );
	return D3D_OK;
}

HRESULT CVkDevice::GetTexture( DWORD stage, CVkTexture **ppTexture )
{
	VK_LOCK();
	int slot = SamplerSlot( stage );
	if ( slot < 0 )
		return D3DERR_INVALIDCALL;
	*ppTexture = m_pTextures[slot];
	if ( *ppTexture )
		( *ppTexture )->AddRef();
	return D3D_OK;
}

HRESULT CVkDevice::SetTransform( D3DTRANSFORMSTATETYPE state, const D3DMATRIX *pMatrix )
{
	VK_LOCK();
	if ( (UINT)state >= ARRAYSIZE( m_Transforms ) )
		return D3DERR_INVALIDCALL;
	m_Transforms[state] = *pMatrix;
	return D3D_OK;
}

HRESULT CVkDevice::SetLight( DWORD index, const D3DLIGHT9 *pLight )
{
	VK_LOCK();
	if ( index >= 8 )
		return D3DERR_INVALIDCALL;
	m_Lights[index] = *pLight;
	return D3D_OK;
}

HRESULT CVkDevice::LightEnable( DWORD index, BOOL bEnable )
{
	VK_LOCK();
	if ( index >= 8 )
		return D3DERR_INVALIDCALL;
	m_LightEnabled[index] = bEnable;
	return D3D_OK;
}

HRESULT CVkDevice::SetMaterial( const D3DMATERIAL9 *pMaterial )
{
	VK_LOCK();
	m_Material = *pMaterial;
	return D3D_OK;
}

HRESULT CVkDevice::SetClipPlane( DWORD index, const float *pPlane )
{
	VK_LOCK();
	if ( index >= 8 )
		return D3DERR_INVALIDCALL;
	memcpy( m_ClipPlanes[index], pPlane, sizeof( m_ClipPlanes[index] ) );
	m_nClipPlanesInView &= ~( 1u << index );
	m_bDrawStateSet = true;
	return D3D_OK;
}

void CVkDevice::SetClipPlaneInView( DWORD index, const float *pPlane )
{
	VK_LOCK();
	if ( index >= 8 )
		return;
	memcpy( m_ClipPlanesInView[index], pPlane, sizeof( m_ClipPlanesInView[index] ) );
	m_nClipPlanesInView |= 1u << index;
	m_bDrawStateSet = true;
}

HRESULT CVkDevice::SetVertexShader( CVkShader *pShader )
{
	VK_LOCK();
	SafeAssign( m_pVertexShader, pShader );
	return D3D_OK;
}

HRESULT CVkDevice::SetPixelShader( CVkShader *pShader )
{
	VK_LOCK();
	SafeAssign( m_pPixelShader, pShader );
	return D3D_OK;
}

template <class T, size_t N> static HRESULT SetConstants( T ( &dst )[N], UINT start, const void *pData, UINT count, size_t elemSize )
{
	if ( start + count > N )
		return D3DERR_INVALIDCALL;
	memcpy( &dst[start], pData, count * elemSize );
	return D3D_OK;
}

HRESULT CVkDevice::SetVertexShaderConstantF( UINT start, const float *pData, UINT count )
{
	VK_LOCK();
	m_bVSConstsDirty = true;
	return SetConstants( m_VSConstF, start, pData, count, sizeof( m_VSConstF[0] ) );
}

HRESULT CVkDevice::SetVertexShaderConstantI( UINT start, const int *pData, UINT count )
{
	VK_LOCK();
	m_bVSConstsDirty = true;
	return SetConstants( m_VSConstI, start, pData, count, sizeof( m_VSConstI[0] ) );
}

HRESULT CVkDevice::SetVertexShaderConstantB( UINT start, const BOOL *pData, UINT count )
{
	VK_LOCK();
	m_bVSConstsDirty = true;
	return SetConstants( m_VSConstB, start, pData, count, sizeof( m_VSConstB[0] ) );
}

HRESULT CVkDevice::SetPixelShaderConstantF( UINT start, const float *pData, UINT count )
{
	VK_LOCK();
	m_bPSConstsDirty = true;
	return SetConstants( m_PSConstF, start, pData, count, sizeof( m_PSConstF[0] ) );
}

HRESULT CVkDevice::SetPixelShaderConstantI( UINT start, const int *pData, UINT count )
{
	VK_LOCK();
	m_bPSConstsDirty = true;
	return SetConstants( m_PSConstI, start, pData, count, sizeof( m_PSConstI[0] ) );
}

HRESULT CVkDevice::SetPixelShaderConstantB( UINT start, const BOOL *pData, UINT count )
{
	VK_LOCK();
	m_bPSConstsDirty = true;
	return SetConstants( m_PSConstB, start, pData, count, sizeof( m_PSConstB[0] ) );
}

HRESULT CVkDevice::SetVertexDeclaration( CVkVertexDecl *pDecl )
{
	VK_LOCK();
	SafeAssign( m_pDecl, pDecl );
	return D3D_OK;
}

HRESULT CVkDevice::SetFVF( DWORD fvf )
{
	VK_LOCK();
	m_FVF = fvf;
	return D3D_OK;
}

HRESULT CVkDevice::GetFVF( DWORD *pFVF )
{
	VK_LOCK();
	*pFVF = m_FVF;
	return D3D_OK;
}

HRESULT CVkDevice::SetStreamSource( UINT stream, CVkBuffer *pBuffer, UINT offset, UINT stride )
{
	VK_LOCK();
	if ( stream >= 16 )
		return D3DERR_INVALIDCALL;
	SafeAssign( m_Streams[stream].pBuffer, pBuffer );
	m_Streams[stream].offset = offset;
	m_Streams[stream].stride = stride;
	return D3D_OK;
}

HRESULT CVkDevice::GetStreamSource( UINT stream, CVkBuffer **ppBuffer, UINT *pOffset, UINT *pStride )
{
	VK_LOCK();
	if ( stream >= 16 )
		return D3DERR_INVALIDCALL;
	*ppBuffer = m_Streams[stream].pBuffer;
	if ( *ppBuffer )
		( *ppBuffer )->AddRef();
	*pOffset = m_Streams[stream].offset;
	*pStride = m_Streams[stream].stride;
	return D3D_OK;
}

HRESULT CVkDevice::SetIndices( CVkBuffer *pBuffer )
{
	VK_LOCK();
	SafeAssign( m_pIndices, pBuffer );
	return D3D_OK;
}

HRESULT CVkDevice::GetIndices( CVkBuffer **ppBuffer )
{
	VK_LOCK();
	*ppBuffer = m_pIndices;
	if ( *ppBuffer )
		( *ppBuffer )->AddRef();
	return D3D_OK;
}

HRESULT CVkDevice::SetStreamSourceFreq( UINT stream, UINT setting )
{
	VK_LOCK();
	if ( stream >= 16 )
		return D3DERR_INVALIDCALL;
	m_StreamFreq[stream] = setting;
	return D3D_OK;
}

template <class T> static T *Held( T *p )
{
	if ( p )
		p->AddRef();
	return p;
}

void CVkDevice::SaveState( SavedState_t &state )
{
	VK_LOCK();
	memcpy( state.renderStates, m_RenderStates, sizeof( state.renderStates ) );
	memcpy( state.samplerStates, m_SamplerStates, sizeof( state.samplerStates ) );
	for ( int i = 0; i < 20; i++ )
		state.pTextures[i] = Held( m_pTextures[i] );
	state.pVertexShader = Held( m_pVertexShader );
	state.pPixelShader = Held( m_pPixelShader );
	state.pDecl = Held( m_pDecl );
	for ( int i = 0; i < 16; i++ )
	{
		state.streams[i].pBuffer = Held( m_Streams[i].pBuffer );
		state.streams[i].offset = m_Streams[i].offset;
		state.streams[i].stride = m_Streams[i].stride;
		state.streams[i].freq = m_StreamFreq[i];
	}
	state.pIndices = Held( m_pIndices );
	memcpy( state.vsConstF, m_VSConstF, sizeof( state.vsConstF ) );
	memcpy( state.vsConstI, m_VSConstI, sizeof( state.vsConstI ) );
	memcpy( state.vsConstB, m_VSConstB, sizeof( state.vsConstB ) );
	memcpy( state.psConstF, m_PSConstF, sizeof( state.psConstF ) );
	memcpy( state.psConstI, m_PSConstI, sizeof( state.psConstI ) );
	memcpy( state.psConstB, m_PSConstB, sizeof( state.psConstB ) );
	memcpy( state.clipPlanes, m_ClipPlanes, sizeof( state.clipPlanes ) );
	memcpy( state.clipPlanesInView, m_ClipPlanesInView, sizeof( state.clipPlanesInView ) );
	state.nClipPlanesInView = m_nClipPlanesInView;
	state.viewport = m_Viewport;
	state.scissor = m_Scissor;
}

void CVkDevice::RestoreState( const SavedState_t &state )
{
	VK_LOCK();
	memcpy( m_RenderStates, state.renderStates, sizeof( m_RenderStates ) );
	memcpy( m_SamplerStates, state.samplerStates, sizeof( m_SamplerStates ) );
	memset( m_SlotSamplers, 0, sizeof( m_SlotSamplers ) );
	for ( int i = 0; i < 20; i++ )
		SafeAssign( m_pTextures[i], state.pTextures[i] );
	SafeAssign( m_pVertexShader, state.pVertexShader );
	SafeAssign( m_pPixelShader, state.pPixelShader );
	SafeAssign( m_pDecl, state.pDecl );
	for ( int i = 0; i < 16; i++ )
	{
		SafeAssign( m_Streams[i].pBuffer, state.streams[i].pBuffer );
		m_Streams[i].offset = state.streams[i].offset;
		m_Streams[i].stride = state.streams[i].stride;
		m_StreamFreq[i] = state.streams[i].freq;
	}
	SafeAssign( m_pIndices, state.pIndices );
	memcpy( m_VSConstF, state.vsConstF, sizeof( m_VSConstF ) );
	memcpy( m_VSConstI, state.vsConstI, sizeof( m_VSConstI ) );
	memcpy( m_VSConstB, state.vsConstB, sizeof( m_VSConstB ) );
	memcpy( m_PSConstF, state.psConstF, sizeof( m_PSConstF ) );
	memcpy( m_PSConstI, state.psConstI, sizeof( m_PSConstI ) );
	memcpy( m_PSConstB, state.psConstB, sizeof( m_PSConstB ) );
	m_bVSConstsDirty = m_bPSConstsDirty = true;
	memcpy( m_ClipPlanes, state.clipPlanes, sizeof( m_ClipPlanes ) );
	memcpy( m_ClipPlanesInView, state.clipPlanesInView, sizeof( m_ClipPlanesInView ) );
	m_nClipPlanesInView = state.nClipPlanesInView;
	m_Viewport = state.viewport;
	m_Scissor = state.scissor;
	m_bDrawStateSet = true;
}

template <class T> static void Drop( T *&p )
{
	if ( p )
		p->Release();
	p = nullptr;
}

void CVkDevice::ReleaseState( SavedState_t &state )
{
	VK_LOCK();
	for ( CVkTexture *&p : state.pTextures )
		Drop( p );
	Drop( state.pVertexShader );
	Drop( state.pPixelShader );
	Drop( state.pDecl );
	for ( auto &stream : state.streams )
		Drop( stream.pBuffer );
	Drop( state.pIndices );
}
