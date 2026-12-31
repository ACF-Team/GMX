// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float4 vPos		: POSITION;
	GMX_WORLD_OFFSET
};

struct VS_OUTPUT
{
	float4 projPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
	float4 projPosZ		: TEXCOORD0;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	float3 vPos = v.vPos.xyz, vNormal = 0;
	GmxPlace( v.vWorldOffset, vPos, vNormal );
	float4 vProjPos = mul( float4( vPos, 1 ), cModelViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	o.projPosZ.x = vProjPos.z;

	return o;
}
