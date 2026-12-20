// TARGETS: vs20

#include "common_vs_fxc.slang"

static const Dx9ConstArray g_matBaseTexCoordTransform = { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray g_matCloudTexCoordTransform = { SHADER_SPECIFIC_CONST_2 };

struct VS_INPUT
{
	float4 vPos			: POSITION;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vTexCoord1	: TEXCOORD1;
};

struct VS_OUTPUT
{
	float4 projPos			: SV_Position;
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;
	float4 baseCoords		: TEXCOORD0;
	float4 cloudAlphaCoords	: TEXCOORD1;
	float4 fogFactor		: TEXCOORD2;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;
	float4 projPos = mul( v.vPos, cModelViewProj );
	o.projPos = dx9_position( projPos, o.clip );

	// Compute fog based on the position
	float3 vWorldPos = mul( v.vPos, cModel[0] );
	o.fogFactor.x = CalcFog( vWorldPos, projPos.xyz, FOGTYPE_RANGE );

	// Texture coordinate transforms
	o.baseCoords.x = dot( v.vTexCoord0.xyzw, g_matBaseTexCoordTransform[0] );
	o.baseCoords.y = dot( v.vTexCoord0.xyzw, g_matBaseTexCoordTransform[1] );
	o.cloudAlphaCoords.x = dot( v.vTexCoord1.xyzw, g_matCloudTexCoordTransform[0] );
	o.cloudAlphaCoords.y = dot( v.vTexCoord1.xyzw, g_matCloudTexCoordTransform[1] );

	return o;
}
