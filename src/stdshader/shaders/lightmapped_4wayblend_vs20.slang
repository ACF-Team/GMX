// GMod's own shader, written from its compiled lightmapped_4wayblend_vs20/vs30
//	STATIC: "ENVMAP_MASK"				"0..1"
//	STATIC: "TANGENTSPACE"				"0..1"
//	STATIC: "BUMPMAP"					"0..1"
//	STATIC: "DETAILTEXTURE"				"0..1"
//	STATIC: "VERTEXCOLOR"				"0..1"
//	STATIC: "SEAMLESS"					"0..1"
//	STATIC: "SELFILLUM"					"0..1"
//	STATIC: "LIGHTING_PREVIEW"			"0..2"

//	DYNAMIC: "FASTPATH"					"0..1"
//	DYNAMIC: "DOWATERFOG"				"0..1"

//	SKIP: $LIGHTING_PREVIEW && $FASTPATH

// TARGETS: vs20 vs30

#include "common_vs_fxc.slang"

// SEAMLESS shares its register with cBaseTexCoordTransform
#define SEAMLESS_SCALE ( c[SHADER_SPECIFIC_CONST_0].x )
static const Dx9ConstArray cBaseTexCoordTransform			= { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray cDetailOrBumpTexCoordTransform	= { SHADER_SPECIFIC_CONST_2 };
static const Dx9ConstArray cEnvmapMaskTexCoordTransform		= { SHADER_SPECIFIC_CONST_4 };
static const Dx9ConstArray cBumpTexCoordTransform			= { SHADER_SPECIFIC_CONST_10 };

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
	float4 vBlendWeights				: COLOR1;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;			// x y z with SEAMLESS
	float4 detailOrBumpAndEnvmapMaskTexCoord : TEXCOORD1;
	float4 lightmapTexCoord1And2	: TEXCOORD2;
	float4 lightmapTexCoord3		: TEXCOORD3;			// zw: base coords, or the bump coords with a detail texture
	float4 worldPos_projPosZ		: TEXCOORD4;

	// the transposed tangent space, a row each
	float4 tangentSpaceTranspose0	: TEXCOORD5;
	float4 tangentSpaceTranspose1	: TEXCOORD6;
	float4 tangentSpaceTranspose2	: TEXCOORD7;

	float4 vertexColor				: COLOR0;				// in seamless, r g b = blend weights
	float4 vertexBlend				: COLOR1;				// y z w blend in layers 2 3 4
};

VS_OUTPUT main( const VS_INPUT v )
{
	// vs20 leaves oFog at 0
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vObjNormal;
	DecompressVertex_Normal( v.vNormal, vObjNormal );

	float3 worldPos = mul( float4( v.vPos, 1 ), cModel[0] );
	// as lightmappedgeneric_flashlight_vs20's to the last digit, or lights on it flicker far from the frame's origin
	float4 vProjPos = mul( float4( v.vPos.xyz, 1 ), cModelViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	o.worldPos_projPosZ = float4( worldPos, vProjPos.z );

	float3 worldNormal = mul( vObjNormal, Dx9Upper3x3( cModel[0] ) );

	if ( TANGENTSPACE || LIGHTING_PREVIEW )
	{
		float3 worldTangentS = mul( v.vTangentS, Dx9Upper3x3( cModel[0] ) );
		float3 worldTangentT = mul( v.vTangentT, Dx9Upper3x3( cModel[0] ) );
		o.tangentSpaceTranspose0.xyz = float3( worldTangentS.x, worldTangentT.x, worldNormal.x );
		o.tangentSpaceTranspose1.xyz = float3( worldTangentS.y, worldTangentT.y, worldNormal.y );
		o.tangentSpaceTranspose2.xyz = float3( worldTangentS.z, worldTangentT.z, worldNormal.z );
	}
	else
	{
		// GMX's sun lights the surface by its normal
		o.tangentSpaceTranspose0.xyz = float3( 0.0f, 0.0f, worldNormal.x );
		o.tangentSpaceTranspose1.xyz = float3( 0.0f, 0.0f, worldNormal.y );
		o.tangentSpaceTranspose2.xyz = float3( 0.0f, 0.0f, worldNormal.z );
	}

	if ( SEAMLESS )
	{
		o.baseTexCoord.xyz = SEAMLESS_SCALE * worldPos;
	}
	else if ( FASTPATH )
	{
		o.baseTexCoord.xy = v.vBaseTexCoord;
		o.detailOrBumpAndEnvmapMaskTexCoord.xy = v.vBaseTexCoord;
	}
	else
	{
		o.baseTexCoord.x = dot( v.vBaseTexCoord, cBaseTexCoordTransform[0].xy ) + cBaseTexCoordTransform[0].w;
		o.baseTexCoord.y = dot( v.vBaseTexCoord, cBaseTexCoordTransform[1].xy ) + cBaseTexCoordTransform[1].w;
		o.detailOrBumpAndEnvmapMaskTexCoord.x = dot( v.vBaseTexCoord, cDetailOrBumpTexCoordTransform[0].xy ) + cDetailOrBumpTexCoordTransform[0].w;
		o.detailOrBumpAndEnvmapMaskTexCoord.y = dot( v.vBaseTexCoord, cDetailOrBumpTexCoordTransform[1].xy ) + cDetailOrBumpTexCoordTransform[1].w;
	}

	if ( FASTPATH )
		o.lightmapTexCoord3.zw = v.vBaseTexCoord;

	// reversed component order
	if ( BUMPMAP && DETAILTEXTURE && !SELFILLUM )
	{
		if ( FASTPATH )
		{
			o.lightmapTexCoord3.wz = v.vBaseTexCoord;
		}
		else
		{
			o.lightmapTexCoord3.w = dot( v.vBaseTexCoord, cBumpTexCoordTransform[0].xy ) + cBumpTexCoordTransform[0].w;
			o.lightmapTexCoord3.z = dot( v.vBaseTexCoord, cBumpTexCoordTransform[1].xy ) + cBumpTexCoordTransform[1].w;
		}
	}

	if ( BUMPMAP )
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

	if ( ENVMAP_MASK )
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

	if ( VERTEXCOLOR )
	{
		o.vertexColor = v.vColor;
		o.vertexColor.a *= cModulationColor.a;
	}
	else
	{
		o.vertexColor = float4( 1.0f, 1.0f, 1.0f, cModulationColor.a );
	}

	if ( SEAMLESS )
	{
		// compute belnd weights in rgb
		float3 vNormal = normalize( worldNormal );
		o.vertexColor.xyz = vNormal * vNormal;           // sums to 1.
	}

	o.vertexBlend = v.vBlendWeights;

	o.vertexColor = dx9_color( o.vertexColor );
	o.vertexBlend = dx9_color( o.vertexBlend );
	return o;
}
