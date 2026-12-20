// TARGETS: ps20 ps20b
#define CONVERT_TO_SRGB 0
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;		// Base texture coordinate

	float4 vColor					: TEXCOORD3;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 vTextureColor = tex2D( TexSampler, i.baseTexCoord.xy );
	vTextureColor.r = SrgbGammaToLinear( vTextureColor.r );
	vTextureColor.g = SrgbGammaToLinear( vTextureColor.g );
	vTextureColor.b = SrgbGammaToLinear( vTextureColor.b );

	float4 result;
	result.rgb = vTextureColor.rgb * i.vColor.rgb;
	result.a = i.vColor.a;

	return dx9_output( result, i.fragCoord, i.fog );
}
