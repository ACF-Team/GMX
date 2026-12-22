//	STATIC: "NORMALMAP"				"0..1"
//  STATIC: "WORLDVERTEXTRANSITION" "0..1"
//  STATIC: "SEAMLESS"				"0..1"
//  STATIC: "DETAIL"				"0..1"
//	DYNAMIC: "DOWATERFOG"			"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

#define g_FlashlightPos							c[SHADER_SPECIFIC_CONST_0].xyz
#define g_FlashlightWorldToTexture				Dx9Matrix4x4( SHADER_SPECIFIC_CONST_1 )
#define g_FlashlightAttenuationFactors			c[SHADER_SPECIFIC_CONST_5]

// SEAMLESS shares its register with cBaseTexCoordTransform
#define SeamlessScale c[SHADER_SPECIFIC_CONST_6]
#define SEAMLESS_SCALE (SeamlessScale.x)
static const Dx9ConstArray cBaseTexCoordTransform				= { SHADER_SPECIFIC_CONST_6 };
static const Dx9ConstArray cNormalMapOrDetailTexCoordTransform	= { SHADER_SPECIFIC_CONST_8 };

static const int g_FogType					= DOWATERFOG;

struct VS_INPUT
{
	float3 vPos							: POSITION; //This HAS to match lightmappedgeneric_vs20.fxc's position input. Otherwise depth fighting errors occur on the 360
	float4 vNormal						: NORMAL;
	float2 vBaseTexCoord				: TEXCOORD0;
	// WORLDVERTEXTRANSITION
	float2 vLightmapTexCoord			: TEXCOORD1;
	float4 vColor						: COLOR0;
	// NORMALMAP
	float3 vTangentS					: TANGENT;
	float3 vTangentT					: BINORMAL;
	GMX_WORLD_OFFSET
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 spotTexCoord				: TEXCOORD0;

	// SeamlessTexCoord with SEAMLESS, baseTexCoord without
	float4 baseTexCoord				: TEXCOORD1;

	// tangentPosToLightVector and normalMapTexCoord with NORMALMAP, worldPosToLightVector and normal without
	float4 posToLightVector			: TEXCOORD2;
	float4 normalMapTexCoordOrNormal	: TEXCOORD3;

	float4 detailCoords				: TEXCOORD4;
	float4 worldPos_worldTransition	: TEXCOORD5;	
	float4 vProjPos					: TEXCOORD6;
	float4 fogFactorW				: TEXCOORD7;
};

