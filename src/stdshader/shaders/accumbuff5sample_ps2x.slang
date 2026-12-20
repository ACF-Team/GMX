// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler0;
DX9_SAMPLER( 1 ) Sampler2D TexSampler1;
DX9_SAMPLER( 2 ) Sampler2D TexSampler2;
DX9_SAMPLER( 3 ) Sampler2D TexSampler3;
DX9_SAMPLER( 4 ) Sampler2D TexSampler4;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord	: TEXCOORD0;
};

#define weights c[0]

float4 main( PS_INPUT i ) : SV_Target
{
	// Just sample the four input textures
	float4 sample0 = tex2D( TexSampler0, i.texCoord.xy );
	float4 sample1 = tex2D( TexSampler1, i.texCoord.xy );
	float4 sample2 = tex2D( TexSampler2, i.texCoord.xy );
	float4 sample3 = tex2D( TexSampler3, i.texCoord.xy );
	float4 sample4 = tex2D( TexSampler4, i.texCoord.xy );

	// Compute weighted average and return
	return dx9_output( FinalOutput( weights.x * sample0 +
						   weights.x * sample1 +
						   weights.x * sample2 +
						   weights.x * sample3 +
						   weights.y * sample4, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
