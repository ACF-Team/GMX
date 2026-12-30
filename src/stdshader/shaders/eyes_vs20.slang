// $SHADER_SPECIFIC_CONST_0	 = eyeball origin
// $SHADER_SPECIFIC_CONST_1	 = eyeball up * 0.5
// $SHADER_SPECIFIC_CONST_2	 = iris projection U
// $SHADER_SPECIFIC_CONST_3	 = iris projection V
// $SHADER_SPECIFIC_CONST_4	 = glint projection U
// $SHADER_SPECIFIC_CONST_5	 = glint projection V
//=============================================================================

//	STATIC: "INTRO"						"0..1"
//  STATIC: "HALFLAMBERT"				"0..1"
//  STATIC: "USE_STATIC_CONTROL_FLOW"	"0..1" [vs20]

//	DYNAMIC: "COMPRESSED_VERTS"			"0..1"
//	DYNAMIC: "SKINNING"					"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"
//	DYNAMIC: "DYNAMIC_LIGHT"			"0..1"
//	DYNAMIC: "STATIC_LIGHT"				"0..1"
//  DYNAMIC: "MORPHING"					"0..1" [vs30]
//  DYNAMIC: "NUM_LIGHTS"				"0..2" [vs20]

// If using static control flow on Direct3D, we should use the NUM_LIGHTS=0 combo
//  SKIP: $USE_STATIC_CONTROL_FLOW && ( $NUM_LIGHTS > 0 ) [vs20]

// TARGETS: vs20 vs30

#include "vortwarp_vs20_helper.slang"
#include "gmx_sun.slang"
#include "gmx_lamps.slang"

static const bool g_bSkinning		= SKINNING ? true : false;
static const int  g_FogType			= DOWATERFOG;
static const bool g_bHalfLambert	= HALFLAMBERT ? true : false;

#define cEyeOrigin					c[SHADER_SPECIFIC_CONST_0].xyz
#define cHalfEyeballUp				c[SHADER_SPECIFIC_CONST_1].xyz
#define cIrisProjectionU			c[SHADER_SPECIFIC_CONST_2]
#define cIrisProjectionV			c[SHADER_SPECIFIC_CONST_3]
#define cGlintProjectionU			c[SHADER_SPECIFIC_CONST_4]
#define cGlintProjectionV			c[SHADER_SPECIFIC_CONST_5]
#define const4						c[SHADER_SPECIFIC_CONST_6]
#define g_Time const4.w
#define modelOrigin const4.xyz

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim		c[SHADER_SPECIFIC_CONST_7].xyz
#define cMorphSubrect				c[SHADER_SPECIFIC_CONST_8]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif

struct VS_INPUT
{
	float4 vPos					: POSITION;			// Position
	float4 vBoneWeights			: BLENDWEIGHT;		// Skin weights
	float4 vBoneIndices			: BLENDINDICES;		// Skin indices
	float4 vTexCoord0			: TEXCOORD0;		// Base (sclera) texture coordinates

	float3 vPosFlex				: POSITION1;		// Delta positions for flexing
#ifdef SHADER_MODEL_VS_3_0
	float vVertexID				: POSITION2;
#endif
};

struct VS_OUTPUT
{
	float4 projPos				: SV_Position;		// Projection-space position
	float clip[8]				: SV_ClipDistance;
	float4 fog					: FOG;				// Fixed-function fog factor
	float4 baseTC				: TEXCOORD0;		// Base texture coordinate
	float4 irisTC				: TEXCOORD1;		// Iris texture coordinates
	float4 glintTC				: TEXCOORD2;		// Glint texture coordinates
	float4 vColor				: TEXCOORD3;		// Vertex-lit color

	float4 worldPos_projPosZ	: TEXCOORD7;		// Necessary for pixel fog

};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	bool bDynamicLight = DYNAMIC_LIGHT ? true : false;
	bool bStaticLight = STATIC_LIGHT ? true : false;

	float4 vPosition = v.vPos;
	float3 dummy = v.vPos.xyz;		// dummy values that can't be optimized out

#ifdef SHADER_MODEL_VS_3_0
	if ( MORPHING )
		ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect, v.vVertexID, dummy, vPosition.xyz );
	else
#endif
		ApplyMorph( v.vPosFlex, vPosition.xyz );

	// Transform the position and dummy normal (not doing the dummy normal causes invariance issues with the flashlight!)
	float3 worldNormal, worldPos;
	SkinPositionAndNormal(
		g_bSkinning,
		vPosition, dummy,
		v.vBoneWeights, v.vBoneIndices,
		worldPos, worldNormal );

	if ( INTRO )
	{
		WorldSpaceVertexProcess( g_Time, modelOrigin, worldPos, dummy, dummy, dummy );
	}

	// Transform into projection space
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( worldPos, 1 ), cViewProjZ );
	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );

	// Set fixed-function fog factor
	o.fog = CalcFog( worldPos, vProjPos.xyz, g_FogType );

	// Normal = (Pos - Eye origin) - just step on dummy normal created above
	worldNormal = worldPos - cEyeOrigin;

	// Normal -= 0.5f * (Normal dot Eye Up) * Eye Up
	float normalDotUp = -dot( worldNormal, cHalfEyeballUp) * 0.5f;
	worldNormal = normalize(normalDotUp * cHalfEyeballUp + worldNormal);

	// Vertex lighting
	if ( USE_STATIC_CONTROL_FLOW || DX9_SM3 )
	{
		o.vColor.xyz = DoLighting( worldPos, worldNormal, float3(0.0f, 0.0f, 0.0f), bStaticLight, bDynamicLight, g_bHalfLambert );
	}
	else
	{
		o.vColor.xyz = DoLightingUnrolled( worldPos, worldNormal, float3(0.0f, 0.0f, 0.0f), bStaticLight, bDynamicLight, g_bHalfLambert, NUM_LIGHTS );
	}
	if ( bDynamicLight )
		o.vColor.xyz += GmxSunVertexLight( worldPos, worldNormal, g_bHalfLambert );
	o.vColor.xyz += GmxLampVertexLight( worldPos, worldNormal, vProjPos.z );

	// Texture 0 is the base texture
	// Texture 1 is a planar projection used for the iris
	// Texture 2 is a planar projection used for the glint
	o.baseTC.xy = v.vTexCoord0.xy;
	o.irisTC.x  = dot( cIrisProjectionU,  float4(worldPos, 1) );
	o.irisTC.y  = dot( cIrisProjectionV,  float4(worldPos, 1) );
	o.glintTC.x = dot( cGlintProjectionU, float4(worldPos, 1) );
	o.glintTC.y = dot( cGlintProjectionV, float4(worldPos, 1) );

	return o;
}
