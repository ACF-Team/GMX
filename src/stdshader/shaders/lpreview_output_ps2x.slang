// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#define HDRENABLED 0
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D InputTexture;
DX9_SAMPLER( 1 ) Sampler2D Albedo;
DX9_SAMPLER( 2 ) Sampler2D Flags;

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 texCoord				: TEXCOORD0;
};


float4 main( PS_INPUT i ) : SV_Target
{
	float3 flags_check=tex2D( Flags, i.texCoord.xy ).xyz;
	float3 input=tex2D( InputTexture, i.texCoord.xy ).xyz;
	float3 albedo=tex2D( Albedo, i.texCoord.xy ).xyz;
	input=lerp(albedo,input,flags_check.r);
	return dx9_output( FinalOutput( float4(input.xyz,1), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
