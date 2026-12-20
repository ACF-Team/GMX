// STATIC: "BASETEXTURE"				"0..1"
// STATIC: "MULTITEXTURE"				"0..1"
// STATIC: "FLASHLIGHT"					"0..1"
// STATIC: "LIGHTMAPWATERFOG"           "0..1"
// STATIC: "FLOWMAP"					"0..1"

// Multitexture and basetexture are mutually exclusive.
// SKIP: $MULTITEXTURE && $BASETEXTURE

// flowmap doesn't play with multitexture or basetexture
// SKIP: $FLOWMAP && $MULTITEXTURE

// Have to have the flashlight on to get flashlightshadows.
// SKIP: ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTSHADOWS == 1 )

// basetexture doesn't work with flashlight or lightmapwaterfog.  multitexture doesn't either.  We don't use basetexture or multitexture in newer code and instead use flowmap and flashlight.
// SKIP: ( $FLASHLIGHT || $LIGHTMAPWATERFOG ) && ( ( $BASETEXTURE && !$FLOWMAP ) || $MULTITEXTURE )

// missing from GMod's vcs
// SKIP: $BASETEXTURE && $FLOWMAP

// TARGETS: vs20

// Alien Swarm's Water_vs20.fxc. GMod's sends the tangent space eye vector in t1 without FLOWMAP
// and range fog from the projected z.

#include "common_vs_fxc.slang"

static const Dx9ConstArray cBumpTexCoordTransform = { SHADER_SPECIFIC_CONST_1 };
#define TexOffsets c[SHADER_SPECIFIC_CONST_3]

#define g_FlashlightWorldToTexture Dx9Matrix4x4( SHADER_SPECIFIC_CONST_4 )

struct VS_INPUT
{
	float4 vPos							: POSITION;
	float4 vNormal						: NORMAL;
	float4 vBaseTexCoord				: TEXCOORD0;
	float2 vLightmapTexCoord			: TEXCOORD1;
	float2 vLightmapTexCoordOffset		: TEXCOORD2;
	float3 vTangentS					: TANGENT;
	float3 vTangentT					: BINORMAL0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 vBumpTexCoord			: TEXCOORD0;
	float4 vPositionToCameraRayWs	: TEXCOORD1;
	float4 vReflectXY_vRefractYX	: TEXCOORD2;
	float4 vProjPos					: TEXCOORD3;
	float4 worldPos					: TEXCOORD4;
	// flashlightSpacePos with FLASHLIGHT, lightmapTexCoord1And2 with BASETEXTURE
	float4 vExtraBumpTexCoord		: TEXCOORD5;
	float4 lightmapTexCoord3		: TEXCOORD6;
	float4 lightmapTexCoord			: TEXCOORD7;
};

#define flashlightSpacePos vExtraBumpTexCoord
#define lightmapTexCoord1And2 vExtraBumpTexCoord

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vObjNormal;
	DecompressVertex_Normal( v.vNormal, vObjNormal );

	// Projected position
	float4 vProjPos = mul( v.vPos, cModelViewProj );
	o.vProjPos = vProjPos;
	o.projPos = dx9_position( vProjPos, o.clip );

	// Map projected position to the reflection texture
	float2 vReflectPos;
	vReflectPos = (vProjPos.xy + vProjPos.w) * 0.5f;

	// Map projected position to the refraction texture
	float2 vRefractPos;
	vRefractPos.x = vProjPos.x;
	vRefractPos.y = -vProjPos.y; // invert Y
	vRefractPos = (vRefractPos + vProjPos.w) * 0.5f;

	// Reflection transform
	o.vReflectXY_vRefractYX = float4( vReflectPos.x, vReflectPos.y, vRefractPos.y, vRefractPos.x );

	// Compute fog based on the position
	float3 vWorldPos = mul( v.vPos, cModel[0] );
	o.worldPos.xyz = vWorldPos;

	o.fog = CalcFog( vWorldPos, vProjPos.xyz, FOGTYPE_RANGE );

	// Eye vector
	float3 vPositionToCameraRayWs = cEyePos.xyz - vWorldPos.xyz;

	if ( FLOWMAP )
	{
		o.vPositionToCameraRayWs.xyz = vPositionToCameraRayWs.xyz;
	}
	else
	{
		// Transform to the tangent space
		o.vPositionToCameraRayWs.x = dot( vPositionToCameraRayWs, v.vTangentS );
		o.vPositionToCameraRayWs.y = dot( vPositionToCameraRayWs, v.vTangentT );
		o.vPositionToCameraRayWs.z = dot( vPositionToCameraRayWs, vObjNormal );
	}

	// Tranform bump coordinates
	o.vBumpTexCoord.x = dot( v.vBaseTexCoord, cBumpTexCoordTransform[0] );
	o.vBumpTexCoord.y = dot( v.vBaseTexCoord, cBumpTexCoordTransform[1] );
	float f45x=v.vBaseTexCoord.x+v.vBaseTexCoord.y;
	float f45y=v.vBaseTexCoord.y-v.vBaseTexCoord.x;
	if ( MULTITEXTURE )
	{
		o.vExtraBumpTexCoord.x=f45x*0.1+TexOffsets.x;
		o.vExtraBumpTexCoord.y=f45y*0.1+TexOffsets.y;
		o.vExtraBumpTexCoord.z=v.vBaseTexCoord.y*0.45+TexOffsets.z;
		o.vExtraBumpTexCoord.w=v.vBaseTexCoord.x*0.45+TexOffsets.w;
	}

	if ( BASETEXTURE && !FLOWMAP )
	{
		o.lightmapTexCoord1And2.xy = v.vLightmapTexCoord + v.vLightmapTexCoordOffset;

		float2 lightmapTexCoord2 = o.lightmapTexCoord1And2.xy + v.vLightmapTexCoordOffset;
		float2 lightmapTexCoord3 = lightmapTexCoord2 + v.vLightmapTexCoordOffset;

		// reversed component order
		o.lightmapTexCoord1And2.w = lightmapTexCoord2.x;
		o.lightmapTexCoord1And2.z = lightmapTexCoord2.y;

		o.lightmapTexCoord3.xy = lightmapTexCoord3;
	}

	if ( LIGHTMAPWATERFOG )
	{
		o.lightmapTexCoord.xy = v.vLightmapTexCoord.xy;
	}

	if ( FLASHLIGHT )
	{
		o.flashlightSpacePos = mul( float4( vWorldPos, 1.0f ), g_FlashlightWorldToTexture );
	}

	return o;
}
