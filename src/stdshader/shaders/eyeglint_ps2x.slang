//
// Run procedural glint generation inner loop in pixel shader (ps_2_0)
//

// TARGETS: ps20 ps20b

#include "dx9.slang"

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;

	float4 tc			: TEXCOORD0;	// Interpolated coordinate of current texel
	float4 glintCenter	: TEXCOORD1;	// Uniform value containing center of glint
	float4 glintColor	: TEXCOORD2;	// Uniform value of color of glint
};

float GlintGaussSpotCoefficient( float2 d )
{
	return saturate( exp( -25.0f * dot(d, d) ) );
}

float4 main( PS_INPUT i ) : SV_Target
{
	float2 uv = i.tc.xy - i.glintCenter.xy;	// This texel relative to glint center

	float intensity =	GlintGaussSpotCoefficient( uv + float2(-0.25f, -0.25f) ) +
						GlintGaussSpotCoefficient( uv + float2( 0.25f, -0.25f) ) +
					5 * GlintGaussSpotCoefficient( uv ) +
						GlintGaussSpotCoefficient( uv + float2(-0.25f,  0.25f) ) +
						GlintGaussSpotCoefficient( uv + float2( 0.25f,  0.25f) );

	intensity *= 4.0f/9.0f;

	return dx9_output( float4( intensity * i.glintColor.xyz, 1.0f ), i.fragCoord, i.fog );
}
