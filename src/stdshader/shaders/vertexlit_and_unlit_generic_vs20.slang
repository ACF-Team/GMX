//  STATIC: "VERTEXCOLOR"				"0..1"
//	STATIC: "CUBEMAP"					"0..1"
//  STATIC: "HALFLAMBERT"				"0..1"
//  STATIC: "FLASHLIGHT"				"0..1"
//  STATIC: "SEAMLESS_BASE"         	"0..1"
//  STATIC: "SEAMLESS_DETAIL"       	"0..1"
//  STATIC: "SEPARATE_DETAIL_UVS"   	"0..1"
//  STATIC: "DECAL"						"0..1" [vs30]
//  STATIC: "USE_STATIC_CONTROL_FLOW"	"0..1" [vs20]
//  STATIC: "DONT_GAMMA_CONVERT_VERTEX_COLOR" "0..1"
//  STATIC: "TREESWAY"					"0..2" [PC]
//  DYNAMIC: "COMPRESSED_VERTS"			"0..1"
//	DYNAMIC: "DYNAMIC_LIGHT"			"0..1"
//	DYNAMIC: "STATIC_LIGHT_VERTEX"		"0..1"
//	DYNAMIC: "STATIC_LIGHT_LIGHTMAP"	"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"
//	DYNAMIC: "SKINNING"					"0..1"
//  DYNAMIC: "LIGHTING_PREVIEW"			"0..1"	[PC]
//  DYNAMIC: "LIGHTING_PREVIEW"			"0..0"	[XBOX]
//  DYNAMIC: "MORPHING"					"0..1"  [vs30]
//  DYNAMIC: "NUM_LIGHTS"				"0..2"	[vs20]

// If using static control flow on Direct3D, we should use the NUM_LIGHTS=0 combo
// SKIP: $USE_STATIC_CONTROL_FLOW && ( $NUM_LIGHTS > 0 ) [vs20]
// SKIP: ($SEPARATE_DETAIL_UVS) && ($SEAMLESS_DETAIL)
// SKIP: ($DONT_GAMMA_CONVERT_VERTEX_COLOR && ( ! $VERTEXCOLOR ) )
// SKIP: ($TREESWAY) && ($MORPHING)
// SKIP: ($TREESWAY) && ($TESSELLATION)
// SKIP: ( $TREESWAY ) && ( $SEAMLESS_DETAIL || $SEAMLESS_BASE )
#include "common_vs_fxc.slang"
#include "gmx_sun.slang"
#include "gmx_lamps.slang"

static const bool g_bSkinning		= SKINNING ? true : false;
static const int  g_FogType			= DOWATERFOG;
static const bool g_bVertexColor	= VERTEXCOLOR ? true : false;
static const bool g_bCubemap		= CUBEMAP ? true : false;
static const bool g_bFlashlight		= FLASHLIGHT ? true : false;
static const bool g_bHalfLambert	= HALFLAMBERT ? true : false;
#if (defined( SHADER_MODEL_VS_3_0 ) && MORPHING && DECAL)
static const bool g_bDecalOffset	= true;
#else
static const bool g_bDecalOffset	= false;
#endif

static const Dx9ConstArray cBaseTexCoordTransform = { SHADER_SPECIFIC_CONST_0 };
#define cSeamlessScale				c[SHADER_SPECIFIC_CONST_2]
#define SEAMLESS_SCALE cSeamlessScale.x

static const Dx9ConstArray cDetailTexCoordTransform = { SHADER_SPECIFIC_CONST_4 };

// todo: vs30's morph texture, cMorphTargetTextureDim, cMorphSubrect and morphSampler

#define g_vMiscParams1				c[SHADER_SPECIFIC_CONST_3]
#define g_vMiscParams2				c[SHADER_SPECIFIC_CONST_7]
#define g_vMiscParams3				c[SHADER_SPECIFIC_CONST_10]
#define g_vMiscParams4				c[SHADER_SPECIFIC_CONST_11]

#define g_flTime g_vMiscParams2.y
#define g_vWindDir g_vMiscParams2.zw

