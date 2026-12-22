// The swapchain. The backbuffer stays our own image, Present blits it to the window
// stretched like d3d9's Present does when the client size differs.

#include "vkdevice.h"

#include <vulkan/vulkan_win32.h>

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

bool CVkDevice::CreateSwapchain()
{
	VK_LOCK();
	if ( !m_hWnd || !IsWindow( m_hWnd ) )
		return false;

	if ( !m_Surface )
	{
		VkWin32SurfaceCreateInfoKHR sci = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
		sci.hinstance = GetModuleHandle( nullptr );
		sci.hwnd = m_hWnd;
		if ( vkCreateWin32SurfaceKHR( m_pAdapters->Instance(), &sci, nullptr, &m_Surface ) != VK_SUCCESS )
			return false;
		VkBool32 supported = VK_FALSE;
		vkGetPhysicalDeviceSurfaceSupportKHR( m_Physical, m_QueueFamily, m_Surface, &supported );
		if ( !supported )
		{
			Warning( "vk13: the graphics queue can't present to this window\n" );
			return false;
		}
	}

	VkSurfaceCapabilitiesKHR caps;
	if ( vkGetPhysicalDeviceSurfaceCapabilitiesKHR( m_Physical, m_Surface, &caps ) != VK_SUCCESS )
		return false;
	VkExtent2D extent = caps.currentExtent;
	if ( extent.width == UINT32_MAX )
	{
		RECT r;
		GetClientRect( m_hWnd, &r );
		extent = { (uint32_t)( r.right - r.left ), (uint32_t)( r.bottom - r.top ) };
	}
	// minimized, nothing to show
	if ( !extent.width || !extent.height )
		return false;

	uint32_t nFormats = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR( m_Physical, m_Surface, &nFormats, nullptr );
	CUtlVector<VkSurfaceFormatKHR> formats;
	formats.SetCount( nFormats );
	vkGetPhysicalDeviceSurfaceFormatsKHR( m_Physical, m_Surface, &nFormats, formats.Base() );
	VkSurfaceFormatKHR fmt = formats.Count() ? formats[0] : VkSurfaceFormatKHR{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
	for ( const VkSurfaceFormatKHR &f : formats )
	{
		// d3d9 hands its bytes to the display as they are, so no srgb encode on the way out
		if ( f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
			fmt = f;
	}

	uint32_t nModes = 0;
	vkGetPhysicalDeviceSurfacePresentModesKHR( m_Physical, m_Surface, &nModes, nullptr );
	CUtlVector<VkPresentModeKHR> modes;
	modes.SetCount( nModes );
	vkGetPhysicalDeviceSurfacePresentModesKHR( m_Physical, m_Surface, &nModes, modes.Base() );
	VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
	if ( !m_bVSync )
	{
		for ( VkPresentModeKHR m : modes )
		{
			if ( m == VK_PRESENT_MODE_IMMEDIATE_KHR )
				mode = m;
			else if ( m == VK_PRESENT_MODE_MAILBOX_KHR && mode == VK_PRESENT_MODE_FIFO_KHR )
				mode = m;
		}
	}

	VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
	ci.surface = m_Surface;
	ci.minImageCount = MAX( caps.minImageCount, 3u );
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
	ci.oldSwapchain = m_Swapchain;

	VkSwapchainKHR swapchain;
	VkResult res = vkCreateSwapchainKHR( m_Device, &ci, nullptr, &swapchain );
	DestroySwapchain( false );
	if ( res != VK_SUCCESS )
	{
		Warning( "vk13: vkCreateSwapchainKHR failed (%d)\n", res );
		return false;
	}
	m_Swapchain = swapchain;
	m_SwapFormat = fmt.format;
	m_SwapExtent = extent;

	uint32_t nImages = 0;
	vkGetSwapchainImagesKHR( m_Device, m_Swapchain, &nImages, nullptr );
	m_SwapImages.SetCount( nImages );
	vkGetSwapchainImagesKHR( m_Device, m_Swapchain, &nImages, m_SwapImages.Base() );
	m_SwapViews.SetCount( nImages );
	for ( VkImageView &v : m_SwapViews )
		v = VK_NULL_HANDLE;

	VkSemaphoreCreateInfo semci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	m_RenderDone.SetCount( nImages );
	for ( VkSemaphore &s : m_RenderDone )
		vkCreateSemaphore( m_Device, &semci, nullptr, &s );
	m_Acquired.SetCount( nImages + 1 );
	for ( VkSemaphore &s : m_Acquired )
		vkCreateSemaphore( m_Device, &semci, nullptr, &s );
	m_nAcquire = 0;
	return true;
}

void CVkDevice::DestroySwapchain( bool bSurfaceToo )
{
	VK_LOCK();
	if ( m_Swapchain || bSurfaceToo )
		vkDeviceWaitIdle( m_Device );
	for ( VkSemaphore s : m_RenderDone )
		vkDestroySemaphore( m_Device, s, nullptr );
	for ( VkSemaphore s : m_Acquired )
		vkDestroySemaphore( m_Device, s, nullptr );
	for ( VkImageView v : m_SwapViews )
	{
		if ( v )
			vkDestroyImageView( m_Device, v, nullptr );
	}
	m_RenderDone.RemoveAll();
	m_Acquired.RemoveAll();
	m_SwapImages.RemoveAll();
	m_SwapViews.RemoveAll();
	if ( m_Swapchain )
		vkDestroySwapchainKHR( m_Device, m_Swapchain, nullptr );
	m_Swapchain = VK_NULL_HANDLE;
	if ( bSurfaceToo && m_Surface )
	{
		vkDestroySurfaceKHR( m_pAdapters->Instance(), m_Surface, nullptr );
		m_Surface = VK_NULL_HANDLE;
	}
}

HRESULT CVkDevice::Present( const RECT *pSourceRect, const RECT *pDestRect, HWND hDestWindowOverride, const RGNDATA *pDirtyRegion )
{
	VK_LOCK();
	GmxBeforePresent( this );
	FreeOldShadows();

	// like d3d9, don't let the cpu get more than a couple of frames ahead
	if ( m_PresentSubmissions[0] )
		WaitSubmission( m_PresentSubmissions[0] );
	m_PresentSubmissions[0] = m_PresentSubmissions[1];

	// the window changed size, or there wasn't one we could use yet
	RECT client = {};
	if ( m_hWnd )
		GetClientRect( m_hWnd, &client );
	bool bSizeChanged = m_Swapchain && ( (uint32_t)( client.right - client.left ) != m_SwapExtent.width || (uint32_t)( client.bottom - client.top ) != m_SwapExtent.height );
	if ( ( !m_Swapchain || bSizeChanged ) && !CreateSwapchain() )
	{
		m_PresentSubmissions[1] = Submit();
		return D3D_OK;
	}

	VkSemaphore acquired = m_Acquired[m_nAcquire];
	m_nAcquire = ( m_nAcquire + 1 ) % m_Acquired.Count();
	uint32_t index;
	VkResult res = vkAcquireNextImageKHR( m_Device, m_Swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index );
	if ( res == VK_ERROR_OUT_OF_DATE_KHR )
	{
		DestroySwapchain( false );
		m_PresentSubmissions[1] = Submit();
		return D3D_OK;
	}
	if ( res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR )
	{
		m_PresentSubmissions[1] = Submit();
		return D3DERR_DEVICELOST;
	}

	EndRendering();
	CVkSurface *pBBSurf = m_pBackBuffer;
	if ( pBBSurf->Texture()->m_MultiSample >= D3DMULTISAMPLE_2_SAMPLES )
		pBBSurf = Resolved( pBBSurf );
	CVkTexture *pBB = pBBSurf->Texture();
	VkCommandBuffer cmd = Cmd();

	RECT src = { 0, 0, (LONG)pBB->Width(), (LONG)pBB->Height() };
	if ( pSourceRect )
		src = *pSourceRect;
	RECT dst = { 0, 0, (LONG)m_SwapExtent.width, (LONG)m_SwapExtent.height };
	if ( pDestRect )
		dst = *pDestRect;

	VkImage swapImage = m_SwapImages[index];
	VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = swapImage;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &b;

	// d3d9 ignores the ramp in a window
	if ( !m_bGammaIdentity && !m_Params.Windowed && PresentGamma( cmd, pBB, index, src, dst ) )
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

	VkSemaphore done = m_RenderDone[index];
	GpuFrameEnd();
	m_PresentSubmissions[1] = Submit( acquired, done );

	VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &done;
	pi.swapchainCount = 1;
	pi.pSwapchains = &m_Swapchain;
	pi.pImageIndices = &index;
	res = vkQueuePresentKHR( m_Queue, &pi );
	if ( res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR )
		DestroySwapchain( false );
	GpuFrameStart();
	return D3D_OK;
}

//-----------------------------------------------------------------------------
// Gamma ramp
//-----------------------------------------------------------------------------
#include "gamma_vert.h"
#include "gamma_frag.h"

bool CVkDevice::PresentGamma( VkCommandBuffer cmd, CVkTexture *pBB, uint32_t index, const RECT &src, const RECT &dst )
{
	VK_LOCK();
	if ( !m_GammaLayout )
	{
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
	}

	// the pipeline is made for the swapchain's format
	if ( m_GammaFormat != m_SwapFormat )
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
		ri.pColorAttachmentFormats = &m_SwapFormat;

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
		m_GammaFormat = m_SwapFormat;
	}

	VkImageView &view = m_SwapViews[index];
	if ( !view )
	{
		VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
		vci.image = m_SwapImages[index];
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = m_SwapFormat;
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
	b.image = m_SwapImages[index];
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
	ri.renderArea.extent = m_SwapExtent;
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
	LONG x1 = MIN( dst.right, (LONG)m_SwapExtent.width ), y1 = MIN( dst.bottom, (LONG)m_SwapExtent.height );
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
