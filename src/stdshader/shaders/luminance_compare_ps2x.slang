// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

// This pixel shader compares the luminance against a constant value and retruns all 1's when greater

DX9_SAMPLER( 0 ) Sampler2D TexSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 uv0						: TEXCOORD0;
};

#define g_vComparisonMinMaxScale c[0].xyz
#define g_flComparisonMin   g_vComparisonMinMaxScale.x
#define g_flComparisonMax   g_vComparisonMinMaxScale.y
#define g_flComparisonScale g_vComparisonMinMaxScale.z

struct PS_OUTPUT
{
    float4 color : SV_Target0;
    float  depth : SV_Depth;
};

PS_OUTPUT main( PS_INPUT i )
{
	float3 color = tex2D( TexSampler, i.uv0.xy ).xyz * g_flComparisonScale;

	// Formula for calculating luminance based on NTSC standard
	float3 tmpv = { 0.2125f, 0.7154f, 0.0721f };
	float flLuminance = dot( color.rgb, tmpv.rgb );

	// Alternate formula for calculating luminance for linear RGB space (Widely used in color hue and saturation computations)
	//float3 tmpv = { 0.3086f, 0.6094f, 0.0820f };
	//float flLuminance = dot( color.rgb, tmpv.rgb );

	// Simple average
	//float flLuminance = ( color.r + color.g + color.b ) * 0.33333f;

	PS_OUTPUT o;
	o.color.rgba = step( g_flComparisonMin, flLuminance ) * step( flLuminance, g_flComparisonMax );
	o.depth = dx9_depth_output( 0.0f );
	o.color = dx9_output( o.color, i.fragCoord, i.fog );
	return o;
}
