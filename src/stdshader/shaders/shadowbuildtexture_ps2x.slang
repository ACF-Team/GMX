// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vColor		: COLOR0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	//relevant data is in the alpha channel, modulate vertex alpha by texture alpha
	float returnAlpha = tex2D( BaseTextureSampler, i.vTexCoord0.xy ).a * i.vColor.a;
	
	return dx9_output( FinalOutput( float4( 1.0f, 1.0f, 1.0f, returnAlpha ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
