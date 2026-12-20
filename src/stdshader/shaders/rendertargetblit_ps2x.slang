// TARGETS: ps20 ps20b

#define CONVERT_TO_SRGB 0

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;		// Base texture coordinate
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 result = tex2D( TexSampler, i.baseTexCoord.xy );
	
	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
