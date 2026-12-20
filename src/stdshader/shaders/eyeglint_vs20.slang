//
// Vertex shader to pass through texcoords needed to run the
// procedural glint generation inner loop in the pixel shader
//

// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos			: POSITION;
	float2 tc			: TEXCOORD0;	// Interpolated coordinate of current texel in 3x3 quad
	float2 glintCenter	: TEXCOORD1;	// Uniform value containing center of glint in local 3x3 quad
	float3 glintColor	: TEXCOORD2;	// Uniform value of color of glint
};

struct VS_OUTPUT
{
	float4 projPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
	float4 tc			: TEXCOORD0;	// Interpolated coordinate of current texel in 3x3 quad
	float4 glintCenter	: TEXCOORD1;	// Uniform value containing center of glint in local 3x3 quad
	float4 glintColor	: TEXCOORD2;	// Uniform value of color of glint
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;
	o.projPos = dx9_position( float4( v.vPos, 1.0f ), o.clip );
	o.tc.xy = v.tc;
	o.glintCenter.xy = v.glintCenter;
	o.glintColor.xyz = v.glintColor;
	return o;
}
