//  STATIC: "MODEL"					"0..1"
//  STATIC: "COLORMODULATE"         "0..1"

//	DYNAMIC: "COMPRESSED_VERTS"		"0..1"
//	DYNAMIC: "SKINNING"				"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const bool g_bSkinning		= SKINNING ? true : false;
static const bool g_bModel			= MODEL ? true : false;

static const Dx9ConstArray cBumpTexCoordTransform	= { SHADER_SPECIFIC_CONST_1 };

#define g_flTime c[SHADER_SPECIFIC_CONST_5].x

struct VS_INPUT
{
	float4 vPos							: POSITION;
	float4 vBoneWeights					: BLENDWEIGHT;
	float4 vBoneIndices					: BLENDINDICES;
	float4 vNormal						: NORMAL;
	float4 vBaseTexCoord				: TEXCOORD0;
	// float3 vTangentS without MODEL, float4 vUserData with it
	float4 vTangentS_UserData			: TANGENT;
	float3 vTangentT					: BINORMAL0;
	// COLORMODULATE
	float4 vColor                       : COLOR0;
};

struct VS_OUTPUT
{
	float4 vProjPos_POSITION		: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 vFog						: FOG;
	float4 vBumpTexCoord			: TEXCOORD0;
	float4 vTangentEyeVect			: TEXCOORD1;
	float4 vWorldNormal				: TEXCOORD2; 
	float4 vWorldTangent			: TEXCOORD3; 
	float4 vWorldBinormal			: TEXCOORD4; 
	float4 vRefractXYW				: TEXCOORD5;
	float4 vWorldViewVector			: TEXCOORD6;
	// COLORMODULATE
	float4 vColor                   : COLOR0;
	float4 fogFactorW				: COLOR1;
	
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	if ( COLORMODULATE )
		o.vColor = v.vColor;

	float3 worldNormal, worldPos, worldTangentS, worldTangentT;

	float3 vObjNormal;
	if ( MODEL )
	{
		float4 vObjTangent;
		DecompressVertex_NormalTangent( v.vNormal, v.vTangentS_UserData, vObjNormal, vObjTangent );

		SkinPositionNormalAndTangentSpace( 
				g_bSkinning, 
				v.vPos, vObjNormal, vObjTangent,
				v.vBoneWeights, v.vBoneIndices,
				worldPos, worldNormal, worldTangentS, worldTangentT );
	}
	else
	{
		DecompressVertex_Normal( v.vNormal, vObjNormal );

		worldPos = mul( v.vPos, cModel[0] );
		worldTangentS = mul( v.vTangentS_UserData.xyz, Dx9Upper3x3( cModel[0] ) );
		worldTangentT = mul( v.vTangentT, Dx9Upper3x3( cModel[0] ) );
		worldNormal = mul( vObjNormal, Dx9Upper3x3( cModel[0] ) );
	}

	// World normal
	o.vWorldNormal.xyz = normalize( worldNormal.xyz );

	// Projected position
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.vProjPos_POSITION = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( worldPos, 1 ), cViewProjZ );
	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );
	//o.projNormal.xyz = mul( worldNormal, cViewProj );

	// Map projected position to the refraction texture
	float2 vRefractPos;
	vRefractPos.x = vProjPos.x;
	vRefractPos.y = -vProjPos.y; // invert Y
	vRefractPos = (vRefractPos + vProjPos.w) * 0.5f;

	// Refraction transform
	o.vRefractXYW.xyz = float3(vRefractPos.x, vRefractPos.y, vProjPos.w);

	// Compute fog based on the position
	float3 vWorldPos = mul( v.vPos, cModel[0] );
	o.fogFactorW = CalcFog( vWorldPos, vProjPos.xyz, FOGTYPE_RANGE );
	o.vFog = o.fogFactorW.x;

	// Eye vector
	float3 vWorldEyeVect = normalize( cEyePos - vWorldPos );
	o.vWorldViewVector.xyz = -vWorldEyeVect.xyz;

	// Transform to the tangent space
	o.vTangentEyeVect.x = dot( vWorldEyeVect, worldTangentS );
	o.vTangentEyeVect.y = dot( vWorldEyeVect, worldTangentT );
	o.vTangentEyeVect.z = dot( vWorldEyeVect, worldNormal );

	// Tranform bump coordinates
	o.vBumpTexCoord.x = dot( v.vBaseTexCoord, cBumpTexCoordTransform[0] );
	o.vBumpTexCoord.y = dot( v.vBaseTexCoord, cBumpTexCoordTransform[1] );

	// Tranform bump coordinates (note wz, not zw)
	o.vBumpTexCoord.w = dot( v.vBaseTexCoord, cBumpTexCoordTransform[2] );
	o.vBumpTexCoord.z = dot( v.vBaseTexCoord, cBumpTexCoordTransform[3] );


	// Tangent space transform
	o.vWorldNormal.xyz = normalize( worldNormal.xyz );
	o.vWorldTangent.xyz = worldTangentS.xyz;
	o.vWorldBinormal.xyz = worldTangentT.xyz;

	o.vColor = dx9_color( o.vColor );
	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
