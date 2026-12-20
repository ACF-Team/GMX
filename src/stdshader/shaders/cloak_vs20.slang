//  STATIC: "MODEL"						"0..1"
//  STATIC: "USE_STATIC_CONTROL_FLOW"	"0..1" [vs20]

//	DYNAMIC: "COMPRESSED_VERTS"			"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"
//	DYNAMIC: "SKINNING"					"0..1"
//  DYNAMIC: "MORPHING"					"0..1" [vs30]
//  DYNAMIC: "NUM_LIGHTS"				"0..2" [vs20]

// If using static control flow on Direct3D, we should use the NUM_LIGHTS=0 combo
//  SKIP: $USE_STATIC_CONTROL_FLOW && ( $NUM_LIGHTS > 0 ) [vs20]

// TARGETS: vs20 vs30

#include "common_vs_fxc.slang"

// no DECAL combo here

static const bool g_bSkinning		= SKINNING ? true : false;
static const int g_FogType			= DOWATERFOG;

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim		c[SHADER_SPECIFIC_CONST_6].xyz
#define cMorphSubrect				c[SHADER_SPECIFIC_CONST_7]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif

struct VS_INPUT
{
	float4 vPos						: POSITION;
	float4 vBoneWeights				: BLENDWEIGHT;
	float4 vBoneIndices				: BLENDINDICES;
	float4 vNormal					: NORMAL;
	float4 vBaseTexCoord			: TEXCOORD0;
	float4 vUserData				: TANGENT;

	// Position and normal/tangent deltas
	float3 vPosFlex					: POSITION1;
	float3 vNormalFlex				: NORMAL1;

#ifdef SHADER_MODEL_VS_3_0
	float vVertexID					: POSITION2;
#endif
};

struct VS_OUTPUT
{
	float4 vSetupProjPos			: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fFog						: FOG;
	float4 vBaseTexCoord			: TEXCOORD0;
	float4 tangentSpaceTranspose0	: TEXCOORD1;
	float4 tangentSpaceTranspose1	: TEXCOORD2;
	float4 tangentSpaceTranspose2	: TEXCOORD3;
	float4 worldPos					: TEXCOORD4;
	float4 projPos					: TEXCOORD5;
	float4 lightAtten				: TEXCOORD6;
	float4 vRefract					: TEXCOORD7;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float4 vPosition = v.vPos;
	float3 vNormal;
	float4 vTangent;

	DecompressVertex_NormalTangent( v.vNormal, v.vUserData, vNormal, vTangent );

#ifdef SHADER_MODEL_VS_3_0
	if ( MORPHING )
	{
		ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect, v.vVertexID, float3( 0, 0, 0 ),
			vPosition.xyz, vNormal, vTangent.xyz );
	}
	else
#endif
	{
		ApplyMorph( v.vPosFlex, v.vNormalFlex, vPosition.xyz, vNormal, vTangent.xyz );
	}

	// Perform skinning
	float3 worldNormal, worldPos, worldTangentS, worldTangentT;
	SkinPositionNormalAndTangentSpace( g_bSkinning, vPosition, vNormal, vTangent,
										v.vBoneWeights, v.vBoneIndices, worldPos,
										worldNormal, worldTangentS, worldTangentT );

	// Always normalize since flex path is controlled by runtime
	// constant not a shader combo and will always generate the normalization
	worldNormal   = normalize( worldNormal );
	worldTangentS = normalize( worldTangentS );
	worldTangentT = normalize( worldTangentT );

	// Projected position
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.vSetupProjPos = dx9_position( vProjPos, o.clip );

	// Map projected position to the refraction texture
	float2 vRefractPos;
	vRefractPos.x = vProjPos.x;
	vRefractPos.y = -vProjPos.y; // invert Y
	vRefractPos = (vRefractPos + vProjPos.w) * 0.5f;

	if ( !DX9_SM3 && !USE_STATIC_CONTROL_FLOW )
	{
		o.lightAtten = float4(0,0,0,0);
		if ( NUM_LIGHTS > 0 )
			o.lightAtten.x = GetVertexAttenForLight( worldPos, 0, false );
		if ( NUM_LIGHTS > 1 )
			o.lightAtten.y = GetVertexAttenForLight( worldPos, 1, false );
		if ( NUM_LIGHTS > 2 )
			o.lightAtten.z = GetVertexAttenForLight( worldPos, 2, false );
		if ( NUM_LIGHTS > 3 )
			o.lightAtten.w = GetVertexAttenForLight( worldPos, 3, false );
	}
	else
	{
		// Scalar light attenuation
		o.lightAtten.x = GetVertexAttenForLight( worldPos, 0, true );
		o.lightAtten.y = GetVertexAttenForLight( worldPos, 1, true );
		o.lightAtten.z = GetVertexAttenForLight( worldPos, 2, true );
		o.lightAtten.w = GetVertexAttenForLight( worldPos, 3, true );
	}

	// Compute fog based on the position
	float3 vWorldPos = mul( v.vPos, cModel[0] );
	o.fFog = CalcFog( vWorldPos, vProjPos.xyz, FOGTYPE_RANGE );

	// World position
	o.worldPos.xyz = worldPos;

	// Refract position
	o.projPos.xyz = float3(vRefractPos.x, vRefractPos.y, vProjPos.w);

	// Tranform bump coordinates
	o.vBaseTexCoord.xy = v.vBaseTexCoord.xy;

	// Tangent space transform
	o.tangentSpaceTranspose0.xyz = float3( worldTangentS.x, worldTangentT.x, worldNormal.x );
	o.tangentSpaceTranspose1.xyz = float3( worldTangentS.y, worldTangentT.y, worldNormal.y );
	o.tangentSpaceTranspose2.xyz = float3( worldTangentS.z, worldTangentT.z, worldNormal.z );

	return o;
}
