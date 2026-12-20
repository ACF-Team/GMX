// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vBaseTexCoord			: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 coordTap0				: TEXCOORD0;
	float4 coordTap1				: TEXCOORD1;
	float4 coordTap2				: TEXCOORD2;
	float4 coordTap3				: TEXCOORD3;
	float4 coordTap1Neg				: TEXCOORD4;
	float4 coordTap2Neg				: TEXCOORD5;
	float4 coordTap3Neg				: TEXCOORD6;
};

static const Dx9ConstArray vsTapOffs = { SHADER_SPECIFIC_CONST_0 };

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	o.projPos = dx9_position( float4( v.vPos, 1.0f ), o.clip );
	o.coordTap0.xy    = v.vBaseTexCoord;
	o.coordTap1.xy    = v.vBaseTexCoord + vsTapOffs[0].xy;
	o.coordTap2.xy    = v.vBaseTexCoord + vsTapOffs[1].xy;
	o.coordTap3.xy    = v.vBaseTexCoord + vsTapOffs[2].xy;
	o.coordTap1Neg.xy = v.vBaseTexCoord - vsTapOffs[0].xy;
	o.coordTap2Neg.xy = v.vBaseTexCoord - vsTapOffs[1].xy;
	o.coordTap3Neg.xy = v.vBaseTexCoord - vsTapOffs[2].xy;

	return o;
}
