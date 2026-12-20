// GMod's own solidenergy pixel shader, no source. Written from its compiled shader, same operations in the same order.
// Combo names are from the dll, the order and SKIPs from GMod's static ids.
// STATIC: "ADDITIVE"				"0..1"
// STATIC: "DETAIL1"				"0..1"
// STATIC: "DETAIL1BLENDMODE"		"0..1"
// STATIC: "DETAIL2"				"0..1"
// STATIC: "DETAIL2BLENDMODE"		"0..1"
// STATIC: "TANGENTTOPACITY"		"0..1"
// STATIC: "TANGENTSOPACITY"		"0..1"
// STATIC: "FRESNELOPACITY"			"0..1"
// STATIC: "VERTEXCOLOR"			"0..1"
// STATIC: "FLOWMAP"				"0..1"
// STATIC: "FLOW_CHEAP"				"0..1"

// DYNAMIC: "ACTIVE"				"0..1"
// DYNAMIC: "POWERUP"				"0..1"
// DYNAMIC: "VORTEX1"				"0..1"
// DYNAMIC: "VORTEX2"				"0..1"

// SKIP: ( $DETAIL1 == 0 ) && ( $DETAIL2 != 0 )
// SKIP: ( $DETAIL1 == 0 ) && ( $DETAIL1BLENDMODE != 0 )
// SKIP: ( $DETAIL2 == 0 ) && ( $DETAIL2BLENDMODE != 0 )
// SKIP: ( $TANGENTTOPACITY && $TANGENTSOPACITY )
// SKIP: ( $FRESNELOPACITY && ( $TANGENTTOPACITY || $TANGENTSOPACITY ) )
// SKIP: ( $FLOWMAP && ( $DETAIL1 || $DETAIL2 ) )
// SKIP: ( !$FLOWMAP && $FLOW_CHEAP )
// SKIP: ( !$FLOWMAP && ( $POWERUP || $VORTEX1 || $VORTEX2 ) )
// SKIP: ( !$ACTIVE && ( $POWERUP || $VORTEX1 || $VORTEX2 ) )

// TARGETS: ps20b ps30

#include "common_ps_fxc.slang"

#define g_vTangentTOpacityRanges			c[0]
#define g_vTangentSOpacityRanges			c[1]
#define g_vFresnelOpacityRanges				c[2]
#define g_vWriteDepthToAlpha_FlowParams		c[3]
#define g_vFlowParams1						c[6]
#define g_vFlowParams2						c[7]
#define g_vFlowColor						c[8]
#define g_vVortexParams						c[9]

#define g_flTime					g_vWriteDepthToAlpha_FlowParams.y
#define g_flPowerUp					g_vWriteDepthToAlpha_FlowParams.z
#define g_flFlowIntensity			g_vWriteDepthToAlpha_FlowParams.w
#define g_flWorldUVScale			g_vFlowParams1.x
#define g_flOutputIntensity			g_vFlowParams1.w
#define g_flFlowTimeInterval		g_vFlowParams2.x
#define g_flFlowUVScrollDistance	g_vFlowParams2.y
#define g_flFlowLerpExp				g_vFlowParams2.w
#define g_flVortexSize				g_vVortexParams.w

DX9_SAMPLER( 0 ) Sampler2D g_tBase;
DX9_SAMPLER( 1 ) Sampler2D g_tDetail1;
DX9_SAMPLER( 4 ) Sampler2D g_tDetail2;
DX9_SAMPLER( 5 ) Sampler2D g_tFlowMap;
DX9_SAMPLER( 6 ) Sampler2D g_tFlowNoise;
DX9_SAMPLER( 7 ) Sampler2D g_tFlowBounds;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vUV0						: TEXCOORD0;	// xy base, zw detail1 or flow base
	float4 vUV1						: TEXCOORD1;	// xy flow coords, zw detail2 or noise
	float4 vProjPos					: TEXCOORD2;
	float4 vVortex1					: TEXCOORD3;
	float4 vVortex2					: TEXCOORD4;
	float4 vNormal					: TEXCOORD5;	// w is eye.x
	float4 vTangent					: TEXCOORD6;	// w is eye.y
	float4 vTangentEyePerp			: TEXCOORD7;	// w is eye.z
	float4 vColor					: COLOR0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 result = float4( 0, 0, 0, 1 );

	// ps20b's inactive shader is a plain 0
