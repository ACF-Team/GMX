// TARGETS: vs20

// Includes =======================================================================================
#include "common_vs_fxc.slang"

// Input values ===================================================================================
struct VS_INPUT
{
	float3 vPos				: POSITION;
	float2 vBaseTexCoord	: TEXCOORD0;
};

// Interpolated values ============================================================================
struct VS_OUTPUT
{
	float4 projPos	: SV_Position;
	float clip[8]	: SV_ClipDistance;
	float4 fog		: FOG;
	float4 vUv0		: TEXCOORD0;
};

// Main ===========================================================================================
VS_OUTPUT main( const VS_INPUT i )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	o.projPos.xyzw = dx9_position( float4( i.vPos.xyz, 1.0f ), o.clip );
	o.vUv0.xy = i.vBaseTexCoord.xy;

	return o;
}