#define g_flFastSwaySpeedScale g_vMiscParams1.x
#define g_flScrumbleFalloffCurve g_vMiscParams1.y
#define g_flSwayFalloffCurve g_vMiscParams1.z
#define g_flScrumbleSpeed g_vMiscParams1.w

#define g_flHeight g_vMiscParams3.x
#define g_flStartHeight g_vMiscParams3.y
#define g_flRadius g_vMiscParams3.z
#define g_flStartRadius g_vMiscParams3.w

#define g_flSwaySpeed g_vMiscParams4.x
#define g_flSwayIntensity g_vMiscParams4.y
#define g_flScrumbleWaveCount g_vMiscParams4.z
#define g_flScrumbleIntensity g_vMiscParams4.w

#define g_flWindSpeedLerpStart cDetailTexCoordTransform[0].x
#define g_flWindSpeedLerpEnd cDetailTexCoordTransform[0].y

struct VS_INPUT
{
	// This is all of the stuff that we ever use.
	float4 vPos				: POSITION;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
	float4 vNormal			: NORMAL;
	float4 vColor			: COLOR0;
	float3 vSpecular		: COLOR1;
	// make these float2's and stick the [n n 0 1] in the dot math.
	float4 vTexCoord0		: TEXCOORD0;
	float4 vTexCoord1		: TEXCOORD1;
	float4 vTexCoord2		: TEXCOORD2;
	float4 vTexCoord3		: TEXCOORD3;

	// Position and normal/tangent deltas
	float3 vPosFlex			: POSITION1;
	float3 vNormalFlex		: NORMAL1;
#ifdef SHADER_MODEL_VS_3_0
	float vVertexID			: POSITION2;
#endif
};


struct VS_OUTPUT
{
	float4 projPos					: SV_Position;		// Projection-space position
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;		// Base texture coordinate, x/y/z with SEAMLESS_BASE
	float4 detailTexCoord			: TEXCOORD1;		// Detail texture coordinate, x/y/z with SEAMLESS_DETAIL
	float4 color					: TEXCOORD2;		// Vertex color (from lighting or unlit)

	float4 worldVertToEyeVector		: TEXCOORD3;		// Necessary for cubemaps

	float4 worldSpaceNormal			: TEXCOORD4;		// Necessary for cubemaps and flashlight
	float4 gmxSunTerm				: TEXCOORD5;		// x: GMX's sun's cosine term, y: N.L

	float4 vProjPos					: TEXCOORD6;
	float4 worldPos_ProjPosZ		: TEXCOORD7;
	float4 fogFactorW				: COLOR1;
	float4 SeamlessWeights          : COLOR0;			// x y z projection weights
};

#include "tree_sway.slang"

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	bool bDynamicLight = DYNAMIC_LIGHT ? true : false;
	bool bStaticLight = STATIC_LIGHT_VERTEX ? true : false;
	bool bDoLighting = !g_bVertexColor && (bDynamicLight || bStaticLight);

	float4 vPosition = v.vPos;
	float3 vNormal = 0;
	if ( bDoLighting || FLASHLIGHT || SEAMLESS_BASE || SEAMLESS_DETAIL || LIGHTING_PREVIEW || g_bDecalOffset || CUBEMAP )
	{
		// The vertex only contains valid normals if they are actually needed (fetching them when absent makes D3D complain)
		DecompressVertex_Normal( v.vNormal, vNormal );
	}

	if ( SEAMLESS_BASE || SEAMLESS_DETAIL )
	{
		// compute blend weights in rgb
		float3 NNormal=normalize( vNormal );
		o.SeamlessWeights.xyz = NNormal * NNormal;				// sums to 1.
	}

#if !defined( SHADER_MODEL_VS_3_0 ) || !MORPHING
	ApplyMorph( v.vPosFlex, v.vNormalFlex, vPosition.xyz, vNormal );
#endif

	if ( TREESWAY )
	{
		vPosition.xyz = ComputeTreeSway( vPosition.xyz, g_flTime ) + 0;
	}

	// Perform skinning
	float3 worldNormal, worldPos;
	SkinPositionAndNormal(
		g_bSkinning,
		vPosition, vNormal,
		v.vBoneWeights, v.vBoneIndices,
		worldPos, worldNormal );

	if ( !g_bVertexColor )
	{
		worldNormal = normalize( worldNormal );
	}