#ifndef SHADER_MODEL_PS_3_0
	if ( !ACTIVE )
		return dx9_output( float4( 0, 0, 0, 0 ), i.fragCoord, i.fog );
#endif

	if ( ACTIVE )
	{
		// fxc squares the vertex color when alpha is a literal 1
		bool bAlphaIsOne = false;

		if ( FLOWMAP )
		{
			float4 vBounds = tex2D( g_tFlowBounds, i.vUV0.xy );
			float4 vNoise = tex2D( g_tFlowNoise, i.vUV1.zw );
			float flTime = g_flTime * ( 1.0f / ( g_flFlowTimeInterval + g_flFlowTimeInterval ) ) + vNoise.g;

			float flVortex1 = 0;
			float flVortex2 = 0;
			if ( VORTEX1 )
				flVortex1 = saturate( g_flVortexSize * rsqrt( dot( i.vVortex1.xyz, i.vVortex1.xyz ) ) - 0.5f );
			if ( VORTEX2 )
				flVortex2 = saturate( g_flVortexSize * rsqrt( dot( i.vVortex2.xyz, i.vVortex2.xyz ) ) - 0.5f );
			float flVortex = flVortex1 + flVortex2;

			float2 vUVA, vUVB;
			float flWeightA, flWeightB;
			if ( FLOW_CHEAP )
			{
				vUVA = i.vUV0.zw + 0.5f;
				vUVB = i.vUV0.zw;
				float flA = frac( flTime ) * 2.0f - 1.0f;
				float flB = frac( flTime + 0.5f ) * 2.0f - 1.0f;
				flWeightA = abs( flA ) * abs( flA );
				flWeightB = abs( flB ) * abs( flB );
			}
			else
			{
				float2 vFlow = tex2D( g_tFlowMap, i.vUV1.xy * g_flWorldUVScale ).xy * 2.0f - 1.0f;
				vFlow *= vBounds.x;
				if ( VORTEX1 )
					vFlow = ( flVortex1 * 0.5f ) * ( i.vVortex1.xy * rsqrt( dot( i.vVortex1.xy, i.vVortex1.xy ) ) - vFlow ) + vFlow;
				if ( VORTEX2 )
					vFlow = ( flVortex2 * 0.5f ) * ( i.vVortex2.xy * rsqrt( dot( i.vVortex2.xy, i.vVortex2.xy ) ) - vFlow ) + vFlow;
				vFlow *= ( flVortex + 1.0f ) * g_flFlowUVScrollDistance;

				// fxc's floor is x - frac( x )
				float flTimeA = flTime + 0.5f;
				float flPhaseA = frac( flTimeA );
				float flPhaseB = frac( flTime );
				vUVA = ( ( flTimeA - flPhaseA ) * 0.311f + 0.5f + i.vUV0.zw ) + ( flPhaseA - 0.5f ) * vFlow;
				vUVB = ( ( flTime - flPhaseB ) * 0.311f + i.vUV0.zw ) + ( flPhaseB - 0.5f ) * vFlow;
				flWeightA = pow( flPhaseB * 2.0f - 1.0f, g_flFlowLerpExp );
				flWeightB = pow( flPhaseA * 2.0f - 1.0f, g_flFlowLerpExp );
			}

			float4 vSampleA = tex2D( g_tBase, vUVA );
			float4 vSampleB = tex2D( g_tBase, vUVB );

			// x is the flow, y the vortex
			float2 vFlowValue = vSampleA.ag * flWeightA + vSampleB.ag * flWeightB;
			if ( POWERUP )
			{
				float flEdge = ( vNoise.g - vBounds.g + 1.0f ) * 0.5f - g_flPowerUp;
				vFlowValue += ( smoothstep( 0.02f, 0.0f, abs( flEdge ) ) * g_flPowerUp ) * ( 1.0f - g_flPowerUp );
				float flPowerUpFade = saturate( 3.0f * g_flPowerUp );
				vFlowValue = vFlowValue * ( smoothstep( 0.02f, 0.0f, flEdge ) * flPowerUpFade ) + vBounds.g * flPowerUpFade;
			}
			else
			{
				vFlowValue += vBounds.g;
			}

			float3 vFlowColor = vFlowValue.x * g_vFlowColor.rgb;
			if ( VORTEX1 || VORTEX2 )
				vFlowColor = flVortex * ( vFlowValue.y * g_vVortexParams.rgb - vFlowColor ) + vFlowColor;
			result.rgb = ( vBounds.b * g_flFlowIntensity ) * vFlowColor;
			result.a = 1.0f;
			bAlphaIsOne = true;
		}
		else
		{
			float4 vBase = tex2D( g_tBase, i.vUV0.xy );
			result = vBase;

			float4 vDetail1 = 0;
			if ( DETAIL1 )
			{
				vDetail1 = tex2D( g_tDetail1, i.vUV0.zw );
				if ( DETAIL1BLENDMODE == 0 )
				{
					// mod2x
					float3 vMod = vDetail1.rgb * vBase.rgb;
					result.rgb = vMod + vMod;
				}
				else
				{
					// mul masked by base alpha
					result.rgb = lerp( vBase.rgb * vDetail1.rgb, vBase.rgb, vBase.a );
					result.a = 1.0f;
					bAlphaIsOne = true;
				}
			}
			if ( DETAIL2 )
			{
				float4 vDetail2 = tex2D( g_tDetail2, i.vUV1.zw );
				if ( DETAIL2BLENDMODE == 0 )
					result.rgb += vDetail2.rgb * vDetail1.rgb;
				else
					result.rgb *= vDetail2.rgb;
			}
		}

		if ( TANGENTTOPACITY || TANGENTSOPACITY || FRESNELOPACITY )
		{
			float3 vEye = normalize( float3( i.vNormal.w, i.vTangent.w, i.vTangentEyePerp.w ) );
			if ( FRESNELOPACITY )
			{
				float flNdotE = dot( normalize( i.vNormal.xyz ), vEye );
				float flFacing = min( lerp( g_vFresnelOpacityRanges.w, 1.0f, flNdotE * 0.5f + 0.5f ), 1.0f );
				result.a = flFacing * lerp( g_vFresnelOpacityRanges.x, g_vFresnelOpacityRanges.y, pow( flNdotE, g_vFresnelOpacityRanges.z ) );
			}
			else
			{
				float flFacing = dot( vEye, normalize( i.vNormal.xyz ) ) * 0.5f + 0.5f;
				flFacing *= flFacing;
				// both use the T range's exponent
				float flTangent = pow( dot( normalize( i.vTangent.xyz ), normalize( i.vTangentEyePerp.xyz ) ), g_vTangentTOpacityRanges.z );
				if ( TANGENTTOPACITY )
				{
					flFacing = flFacing * ( g_vTangentTOpacityRanges.w - 1.0f ) + 1.0f;
					result.a = flFacing * lerp( g_vTangentTOpacityRanges.x, g_vTangentTOpacityRanges.y, flTangent );
				}
				else
				{
					flFacing = min( lerp( g_vTangentSOpacityRanges.w, 1.0f, flFacing ), 1.0f );
					result.a = flFacing * lerp( g_vTangentSOpacityRanges.x, g_vTangentSOpacityRanges.y, flTangent );
				}
			}
			bAlphaIsOne = false;
		}

		if ( VERTEXCOLOR )
		{
			if ( bAlphaIsOne )
				result.rgb *= i.vColor.rgb * i.vColor.rgb;
			else
				result.rgb *= pow( i.vColor.rgb, ( 2.0f - result.a ) + ( 2.0f - result.a ) );
		}

		if ( ADDITIVE )
		{
			// fade out close to the camera
			result.rgb *= smoothstep( 0.0f, 40.0f, i.vProjPos.z ) * ( 1.0f + result.a );
			result.a = 1.0f;
		}
	}

	result *= saturate( LINEAR_LIGHT_SCALE );
	result *= g_flOutputIntensity;
	return dx9_output( result, i.fragCoord, i.fog );
}