float RemapValClamped( float val, float A, float B, float C, float D)
{
	float cVal = (val - A) / (B - A);
	cVal = saturate( cVal );

	return C + (D - C) * cVal;
}


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vObjNormal;
	DecompressVertex_Normal( v.vNormal, vObjNormal );

	float4 projPos;
	float3 worldPos;
	float3 worldNormal;
	float3 eyeVector;

	//Projection math HAS to match lightmappedgeneric_vs20.fxc's math exactly. Otherwise depth fighting errors occur on the 360
	float3 vPos = v.vPos;
	GmxPlace( v.vWorldOffset, vPos, vObjNormal );
	projPos = mul( float4( vPos, 1 ), cModelViewProj );
	o.projPos = dx9_position( projPos, o.clip );
	o.vProjPos.xyz = projPos.xyw;

	worldPos = mul( float4( vPos, 1 ), cModel[0] );
	worldNormal = mul( vObjNormal, Dx9Upper3x3( cModel[0] ) );
	
	o.worldPos_worldTransition = float4( worldPos.xyz, 1.0f );

	o.fogFactorW = CalcFog( worldPos, projPos.xyz, g_FogType );
	o.fog = o.fogFactorW.w;

	float3 worldTangentS = 0;
	float3 worldTangentT = 0;
	if ( NORMALMAP )
	{
		worldTangentS = mul( v.vTangentS, Dx9Upper3x3( cModel[0] ) );
		worldTangentT = mul( v.vTangentT, Dx9Upper3x3( cModel[0] ) );
	}
	if ( SEAMLESS )
	{
		float3 vNormal=normalize( worldNormal );
		o.fogFactorW.xyz = vNormal * vNormal;           // sums to 1.
		o.baseTexCoord.xyz = SEAMLESS_SCALE*worldPos;

		// Generate new tangent and binormal with seamless projection
		if ( NORMALMAP )
		{
			// Brute-force for prototype - This must match the projection in the pixel shader!
			//float3 vVecX = { 1.0f, 0.0f, 0.0f };
			//float3 vVecY = { 0.0f, 1.0f, 0.0f };
			//float3 vVecZ = { 0.0f, 0.0f, 1.0f };
			//worldTangentS.xyz = normalize( ( o.fogFactorW.x * vVecZ.xyz ) + ( o.fogFactorW.y * vVecX.xyz ) + ( o.fogFactorW.z * vVecX.xyz ) );
			//worldTangentT.xyz = normalize( ( o.fogFactorW.x * vVecY.xyz ) + ( o.fogFactorW.y * vVecZ.xyz ) + ( o.fogFactorW.z * vVecY.xyz ) );

			// Optimized version - This must match the projection in the pixel shader!
			worldTangentS.xyz = normalize( float3( o.fogFactorW.y + o.fogFactorW.z, 0.0f, o.fogFactorW.x ) );
			worldTangentT.xyz = normalize( float3( 0.0f, o.fogFactorW.x + o.fogFactorW.z, o.fogFactorW.y ) );
		}
	}
	else
	{
		o.baseTexCoord.x = dot( v.vBaseTexCoord, cBaseTexCoordTransform[0].xy ) + cBaseTexCoordTransform[0].w;
		o.baseTexCoord.y = dot( v.vBaseTexCoord, cBaseTexCoordTransform[1].xy ) + cBaseTexCoordTransform[1].w;
	}

	float4 spotTexCoord = mul( float4( worldPos, 1.0f ), g_FlashlightWorldToTexture );
	o.spotTexCoord = spotTexCoord.xyzw;

	float3 worldPosToLightVector = g_FlashlightPos - worldPos;
	if ( NORMALMAP )
	{
		if (DETAIL == 0)
		{
			o.normalMapTexCoordOrNormal.x = dot( v.vBaseTexCoord, cNormalMapOrDetailTexCoordTransform[0].xy ) + cNormalMapOrDetailTexCoordTransform[0].w;
			o.normalMapTexCoordOrNormal.y = dot( v.vBaseTexCoord, cNormalMapOrDetailTexCoordTransform[1].xy ) + cNormalMapOrDetailTexCoordTransform[1].w;
		}
		else
		{
			if ( SEAMLESS )
				o.normalMapTexCoordOrNormal.xy = v.vBaseTexCoord;
			else
				o.normalMapTexCoordOrNormal.xy = o.baseTexCoord.xy;
		}

		o.posToLightVector.x = dot( worldPosToLightVector, worldTangentS );
		o.posToLightVector.y = dot( worldPosToLightVector, worldTangentT );
		o.posToLightVector.z = dot( worldPosToLightVector, worldNormal );
	}
	else
	{
		o.posToLightVector.xyz = worldPosToLightVector;
		o.normalMapTexCoordOrNormal.xyz = worldNormal;
	}

	if ( DETAIL )
	{
		o.detailCoords.x = dot( v.vBaseTexCoord, cNormalMapOrDetailTexCoordTransform[0].xy ) + cNormalMapOrDetailTexCoordTransform[0].w;
		o.detailCoords.y = dot( v.vBaseTexCoord, cNormalMapOrDetailTexCoordTransform[1].xy ) + cNormalMapOrDetailTexCoordTransform[1].w;
	}
	else
	{
		o.detailCoords.xy = float2(0,0);
	}

	//float3 delta = worldPosToLightVector;
	//float distSquared = dot( delta, delta );
	//float dist = sqrt( distSquared );
	//float farZ = g_FlashlightAttenuationFactors.w;
	//float endFalloffFactor = RemapValClamped( dist, farZ, 0.6f * farZ, 0.0f, 1.0f );
	//o.projPos_atten.w = endFalloffFactor * dot( g_FlashlightAttenuationFactors, float3( 1.0f, 1.0f/dist, 1.0f/distSquared ) );
	//o.projPos_atten.w = saturate( o.projPos_atten.w );

	if ( WORLDVERTEXTRANSITION )
	{
		o.worldPos_worldTransition.w = v.vColor.w;
	}
	
	return o;
}
