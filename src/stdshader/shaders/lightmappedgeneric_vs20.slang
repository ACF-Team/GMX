//	STATIC: "ENVMAP_MASK"				"0..1"
//	STATIC: "TANGENTSPACE"				"0..1"
//  STATIC: "BUMPMAP"					"0..1"
//  STATIC: "DIFFUSEBUMPMAP"			"0..1"
//  STATIC: "VERTEXCOLOR"				"0..1"
//  STATIC: "VERTEXALPHATEXBLENDFACTOR"	"0..1"
//  STATIC: "RELIEF_MAPPING"            "0..0"
//  STATIC: "SEAMLESS"                  "0..1"
//  STATIC: "BUMPMASK"                  "0..1"
//	STATIC: "FLASHLIGHT"				"0..1"	[XBOX]

//  DYNAMIC: "FASTPATH"					"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"
//  DYNAMIC: "LIGHTING_PREVIEW"			"0..1"	[PC]
//  DYNAMIC: "LIGHTING_PREVIEW"			"0..0"	[XBOX]

// This should not be a combo since I'm a moron with the tangent space and the flashlight.
//  SKIP: !$BUMPMAP && $DIFFUSEBUMPMAP
//  SKIP: $SEAMLESS && $RELIEF_MAPPING
//  SKIP: $BUMPMASK && $RELIEF_MAPPING
//  SKIP: $BUMPMASK && $SEAMLESS

// TARGETS: vs20 vs30

#include "common_vs_fxc.slang"

static const int g_FogType						= DOWATERFOG;
static const bool g_UseSeparateEnvmapMask		= ENVMAP_MASK ? true : false;
static const bool g_bTangentSpace				= TANGENTSPACE ? true : false;
static const bool g_bBumpmap					= BUMPMAP ? true : false;
static const bool g_bBumpmapDiffuseLighting		= DIFFUSEBUMPMAP ? true : false;
static const bool g_bVertexColor				= VERTEXCOLOR ? true : false;
static const bool g_bVertexAlphaTexBlendFactor	= VERTEXALPHATEXBLENDFACTOR ? true : false;
static const bool g_BumpMask					= BUMPMASK ? true : false;

