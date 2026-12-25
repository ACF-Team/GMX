#include "vkdevice.h"

#define SW( r, g, b, a ) { VK_COMPONENT_SWIZZLE_##r, VK_COMPONENT_SWIZZLE_##g, VK_COMPONENT_SWIZZLE_##b, VK_COMPONENT_SWIZZLE_##a }
#define IDENT SW( IDENTITY, IDENTITY, IDENTITY, IDENTITY )

// D3D9 names packed formats high bit first, so A8R8G8B8 is BGRA in memory
static const VkFormatInfo_t s_Formats[] = {
	// d3d									vulkan									srgb								swizzle						bytes block depth stencil
	{ D3DFMT_A8R8G8B8,		VK_FORMAT_B8G8R8A8_UNORM,		VK_FORMAT_B8G8R8A8_SRGB,		IDENT,						4, 1, false, false },
	{ D3DFMT_X8R8G8B8,		VK_FORMAT_B8G8R8A8_UNORM,		VK_FORMAT_B8G8R8A8_SRGB,		SW( R, G, B, ONE ),			4, 1, false, false },
	{ D3DFMT_A8B8G8R8,		VK_FORMAT_R8G8B8A8_UNORM,		VK_FORMAT_R8G8B8A8_SRGB,		IDENT,						4, 1, false, false },
	{ D3DFMT_X8B8G8R8,		VK_FORMAT_R8G8B8A8_UNORM,		VK_FORMAT_R8G8B8A8_SRGB,		SW( R, G, B, ONE ),			4, 1, false, false },
	{ D3DFMT_R5G6B5,		VK_FORMAT_R5G6B5_UNORM_PACK16,	VK_FORMAT_UNDEFINED,			IDENT,						2, 1, false, false },
	{ D3DFMT_X1R5G5B5,		VK_FORMAT_A1R5G5B5_UNORM_PACK16, VK_FORMAT_UNDEFINED,			SW( R, G, B, ONE ),			2, 1, false, false },
	{ D3DFMT_A1R5G5B5,		VK_FORMAT_A1R5G5B5_UNORM_PACK16, VK_FORMAT_UNDEFINED,			IDENT,						2, 1, false, false },
	// R4G4B4A4 reads back as (A, R, G, B)
	{ D3DFMT_A4R4G4B4,		VK_FORMAT_R4G4B4A4_UNORM_PACK16, VK_FORMAT_UNDEFINED,			SW( G, B, A, R ),			2, 1, false, false },
	{ D3DFMT_A8,			VK_FORMAT_R8_UNORM,				VK_FORMAT_UNDEFINED,			SW( ZERO, ZERO, ZERO, R ),	1, 1, false, false },
	{ D3DFMT_L8,			VK_FORMAT_R8_UNORM,				VK_FORMAT_R8_SRGB,				SW( R, R, R, ONE ),			1, 1, false, false },
	{ D3DFMT_A8L8,			VK_FORMAT_R8G8_UNORM,			VK_FORMAT_R8G8_SRGB,			SW( R, R, R, G ),			2, 1, false, false },
	{ D3DFMT_L16,			VK_FORMAT_R16_UNORM,			VK_FORMAT_UNDEFINED,			SW( R, R, R, ONE ),			2, 1, false, false },
	{ D3DFMT_V8U8,			VK_FORMAT_R8G8_SNORM,			VK_FORMAT_UNDEFINED,			SW( R, G, ONE, ONE ),		2, 1, false, false },
	{ D3DFMT_Q8W8V8U8,		VK_FORMAT_R8G8B8A8_SNORM,		VK_FORMAT_UNDEFINED,			IDENT,						4, 1, false, false },
	{ D3DFMT_V16U16,		VK_FORMAT_R16G16_SNORM,			VK_FORMAT_UNDEFINED,			SW( R, G, ONE, ONE ),		4, 1, false, false },
	{ D3DFMT_A2B10G10R10,	VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_UNDEFINED,		IDENT,						4, 1, false, false },
	{ D3DFMT_A2R10G10B10,	VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_FORMAT_UNDEFINED,		IDENT,						4, 1, false, false },
	{ D3DFMT_G16R16,		VK_FORMAT_R16G16_UNORM,			VK_FORMAT_UNDEFINED,			SW( R, G, ONE, ONE ),		4, 1, false, false },
	{ D3DFMT_A16B16G16R16,	VK_FORMAT_R16G16B16A16_UNORM,	VK_FORMAT_UNDEFINED,			IDENT,						8, 1, false, false },
	{ D3DFMT_R16F,			VK_FORMAT_R16_SFLOAT,			VK_FORMAT_UNDEFINED,			SW( R, ONE, ONE, ONE ),		2, 1, false, false },
	{ D3DFMT_G16R16F,		VK_FORMAT_R16G16_SFLOAT,		VK_FORMAT_UNDEFINED,			SW( R, G, ONE, ONE ),		4, 1, false, false },
	{ D3DFMT_A16B16G16R16F,	VK_FORMAT_R16G16B16A16_SFLOAT,	VK_FORMAT_UNDEFINED,			IDENT,						8, 1, false, false },
	{ D3DFMT_R32F,			VK_FORMAT_R32_SFLOAT,			VK_FORMAT_UNDEFINED,			SW( R, ONE, ONE, ONE ),		4, 1, false, false },
	{ D3DFMT_G32R32F,		VK_FORMAT_R32G32_SFLOAT,		VK_FORMAT_UNDEFINED,			SW( R, G, ONE, ONE ),		8, 1, false, false },
	{ D3DFMT_A32B32G32R32F,	VK_FORMAT_R32G32B32A32_SFLOAT,	VK_FORMAT_UNDEFINED,			IDENT,						16, 1, false, false },
	{ D3DFMT_DXT1,			VK_FORMAT_BC1_RGBA_UNORM_BLOCK,	VK_FORMAT_BC1_RGBA_SRGB_BLOCK,	IDENT,						8, 4, false, false },
	{ D3DFMT_DXT2,			VK_FORMAT_BC2_UNORM_BLOCK,		VK_FORMAT_BC2_SRGB_BLOCK,		IDENT,						16, 4, false, false },
	{ D3DFMT_DXT3,			VK_FORMAT_BC2_UNORM_BLOCK,		VK_FORMAT_BC2_SRGB_BLOCK,		IDENT,						16, 4, false, false },
	{ D3DFMT_DXT4,			VK_FORMAT_BC3_UNORM_BLOCK,		VK_FORMAT_BC3_SRGB_BLOCK,		IDENT,						16, 4, false, false },
	{ D3DFMT_DXT5,			VK_FORMAT_BC3_UNORM_BLOCK,		VK_FORMAT_BC3_SRGB_BLOCK,		IDENT,						16, 4, false, false },
	{ VKFMT_ATI1N,			VK_FORMAT_BC4_UNORM_BLOCK,		VK_FORMAT_UNDEFINED,			IDENT,						8, 4, false, false },
	{ VKFMT_ATI2N,			VK_FORMAT_BC5_UNORM_BLOCK,		VK_FORMAT_UNDEFINED,			IDENT,						16, 4, false, false },
	{ D3DFMT_D16,			VK_FORMAT_D16_UNORM,			VK_FORMAT_UNDEFINED,			IDENT,						2, 1, true, false },
	{ D3DFMT_D16_LOCKABLE,	VK_FORMAT_D16_UNORM,			VK_FORMAT_UNDEFINED,			IDENT,						2, 1, true, false },
	{ D3DFMT_D24S8,			VK_FORMAT_D24_UNORM_S8_UINT,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, true },
	{ D3DFMT_D24X8,			VK_FORMAT_X8_D24_UNORM_PACK32,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, false },
	{ D3DFMT_D32F_LOCKABLE,	VK_FORMAT_D32_SFLOAT,			VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, false },
	{ VKFMT_INTZ,			VK_FORMAT_D24_UNORM_S8_UINT,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, true },
	{ VKFMT_DF16,			VK_FORMAT_D16_UNORM,			VK_FORMAT_UNDEFINED,			IDENT,						2, 1, true, false },
	{ VKFMT_DF24,			VK_FORMAT_X8_D24_UNORM_PACK32,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, false },
	{ VKFMT_RD32S8,			VK_FORMAT_D32_SFLOAT_S8_UINT,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, true, true },
	{ VKFMT_RD32,			VK_FORMAT_D32_SFLOAT,			VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, false, true },
	// NULL render targets only exist so depth-only passes have a color target, nothing reads them
	{ VKFMT_NULL,			VK_FORMAT_R8_UNORM,				VK_FORMAT_UNDEFINED,			IDENT,						1, 1, false, false },
};

// The 24-bit depth formats on cards without them (AMD's). Vulkan has one of each pair everywhere
static const VkFormatInfo_t s_FloatDepth[] = {
	{ D3DFMT_D24S8,			VK_FORMAT_D32_SFLOAT_S8_UINT,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, true },
	{ D3DFMT_D24X8,			VK_FORMAT_D32_SFLOAT,			VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, false },
	{ VKFMT_INTZ,			VK_FORMAT_D32_SFLOAT_S8_UINT,	VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, true },
	{ VKFMT_DF24,			VK_FORMAT_D32_SFLOAT,			VK_FORMAT_UNDEFINED,			IDENT,						4, 1, true, false },
};

static bool s_bFloatDepth = false;

void VkUseFloatDepth( bool bUse )
{
	s_bFloatDepth = bUse;
}

const VkFormatInfo_t *VkFormatInfo( D3DFORMAT fmt )
{
	if ( s_bFloatDepth )
	{
		for ( const VkFormatInfo_t &f : s_FloatDepth )
		{
			if ( f.d3d == fmt )
				return &f;
		}
	}
	for ( const VkFormatInfo_t &f : s_Formats )
	{
		if ( f.d3d == fmt )
			return &f;
	}
	return nullptr;
}
