// TARGETS: ps20

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D FilmDustSampler;

#define vChannelSelect c[0]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 grainTexCoord	: TEXCOORD0;
};
 
float4 main( PS_INPUT i ) : SV_Target
{
   float4 noise = dot( tex2D( FilmDustSampler, i.grainTexCoord.xy ), vChannelSelect );

   return dx9_output( float4( noise.x, noise.y, noise.z, 1.0 ), i.fragCoord, i.fog );
}