// SEAMLESS shares its register with cBaseTexCoordTransform
#define SEAMLESS_SCALE ( c[SHADER_SPECIFIC_CONST_0].x )
static const Dx9ConstArray cBaseTexCoordTransform			= { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray cDetailOrBumpTexCoordTransform	= { SHADER_SPECIFIC_CONST_2 };
// This should be identity if we are bump mapping, otherwise we'll screw up the lightmapTexCoordOffset.
static const Dx9ConstArray cEnvmapMaskTexCoordTransform		= { SHADER_SPECIFIC_CONST_4 };
static const Dx9ConstArray cBlendMaskTexCoordTransform		= { SHADER_SPECIFIC_CONST_10 };	// not contiguous with the rest!

struct VS_INPUT
{
	float3 vPos							: POSITION;
	float4 vNormal						: NORMAL;
	float2 vBaseTexCoord				: TEXCOORD0;
	float2 vLightmapTexCoord			: TEXCOORD1;
	float2 vLightmapTexCoordOffset		: TEXCOORD2;
	float3 vTangentS					: TANGENT;
	float3 vTangentT					: BINORMAL;
	float4 vColor						: COLOR0;
	GMX_WORLD_OFFSET
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;			// x y z with SEAMLESS
	float4 detailOrBumpAndEnvmapMaskTexCoord : TEXCOORD1;
	float4 lightmapTexCoord1And2	: TEXCOORD2;
	float4 lightmapTexCoord3		: TEXCOORD3;			// and basetexcoord*mask_scale
	float4 worldPos_projPosZ		: TEXCOORD4;

	// the float3x3, a row each
	float4 tangentSpaceTranspose0	: TEXCOORD5;
	float4 tangentSpaceTranspose1	: TEXCOORD6;
	float4 tangentSpaceTranspose2	: TEXCOORD7;

	float4 vertexColor				: COLOR0;				// in seamless, r g b = blend weights
	float4 vertexBlendX_fogFactorW	: COLOR1;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vObjNormal;
	DecompressVertex_Normal( v.vNormal, vObjNormal );

	float3 vPos = v.vPos;
	GmxPlace( v.vWorldOffset, vPos, vObjNormal );
	float3 worldPos = mul( float4( vPos, 1 ), cModel[0] );

	float4 vProjPos = mul( float4( vPos, 1 ), cModelViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( vPos, 1 ), cModelViewProjZ );

	o.worldPos_projPosZ = float4( worldPos, vProjPos.z );

	float3 worldNormal = mul( vObjNormal, Dx9Upper3x3( cModel[0] ) );

	if ( TANGENTSPACE || LIGHTING_PREVIEW )
	{
		float3 worldTangentS = mul( v.vTangentS, Dx9Upper3x3( cModel[0] ) );
		float3 worldTangentT = mul( v.vTangentT, Dx9Upper3x3( cModel[0] ) );

		o.tangentSpaceTranspose0.xyz = worldTangentS;
		o.tangentSpaceTranspose1.xyz = worldTangentT;
		o.tangentSpaceTranspose2.xyz = worldNormal;
	}
	else
	{
		// GMX's sun lights the surface by its normal
		o.tangentSpaceTranspose2.xyz = worldNormal;
	}

	if ( SEAMLESS )
	{
		// we need to fill in the texture coordinate projections
		o.baseTexCoord.xyz = SEAMLESS_SCALE*worldPos;
	}
	else
	{
		if (FASTPATH)
		{
			o.baseTexCoord.xy = v.vBaseTexCoord;
		}
		else
		{
			o.baseTexCoord.x = dot( v.vBaseTexCoord, cBaseTexCoordTransform[0].xy ) + cBaseTexCoordTransform[0].w;
			o.baseTexCoord.y = dot( v.vBaseTexCoord, cBaseTexCoordTransform[1].xy ) + cBaseTexCoordTransform[1].w;
		}

		// calculate detailorbumptexcoord
		if ( FASTPATH )
			o.detailOrBumpAndEnvmapMaskTexCoord.xy = v.vBaseTexCoord.xy;
		else
		{
			o.detailOrBumpAndEnvmapMaskTexCoord.x = dot( v.vBaseTexCoord, cDetailOrBumpTexCoordTransform[0].xy ) + cDetailOrBumpTexCoordTransform[0].w;
			o.detailOrBumpAndEnvmapMaskTexCoord.y = dot( v.vBaseTexCoord, cDetailOrBumpTexCoordTransform[1].xy ) + cDetailOrBumpTexCoordTransform[1].w;
		}
	}
	if ( FASTPATH )
	{
		o.lightmapTexCoord3.zw = v.vBaseTexCoord;
	}
	else
	{
		o.lightmapTexCoord3.z = dot( v.vBaseTexCoord, cBlendMaskTexCoordTransform[0].xy ) + cBlendMaskTexCoordTransform[0].w;
		o.lightmapTexCoord3.w = dot( v.vBaseTexCoord, cBlendMaskTexCoordTransform[1].xy ) + cBlendMaskTexCoordTransform[1].w;
	}

	//  compute lightmap coordinates
	if( g_bBumpmap && g_bBumpmapDiffuseLighting )
	{
		o.lightmapTexCoord1And2.xy = v.vLightmapTexCoord + v.vLightmapTexCoordOffset;

		float2 lightmapTexCoord2 = o.lightmapTexCoord1And2.xy + v.vLightmapTexCoordOffset;
		float2 lightmapTexCoord3 = lightmapTexCoord2 + v.vLightmapTexCoordOffset;

		// reversed component order
		o.lightmapTexCoord1And2.w = lightmapTexCoord2.x;
		o.lightmapTexCoord1And2.z = lightmapTexCoord2.y;

		o.lightmapTexCoord3.xy = lightmapTexCoord3;
	}
	else
	{
		o.lightmapTexCoord1And2.xy = v.vLightmapTexCoord;
	}

	if( g_UseSeparateEnvmapMask || g_BumpMask )
	{
		// reversed component order
		if ( FASTPATH )
		{
			o.detailOrBumpAndEnvmapMaskTexCoord.wz = v.vBaseTexCoord.xy;
		}
		else
		{
			o.detailOrBumpAndEnvmapMaskTexCoord.w = dot( v.vBaseTexCoord, cEnvmapMaskTexCoordTransform[0].xy ) + cEnvmapMaskTexCoordTransform[0].w;
			o.detailOrBumpAndEnvmapMaskTexCoord.z = dot( v.vBaseTexCoord, cEnvmapMaskTexCoordTransform[1].xy ) + cEnvmapMaskTexCoordTransform[1].w;
		}
	}

	o.vertexBlendX_fogFactorW = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.fog = o.vertexBlendX_fogFactorW.x;
	o.fog.y = GmxPlantBlend( v.vWorldOffset.w );

	if (!g_bVertexColor)
	{
		o.vertexColor = float4( 1.0f, 1.0f, 1.0f, cModulationColor.a );
	}
	else
	{
		if ( FASTPATH )
		{
			o.vertexColor = v.vColor;
		}
		else if ( g_bVertexAlphaTexBlendFactor )
		{
			o.vertexColor.rgb = v.vColor.rgb;
			o.vertexColor.a = cModulationColor.a;
		}
		else
		{
			o.vertexColor = v.vColor;
			o.vertexColor.a *= cModulationColor.a;
		}
	}
	if ( SEAMLESS )
	{
		// compute belnd weights in rgb
		float3 vNormal=normalize( worldNormal );
		o.vertexColor.xyz = vNormal * vNormal;           // sums to 1.
	}

	if ( g_bVertexAlphaTexBlendFactor )
	{
		o.vertexBlendX_fogFactorW.r = v.vColor.a;
	}

	// no two plants quite the same green
	if ( v.vWorldOffset.w > 1.5 )
		o.vertexColor.rgb *= 0.82 + 0.30 * frac( ( fmod( v.vWorldOffset.w - 2.0, 16384.0 ) + 2.0 ) * 0.61803 );

	o.vertexColor = dx9_color( o.vertexColor );
	o.vertexBlendX_fogFactorW = dx9_color( o.vertexBlendX_fogFactorW );
	return o;
}
