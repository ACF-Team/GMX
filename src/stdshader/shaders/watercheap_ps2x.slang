// STATIC: "CONVERT_TO_SRGB"		"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"		"0..0"	[= 0] [XBOX]
// STATIC: "MULTITEXTURE"			"0..1"
// STATIC: "FRESNEL"				"0..1"
// STATIC: "BLEND"					"0..1"
// STATIC: "REFRACTALPHA"			"0..1"
// STATIC: "HDRTYPE"				"0..2"
// STATIC: "FLOWMAP"				"0..1"
// STATIC: "FLOW_DEBUG"				"0..1"
// STATIC: "NORMAL_DECODE_MODE"		"0..0"	[XBOX]
// STATIC: "NORMAL_DECODE_MODE"		"0..0"	[PC]

// DYNAMIC: "HDRENABLED"			"0..1"
// DYNAMIC: "PIXELFOGTYPE"			"0..1"

// GMod's vcs doesn't have these
// SKIP: $REFRACTALPHA && !$BLEND
// SKIP: $HDRTYPE == 2
// SKIP: ( $HDRTYPE == 0 ) && $HDRENABLED
// SKIP: $FLOWMAP && $MULTITEXTURE
// SKIP: $FLOW_DEBUG && ( !$FLOWMAP || $FRESNEL || $BLEND || $REFRACTALPHA )
// SKIP: $FLOW_DEBUG && $CONVERT_TO_SRGB	[ps20b]

// TARGETS: ps20 ps20b

// 2013's WaterCheap_ps2x.fxc plus the FLOWMAP and FLOW_DEBUG combos from Alien Swarm's

#include "common_ps_fxc.slang"

#define g_WaterFogColor			c[0]
#define g_CheapWaterParams		c[1]
#define g_ReflectTint			c[2]
#define g_PixelFogParams		c[3]

#define g_CheapWaterStart			g_CheapWaterParams.x
#define g_CheapWaterEnd				g_CheapWaterParams.y
#define g_CheapWaterDeltaRecip		g_CheapWaterParams.z
#define g_CheapWaterStartDivDelta	g_CheapWaterParams.w

#define g_flTime				c[10].x

#define g_vFlowParams1			c[13]
#define g_flWorldUvScale  ( g_vFlowParams1.x ) // 1.0f / 10.0f
#define g_flNormalUvScale ( g_vFlowParams1.y ) // 1.0f / 1.15f
#define g_flBumpStrength  ( g_vFlowParams1.z ) // 3.0f
#define g_flTimeScale     ( g_vFlowParams1.w ) // 1.0f

#define g_vFlowParams2			c[14]
#define g_flFlowTimeIntervalInSeconds ( g_vFlowParams2.x ) // 0.4f // Number of seconds to lerp from texture 1 to texture 2
#define g_flFlowUvScrollDistance      ( g_vFlowParams2.y ) // 0.25f // Distance in uv space to fetch
#define g_flNoiseScale                ( g_vFlowParams2.z )

DX9_SAMPLER( 0 ) SamplerCube EnvmapSampler;
DX9_SAMPLER( 1 ) Sampler2D NormalMapSampler;
DX9_SAMPLER( 2 ) Sampler2D RefractSampler;
DX9_SAMPLER( 3 ) Sampler2D FlowSampler;
DX9_SAMPLER( 4 ) Sampler2D FlowNoiseSampler;
DX9_SAMPLER( 6 ) SamplerCube NormalizeSampler;

#include "gmx_sun.slang"

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 normalMapTexCoord		: TEXCOORD0;
	float4 worldSpaceEyeVect		: TEXCOORD1;
	float4 tangentSpaceTranspose0	: TEXCOORD2;
	float4 tangentSpaceTranspose1	: TEXCOORD3;
	float4 tangentSpaceTranspose2	: TEXCOORD4;
	float4 vRefract_W_ProjZ			: TEXCOORD5;
	float4 vExtraBumpTexCoord		: TEXCOORD6;
	// FLOWMAP reads this but GMod's watercheap_vs20 never writes it
	float4 worldPos_normalMapY		: TEXCOORD7;
	float4 fogFactorW				: COLOR1;
};

float2 UnpackNormal2D( float2 vNormal )
{
	return ( ( vNormal.xy * 2.0 ) - 1.0 );
}

float3 ComputeNormalFromXY( float2 vXY )
{
	float3 vNormalTs;

	vNormalTs.xy = vXY.xy;
	vNormalTs.z = sqrt( saturate( 1.0 - dot( vNormalTs.xy, vNormalTs.xy ) ) );

	return vNormalTs.xyz;
}

