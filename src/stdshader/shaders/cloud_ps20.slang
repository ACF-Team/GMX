// TARGETS: ps20

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D CloudAlphaSampler;

struct PS_INPUT
{
	float4 fragCoord		: SV_Position;
	float4 fog				: FOG;
	float4 baseCoords		: TEXCOORD0;
	float4 cloudAlphaCoords	: TEXCOORD1;
	float4 fogFactor		: TEXCOORD2;
};
 
float4 main( PS_INPUT i ) : SV_Target
{
	float4 vBase = tex2D( BaseTextureSampler, i.baseCoords.xy );
	float4 vCloudAlpha = tex2D( CloudAlphaSampler, i.cloudAlphaCoords.xy );

	float fogFactor = 2.0f * smoothstep( 0.3f, 0.6f, i.fogFactor.x );

	float4 result = vBase * vCloudAlpha;
	result.a *= fogFactor;

	// No actual fog.  Use the "fog factor" to modulate alpha (after some smoothstep mojo)
	return dx9_output( FinalOutput( result, 1.0f, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
