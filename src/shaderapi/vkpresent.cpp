// The swapchains, one a window. The backbuffer stays our own image, Present blits it to the window
// stretched like d3d9's Present does when the client size differs

#include "vkdevice.h"

#include <vulkan/vulkan_win32.h>

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

static const char *OUTPUT_CLASS = "gmx_view";

static LRESULT CALLBACK OutputProc( HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
	if ( msg == WM_NCHITTEST )
		return HTTRANSPARENT;
	if ( msg == WM_ERASEBKGND )
		return 1;
	return DefWindowProc( hWnd, msg, wParam, lParam );
}

static HMODULE ThisModule()
{
	HMODULE hModule = nullptr;
	GetModuleHandleEx( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&OutputProc, &hModule );
	return hModule;
}

bool CVkDevice::CreateSurface( Window_t &window )
{
	window.hOutput = window.hWnd;
	// programs with several windows resize them a lot, and a new swapchain is slow to make.
	// Only the thread that has the window can give it a child
	if ( m_Params.SwapEffect == D3DSWAPEFFECT_COPY && GetWindowThreadProcessId( window.hWnd, nullptr ) == GetCurrentThreadId() )
	{
		WNDCLASS wc = {};
		wc.lpfnWndProc = OutputProc;
		wc.hInstance = ThisModule();
		wc.lpszClassName = OUTPUT_CLASS;
		RegisterClass( &wc );
		HWND hChild = CreateWindowEx( WS_EX_NOPARENTNOTIFY, OUTPUT_CLASS, "", WS_CHILD | WS_DISABLED | WS_VISIBLE, 0, 0, 1, 1, window.hWnd, nullptr, wc.hInstance, nullptr );
		if ( hChild )
			window.hOutput = hChild;
	}

	VkWin32SurfaceCreateInfoKHR sci = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
	sci.hinstance = GetModuleHandle( nullptr );
	sci.hwnd = window.hOutput;
	if ( vkCreateWin32SurfaceKHR( m_pAdapters->Instance(), &sci, nullptr, &window.surface ) != VK_SUCCESS )
	{
		window.surface = VK_NULL_HANDLE;
		return false;
	}
	VkBool32 supported = VK_FALSE;
	vkGetPhysicalDeviceSurfaceSupportKHR( m_Physical, m_QueueFamily, window.surface, &supported );
	if ( !supported )
	{
		Warning( "vk13: the graphics queue can't present to this window\n" );
		return false;
	}
	return true;
}

// Makes the child big enough for its window, the second time as big as a view can be
void CVkDevice::GrowOutput( Window_t &window )
{
	RECT client = {}, output = {};
	GetClientRect( window.hWnd, &client );
	GetClientRect( window.hOutput, &output );
	if ( !client.right || !client.bottom || ( output.right >= client.right && output.bottom >= client.bottom ) )
		return;
	int width = ( client.right + 255 ) & ~255, height = ( client.bottom + 255 ) & ~255;
	if ( window.pChain )
	{
		width = MAX( width, (int)m_Params.BackBufferWidth );
		height = MAX( height, (int)m_Params.BackBufferHeight );
	}
	SetWindowPos( window.hOutput, nullptr, 0, 0, width, height, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE );
}

VkPresentModeKHR CVkDevice::PresentMode( const Window_t &window )
{
	if ( m_bVSync && &window == m_pVSyncWindow )
		return VK_PRESENT_MODE_FIFO_KHR;

	uint32_t nModes = 0;
	vkGetPhysicalDeviceSurfacePresentModesKHR( m_Physical, window.surface, &nModes, nullptr );
	CUtlVector<VkPresentModeKHR> modes;
	modes.SetCount( nModes );
	vkGetPhysicalDeviceSurfacePresentModesKHR( m_Physical, window.surface, &nModes, modes.Base() );
	// immediate ones can tear
	VkPresentModeKHR first = m_bVSync ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
	VkPresentModeKHR second = m_bVSync ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
	if ( modes.Find( first ) != modes.InvalidIndex() )
		return first;
	return modes.Find( second ) != modes.InvalidIndex() ? second : VK_PRESENT_MODE_FIFO_KHR;
}

