// TARGETS: ps20

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D FilmGrainSampler;

#define vNoiseScale c[0]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 grainTexCoord	: TEXCOORD0;
};
 
float4 main( PS_INPUT i ) : SV_Target
{
   float4 noise = tex2D( FilmGrainSampler, i.grainTexCoord.xy );

   noise.w = noise.x*(1.0-vNoiseScale.w) + vNoiseScale.w;
   noise.xyz *= vNoiseScale.xyz;

   return dx9_output( float4( noise.x, noise.y, noise.z, noise.w ), i.fragCoord, i.fog );
}
