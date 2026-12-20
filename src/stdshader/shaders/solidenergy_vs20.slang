// GMod's own solidenergy vertex shader, no source. Written from its compiled shader, same operations in the same order.
// Combo names are from the dll, the order and SKIPs from GMod's static ids. SKINNING changes nothing.
//	STATIC: "DETAIL1"				"0..1"
//	STATIC: "DETAIL2"				"0..1"
//	STATIC: "TANGENTTOPACITY"		"0..1"
//	STATIC: "TANGENTSOPACITY"		"0..1"
//	STATIC: "FRESNELOPACITY"		"0..1"
//	STATIC: "VERTEXCOLOR"			"0..1"
//	STATIC: "FLOWMAP"				"0..1"
//	STATIC: "MODELFORMAT"			"0..1"

//	DYNAMIC: "COMPRESSED_VERTS"		"0..1"
//	DYNAMIC: "SKINNING"				"0..1"
//	DYNAMIC: "VORTEX1"				"0..1"
//	DYNAMIC: "VORTEX2"				"0..1"

//	SKIP: ( $DETAIL1 == 0 ) && ( $DETAIL2 != 0 )
//	SKIP: ( $TANGENTTOPACITY && $TANGENTSOPACITY )
//	SKIP: ( $FRESNELOPACITY && ( $TANGENTTOPACITY || $TANGENTSOPACITY ) )
//	SKIP: ( $FLOWMAP && ( $DETAIL1 || $DETAIL2 ) )
//	SKIP: ( $MODELFORMAT && !( $TANGENTTOPACITY || $TANGENTSOPACITY || $FRESNELOPACITY || $FLOWMAP ) )
//	SKIP: ( !$FLOWMAP && ( $VORTEX1 || $VORTEX2 ) )

// TARGETS: vs20 vs30

#include "common_vs_fxc.slang"

static const Dx9ConstArray cBaseTextureTransform = { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray cDetail1TextureTransform = { SHADER_SPECIFIC_CONST_2 };
#define g_vEyePosition					c[SHADER_SPECIFIC_CONST_4]
static const Dx9ConstArray cDetail2TextureTransform = { SHADER_SPECIFIC_CONST_6 };
#define g_vVortexPos1_NoiseScale		c[SHADER_SPECIFIC_CONST_9]
#define g_vVortexPos2_NormalUVScale		c[SHADER_SPECIFIC_CONST_10]

struct VS_INPUT
{
	float4 vPos				: POSITION;
	float4 vTexCoord0		: TEXCOORD0;
	float4 vNormal			: NORMAL;
	float4 vTangent			: TANGENT;		// tangent S, or the model's tangent with the binormal sign in w
	float3 vBinormal		: BINORMAL;
	float4 vColor			: COLOR0;
};

struct VS_OUTPUT
{
	float4 projPos			: SV_Position;
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;
	float4 vUV0				: TEXCOORD0;
	float4 vUV1				: TEXCOORD1;
	float4 vProjPos			: TEXCOORD2;
	float4 vVortex1			: TEXCOORD3;
	float4 vVortex2			: TEXCOORD4;
	float4 vNormal			: TEXCOORD5;
	float4 vTangent			: TEXCOORD6;
	float4 vTangentEyePerp	: TEXCOORD7;
	float4 vColor			: COLOR0;
};

float2 TransformUV( float2 uv, Dx9ConstArray xf )
{
	return float2( dot( uv, xf[0].xy ) + xf[0].w, dot( uv, xf[1].xy ) + xf[1].w );
}

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	float3 vWorldPos = mul( v.vPos, cModel[0] );

	// models stay in object space
	float3 vNormal, vTangentS, vTangentT;
	if ( MODELFORMAT )
	{
		float4 vObjTangent;
		DecompressVertex_NormalTangent( v.vNormal, v.vTangent, vNormal, vObjTangent );
		vTangentS = normalize( cross( vNormal, vObjTangent.xyz ) * v.vTangent.w );
		vTangentT = vObjTangent.xyz;
	}
	else
	{
		float3 vObjNormal;
		DecompressVertex_Normal( v.vNormal, vObjNormal );
		vNormal = mul( vObjNormal, Dx9Upper3x3( cModel[0] ) );
		vTangentS = mul( v.vTangent.xyz, Dx9Upper3x3( cModel[0] ) );
		vTangentT = mul( v.vBinormal, Dx9Upper3x3( cModel[0] ) );
	}

	float4 vProjPos = mul( float4( vWorldPos, 1.0f ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	o.vProjPos = vProjPos;

	o.vUV0.xy = TransformUV( v.vTexCoord0.xy, cBaseTextureTransform );
	if ( DETAIL1 )
		o.vUV0.zw = TransformUV( v.vTexCoord0.xy, cDetail1TextureTransform );
	if ( DETAIL2 )
		o.vUV1.zw = TransformUV( v.vTexCoord0.xy, cDetail2TextureTransform );

	if ( FLOWMAP )
	{
		float2 vFlowUV;
		if ( MODELFORMAT )
			vFlowUV = v.vTexCoord0.xy;
		else
			vFlowUV = float2( dot( vWorldPos, vTangentS ), dot( vWorldPos, vTangentT ) );
		o.vUV1.xy = vFlowUV;
		o.vUV0.zw = vFlowUV * g_vVortexPos2_NormalUVScale.w;
		o.vUV1.zw = vFlowUV * g_vVortexPos1_NoiseScale.w;

		if ( VORTEX1 )
		{
			float3 vDelta = g_vVortexPos1_NoiseScale.xyz - vWorldPos;
			o.vVortex1.xyz = -float3( dot( vDelta, vTangentS ), dot( vDelta, vTangentT ), dot( vDelta, vNormal ) );
		}
		if ( VORTEX2 )
		{
			float3 vDelta = g_vVortexPos2_NormalUVScale.xyz - vWorldPos;
			o.vVortex2.xyz = -float3( dot( vDelta, vTangentS ), dot( vDelta, vTangentT ), dot( vDelta, vNormal ) );
		}
	}

	if ( TANGENTTOPACITY || TANGENTSOPACITY || FRESNELOPACITY )
	{
		float3 vEye = normalize( g_vEyePosition.xyz - vWorldPos );
		o.vNormal.xyz = vNormal;
		if ( TANGENTTOPACITY )
		{
			o.vTangent.xyz = vTangentT;
			o.vTangentEyePerp.xyz = normalize( cross( vTangentS, cross( vTangentS, vEye ) ) );
		}
		else if ( TANGENTSOPACITY )
		{
			o.vTangent.xyz = vTangentS;
			o.vTangentEyePerp.xyz = normalize( cross( vTangentT, cross( vTangentT, vEye ) ) );
		}
		o.vNormal.w = vEye.x;
		o.vTangent.w = vEye.y;
		o.vTangentEyePerp.w = vEye.z;
	}

	if ( VERTEXCOLOR )
		o.vColor = v.vColor;
	else
		o.vColor = 1;	// GMod's doesn't write it, d3d9 then has white

	o.vColor = dx9_color( o.vColor );
	return o;
}