// Seconds
static double HalfRefresh( HWND hWnd )
{
	MONITORINFOEX mi = {};
	mi.cbSize = sizeof( mi );
	DEVMODE dm = {};
	dm.dmSize = sizeof( dm );
	// 0 and 1 are the monitor's default
	if ( !GetMonitorInfo( MonitorFromWindow( hWnd, MONITOR_DEFAULTTONEAREST ), &mi ) || !EnumDisplaySettings( mi.szDevice, ENUM_CURRENT_SETTINGS, &dm ) || dm.dmDisplayFrequency < 2 )
		return 0.5 / 60.0;
	return 0.5 / dm.dmDisplayFrequency;
}

// The game without vsync. Programs with several windows draw one only when it changes
bool CVkDevice::ShowsNewest( VkPresentModeKHR mode )
{
	return mode == VK_PRESENT_MODE_IMMEDIATE_KHR && !m_Windows.Count();
}

bool CVkDevice::CreateSwapchain( Window_t &window )
{
	VK_LOCK();
	if ( !window.hWnd || !IsWindow( window.hWnd ) )
		return false;
	// its window went and another has the handle
	if ( window.surface && !IsWindow( window.hOutput ) )
		DestroySwapchain( window, true );
	if ( !window.surface && !CreateSurface( window ) )
		return false;
	if ( window.hOutput != window.hWnd )
		GrowOutput( window );

	VkSurfaceCapabilitiesKHR caps;
	VkResult res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR( m_Physical, window.surface, &caps );
	if ( res != VK_SUCCESS )
	{
		if ( res == VK_ERROR_SURFACE_LOST_KHR )
			DestroySwapchain( window, true );
		return false;
	}
	VkExtent2D extent = caps.currentExtent;
	if ( extent.width == UINT32_MAX )
	{
		RECT r;
		GetClientRect( window.hOutput, &r );
		extent = { (uint32_t)( r.right - r.left ), (uint32_t)( r.bottom - r.top ) };
	}
	// minimized, nothing to show
	if ( !extent.width || !extent.height )
		return false;

	uint32_t nFormats = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR( m_Physical, window.surface, &nFormats, nullptr );
	CUtlVector<VkSurfaceFormatKHR> formats;
	formats.SetCount( nFormats );
	vkGetPhysicalDeviceSurfaceFormatsKHR( m_Physical, window.surface, &nFormats, formats.Base() );
	VkSurfaceFormatKHR fmt = formats.Count() ? formats[0] : VkSurfaceFormatKHR{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
	for ( const VkSurfaceFormatKHR &f : formats )
	{
		// d3d9 hands its bytes to the display as they are, so no srgb encode on the way out
		if ( f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
			fmt = f;
	}

	VkPresentModeKHR mode = PresentMode( window );
	Swapchain_t *pOld = window.pChain;
	VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
	ci.surface = window.surface;
	// when something's over the window, Windows shows every frame in turn. A third image only makes them older
	ci.minImageCount = MAX( caps.minImageCount, ShowsNewest( mode ) ? 2u : 3u );
	if ( caps.maxImageCount )
		ci.minImageCount = MIN( ci.minImageCount, caps.maxImageCount );
	ci.imageFormat = fmt.format;
	ci.imageColorSpace = fmt.colorSpace;
	ci.imageExtent = extent;
	ci.imageArrayLayers = 1;
	ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ci.preTransform = caps.currentTransform;
	ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	ci.presentMode = mode;
	ci.clipped = VK_TRUE;
	ci.oldSwapchain = pOld ? pOld->swapchain : VK_NULL_HANDLE;

	// a window as big as the screen looks like fullscreen to a driver: it flashes when it's left then, and programs that
	// record the screen don't see it. The engine changes the resolution by itself
	VkSurfaceFullScreenExclusiveInfoEXT screen = { VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT };
	screen.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT;
	if ( m_bFullScreenChoice )
		ci.pNext = &screen;

	VkSwapchainKHR swapchain;
	res = Said( vkCreateSwapchainKHR( m_Device, &ci, nullptr, &swapchain ) );
	if ( res != VK_SUCCESS )
	{
		DestroySwapchain( window, res == VK_ERROR_SURFACE_LOST_KHR );
		Warning( "vk13: vkCreateSwapchainKHR failed (%d)\n", res );
		return false;
	}
	if ( pOld )
	{
		// the submission after its last present
		pOld->lastUse = m_nSubmission;
		m_OldSwapchains.AddToTail( pOld );
	}

	Swapchain_t *pChain = window.pChain = new Swapchain_t;
	window.bOutdated = false;
	pChain->swapchain = swapchain;
	pChain->format = fmt.format;
	pChain->mode = mode;
	pChain->extent = extent;
	pChain->nAcquire = 0;
	pChain->bAcquired = false;
	pChain->image = 0;
	VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	vkCreateFence( m_Device, &fci, nullptr, &pChain->ready );
	pChain->bReadyUsed = false;
	pChain->flShown = 0.0;
	pChain->flFresh = HalfRefresh( window.hWnd );
	pChain->lastUse = 0;

	uint32_t nImages = 0;
	vkGetSwapchainImagesKHR( m_Device, swapchain, &nImages, nullptr );
	pChain->images.SetCount( nImages );
	vkGetSwapchainImagesKHR( m_Device, swapchain, &nImages, pChain->images.Base() );
	pChain->views.SetCount( nImages );
	for ( VkImageView &v : pChain->views )
		v = VK_NULL_HANDLE;

	VkSemaphoreCreateInfo semci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	pChain->renderDone.SetCount( nImages );
	for ( VkSemaphore &s : pChain->renderDone )
		vkCreateSemaphore( m_Device, &semci, nullptr, &s );
	pChain->acquired.SetCount( nImages + 1 );
	for ( VkSemaphore &s : pChain->acquired )
		vkCreateSemaphore( m_Device, &semci, nullptr, &s );
	return true;
}

void CVkDevice::FreeSwapchain( Swapchain_t *pChain )
{
	if ( pChain->bReadyUsed )
		vkWaitForFences( m_Device, 1, &pChain->ready, VK_TRUE, 100000000 );
	vkDestroyFence( m_Device, pChain->ready, nullptr );
	for ( VkSemaphore s : pChain->renderDone )
		vkDestroySemaphore( m_Device, s, nullptr );
	for ( VkSemaphore s : pChain->acquired )
		vkDestroySemaphore( m_Device, s, nullptr );
	for ( VkImageView v : pChain->views )
	{
		if ( v )
			vkDestroyImageView( m_Device, v, nullptr );
	}
	vkDestroySwapchainKHR( m_Device, pChain->swapchain, nullptr );
	delete pChain;
}

void CVkDevice::FreeOldSwapchains()
{
	for ( int i = 0; i < m_OldSwapchains.Count(); )
	{
		Swapchain_t *pChain = m_OldSwapchains[i];
		if ( !IsSubmissionDone( pChain->lastUse ) )
		{
			i++;
			continue;
		}
		m_OldSwapchains.Remove( i );
		FreeSwapchain( pChain );
	}
}

void CVkDevice::DestroySwapchain( Window_t &window, bool bSurfaceToo )
{
	VK_LOCK();
	if ( window.pChain )
		m_OldSwapchains.AddToTail( window.pChain );
	window.pChain = nullptr;
	window.bOutdated = false;
	if ( m_OldSwapchains.Count() || bSurfaceToo )
		vkDeviceWaitIdle( m_Device );
	for ( Swapchain_t *pChain : m_OldSwapchains )
		FreeSwapchain( pChain );
	m_OldSwapchains.RemoveAll();
	if ( bSurfaceToo && window.surface )
	{
		vkDestroySurfaceKHR( m_pAdapters->Instance(), window.surface, nullptr );
		window.surface = VK_NULL_HANDLE;
		if ( window.hOutput != window.hWnd )
		{
			// only its own thread can
			if ( !DestroyWindow( window.hOutput ) )
				PostMessage( window.hOutput, WM_CLOSE, 0, 0 );
		}
		window.hOutput = nullptr;
	}
}

void CVkDevice::DestroySwapchains()
{
	DestroySwapchain( m_Window, false );
	for ( Window_t *p : m_Windows )
		DestroySwapchain( *p, false );
}

bool CVkDevice::AddWindow( HWND hWnd )
{
	VK_LOCK();
	if ( !IsWindow( hWnd ) )
		return false;
	Window_t &window = FindWindowFor( hWnd );
	if ( window.surface || CreateSurface( window ) )
		return true;
	RemoveWindow( hWnd );
	return false;
}

void CVkDevice::RemoveWindow( HWND hWnd )
{
	VK_LOCK();
	// it's made again if something's presented to it
	if ( hWnd == m_Window.hWnd )
	{
		DestroySwapchain( m_Window, true );
		return;
	}
	for ( int i = 0; i < m_Windows.Count(); i++ )
	{
		Window_t *p = m_Windows[i];
		if ( p->hWnd != hWnd )
			continue;
		DestroySwapchain( *p, true );
		if ( m_pVSyncWindow == p )
			m_pVSyncWindow = &m_Window;
		m_Windows.Remove( i );
		delete p;
		return;
	}
}

CVkDevice::Window_t &CVkDevice::FindWindowFor( HWND hWnd )
{
	if ( !hWnd || hWnd == m_Window.hWnd )
		return m_Window;
	for ( Window_t *p : m_Windows )
	{
		if ( p->hWnd == hWnd )
			return *p;
	}
	Window_t *p = new Window_t;
	p->hWnd = hWnd;
	m_Windows.AddToTail( p );
	return *p;
}

HRESULT CVkDevice::Present( const RECT *pSourceRect, const RECT *pDestRect, HWND hDestWindowOverride, const RGNDATA *pDirtyRegion )
{
	VK_LOCK();
	if ( m_bLost )
		return D3DERR_DEVICELOST;
	GmxBeforePresent( this );
	FreeOldShadows();
	FreeOldHosts();
	FreeOldSwapchains();

	Window_t &window = FindWindowFor( hDestWindowOverride );
	bool bShown = true;
	if ( m_Windows.Count() )
	{
		for ( int i = m_Windows.Count(); --i >= 0; )
		{
			if ( m_Windows[i] != &window && !IsWindow( m_Windows[i]->hWnd ) )
				RemoveWindow( m_Windows[i]->hWnd );
		}
		if ( m_Window.surface && !IsWindow( m_Window.hWnd ) )
			DestroySwapchain( m_Window, true );
		bShown = !IsIconic( GetAncestor( window.hWnd, GA_ROOT ) );
	}

	KeepPipelines();

	// like d3d9, don't let the cpu get more than a couple of frames ahead. Without vsync it's one
	const uint64_t nWait = window.submissions[window.pChain && ShowsNewest( window.pChain->mode ) ? 1 : 0];
	if ( nWait )
		WaitSubmission( nWait );
	window.submissions[0] = window.submissions[1];

	RECT client = {};
	if ( window.hWnd )
		GetClientRect( window.hWnd, &client );
	VkExtent2D size = { (uint32_t)( client.right - client.left ), (uint32_t)( client.bottom - client.top ) };
	bShown = bShown && size.width && size.height;
	if ( bShown )
	{
		// once a frame, however many windows it has
		if ( window.nFrame == m_nWindowFrame )
		{
			if ( m_pVSyncWindow->nFrame != m_nWindowFrame )
				m_pVSyncWindow = &window;
			m_nWindowFrame++;
		}
		window.nFrame = m_nWindowFrame;
	}

	// the window changed size, or there wasn't one we could use yet
	Swapchain_t *pChain = window.pChain;
	bool bRemake = !pChain || window.bOutdated;
	if ( pChain && window.hOutput != window.hWnd )
		bRemake = bRemake || size.width > pChain->extent.width || size.height > pChain->extent.height;
	else if ( pChain )
		bRemake = bRemake || size.width != pChain->extent.width || size.height != pChain->extent.height;
	// more than one window, and this one's turn to wait for the monitor came or went
	if ( pChain && m_bVSync && m_Windows.Count() )
		bRemake = bRemake || ( &window == m_pVSyncWindow ) != ( pChain->mode == VK_PRESENT_MODE_FIFO_KHR );
	if ( !bShown || ( bRemake && !CreateSwapchain( window ) ) )
	{
		window.submissions[1] = Submit();
		return m_bLost ? D3DERR_DEVICELOST : D3D_OK;
	}
	pChain = window.pChain;

	const bool bNewest = ShowsNewest( pChain->mode );
	VkSemaphore acquired = pChain->acquired[pChain->nAcquire];
	VkResult res = VK_SUCCESS;
	auto acquire = [&]( uint64_t nanoseconds )
	{
		if ( pChain->bReadyUsed )
		{
			Said( vkWaitForFences( m_Device, 1, &pChain->ready, VK_TRUE, UINT64_MAX ) );
			vkResetFences( m_Device, 1, &pChain->ready );
		}
		res = Said( vkAcquireNextImageKHR( m_Device, pChain->swapchain, nanoseconds, acquired, bNewest ? pChain->ready : VK_NULL_HANDLE, &pChain->image ) );
		pChain->bAcquired = res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR;
		pChain->bReadyUsed = pChain->bAcquired && bNewest;
	};
	if ( !pChain->bAcquired )
		acquire( bNewest ? 0 : UINT64_MAX );
	if ( bNewest && ( pChain->bAcquired ? vkGetFenceStatus( m_Device, pChain->ready ) == VK_NOT_READY : res == VK_NOT_READY || res == VK_TIMEOUT ) )
	{
		// no image is free. Waiting for one makes the frames uneven, never waiting freezes the screen when the gpu's full
		if ( Plat_FloatTime() - pChain->flShown < pChain->flFresh )
		{
			GpuFrameEnd();
			window.submissions[1] = Submit();
			GpuFrameStart();
			return D3D_OK;
		}
		if ( !pChain->bAcquired )
			acquire( UINT64_MAX );
	}
	if ( res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_ERROR_SURFACE_LOST_KHR || res == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT )
	{
		window.bOutdated = true;
		if ( ++window.nLost == 60 )
			Warning( "vk13: the swapchain was out of date %d times in a row (%d)\n", window.nLost, res );
		if ( res == VK_ERROR_SURFACE_LOST_KHR )
			DestroySwapchain( window, true );
		window.submissions[1] = Submit();
		return D3D_OK;
	}
	if ( res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR )
	{
		window.submissions[1] = Submit();
		return D3DERR_DEVICELOST;
	}
	const uint32_t index = pChain->image;
	pChain->bAcquired = false;
	pChain->nAcquire = ( pChain->nAcquire + 1 ) % pChain->acquired.Count();

	EndRendering();
	CVkSurface *pBBSurf = m_pBackBuffer;
	if ( pBBSurf->Texture()->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES )
		pBBSurf = Resolved( pBBSurf );
	CVkTexture *pBB = pBBSurf->Texture();
	VkCommandBuffer cmd = Cmd();

	RECT src = { 0, 0, (LONG)pBB->Width(), (LONG)pBB->Height() };
	if ( pSourceRect )
		src = *pSourceRect;
	RECT dst = { 0, 0, (LONG)pChain->extent.width, (LONG)pChain->extent.height };
	if ( window.hOutput != window.hWnd )
		dst = client;
	if ( pDestRect )
		dst = *pDestRect;
	// the window may have grown after the caller asked its size
	dst.right = MIN( dst.right, (LONG)pChain->extent.width );
	dst.bottom = MIN( dst.bottom, (LONG)pChain->extent.height );

	VkImage swapImage = pChain->images[index];
	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = swapImage;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;

	// d3d9 ignores the ramp in a window
	if ( !m_bGammaIdentity && !m_Params.Windowed && PresentGamma( cmd, pBB, *pChain, index, src, dst ) )
	{
		b.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		b.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	}
	else
	{
		Transition( pBB, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );

		b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		b.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		vkCmdPipelineBarrier2( cmd, &dep );

		// what's past the window's edge shows for a moment when it grows
		if ( window.hOutput != window.hWnd )
		{
			VkClearColorValue black = {};
			vkCmdClearColorImage( cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &b.subresourceRange );
			b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			vkCmdPipelineBarrier2( cmd, &dep );
		}

		VkImageBlit blit = {};
		blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		blit.srcOffsets[0] = { src.left, src.top, 0 };
		blit.srcOffsets[1] = { src.right, src.bottom, 1 };
		blit.dstOffsets[0] = { dst.left, dst.top, 0 };
		blit.dstOffsets[1] = { dst.right, dst.bottom, 1 };
		bool bSameSize = src.right - src.left == dst.right - dst.left && src.bottom - src.top == dst.bottom - dst.top;
		vkCmdBlitImage( cmd, pBB->Image(), pBB->m_Layout, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, bSameSize ? VK_FILTER_NEAREST : VK_FILTER_LINEAR );

		b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	}
	b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	b.dstAccessMask = 0;
	b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	vkCmdPipelineBarrier2( cmd, &dep );

	VkSemaphore done = pChain->renderDone[index];
	GpuFrameEnd();
	window.submissions[1] = Submit( acquired, done );
	if ( m_bLost )
		return D3DERR_DEVICELOST;

	VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &done;
	pi.swapchainCount = 1;
	pi.pSwapchains = &pChain->swapchain;
	pi.pImageIndices = &index;
	res = Said( vkQueuePresentKHR( m_Queue, &pi ) );
	if ( m_bLost )
		return D3DERR_DEVICELOST;
	pChain->flShown = Plat_FloatTime();
	// it still shows. A new one that's no better is kept, making one every frame can leave the screen black
	if ( res == VK_SUBOPTIMAL_KHR )
		window.bOutdated = !window.bSuboptimal;
	else if ( res == VK_ERROR_SURFACE_LOST_KHR )
		DestroySwapchain( window, true );
	else if ( res != VK_SUCCESS )
		window.bOutdated = true;
	window.bSuboptimal = res == VK_SUBOPTIMAL_KHR;
	if ( res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR )
		window.nLost = 0;
	GpuFrameStart();
	return D3D_OK;
}

//-----------------------------------------------------------------------------
// Gamma ramp
//-----------------------------------------------------------------------------
#include "gamma_vert.h"
#include "gamma_frag.h"

// What draws one picture on another
bool CVkDevice::InitGamma()
{
	VK_LOCK();
	if ( m_GammaLayout )
		return true;
	VkDescriptorSetLayoutBinding b[2] = {};
	b[0].binding = 0;
	b[0].descriptorCount = 1;
	b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	b[1] = b[0];
	b[1].binding = 1;
	b[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
	lci.bindingCount = 2;
	lci.pBindings = b;
	if ( vkCreateDescriptorSetLayout( m_Device, &lci, nullptr, &m_GammaSetLayout ) != VK_SUCCESS )
		return false;

	VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( float ) * 4 };
	VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pci.setLayoutCount = 1;
	pci.pSetLayouts = &m_GammaSetLayout;
	pci.pushConstantRangeCount = 1;
	pci.pPushConstantRanges = &range;
	if ( vkCreatePipelineLayout( m_Device, &pci, nullptr, &m_GammaLayout ) != VK_SUCCESS )
		return false;

	for ( int i = 0; i < 2; i++ )
	{
		VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		sci.magFilter = sci.minFilter = i ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		if ( vkCreateSampler( m_Device, &sci, nullptr, &m_GammaSamplers[i] ) != VK_SUCCESS )
			return false;
	}
	return true;
}

bool CVkDevice::PresentGamma( VkCommandBuffer cmd, CVkTexture *pBB, Swapchain_t &chain, uint32_t index, const RECT &src, const RECT &dst )
{
	VK_LOCK();
	if ( !InitGamma() )
		return false;

	// the pipeline is made for the swapchain's format
	if ( m_GammaFormat != chain.format )
	{
		if ( m_GammaPipeline )
		{
			vkDeviceWaitIdle( m_Device );
			vkDestroyPipeline( m_Device, m_GammaPipeline, nullptr );
			m_GammaPipeline = VK_NULL_HANDLE;
		}

		VkShaderModule modules[2] = {};
		const uint32_t *pCode[2] = { g_GammaVS, g_GammaPS };
		size_t sizes[2] = { sizeof( g_GammaVS ), sizeof( g_GammaPS ) };
		VkPipelineShaderStageCreateInfo stages[2] = {};
		for ( int i = 0; i < 2; i++ )
		{
			VkShaderModuleCreateInfo mci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
			mci.codeSize = sizes[i];
			mci.pCode = pCode[i];
			vkCreateShaderModule( m_Device, &mci, nullptr, &modules[i] );
			stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
			stages[i].module = modules[i];
			stages[i].pName = "main";
		}

		VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
		vp.viewportCount = vp.scissorCount = 1;
		VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
		rs.polygonMode = VK_POLYGON_MODE_FILL;
		rs.cullMode = VK_CULL_MODE_NONE;
		rs.lineWidth = 1.0f;
		VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineColorBlendAttachmentState att = {};
		att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
		cb.attachmentCount = 1;
		cb.pAttachments = &att;
		VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
		ds.dynamicStateCount = 2;
		ds.pDynamicStates = dyn;
		VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
		ri.colorAttachmentCount = 1;
		ri.pColorAttachmentFormats = &chain.format;

		VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
		gci.pNext = &ri;
		gci.stageCount = 2;
		gci.pStages = stages;
		gci.pVertexInputState = &vi;
		gci.pInputAssemblyState = &ia;
		gci.pViewportState = &vp;
		gci.pRasterizationState = &rs;
		gci.pMultisampleState = &ms;
		gci.pColorBlendState = &cb;
		gci.pDynamicState = &ds;
		gci.layout = m_GammaLayout;
		VkResult res = modules[0] && modules[1] ? vkCreateGraphicsPipelines( m_Device, m_PipelineCache, 1, &gci, nullptr, &m_GammaPipeline ) : VK_ERROR_UNKNOWN;
		for ( VkShaderModule m : modules )
		{
			if ( m )
				vkDestroyShaderModule( m_Device, m, nullptr );
		}
		if ( res != VK_SUCCESS )
		{
			Warning( "vk13: couldn't make the gamma pipeline (%d)\n", res );
			m_GammaPipeline = VK_NULL_HANDLE;
			return false;
		}
		m_GammaFormat = chain.format;
	}

	VkImageView &view = chain.views[index];
	if ( !view )
	{
		VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
		vci.image = chain.images[index];
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = chain.format;
		vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		if ( vkCreateImageView( m_Device, &vci, nullptr, &view ) != VK_SUCCESS )
		{
			view = VK_NULL_HANDLE;
			return false;
		}
	}

	Transition( pBB, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );

	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	b.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	b.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	b.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = chain.images[index];
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;
	vkCmdPipelineBarrier2( cmd, &dep );

	UploadSlice_t ramp = Upload( sizeof( m_GammaRamp ), MAX( (VkDeviceSize)16, m_Props.limits.minUniformBufferOffsetAlignment ) );
	memcpy( ramp.ptr, m_GammaRamp, sizeof( m_GammaRamp ) );

	VkRenderingAttachmentInfo ca = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
	ca.imageView = view;
	ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	ri.renderArea.extent = chain.extent;
	ri.layerCount = 1;
	ri.colorAttachmentCount = 1;
	ri.pColorAttachments = &ca;
	vkCmdBeginRendering( cmd, &ri );

	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_GammaPipeline );
	bool bSameSize = src.right - src.left == dst.right - dst.left && src.bottom - src.top == dst.bottom - dst.top;
	VkDescriptorImageInfo ii = { m_GammaSamplers[bSameSize ? 0 : 1], pBB->View( false ), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkDescriptorBufferInfo bi = { ramp.buffer, ramp.offset, sizeof( m_GammaRamp ) };
	VkWriteDescriptorSet w[2] = {};
	w[0].sType = w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	w[0].dstBinding = 0;
	w[0].descriptorCount = 1;
	w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	w[0].pImageInfo = &ii;
	w[1].dstBinding = 1;
	w[1].descriptorCount = 1;
	w[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	w[1].pBufferInfo = &bi;
	m_pfnPushDescriptorSet( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_GammaLayout, 0, 2, w );

	float w0 = (float)pBB->Width(), h0 = (float)pBB->Height();
	float push[4] = { src.left / w0, src.top / h0, ( src.right - src.left ) / w0, ( src.bottom - src.top ) / h0 };
	vkCmdPushConstants( cmd, m_GammaLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( push ), push );

	VkViewport viewport = { (float)dst.left, (float)dst.top, (float)( dst.right - dst.left ), (float)( dst.bottom - dst.top ), 0.0f, 1.0f };
	vkCmdSetViewport( cmd, 0, 1, &viewport );
	LONG x0 = MAX( dst.left, 0L ), y0 = MAX( dst.top, 0L );
	LONG x1 = MIN( dst.right, (LONG)chain.extent.width ), y1 = MIN( dst.bottom, (LONG)chain.extent.height );
	VkRect2D scissor = { { x0, y0 }, { (uint32_t)MAX( x1 - x0, 0L ), (uint32_t)MAX( y1 - y0, 0L ) } };
	vkCmdSetScissor( cmd, 0, 1, &scissor );
	vkCmdDraw( cmd, 3, 1, 0, 0 );
	vkCmdEndRendering( cmd );
	m_bStateLost = true;
	return true;
}

void CVkDevice::DestroyGamma()
{
	VK_LOCK();
	for ( const CopyPipeline_t &p : m_CopyPipelines )
		vkDestroyPipeline( m_Device, p.pipeline, nullptr );
	m_CopyPipelines.RemoveAll();
	if ( m_GammaPipeline )
		vkDestroyPipeline( m_Device, m_GammaPipeline, nullptr );
	if ( m_GammaLayout )
		vkDestroyPipelineLayout( m_Device, m_GammaLayout, nullptr );
	if ( m_GammaSetLayout )
		vkDestroyDescriptorSetLayout( m_Device, m_GammaSetLayout, nullptr );
	for ( VkSampler &s : m_GammaSamplers )
	{
		if ( s )
			vkDestroySampler( m_Device, s, nullptr );
		s = VK_NULL_HANDLE;
	}
	m_GammaPipeline = VK_NULL_HANDLE;
	m_GammaLayout = VK_NULL_HANDLE;
	m_GammaSetLayout = VK_NULL_HANDLE;
	m_GammaFormat = VK_FORMAT_UNDEFINED;
}