float4 main( PS_INPUT i ) : SV_Target
{
	bool bBlend = BLEND ? true : false;

	float3 vNormal;
	if ( FLOWMAP )
	{
		float flWorldUvScale				= g_flWorldUvScale;
		float flNormalUvScale				= g_flNormalUvScale;
		float flFlowTimeIntervalInSeconds	= g_flFlowTimeIntervalInSeconds;
		float flFlowUvScrollDistance		= g_flFlowUvScrollDistance;
		float flBumpStrength				= g_flBumpStrength;
		float flTimeScale					= g_flTimeScale;
		float flNoiseScale					= g_flNoiseScale;

		// Input uv
		float2 vWorldUv = i.normalMapTexCoord.xy * flWorldUvScale;
		float2 vUv1 = float2( i.worldPos_normalMapY.x, -i.worldPos_normalMapY.y ) * flNormalUvScale;
		float2 vUv2 = vUv1.xy;

		// Noise texture is used to offset the time interval different spatially so we don't see pulsing
		float flNoise = tex2D( FlowNoiseSampler, float2( i.worldPos_normalMapY.x, -i.worldPos_normalMapY.y ) * flNoiseScale ).g;

		// Flow texel has a 2D flow vector in the rg channels of the texture
		float4 vFlowTexel = tex2D( FlowSampler, vWorldUv.xy );
		if ( FLOW_DEBUG )
		{
			return dx9_output( float4( vFlowTexel.rgb, 0 ), i.fragCoord, i.fog );
		}

		// Unpack world flow vector from texture
		float2 vFlowVectorTs = ( vFlowTexel.rg * 2.0f ) - 1.0f;

		// the way GMod's compiled, a rcp and floor as x - frac( x )
		float flTime = ( g_flTime * flTimeScale ) + flNoise;
		float flRcpInterval = rcp( flFlowTimeIntervalInSeconds + flFlowTimeIntervalInSeconds );
		float flTimeInIntervals = flTime * flRcpInterval;
		float flScrollTime1 = frac( flTimeInIntervals );
		float flTimeHalf = flTime * flRcpInterval + 0.5f;
		float flScrollTime2 = frac( flTimeHalf ); // Half an interval off from texture 1

		// Every interval has a unique offset so we don't see the same bump texels repeating continuously
		float flOffset1 = ( flTime * flRcpInterval - flScrollTime1 ) * 0.311f;
		float flOffset2 = ( flTimeHalf - flScrollTime2 ) * 0.311f + 0.5f; // The +0.5 is to match the phase offset

		// Final flow uv is originalUv + interval offset + ( flowvector * scroll
		float2 vFlowUv1 = vUv1.xy + flOffset1 + ( flScrollTime1 * ( flFlowUvScrollDistance * vFlowVectorTs.xy ) );
		float2 vFlowUv2 = vUv2.xy + flOffset2 + ( flScrollTime2 * ( flFlowUvScrollDistance * vFlowVectorTs.xy ) );

		// Lerp values to blend between the two layers of bump
		float flWeight1 = abs( ( 2.0f * flScrollTime2 ) - 1.0f );
		float flWeight2 = abs( ( 2.0f * flScrollTime1 ) - 1.0f );

		float4 vNormalTexel1 = tex2D( NormalMapSampler, vFlowUv1.xy );
		float4 vNormalTexel2 = tex2D( NormalMapSampler, vFlowUv2.xy );

		float3 vNormal1 = ( vNormalTexel1.rgb );
		float3 vNormal2 = ( vNormalTexel2.rgb );

		// Combine both layers
		vNormal.xy = UnpackNormal2D( lerp( vNormal1.xy, vNormal2.xy, flWeight2 ) );

		// Change bump strength based on the length of the flow vector
		//vNormal.xy *= ( length( vFlowVectorTs.xy ) + 0.05f ) * flBumpStrength;
		vNormal.xy *= ( ( vFlowVectorTs.x * vFlowVectorTs.x + vFlowVectorTs.y * vFlowVectorTs.y ) + 0.05f ) * flBumpStrength;

		// Generate normal from 2D scaled normal
		vNormal.xyz = ComputeNormalFromXY( vNormal.xy );
	}
	else if ( MULTITEXTURE )
	{
		vNormal  = tex2D( NormalMapSampler, i.normalMapTexCoord.xy ).xyz;
		float3 vNormal1 = tex2D( NormalMapSampler, i.vExtraBumpTexCoord.xy ).xyz;
		float3 vNormal2 = tex2D( NormalMapSampler, i.vExtraBumpTexCoord.zw ).xyz;
		vNormal = 0.33 * ( vNormal + vNormal1 + vNormal2 );

#if ( NORMAL_DECODE_MODE == NORM_DECODE_ATI2N )
		vNormal.xy = vNormal.xy * 2.0f - 1.0f;
		vNormal.z = sqrt( 1.0f - dot(vNormal.xy, vNormal.xy) );
#else
		vNormal = 2.0 * vNormal - 1.0;
#endif
	}
	else
	{
		vNormal = DecompressNormal( NormalMapSampler, i.normalMapTexCoord.xy, NORMAL_DECODE_MODE ).xyz;
	}

	float3x3 tangentSpaceTranspose = float3x3( i.tangentSpaceTranspose0.xyz, i.tangentSpaceTranspose1.xyz, i.tangentSpaceTranspose2.xyz );
	HALF3 worldSpaceNormal = mul( vNormal, tangentSpaceTranspose );
	HALF3 worldSpaceEye;

	HALF flWorldSpaceDist = 1.0f;

	if (bBlend)
	{
		worldSpaceEye = i.worldSpaceEyeVect.xyz;
		flWorldSpaceDist = length( worldSpaceEye );
		worldSpaceEye /= flWorldSpaceDist;
	}
	else
	{
		worldSpaceEye  = NormalizeWithCubemap( NormalizeSampler, i.worldSpaceEyeVect.xyz );
	}

	HALF3 reflectVect = CalcReflectionVectorUnnormalized( worldSpaceNormal, worldSpaceEye );
	HALF3 specularLighting = ENV_MAP_SCALE * texCUBE( EnvmapSampler, reflectVect ).xyz;
	float3 waterColour = g_WaterFogColor.xyz;
	if ( DX9_AIR != 0 )
	{
		// in place of a cubemap of one hour
		if ( dx9_airWorld[0].w != 0.0 )
			specularLighting = GmxAirMirrored( reflectVect ) + GmxSunOnWater( worldSpaceEye, worldSpaceNormal );
		waterColour *= GmxWaterLight();
	}
	specularLighting *= g_ReflectTint.xyz;

	HALF flFresnelFactor;
	if ( FRESNEL )
	{
		// FIXME: It's unclear that we want to do this for cheap water
		// but the code did this previously and I didn't want to change it
		HALF flDotResult = dot( worldSpaceEye, worldSpaceNormal );
		flDotResult = 1.0f - max( 0.0f, flDotResult );

		flFresnelFactor = flDotResult * flDotResult;
		flFresnelFactor *= flFresnelFactor;
		flFresnelFactor *= flDotResult;
	}
	else
	{
		flFresnelFactor = g_ReflectTint.a;
	}

	HALF flAlpha;
	if (bBlend)
	{
		HALF flReflectAmount = saturate( flWorldSpaceDist * g_CheapWaterDeltaRecip - g_CheapWaterStartDivDelta );
		flAlpha = saturate( flFresnelFactor + flReflectAmount );

		if ( REFRACTALPHA )
		{
			// Perform division by W only once
			float ooW = 1.0f / i.vRefract_W_ProjZ.z;
			float2 unwarpedRefractTexCoord = i.vRefract_W_ProjZ.xy * ooW;
			float fogDepthValue = tex2D( RefractSampler, unwarpedRefractTexCoord ).a;
			// Fade on the border between the water and land.
			flAlpha *= saturate( ( fogDepthValue - .05f ) * 20.0f );
		}
	}
	else
	{
		flAlpha = 1.0f;
		if ( HDRTYPE == 0 || HDRENABLED == 0 )
			specularLighting = lerp( waterColour, specularLighting, flFresnelFactor );
		else
			specularLighting = lerp( GammaToLinear( waterColour ), specularLighting, flFresnelFactor );
	}

	// multiply the color by alpha.since we are using alpha blending to blend against dest alpha for borders.

	float fogFactor;
	if (PIXELFOGTYPE == PIXEL_FOG_TYPE_RANGE)
		fogFactor = CalcRangeFog( i.vRefract_W_ProjZ.w, g_PixelFogParams.x, g_PixelFogParams.z, g_PixelFogParams.w );
	else
		fogFactor = 0;

	return dx9_output( FinalOutput( float4( specularLighting, flAlpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
