//	STATIC: "INTRO"						"0..1"
//  STATIC: "USE_STATIC_CONTROL_FLOW"	"0..1" [vs20]

//	DYNAMIC: "COMPRESSED_VERTS"			"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"
//	DYNAMIC: "SKINNING"					"0..1"
//	DYNAMIC: "STATIC_LIGHT"				"0..1"
//  DYNAMIC: "MORPHING"					"0..1" [vs30]
//  DYNAMIC: "NUM_LIGHTS"				"0..2" [vs20]

// If using static control flow on Direct3D, we should use the NUM_LIGHTS=0 combo
//  SKIP: $USE_STATIC_CONTROL_FLOW && ( $NUM_LIGHTS > 0 ) [vs20]

// TARGETS: vs20 vs30

#include "vortwarp_vs20_helper.slang"

static const int g_FogType			= DOWATERFOG;
static const bool g_bSkinning		= SKINNING ? true : false;

#define cTeethLighting			c[SHADER_SPECIFIC_CONST_0]
#define const4					c[SHADER_SPECIFIC_CONST_1]
#define g_Time const4.w
#define modelOrigin const4.xyz

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim	c[SHADER_SPECIFIC_CONST_6].xyz
#define cMorphSubrect			c[SHADER_SPECIFIC_CONST_7]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif

struct VS_INPUT
{
	// This is all of the stuff that we ever use.
	float4 vPos				: POSITION;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
	float4 vNormal			: NORMAL;
	float2 vTexCoord0		: TEXCOORD0;
	float4 vUserData		: TANGENT;			// Sign for cross product in w

	// Position and normal/tangent deltas
	float3 vPosFlex			: POSITION1;
	float3 vNormalFlex		: NORMAL1;
#ifdef SHADER_MODEL_VS_3_0
	float vVertexID			: POSITION2;
#endif
};

struct VS_OUTPUT
{
	float4 projPos							: SV_Position;
	float clip[8]							: SV_ClipDistance;
	float4 fog								: FOG;
	float4 baseTexCoord						: TEXCOORD0;
	float4 worldVertToEyeVector_Darkening	: TEXCOORD1;
	float4 tangentSpaceTranspose0			: TEXCOORD2;
	float4 tangentSpaceTranspose1			: TEXCOORD3;
	float4 tangentSpaceTranspose2			: TEXCOORD4;
	float4 worldPos_projPosZ				: TEXCOORD5;
	float4 lightAtten01						: TEXCOORD6;
	float4 lightAtten23						: TEXCOORD7;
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
		ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect, v.vVertexID, float3( 0, 0, 0 ),
			vPosition.xyz, vNormal, vTangent.xyz );
	else
#endif
		ApplyMorph( v.vPosFlex, v.vNormalFlex, vPosition.xyz, vNormal, vTangent.xyz );

	// Perform skinning
	float3 worldNormal, worldPos, worldTangentS, worldTangentT;
	SkinPositionNormalAndTangentSpace( g_bSkinning, vPosition, vNormal, vTangent,
										v.vBoneWeights, v.vBoneIndices, worldPos,
										worldNormal, worldTangentS, worldTangentT );

	if ( INTRO )
	{
		WorldSpaceVertexProcess( g_Time, modelOrigin, worldPos, worldNormal, worldTangentS, worldTangentT );
	}

	// Always normalize since flex path is controlled by runtime
	// constant not a shader combo and will always generate the normalization
	worldNormal   = normalize( worldNormal );
	worldTangentS = normalize( worldTangentS );
	worldTangentT = normalize( worldTangentT );

	// Transform into projection space
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( worldPos, 1 ), cViewProjZ );

	o.worldPos_projPosZ = float4( worldPos, vProjPos.z );
	// Set fixed-function fog factor
	o.fog = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	// Needed for specular
	o.worldVertToEyeVector_Darkening.xyz = cEyePos - worldPos;

	// Special darkening of lights for mouth open/close
	o.worldVertToEyeVector_Darkening.w = cTeethLighting.w * saturate( dot( worldNormal, cTeethLighting.xyz ) );;

	// Scalar light attenuation (mouth darkening applied in pixel shader)
	bool bUnrolled = false;
#if defined( SHADER_MODEL_VS_2_0 )
	bUnrolled = !USE_STATIC_CONTROL_FLOW;
#endif
	if ( bUnrolled )
	{
		o.lightAtten01.xy = float2(0,0);
		o.lightAtten23.xy = float2(0,0);
		if ( NUM_LIGHTS > 0 )
			o.lightAtten01.x = GetVertexAttenForLight( worldPos, 0, false );
		if ( NUM_LIGHTS > 1 )
			o.lightAtten01.y = GetVertexAttenForLight( worldPos, 1, false );
		if ( NUM_LIGHTS > 2 )
			o.lightAtten23.x = GetVertexAttenForLight( worldPos, 2, false );
		if ( NUM_LIGHTS > 3 )
			o.lightAtten23.y = GetVertexAttenForLight( worldPos, 3, false );
	}
	else
	{
		o.lightAtten01.x = GetVertexAttenForLight( worldPos, 0, true );
		o.lightAtten01.y = GetVertexAttenForLight( worldPos, 1, true );
		o.lightAtten23.x = GetVertexAttenForLight( worldPos, 2, true );
		o.lightAtten23.y = GetVertexAttenForLight( worldPos, 3, true );
	}

	o.baseTexCoord.xy = v.vTexCoord0;

	// Tangent space transform
	o.tangentSpaceTranspose0.xyz = float3( worldTangentS.x, worldTangentT.x, worldNormal.x );
	o.tangentSpaceTranspose1.xyz = float3( worldTangentS.y, worldTangentT.y, worldNormal.y );
	o.tangentSpaceTranspose2.xyz = float3( worldTangentS.z, worldTangentT.z, worldNormal.z );

	return o;
}