#if defined( SHADER_MODEL_VS_3_0 ) && MORPHING && DECAL
	// Avoid z precision errors
	worldPos += worldNormal * 0.05f * v.vTexCoord2.z;
#endif

	o.worldSpaceNormal.xyz = worldNormal;

	// Transform into projection space
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( worldPos, 1 ), cViewProjZ );

	// GMod's compiled shader takes w from a temp it never wrote, it's 0 there.
	// The flashlight noise and depth blending divide by it.
	o.vProjPos = float4( vProjPos.xyz, 0 );
	o.fogFactorW.w = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.fog = o.fogFactorW.w;
	o.worldPos_ProjPosZ.xyz = worldPos.xyz;
	o.worldPos_ProjPosZ.w = vProjPos.z;

	// Needed for cubemaps
	if ( CUBEMAP )
	{
		o.worldVertToEyeVector.xyz = VSHADER_VECT_SCALE * (cEyePos - worldPos);
	}

	if ( FLASHLIGHT )
	{
		o.color = float4( 0.0f, 0.0f, 0.0f, 0.0f );
	}
	else if ( g_bVertexColor )
	{
		// Assume that this is unlitgeneric if you are using vertex color.
		o.color.rgb = ( DONT_GAMMA_CONVERT_VERTEX_COLOR ) ? v.vColor.rgb : GammaToLinear( v.vColor.rgb );
		o.color.a = v.vColor.a;
	}
	else
	{
		if ( USE_STATIC_CONTROL_FLOW || DX9_SM3 )
		{
			o.color.xyz = DoLighting( worldPos, worldNormal, v.vSpecular, bStaticLight, bDynamicLight, g_bHalfLambert );
		}
		else
		{
			o.color.xyz = DoLightingUnrolled( worldPos, worldNormal, v.vSpecular, bStaticLight, bDynamicLight, g_bHalfLambert, NUM_LIGHTS );
		}

		if ( bDoLighting )
		{
			// as CosineTermInternal, and N.L itself
			float NDotL = dot( worldNormal, gmx_sunDirection.xyz );
			if ( g_bHalfLambert )
			{
				NDotL = NDotL * 0.5 + 0.5;
				NDotL = NDotL * NDotL;
			}
			o.gmxSunTerm.x = max( 0.0f, NDotL );
			o.gmxSunTerm.y = dot( worldNormal, gmx_sunDirection.xyz );
			o.color.xyz += GmxLampVertexLight( worldPos, worldNormal, vProjPos.z );
		}
	}

	if ( SEAMLESS_BASE )
	{
		o.baseTexCoord.xyz = SEAMLESS_SCALE * v.vPos.xyz;
	}
	else
	{
		// Base texture coordinates
		o.baseTexCoord.x = dot( v.vTexCoord0, cBaseTexCoordTransform[0] );
		o.baseTexCoord.y = dot( v.vTexCoord0, cBaseTexCoordTransform[1] );
	}

	if ( SEAMLESS_DETAIL )
	{
		// FIXME: detail texcoord as a 2d xform doesn't make much sense here, so I just do enough so
		// that scale works. More smartness could allow 3d xform.
		o.detailTexCoord.xyz = (SEAMLESS_SCALE*cDetailTexCoordTransform[0].x) * v.vPos.xyz;
	}
	else
	{
		// Detail texture coordinates
		// FIXME: This shouldn't have to be computed all the time.
		o.detailTexCoord.x = dot( v.vTexCoord0, cDetailTexCoordTransform[0] );
		o.detailTexCoord.y = dot( v.vTexCoord0, cDetailTexCoordTransform[1] );
	}

	if ( SEPARATE_DETAIL_UVS )
	{
		o.detailTexCoord.xy = v.vTexCoord1.xy;
	}

	if ( LIGHTING_PREVIEW )
	{
		float flDot = 0.5 + ( 0.5 * worldNormal * float3( 0.7071, 0.7071, 0 ) ).x;
		o.color.xyz = float3( flDot, flDot, flDot );
	}

	o.fogFactorW = dx9_color( o.fogFactorW );
	o.SeamlessWeights = dx9_color( o.SeamlessWeights );
	return o;
}
