// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 zValue					: TEXCOORD0;
};

#define g_ZFilter				c[1].xyz
#define g_ModulationColor		c[2].xyz

float4 main( PS_INPUT i ) : SV_Target
{
	float z = dot( i.zValue.xyz, g_ZFilter );
	z = saturate(  z );
	float4 color = float4( z, z, z, 1.0f );
	color.rgb *= g_ModulationColor;
	return dx9_output( FinalOutput( color, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
