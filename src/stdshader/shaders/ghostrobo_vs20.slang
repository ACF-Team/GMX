// GMod's own (GhostRobo), no source. Written from its compiled shader, it's skin_vs20 plus the effects below.
//  STATIC: "USE_STATIC_CONTROL_FLOW"	"0..1" [vs20]
//  STATIC: "FEETFADE"					"0..1"
//  STATIC: "WIGGLE"					"0..2"
//  STATIC: "NOISE"						"0..1"
//  STATIC: "GLITCH"					"0..1"

//  DYNAMIC: "COMPRESSED_VERTS"			"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"
//	DYNAMIC: "SKINNING"					"0..1"
//  DYNAMIC: "LIGHTING_PREVIEW"			"0..1" [PC]
//  DYNAMIC: "NUM_LIGHTS"				"0..2" [vs20]

//  SKIP: $USE_STATIC_CONTROL_FLOW && ( $NUM_LIGHTS > 0 ) [vs20]
// GMod's vcs only has these
//  SKIP: $FEETFADE
//  SKIP: $WIGGLE == 1
//  SKIP: ( $WIGGLE == 2 ) != $NOISE

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const bool g_bSkinning		= SKINNING ? true : false;
static const int g_FogType			= DOWATERFOG;

static const Dx9ConstArray cBaseTexCoordTransform	= { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray cDetailTexCoordTransform	= { SHADER_SPECIFIC_CONST_4 };
#define cCurrentTime_Damage_Glitch_u	c[SHADER_SPECIFIC_CONST_8]

struct VS_INPUT
{
	float4 vPos						: POSITION;
	float4 vBoneWeights				: BLENDWEIGHT;
	float4 vBoneIndices				: BLENDINDICES;
	float4 vNormal					: NORMAL;
	float4 vTexCoord0				: TEXCOORD0;
	float4 vUserData				: TANGENT;

	// Position and normal/tangent deltas
	float4 vPosFlex					: POSITION1;
	float4 vNormalFlex				: NORMAL1;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;			// includes detail tex coord
	float4 lightAtten				: TEXCOORD1;
	float4 worldVertToEyeVector		: TEXCOORD2;			// w is the model space height
	// fxc's float3x3 output, a column per register: tangent S, tangent T, normal
	float4 worldTangentS			: TEXCOORD3;
	float4 worldTangentT			: TEXCOORD4;
	float4 worldNormal				: TEXCOORD5;
	float4 worldPos_atten3			: TEXCOORD6;
	float4 projPos_fWrinkleWeight	: TEXCOORD7;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float4 vPosition = v.vPos;
	float3 vNormal;
	float4 vTangent;
	DecompressVertex_NormalTangent( v.vNormal, v.vUserData, vNormal, vTangent );

	float fWrinkleWeight;
	ApplyMorph( v.vPosFlex, v.vNormalFlex.xyz,
		vPosition.xyz, vNormal, vTangent.xyz, fWrinkleWeight );
	o.projPos_fWrinkleWeight.w = fWrinkleWeight;

	// GMod's vcs only has the wiggle with WIGGLE 2 and NOISE, the rest alias to no wiggle
	bool bWiggle = WIGGLE == 2 && NOISE;

	// bands moving down the model
	if ( bWiggle || GLITCH )
	{
		float flBand = frac( ( vPosition.y * 0.00999999978 - cCurrentTime_Damage_Glitch_u.x * 0.100000001 ) * 3 );
		float flStart = cCurrentTime_Damage_Glitch_u.y * 0.5 + 0.100000001;
		if ( flBand < flStart )
		{
			if ( GLITCH )
			{
				float flG = flBand * ( 1.0 / flStart );
				vPosition.x += ( flG * ( flBand * -( 1.0 / flStart ) + 1 ) * cCurrentTime_Damage_Glitch_u.z ) * 20;
			}
		}
		else if ( bWiggle )
		{
			float flEnd = cCurrentTime_Damage_Glitch_u.y * 0.5 + 0.5;
			float flAmp = cCurrentTime_Damage_Glitch_u.y * 0.800000012 + 0.200000003;
			float t = flBand - flStart;
			float flWiggle = t * 2.5 * sin( ( t * 6.25 + 0.5 ) * 3.1415 ) * flAmp;
			if ( flBand < flEnd )
				vPosition.x += flWiggle * 5;
		}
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

	// Transform into projection space
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( worldPos, 1  ), cViewProjZ );

	o.projPos_fWrinkleWeight.xyz = vProjPos.xyz;

	o.fog = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.worldPos_atten3.xyz = worldPos;

	o.worldVertToEyeVector.xyz = VSHADER_VECT_SCALE * (cEyePos - worldPos);
	o.worldVertToEyeVector.w = vPosition.y;

	if ( !USE_STATIC_CONTROL_FLOW )
	{
		o.lightAtten.xyz = float3(0,0,0);
		o.worldPos_atten3.w = 0.0f;
		if ( NUM_LIGHTS > 0 )
			o.lightAtten.x = GetVertexAttenForLight( worldPos, 0, false );
		if ( NUM_LIGHTS > 1 )
			o.lightAtten.y = GetVertexAttenForLight( worldPos, 1, false );
		if ( NUM_LIGHTS > 2 )
			o.lightAtten.z = GetVertexAttenForLight( worldPos, 2, false );
		if ( NUM_LIGHTS > 3 )
			o.worldPos_atten3.w = GetVertexAttenForLight( worldPos, 3, false );
	}
	else
	{
		o.lightAtten.x = GetVertexAttenForLight( worldPos, 0, true );
		o.lightAtten.y = GetVertexAttenForLight( worldPos, 1, true );
		o.lightAtten.z = GetVertexAttenForLight( worldPos, 2, true );
		o.worldPos_atten3.w = GetVertexAttenForLight( worldPos, 3, true );
	}

	// Base texture coordinate transform
	o.baseTexCoord.x = dot( v.vTexCoord0, cBaseTexCoordTransform[0] );
	o.baseTexCoord.y = dot( v.vTexCoord0, cBaseTexCoordTransform[1] );
	o.baseTexCoord.z = dot( v.vTexCoord0, cDetailTexCoordTransform[0] );
	o.baseTexCoord.w = dot( v.vTexCoord0, cDetailTexCoordTransform[1] );

	o.worldTangentS.xyz = worldTangentS;
	o.worldTangentT.xyz = worldTangentT;
	o.worldNormal.xyz = worldNormal;

	return o;
}
