//	DYNAMIC: "DOWATERFOG"				"0..1"
//	STATIC: "ENVMAP_MASK"			"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const int g_FogType					= DOWATERFOG;
static const bool g_UseSeparateEnvmapMask	= ENVMAP_MASK ? true : false;

static const Dx9ConstArray cBaseTexCoordTransform	= { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray cDetailTexCoordTransform	= { SHADER_SPECIFIC_CONST_2 };

struct VS_INPUT
{
	float3 vPos							: POSITION;
	float4 vNormal						: NORMAL;
	float2 vBaseTexCoord				: TEXCOORD0;
	float2 vLightmapTexCoord			: TEXCOORD1;
	float2 vDetailTexCoord				: TEXCOORD2;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
	float4 detailTexCoord			: TEXCOORD1;
	float4 lightmapTexCoord			: TEXCOORD2;
	float4 envmapMaskTexCoord		: TEXCOORD3;
	float4 worldPos_projPosZ		: TEXCOORD4;
	float4 worldNormal				: TEXCOORD5;
	float4 vertexColor				: COLOR;
	float4 fogFactorW				: COLOR1;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vObjNormal;
	DecompressVertex_Normal( v.vNormal, vObjNormal );

	float4 projPos;
	projPos = mul( float4( v.vPos, 1 ), cModelViewProj );
	o.projPos = dx9_position( projPos, o.clip );
	projPos.z = dot( float4( v.vPos, 1 ), cModelViewProjZ );
	
	o.worldPos_projPosZ.w = projPos.z;
	o.worldPos_projPosZ.xyz = mul( float4( v.vPos, 1 ), cModel[0] );
	o.worldNormal.xyz = mul( vObjNormal, Dx9Upper3x3( cModel[0] ) );
	o.baseTexCoord.x = dot( v.vBaseTexCoord, cBaseTexCoordTransform[0].xy ) + cBaseTexCoordTransform[0].w;
	o.baseTexCoord.y = dot( v.vBaseTexCoord, cBaseTexCoordTransform[1].xy ) + cBaseTexCoordTransform[1].w;
	o.detailTexCoord.x = dot( v.vDetailTexCoord, cDetailTexCoordTransform[0].xy ) + cDetailTexCoordTransform[0].w;
	o.detailTexCoord.y = dot( v.vDetailTexCoord, cDetailTexCoordTransform[1].xy ) + cDetailTexCoordTransform[1].w;
	o.envmapMaskTexCoord.x = dot( v.vDetailTexCoord, cDetailTexCoordTransform[0].xy ) + cDetailTexCoordTransform[0].w;
	o.envmapMaskTexCoord.y = dot( v.vDetailTexCoord, cDetailTexCoordTransform[1].xy ) + cDetailTexCoordTransform[1].w;
	o.lightmapTexCoord.xy = v.vLightmapTexCoord;
	
	

	o.fogFactorW = CalcFog( o.worldPos_projPosZ.xyz, projPos.xyz, g_FogType );
	o.fog = o.fogFactorW.x;
	o.vertexColor = cModulationColor;

	o.vertexColor = dx9_color( o.vertexColor );
	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
