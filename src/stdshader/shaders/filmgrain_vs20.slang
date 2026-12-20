// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vInputImageCoord			: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 InputImageCoord			: TEXCOORD0;
	float4 FilmGrainCoord			: TEXCOORD1;
};

// 
#define cFilmGrainOffset	c[SHADER_SPECIFIC_CONST_0]  // should be SHADER_SPECIFIC_CONST_0


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	// Just copy these through to the output...
	o.projPos = dx9_position( float4( v.vPos, 1.0f ), o.clip );
	o.InputImageCoord.xy  = v.vInputImageCoord;

	// Scale and bias the input coordinates to get grain coordinates
	o.FilmGrainCoord.xy = v.vInputImageCoord.xy * cFilmGrainOffset.xy + cFilmGrainOffset.zw;

	return o;
}
